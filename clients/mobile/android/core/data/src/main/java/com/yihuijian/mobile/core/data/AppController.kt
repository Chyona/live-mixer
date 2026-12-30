package com.yihuijian.mobile.core.data

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

class AppController {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var toastJob: Job? = null
    private var toastSeq = 0L

    private val now = System.currentTimeMillis()

    var state by mutableStateOf(
        AppState(
            sources = MockData.initialSources(now),
            works = MockData.initialWorks(now),
            tasks = MockData.initialTasks(now),
        ),
    )
        private set

    init {
        scope.launch {
            while (isActive) {
                delay(TICK_MS)
                tick()
            }
        }
    }

    fun dispose() {
        scope.cancel()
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

    fun saveApiKey(key: String) {
        state = state.copy(apiKey = key.trim())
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

    // ---- sources ----------------------------------------------------------

    fun addLiveSource(title: String) {
        val timestamp = System.currentTimeMillis()
        val source = Source(
            id = "s-$timestamp",
            title = title.trim().ifEmpty { "新直播源" },
            kind = SourceKind.Live,
            status = SourceStatus.Connecting,
            progress = 0f,
            createdAt = timestamp,
            cover = state.sources.size % Covers.gradients.size,
        )
        state = state.copy(sources = listOf(source) + state.sources)
        showToast("已开始录制直播")
    }

    fun addLocalSource() {
        val timestamp = System.currentTimeMillis()
        val n = state.sources.size + 1
        val source = Source(
            id = "s-$timestamp",
            title = "本地导入 · 相册视频 $n.mp4",
            kind = SourceKind.Local,
            status = SourceStatus.Ready,
            progress = 100f,
            duration = "00:58:20",
            durationSec = 3500,
            resolution = "1080p · 30fps",
            createdAt = timestamp,
            cover = state.sources.size % Covers.gradients.size,
        )
        state = state.copy(sources = listOf(source) + state.sources)
        showToast("已导入 1 个视频到源视频")
    }

    fun stopRecording(id: String) {
        state = state.copy(sources = state.sources.filterNot { it.id == id })
        showToast("已停止录制")
    }

    fun deleteSource(id: String) {
        state = state.copy(sources = state.sources.filterNot { it.id == id })
        showToast("已移除源视频")
    }

    // ---- tasks ------------------------------------------------------------

    fun startClipTask(
        sourceId: String,
        promptName: String,
        count: Int,
    ): String {
        val timestamp = System.currentTimeMillis()
        val source = state.sources.find { it.id == sourceId }
        val hasActive = state.tasks.any { it.isActive() }
        val task = Task(
            id = "t-$timestamp",
            type = TaskType.Clip,
            title = "一键成片 · ${source?.title ?: "源视频"}",
            subtitle = "$promptName · $count 条成片",
            stages = MockData.stageTemplates.getValue(TaskType.Clip),
            thresholds = MockData.stageThresholds.getValue(TaskType.Clip),
            progress = 0f,
            status = if (hasActive) TaskStatus.Queued else TaskStatus.Running,
            elapsed = 0.0,
            createdAt = timestamp,
            sourceId = sourceId,
            resultCount = count,
        )
        state = state.copy(tasks = state.tasks + task)
        return task.id
    }

    fun startCreationTask(type: TaskType, title: String, subtitle: String? = null): String {
        val timestamp = System.currentTimeMillis()
        val hasActive = state.tasks.any { it.isActive() }
        val task = Task(
            id = "t-$timestamp",
            type = type,
            title = title,
            subtitle = subtitle,
            stages = MockData.stageTemplates.getValue(type),
            thresholds = MockData.stageThresholds.getValue(type),
            progress = 0f,
            status = if (hasActive) TaskStatus.Queued else TaskStatus.Running,
            elapsed = 0.0,
            createdAt = timestamp,
        )
        state = state.copy(tasks = state.tasks + task)
        return task.id
    }

    fun cancelTask(id: String) {
        state = state.copy(tasks = state.tasks.filterNot { it.id == id })
        showToast("已取消任务")
    }

    fun retryTask(id: String) {
        val task = state.tasks.find { it.id == id } ?: return
        if (task.status != TaskStatus.Failed) return
        val hasActive = state.tasks.any { it.id != id && it.isActive() }
        val stageIndex = task.thresholds.indexOfFirst { task.progress < it }.let { if (it < 0) 0 else it }
        val startProgress = if (stageIndex == 0) 0f else task.thresholds[stageIndex - 1].toFloat()
        state = state.copy(
            tasks = state.tasks.map {
                if (it.id == id) {
                    it.copy(
                        status = if (hasActive) TaskStatus.Queued else TaskStatus.Running,
                        progress = startProgress,
                        failReason = null,
                    )
                } else {
                    it
                }
            },
        )
        showToast("已重新开始任务")
    }

    fun queuePosition(taskId: String): Int {
        val queued = state.tasks.filter { it.status == TaskStatus.Queued }.sortedBy { it.createdAt }
        val index = queued.indexOfFirst { it.id == taskId }
        return if (index >= 0) index + 1 else 0
    }

    private fun finalizeTask(taskId: String) {
        val task = state.tasks.find { it.id == taskId } ?: return
        if (task.status == TaskStatus.Done) return

        val work = MockData.createWorkFromTask(task, state.works.size, System.currentTimeMillis())
        state = state.copy(
            tasks = state.tasks.map {
                if (it.id == taskId) it.copy(status = TaskStatus.Done, progress = 100f, workId = work.id) else it
            },
            works = listOf(work) + state.works,
        )
        showToast("「${work.title}」已生成", "查看") { push(Route.WorkDetail(work.id)) }
    }

    private fun tick() {
        // Sources: connecting -> recording -> ready.
        var sourcesChanged = false
        val finishedSources = mutableListOf<String>()
        val nextSources = state.sources.map { source ->
            when (source.status) {
                SourceStatus.Connecting -> {
                    sourcesChanged = true
                    val progress = (source.progress + 22f).coerceAtMost(100f)
                    if (progress >= 100f) {
                        source.copy(status = SourceStatus.Recording, progress = 0f)
                    } else {
                        source.copy(progress = progress)
                    }
                }

                SourceStatus.Recording -> {
                    sourcesChanged = true
                    val progress = (source.progress + 3.2f).coerceAtMost(100f)
                    if (progress >= 100f) {
                        finishedSources += source.title
                        source.copy(
                            status = SourceStatus.Ready,
                            progress = 100f,
                            duration = "00:42:18",
                            durationSec = 2538,
                            resolution = "1080p · 30fps",
                        )
                    } else {
                        source.copy(progress = progress)
                    }
                }

                SourceStatus.Ready -> source
            }
        }

        if (sourcesChanged) {
            state = state.copy(sources = nextSources)
        }

        // Tasks: one running at a time, FIFO queue.
        var tasksChanged = false
        var completedId: String? = null
        val nextTasks = state.tasks.map { task ->
            if (task.status == TaskStatus.Running) {
                tasksChanged = true
                val elapsed = (task.elapsed + TICK_MS / 1000.0).let { (it * 10).toInt() / 10.0 }
                val duration = MockData.taskDurationSec.getValue(task.type)
                val delta = (100.0 / (duration * (1000.0 / TICK_MS))).toFloat()
                val progress = (task.progress + delta).coerceAtMost(100f)
                if (progress >= 100f) completedId = task.id
                task.copy(elapsed = elapsed, progress = progress)
            } else {
                task
            }
        }.toMutableList()

        if (nextTasks.none { it.status == TaskStatus.Running }) {
            val queuedIndex = nextTasks
                .filter { it.status == TaskStatus.Queued }
                .minByOrNull { it.createdAt }
                ?.let { nextTasks.indexOf(it) }
            if (queuedIndex != null) {
                nextTasks[queuedIndex] = nextTasks[queuedIndex].copy(status = TaskStatus.Running)
                tasksChanged = true
            }
        }

        if (tasksChanged) {
            state = state.copy(tasks = nextTasks)
        }

        finishedSources.forEach { showToast("直播录制完成：$it") }
        if (completedId != null) finalizeTask(completedId!!)
    }

    private companion object {
        const val TICK_MS = 200L
    }
}
