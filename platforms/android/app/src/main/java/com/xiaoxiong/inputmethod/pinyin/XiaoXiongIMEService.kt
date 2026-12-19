package com.xiaoxiong.inputmethod.pinyin

import android.content.Intent
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.ColorDrawable
import android.inputmethodservice.InputMethodService
import android.text.InputType
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.inputmethod.EditorInfo
import android.widget.FrameLayout
import android.widget.GridLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * 小熊拼音 Android 输入法核心服务。
 */
class XiaoXiongIMEService : InputMethodService() {

    private lateinit var rootView: LinearLayout
    private lateinit var candidateBar: CandidateBarView
    private lateinit var keyboardView: KeyboardView
    private lateinit var expandOverlay: ScrollView
    private lateinit var expandGrid: GridLayout
    private lateinit var voiceController: VoiceInputController

    private var expanded = false
    private var currentImeOptions = EditorInfo.IME_ACTION_NONE
    private var hasComposing = false

    override fun onCreate() {
        super.onCreate()
        EngineBridge.ensureInitialized(this)
    }

    override fun onCreateInputView(): View {
        rootView = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.TRANSPARENT)
        }

        candidateBar = CandidateBarView(this).apply {
            onCandidateClick = { idx ->
                expanded = false
                applyEngineState(EngineBridge.selectCandidate(idx))
            }
            onAssociationClick = { idx ->
                applyEngineState(EngineBridge.processKey(EngineKeys.SELECT_ASSOC, idx))
            }
            onToggleExpand = {
                expanded = !expanded
                refreshUi(EngineBridge.currentState())
            }
            onCommitRawInput = {
                expanded = false
                voiceController.dismiss()
                applyEngineState(EngineBridge.processKey(EngineKeys.ENTER))
            }
            onClearInput = {
                expanded = false
                voiceController.dismiss()
                applyEngineState(EngineBridge.processKey(EngineKeys.ESCAPE))
            }
            onOpenSettings = {
                expanded = false
                voiceController.dismiss()
                try {
                    startActivity(
                        Intent(this@XiaoXiongIMEService, MainActivity::class.java).apply {
                            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                        }
                    )
                } catch (_: Throwable) {
                    // 忽略系统限制后台启动的异常
                }
            }
            onVoiceClick = {
                expanded = false
                voiceController.startVoiceInput()
            }
            onSwitchScheme = {
                expanded = false
                voiceController.dismiss()
                if (keyboardView.isAlphaLayout()) {
                    EngineBridge.cycleShuangpinScheme(this@XiaoXiongIMEService)
                    refreshUi(EngineBridge.currentState())
                } else {
                    // 在数字/符号页点“全拼/双拼”时先切回 26 键继续打字，不误改当前方案
                    refreshUi(EngineBridge.currentState(), KeyboardView.LayoutMode.PINYIN_26)
                }
            }
            onToggleSymbols = {
                expanded = false
                voiceController.dismiss()
                keyboardView.toggleSymbols()
            }
            onToggleNumbers = {
                expanded = false
                voiceController.dismiss()
                keyboardView.toggleNumbers()
            }
            onHideKeyboard = {
                expanded = false
                voiceController.dismiss()
                requestHideSelf(0)
            }
        }

        val bodyFrame = FrameLayout(this).apply {
            setBackgroundColor(Color.parseColor("#E6E9EF"))
        }

        keyboardView = KeyboardView(this).apply {
            onKeyAction = { def -> handleVirtualKey(def) }
            onSpaceLongPress = {
                expanded = false
                voiceController.startVoiceInput()
            }
            onModeLongPress = {
                EngineBridge.cycleShuangpinScheme(this@XiaoXiongIMEService)
                refreshUi(EngineBridge.currentState())
            }
        }

        voiceController = VoiceInputController(
            context = this,
            onCommitText = { text ->
                currentInputConnection?.commitText(text, 1)
                refreshUi(EngineBridge.currentState())
            },
            onSwitchInputMethod = { imeId ->
                switchInputMethod(imeId)
            }
        )

        expandGrid = GridLayout(this).apply {
            columnCount = 4
            setPadding(dp(8), dp(8), dp(8), dp(8))
        }
        expandOverlay = ScrollView(this).apply {
            setBackgroundColor(Color.parseColor("#F5F7FA"))
            isClickable = true
            visibility = View.GONE
            addView(
                expandGrid,
                ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT
                )
            )
        }

        bodyFrame.addView(
            keyboardView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT
            )
        )
        bodyFrame.addView(
            expandOverlay,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )
        bodyFrame.addView(
            voiceController.overlayView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        rootView.addView(
            candidateBar,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
        )
        rootView.addView(
            bodyFrame,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
        )

        val st = EngineBridge.currentState()
        refreshUi(st)
        return rootView
    }

    override fun onConfigureWindow(win: Window, isFullscreen: Boolean, isCandidatesOnly: Boolean) {
        super.onConfigureWindow(win, isFullscreen, isCandidatesOnly)
        if (!isFullscreen) {
            win.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
            win.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        }
    }

    override fun onComputeInsets(outInsets: Insets) {
        super.onComputeInsets(outInsets)
        if (isFullscreenMode || !::rootView.isInitialized) return
        val decorH = window?.window?.decorView?.height ?: 0
        if (rootView.visibility != View.VISIBLE) {
            outInsets.contentTopInsets = decorH
            outInsets.visibleTopInsets = decorH
            outInsets.touchableInsets = Insets.TOUCHABLE_INSETS_VISIBLE
            outInsets.touchableRegion.setEmpty()
            return
        }

        // 将悬浮拼音槽位排除在 contentTopInsets/visibleTopInsets 之外，确保拼音出现/消失时不挤动宿主页面
        val w: Int
        val barTop: Int
        val bottom: Int
        if (rootView.height > 0) {
            val rootLoc = IntArray(2)
            rootView.getLocationInWindow(rootLoc)
            w = rootView.width
            barTop = if (candidateBar.height > 0) {
                candidateBar.getMainBarTopInWindow()
            } else {
                rootLoc[1] + candidateBar.floatingHeaderHeightPx
            }
            bottom = rootLoc[1] + rootView.height
        } else {
            w = resources.displayMetrics.widthPixels
            rootView.measure(
                View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED)
            )
            barTop = (decorH - rootView.measuredHeight + candidateBar.floatingHeaderHeightPx).coerceAtLeast(0)
            bottom = decorH
        }

        outInsets.contentTopInsets = barTop
        outInsets.visibleTopInsets = barTop
        outInsets.touchableInsets = Insets.TOUCHABLE_INSETS_REGION
        outInsets.touchableRegion.set(0, barTop, w, bottom)
        val capsuleRect = Rect()
        if (candidateBar.getFloatingCapsuleWindowRect(capsuleRect)) {
            outInsets.touchableRegion.union(capsuleRect)
        }
    }

    override fun onStartInput(attribute: EditorInfo?, restarting: Boolean) {
        super.onStartInput(attribute, restarting)
        EngineBridge.reset()
        hasComposing = false
        expanded = false
        currentImeOptions = attribute?.imeOptions ?: EditorInfo.IME_ACTION_NONE
    }

    override fun onEvaluateInputViewShown(): Boolean {
        super.onEvaluateInputViewShown()
        return true
    }

    override fun onStartInputView(info: EditorInfo?, restarting: Boolean) {
        super.onStartInputView(info, restarting)
        EngineBridge.reset()
        hasComposing = false
        expanded = false
        currentImeOptions = info?.imeOptions ?: EditorInfo.IME_ACTION_NONE

        val inputType = info?.inputType ?: 0
        val cls = inputType and InputType.TYPE_MASK_CLASS
        val forcedLayout = if (cls == InputType.TYPE_CLASS_NUMBER || cls == InputType.TYPE_CLASS_PHONE) {
            KeyboardView.LayoutMode.SYMBOLS_123
        } else {
            KeyboardView.LayoutMode.PINYIN_26
        }

        val st = EngineBridge.currentState()
        val scheme = EngineBridge.getShuangpinScheme(this)
        keyboardView.updateState(st.chineseMode, resolveEnterLabel(), forcedLayout, scheme)
        candidateBar.render(st, expanded = false, shuangpinScheme = scheme)
        expandOverlay.visibility = View.GONE
        rootView.requestLayout()
        if (::voiceController.isInitialized) {
            voiceController.dismiss()
            val pendingVoiceText = VoiceBridgeState.consumePendingCommittedText()
            if (!pendingVoiceText.isNullOrEmpty()) {
                currentInputConnection?.commitText(pendingVoiceText, 1)
            } else if (VoiceBridgeState.consumeAutoStartVoice()) {
                keyboardView.post {
                    voiceController.startVoiceInput()
                }
            }
        }
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        super.onFinishInputView(finishingInput)
        if (hasComposing) {
            currentInputConnection?.finishComposingText()
            hasComposing = false
        }
        EngineBridge.reset()
        expanded = false
        if (::expandOverlay.isInitialized) {
            expandOverlay.visibility = View.GONE
        }
        if (::voiceController.isInitialized) {
            voiceController.dismiss()
        }
    }

    override fun onDestroy() {
        if (::voiceController.isInitialized) {
            voiceController.destroy()
        }
        super.onDestroy()
    }

    private fun handleVirtualKey(def: KeyboardView.KeyDef) {
        when (def.action) {
            KeyboardView.KeyAction.MODE_TOGGLE -> {
                expanded = false
                applyEngineState(EngineBridge.processKey(EngineKeys.TOGGLE_ENGLISH))
            }
            KeyboardView.KeyAction.BACKSPACE -> {
                val st = EngineBridge.processKey(EngineKeys.BACKSPACE)
                if (st.handled) {
                    applyEngineState(st)
                } else {
                    sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL)
                    refreshUi(st)
                }
            }
            KeyboardView.KeyAction.ENTER -> {
                val st = EngineBridge.processKey(EngineKeys.ENTER)
                if (st.handled) {
                    applyEngineState(st)
                } else {
                    performEnterAction()
                    refreshUi(st)
                }
            }
            KeyboardView.KeyAction.SPACE -> {
                val st = EngineBridge.processKey(EngineKeys.SPACE)
                if (st.handled) {
                    applyEngineState(st)
                } else {
                    currentInputConnection?.commitText(" ", 1)
                    refreshUi(st)
                }
            }
            KeyboardView.KeyAction.APOSTROPHE -> {
                val st = EngineBridge.processKey(EngineKeys.CHAR, '\''.code)
                if (st.handled) {
                    applyEngineState(st)
                } else {
                    currentInputConnection?.commitText("'", 1)
                    refreshUi(st)
                }
            }
            KeyboardView.KeyAction.CHAR -> {
                val st = EngineBridge.processKey(EngineKeys.CHAR, def.code.code)
                if (st.handled) {
                    applyEngineState(st)
                } else {
                    currentInputConnection?.commitText(def.code.toString(), 1)
                    refreshUi(st)
                }
            }
            KeyboardView.KeyAction.RAW_CHAR -> {
                // 数字九宫格直接原样上屏，避免中文模式下 '.' 等符号被映射成全角标点
                currentInputConnection?.commitText(def.code.toString(), 1)
                refreshUi(EngineBridge.currentState())
            }
            else -> Unit
        }
    }

    private fun applyEngineState(state: EngineState) {
        val ic = currentInputConnection
        if (ic != null) {
            val committed = state.committedText
            if (!committed.isNullOrEmpty()) {
                ic.commitText(committed, 1)
                hasComposing = false
            }
            if (state.preedit.isNotEmpty()) {
                ic.setComposingText(state.preedit, 1)
                hasComposing = true
            } else if (hasComposing) {
                ic.finishComposingText()
                hasComposing = false
            }
        }
        if (state.candidates.isEmpty()) {
            expanded = false
        }
        refreshUi(state)
    }

    private fun refreshUi(state: EngineState, forceLayout: KeyboardView.LayoutMode? = null) {
        if (!::candidateBar.isInitialized || !::keyboardView.isInitialized) return
        val scheme = EngineBridge.getShuangpinScheme(this)
        candidateBar.render(state, expanded, scheme)
        keyboardView.updateState(state.chineseMode, resolveEnterLabel(), forceLayout, shuangpinScheme = scheme)
        renderExpandOverlay(state)
    }

    private fun renderExpandOverlay(state: EngineState) {
        if (!expanded || state.candidates.isEmpty()) {
            expandOverlay.visibility = View.GONE
            return
        }
        expandGrid.removeAllViews()
        state.candidates.forEachIndexed { idx, cand ->
            val btn = TextView(this).apply {
                text = cand.text
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 17f)
                setTextColor(Color.parseColor("#111827"))
                gravity = Gravity.CENTER
                setPadding(dp(8), dp(12), dp(8), dp(12))
                setBackgroundColor(Color.WHITE)
                setOnClickListener {
                    expanded = false
                    applyEngineState(EngineBridge.selectCandidate(idx))
                }
            }
            val lp = GridLayout.LayoutParams().apply {
                width = 0
                columnSpec = GridLayout.spec(GridLayout.UNDEFINED, 1f)
                setMargins(dp(3), dp(3), dp(3), dp(3))
            }
            expandGrid.addView(btn, lp)
        }
        expandOverlay.visibility = View.VISIBLE
    }

    private fun performEnterAction() {
        val ic = currentInputConnection ?: return
        val action = currentImeOptions and EditorInfo.IME_MASK_ACTION
        val noEnterAction = (currentImeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION) != 0
        if (!noEnterAction && action != EditorInfo.IME_ACTION_NONE && action != EditorInfo.IME_ACTION_UNSPECIFIED) {
            ic.performEditorAction(action)
        } else {
            sendDownUpKeyEvents(KeyEvent.KEYCODE_ENTER)
        }
    }

    private fun resolveEnterLabel(): String {
        if ((currentImeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION) != 0) {
            return "换行"
        }
        return when (currentImeOptions and EditorInfo.IME_MASK_ACTION) {
            EditorInfo.IME_ACTION_SEARCH -> "搜索"
            EditorInfo.IME_ACTION_SEND -> "发送"
            EditorInfo.IME_ACTION_GO -> "前往"
            EditorInfo.IME_ACTION_NEXT -> "下一项"
            EditorInfo.IME_ACTION_DONE -> "完成"
            else -> "换行"
        }
    }

    private fun dp(v: Int): Int =
        TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP,
            v.toFloat(),
            resources.displayMetrics
        ).toInt()
}
