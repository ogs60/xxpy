package com.xiaoxiong.inputmethod.pinyin

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.util.TypedValue
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View
import kotlin.math.roundToInt

/**
 * 自绘低延迟 Android 软键盘（支持 26 键、数字/符号双页、中英切换、双指连击不丢键与长按连删）。
 */
class KeyboardView(context: Context) : View(context) {

    enum class LayoutMode {
        PINYIN_26,
        SYMBOLS_123,
        SYMBOLS_MORE,
        NUMBER_9
    }

    enum class KeyAction {
        CHAR,
        RAW_CHAR,
        BACKSPACE,
        SPACE,
        ENTER,
        SHIFT,
        APOSTROPHE,
        MODE_TOGGLE,
        LAYOUT_123,
        LAYOUT_MORE,
        LAYOUT_ALPHA
    }

    data class KeyDef(
        val label: String,
        val action: KeyAction,
        val code: Char = '\u0000',
        val weight: Float = 1f,
        val isAccent: Boolean = false,
        val isFunctional: Boolean = false
    )

    private data class KeyBox(
        val def: KeyDef,
        val rect: RectF
    )

    var onKeyAction: ((KeyDef) -> Unit)? = null
    var onSpaceLongPress: (() -> Unit)? = null
    var onModeLongPress: (() -> Unit)? = null

    private var layoutMode = LayoutMode.PINYIN_26
    private var chineseMode = true
    private var shuangpinScheme = ShuangpinSchemes.FULL
    private var shiftOn = false
    private var capsLock = false
    private var enterLabel = "换行"
    private var lastShiftTapTime = 0L

    private val keyBoxes = mutableListOf<KeyBox>()
    private val activePointers = mutableMapOf<Int, KeyBox>()
    private val longPressRunnables = mutableMapOf<Int, Runnable>()
    private val longPressConsumedPointers = mutableSetOf<Int>()
    private var previewBox: KeyBox? = null

    private val micDrawable = context.getDrawable(R.drawable.ic_mic)?.mutate()

    private val handler = Handler(Looper.getMainLooper())
    private var repeatRunnable: Runnable? = null

    private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#E6E9EF")
    }
    private val keyPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
    }
    private val keyPressedPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#CBD5E1")
    }
    private val funcKeyPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#D1D6E0")
    }
    private val accentKeyPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#2563EB")
    }
    private val modeCnPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#DBEAFE")
    }
    private val modeEnPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#DCFCE7")
    }
    private val spaceEnPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#F0FDF4")
    }
    private val shadowPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#26000000")
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#111827")
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT
    }
    private val subTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#6B7280")
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT
    }
    private val activeTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#2563EB")
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT_BOLD
    }
    private val enActiveTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#15803D")
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT_BOLD
    }
    private val accentTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT_BOLD
    }
    private val popupPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
    }
    private val popupStrokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#CBD5E1")
        style = Paint.Style.STROKE
        strokeWidth = dp(1f)
    }

    private val rowHeightPx = dp(52f)
    private val keyGapX = dp(5f)
    private val keyGapY = dp(7f)
    private val cornerRadius = dp(7f)
    private val topPadding = dp(8f)
    private val bottomPadding = dp(10f)
    private val sidePadding = dp(5f)

    fun updateState(
        chinese: Boolean,
        enterText: String,
        forceMode: LayoutMode? = null,
        shuangpinScheme: Int = this.shuangpinScheme
    ) {
        val modeChanged = (chinese != chineseMode)
        chineseMode = chinese
        this.shuangpinScheme = shuangpinScheme
        if (modeChanged || (forceMode == LayoutMode.PINYIN_26 && !chineseMode && !capsLock)) {
            // 中文默认大写键帽（Q W E R T Y），英文默认小写（q w e r t y），点 Shift 再切大写
            shiftOn = false
            capsLock = false
        }
        enterLabel = enterText
        if (forceMode != null) {
            layoutMode = forceMode
        }
        rebuildBoxes(width, height)
        invalidate()
    }

    fun isAlphaLayout(): Boolean = layoutMode == LayoutMode.PINYIN_26

    fun toggleSymbols() {
        layoutMode = if (layoutMode == LayoutMode.SYMBOLS_123 || layoutMode == LayoutMode.SYMBOLS_MORE) {
            LayoutMode.PINYIN_26
        } else {
            LayoutMode.SYMBOLS_123
        }
        rebuildBoxes(width, height)
        invalidate()
    }

    fun toggleNumbers() {
        layoutMode = if (layoutMode == LayoutMode.NUMBER_9) {
            LayoutMode.PINYIN_26
        } else {
            LayoutMode.NUMBER_9
        }
        rebuildBoxes(width, height)
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        val totalH = (topPadding + bottomPadding + rowHeightPx * 4 + keyGapY * 3).roundToInt()
        setMeasuredDimension(w, totalH)
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        rebuildBoxes(w, h)
    }

    private fun buildRows(): List<List<KeyDef>> {
        return when (layoutMode) {
            LayoutMode.PINYIN_26 -> {
                val upperDisplay = chineseMode || shiftOn || capsLock
                val upperCode = !chineseMode && (shiftOn || capsLock)
                fun ch(c: Char): KeyDef {
                    val labelChar = if (upperDisplay) c.uppercaseChar() else c
                    val codeChar = if (upperCode) c.uppercaseChar() else c
                    return KeyDef(labelChar.toString(), KeyAction.CHAR, codeChar)
                }

                val row1 = "qwertyuiop".map { ch(it) }
                val usesSemicolon = chineseMode && shuangpinScheme == ShuangpinSchemes.SOGOU
                val row2 = "asdfghjkl".map { ch(it) } +
                    if (usesSemicolon) listOf(KeyDef(";", KeyAction.CHAR, ';')) else emptyList()
                val row3Left = if (chineseMode) {
                    KeyDef("分词 '", KeyAction.APOSTROPHE, '\'', weight = 1.45f, isFunctional = true)
                } else {
                    val shiftLabel = when {
                        capsLock -> "⇪"
                        shiftOn -> "⬆"
                        else -> "⇧"
                    }
                    KeyDef(shiftLabel, KeyAction.SHIFT, weight = 1.45f, isFunctional = true)
                }
                val row3 = listOf(row3Left) +
                    "zxcvbnm".map { ch(it) } +
                    listOf(KeyDef("⌫", KeyAction.BACKSPACE, weight = 1.45f, isFunctional = true))

                val commaChar = ','
                val dotChar = '.'
                val spaceLabel = if (chineseMode) {
                    "中 · ${ShuangpinSchemes.shortName(shuangpinScheme)}"
                } else {
                    "English"
                }
                val left123Label = if (chineseMode) "符/123" else "123"
                val row4 = listOf(
                    KeyDef(left123Label, KeyAction.LAYOUT_123, weight = 1.35f, isFunctional = true),
                    KeyDef(if (chineseMode) "，" else ",", KeyAction.CHAR, commaChar, weight = 0.9f),
                    KeyDef(spaceLabel, KeyAction.SPACE, ' ', weight = 3.5f),
                    KeyDef(if (chineseMode) "。" else ".", KeyAction.CHAR, dotChar, weight = 0.9f),
                    KeyDef("中/英", KeyAction.MODE_TOGGLE, weight = 1.25f, isFunctional = true),
                    KeyDef(enterLabel, KeyAction.ENTER, weight = 1.6f, isAccent = true)
                )
                listOf(row1, row2, row3, row4)
            }

            LayoutMode.SYMBOLS_123 -> {
                val row1 = "1234567890".map { KeyDef(it.toString(), KeyAction.CHAR, it) }
                val row2Chars = listOf('-', '/', ':', ';', '(', ')', if (chineseMode) '￥' else '$', '&', '@', '"')
                val row2 = row2Chars.map {
                    // ￥ 按键映射成 '$' 给核心转出人民币符号，避免非 ASCII 丢字符
                    val code = if (it == '￥') '$' else it
                    KeyDef(it.toString(), KeyAction.CHAR, code)
                }
                val row3 = listOf(
                    KeyDef("#+=", KeyAction.LAYOUT_MORE, weight = 1.45f, isFunctional = true),
                    KeyDef(".", KeyAction.CHAR, '.'),
                    KeyDef(",", KeyAction.CHAR, ','),
                    KeyDef("?", KeyAction.CHAR, '?'),
                    KeyDef("!", KeyAction.CHAR, '!'),
                    KeyDef("'", KeyAction.CHAR, '\''),
                    KeyDef("~", KeyAction.CHAR, '~'),
                    KeyDef("\\", KeyAction.CHAR, '\\'),
                    KeyDef("⌫", KeyAction.BACKSPACE, weight = 1.45f, isFunctional = true)
                )
                val row4 = listOf(
                    KeyDef("返回", KeyAction.LAYOUT_ALPHA, weight = 1.6f, isFunctional = true),
                    KeyDef(if (chineseMode) "、" else "/", KeyAction.CHAR, if (chineseMode) '\\' else '/', weight = 1.0f),
                    KeyDef(if (chineseMode) "空格" else "Space", KeyAction.SPACE, ' ', weight = 4.2f),
                    KeyDef(if (chineseMode) "：" else ":", KeyAction.CHAR, ':', weight = 1.0f),
                    KeyDef(enterLabel, KeyAction.ENTER, weight = 1.7f, isAccent = true)
                )
                listOf(row1, row2, row3, row4)
            }

            LayoutMode.SYMBOLS_MORE -> {
                val row1 = "[]{}#%^*+=".map { KeyDef(it.toString(), KeyAction.CHAR, it) }
                val row2 = listOf('_', '\\', '|', '~', '<', '>', '`', '$', '^', '-').map {
                    KeyDef(it.toString(), KeyAction.CHAR, it)
                }
                val row3 = listOf(
                    KeyDef("123", KeyAction.LAYOUT_123, weight = 1.45f, isFunctional = true),
                    KeyDef("《", KeyAction.CHAR, '<'),
                    KeyDef("》", KeyAction.CHAR, '>'),
                    KeyDef("【", KeyAction.CHAR, '['),
                    KeyDef("】", KeyAction.CHAR, ']'),
                    KeyDef("（", KeyAction.CHAR, '('),
                    KeyDef("）", KeyAction.CHAR, ')'),
                    KeyDef("……", KeyAction.CHAR, '^'),
                    KeyDef("⌫", KeyAction.BACKSPACE, weight = 1.45f, isFunctional = true)
                )
                val row4 = listOf(
                    KeyDef("返回", KeyAction.LAYOUT_ALPHA, weight = 1.6f, isFunctional = true),
                    KeyDef("——", KeyAction.CHAR, '_', weight = 1.0f),
                    KeyDef(if (chineseMode) "空格" else "Space", KeyAction.SPACE, ' ', weight = 4.2f),
                    KeyDef("·", KeyAction.CHAR, '`', weight = 1.0f),
                    KeyDef(enterLabel, KeyAction.ENTER, weight = 1.7f, isAccent = true)
                )
                listOf(row1, row2, row3, row4)
            }

            LayoutMode.NUMBER_9 -> {
                fun numKey(c: Char): KeyDef = KeyDef(c.toString(), KeyAction.RAW_CHAR, c, weight = 1.3f)
                fun opKey(c: Char, weight: Float = 1.0f): KeyDef =
                    KeyDef(c.toString(), KeyAction.RAW_CHAR, c, weight = weight, isFunctional = true)

                val row1 = listOf(
                    opKey('+'),
                    numKey('1'),
                    numKey('2'),
                    numKey('3'),
                    KeyDef("⌫", KeyAction.BACKSPACE, weight = 1.2f, isFunctional = true)
                )
                val row2 = listOf(
                    opKey('-'),
                    numKey('4'),
                    numKey('5'),
                    numKey('6'),
                    opKey('/', weight = 1.2f)
                )
                val row3 = listOf(
                    opKey('*'),
                    numKey('7'),
                    numKey('8'),
                    numKey('9'),
                    opKey('=', weight = 1.2f)
                )
                val row4 = listOf(
                    KeyDef("返回", KeyAction.LAYOUT_ALPHA, weight = 1.0f, isFunctional = true),
                    KeyDef("空格", KeyAction.SPACE, ' ', weight = 1.3f, isFunctional = true),
                    numKey('0'),
                    numKey('.'),
                    KeyDef(enterLabel, KeyAction.ENTER, weight = 1.2f, isAccent = true)
                )
                listOf(row1, row2, row3, row4)
            }
        }
    }

    private fun rebuildBoxes(w: Int, h: Int) {
        keyBoxes.clear()
        if (w <= 0 || h <= 0) return

        val rows = buildRows()
        val usableW = w - sidePadding * 2
        var y = topPadding

        rows.forEachIndexed { rowIdx, row ->
            val totalWeight = row.sumOf { it.weight.toDouble() }.toFloat()
            val totalGap = keyGapX * (row.size - 1)
            // 第二行 9 键在 26 键模式下左右各缩进半个键宽，贴合手机标准布局；微软/搜狗含分号为 10 键时不缩进
            val indent = if (layoutMode == LayoutMode.PINYIN_26 && rowIdx == 1 && row.size == 9) {
                (usableW - keyGapX * 9) / 20f
            } else {
                0f
            }
            val rowUsableW = usableW - indent * 2 - totalGap
            var x = sidePadding + indent

            for (def in row) {
                val kw = rowUsableW * (def.weight / totalWeight)
                keyBoxes.add(KeyBox(def, RectF(x, y, x + kw, y + rowHeightPx)))
                x += kw + keyGapX
            }
            y += rowHeightPx + keyGapY
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), bgPaint)

        val pressedSet = activePointers.values.toSet()

        for (box in keyBoxes) {
            val isPressed = pressedSet.contains(box)
            // 底部圆角阴影
            val shadowRect = RectF(box.rect.left, box.rect.top + dp(1.5f), box.rect.right, box.rect.bottom + dp(1.5f))
            canvas.drawRoundRect(shadowRect, cornerRadius, cornerRadius, shadowPaint)

            val shiftActive = box.def.action == KeyAction.SHIFT && (shiftOn || capsLock)
            val fillPaint = when {
                box.def.isAccent -> accentKeyPaint
                isPressed -> keyPressedPaint
                box.def.action == KeyAction.MODE_TOGGLE -> if (chineseMode) modeCnPaint else modeEnPaint
                shiftActive -> modeCnPaint
                box.def.action == KeyAction.SPACE && layoutMode == LayoutMode.PINYIN_26 && !chineseMode -> spaceEnPaint
                box.def.isFunctional -> funcKeyPaint
                else -> keyPaint
            }
            canvas.drawRoundRect(box.rect, cornerRadius, cornerRadius, fillPaint)

            if (box.def.action == KeyAction.MODE_TOGGLE) {
                drawDualModeLabel(canvas, box.rect)
                continue
            }

            val paint = when {
                box.def.isAccent -> accentTextPaint
                shiftActive -> activeTextPaint
                box.def.action == KeyAction.SPACE && layoutMode == LayoutMode.PINYIN_26 && !chineseMode -> enActiveTextPaint
                else -> textPaint
            }
            paint.textSize = when {
                box.def.label.length >= 4 -> sp(13f)
                box.def.label.length >= 2 -> sp(15f)
                box.def.label.length == 1 && box.def.label[0].isLowerCase() -> sp(19f)
                else -> sp(20f)
            }
            val fm = paint.fontMetrics
            val hint = if (layoutMode == LayoutMode.PINYIN_26 &&
                chineseMode &&
                shuangpinScheme != ShuangpinSchemes.FULL &&
                box.def.action == KeyAction.CHAR &&
                (box.def.code in 'a'..'z' || box.def.code == ';')
            ) {
                shuangpinKeyHint(shuangpinScheme, box.def.code)
            } else {
                null
            }
            if (hint != null) {
                val mainY = box.rect.top + box.rect.height() * 0.42f - (fm.ascent + fm.descent) / 2f
                canvas.drawText(box.def.label, box.rect.centerX(), mainY, paint)
                subTextPaint.textSize = sp(8.5f)
                val hFm = subTextPaint.fontMetrics
                val hintY = box.rect.top + box.rect.height() * 0.78f - (hFm.ascent + hFm.descent) / 2f
                canvas.drawText(hint, box.rect.centerX(), hintY, subTextPaint)
            } else if (box.def.action == KeyAction.SPACE && layoutMode != LayoutMode.NUMBER_9 && micDrawable != null) {
                val iconSize = dp(15f).roundToInt()
                val iconRight = (box.rect.right - dp(8f)).roundToInt()
                val iconLeft = iconRight - iconSize
                val iconTop = (box.rect.centerY() - iconSize / 2f).roundToInt()
                micDrawable.setTint(
                    if (layoutMode == LayoutMode.PINYIN_26 && !chineseMode) Color.parseColor("#15803D")
                    else Color.parseColor("#6B7280")
                )
                micDrawable.setBounds(iconLeft, iconTop, iconRight, iconTop + iconSize)
                micDrawable.draw(canvas)

                val cy = box.rect.centerY() - (fm.ascent + fm.descent) / 2f
                canvas.drawText(box.def.label, box.rect.centerX() - dp(4f), cy, paint)
            } else {
                val cy = box.rect.centerY() - (fm.ascent + fm.descent) / 2f
                canvas.drawText(box.def.label, box.rect.centerX(), cy, paint)
            }
        }

        // 绘制字母按键放大浮泡预览
        val pv = previewBox
        if (pv != null && (pv.def.action == KeyAction.CHAR || pv.def.action == KeyAction.RAW_CHAR) && pv.def.label.length <= 2) {
            val pw = pv.rect.width() * 1.25f
            val ph = pv.rect.height() * 1.05f
            val left = (pv.rect.centerX() - pw / 2f).coerceIn(dp(2f), width - pw - dp(2f))
            val top = (pv.rect.top - ph - dp(6f)).coerceAtLeast(dp(2f))
            val popRect = RectF(left, top, left + pw, top + ph)
            canvas.drawRoundRect(popRect, cornerRadius * 1.2f, cornerRadius * 1.2f, popupPaint)
            canvas.drawRoundRect(popRect, cornerRadius * 1.2f, cornerRadius * 1.2f, popupStrokePaint)
            textPaint.textSize = sp(24f)
            val fm = textPaint.fontMetrics
            canvas.drawText(
                pv.def.label,
                popRect.centerX(),
                popRect.centerY() - (fm.ascent + fm.descent) / 2f,
                textPaint
            )
        }
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val actionMasked = event.actionMasked
        val idx = event.actionIndex
        val pointerId = event.getPointerId(idx)

        when (actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                // 双指高速连打：前一根手指还没抬起就按下一键时，先立即提交前一根手指的字母避免丢键
                if (actionMasked == MotionEvent.ACTION_POINTER_DOWN && activePointers.isNotEmpty()) {
                    val prevEntries = activePointers.entries.toList()
                    for ((pid, pbox) in prevEntries) {
                        if (pbox.def.action == KeyAction.CHAR || pbox.def.action == KeyAction.RAW_CHAR || pbox.def.action == KeyAction.APOSTROPHE) {
                            triggerKey(pbox.def)
                            activePointers.remove(pid)
                        }
                    }
                }
                val box = findKeyAt(event.getX(idx), event.getY(idx))
                if (box != null) {
                    activePointers[pointerId] = box
                    previewBox = box
                    performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    if (box.def.action == KeyAction.BACKSPACE) {
                        startBackspaceRepeat()
                    } else if (isLongPressKey(box.def.action)) {
                        scheduleLongPress(pointerId, box)
                    }
                    invalidate()
                }
            }

            MotionEvent.ACTION_MOVE -> {
                for (i in 0 until event.pointerCount) {
                    val pid = event.getPointerId(i)
                    val cur = activePointers[pid] ?: continue
                    val next = findKeyAt(event.getX(i), event.getY(i))
                    if (next != null && next != cur) {
                        cancelLongPress(pid)
                        if (cur.def.action == KeyAction.BACKSPACE) {
                            stopBackspaceRepeat()
                        }
                        activePointers[pid] = next
                        previewBox = next
                        if (next.def.action == KeyAction.BACKSPACE) {
                            startBackspaceRepeat()
                        }
                        invalidate()
                    }
                }
            }

            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                cancelLongPress(pointerId)
                stopBackspaceRepeat()
                val box = activePointers.remove(pointerId)
                if (previewBox == box) {
                    previewBox = null
                }
                val consumedByLongPress = longPressConsumedPointers.remove(pointerId)
                if (box != null && !consumedByLongPress) {
                    triggerKey(box.def)
                }
                invalidate()
            }

            MotionEvent.ACTION_CANCEL -> {
                cancelAllLongPresses()
                stopBackspaceRepeat()
                activePointers.clear()
                longPressConsumedPointers.clear()
                previewBox = null
                invalidate()
            }
        }
        return true
    }

    private fun triggerKey(def: KeyDef) {
        when (def.action) {
            KeyAction.LAYOUT_123 -> {
                layoutMode = LayoutMode.SYMBOLS_123
                rebuildBoxes(width, height)
                invalidate()
            }
            KeyAction.LAYOUT_MORE -> {
                layoutMode = LayoutMode.SYMBOLS_MORE
                rebuildBoxes(width, height)
                invalidate()
            }
            KeyAction.LAYOUT_ALPHA -> {
                layoutMode = LayoutMode.PINYIN_26
                rebuildBoxes(width, height)
                invalidate()
            }
            KeyAction.SHIFT -> {
                val now = System.currentTimeMillis()
                if (shiftOn && !capsLock && now - lastShiftTapTime < 350L) {
                    capsLock = true
                } else if (capsLock) {
                    capsLock = false
                    shiftOn = false
                } else {
                    shiftOn = !shiftOn
                }
                lastShiftTapTime = now
                rebuildBoxes(width, height)
                invalidate()
            }
            else -> {
                onKeyAction?.invoke(def)
                if (def.action == KeyAction.CHAR && def.code.isLetter() && shiftOn && !capsLock && !chineseMode) {
                    shiftOn = false
                    rebuildBoxes(width, height)
                    invalidate()
                }
            }
        }
    }

    private fun shuangpinKeyHint(scheme: Int, key: Char): String? {
        if (scheme != ShuangpinSchemes.SOGOU) return null
        return when (key) {
            'q' -> "iu"; 'w' -> "ia/ua"; 'r' -> "uan"; 't' -> "ue"; 'y' -> "uai"
            'u' -> "sh"; 'i' -> "ch"; 'o' -> "uo"; 'p' -> "un"
            's' -> "ong"; 'd' -> "ang"; 'f' -> "en"; 'g' -> "eng"; 'h' -> "ang"
            'j' -> "an"; 'k' -> "ao"; 'l' -> "ai"; ';' -> "ing"
            'z' -> "ei"; 'x' -> "ie"; 'c' -> "iao"; 'v' -> "zh/ui"; 'b' -> "ou"
            'n' -> "in"; 'm' -> "ian"
            else -> null
        }
    }

    private fun drawDualModeLabel(canvas: Canvas, rect: RectF) {
        val leftPaint = if (chineseMode) activeTextPaint else subTextPaint
        val slashPaint = subTextPaint
        val rightPaint = if (!chineseMode) enActiveTextPaint else subTextPaint

        val primarySize = sp(15f)
        val secondarySize = sp(12f)
        leftPaint.textSize = if (chineseMode) primarySize else secondarySize
        slashPaint.textSize = secondarySize
        rightPaint.textSize = if (!chineseMode) primarySize else secondarySize

        val wLeft = leftPaint.measureText("中")
        val wSlash = slashPaint.measureText("/")
        val wRight = rightPaint.measureText("英")
        val totalW = wLeft + wSlash + wRight
        var startX = rect.centerX() - totalW / 2f

        val fm = (if (chineseMode) leftPaint else rightPaint).fontMetrics
        val baseline = rect.centerY() - (fm.ascent + fm.descent) / 2f

        canvas.drawText("中", startX + wLeft / 2f, baseline, leftPaint)
        startX += wLeft
        canvas.drawText("/", startX + wSlash / 2f, baseline, slashPaint)
        startX += wSlash
        canvas.drawText("英", startX + wRight / 2f, baseline, rightPaint)
    }

    private fun findKeyAt(x: Float, y: Float): KeyBox? {
        return keyBoxes.firstOrNull { it.rect.contains(x, y) }
            ?: keyBoxes.minByOrNull { box ->
                val dx = (x - box.rect.centerX())
                val dy = (y - box.rect.centerY())
                dx * dx + dy * dy
            }
    }

    private fun isLongPressKey(action: KeyAction): Boolean {
        return (action == KeyAction.SPACE && onSpaceLongPress != null) ||
            (action == KeyAction.MODE_TOGGLE && onModeLongPress != null)
    }

    private fun scheduleLongPress(pointerId: Int, box: KeyBox) {
        cancelLongPress(pointerId)
        val r = Runnable {
            longPressRunnables.remove(pointerId)
            val current = activePointers[pointerId] ?: return@Runnable
            if (current.def.action != box.def.action) return@Runnable
            longPressConsumedPointers.add(pointerId)
            if (previewBox == current) {
                previewBox = null
            }
            performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
            when (box.def.action) {
                KeyAction.SPACE -> onSpaceLongPress?.invoke()
                KeyAction.MODE_TOGGLE -> onModeLongPress?.invoke()
                else -> Unit
            }
            invalidate()
        }
        longPressRunnables[pointerId] = r
        handler.postDelayed(r, 420L)
    }

    private fun cancelLongPress(pointerId: Int) {
        longPressRunnables.remove(pointerId)?.let { handler.removeCallbacks(it) }
    }

    private fun cancelAllLongPresses() {
        longPressRunnables.values.forEach { handler.removeCallbacks(it) }
        longPressRunnables.clear()
    }

    private fun startBackspaceRepeat() {
        stopBackspaceRepeat()
        val r = object : Runnable {
            override fun run() {
                onKeyAction?.invoke(KeyDef("⌫", KeyAction.BACKSPACE))
                performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                handler.postDelayed(this, 55L)
            }
        }
        repeatRunnable = r
        handler.postDelayed(r, 380L)
    }

    private fun stopBackspaceRepeat() {
        repeatRunnable?.let { handler.removeCallbacks(it) }
        repeatRunnable = null
    }

    private fun dp(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, resources.displayMetrics)

    private fun sp(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)
}
