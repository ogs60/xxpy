package com.xiaoxiong.inputmethod.pinyin

import android.content.Context
import android.graphics.Color
import android.graphics.Rect
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 键盘顶部候选栏（1:1 对标讯飞输入法布局，打字全程零垂直跳动）：
 * - 顶部 28dp 透明悬浮槽位：仅在输入拼音时于左上方浮出紧凑拼音胶囊（排除在 contentTopInsets 之外，不影响宿主布局）
 * - 下方固定 44dp 主条：空闲态显示讯飞风格快捷图标工具栏（设置、语音、方案、符号、数字、收起键盘），组词态显示全宽候选词，联想态显示联想词
 */
class CandidateBarView(context: Context) : LinearLayout(context) {

    var onCandidateClick: ((Int) -> Unit)? = null
    var onAssociationClick: ((Int) -> Unit)? = null
    var onToggleExpand: (() -> Unit)? = null
    var onCommitRawInput: (() -> Unit)? = null
    var onClearInput: (() -> Unit)? = null
    var onOpenSettings: (() -> Unit)? = null
    var onVoiceClick: (() -> Unit)? = null
    var onSwitchScheme: (() -> Unit)? = null
    var onToggleSymbols: (() -> Unit)? = null
    var onToggleNumbers: (() -> Unit)? = null
    var onHideKeyboard: (() -> Unit)? = null

    private val preeditSlot: FrameLayout
    private val preeditCapsule: LinearLayout
    private val preeditText: TextView
    private val barRow: LinearLayout
    private val idleToolbar: LinearLayout
    private val schemeBtn: TextView
    private val scrollView: HorizontalScrollView
    private val stripLayout: LinearLayout
    private val expandBtn: TextView

    val floatingHeaderHeightPx: Int = dp(28)

    init {
        orientation = VERTICAL
        setBackgroundColor(Color.TRANSPARENT)

        // 顶部透明悬浮槽（固定高度但排除在 contentTopInsets 之外；无拼音时透明且不拦截触摸）
        preeditSlot = FrameLayout(context).apply {
            setBackgroundColor(Color.TRANSPARENT)
        }

        preeditCapsule = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.WHITE)
                setStroke(dp(1), Color.parseColor("#D1D5DB"))
            }
            elevation = dp(2).toFloat()
            visibility = INVISIBLE
        }

        preeditText = TextView(context).apply {
            setTextColor(Color.parseColor("#2563EB"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f)
            typeface = Typeface.DEFAULT_BOLD
            isSingleLine = true
            ellipsize = TextUtils.TruncateAt.START
            maxWidth = (resources.displayMetrics.widthPixels * 0.78f).toInt()
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(10), 0, dp(4), 0)
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT)
            setOnClickListener { onCommitRawInput?.invoke() }
        }

        val clearBtn = TextView(context).apply {
            text = "✕"
            setTextColor(Color.parseColor("#6B7280"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f)
            gravity = Gravity.CENTER
            setPadding(dp(6), 0, dp(9), 0)
            layoutParams = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT)
            setOnClickListener { onClearInput?.invoke() }
        }

        preeditCapsule.addView(preeditText)
        preeditCapsule.addView(clearBtn)
        preeditSlot.addView(
            preeditCapsule,
            FrameLayout.LayoutParams(LayoutParams.WRAP_CONTENT, dp(24), Gravity.START or Gravity.BOTTOM).apply {
                marginStart = dp(8)
                bottomMargin = dp(2)
            }
        )
        addView(preeditSlot, LayoutParams(LayoutParams.MATCH_PARENT, floatingHeaderHeightPx))

        // 固定 44dp 主条（空闲态为工具栏，输入态为候选词栏，高度始终锁定）
        barRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Color.parseColor("#F2F4F7"))
            setPadding(dp(6), 0, dp(4), 0)
        }

        // 讯飞风格空闲工具栏：小熊设置、话筒语音、方案切换、符号页、数字键盘 | 右侧收起键盘
        idleToolbar = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            layoutParams = LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT)
        }

        val logoBtn = FrameLayout(context).apply {
            setPadding(dp(8), dp(10), dp(8), dp(10))
            val icon = ImageView(context).apply {
                setImageResource(R.drawable.ic_launcher_bear)
                scaleType = ImageView.ScaleType.FIT_CENTER
            }
            addView(icon, FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER))
            setOnClickListener { onOpenSettings?.invoke() }
        }

        val micBtn = FrameLayout(context).apply {
            setPadding(dp(12), dp(10), dp(12), dp(10))
            val icon = ImageView(context).apply {
                setImageResource(R.drawable.ic_mic)
                setColorFilter(Color.parseColor("#4B5563"))
                scaleType = ImageView.ScaleType.FIT_CENTER
            }
            addView(icon, FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER))
            setOnClickListener { onVoiceClick?.invoke() }
        }

        schemeBtn = TextView(context).apply {
            text = "全拼"
            setTextColor(Color.parseColor("#374151"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f)
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
            setPadding(dp(12), 0, dp(12), 0)
            setOnClickListener { onSwitchScheme?.invoke() }
        }

        val symbolBtn = TextView(context).apply {
            text = "符"
            setTextColor(Color.parseColor("#374151"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            gravity = Gravity.CENTER
            setPadding(dp(12), 0, dp(12), 0)
            setOnClickListener { onToggleSymbols?.invoke() }
        }

        val numberBtn = TextView(context).apply {
            text = "数字"
            setTextColor(Color.parseColor("#374151"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            gravity = Gravity.CENTER
            setPadding(dp(12), 0, dp(12), 0)
            setOnClickListener { onToggleNumbers?.invoke() }
        }

        val spacer = View(context)

        val toolbarSep = View(context).apply {
            setBackgroundColor(Color.parseColor("#D1D5DB"))
        }

        val hideBtn = TextView(context).apply {
            text = "⌄"
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 19f)
            gravity = Gravity.CENTER
            setPadding(dp(14), 0, dp(14), dp(3))
            setOnClickListener { onHideKeyboard?.invoke() }
        }

        idleToolbar.addView(logoBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))
        idleToolbar.addView(micBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))
        idleToolbar.addView(schemeBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))
        idleToolbar.addView(symbolBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))
        idleToolbar.addView(numberBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))
        idleToolbar.addView(spacer, LayoutParams(0, 1, 1f))
        idleToolbar.addView(toolbarSep, LayoutParams(dp(1), dp(18)))
        idleToolbar.addView(hideBtn, LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT))

        scrollView = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            visibility = GONE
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

        barRow.addView(idleToolbar)
        barRow.addView(scrollView)
        barRow.addView(expandBtn)
        addView(barRow, LayoutParams(LayoutParams.MATCH_PARENT, dp(44)))

        val divider = View(context).apply {
            setBackgroundColor(Color.parseColor("#E2E6EC"))
        }
        addView(divider, LayoutParams(LayoutParams.MATCH_PARENT, 1))
    }

    fun getMainBarTopInWindow(): Int {
        val loc = IntArray(2)
        barRow.getLocationInWindow(loc)
        return loc[1]
    }

    fun getFloatingCapsuleWindowRect(outRect: Rect): Boolean {
        if (preeditCapsule.visibility != VISIBLE || preeditCapsule.width <= 0 || preeditCapsule.height <= 0) {
            return false
        }
        val loc = IntArray(2)
        preeditCapsule.getLocationInWindow(loc)
        outRect.set(loc[0], loc[1], loc[0] + preeditCapsule.width, loc[1] + preeditCapsule.height)
        return true
    }

    fun render(state: EngineState, expanded: Boolean, shuangpinScheme: Int = ShuangpinSchemes.FULL) {
        stripLayout.removeAllViews()
        scrollView.scrollTo(0, 0)

        val hadCapsule = preeditCapsule.visibility == VISIBLE
        val hasPreedit = state.preedit.isNotEmpty()
        if (hasPreedit) {
            preeditText.text = state.preedit
            preeditCapsule.visibility = VISIBLE
            if (!hadCapsule) {
                preeditCapsule.requestLayout()
            }
        } else {
            preeditCapsule.visibility = INVISIBLE
            if (hadCapsule) {
                preeditText.text = ""
                preeditCapsule.requestLayout()
            }
        }

        if (state.candidates.isNotEmpty()) {
            idleToolbar.visibility = GONE
            scrollView.visibility = VISIBLE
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
            idleToolbar.visibility = GONE
            scrollView.visibility = VISIBLE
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

        if (hasPreedit) {
            idleToolbar.visibility = GONE
            scrollView.visibility = VISIBLE
        } else {
            scrollView.visibility = GONE
            idleToolbar.visibility = VISIBLE
            schemeBtn.text = if (shuangpinScheme == ShuangpinSchemes.SOGOU) "双拼" else "全拼"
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
