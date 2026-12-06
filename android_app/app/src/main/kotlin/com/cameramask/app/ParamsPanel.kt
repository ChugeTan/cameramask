package com.cameramask.app

import android.content.Context
import android.graphics.Color
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView
import kotlin.math.roundToInt

/**
 * 两级参数面板（与 Windows 宿主同一份滑块表，来自 host/param_access）：
 *   一级"简单调节"：预设 + 6 个倍率/不透明度滑块 + 遮蔽颜色 + HUD 开关 + 参数导入导出
 *   二级"专业参数"：37 个基准值滑块（实际生效值 = 基准 × 一级倍率）
 */
class ParamsPanel(
    private val context: Context,
    private val container: LinearLayout,
) {

    data class Spec(
        val group: String,
        val label: String,
        val field: String,
        val lo: Float,
        val hi: Float,
        val res: Float,
        val isInt: Boolean,
    )

    private class Row(val spec: Spec, val bar: SeekBar, val value: TextView)

    private val simpleRoot = LinearLayout(context)
    private val expertRoot = LinearLayout(context)
    private val simpleRows = mutableListOf<Row>()
    private val expertRows = mutableListOf<Row>()
    private var presetSpinner: Spinner? = null
    private var colorSpinner: Spinner? = null
    private var hudCheck: CheckBox? = null

    /** 参数变化后的回调（用于刷新状态栏）。 */
    var onChanged: (() -> Unit)? = null

    /** 导入/导出参数按钮回调。 */
    var onImportParams: (() -> Unit)? = null
    var onExportParams: (() -> Unit)? = null

    private val tintColors = listOf(
        "#C9973A" to "哑光琥珀",
        "#FFC247" to "亮黄",
        "#906D4C" to "暖棕",
        "#FF6F31" to "提取橙",
    )

    init {
        simpleRoot.orientation = LinearLayout.VERTICAL
        expertRoot.orientation = LinearLayout.VERTICAL
        container.removeAllViews()
        container.addView(simpleRoot)
        container.addView(expertRoot)
        buildSimple()
        buildExpert()
        showSimple()
    }

    private fun parseSpecs(raw: Array<String>): List<Spec> = raw.map { line ->
        val p = line.split("|")
        Spec(
            p.getOrElse(0) { "" },
            p.getOrElse(1) { "" },
            p.getOrElse(2) { "" },
            p.getOrElse(3) { "0" }.toFloat(),
            p.getOrElse(4) { "1" }.toFloat(),
            p.getOrElse(5) { "0.01" }.toFloat(),
            p.getOrElse(6) { "0" } == "1",
        )
    }

    private fun buildSimple() {
        simpleRoot.removeAllViews()

        // 预设 + 重置
        val head = LinearLayout(context)
        head.orientation = LinearLayout.HORIZONTAL
        head.addView(makeLabel(context.getString(R.string.label_preset), 0f))
        val presets = Native.presetNames().toList()
        val spinner = Spinner(context)
        spinner.adapter = ArrayAdapter(
            context, android.R.layout.simple_spinner_dropdown_item, presets,
        )
        spinner.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        spinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                if (pos < 0 || pos >= presets.size) return
                val err = Native.applyPreset(presets[pos])
                if (err.isEmpty()) {
                    refresh()
                    onChanged?.invoke()
                }
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }
        head.addView(spinner)
        presetSpinner = spinner

        val reset = Button(context)
        reset.text = context.getString(R.string.btn_reset)
        reset.setOnClickListener {
            Native.resetParams()
            refresh()
            onChanged?.invoke()
        }
        head.addView(reset)
        simpleRoot.addView(head)

        for (spec in parseSpecs(Native.simpleSliderSpecs())) {
            addRow(simpleRoot, spec, simpleRows)
        }

        // 遮蔽颜色
        val colorLine = LinearLayout(context)
        colorLine.orientation = LinearLayout.HORIZONTAL
        colorLine.addView(makeLabel(context.getString(R.string.label_tint_color), 0f))
        val colors = Spinner(context)
        val names = tintColors.map { "${it.second} ${it.first}" }
        colors.adapter = ArrayAdapter(context, android.R.layout.simple_spinner_dropdown_item, names)
        colors.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        colors.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                if (pos < 0 || pos >= tintColors.size) return
                Native.setTintColor(tintColors[pos].first)
                onChanged?.invoke()
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }
        colorLine.addView(colors)
        colorSpinner = colors
        simpleRoot.addView(colorLine)

        // HUD 开关（核心不含字体渲染，仅保存开关状态）
        val hud = CheckBox(context)
        hud.text = context.getString(R.string.label_hud)
        hud.setTextColor(Color.parseColor("#E6E6E6"))
        hud.setOnCheckedChangeListener { _, checked ->
            Native.setHud(checked)
            onChanged?.invoke()
        }
        hudCheck = hud
        simpleRoot.addView(hud)

        // 参数导入导出
        val io = LinearLayout(context)
        io.orientation = LinearLayout.HORIZONTAL
        val importBtn = Button(context)
        importBtn.text = context.getString(R.string.btn_import_params)
        importBtn.setOnClickListener { onImportParams?.invoke() }
        val exportBtn = Button(context)
        exportBtn.text = context.getString(R.string.btn_export_params)
        exportBtn.setOnClickListener { onExportParams?.invoke() }
        io.addView(importBtn)
        io.addView(exportBtn)
        simpleRoot.addView(io)
    }

    private fun buildExpert() {
        expertRoot.removeAllViews()
        var group = ""
        for (spec in parseSpecs(Native.expertSliderSpecs())) {
            if (spec.group != group) {
                group = spec.group
                val title = TextView(context)
                title.text = group
                title.setTextColor(Color.parseColor("#C9973A"))
                title.textSize = 13f
                title.setPadding(0, 12, 0, 4)
                expertRoot.addView(title)
            }
            addRow(expertRoot, spec, expertRows)
        }
    }

    private fun addRow(root: LinearLayout, spec: Spec, rows: MutableList<Row>) {
        val line = LinearLayout(context)
        line.orientation = LinearLayout.VERTICAL

        val head = LinearLayout(context)
        head.orientation = LinearLayout.HORIZONTAL
        val label = TextView(context)
        label.text = spec.label
        label.setTextColor(Color.parseColor("#E6E6E6"))
        label.textSize = 12f
        label.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val value = TextView(context)
        value.setTextColor(Color.parseColor("#C9973A"))
        value.textSize = 12f
        head.addView(label)
        head.addView(value)

        val bar = SeekBar(context)
        bar.max = ((spec.hi - spec.lo) / spec.res).roundToInt().coerceAtLeast(1)
        bar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser) return
                val v = spec.lo + progress * spec.res
                applyValue(spec, v)
                value.text = format(v, spec.isInt)
            }

            override fun onStartTrackingTouch(sb: SeekBar?) {}
            override fun onStopTrackingTouch(sb: SeekBar?) {}
        })

        line.addView(head)
        line.addView(bar)
        root.addView(line)
        rows.add(Row(spec, bar, value))
    }

    private fun applyValue(spec: Spec, v: Float) {
        when (spec.field) {
            "strength", "coverage", "block", "density", "cctv" -> {
                val cur = Native.getSimple()
                var s = cur[0]
                var c = cur[1]
                var b = cur[2]
                var d = cur[3]
                var cctv = cur[4]
                when (spec.field) {
                    "strength" -> s = v
                    "coverage" -> c = v
                    "block" -> b = v
                    "density" -> d = v
                    "cctv" -> cctv = v
                }
                Native.setSimple(s, c, b, d, cctv)
            }
            "tint_strength" -> Native.setTintStrength(v)
            else -> Native.setBaseParam(spec.field, v.toDouble())
        }
        onChanged?.invoke()
    }

    private fun format(v: Float, isInt: Boolean): String =
        if (isInt) v.roundToInt().toString() else String.format("%.3g", v)

    private fun setRow(row: Row, v: Float) {
        val p = ((v - row.spec.lo) / row.spec.res).roundToInt().coerceIn(0, row.bar.max)
        row.bar.progress = p
        row.value.text = format(row.spec.lo + p * row.spec.res, row.spec.isInt)
    }

    /** 按原生层当前参数刷新全部控件。 */
    fun refresh() {
        val simple = Native.getSimple()
        for (r in simpleRows) {
            val v = when (r.spec.field) {
                "strength" -> simple[0]
                "coverage" -> simple[1]
                "block" -> simple[2]
                "density" -> simple[3]
                "cctv" -> simple[4]
                "tint_strength" -> Native.getTintStrength()
                else -> r.spec.lo
            }
            setRow(r, v)
        }
        for (r in expertRows) {
            val v = Native.getBaseParam(r.spec.field)
            if (!v.isNaN()) setRow(r, v.toFloat())
        }
        hudCheck?.isChecked = Native.getHud()
        val hex = Native.getTintColor()
        val idx = tintColors.indexOfFirst { it.first.equals(hex, ignoreCase = true) }
        if (idx >= 0) colorSpinner?.setSelection(idx)
    }

    fun showSimple() {
        simpleRoot.visibility = View.VISIBLE
        expertRoot.visibility = View.GONE
    }

    fun showExpert() {
        simpleRoot.visibility = View.GONE
        expertRoot.visibility = View.VISIBLE
    }

    private fun makeLabel(text: String, weight: Float): TextView {
        val tv = TextView(context)
        tv.text = text
        tv.setTextColor(Color.parseColor("#E6E6E6"))
        tv.textSize = 12f
        tv.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            weight,
        )
        return tv
    }
}
