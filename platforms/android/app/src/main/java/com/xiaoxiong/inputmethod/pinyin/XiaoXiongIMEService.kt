package com.xiaoxiong.inputmethod.pinyin

import android.graphics.Color
import android.inputmethodservice.InputMethodService
import android.text.InputType
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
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
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.parseColor("#E6E9EF"))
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
            onToggleMode = {
                voiceController.dismiss()
                applyEngineState(EngineBridge.processKey(EngineKeys.TOGGLE_ENGLISH))
            }
            onCycleScheme = {
                EngineBridge.cycleShuangpinScheme(this@XiaoXiongIMEService)
                refreshUi(EngineBridge.currentState())
            }
            onClearInput = {
                expanded = false
                voiceController.dismiss()
                applyEngineState(EngineBridge.processKey(EngineKeys.ESCAPE))
            }
            onHideKeyboard = {
                voiceController.dismiss()
                requestHideSelf(0)
            }
            onVoiceClick = {
                expanded = false
                voiceController.startVoiceInput()
            }
        }

        val bodyFrame = FrameLayout(this)

        keyboardView = KeyboardView(this).apply {
            onKeyAction = { def -> handleVirtualKey(def) }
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

        root.addView(
            candidateBar,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
        )
        root.addView(
            bodyFrame,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
        )

        val st = EngineBridge.currentState()
        refreshUi(st)
        return root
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

    private fun refreshUi(state: EngineState) {
        if (!::candidateBar.isInitialized || !::keyboardView.isInitialized) return
        val scheme = EngineBridge.getShuangpinScheme(this)
        candidateBar.render(state, expanded, scheme)
        keyboardView.updateState(state.chineseMode, resolveEnterLabel(), shuangpinScheme = scheme)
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
