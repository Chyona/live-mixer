package com.yihuijian.mobile.core.data

enum class Tab(val label: String) {
    Home("首页"),
    Works("成片"),
    Tasks("任务"),
    Profile("我的"),
}

sealed interface Route {
    data object SourceLibrary : Route
    data object Create : Route
    data object Oral : Route
    data object Digital : Route
    data object Mixcut : Route
    data class Progress(val taskId: String) : Route
    data class WorkDetail(val workId: String) : Route
}

enum class TaskType(val label: String, val pageTitle: String) {
    Clip("直播切片", "一键成片"),
    Oral("智能口播", "智能口播"),
    Digital("数字人", "数字人口播"),
    Mixcut("智能混剪", "智能混剪"),
}

enum class SourceKind { Live, Local }

enum class SourceStatus { Connecting, Recording, Ready }

data class Source(
    val id: String,
    val title: String,
    val kind: SourceKind,
    val status: SourceStatus,
    val progress: Float,
    val duration: String? = null,
    val durationSec: Int? = null,
    val resolution: String? = null,
    val createdAt: Long,
    val cover: Int,
)

data class WorkCaption(
    val title: String,
    val desc: String,
    val topics: List<String>,
)

data class Work(
    val id: String,
    val title: String,
    val kind: TaskType,
    val durationSec: Int,
    val createdAt: Long,
    val cover: Int,
    val caption: WorkCaption,
    val detail: List<String>,
)

enum class TaskStatus { Queued, Running, Done, Failed }

data class TaskStage(
    val label: String,
    val logs: List<String>,
)

data class Task(
    val id: String,
    val type: TaskType,
    val title: String,
    val subtitle: String? = null,
    val stages: List<TaskStage>,
    val thresholds: List<Int>,
    val progress: Float,
    val status: TaskStatus,
    val elapsed: Double,
    val createdAt: Long,
    val failReason: String? = null,
    val workId: String? = null,
    val sourceId: String? = null,
    val resultCount: Int? = null,
)

data class ToastMessage(
    val id: Long,
    val message: String,
    val actionLabel: String? = null,
    val action: (() -> Unit)? = null,
)

data class AppState(
    val apiKey: String? = null,
    val tab: Tab = Tab.Home,
    val stack: List<Route> = emptyList(),
    val sources: List<Source>,
    val works: List<Work>,
    val tasks: List<Task>,
    val toast: ToastMessage? = null,
)

data class PromptOption(val id: String, val name: String, val desc: String)

data class ModelOption(val id: String, val name: String, val desc: String)

data class OralTemplate(
    val id: String,
    val name: String,
    val desc: String,
    val available: Boolean,
    val accent: Long,
)

data class AvatarOption(
    val id: String,
    val name: String,
    val initial: String,
    val from: Long,
    val to: Long,
)

data class DigitalVoice(
    val id: String,
    val name: String,
    val tag: String,
    val desc: String,
)

data class MixcutVoice(
    val id: String,
    val name: String,
    val lang: String,
    val gender: String,
    val scene: String,
)

data class GeneratedPreset(
    val titles: List<String>,
    val captions: List<WorkCaption>,
    val durationSec: List<Int>,
    val detail: (Int?) -> List<String>,
)

object Api {
    const val ADDRESS = "https://api.jcaigc.cn/v1"
    const val KEY_URL = "https://jcaigc.cn"
}

object OutputSpec {
    const val RATIO = "9:16"
    const val RESOLUTION = "1080 × 1920"
    const val LABEL = "9:16 竖屏"
}

object Covers {
    val gradients: List<Pair<Long, Long>> = listOf(
        0xFF2A3766 to 0xFF0F1324,
        0xFF3A2A5E to 0xFF110F1F,
        0xFF1E4A44 to 0xFF0D1A1B,
        0xFF4A3322 to 0xFF14100D,
        0xFF233A5C to 0xFF0E1522,
        0xFF3C2A4A to 0xFF120E17,
    )

    fun colors(index: Int): Pair<Long, Long> = gradients[index.mod(gradients.size)]
}
