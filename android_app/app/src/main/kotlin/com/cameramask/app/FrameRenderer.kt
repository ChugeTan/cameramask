package com.cameramask.app

import android.opengl.GLES20
import android.opengl.GLSurfaceView
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10

/**
 * GLES 呈现：把合成后的 RGBA 帧按等比缩放画到 GLSurfaceView。
 *
 * 效果本身由 CPU 参考合成器完成（冻结规格 §2 即 CPU 粒子），GLES 只负责呈现。
 */
class FrameRenderer : GLSurfaceView.Renderer {

    private data class Snap(val buf: ByteBuffer, val w: Int, val h: Int)

    private var program = 0
    private var aPosition = 0
    private var aTexCoord = 0
    private var uTexture = 0
    private var textureId = 0
    private var viewW = 0
    private var viewH = 0

    private val lock = Any()
    private var snap: Snap? = null

    private val quad: FloatBuffer =
        ByteBuffer.allocateDirect(8 * 4).order(ByteOrder.nativeOrder()).asFloatBuffer()
    private val texCoords: FloatBuffer =
        ByteBuffer.allocateDirect(8 * 4).order(ByteOrder.nativeOrder()).asFloatBuffer()

    /** 提交一帧（RGBA，direct）。在分析/导出线程调用。 */
    fun submit(src: ByteBuffer, width: Int, height: Int) {
        if (width <= 0 || height <= 0) return
        val need = width * height * 4
        if (src.capacity() < need) return
        synchronized(lock) {
            var buf = snap?.buf
            if (buf == null || buf.capacity() < need) {
                buf = ByteBuffer.allocateDirect(need).order(ByteOrder.nativeOrder())
            }
            buf.clear()
            val dup = src.duplicate()
            dup.position(0)
            dup.limit(need)
            buf.put(dup)
            buf.flip()
            snap = Snap(buf, width, height)
        }
    }

    override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
        program = buildProgram(VERT, FRAG)
        aPosition = GLES20.glGetAttribLocation(program, "aPosition")
        aTexCoord = GLES20.glGetAttribLocation(program, "aTexCoord")
        uTexture = GLES20.glGetUniformLocation(program, "uTexture")

        val ids = IntArray(1)
        GLES20.glGenTextures(1, ids, 0)
        textureId = ids[0]
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE)
        GLES20.glClearColor(0f, 0f, 0f, 1f)
    }

    override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
        viewW = width
        viewH = height
        GLES20.glViewport(0, 0, width, height)
    }

    override fun onDrawFrame(gl: GL10?) {
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)
        val s = synchronized(lock) { snap } ?: return

        GLES20.glUseProgram(program)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, textureId)
        GLES20.glTexImage2D(
            GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, s.w, s.h, 0,
            GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, s.buf,
        )

        val viewAspect = if (viewH > 0) viewW.toFloat() / viewH.toFloat() else 1f
        val imgAspect = s.w.toFloat() / s.h.toFloat()
        var sx = 1f
        var sy = 1f
        if (imgAspect > viewAspect) sy = viewAspect / imgAspect else sx = imgAspect / viewAspect

        quad.clear()
        quad.put(floatArrayOf(-sx, sy, sx, sy, -sx, -sy, sx, -sy))
        quad.position(0)
        GLES20.glEnableVertexAttribArray(aPosition)
        GLES20.glVertexAttribPointer(aPosition, 2, GLES20.GL_FLOAT, false, 0, quad)

        texCoords.clear()
        texCoords.put(floatArrayOf(0f, 0f, 1f, 0f, 0f, 1f, 1f, 1f))
        texCoords.position(0)
        GLES20.glEnableVertexAttribArray(aTexCoord)
        GLES20.glVertexAttribPointer(aTexCoord, 2, GLES20.GL_FLOAT, false, 0, texCoords)

        GLES20.glUniform1i(uTexture, 0)
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)

        GLES20.glDisableVertexAttribArray(aPosition)
        GLES20.glDisableVertexAttribArray(aTexCoord)
    }

    private fun buildProgram(vs: String, fs: String): Int {
        val v = compile(GLES20.GL_VERTEX_SHADER, vs)
        val f = compile(GLES20.GL_FRAGMENT_SHADER, fs)
        val p = GLES20.glCreateProgram()
        GLES20.glAttachShader(p, v)
        GLES20.glAttachShader(p, f)
        GLES20.glLinkProgram(p)
        return p
    }

    private fun compile(type: Int, src: String): Int {
        val s = GLES20.glCreateShader(type)
        GLES20.glShaderSource(s, src)
        GLES20.glCompileShader(s)
        return s
    }

    private companion object {
        const val VERT = """
            attribute vec2 aPosition;
            attribute vec2 aTexCoord;
            varying vec2 vTexCoord;
            void main() {
                gl_Position = vec4(aPosition, 0.0, 1.0);
                vTexCoord = aTexCoord;
            }
        """

        const val FRAG = """
            precision mediump float;
            varying vec2 vTexCoord;
            uniform sampler2D uTexture;
            void main() {
                gl_FragColor = texture2D(uTexture, vTexCoord);
            }
        """
    }
}
