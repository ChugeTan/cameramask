package com.cameramask.app

import android.Manifest
import android.content.pm.PackageManager
import android.net.Uri
import android.opengl.GLSurfaceView
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.view.View
import android.widget.Button
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import java.io.File
import java.nio.ByteBuffer
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * 两种使用模式：
 *   ① 导入视频 -> 逐帧检测并打码 -> 导出 MP4
 *   ② 摄像头实时预览 + 实时打码；录像必须由用户显式开始
 *
 * 隐私：不申请麦克风；不保存人脸 embedding；不记录原始帧；录像与导出都显式触发。
 */
class MainActivity : AppCompatActivity() {

    private enum class Mode { IDLE, CAMERA, EXPORT }

    private lateinit var statusView: TextView
    private lateinit var previewView: GLSurfaceView
    private lateinit var renderer: FrameRenderer
    private lateinit var panel: ParamsPanel
    private lateinit var progress: ProgressBar
    private lateinit var btnRecord: Button
    private lateinit var btnMask: Button

    private val ui = Handler(Looper.getMainLooper())
    private var camera: CameraSession? = null
    private var exporter: VideoExporter? = null
    private var encoder: VideoEncoder? = null
    private var i420 = ByteArray(0)
    private var recFrames = 0L
    private var recFile: File? = null
    private var lastW = 0
    private var lastH = 0
    private var mode = Mode.IDLE

    private val pickVideo = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) startExport(uri)
    }

    private val pickParams = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) importParams(uri)
    }

    private val requestCamera =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            if (granted) startCamera() else toast(getString(R.string.msg_no_camera_permission))
        }

    private var pendingExportUri: Uri? = null

    // Android 9 及以下写入相册（DCIM）需要存储权限；Android 10 起经 MediaStore 写入无需权限。
    private val requestStorage =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            val uri = pendingExportUri
            pendingExportUri = null
            if (granted) {
                if (uri != null) startExport(uri)
            } else {
                toast(getString(R.string.msg_no_storage_permission))
            }
        }

    private val statusTick = object : Runnable {
        override fun run() {
            if (mode != Mode.CAMERA) return
            setStatus(
                "摄像头实时打码 | ${lastW}x${lastH} | 人脸 ${Native.faceCount()} | " +
                    "粒子 ${Native.e0Count()}+${Native.e1Count()} | " +
                    "遮蔽 ${if (Native.lastMasked()) "开" else "关"} | " +
                    "录像 ${if (encoder != null) "开" else "关"}",
            )
            ui.postDelayed(this, 500)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        statusView = findViewById(R.id.status)
        previewView = findViewById(R.id.preview)
        progress = findViewById(R.id.progress)
        btnRecord = findViewById(R.id.btn_record)
        btnMask = findViewById(R.id.btn_mask)

        renderer = FrameRenderer()
        previewView.setEGLContextClientVersion(2)
        previewView.setRenderer(renderer)
        previewView.renderMode = GLSurfaceView.RENDERMODE_WHEN_DIRTY

        val err = initNative()
        if (err.isNotEmpty()) {
            setStatus("初始化失败：$err")
            toast(err)
            return
        }

        panel = ParamsPanel(this, findViewById(R.id.panel_container))
        panel.onImportParams = { pickParams.launch(arrayOf("application/json", "text/plain", "*/*")) }
        panel.onExportParams = { exportParams() }
        panel.refresh()

        findViewById<Button>(R.id.btn_import).setOnClickListener {
            pickVideo.launch(arrayOf("video/*"))
        }
        findViewById<Button>(R.id.btn_camera).setOnClickListener { startCamera() }
        btnRecord.setOnClickListener { toggleRecord() }
        findViewById<Button>(R.id.btn_switch_cam).setOnClickListener { camera?.switchLens() }
        btnMask.setOnClickListener { toggleMask() }
        findViewById<Button>(R.id.btn_simple).setOnClickListener { panel.showSimple() }
        findViewById<Button>(R.id.btn_expert).setOnClickListener { panel.showExpert() }

        setStatus(getString(R.string.status_idle))
    }

    private fun initNative(): String = try {
        Native.nativeInit(
            readAsset("face_detection_yunet_2026may.onnx"),
            readAssetText("yunet_calibration.json"),
            readAsset("fx_digital_noise_01_d.gray"),
            readAssetText("default_params.json"),
            readAssetText("presets.json"),
        )
    } catch (t: Throwable) {
        "初始化异常：${t.message}"
    }

    private fun readAsset(name: String): ByteArray =
        assets.open(name).use { it.readBytes() }

    private fun readAssetText(name: String): String =
        assets.open(name).use { it.readBytes().toString(Charsets.UTF_8) }

    // ---------------- 模式②：摄像头实时打码 ----------------

    private fun startCamera() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            requestCamera.launch(Manifest.permission.CAMERA)
            return
        }
        stopExport()
        if (camera == null) {
            camera = CameraSession(
                this,
                this,
                { rgba, w, h, _ -> onCameraFrame(rgba, w, h) },
                { msg -> ui.post { setStatus(msg) } },
            )
        }
        camera!!.start()
        mode = Mode.CAMERA
        setStatus("摄像头实时打码中（录像需点击「开始录像」）")
        ui.post(statusTick)
    }

    private fun stopCamera() {
        camera?.stop()
    }

    private fun onCameraFrame(rgba: ByteBuffer, width: Int, height: Int) {
        lastW = width
        lastH = height
        renderer.submit(rgba, width, height)
        previewView.requestRender()

        val enc = encoder ?: return
        val need = width * height * 3 / 2
        if (i420.size < need) i420 = ByteArray(need)
        if (Native.rgbaToI420(rgba, width, height, i420) == 0) {
            enc.encode(i420, recFrames * 1_000_000L / 30L)
            recFrames += 1
        }
    }

    private fun toggleRecord() {
        if (encoder != null) {
            stopRecording()
            return
        }
        if (mode != Mode.CAMERA || lastW <= 0 || lastH <= 0) {
            toast(getString(R.string.msg_no_frame))
            return
        }
        if (lastW % 2 != 0 || lastH % 2 != 0) {
            toast("画面尺寸为奇数（${lastW}x${lastH}），无法编码")
            return
        }
        val dir = getExternalFilesDir(Environment.DIRECTORY_MOVIES) ?: filesDir
        val file = File(dir, "rec_${timestamp()}.mp4")
        try {
            encoder = VideoEncoder(lastW, lastH, 30, file)
        } catch (t: Throwable) {
            encoder = null
            setStatus("无法开始录像：${t.message}")
            return
        }
        recFrames = 0
        recFile = file
        btnRecord.text = getString(R.string.btn_record_stop)
        setStatus("录像中：${file.absolutePath}")
    }

    private fun stopRecording() {
        val enc = encoder ?: return
        encoder = null
        try {
            enc.finish()
        } catch (_: Throwable) {
        }
        btnRecord.text = getString(R.string.btn_record)
        setStatus("录像已保存：${recFile?.absolutePath}（${recFrames} 帧）")
    }

    // ---------------- 模式①：导入视频并导出 ----------------

    private fun startExport(uri: Uri) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.WRITE_EXTERNAL_STORAGE) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            pendingExportUri = uri
            requestStorage.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            return
        }
        stopRecording()
        stopCamera()
        val dir = getExternalFilesDir(Environment.DIRECTORY_MOVIES) ?: filesDir
        val file = File(dir, "masked_${timestamp()}.mp4")
        progress.visibility = View.VISIBLE
        progress.progress = 0
        mode = Mode.EXPORT
        setStatus("导出中…")
        val ex = VideoExporter(
            this,
            { rgba, w, h ->
                renderer.submit(rgba, w, h)
                previewView.requestRender()
            },
            { p, msg -> ui.post { progress.progress = p; setStatus("导出中：$msg") } },
            { msg ->
                ui.post {
                    progress.visibility = View.GONE
                    mode = Mode.IDLE
                    setStatus("导出完成：$msg")
                }
            },
            { msg ->
                ui.post {
                    progress.visibility = View.GONE
                    mode = Mode.IDLE
                    setStatus(msg)
                }
            },
        )
        exporter = ex
        ex.export(uri, file)
    }

    private fun stopExport() {
        exporter?.cancel()
        exporter = null
        progress.visibility = View.GONE
    }

    // ---------------- 参数导入导出 ----------------

    private fun exportParams() {
        try {
            val dir = getExternalFilesDir(Environment.DIRECTORY_DOCUMENTS) ?: filesDir
            val file = File(dir, "params_${timestamp()}.json")
            file.writeText(Native.exportParamsJson())
            setStatus("参数已导出：${file.absolutePath}")
        } catch (t: Throwable) {
            setStatus("导出参数失败：${t.message}")
        }
    }

    private fun importParams(uri: Uri) {
        try {
            val json = contentResolver.openInputStream(uri)?.use {
                it.readBytes().toString(Charsets.UTF_8)
            } ?: return
            val err = Native.importParamsJson(json)
            if (err.isEmpty()) {
                panel.refresh()
                setStatus("参数已导入")
            } else {
                setStatus("导入参数失败：$err")
            }
        } catch (t: Throwable) {
            setStatus("导入参数失败：${t.message}")
        }
    }

    private fun toggleMask() {
        val on = !Native.maskEnabled()
        Native.setMaskEnabled(on)
        btnMask.text = getString(if (on) R.string.btn_mask_on else R.string.btn_mask_off)
    }

    // ---------------- 生命周期 ----------------

    override fun onResume() {
        super.onResume()
        previewView.onResume()
    }

    override fun onPause() {
        super.onPause()
        stopRecording()
        stopCamera()
        stopExport()
        mode = Mode.IDLE
        previewView.onPause()
    }

    override fun onDestroy() {
        super.onDestroy()
        camera?.shutdown()
        camera = null
    }

    private fun setStatus(text: String) {
        statusView.text = text
    }

    private fun toast(text: String) {
        Toast.makeText(this, text, Toast.LENGTH_SHORT).show()
    }

    private fun timestamp(): String =
        SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
}
