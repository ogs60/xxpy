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
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 键盘顶部候选栏 + 预编辑拼音条 + 联想条。
 */
class CandidateBarView(context: Context) : LinearLayout(context) {

    var onCandidateClick: ((Int) -> Unit)? = null
    var onAssociationClick: ((Int) -> Unit)? = null
    var onToggleExpand: (() -> Unit)? = null
    var onToggleMode: (() -> Unit)? = null
    var onClearInput: (() -> Unit)? = null
    var onHideKeyboard: (() -> Unit)? = null
    var onVoiceClick: (() -> Unit)? = null

    private val preeditRow: LinearLayout
    private val preeditText: TextView
    private val scrollView: HorizontalScrollView
    private val stripLayout: LinearLayout
    private val expandBtn: TextView

    init {
        orientation = VERTICAL
        setBackgroundColor(Color.parseColor("#F2F4F7"))

        // 1. 预编辑拼音条（仅组词时显示）
        preeditRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(12), dp(4), dp(10), dp(2))
            visibility = GONE
        }
        preeditText = TextView(context).apply {
            setTextColor(Color.parseColor("#2563EB"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            typeface = Typeface.DEFAULT_BOLD
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.START
            layoutParams = LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f)
        }
        val clearBtn = TextView(context).apply {
            text = "✕"
            setTextColor(Color.parseColor("#6B7280"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setPadding(dp(10), dp(2), dp(6), dp(2))
            setOnClickListener { onClearInput?.invoke() }
        }
        preeditRow.addView(preeditText)
        preeditRow.addView(clearBtn)
        addView(preeditRow, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))

        // 2. 候选词/联想词主条
        val barRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = dp(44)
        }

        scrollView = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            layoutParams = LayoutParams(0, LayoutParams.MATCH_PARENT, 1f)
        }
        stripLayout = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(8), dp(4), dp(8), dp(4))
        }
        scrollView.addView(stripLayout)

        expandBtn = TextView(context).apply {
            text = "⌄"
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            gravity = Gravity.CENTER
            setPadding(dp(14), dp(6), dp(14), dp(6))
            visibility = GONE
            setOnClickListener { onToggleExpand?.invoke() }
        }

        barRow.addView(scrollView)
        barRow.addView(expandBtn)
        addView(barRow, LayoutParams(LayoutParams.MATCH_PARENT, dp(44)))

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

        // 空闲态工具栏：品牌名 + 中英切换 + 收起键盘
        val brand = TextView(context).apply {
            text = "🐻 小熊拼音"
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setPadding(dp(6), dp(4), dp(10), dp(4))
        }
        val modeBtn = makeChip(
            text = if (state.chineseMode) "中" else "英",
            highlighted = false,
            subtle = true
        ) {
            onToggleMode?.invoke()
        }
        val hideBtn = makeChip(
            text = "收起",
            highlighted = false,
            subtle = true
        ) {
            onHideKeyboard?.invoke()
        }
        val voiceBtn = makeIconChip(
            iconRes = R.drawable.ic_mic,
            description = "语音输入"
        ) {
            onVoiceClick?.invoke()
        }
        stripLayout.addView(brand)
        stripLayout.addView(modeBtn)
        stripLayout.addView(hideBtn)
        stripLayout.addView(voiceBtn)
    }

    private fun makeIconChip(
        iconRes: Int,
        description: String,
        onClick: () -> Unit
    ): LinearLayout {
        return LinearLayout(context).apply {
            gravity = Gravity.CENTER
            contentDescription = description
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor("#E5E7EB"))
            }
            setPadding(dp(11), dp(5), dp(11), dp(5))
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT).apply {
                marginEnd = dp(6)
            }
            val icon = ImageView(context).apply {
                setImageResource(iconRes)
                setColorFilter(Color.parseColor("#374151"))
            }
            addView(icon, LayoutParams(dp(18), dp(18)))
            setOnClickListener { onClick() }
        }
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
