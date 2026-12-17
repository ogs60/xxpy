package com.xiaoxiong.inputmethod.pinyin

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 键盘顶部候选栏（空闲时自动隐藏不占高度，组词/联想态保持紧凑布局）：
 * - 组词态：顶部超细拼音行（点击直接上屏字母，右侧 ✕ 清空） + 下方全宽横向候选词 + 展开按钮
 * - 联想态：「联想」标签 + 横向联想词
 * - 空闲态：隐藏（GONE），减少对宿主应用输入框的遮挡
 */
class CandidateBarView(context: Context) : LinearLayout(context) {

    var onCandidateClick: ((Int) -> Unit)? = null
    var onAssociationClick: ((Int) -> Unit)? = null
    var onToggleExpand: (() -> Unit)? = null
    var onCommitRawInput: (() -> Unit)? = null
    var onClearInput: (() -> Unit)? = null

    private val preeditRow: LinearLayout
    private val preeditText: TextView
    private val scrollView: HorizontalScrollView
    private val stripLayout: LinearLayout
    private val expandBtn: TextView

    init {
        orientation = VERTICAL
        setBackgroundColor(Color.parseColor("#F2F4F7"))

        // 超细拼音预览行（不占用下方候选栏宽度；点拼音可直接转成英文上屏）
        preeditRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(10), 0, dp(4), 0)
            visibility = GONE
        }

        preeditText = TextView(context).apply {
            setTextColor(Color.parseColor("#2563EB"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            typeface = Typeface.DEFAULT_BOLD
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.START
            gravity = Gravity.CENTER_VERTICAL
            layoutParams = LayoutParams(0, LayoutParams.MATCH_PARENT, 1f)
            setOnClickListener { onCommitRawInput?.invoke() }
        }

        val clearBtn = TextView(context).apply {
            text = "✕"
            setTextColor(Color.parseColor("#6B7280"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            gravity = Gravity.CENTER
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT)
            setOnClickListener { onClearInput?.invoke() }
        }

        preeditRow.addView(preeditText)
        preeditRow.addView(clearBtn)
        addView(preeditRow, LayoutParams(LayoutParams.MATCH_PARENT, dp(20)))

        // 42dp 全宽候选主条（首候选紧贴左侧展示，不被拼音胶囊挤占）
        val barRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(6), 0, dp(4), 0)
        }

        scrollView = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            layoutParams = LayoutParams(0, LayoutParams.MATCH_PARENT, 1f)
        }
        stripLayout = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(2), dp(2), dp(8), dp(2))
        }
        scrollView.addView(stripLayout)

        expandBtn = TextView(context).apply {
            text = "⌄"
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            gravity = Gravity.CENTER
            setPadding(dp(12), dp(4), dp(12), dp(4))
            visibility = GONE
            setOnClickListener { onToggleExpand?.invoke() }
        }

        barRow.addView(scrollView)
        barRow.addView(expandBtn)
        addView(barRow, LayoutParams(LayoutParams.MATCH_PARENT, dp(42)))

        val divider = View(context).apply {
            setBackgroundColor(Color.parseColor("#E2E6EC"))
        }
        addView(divider, LayoutParams(LayoutParams.MATCH_PARENT, 1))
    }

    fun render(state: EngineState, expanded: Boolean) {
        stripLayout.removeAllViews()
        scrollView.scrollTo(0, 0)

        if (state.preedit.isNotEmpty()) {
            preeditRow.visibility = VISIBLE
            preeditText.text = state.preedit
        } else {
            preeditRow.visibility = GONE
        }

        if (state.candidates.isNotEmpty()) {
            visibility = VISIBLE
            expandBtn.visibility = if (state.candidates.size > 4) VISIBLE else GONE
            expandBtn.text = if (expanded) "⌃" else "⌄"
            state.candidates.forEachIndexed { idx, cand ->
                val isFirst = idx == state.highlightedIndex
                val label = if (cand.annotation.isEmpty()) cand.text else "${cand.text}(${cand.annotation})"
                val chip = makeChip(
                    text = label,
                    highlighted = isFirst,
                    subtle = false
                ) {
                    onCandidateClick?.invoke(idx)
                }
                stripLayout.addView(chip)
            }
            return
        }

        expandBtn.visibility = GONE

        if (state.associations.isNotEmpty()) {
            visibility = VISIBLE
            val tag = TextView(context).apply {
                text = "联想"
                setTextColor(Color.parseColor("#6B7280"))
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
                setPadding(dp(6), dp(4), dp(6), dp(4))
            }
            stripLayout.addView(tag)
            state.associations.forEachIndexed { idx, assoc ->
                val chip = makeChip(
                    text = assoc.text,
                    highlighted = false,
                    subtle = true
                ) {
                    onAssociationClick?.invoke(idx)
                }
                stripLayout.addView(chip)
            }
            return
        }

        // 空闲态隐藏顶栏，不占用高度、不遮挡宿主应用输入框
        visibility = if (state.preedit.isNotEmpty()) VISIBLE else GONE
    }

    private fun makeChip(
        text: String,
        highlighted: Boolean,
        subtle: Boolean,
        onClick: () -> Unit
    ): TextView {
        return TextView(context).apply {
            this.text = text
            setTextSize(TypedValue.COMPLEX_UNIT_SP, if (subtle) 14f else 17f)
            typeface = if (highlighted) Typeface.DEFAULT_BOLD else Typeface.DEFAULT
            setTextColor(
                when {
                    highlighted -> Color.parseColor("#2563EB")
                    subtle -> Color.parseColor("#374151")
                    else -> Color.parseColor("#111827")
                }
            )
            if (highlighted || subtle) {
                background = GradientDrawable().apply {
                    cornerRadius = dp(8).toFloat()
                    setColor(
                        if (highlighted) Color.parseColor("#DBEAFE")
                        else Color.parseColor("#E5E7EB")
                    )
                }
            }
            setPadding(dp(12), dp(5), dp(12), dp(5))
            val lp = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT)
            lp.marginEnd = dp(6)
            layoutParams = lp
            setOnClickListener { onClick() }
        }
    }

    private fun dp(v: Int): Int =
        TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP,
            v.toFloat(),
            resources.displayMetrics
        ).toInt()
}
