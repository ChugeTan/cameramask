package com.cameramask.app

import android.media.Image
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.MediaMuxer
import java.io.File

/**
 * H.264 编码 + MP4 封装。
 *
 * 输入为 I420（平面 YUV 4:2:0），通过 getInputImage 写入编码器，
 * 兼容编码器要求的平面或半平面布局。
 */
class VideoEncoder(
    private val width: Int,
    private val height: Int,
    private val fps: Int,
    outFile: File,
) {

    private val codec: MediaCodec
    private val muxer: MediaMuxer
    private val bufferInfo = MediaCodec.BufferInfo()
    private var trackIndex = -1
    private var muxerStarted = false
    private var closed = false
    private var frameIndex = 0L

    init {
        require(width % 2 == 0 && height % 2 == 0) { "编码尺寸必须为偶数：${width}x${height}" }
        val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height)
        format.setInteger(
            MediaFormat.KEY_COLOR_FORMAT,
            MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible,
        )
        format.setInteger(MediaFormat.KEY_BIT_RATE, (width.toLong() * height * fps * 0.15).toInt())
        format.setInteger(MediaFormat.KEY_FRAME_RATE, fps)
        format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
        codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
        codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        codec.start()
        muxer = MediaMuxer(outFile.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
    }

    /** 写入一帧 I420（长度需 >= w*h*3/2）。presentationTimeUs 为显示时间戳。 */
    fun encode(i420: ByteArray, presentationTimeUs: Long) {
        if (closed) return
        var inIndex = codec.dequeueInputBuffer(10_000)
        var guard = 0
        while (inIndex < 0 && guard++ < 50) {
            drain(false)
            inIndex = codec.dequeueInputBuffer(10_000)
        }
        if (inIndex < 0) return  // 编码器忙，丢弃本帧

        val size = width * height * 3 / 2
        val image = codec.getInputImage(inIndex)
        if (image != null) {
            writePlanes(image, i420)
            codec.queueInputBuffer(inIndex, 0, size, presentationTimeUs, 0)
        } else {
            val buf = codec.getInputBuffer(inIndex)
            if (buf != null) {
                buf.clear()
                buf.put(i420, 0, size)
                codec.queueInputBuffer(inIndex, 0, size, presentationTimeUs, 0)
            } else {
                codec.queueInputBuffer(inIndex, 0, 0, presentationTimeUs, 0)
            }
        }
        drain(false)
        frameIndex += 1
    }

    fun frameCount(): Long = frameIndex

    private fun writePlanes(image: Image, i420: ByteArray) {
        val ySize = width * height
        val cw = (width + 1) / 2
        val ch = (height + 1) / 2
        copyPlane(i420, 0, width, image.planes[0], width, height)
        copyPlane(i420, ySize, cw, image.planes[1], cw, ch)
        copyPlane(i420, ySize + cw * ch, cw, image.planes[2], cw, ch)
    }

    private fun copyPlane(
        src: ByteArray,
        srcOffset: Int,
        srcRowStride: Int,
        plane: Image.Plane,
        w: Int,
        h: Int,
    ) {
        val buf = plane.buffer
        val rowStride = plane.rowStride
        val pixStride = plane.pixelStride
        val base = buf.position()
        for (r in 0 until h) {
            val si = srcOffset + r * srcRowStride
            val di = base + r * rowStride
            if (pixStride == 1) {
                for (c in 0 until w) buf.put(di + c, src[si + c])
            } else {
                for (c in 0 until w) buf.put(di + c * pixStride, src[si + c])
            }
        }
    }

    private fun drain(endOfStream: Boolean) {
        var guard = 0
        while (guard++ < 200) {
            val outIndex = codec.dequeueOutputBuffer(bufferInfo, 10_000)
            when {
                outIndex == MediaCodec.INFO_TRY_AGAIN_LATER -> {
                    if (!endOfStream) return
                }
                outIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    if (!muxerStarted) {
                        trackIndex = muxer.addTrack(codec.outputFormat)
                        muxer.start()
                        muxerStarted = true
                    }
                }
                outIndex >= 0 -> {
                    val out = codec.getOutputBuffer(outIndex)
                    if (out != null && bufferInfo.size > 0 && muxerStarted) {
                        out.position(bufferInfo.offset)
                        out.limit(bufferInfo.offset + bufferInfo.size)
                        muxer.writeSampleData(trackIndex, out, bufferInfo)
                    }
                    codec.releaseOutputBuffer(outIndex, false)
                    if ((bufferInfo.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return
                }
            }
        }
    }

    fun finish() {
        if (closed) return
        closed = true
        try {
            val inIndex = codec.dequeueInputBuffer(20_000)
            if (inIndex >= 0) {
                codec.queueInputBuffer(inIndex, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
            }
            drain(true)
        } catch (_: Throwable) {
            // 忽略收尾异常，保证文件仍可封装
        }
        try { codec.stop() } catch (_: Throwable) {}
        try { codec.release() } catch (_: Throwable) {}
        if (muxerStarted) {
            try { muxer.stop() } catch (_: Throwable) {}
        }
        try { muxer.release() } catch (_: Throwable) {}
    }
}
