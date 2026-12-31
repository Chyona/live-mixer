package com.yihuijian.mobile.core.data

import android.content.Context
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.yihuijian.mobile.core.data.media.LinkResolver
import com.yihuijian.mobile.core.data.media.MediaTools
import com.yihuijian.mobile.core.data.media.StreamKind
import com.yihuijian.mobile.core.data.media.StreamRecorder
import com.yihuijian.mobile.core.data.net.CancelFlag
import com.yihuijian.mobile.core.data.net.CancelledException
import com.yihuijian.mobile.core.data.net.GatewayClient
import com.yihuijian.mobile.core.data.pipeline.ClipJobRequest
import com.yihuijian.mobile.core.data.pipeline.ClipPipeline
import com.yihuijian.mobile.core.data.pipeline.GeneratedClip
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import kotlin.math.roundToInt

class AppController(private val context: Context) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val store = StateStore(context)
    private val mainHandler = Handler(Looper.getMainLooper())

    private var toastJob: Job? = null
    private var toastSeq = 0L

    private val prompts: List<PromptOption> = store.loadPrompts()
    private val jobByTask = mutableMapOf<String, Job>()
    private val cancelByTask = mutableMapOf<String, CancelFlag>()
    private val recordHandles = mutableMapOf<String, CancelFlag>()
    private val stopRequested = mutableSetOf<String>()

    private var lastPersist = 0L
    private var persistPending = false

    var state by mutableStateOf(initialState())
        private set

    private fun initialState(): AppState {
        val persisted = store.load()
        val sources = persisted.sources.filter {
            it.status == SourceStatus.Ready && it.localPath.isNotEmpty() && File(it.localPath).exists()
        }
        val works = persisted.works.filter { it.localPath.isEmpty() || File(it.localPath).exists() }
        val tasks = persisted.tasks.map { task ->
            if (task.status == TaskStatus.Running || task.status == TaskStatus.Queued) {
                task.copy(status = TaskStatus.Failed, failReason = "应用退出导致任务中断，请重试")
            } else {
                task
            }
        }
        return AppState(
            apiKey = store.loadKey(),
            sources = sources,
            works = works,
            tasks = tasks,
            prompts = prompts,
        )
    }

    init {
        scope.launch {
            while (isActive) {
                delay(TICK_MS)
                tick()
            }
        }
    }

    fun dispose() {
        cancelByTask.values.forEach { it.cancel() }
        recordHandles.values.forEach { it.cancel() }
        scope.cancel()
    }

    // ---- 状态与持久化 --------------------------------------------------------

    private fun update(transform: (AppState) -> AppState, persistNow: Boolean = false) {
        state = transform(state)
        persist(persistNow)
    }

    private fun persist(force: Boolean) {
        val now = System.currentTimeMillis()
        if (force || now - lastPersist >= 1000) {
            store.save(state)
            lastPersist = now
            persistPending = false
        } else {
            persistPending = true
        }
    }

    private fun onMain(block: () -> Unit) {
        if (Looper.myLooper() == Looper.getMainLooper()) block() else mainHandler.post(block)
    }

    private fun updateSource(id: String, transform: (Source) -> Source, persistNow: Boolean = false) {
        if (state.sources.none { it.id == id }) return
        update({ app -> app.copy(sources = app.sources.map { if (it.id == id) transform(it) else it }) }, persistNow)
    }

    // ---- navigation -------------------------------------------------------

    fun switchTab(tab: Tab) {
        state = state.copy(tab = tab, stack = emptyList())
    }

    fun push(route: Route) {
        state = state.copy(stack = state.stack + route)
    }

    fun pop() {
        if (state.stack.isNotEmpty()) state = state.copy(stack = state.stack.dropLast(1))
    }

    fun replace(route: Route) {
        val next = if (state.stack.isEmpty()) listOf(route) else state.stack.dropLast(1) + route
        state = state.copy(stack = next)
    }

    fun resetToTab(tab: Tab) {
        state = state.copy(tab = tab, stack = emptyList())
    }

    // ---- api key ----------------------------------------------------------

    suspend fun verifyApiKey(key: String): String? {
        return GatewayClient.verifyKey(key.trim())
    }

    fun saveApiKey(key: String) {
        val trimmed = key.trim()
        store.saveKey(trimmed)
        state = state.copy(apiKey = trimmed)
    }

    // ---- toast ------------------------------------------------------------

    fun showToast(message: String, actionLabel: String? = null, action: (() -> Unit)? = null) {
        toastSeq += 1
        val toast = ToastMessage(toastSeq, message, actionLabel, action)
        state = state.copy(toast = toast)
        toastJob?.cancel()
        toastJob = scope.launch {
            delay(3200)
            if (state.toast?.id == toast.id) state = state.copy(toast = null)
        }
    }

    fun dismissToast() {
        toastJob?.cancel()
        state = state.copy(toast = null)
    }

    // ---- sources / 直播录制 -------------------------------------------------

    fun addLiveSource(rawInput: String) {
        val raw = rawInput.trim()
        if (raw.isEmpty()) return
        val timestamp = System.currentTimeMillis()
        val title = LinkResolver.linkTitle(raw).ifEmpty { "新直播源" }
        val source = Source(
            id = "s-$timestamp",
            title = title,
            kind = SourceKind.Live,
            status = SourceStatus.Connecting,
            progress = 0f,
            createdAt = timestamp,
            cover = state.sources.size % Covers.gradients.size,
        )
        update({ it.copy(sources = listOf(source) + it.sources) }, persistNow = true)
        showToast("已开始录制直播")
        startRecording(source.id, raw)
    }

    private fun startRecording(sourceId: String, rawInput: String) {
        val cancel = CancelFlag()
        recordHandles[sourceId] = cancel
        var outFile: File? = null
        var kindHint: StreamKind? = null
        val job = scope.launch {
            try {
                val resolved = withContext(Dispatchers.IO) { LinkResolver.resolve(rawInput, cancel) }
                kindHint = resolved.kind
                if (state.sources.none { it.id == sourceId }) return@launch
                if (!resolved.title.isNullOrBlank()) {
                    updateSource(sourceId, { it.copy(title = resolved.title!!) })
                }
                val file = File(store.sourcesDir(), "$sourceId.${resolved.fileExtension}")
                outFile = file
                when (resolved.kind) {
                    StreamKind.DirectFile -> {
                        updateSource(sourceId, { it.copy(status = SourceStatus.Recording, progress = 0f, recordedSec = 0) }, persistNow = true)
                        withContext(Dispatchers.IO) {
                            StreamRecorder.downloadDirect(resolved.url, resolved.headers, file, cancel) { pct ->
                                onMain {
                                    updateSource(sourceId, {
                                        it.copy(status = SourceStatus.Recording, progress = pct.coerceIn(0f, 100f))
                                    })
                                }
                            }
                        }
                        finishRecording(sourceId, file, null, stopped = false)
                    }
                    StreamKind.Hls -> {
                        updateSource(sourceId, { it.copy(status = SourceStatus.Recording, progress = -1f, recordedSec = 0) }, persistNow = true)
                        val result = withContext(Dispatchers.IO) {
                            StreamRecorder.recordHls(resolved.url, resolved.headers, file, cancel) { sec ->
                                onMain {
                                    updateSource(sourceId, {
                                        it.copy(status = SourceStatus.Recording, progress = -1f, recordedSec = sec)
                                    })
                                }
                            }
                        }
                        finishRecording(sourceId, file, result.durationSec, stopped = false)
                    }
                    StreamKind.Flv -> {
                        updateSource(sourceId, { it.copy(status = SourceStatus.Recording, progress = -1f, recordedSec = 0) }, persistNow = true)
                        val result = withContext(Dispatchers.IO) {
                            StreamRecorder.recordStream(resolved.url, resolved.headers, file, cancel) { sec ->
                                onMain {
                                    updateSource(sourceId, {
                                        it.copy(status = SourceStatus.Recording, progress = -1f, recordedSec = sec)
                                    })
                                }
                            }
                        }
                        finishRecording(sourceId, file, result.durationSec, stopped = false)
                    }
                }
            } catch (e: CancelledException) {
                val stopped = stopRequested.remove(sourceId)
                val file = outFile
                val hasContent = file != null && file.exists() && file.length() > 0
                if (stopped && hasContent && kindHint != StreamKind.DirectFile) {
                    finalizeStopped(sourceId, file!!)
                } else {
                    if (file != null && file.exists()) file.delete()
                    if (state.sources.any { it.id == sourceId }) {
                        update({ it.copy(sources = it.sources.filterNot { s -> s.id == sourceId }) }, persistNow = true)
                    }
                    if (stopped) showToast("已停止录制")
                }
            } catch (e: CancellationException) {
                outFile?.let { if (it.exists() && !it.isDirectory) it.delete() }
                throw e
            } catch (e: Exception) {
                val stopped = stopRequested.remove(sourceId)
                val file = outFile
                val hasContent = file != null && file.exists() && file.length() > 0
                if (stopped && hasContent && kindHint != StreamKind.DirectFile) {
                    finalizeStopped(sourceId, file!!)
                } else {
                    if (file != null && file.exists()) file.delete()
                    if (state.sources.any { it.id == sourceId }) {
                        update({ it.copy(sources = it.sources.filterNot { s -> s.id == sourceId }) }, persistNow = true)
                        if (!cancel.isCancelled) {
                            showToast("录制失败：${e.message ?: "未知错误"}")
                        } else if (stopped) {
                            showToast("已停止录制")
                        }
                    }
                }
            } finally {
                recordHandles.remove(sourceId)
                stopRequested.remove(sourceId)
            }
        }
        if (!job.isActive) {
            recordHandles.remove(sourceId)
        }
    }

    private suspend fun finishRecording(sourceId: String, file: File, fallbackDurationSec: Int?, stopped: Boolean) {
        val info = withContext(Dispatchers.IO) { MediaTools.probe(file.absolutePath) }
        val probedSec = info?.durationMs?.takeIf { it > 0 }?.let { maxOf(1, (it / 1000.0).roundToInt()) }
        val durationSec = probedSec ?: fallbackDurationSec ?: 0
        val source = state.sources.find { it.id == sourceId }
        if (source == null) {
            file.delete()
            return
        }
        if (durationSec <= 0 || file.length() <= 0) {
            file.delete()
            update({ it.copy(sources = it.sources.filterNot { s -> s.id == sourceId }) }, persistNow = true)
            showToast(if (stopped) "已停止录制" else "录制失败：未获取到有效视频")
            return
        }
        updateSource(
            sourceId,
            {
                it.copy(
                    status = SourceStatus.Ready,
                    progress = 100f,
                    duration = formatHms(durationSec),
                    durationSec = durationSec,
                    resolution = MediaTools.resolutionText(info),
                    localPath = file.absolutePath,
                    recordedSec = durationSec,
                )
            },
            persistNow = true,
        )
        if (stopped) showToast("已停止录制") else showToast("直播录制完成：${source.title}")
    }

    private suspend fun finalizeStopped(sourceId: String, file: File) {
        val info = withContext(Dispatchers.IO) { MediaTools.probe(file.absolutePath) }
        val recorded = state.sources.find { it.id == sourceId }?.recordedSec ?: 0
        val probedSec = info?.durationMs?.takeIf { it > 0 }?.let { maxOf(1, (it / 1000.0).roundToInt()) }
        val durationSec = probedSec ?: recorded
        if (durationSec <= 0) {
            file.delete()
            if (state.sources.any { it.id == sourceId }) {
                update({ it.copy(sources = it.sources.filterNot { s -> s.id == sourceId }) }, persistNow = true)
            }
            showToast("已停止录制")
            return
        }
        if (state.sources.none { it.id == sourceId }) {
            file.delete()
            return
        }
        updateSource(
            sourceId,
            {
                it.copy(
                    status = SourceStatus.Ready,
                    progress = 100f,
                    duration = formatHms(durationSec),
                    durationSec = durationSec,
                    resolution = MediaTools.resolutionText(info),
                    localPath = file.absolutePath,
                    recordedSec = durationSec,
                )
            },
            persistNow = true,
        )
        showToast("已停止录制")
    }

    fun stopRecording(id: String) {
        val cancel = recordHandles[id]
        if (cancel != null) {
            stopRequested.add(id)
            cancel.cancel()
        } else if (state.sources.any { it.id == id }) {
            update({ it.copy(sources = it.sources.filterNot { s -> s.id == id }) }, persistNow = true)
            showToast("已停止录制")
        }
    }

    fun deleteSource(id: String) {
        recordHandles.remove(id)?.let { it.cancel() }
        val source = state.sources.find { it.id == id }
        source?.localPath?.let { path -> runCatching { File(path).delete() } }
        runCatching {
            store.sourcesDir().listFiles()?.filter {
                it.name == id || it.name.startsWith("$id.") || it.name.startsWith("${id}_")
            }?.forEach { it.deleteRecursively() }
        }
        update({ it.copy(sources = it.sources.filterNot { s -> s.id == id }) }, persistNow = true)
        showToast("已移除源视频")
    }

    fun addLocalSources(uris: List<Uri>) {
        if (uris.isEmpty()) return
        scope.launch {
            var success = 0
            var failed = 0
            val sourcesDir = store.sourcesDir()
            for ((index, uri) in uris.withIndex()) {
                try {
                    val displayName = queryDisplayName(uri) ?: "本地导入视频 ${state.sources.size + 1}.mp4"
                    val rawExt = displayName.substringAfterLast('.', "").lowercase()
                    val ext = if (rawExt in listOf("mp4", "mov", "m4v", "mkv", "flv", "ts", "m2ts", "avi", "webm", "mpeg", "mpg", "wmv", "3gp")) rawExt else "mp4"
                    val target = File(sourcesDir, "import_${System.currentTimeMillis()}_$index.$ext")
                    withContext(Dispatchers.IO) {
                        val input = context.contentResolver.openInputStream(uri) ?: throw IOException("无法读取所选文件")
                        input.use { source -> target.outputStream().use { out -> source.copyTo(out) } }
                    }
                    if (target.length() <= 0) throw IOException("文件为空")
                    val info = withContext(Dispatchers.IO) { MediaTools.probe(target.absolutePath) }
                    if (info == null || !info.hasVideo || info.durationMs <= 0) {
                        target.delete()
                        throw IOException("不支持的文件或没有视频轨道")
                    }
                    val durationSec = maxOf(1, (info.durationMs / 1000.0).roundToInt())
                    val now = System.currentTimeMillis()
                    val source = Source(
                        id = "s-$now-$index-$success",
                        title = displayName,
                        kind = SourceKind.Local,
                        status = SourceStatus.Ready,
                        progress = 100f,
                        duration = formatHms(durationSec),
                        durationSec = durationSec,
                        resolution = MediaTools.resolutionText(info),
                        createdAt = now,
                        cover = (state.sources.size + success) % Covers.gradients.size,
                        localPath = target.absolutePath,
                        recordedSec = durationSec,
                    )
                    update({ it.copy(sources = listOf(source) + it.sources) }, persistNow = true)
                    success += 1
                } catch (e: Exception) {
                    failed += 1
                }
            }
            if (success > 0) {
                showToast(if (failed == 0) "已导入 $success 个视频" else "已导入 $success 个视频，$failed 个失败")
            } else {
                showToast("导入失败：文件不可用或没有视频轨道")
            }
        }
    }

    private fun queryDisplayName(uri: Uri): String? {
        return try {
            context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (index >= 0) cursor.getString(index) else null
                } else null
            }
        } catch (e: Exception) {
            null
        }
    }

    // ---- tasks ------------------------------------------------------------

    fun startClipTask(sourceId: String, promptId: String, promptName: String, modelId: String, count: Int): String {
        val timestamp = System.currentTimeMillis()
        val source = state.sources.find { it.id == sourceId }
        val stages = MockData.stageTemplates.getValue(TaskType.Clip).map { TaskStage(it.label, emptyList()) }
        val task = Task(
            id = "t-$timestamp-${(0..999).random()}",
            type = TaskType.Clip,
            title = "一键成片 · ${source?.title ?: "源视频"}",
            subtitle = "$promptName · $count 条成片",
            stages = stages,
            thresholds = MockData.stageThresholds.getValue(TaskType.Clip),
            progress = 0f,
            status = TaskStatus.Queued,
            elapsed = 0.0,
            createdAt = timestamp,
            sourceId = sourceId,
            resultCount = count,
            promptId = promptId,
            modelId = modelId,
        )
        update({ it.copy(tasks = it.tasks + task) }, persistNow = true)
        pumpQueue()
        return task.id
    }

    fun startCreationTask(type: TaskType, title: String, subtitle: String? = null): String {
        val timestamp = System.currentTimeMillis()
        val task = Task(
            id = "t-$timestamp-${(0..999).random()}",
            type = type,
            title = title,
            subtitle = subtitle,
            stages = MockData.stageTemplates.getValue(type),
            thresholds = MockData.stageThresholds.getValue(type),
            progress = 0f,
            status = TaskStatus.Queued,
            elapsed = 0.0,
            createdAt = timestamp,
        )
        update({ it.copy(tasks = it.tasks + task) }, persistNow = true)
        pumpQueue()
        return task.id
    }

    private fun pumpQueue() {
        if (state.tasks.any { it.status == TaskStatus.Running }) return
        val next = state.tasks.filter { it.status == TaskStatus.Queued }.minByOrNull { it.createdAt } ?: return
        update({ s -> s.copy(tasks = s.tasks.map { if (it.id == next.id) it.copy(status = TaskStatus.Running) else it }) }, persistNow = true)
        if (next.type == TaskType.Clip) launchClip(next.id)
    }

    private fun launchClip(taskId: String) {
        if (jobByTask.containsKey(taskId)) return
        val task = state.tasks.find { it.id == taskId } ?: return
        val source = state.sources.find { it.id == task.sourceId }
        val apiKey = state.apiKey
        if (source == null || source.localPath.isEmpty() || !File(source.localPath).exists()) {
            failClipTask(taskId, "源视频不可用，请重新录制或导入。")
            return
        }
        if (apiKey.isNullOrBlank()) {
            failClipTask(taskId, "尚未配置 API 密钥。")
            return
        }
        val prompt = state.prompts.find { it.id == task.promptId || it.name == task.promptId } ?: state.prompts.firstOrNull()
        if (prompt == null || prompt.content.isBlank()) {
            failClipTask(taskId, "未找到选片提示词。")
            return
        }
        val cancel = CancelFlag()
        cancelByTask[taskId] = cancel
        val workDir = File(store.tempDir(), "task_$taskId")
        workDir.mkdirs()
        val modelOptionName = ModelCatalog.models.find { it.id == task.modelId }?.name ?: task.modelId ?: "自动"
        val modelId = ModelCatalog.modelId(task.modelId)
        val job = scope.launch {
            try {
                val pipeline = ClipPipeline(
                    request = ClipJobRequest(
                        taskId = taskId,
                        sourceTitle = source.title,
                        sourcePath = source.localPath,
                        sourceDurationSec = source.durationSec ?: 0,
                        promptName = prompt.name,
                        promptText = prompt.content,
                        modelId = modelId,
                        targetCount = task.resultCount ?: 1,
                        apiKey = apiKey,
                        workDir = workDir,
                        worksDir = store.worksDir(),
                    ),
                    emit = { progress, log -> applyTaskProgress(taskId, progress, log) },
                )
                val clips = pipeline.run(cancel)
                onClipDone(taskId, clips, prompt.name, modelOptionName, source.title)
            } catch (e: CancelledException) {
                // cancelTask 已移除任务
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                failClipTask(taskId, e.message ?: "任务失败")
            } finally {
                jobByTask.remove(taskId)
                cancelByTask.remove(taskId)
                runCatching { workDir.deleteRecursively() }
            }
        }
        if (job.isActive) {
            jobByTask[taskId] = job
        } else {
            jobByTask.remove(taskId)
        }
    }

    private fun stageIndexFor(progress: Float, thresholds: List<Int>, stageCount: Int): Int {
        if (stageCount <= 0) return 0
        if (progress >= 100f) return stageCount - 1
        val index = thresholds.indexOfFirst { progress < it }
        return if (index < 0) stageCount - 1 else index.coerceAtMost(stageCount - 1)
    }

    private fun applyTaskProgress(taskId: String, progress: Float, log: String) {
        val task = state.tasks.find { it.id == taskId } ?: return
        if (task.status != TaskStatus.Running) return
        val clamped = progress.coerceIn(0f, 100f)
        val stageIndex = stageIndexFor(clamped, task.thresholds, task.stages.size)
        val stages = task.stages.mapIndexed { index, stage ->
            if (index == stageIndex) stage.copy(logs = (stage.logs + log).takeLast(30)) else stage
        }
        update({ s ->
            s.copy(tasks = s.tasks.map {
                if (it.id == taskId) it.copy(progress = clamped, stages = stages) else it
            })
        })
    }

    private fun onClipDone(taskId: String, clips: List<GeneratedClip>, promptName: String, modelName: String, sourceTitle: String) {
        if (clips.isEmpty()) {
            failClipTask(taskId, "未生成任何成片")
            return
        }
        val now = System.currentTimeMillis()
        val baseCount = state.works.size
        val works = clips.mapIndexed { index, clip ->
            Work(
                id = "w-$now-$index-${(0..999).random()}",
                title = clip.title,
                kind = TaskType.Clip,
                durationSec = clip.durationSec,
                createdAt = now + index,
                cover = (baseCount + index) % Covers.gradients.size,
                caption = WorkCaption(
                    title = clip.title,
                    desc = clip.description,
                    topics = clip.topics.ifEmpty { listOf("直播切片") },
                ),
                detail = listOf(
                    "来源：$sourceTitle",
                    "提示词：$promptName · 模型：$modelName",
                    "批次：${clip.batchTotal} 条成片中的第 ${clip.batchIndex} 条",
                    "画幅：9:16 竖屏（1080 × 1920）",
                    "输出：9:16 竖屏 MP4 成片（云端渲染）",
                ),
                localPath = clip.filePath,
                videoUrl = clip.videoUrl,
            )
        }
        update({ s ->
            s.copy(
                tasks = s.tasks.map {
                    if (it.id == taskId) {
                        it.copy(
                            status = TaskStatus.Done,
                            progress = 100f,
                            workId = works.first().id,
                            workIds = works.map { w -> w.id },
                        )
                    } else it
                },
                works = works + s.works,
            )
        }, persistNow = true)
        val first = works.first()
        showToast("「${first.title}」已生成", "查看") { push(Route.WorkDetail(first.id)) }
        pumpQueue()
    }

    private fun failClipTask(taskId: String, message: String) {
        val task = state.tasks.find { it.id == taskId } ?: return
        if (task.status != TaskStatus.Running) return
        val stageIndex = stageIndexFor(task.progress, task.thresholds, task.stages.size)
        val stages = task.stages.mapIndexed { index, stage ->
            if (index == stageIndex) stage.copy(logs = (stage.logs + message).takeLast(30)) else stage
        }
        update({ s ->
            s.copy(tasks = s.tasks.map {
                if (it.id == taskId) it.copy(status = TaskStatus.Failed, failReason = message, stages = stages) else it
            })
        }, persistNow = true)
        showToast("任务失败：$message")
        pumpQueue()
    }

    fun cancelTask(id: String) {
        val task = state.tasks.find { it.id == id } ?: return
        cancelByTask[id]?.cancel()
        cancelByTask.remove(id)
        jobByTask[id]?.cancel()
        jobByTask.remove(id)
        update({ s -> s.copy(tasks = s.tasks.filterNot { it.id == id }) }, persistNow = true)
        showToast("已取消任务")
        pumpQueue()
    }

    fun retryTask(id: String) {
        val task = state.tasks.find { it.id == id } ?: return
        if (task.status != TaskStatus.Failed) return
        if (task.type == TaskType.Clip) {
            val stages = MockData.stageTemplates.getValue(TaskType.Clip).map { TaskStage(it.label, emptyList()) }
            update({ s ->
                s.copy(tasks = s.tasks.map {
                    if (it.id == id) {
                        it.copy(
                            status = TaskStatus.Queued,
                            progress = 0f,
                            failReason = null,
                            workIds = emptyList(),
                            stages = stages,
                            elapsed = 0.0,
                        )
                    } else it
                })
            }, persistNow = true)
            showToast("已重新开始任务")
            pumpQueue()
            return
        }
        val hasActive = state.tasks.any { it.id != id && it.isActive() }
        val stageIndex = task.thresholds.indexOfFirst { task.progress < it }.let { if (it < 0) 0 else it }
        val startProgress = if (stageIndex == 0) 0f else task.thresholds[stageIndex - 1].toFloat()
        update({ s ->
            s.copy(tasks = s.tasks.map {
                if (it.id == id) {
                    it.copy(
                        status = if (hasActive) TaskStatus.Queued else TaskStatus.Running,
                        progress = startProgress,
                        failReason = null,
                    )
                } else it
            })
        }, persistNow = true)
        showToast("已重新开始任务")
        pumpQueue()
    }

    fun queuePosition(taskId: String): Int {
        val queued = state.tasks.filter { it.status == TaskStatus.Queued }.sortedBy { it.createdAt }
        val index = queued.indexOfFirst { it.id == taskId }
        return if (index >= 0) index + 1 else 0
    }

    private fun finalizeSimulatedTask(taskId: String) {
        val task = state.tasks.find { it.id == taskId } ?: return
        if (task.status == TaskStatus.Done) return
        val work = MockData.createWorkFromTask(task, state.works.size, System.currentTimeMillis())
        update({ s ->
            s.copy(
                tasks = s.tasks.map {
                    if (it.id == taskId) it.copy(status = TaskStatus.Done, progress = 100f, workId = work.id) else it
                },
                works = listOf(work) + s.works,
            )
        }, persistNow = true)
        showToast("「${work.title}」已生成", "查看") { push(Route.WorkDetail(work.id)) }
        pumpQueue()
    }

    private fun tick() {
        val now = System.currentTimeMillis()
        var tasksChanged = false
        var completedId: String? = null
        val nextTasks = state.tasks.map { task ->
            if (task.status == TaskStatus.Running) {
                tasksChanged = true
                val elapsed = ((task.elapsed + TICK_MS / 1000.0) * 10).toInt() / 10.0
                if (task.type == TaskType.Clip) {
                    task.copy(elapsed = elapsed)
                } else {
                    val duration = MockData.taskDurationSec.getValue(task.type)
                    val delta = (100.0 / (duration * (1000.0 / TICK_MS))).toFloat()
                    val progress = (task.progress + delta).coerceAtMost(100f)
                    if (progress >= 100f) completedId = task.id
                    task.copy(elapsed = elapsed, progress = progress)
                }
            } else {
                task
            }
        }
        if (tasksChanged) {
            state = state.copy(tasks = nextTasks)
            persistPending = true
        }
        if (completedId != null) finalizeSimulatedTask(completedId!!)
        if (state.tasks.none { it.status == TaskStatus.Running }) {
            pumpQueue()
        }
        if (persistPending && now - lastPersist >= 1000) {
            store.save(state)
            lastPersist = now
            persistPending = false
        }
    }

    private companion object {
        const val TICK_MS = 200L
    }
}
