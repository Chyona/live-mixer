package com.yihuijian.mobile.core.data.media

import android.content.ContentValues
import android.content.Context
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import android.media.MediaMetadataRetriever
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import kotlin.math.roundToInt

class MediaTools {
    data class MediaInfo(
        val durationMs: Int,
        val width: Int,
        val height: Int,
        val fps: Double,
        val hasVideo: Boolean,
        val hasAudio: Boolean,
    )

    data class TrimResult(
        val actualStartMs: Int,
        val durationMs: Int,
    )

    companion object {
        fun probe(path: String): MediaInfo? {
            val retriever = MediaMetadataRetriever()
            return try {
                retriever.setDataSource(path)
                val duration = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION)?.toLongOrNull() ?: 0L
                var width = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH)?.toIntOrNull() ?: 0
                var height = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT)?.toIntOrNull() ?: 0
                val rotation = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION)?.toIntOrNull() ?: 0
                if (rotation == 90 || rotation == 270) {
                    val tmp = width
                    width = height
                    height = tmp
                }
                val hasVideo = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_HAS_VIDEO) == "yes" || (width > 0 && height > 0)
                val hasAudio = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_HAS_AUDIO) == "yes"
                val fps = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_CAPTURE_FRAMERATE)?.toDoubleOrNull() ?: 0.0
                MediaInfo(
                    durationMs = duration.toInt().coerceAtLeast(0),
                    width = width,
                    height = height,
                    fps = fps,
                    hasVideo = hasVideo,
                    hasAudio = hasAudio,
                )
            } catch (e: Exception) {
                null
            } finally {
                runCatching { retriever.release() }
            }
        }

        fun resolutionText(info: MediaInfo?): String? {
            if (info == null || info.width <= 0 || info.height <= 0) return null
            val minSide = minOf(info.width, info.height)
            val label = when {
                minSide >= 2160 -> "4K"
                minSide >= 1440 -> "1440p"
                minSide >= 1080 -> "1080p"
                minSide >= 720 -> "720p"
                else -> "${minSide}p"
            }
            return if (info.fps >= 1.0) "$label · ${info.fps.roundToInt()}fps" else label
        }

        private fun extensionOf(file: File): String = file.extension.lowercase()

        /** 保证输入为 MP4 容器：mp4 直接复用，其余容器无转码重封装为 MP4。 */
        fun ensureMp4(input: File, outDir: File): File {
            if (extensionOf(input) == "mp4") return input
            outDir.mkdirs()
            val out = File(outDir, "source_${input.nameWithoutExtension}.mp4")
            remuxRange(input, out, 0, null)
            return out
        }

        private fun selectTracks(extractor: MediaExtractor): Pair<Int, Int> {
            var video = -1
            var audio = -1
            for (index in 0 until extractor.trackCount) {
                val mime = extractor.getTrackFormat(index).getString(MediaFormat.KEY_MIME) ?: ""
                if (mime.startsWith("video/") && video < 0) video = index
                if (mime.startsWith("audio/") && audio < 0) audio = index
            }
            return video to audio
        }

        private fun writeSamples(
            extractor: MediaExtractor,
            muxer: MediaMuxer,
            trackMap: Map<Int, Int>,
            endUs: Long,
            requireVideoStart: Boolean,
        ): TrimResult {
            val buffer = ByteBuffer.allocateDirect(2 * 1024 * 1024)
            val info = MediaCodec.BufferInfo()
            var firstUs = -1L
            var lastUs = -1L
            var written = 0
            while (true) {
                val trackIndex = extractor.sampleTrackIndex
                if (trackIndex < 0) break
                val timeUs = extractor.sampleTime
                if (timeUs < 0) break
                if (timeUs >= endUs) break
                if (firstUs < 0) firstUs = timeUs
                buffer.clear()
                val size = extractor.readSampleData(buffer, 0)
                if (size > 0) {
                    val muxerTrack = trackMap[trackIndex]
                    if (muxerTrack != null) {
                        info.offset = 0
                        info.size = size
                        info.presentationTimeUs = (timeUs - firstUs).coerceAtLeast(0)
                        val sync = (extractor.sampleFlags and MediaExtractor.SAMPLE_FLAG_SYNC) != 0
                        info.flags = if (sync) MediaCodec.BUFFER_FLAG_KEY_FRAME else 0
                        muxer.writeSampleData(muxerTrack, buffer, info)
                        written += 1
                        lastUs = timeUs
                    }
                }
                if (!extractor.advance()) break
            }
            if (written == 0) {
                throw IOException(if (requireVideoStart) "视频裁剪失败，未生成有效片段" else "未读取到有效媒体数据")
            }
            val startMs = ((firstUs.coerceAtLeast(0)) / 1000L).toInt()
            val durationMs = if (lastUs >= firstUs) ((lastUs - firstUs) / 1000L).toInt() else 0
            return TrimResult(startMs, durationMs)
        }

        /**
         * 按区间裁剪（无转码复制）。视频起点对齐到 start 之前最近的关键帧，
         * 返回实际起点与时长，调用方据此对齐字幕。
         */
        fun trimClip(input: File, startMs: Int, endMs: Int, out: File): TrimResult {
            return remuxRange(input, out, startMs, endMs)
        }

        fun remuxRange(input: File, out: File, startMs: Int, endMsMs: Int?): TrimResult {
            val extractor = MediaExtractor()
            var muxer: MediaMuxer? = null
            try {
                extractor.setDataSource(input.absolutePath)
                val (videoTrack, audioTrack) = selectTracks(extractor)
                if (videoTrack < 0) throw IOException("源文件没有视频轨道")
                val startUs = maxOf(0L, startMs * 1000L)
                val endUs = if (endMsMs == null) Long.MAX_VALUE else maxOf(startUs + 1000L, endMsMs * 1000L)

                // 先定位视频关键帧，再把音视频一起 seek 到关键帧，保证音画同时开始。
                extractor.selectTrack(videoTrack)
                if (startUs > 0) extractor.seekTo(startUs, MediaExtractor.SEEK_TO_PREVIOUS_SYNC)
                val keyframeUs = extractor.sampleTime.takeIf { it >= 0 } ?: startUs
                if (audioTrack >= 0) extractor.selectTrack(audioTrack)
                if (startUs > 0) {
                    extractor.seekTo(keyframeUs, MediaExtractor.SEEK_TO_PREVIOUS_SYNC)
                }

                out.parentFile?.mkdirs()
                if (out.exists()) out.delete()
                muxer = MediaMuxer(out.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
                val trackMap = HashMap<Int, Int>()
                trackMap[videoTrack] = muxer.addTrack(extractor.getTrackFormat(videoTrack))
                if (audioTrack >= 0) {
                    trackMap[audioTrack] = muxer.addTrack(extractor.getTrackFormat(audioTrack))
                }
                muxer.start()
                val result = writeSamples(extractor, muxer, trackMap, endUs, requireVideoStart = true)
                muxer.stop()
                return result
            } catch (e: Exception) {
                runCatching { muxer?.stop() }
                runCatching { out.delete() }
                if (e is IOException) throw e
                throw IOException(e.message ?: "媒体处理失败")
            } finally {
                runCatching { muxer?.release() }
                runCatching { extractor.release() }
            }
        }

        /** 仅提取 AAC 音轨为 M4A；非 AAC 或失败时返回 null（调用方回退上传源视频）。 */
        fun extractAudioM4a(input: File, out: File): File? {
            val extractor = MediaExtractor()
            var muxer: MediaMuxer? = null
            try {
                extractor.setDataSource(input.absolutePath)
                val (_, audioTrack) = selectTracks(extractor)
                if (audioTrack < 0) return null
                val format = extractor.getTrackFormat(audioTrack)
                val mime = format.getString(MediaFormat.KEY_MIME) ?: ""
                if (!mime.startsWith("audio/mp4a-latm")) return null
                extractor.selectTrack(audioTrack)
                extractor.seekTo(0, MediaExtractor.SEEK_TO_CLOSEST_SYNC)
                out.parentFile?.mkdirs()
                if (out.exists()) out.delete()
                muxer = MediaMuxer(out.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
                val muxerTrack = muxer.addTrack(format)
                muxer.start()
                writeSamples(extractor, muxer, mapOf(audioTrack to muxerTrack), Long.MAX_VALUE, requireVideoStart = false)
                muxer.stop()
                return out
            } catch (e: Exception) {
                runCatching { muxer?.stop() }
                runCatching { out.delete() }
                return null
            } finally {
                runCatching { muxer?.release() }
                runCatching { extractor.release() }
            }
        }

        fun saveVideoToAlbum(context: Context, file: File, displayName: String): Boolean {
            if (!file.exists() || file.length() <= 0) return false
            return try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                    val resolver = context.contentResolver
                    val values = ContentValues().apply {
                        put(MediaStore.Video.Media.DISPLAY_NAME, displayName)
                        put(MediaStore.Video.Media.MIME_TYPE, "video/mp4")
                        put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES + "/宜慧剪")
                        put(MediaStore.Video.Media.IS_PENDING, 1)
                    }
                    val uri: Uri = resolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, values)
                        ?: return false
                    resolver.openOutputStream(uri)?.use { output ->
                        file.inputStream().use { input -> input.copyTo(output) }
                    } ?: run { resolver.delete(uri, null, null); return false }
                    val done = ContentValues().apply { put(MediaStore.Video.Media.IS_PENDING, 0) }
                    resolver.update(uri, done, null, null)
                    true
                } else {
                    @Suppress("DEPRECATION")
                    val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MOVIES), "宜慧剪")
                    dir.mkdirs()
                    val target = File(dir, displayName)
                    FileOutputStream(target).use { output ->
                        file.inputStream().use { input -> input.copyTo(output) }
                    }
                    MediaScannerConnection.scanFile(context, arrayOf(target.absolutePath), arrayOf("video/mp4"), null)
                    true
                }
            } catch (e: Exception) {
                false
            }
        }
    }
}
