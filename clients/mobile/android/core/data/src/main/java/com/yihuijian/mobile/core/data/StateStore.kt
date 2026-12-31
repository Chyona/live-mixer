package com.yihuijian.mobile.core.data

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

class StateStore(private val context: Context) {
    private val prefs = context.getSharedPreferences("livemix", Context.MODE_PRIVATE)
    private val stateFile = File(context.filesDir, "state.json")

    fun sourcesDir(): File = File(context.filesDir, "sources").apply { mkdirs() }
    fun worksDir(): File = File(context.filesDir, "works").apply { mkdirs() }
    fun tempDir(): File = File(context.cacheDir, "livemix").apply { mkdirs() }

    fun loadKey(): String? = prefs.getString("api_key", null)?.trim()?.takeIf { it.isNotEmpty() }

    fun saveKey(key: String) {
        prefs.edit().putString("api_key", key).apply()
    }

    fun loadPrompts(): List<PromptOption> {
        return try {
            val text = context.assets.open("prompts.json").bufferedReader(Charsets.UTF_8).use { it.readText() }
            val array = JSONArray(text)
            (0 until array.length()).map { index ->
                val item = array.getJSONObject(index)
                PromptOption(
                    id = item.optString("name"),
                    name = item.optString("name"),
                    desc = item.optString("note"),
                    content = item.optString("content"),
                )
            }
        } catch (e: Exception) {
            emptyList()
        }
    }

    data class Persisted(
        val sources: List<Source>,
        val tasks: List<Task>,
        val works: List<Work>,
    )

    fun load(): Persisted {
        if (!stateFile.exists()) return Persisted(emptyList(), emptyList(), emptyList())
        return try {
            val root = JSONObject(stateFile.readText(Charsets.UTF_8))
            val sources = root.optJSONArray("sources")?.let { arr ->
                (0 until arr.length()).mapNotNull { parseSource(arr.optJSONObject(it)) }
            } ?: emptyList()
            val tasks = root.optJSONArray("tasks")?.let { arr ->
                (0 until arr.length()).mapNotNull { parseTask(arr.optJSONObject(it)) }
            } ?: emptyList()
            val works = root.optJSONArray("works")?.let { arr ->
                (0 until arr.length()).mapNotNull { parseWork(arr.optJSONObject(it)) }
            } ?: emptyList()
            Persisted(sources, tasks, works)
        } catch (e: Exception) {
            Persisted(emptyList(), emptyList(), emptyList())
        }
    }

    fun save(state: AppState) {
        try {
            val root = JSONObject()
            root.put("sources", JSONArray().apply { state.sources.forEach { put(sourceJson(it)) } })
            root.put("tasks", JSONArray().apply { state.tasks.forEach { put(taskJson(it)) } })
            root.put("works", JSONArray().apply { state.works.forEach { put(workJson(it)) } })
            val tmp = File(stateFile.parentFile, "state.json.tmp")
            tmp.writeText(root.toString(), Charsets.UTF_8)
            if (!tmp.renameTo(stateFile)) {
                stateFile.writeText(root.toString(), Charsets.UTF_8)
                tmp.delete()
            }
        } catch (_: Exception) {
            // 状态持久化失败不影响前台使用
        }
    }

    private fun sourceJson(source: Source): JSONObject = JSONObject().apply {
        put("id", source.id)
        put("title", source.title)
        put("kind", source.kind.name)
        put("status", source.status.name)
        put("progress", source.progress.toDouble())
        source.duration?.let { put("duration", it) }
        source.durationSec?.let { put("durationSec", it) }
        source.resolution?.let { put("resolution", it) }
        put("createdAt", source.createdAt)
        put("cover", source.cover)
        put("localPath", source.localPath)
        put("recordedSec", source.recordedSec)
    }

    private fun parseSource(obj: JSONObject?): Source? {
        if (obj == null) return null
        val id = obj.optString("id")
        if (id.isEmpty()) return null
        return Source(
            id = id,
            title = obj.optString("title"),
            kind = runCatching { SourceKind.valueOf(obj.optString("kind")) }.getOrDefault(SourceKind.Live),
            status = runCatching { SourceStatus.valueOf(obj.optString("status")) }.getOrDefault(SourceStatus.Ready),
            progress = obj.optDouble("progress", 0.0).toFloat(),
            duration = obj.optString("duration").takeIf { it.isNotEmpty() && it != "null" },
            durationSec = if (obj.has("durationSec")) obj.optInt("durationSec") else null,
            resolution = obj.optString("resolution").takeIf { it.isNotEmpty() && it != "null" },
            createdAt = obj.optLong("createdAt"),
            cover = obj.optInt("cover"),
            localPath = obj.optString("localPath"),
            recordedSec = obj.optInt("recordedSec", 0),
        )
    }

    private fun taskJson(task: Task): JSONObject = JSONObject().apply {
        put("id", task.id)
        put("type", task.type.name)
        put("title", task.title)
        task.subtitle?.let { put("subtitle", it) }
        put("stages", JSONArray().apply {
            task.stages.forEach { stage ->
                put(JSONObject().apply {
                    put("label", stage.label)
                    put("logs", JSONArray(stage.logs))
                })
            }
        })
        put("thresholds", JSONArray(task.thresholds))
        put("progress", task.progress.toDouble())
        put("status", task.status.name)
        put("elapsed", task.elapsed)
        put("createdAt", task.createdAt)
        task.failReason?.let { put("failReason", it) }
        task.workId?.let { put("workId", it) }
        task.sourceId?.let { put("sourceId", it) }
        task.resultCount?.let { put("resultCount", it) }
        task.promptId?.let { put("promptId", it) }
        task.modelId?.let { put("modelId", it) }
        put("workIds", JSONArray(task.workIds))
    }

    private fun parseTask(obj: JSONObject?): Task? {
        if (obj == null) return null
        val id = obj.optString("id")
        if (id.isEmpty()) return null
        val stages = obj.optJSONArray("stages")?.let { arr ->
            (0 until arr.length()).mapNotNull { index ->
                val s = arr.optJSONObject(index) ?: return@mapNotNull null
                val logs = s.optJSONArray("logs")?.let { l ->
                    (0 until l.length()).map { l.optString(it) }
                } ?: emptyList()
                TaskStage(s.optString("label"), logs)
            }
        } ?: emptyList()
        val thresholds = obj.optJSONArray("thresholds")?.let { arr ->
            (0 until arr.length()).map { arr.optInt(it) }
        } ?: emptyList()
        val workIds = obj.optJSONArray("workIds")?.let { arr ->
            (0 until arr.length()).map { arr.optString(it) }
        } ?: emptyList()
        return Task(
            id = id,
            type = runCatching { TaskType.valueOf(obj.optString("type")) }.getOrDefault(TaskType.Clip),
            title = obj.optString("title"),
            subtitle = obj.optString("subtitle").takeIf { it.isNotEmpty() && it != "null" },
            stages = stages,
            thresholds = thresholds,
            progress = obj.optDouble("progress", 0.0).toFloat(),
            status = runCatching { TaskStatus.valueOf(obj.optString("status")) }.getOrDefault(TaskStatus.Failed),
            elapsed = obj.optDouble("elapsed", 0.0),
            createdAt = obj.optLong("createdAt"),
            failReason = obj.optString("failReason").takeIf { it.isNotEmpty() && it != "null" },
            workId = obj.optString("workId").takeIf { it.isNotEmpty() && it != "null" },
            sourceId = obj.optString("sourceId").takeIf { it.isNotEmpty() && it != "null" },
            resultCount = if (obj.has("resultCount")) obj.optInt("resultCount") else null,
            promptId = obj.optString("promptId").takeIf { it.isNotEmpty() && it != "null" },
            modelId = obj.optString("modelId").takeIf { it.isNotEmpty() && it != "null" },
            workIds = workIds,
        )
    }

    private fun workJson(work: Work): JSONObject = JSONObject().apply {
        put("id", work.id)
        put("title", work.title)
        put("kind", work.kind.name)
        put("durationSec", work.durationSec)
        put("createdAt", work.createdAt)
        put("cover", work.cover)
        put("caption", JSONObject().apply {
            put("title", work.caption.title)
            put("desc", work.caption.desc)
            put("topics", JSONArray(work.caption.topics))
        })
        put("detail", JSONArray(work.detail))
        put("localPath", work.localPath)
        put("videoUrl", work.videoUrl)
    }

    private fun parseWork(obj: JSONObject?): Work? {
        if (obj == null) return null
        val id = obj.optString("id")
        if (id.isEmpty()) return null
        val captionObj = obj.optJSONObject("caption")
        val topics = captionObj?.optJSONArray("topics")?.let { arr ->
            (0 until arr.length()).map { arr.optString(it) }
        } ?: emptyList()
        val detail = obj.optJSONArray("detail")?.let { arr ->
            (0 until arr.length()).map { arr.optString(it) }
        } ?: emptyList()
        return Work(
            id = id,
            title = obj.optString("title"),
            kind = runCatching { TaskType.valueOf(obj.optString("kind")) }.getOrDefault(TaskType.Clip),
            durationSec = obj.optInt("durationSec"),
            createdAt = obj.optLong("createdAt"),
            cover = obj.optInt("cover"),
            caption = WorkCaption(
                captionObj?.optString("title") ?: "",
                captionObj?.optString("desc") ?: "",
                topics,
            ),
            detail = detail,
            localPath = obj.optString("localPath"),
            videoUrl = obj.optString("videoUrl"),
        )
    }
}
