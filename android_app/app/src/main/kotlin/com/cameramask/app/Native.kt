package com.cameramask.app

import java.nio.ByteBuffer

/**
 * 原生库（libcameramask.so）接口。
 *
 * 效果流水线与 Windows 宿主共用同一份实现（host/ + core/）：
 * 检测（YuNet + ONNX Runtime）、关联与滤波、粒子模拟、CPU 参考合成、监控后期。
 */
object Native {

    init {
        System.loadLibrary("cameramask")
    }

    /** 初始化：模型、标定、噪声纹理、参数与预设（都来自 assets）。返回空串表示成功。 */
    @JvmStatic
    external fun nativeInit(
        model: ByteArray,
        calibJson: String,
        noise: ByteArray,
        paramsJson: String,
        presetsJson: String,
    ): String

    @JvmStatic
    external fun ready(): Boolean

    /** 切换输入源时重置轨迹与粒子。 */
    @JvmStatic
    external fun reset()

    @JvmStatic
    external fun setMaskEnabled(on: Boolean)

    @JvmStatic
    external fun maskEnabled(): Boolean

    /** 视频导出：开启后改为关键帧检测 + 帧间跟踪；关闭时每帧检测。 */
    @JvmStatic
    external fun setTracking(on: Boolean)

    // ---- 参数（一级倍率 + 二级基准值）----
    @JvmStatic
    external fun setSimple(strength: Float, coverage: Float, block: Float, density: Float, cctv: Float)

    @JvmStatic
    external fun getSimple(): FloatArray

    @JvmStatic
    external fun setBaseParam(name: String, value: Double): Boolean

    @JvmStatic
    external fun getBaseParam(name: String): Double

    @JvmStatic
    external fun setTintStrength(v: Float)

    @JvmStatic
    external fun getTintStrength(): Float

    @JvmStatic
    external fun setTintColor(hex: String)

    @JvmStatic
    external fun getTintColor(): String

    @JvmStatic
    external fun setHud(on: Boolean)

    @JvmStatic
    external fun getHud(): Boolean

    @JvmStatic
    external fun presetNames(): Array<String>

    @JvmStatic
    external fun applyPreset(name: String): String

    @JvmStatic
    external fun resetParams()

    @JvmStatic
    external fun exportParamsJson(): String

    @JvmStatic
    external fun importParamsJson(json: String): String

    /** 滑块描述："group|label|field|lo|hi|res|isInt"。 */
    @JvmStatic
    external fun simpleSliderSpecs(): Array<String>

    @JvmStatic
    external fun expertSliderSpecs(): Array<String>

    /**
     * YUV_420_888 -> 检测 + 合成 -> RGBA。
     *
     * @param outRgba direct ByteBuffer，容量需 >= 旋转后宽 * 高 * 4
     * @return 本帧关联到的人脸数；负数表示失败
     */
    @JvmStatic
    external fun processYuv(
        y: ByteArray,
        yRowStride: Int,
        u: ByteArray,
        uRowStride: Int,
        uPixStride: Int,
        v: ByteArray,
        vRowStride: Int,
        vPixStride: Int,
        width: Int,
        height: Int,
        rotation: Int,
        mirror: Boolean,
        timestampNs: Long,
        outRgba: ByteBuffer,
    ): Int

    /** RGBA（direct）-> I420（byte[]，容量 >= w*h*3/2）。返回 0 成功。 */
    @JvmStatic
    external fun rgbaToI420(rgba: ByteBuffer, width: Int, height: Int, outI420: ByteArray): Int

    @JvmStatic
    external fun faceCount(): Int

    @JvmStatic
    external fun e0Count(): Int

    @JvmStatic
    external fun e1Count(): Int

    @JvmStatic
    external fun lastMasked(): Boolean

    @JvmStatic
    external fun lastError(): String
}
