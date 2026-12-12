package com.cameramask.app

import android.content.ContentValues
import android.content.Context
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import kotlin.concurrent.thread

/**
 * 模式①：导入视频 -> 逐帧检测并打码 -> 按源帧率导出 MP4。
 *
 * 解码用 MediaCodec（输出 YUV_420_888），处理与合成在原生层完成，
 * 编码用 VideoEncoder（H.264 + MP4）。不按实时速度，播到结尾自动完成。
 * 检测用关键帧检测 + 帧间光流跟踪（Native.setTracking），不逐帧跑全分辨率检测。
 * 导出结果写入系统相册目录 DCIM，手机自带相册可直接查看。
 */
class VideoExporter(
    private val context: Context,
    private val onFrame: (rgba: ByteBuffer, width: Int, height: Int) -> Unit,
    private val onProgress: (percent: Int, message: String) -> Unit,
    private val onDone: (message: String) -> Unit,
    private val onError: (message: String) -> Unit,
) {

    @Volatile
    private var cancel = false
    private var worker: Thread? = null

    fun export(uri: Uri, outFile: File) {
        cancel = false
        Native.setTracking(true)
        worker = thread { run(uri, outFile) }
    }

    fun cancel() {
        cancel = true
    }

    private fun run(uri: Uri, outFile: File) {
        var extractor: MediaExtractor? = null
        var decoder: MediaCodec? = null
        var encoder: VideoEncoder? = null
        try {
            extractor = MediaExtractor()
            extractor.setDataSource(context, uri, null)
            var track = -1
            var format: MediaFormat? = null
            for (i in 0 until extractor.trackCount) {
                val f = extractor.getTrackFormat(i)
                val mime = f.getString(MediaFormat.KEY_MIME) ?: continue
                if (mime.startsWith("video/")) {
                    track = i
                    format = f
                    break
                }
            }
            if (track < 0 || format == null) {
                onError("没有找到视频轨")
                return
            }
            extractor.selectTrack(track)
            val mime = format.getString(MediaFormat.KEY_MIME)!!
            val rotation = if (format.containsKey(MediaFormat.KEY_ROTATION)) {
                format.getInteger(MediaFormat.KEY_ROTATION)
            } else {
                0
            }
            val srcFps = if (format.containsKey(MediaFormat.KEY_FRAME_RATE)) {
                format.getInteger(MediaFormat.KEY_FRAME_RATE)
            } else {
                30
            }
            val fps = if (srcFps in 1..120) srcFps else 30
            val durationUs = if (format.containsKey(MediaFormat.KEY_DURATION)) {
                format.getLong(MediaFormat.KEY_DURATION)
            } else {
                0L
            }

            decoder = MediaCodec.createDecoderByType(mime)
            decoder.configure(format, null, null, 0)
            decoder.start()

            Native.reset()

            var yBuf = ByteArray(0)
            var uBuf = ByteArray(0)
            var vBuf = ByteArray(0)
            var rgba: ByteBuffer? = null
            var i420 = ByteArray(0)
            val info = MediaCodec.BufferInfo()
            var inputDone = false
            var outputDone = false
            var frames = 0
            var lastPercent = -1

            while (!outputDone && !cancel) {
                if (!inputDone) {
                    val inIndex = decoder.dequeueInputBuffer(10_000)
                    if (inIndex >= 0) {
                        val buf = decoder.getInputBuffer(inIndex)
                        val size = if (buf != null) extractor.readSampleData(buf, 0) else -1
                        if (size < 0) {
                            decoder.queueInputBuffer(
                                inIndex, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                            )
                            inputDone = true
                        } else {
                            decoder.queueInputBuffer(inIndex, 0, size, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                    }
                }

                val outIndex = decoder.dequeueOutputBuffer(info, 10_000)
                if (outIndex >= 0) {
                    val image = decoder.getOutputImage(outIndex)
                    if (image != null) {
                        val w = image.width
                        val h = image.height
                        val planes = image.planes
                        yBuf = readPlane(planes[0].buffer, yBuf)
                        uBuf = readPlane(planes[1].buffer, uBuf)
                        vBuf = readPlane(planes[2].buffer, vBuf)

                        val swap = rotation % 180 != 0
                        val dw = if (swap) h else w
                        val dh = if (swap) w else h
                        if (encoder == null) {
                            if (dw % 2 != 0 || dh % 2 != 0) {
                                onError("视频尺寸为奇数（${dw}x${dh}），无法编码")
                                return
                            }
                            encoder = VideoEncoder(dw, dh, fps, outFile)
                            i420 = ByteArray(dw * dh * 3 / 2)
                        }
                        val need = dw * dh * 4
                        var out = rgba
                        if (out == null || out.capacity() < need) {
                            out = ByteBuffer.allocateDirect(need)
                            rgba = out
                        }
                        out.clear()

                        val faces = Native.processYuv(
                            yBuf, planes[0].rowStride,
                            uBuf, planes[1].rowStride, planes[1].pixelStride,
                            vBuf, planes[2].rowStride, planes[2].pixelStride,
                            w, h, rotation, false, info.presentationTimeUs * 1000L, out,
                        )
                        if (faces >= 0) {
                            if (Native.rgbaToI420(out, dw, dh, i420) == 0) {
                                encoder.encode(i420, info.presentationTimeUs)
                            }
                            onFrame(out, dw, dh)
                            frames += 1
                        }
                    }
                    decoder.releaseOutputBuffer(outIndex, false)
                    if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                        outputDone = true
                    }
                }

                if (durationUs > 0 && info.presentationTimeUs >= 0) {
                    val p = ((info.presentationTimeUs.toDouble() / durationUs) * 100).toInt()
                        .coerceIn(0, 100)
                    if (p != lastPercent) {
                        lastPercent = p
                        onProgress(p, "已处理 $frames 帧")
                    }
                }
            }

            encoder?.finish()
            encoder = null
            if (cancel) {
                outFile.delete()
                onError("已取消导出")
            } else {
                val dest = publishToGallery(outFile)
                outFile.delete()
                onDone("$dest（$frames 帧）")
            }
        } catch (t: Throwable) {
            onError("导出失败：${t.message}")
        } finally {
            try { decoder?.stop() } catch (_: Throwable) {}
            try { decoder?.release() } catch (_: Throwable) {}
            try { extractor?.release() } catch (_: Throwable) {}
            encoder?.finish()
            Native.setTracking(false)
        }
    }

    /** 把导出结果发布到系统相册目录 DCIM，返回相册中的最终路径。 */
    private fun publishToGallery(src: File): String {
        val dest = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DCIM), src.name)
        val resolver = context.contentResolver
        val values = ContentValues().apply {
            put(MediaStore.Video.Media.DISPLAY_NAME, src.name)
            put(MediaStore.Video.Media.MIME_TYPE, "video/mp4")
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_DCIM)
                put(MediaStore.Video.Media.IS_PENDING, 1)
            } else {
                put(MediaStore.Video.Media.DATA, dest.absolutePath)
            }
        }
        val uri = resolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, values)
            ?: throw IOException("无法在相册中创建文件")
        try {
            val out = resolver.openOutputStream(uri) ?: throw IOException("无法写入相册文件")
            out.use { src.inputStream().use { input -> input.copyTo(it) } }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                resolver.update(uri, ContentValues().apply { put(MediaStore.Video.Media.IS_PENDING, 0) }, null, null)
            } else {
                MediaScannerConnection.scanFile(context, arrayOf(dest.absolutePath), arrayOf("video/mp4"), null)
            }
        } catch (t: Throwable) {
            resolver.delete(uri, null, null)
            throw t
        }
        return dest.absolutePath
    }

    private fun readPlane(buf: ByteBuffer, reuse: ByteArray): ByteArray {
        val len = buf.remaining()
        val arr = if (reuse.size >= len) reuse else ByteArray(len)
        buf.get(arr, 0, len)
        return arr
    }
}
