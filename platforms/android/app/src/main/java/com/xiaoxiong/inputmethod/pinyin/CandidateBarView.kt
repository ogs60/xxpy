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
 * 键盘顶部候选栏（固定 48dp 单行布局，彻底消除打字时屏幕上下跳动）：
 * - 组词态：左侧固定可点击拼音胶囊（点击清空） + 右侧横向候选词 + 展开按钮
 * - 联想态：「联想」标签 + 横向联想词
 * - 空闲态：品牌标识 + 中英双色切换徽章 + 语音 + 收起
 */
class CandidateBarView(context: Context) : LinearLayout(context) {

    var onCandidateClick: ((Int) -> Unit)? = null
    var onAssociationClick: ((Int) -> Unit)? = null
    var onToggleExpand: (() -> Unit)? = null
    var onToggleMode: (() -> Unit)? = null
    var onCycleScheme: (() -> Unit)? = null
    var onClearInput: (() -> Unit)? = null
    var onHideKeyboard: (() -> Unit)? = null
    var onVoiceClick: (() -> Unit)? = null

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

    fun render(state: EngineState, expanded: Boolean, shuangpinScheme: Int = ShuangpinSchemes.FULL) {
        stripLayout.removeAllViews()
        scrollView.scrollTo(0, 0)

        if (state.preedit.isNotEmpty()) {
            preeditPill.visibility = VISIBLE
            preeditPill.text = "${state.preedit} ✕"
        } else {
            preeditPill.visibility = GONE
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

        // 空闲态工具栏：品牌名 + 双色中英切换徽章 + 全拼/双拼快捷切换 + 语音 + 收起键盘
        val brand = TextView(context).apply {
            text = "🐻"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
            setPadding(dp(4), dp(4), dp(6), dp(4))
        }
        val modeBtn = makeModeChip(state.chineseMode) {
            onToggleMode?.invoke()
        }
        val schemeBtn = makeChip(
            text = ShuangpinSchemes.shortName(shuangpinScheme),
            highlighted = shuangpinScheme != ShuangpinSchemes.FULL,
            subtle = shuangpinScheme == ShuangpinSchemes.FULL
        ) {
            onCycleScheme?.invoke()
        }.apply {
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        }
        val voiceBtn = makeIconChip(
            iconRes = R.drawable.ic_mic,
            description = "语音输入"
        ) {
            onVoiceClick?.invoke()
        }
        val hideBtn = makeChip(
            text = "收起",
            highlighted = false,
            subtle = true
        ) {
            onHideKeyboard?.invoke()
        }.apply {
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        }
        stripLayout.addView(brand)
        stripLayout.addView(modeBtn)
        stripLayout.addView(schemeBtn)
        stripLayout.addView(voiceBtn)
        stripLayout.addView(hideBtn)
    }

    private fun makeModeChip(chineseMode: Boolean, onClick: () -> Unit): TextView {
        return TextView(context).apply {
            text = if (chineseMode) "拼音 · 中" else "English · 英"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(Color.parseColor(if (chineseMode) "#2563EB" else "#15803D"))
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor(if (chineseMode) "#DBEAFE" else "#DCFCE7"))
            }
            setPadding(dp(11), dp(5), dp(11), dp(5))
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT).apply {
                marginEnd = dp(6)
            }
            setOnClickListener { onClick() }
        }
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
