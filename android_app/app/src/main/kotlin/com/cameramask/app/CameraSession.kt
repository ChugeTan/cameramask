package com.cameramask.app

import android.content.Context
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.ImageProxy
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.core.content.ContextCompat
import androidx.lifecycle.LifecycleOwner
import java.nio.ByteBuffer
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * CameraX 采集：ImageAnalysis（YUV_420_888，最新帧背压）-> 原生处理 -> RGBA。
 *
 * 旋转与镜像都交给原生层处理（rotation = imageInfo.rotationDegrees，前摄镜像）。
 */
class CameraSession(
    private val context: Context,
    private val lifecycleOwner: LifecycleOwner,
    private val onFrame: (rgba: ByteBuffer, width: Int, height: Int, timestampNs: Long) -> Unit,
    private val onError: (String) -> Unit,
) {

    private var provider: ProcessCameraProvider? = null
    private var analysis: ImageAnalysis? = null
    private val executor: ExecutorService = Executors.newSingleThreadExecutor()

    private var yBuf = ByteArray(0)
    private var uBuf = ByteArray(0)
    private var vBuf = ByteArray(0)
    private var rgba: ByteBuffer? = null

    var lensFacing: Int = CameraSelector.LENS_FACING_BACK

    fun start() {
        val future = ProcessCameraProvider.getInstance(context)
        future.addListener({
            try {
                val p = future.get()
                provider = p
                bind(p)
            } catch (t: Throwable) {
                onError("打开摄像头失败：${t.message}")
            }
        }, ContextCompat.getMainExecutor(context))
    }

    fun switchLens() {
        lensFacing = if (lensFacing == CameraSelector.LENS_FACING_BACK) {
            CameraSelector.LENS_FACING_FRONT
        } else {
            CameraSelector.LENS_FACING_BACK
        }
        provider?.let { bind(it) }
    }

    private fun bind(p: ProcessCameraProvider) {
        val a = ImageAnalysis.Builder()
            .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
            .build()
        a.setAnalyzer(executor) { image -> analyze(image) }
        val selector = CameraSelector.Builder().requireLensFacing(lensFacing).build()
        try {
            p.unbindAll()
            p.bindToLifecycle(lifecycleOwner, selector, a)
            analysis = a
            Native.reset()
        } catch (t: Throwable) {
            onError("绑定摄像头失败：${t.message}")
        }
    }

    private fun analyze(image: ImageProxy) {
        try {
            val w = image.width
            val h = image.height
            if (w <= 0 || h <= 0) return
            val planes = image.planes
            yBuf = readPlane(planes[0].buffer, yBuf)
            uBuf = readPlane(planes[1].buffer, uBuf)
            vBuf = readPlane(planes[2].buffer, vBuf)

            val rotation = image.imageInfo.rotationDegrees
            val swap = rotation % 180 != 0
            val dw = if (swap) h else w
            val dh = if (swap) w else h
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
                w, h, rotation, lensFacing == CameraSelector.LENS_FACING_FRONT,
                image.imageInfo.timestamp, out,
            )
            if (faces < 0) return
            onFrame(out, dw, dh, image.imageInfo.timestamp)
        } catch (t: Throwable) {
            onError("帧处理失败：${t.message}")
        } finally {
            image.close()
        }
    }

    private fun readPlane(buf: ByteBuffer, reuse: ByteArray): ByteArray {
        val len = buf.remaining()
        val arr = if (reuse.size >= len) reuse else ByteArray(len)
        buf.get(arr, 0, len)
        return arr
    }

    fun stop() {
        try {
            provider?.unbindAll()
        } catch (_: Throwable) {
        }
        analysis = null
    }

    fun shutdown() {
        stop()
        executor.shutdown()
    }
}
