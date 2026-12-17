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
 * 键盘顶部候选栏（空闲时自动隐藏不占高度，组词/联想态固定 48dp 单行布局）：
 * - 组词态：左侧固定可点击拼音胶囊（点击清空） + 右侧横向候选词 + 展开按钮
 * - 联想态：「联想」标签 + 横向联想词
 * - 空闲态：隐藏（GONE），减少对宿主应用输入框的遮挡
 */
class CandidateBarView(context: Context) : LinearLayout(context) {

    var onCandidateClick: ((Int) -> Unit)? = null
    var onAssociationClick: ((Int) -> Unit)? = null
    var onToggleExpand: (() -> Unit)? = null
    var onClearInput: (() -> Unit)? = null

    private val preeditPill: TextView
    private val scrollView: HorizontalScrollView
    private val stripLayout: LinearLayout
    private val expandBtn: TextView

    init {
        orientation = VERTICAL
        setBackgroundColor(Color.parseColor("#F2F4F7"))

        // 固定 48dp 单行主条（无论空闲、组词、联想均保持同一高度）
        val barRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(6), 0, dp(4), 0)
        }

        preeditPill = TextView(context).apply {
            setTextColor(Color.parseColor("#2563EB"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            typeface = Typeface.DEFAULT_BOLD
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.START
            maxWidth = dp(116)
            gravity = Gravity.CENTER_VERTICAL
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor("#DBEAFE"))
            }
            setPadding(dp(9), dp(5), dp(9), dp(5))
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT).apply {
                marginEnd = dp(4)
            }
            visibility = GONE
            setOnClickListener { onClearInput?.invoke() }
        }

        scrollView = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            layoutParams = LayoutParams(0, LayoutParams.MATCH_PARENT, 1f)
        }
        stripLayout = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(4), dp(4), dp(8), dp(4))
        }
        scrollView.addView(stripLayout)

        expandBtn = TextView(context).apply {
            text = "⌄"
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            gravity = Gravity.CENTER
            setPadding(dp(12), dp(6), dp(12), dp(6))
            visibility = GONE
            setOnClickListener { onToggleExpand?.invoke() }
        }

        barRow.addView(preeditPill)
        barRow.addView(scrollView)
        barRow.addView(expandBtn)
        addView(barRow, LayoutParams(LayoutParams.MATCH_PARENT, dp(48)))

        val divider = View(context).apply {
            setBackgroundColor(Color.parseColor("#E2E6EC"))
        }
        addView(divider, LayoutParams(LayoutParams.MATCH_PARENT, 1))
    }

    fun render(state: EngineState, expanded: Boolean) {
        stripLayout.removeAllViews()
        scrollView.scrollTo(0, 0)

        if (state.preedit.isNotEmpty()) {
            preeditPill.visibility = VISIBLE
            preeditPill.text = "${state.preedit} ✕"
        } else {
            preeditPill.visibility = GONE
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
