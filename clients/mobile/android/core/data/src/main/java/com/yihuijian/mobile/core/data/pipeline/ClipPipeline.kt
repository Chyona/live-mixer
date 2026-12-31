package com.yihuijian.mobile.core.data.pipeline

import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.media.MediaTools
import com.yihuijian.mobile.core.data.net.CancelFlag
import com.yihuijian.mobile.core.data.net.CapCutCaptionInfo
import com.yihuijian.mobile.core.data.net.CapCutCaptionStyle
import com.yihuijian.mobile.core.data.net.CapCutClient
import com.yihuijian.mobile.core.data.net.CapCutVideoInfo
import com.yihuijian.mobile.core.data.net.GatewayClient
import com.yihuijian.mobile.core.data.net.LlmException
import com.yihuijian.mobile.core.data.net.LlmParseException
import com.yihuijian.mobile.core.data.net.LlmSelection
import com.yihuijian.mobile.core.data.net.Utterance
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import kotlin.math.roundToInt
import kotlin.random.Random

class PipelineException(message: String) : Exception(message)

data class GeneratedClip(
    val title: String,
    val description: String,
    val topics: List<String>,
    val filePath: String,
    val videoUrl: String,
    val durationSec: Int,
    val batchIndex: Int,
    val batchTotal: Int,
)

data class ClipJobRequest(
    val taskId: String,
    val sourceTitle: String,
    val sourcePath: String,
    val sourceDurationSec: Int,
    val promptName: String,
    val promptText: String,
    val modelId: String,
    val targetCount: Int,
    val apiKey: String,
    val workDir: File,
    val worksDir: File,
)

class ClipPipeline(
    private val request: ClipJobRequest,
    private val emit: (Float, String) -> Unit,
) {
    private data class ClipRange(val startMs: Int, val endMs: Int)

    private data class Project(
        val ranges: List<ClipRange>,
        val captions: List<Utterance>,
        val title: String,
        val description: String,
        val topics: List<String>,
    )

    private data class Piece(
        val file: File,
        val startMs: Int,
        val endMs: Int,
        val durationMs: Int,
    )

    suspend fun run(cancel: CancelFlag): List<GeneratedClip> {
        val sourceFile = File(request.sourcePath)
        if (!sourceFile.exists()) throw PipelineException("源视频文件不存在：${request.sourcePath}")

        emit(1f, "准备源视频…")
        val mp4 = try {
            withContext(Dispatchers.IO) { MediaTools.ensureMp4(sourceFile, request.workDir) }
        } catch (e: Exception) {
            throw PipelineException("准备完整 MP4 失败：${e.message ?: "未知错误"}")
        }
        emit(2f, "源视频：${request.sourceTitle}（${formatMs(request.sourceDurationSec * 1000)}）")

        val sourceInfo = withContext(Dispatchers.IO) { MediaTools.probe(mp4.absolutePath) }
        val durationMs = sourceInfo?.durationMs?.takeIf { it > 0 } ?: (request.sourceDurationSec * 1000)
        validateClipCount(durationMs, request.targetCount)

        cancel.throwIfCancelled()
        emit(4f, "提取音频…")
        val audioFile = withContext(Dispatchers.IO) {
            MediaTools.extractAudioM4a(mp4, File(request.workDir, "audio.m4a"))
        }
        val uploadPath = audioFile ?: mp4
        if (audioFile != null) {
            emit(5f, "已提取 AAC 音频（${formatBytes(audioFile.length())}）")
        } else {
            emit(5f, "未能单独提取音频，将上传源视频用于识别")
        }
        cancel.throwIfCancelled()
        emit(8f, "上传音频到剪映小助手…")
        val audioUrl = try {
            withContext(Dispatchers.IO) { CapCutClient.uploadFile(uploadPath.absolutePath, request.apiKey, cancel) }
        } catch (e: Exception) {
            if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
            throw PipelineException("上传音频失败：${e.message ?: "未知错误"}")
        }
        cancel.throwIfCancelled()
        emit(10f, "音频已上传，提交 ASR 识别任务…")
        val asrTaskId = try {
            GatewayClient.asrSubmit(audioUrl, request.apiKey, cancel = cancel)
        } catch (e: LlmException) {
            throw PipelineException(e.message ?: "ASR 提交失败")
        }
        emit(11f, "ASR 任务已提交：$asrTaskId")
        val transcript = try {
            GatewayClient.asrPoll(asrTaskId, request.apiKey, cancel = cancel) { waiting ->
                emit(14f, waiting)
            }
        } catch (e: LlmException) {
            throw PipelineException(e.message ?: "ASR 识别失败")
        }

        val utterances = transcript.utterances.filter { it.endMs > it.startMs }
        if (utterances.isEmpty()) {
            throw PipelineException("转写结果中没有可用于选片的语句。")
        }
        val asrDurationMs = utterances.last().endMs
        val targetTotal = maxOf(1, minOf(request.targetCount.coerceAtLeast(1), utterances.size))
        val chunks = buildChunks(utterances, targetTotal)
        if (chunks.isEmpty()) throw PipelineException("转写结果中没有可用于选片的语句。")
        emit(
            35f,
            "ASR 转写完成，共 ${utterances.size} 句 · ${formatMs(asrDurationMs)}",
        )
        emit(
            36f,
            "切分为 ${chunks.size} 个时间窗，计划生成 ${chunks.size} 条成片",
        )

        val projects = ArrayList<Project>()
        val chunkCount = chunks.size
        for ((chunkIndex, chunk) in chunks.withIndex()) {
            cancel.throwIfCancelled()
            val chunkStart = chunk.first().startMs
            val chunkEnd = chunk.last().endMs
            val baseProgress = 38f + 30f * chunkIndex / chunkCount
            emit(
                baseProgress,
                "正在分析第 ${chunkIndex + 1}/$chunkCount 条成片（${formatMs(chunkStart)} - ${formatMs(chunkEnd)}）",
            )
            var result: LlmSelection
            try {
                result = GatewayClient.selectProject(
                    key = request.apiKey,
                    modelId = request.modelId,
                    systemPrompt = request.promptText,
                    segments = chunk,
                    strictJson = false,
                    cancel = cancel,
                    onStatus = { status -> emit(baseProgress, status) },
                )
            } catch (e: LlmParseException) {
                emit(baseProgress, "首次输出无法解析，正在用严格模式重试…")
                try {
                    result = GatewayClient.selectProject(
                        key = request.apiKey,
                        modelId = request.modelId,
                        systemPrompt = request.promptText,
                        segments = chunk,
                        strictJson = true,
                        cancel = cancel,
                        onStatus = { status -> emit(baseProgress, status) },
                    )
                } catch (retryError: LlmException) {
                    throw PipelineException(
                        "第 ${chunkIndex + 1}/$chunkCount 条成片选片失败：${retryError.message ?: "未知错误"}",
                    )
                }
            } catch (e: LlmException) {
                throw PipelineException(
                    "第 ${chunkIndex + 1}/$chunkCount 条成片选片失败：${e.message ?: "未知错误"}",
                )
            }

            if (result.indices.isEmpty()) {
                emit(baseProgress + 1f, "该段没有符合提示词的片段，跳过")
                continue
            }
            val pickedIndices = LinkedHashSet<Int>()
            for (index in result.indices) {
                if (index in chunk.indices && chunk[index].endMs > chunk[index].startMs) {
                    pickedIndices.add(index)
                }
            }
            if (pickedIndices.isEmpty()) {
                emit(baseProgress + 1f, "该段没有有效的裁剪区间，跳过")
                continue
            }
            val orderedIndices = pickedIndices.sorted()
            val selected = orderedIndices.map { chunk[it] }
            val ranges = mergeRanges(orderedIndices.map { ClipRange(chunk[it].startMs, chunk[it].endMs) })
            if (ranges.isEmpty()) {
                emit(baseProgress + 1f, "该段没有有效的裁剪区间，跳过")
                continue
            }
            val project = Project(
                ranges = ranges,
                captions = selected,
                title = sanitizeTitle(result.title),
                description = sanitizeDescription(result.description),
                topics = sanitizeTopics(result.topics),
            )
            projects.add(project)
            val totalRangeMs = ranges.sumOf { it.endMs - it.startMs }
            emit(
                38f + 30f * (chunkIndex + 1) / chunkCount,
                "第 ${chunkIndex + 1}/$chunkCount 条成片已选出：${project.title.ifEmpty { "直播切片" }}" +
                    "（${ranges.size} 段，共 ${formatMs(totalRangeMs)}）",
            )
        }
        if (projects.isEmpty()) {
            throw PipelineException("AI 没有选出可用的切片，请更换提示词后重试。")
        }

        val results = ArrayList<GeneratedClip>()
        val projectCount = projects.size
        for ((projectIndex, project) in projects.withIndex()) {
            cancel.throwIfCancelled()
            val base = 70f + 30f * projectIndex / projectCount
            val span = 30f / projectCount
            val sub = { fraction: Float, log: String ->
                emit((base + span * fraction).coerceIn(0f, 99.5f), log)
            }
            val displayTitle = project.title.ifEmpty { "直播切片" }
            sub(0.02f, "生成第 ${projectIndex + 1}/$projectCount 条成片：$displayTitle")

            val timedCaptions = project.captions.flatMap { Captioner.splitUtterance(it, Captioner.MAX_CHARS) }
            val pieces = ArrayList<Piece>()
            project.ranges.forEachIndexed { rangeIndex, range ->
                cancel.throwIfCancelled()
                val clipFile = File(request.workDir, "clip_${projectIndex + 1}_${rangeIndex + 1}.mp4")
                sub(
                    0.03f + 0.09f * rangeIndex / project.ranges.size,
                    "裁剪第 ${rangeIndex + 1}/${project.ranges.size} 段 · ${formatMs(range.startMs)} - ${formatMs(range.endMs)}",
                )
                val trim = try {
                    withContext(Dispatchers.IO) { MediaTools.trimClip(mp4, range.startMs, range.endMs, clipFile) }
                } catch (e: Exception) {
                    throw PipelineException("第 ${projectIndex + 1} 条成片裁剪失败：${e.message ?: "未知错误"}")
                }
                val info = withContext(Dispatchers.IO) { MediaTools.probe(clipFile.absolutePath) }
                val durationMs = (info?.durationMs?.takeIf { it > 0 }
                    ?: (range.endMs - trim.actualStartMs)).coerceAtLeast(1)
                pieces.add(Piece(clipFile, trim.actualStartMs, trim.actualStartMs + durationMs, durationMs))
            }

            val videos = ArrayList<CapCutVideoInfo>()
            var offsetMs = 0L
            pieces.forEachIndexed { pieceIndex, piece ->
                cancel.throwIfCancelled()
                sub(
                    0.12f + 0.16f * pieceIndex / pieces.size,
                    "上传第 ${pieceIndex + 1}/${pieces.size} 个切片",
                )
                val clipUrl = try {
                    withContext(Dispatchers.IO) {
                        CapCutClient.uploadFile(piece.file.absolutePath, request.apiKey, cancel)
                    }
                } catch (e: Exception) {
                    if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                    throw PipelineException("第 ${projectIndex + 1} 条成片上传切片失败：${e.message ?: "未知错误"}")
                }
                videos.add(CapCutVideoInfo(clipUrl, offsetMs * 1000L, (offsetMs + piece.durationMs) * 1000L))
                offsetMs += piece.durationMs
            }

            val captions = buildCaptions(pieces, timedCaptions)
            val style = Captioner.STYLES[Random.nextInt(Captioner.STYLES.size)]

            cancel.throwIfCancelled()
            sub(0.30f, "新建 ${OutputSpec.WIDTH}×${OutputSpec.HEIGHT} 工程")
            val draftUrl: String
            try {
                draftUrl = withContext(Dispatchers.IO) {
                    CapCutClient.createDraft(OutputSpec.WIDTH, OutputSpec.HEIGHT, cancel).first
                }
            } catch (e: Exception) {
                if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                throw PipelineException("创建草稿失败：${e.message ?: "未知错误"}")
            }
            sub(0.38f, "写入主视频轨（${videos.size} 个片段）")
            try {
                withContext(Dispatchers.IO) { CapCutClient.addVideos(draftUrl, videos, 1.0, 1.0, cancel) }
            } catch (e: Exception) {
                if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                throw PipelineException("写入主视频轨失败：${e.message ?: "未知错误"}")
            }
            if (captions.isNotEmpty()) {
                sub(0.44f, "写入字幕（${captions.size} 条 · ${style.font}）")
                try {
                    withContext(Dispatchers.IO) {
                        CapCutClient.addCaptions(
                            draftUrl,
                            captions,
                            CapCutCaptionStyle(
                                font = style.font,
                                fontSize = style.fontSize,
                                textColor = style.textColor,
                                borderColor = style.borderColor,
                                inAnimation = style.inAnimation,
                                transformX = 0.0,
                                transformY = -800.0,
                            ),
                            cancel,
                        )
                    }
                } catch (e: Exception) {
                    if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                    throw PipelineException("写入字幕失败：${e.message ?: "未知错误"}")
                }
            }

            cancel.throwIfCancelled()
            sub(0.50f, "提交云端合成…")
            try {
                withContext(Dispatchers.IO) { CapCutClient.genVideo(draftUrl, request.apiKey, cancel) }
            } catch (e: Exception) {
                if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                throw PipelineException("提交云端合成失败：${e.message ?: "未知错误"}")
            }
            val videoUrl = try {
                CapCutClient.awaitVideo(draftUrl, cancel) { percent ->
                    sub(0.55f + 0.35f * percent / 100f, "云端合成中：$percent%")
                }
            } catch (e: Exception) {
                if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                if (e is kotlinx.coroutines.CancellationException) throw e
                throw PipelineException("云端合成失败：${e.message ?: "未知错误"}")
            }

            cancel.throwIfCancelled()
            sub(0.92f, "下载成片…")
            request.worksDir.mkdirs()
            val dest = File(request.worksDir, "work_${request.taskId}_${projectIndex + 1}_${System.currentTimeMillis()}.mp4")
            try {
                withContext(Dispatchers.IO) { CapCutClient.downloadVideo(videoUrl, dest, cancel) }
            } catch (e: Exception) {
                if (e is com.yihuijian.mobile.core.data.net.CancelledException) throw e
                throw PipelineException("下载成片失败：${e.message ?: "未知错误"}")
            }
            val workInfo = withContext(Dispatchers.IO) { MediaTools.probe(dest.absolutePath) }
            val durationSec = (workInfo?.durationMs?.takeIf { it > 0 }?.let { (it / 1000.0).roundToInt() }
                ?: (offsetMs / 1000L).toInt()).coerceAtLeast(1)
            val clip = GeneratedClip(
                title = displayTitle,
                description = project.description,
                topics = project.topics,
                filePath = dest.absolutePath,
                videoUrl = videoUrl,
                durationSec = durationSec,
                batchIndex = projectIndex + 1,
                batchTotal = projectCount,
            )
            results.add(clip)
            sub(0.99f, "第 ${projectIndex + 1}/$projectCount 条成片已生成：$displayTitle · ${formatSec(durationSec)}")
        }
        emit(100f, "全部成片已生成（${results.size} 条）")
        return results
    }

    private fun validateClipCount(durationMs: Int, target: Int) {
        if (durationMs <= 0 || target <= 0) return
        val minAllowed = clipMinCount(durationMs)
        val maxAllowed = clipMaxCount(durationMs)
        if (target < minAllowed || target > maxAllowed) {
            throw PipelineException(
                "素材时长 ${formatMs(durationMs)}，成片数量需在 $minAllowed–$maxAllowed 条之间：" +
                    "每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。",
            )
        }
    }

    private fun buildCaptions(pieces: List<Piece>, timedCaptions: List<TimedCaption>): List<CapCutCaptionInfo> {
        val captions = ArrayList<CapCutCaptionInfo>()
        var captionOffsetMs = 0L
        var previousEndUs = -1L
        for (piece in pieces) {
            val rangeStart = piece.startMs
            val rangeEnd = piece.endMs
            val rangeEndUs = (captionOffsetMs + piece.durationMs) * 1000L
            for (timed in timedCaptions) {
                val captionStart = maxOf(timed.startMs, rangeStart)
                val captionEnd = minOf(timed.endMs, rangeEnd)
                if (captionEnd - captionStart < 50) continue
                var startUs = (captionOffsetMs + (captionStart - rangeStart)) * 1000L
                val endUs = minOf((captionOffsetMs + (captionEnd - rangeStart)) * 1000L, rangeEndUs)
                if (previousEndUs >= 0 && startUs < previousEndUs) startUs = previousEndUs
                if (endUs - startUs < 50 * 1000L) continue
                captions.add(CapCutCaptionInfo(startUs, endUs, timed.text))
                previousEndUs = endUs
            }
            captionOffsetMs += piece.durationMs
        }
        return captions
    }

    companion object {
        private const val MIN_CLIP_MATERIAL_MS = 5 * 60 * 1000
        private const val MAX_CLIP_MATERIAL_MS = 60 * 60 * 1000
        private const val CHUNK_SPLIT_SEARCH_MS = 5 * 60 * 1000
        private const val RANGE_MERGE_GAP_MS = 500

        fun clipMinCount(durationMs: Int): Int {
            if (durationMs <= 0) return 1
            return maxOf(1, (durationMs + MAX_CLIP_MATERIAL_MS - 1) / MAX_CLIP_MATERIAL_MS)
        }

        fun clipMaxCount(durationMs: Int): Int {
            if (durationMs <= 0) return 100
            return maxOf(1, durationMs / MIN_CLIP_MATERIAL_MS)
        }

        private fun endsWithSentenceEnd(text: String): Boolean {
            var trimmed = text.trim()
            val trailing = "”’」』）)》】\"'"
            while (trimmed.isNotEmpty() && trailing.indexOf(trimmed.last()) >= 0) {
                trimmed = trimmed.dropLast(1)
            }
            if (trimmed.isEmpty()) return false
            return "。！？.!?".indexOf(trimmed.last()) >= 0
        }

        private fun splitIndexNear(
            utterances: List<Utterance>,
            targetMs: Int,
            searchFrom: Int,
            searchRadiusMs: Int,
        ): Int {
            var periodSplit = 0
            var periodDistance = searchRadiusMs + 1
            var nearestSplit = maxOf(1, searchFrom)
            var nearestDistance = -1
            val start = maxOf(1, searchFrom)
            for (index in start until utterances.size) {
                val boundaryDistance = kotlin.math.abs(utterances[index].startMs - targetMs)
                if (nearestDistance < 0 || boundaryDistance < nearestDistance) {
                    nearestDistance = boundaryDistance
                    nearestSplit = index
                }
                if (!endsWithSentenceEnd(utterances[index - 1].text)) continue
                val distance = kotlin.math.abs(utterances[index - 1].endMs - targetMs)
                if (distance <= searchRadiusMs && (periodSplit == 0 || distance < periodDistance)) {
                    periodDistance = distance
                    periodSplit = index
                }
            }
            return if (periodSplit > 0) periodSplit else nearestSplit
        }

        fun buildChunks(utterances: List<Utterance>, chunkCount: Int): List<List<Utterance>> {
            val chunks = ArrayList<List<Utterance>>()
            if (utterances.isEmpty()) return chunks
            val asrDurationMs = utterances.last().endMs
            val count = maxOf(1, minOf(chunkCount, utterances.size))
            if (count <= 1) {
                chunks.add(utterances)
                return chunks
            }
            val windowMs = asrDurationMs / maxOf(1, count)
            val searchRadiusMs = minOf(CHUNK_SPLIT_SEARCH_MS, maxOf(1000, windowMs / 10))
            var previousSplit = 0
            for (index in 1 until count) {
                val targetMs = asrDurationMs * index / count
                val maxSplit = utterances.size - (count - index)
                var split = splitIndexNear(utterances, targetMs, previousSplit + 1, searchRadiusMs)
                split = maxOf(previousSplit + 1, minOf(split, maxSplit))
                if (split > previousSplit) chunks.add(utterances.subList(previousSplit, split).toList())
                previousSplit = split
            }
            if (previousSplit < utterances.size) chunks.add(utterances.subList(previousSplit, utterances.size).toList())
            return chunks
        }

        private fun mergeRanges(ranges: List<ClipRange>): List<ClipRange> {
            val merged = ArrayList<ClipRange>()
            if (ranges.isEmpty()) return merged
            var current = ranges[0]
            for (index in 1 until ranges.size) {
                val next = ranges[index]
                val gap = next.startMs - current.endMs
                if (next.startMs >= current.startMs && gap <= RANGE_MERGE_GAP_MS) {
                    current = ClipRange(current.startMs, maxOf(current.endMs, next.endMs))
                    continue
                }
                merged.add(current)
                current = next
            }
            merged.add(current)
            return merged
        }

        private fun truncateUtf16(text: String, maxUnits: Int): String {
            if (text.length <= maxUnits) return text
            val builder = StringBuilder()
            var units = 0
            var index = 0
            while (index < text.length) {
                val cp = text.codePointAt(index)
                val chars = Character.charCount(cp)
                if (units + chars > maxUnits) break
                builder.appendCodePoint(cp)
                units += chars
                index += chars
            }
            return builder.toString()
        }

        fun sanitizeTitle(raw: String): String {
            val title = truncateUtf16(raw.trim(), 12)
            return if (title.length >= 2) title else ""
        }

        fun sanitizeDescription(raw: String): String = truncateUtf16(raw.trim(), 128)

        fun sanitizeTopics(raw: List<String>): List<String> {
            val topics = ArrayList<String>()
            val seen = HashSet<String>()
            for (item in raw) {
                var topic = item.trim()
                while (topic.startsWith("#") || topic.startsWith("＃")) {
                    topic = topic.substring(1).trim()
                }
                if (topic.isEmpty()) continue
                topic = truncateUtf16(topic, 12)
                if (topic.length < 2 || seen.contains(topic)) continue
                seen.add(topic)
                topics.add(topic)
                if (topics.size >= 6) break
            }
            return topics
        }

        fun formatMs(ms: Int): String {
            val totalSec = ms.coerceAtLeast(0) / 1000
            val h = totalSec / 3600
            val m = (totalSec % 3600) / 60
            val s = totalSec % 60
            return if (h > 0) String.format("%02d:%02d:%02d", h, m, s) else String.format("%02d:%02d", m, s)
        }

        fun formatSec(sec: Int): String = formatMs(sec * 1000)

        fun formatBytes(bytes: Long): String = when {
            bytes >= 1024 * 1024 -> String.format("%.1f MB", bytes / (1024.0 * 1024.0))
            bytes >= 1024 -> String.format("%.0f KB", bytes / 1024.0)
            else -> "$bytes B"
        }
    }
}
