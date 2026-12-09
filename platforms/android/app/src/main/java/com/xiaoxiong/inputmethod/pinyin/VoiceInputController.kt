package com.xiaoxiong.inputmethod.pinyin

import android.Manifest
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.speech.RecognitionListener
import android.speech.RecognitionService
import android.speech.RecognizerIntent
import android.speech.SpeechRecognizer
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.max
import kotlin.math.min

/**
 * 语音输入控制器：
 * 1) 优先使用系统 SpeechRecognizer 在键盘面板内直接完成语音识别并上屏；
 * 2) 若无后台 RecognitionService，降级为系统语音识别弹窗或已启用的语音输入法；
 * 3) 若均不可用，在面板内给出明确提示与输入法设置入口。
 */
class VoiceInputController(
    private val context: Context,
    private val onCommitText: (String) -> Unit,
    private val onSwitchInputMethod: (String) -> Unit
) {

    val overlayView: LinearLayout

    private val micCircle: LinearLayout
    private val micIcon: ImageView
    private val statusText: TextView
    private val previewText: TextView
    private val secondaryBtn: TextView
    private val primaryBtn: TextView

    private val appContext = context.applicationContext
    private val mainHandler = Handler(Looper.getMainLooper())
    private var speechRecognizer: SpeechRecognizer? = null
    private var readyTimeoutRunnable: Runnable? = null
    private var serviceCandidates: List<ComponentName?> = emptyList()
    private var candidateIndex = 0
    private var sessionId = 0L
    private var listening = false
    private var readyReceived = false

    private enum class SecondaryAction {
        NONE,
        SYSTEM_DIALOG,
        IME_PICKER,
        IME_SETTINGS
    }

    private enum class PrimaryAction {
        FINISH_LISTENING,
        RETRY,
        REQUEST_PERMISSION
    }

    private var secondaryAction = SecondaryAction.NONE
    private var primaryAction = PrimaryAction.FINISH_LISTENING

    init {
        overlayView = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(Color.parseColor("#F5F7FA"))
            setPadding(dp(20), dp(14), dp(20), dp(14))
            isClickable = true
            visibility = View.GONE
        }

        micCircle = LinearLayout(context).apply {
            gravity = Gravity.CENTER
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(Color.parseColor("#DBEAFE"))
            }
        }
        micIcon = ImageView(context).apply {
            setImageResource(R.drawable.ic_mic)
            setColorFilter(Color.parseColor("#2563EB"))
        }
        micCircle.addView(micIcon, LinearLayout.LayoutParams(dp(28), dp(28)))

        statusText = TextView(context).apply {
            setTextColor(Color.parseColor("#111827"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
            setPadding(0, dp(10), 0, dp(4))
        }

        previewText = TextView(context).apply {
            setTextColor(Color.parseColor("#4B5563"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            gravity = Gravity.CENTER
            maxLines = 3
            setPadding(dp(8), dp(2), dp(8), dp(12))
        }

        val btnRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
        }

        val cancelBtn = makeButton("取消", primary = false) { _ ->
            dismiss()
        }
        secondaryBtn = makeButton("系统语音", primary = false) { _ ->
            when (secondaryAction) {
                SecondaryAction.SYSTEM_DIALOG -> {
                    dismiss()
                    VoiceBridgeActivity.launchSystemRecognize(context)
                }
                SecondaryAction.IME_PICKER -> {
                    dismiss()
                    showInputMethodPicker()
                }
                SecondaryAction.IME_SETTINGS -> {
                    dismiss()
                    openInputMethodSettings()
                }
                SecondaryAction.NONE -> Unit
            }
        }.apply {
            visibility = View.GONE
        }
        primaryBtn = makeButton("说完", primary = true) { btn ->
            when (primaryAction) {
                PrimaryAction.FINISH_LISTENING -> {
                    if (listening) {
                        statusText.text = "正在识别结果..."
                        btn.isEnabled = false
                        speechRecognizer?.stopListening()
                    }
                }
                PrimaryAction.RETRY -> startVoiceInput()
                PrimaryAction.REQUEST_PERMISSION -> {
                    VoiceBridgeState.scheduleAutoStartVoice()
                    VoiceBridgeActivity.launchPermissionRequest(context)
                }
            }
        }

        btnRow.addView(cancelBtn)
        btnRow.addView(secondaryBtn)
        btnRow.addView(primaryBtn)

        overlayView.addView(micCircle, LinearLayout.LayoutParams(dp(56), dp(56)))
        overlayView.addView(
            statusText,
            LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            )
        )
        overlayView.addView(
            previewText,
            LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            )
        )
        overlayView.addView(
            btnRow,
            LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            )
        )
    }

    fun startVoiceInput() {
        // 1) 麦克风权限检查：无论系统是否允许服务后台弹窗，都先展示键盘内面板避免“无反应”
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            showPermissionState()
            VoiceBridgeState.scheduleAutoStartVoice()
            VoiceBridgeActivity.launchPermissionRequest(context)
            return
        }

        // 2) 优先用 SpeechRecognizer 在键盘面板内直接识别（按默认 -> 其余已安装服务依次探测）
        serviceCandidates = buildRecognizerCandidates()
        candidateIndex = 0
        if (serviceCandidates.isNotEmpty() || SpeechRecognizer.isRecognitionAvailable(appContext)) {
            if (serviceCandidates.isEmpty()) {
                serviceCandidates = listOf(null)
            }
            startInlineSpeechRecognizer()
            return
        }

        // 3) 其次尝试系统语音识别 Activity（同时展示键盘内操作兜底，防止后台弹窗被系统拦截）
        if (VoiceBridgeActivity.canLaunchSystemRecognize(context)) {
            showSystemDialogFallbackState()
            VoiceBridgeActivity.launchSystemRecognize(context)
            return
        }

        // 4) 尝试切换到其他已启用的语音输入法
        val voiceImeId = findEnabledVoiceImeId()
        if (voiceImeId != null) {
            onSwitchInputMethod(voiceImeId)
            return
        }

        // 5) 没有任何可用系统语音引擎时，给出友好提示与输入法切换入口
        showUnavailableState()
    }

    fun dismiss() {
        sessionId++
        listening = false
        readyReceived = false
        clearReadyTimeout()
        destroyRecognizer()
        overlayView.visibility = View.GONE
        micCircle.scaleX = 1f
        micCircle.scaleY = 1f
    }

    fun destroy() {
        dismiss()
    }

    private fun startInlineSpeechRecognizer() {
        val currentSession = ++sessionId
        clearReadyTimeout()
        destroyRecognizer()

        val targetComponent = serviceCandidates.getOrNull(candidateIndex)
        val serviceLabel = targetComponent?.packageName ?: resolveDefaultRecognizerPackage() ?: "系统默认"

        val recognizer = createFreshRecognizer(targetComponent)
        if (recognizer == null) {
            if (tryNextRecognizerCandidate()) return
            if (VoiceBridgeActivity.canLaunchSystemRecognize(context)) {
                showSystemDialogFallbackState()
                VoiceBridgeActivity.launchSystemRecognize(context)
            } else {
                showErrorState("语音识别初始化失败（$serviceLabel）")
            }
            return
        }

        listening = true
        readyReceived = false
        setMicActiveStyle(true)
        statusText.text = "正在启动麦克风..."
        previewText.text = "正在连接语音服务：$serviceLabel"
        secondaryAction = SecondaryAction.NONE
        secondaryBtn.visibility = View.GONE
        primaryAction = PrimaryAction.FINISH_LISTENING
        primaryBtn.text = "说完"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.VISIBLE
        showOverlay()

        val timeoutTask = Runnable {
            if (currentSession != sessionId || readyReceived) return@Runnable
            listening = false
            destroyRecognizer()
            if (tryNextRecognizerCandidate()) return@Runnable
            showErrorState("语音服务启动超时（$serviceLabel 未响应）")
        }
        readyTimeoutRunnable = timeoutTask
        mainHandler.postDelayed(timeoutTask, READY_TIMEOUT_MS)

        recognizer.setRecognitionListener(object : RecognitionListener {
            override fun onReadyForSpeech(params: Bundle?) {
                if (currentSession != sessionId) return
                readyReceived = true
                clearReadyTimeout()
                statusText.text = "正在聆听，请说话..."
                previewText.text = "请用中文说出你想输入的内容"
            }

            override fun onBeginningOfSpeech() {
                if (currentSession != sessionId) return
                readyReceived = true
                clearReadyTimeout()
                statusText.text = "正在识别..."
            }

            override fun onRmsChanged(rmsdB: Float) {
                if (currentSession != sessionId || !listening) return
                val normalized = max(0f, min(1f, (rmsdB + 2f) / 12f))
                val scale = 1f + normalized * 0.16f
                micCircle.scaleX = scale
                micCircle.scaleY = scale
            }

            override fun onBufferReceived(buffer: ByteArray?) = Unit

            override fun onEndOfSpeech() {
                if (currentSession != sessionId) return
                clearReadyTimeout()
                listening = false
                micCircle.scaleX = 1f
                micCircle.scaleY = 1f
                statusText.text = "正在生成文字..."
                primaryBtn.isEnabled = false
            }

            override fun onError(error: Int) {
                if (currentSession != sessionId) return
                clearReadyTimeout()
                listening = false
                micCircle.scaleX = 1f
                micCircle.scaleY = 1f
                if (!readyReceived && tryNextRecognizerCandidate()) return
                showErrorState("${mapErrorMessage(error)}（$serviceLabel）")
            }

            override fun onResults(results: Bundle?) {
                if (currentSession != sessionId) return
                clearReadyTimeout()
                listening = false
                micCircle.scaleX = 1f
                micCircle.scaleY = 1f
                val text = results
                    ?.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION)
                    ?.firstOrNull()
                    ?.trim()
                    .orEmpty()
                if (text.isNotEmpty()) {
                    dismiss()
                    onCommitText(text)
                } else {
                    showErrorState("未识别到语音，请重试")
                }
            }

            override fun onPartialResults(partialResults: Bundle?) {
                if (currentSession != sessionId) return
                readyReceived = true
                clearReadyTimeout()
                val partial = partialResults
                    ?.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION)
                    ?.firstOrNull()
                    ?.trim()
                    .orEmpty()
                if (partial.isNotEmpty()) {
                    previewText.text = partial
                }
            }

            override fun onEvent(eventType: Int, params: Bundle?) = Unit
        })

        val intent = Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).apply {
            putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
            putExtra(RecognizerIntent.EXTRA_LANGUAGE, "zh-CN")
            putExtra(RecognizerIntent.EXTRA_LANGUAGE_PREFERENCE, "zh-CN")
            putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true)
            putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 3)
            putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, context.packageName)
        }

        try {
            recognizer.startListening(intent)
        } catch (_: Throwable) {
            clearReadyTimeout()
            listening = false
            destroyRecognizer()
            if (tryNextRecognizerCandidate()) return
            if (VoiceBridgeActivity.canLaunchSystemRecognize(context)) {
                showSystemDialogFallbackState()
                VoiceBridgeActivity.launchSystemRecognize(context)
            } else {
                showErrorState("无法启动语音识别服务（$serviceLabel）")
            }
        }
    }

    private fun tryNextRecognizerCandidate(): Boolean {
        if (candidateIndex + 1 < serviceCandidates.size) {
            candidateIndex++
            startInlineSpeechRecognizer()
            return true
        }
        return false
    }

    private fun clearReadyTimeout() {
        readyTimeoutRunnable?.let { mainHandler.removeCallbacks(it) }
        readyTimeoutRunnable = null
    }

    private fun showPermissionState() {
        setMicActiveStyle(false)
        statusText.text = "需要麦克风权限"
        previewText.text = "请在弹窗中允许录音；若手机拦截了后台弹窗，请打开桌面「小熊拼音」点“开启麦克风权限”"
        primaryAction = PrimaryAction.REQUEST_PERMISSION
        primaryBtn.text = "去授权"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.VISIBLE
        secondaryAction = SecondaryAction.IME_PICKER
        secondaryBtn.text = "切换输入法"
        secondaryBtn.visibility = View.VISIBLE
        showOverlay()
    }

    private fun showSystemDialogFallbackState() {
        setMicActiveStyle(false)
        statusText.text = "正在调起系统语音识别..."
        previewText.text = "若未弹出系统语音窗，可能是手机限制了输入法后台弹窗；也可点“切换输入法”临时切到讯飞/小艺"
        primaryAction = PrimaryAction.RETRY
        primaryBtn.text = "重试"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.VISIBLE
        secondaryAction = SecondaryAction.IME_PICKER
        secondaryBtn.text = "切换输入法"
        secondaryBtn.visibility = View.VISIBLE
        showOverlay()
    }

    private fun showErrorState(message: String) {
        setMicActiveStyle(false)
        statusText.text = message
        previewText.text = "点击“重试”继续语音输入，或点击“取消”返回键盘"
        primaryAction = PrimaryAction.RETRY
        primaryBtn.text = "重试"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.VISIBLE

        if (VoiceBridgeActivity.canLaunchSystemRecognize(context)) {
            secondaryAction = SecondaryAction.SYSTEM_DIALOG
            secondaryBtn.text = "系统语音"
            secondaryBtn.visibility = View.VISIBLE
        } else {
            secondaryAction = SecondaryAction.IME_PICKER
            secondaryBtn.text = "切换输入法"
            secondaryBtn.visibility = View.VISIBLE
        }
        showOverlay()
    }

    private fun showUnavailableState() {
        setMicActiveStyle(false)
        statusText.text = "未检测到系统语音识别服务"
        previewText.text = "当前手机未开放内置语音识别接口；可勾选启用系统/讯飞输入法后点“切换输入法”临时切换"
        primaryAction = PrimaryAction.RETRY
        primaryBtn.text = "重试"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.GONE
        secondaryAction = SecondaryAction.IME_PICKER
        secondaryBtn.text = "切换输入法"
        secondaryBtn.visibility = View.VISIBLE
        showOverlay()
    }

    private fun showOverlay() {
        overlayView.visibility = View.VISIBLE
        overlayView.bringToFront()
        overlayView.requestLayout()
    }

    private fun setMicActiveStyle(active: Boolean) {
        val bg = micCircle.background as? GradientDrawable ?: return
        if (active) {
            bg.setColor(Color.parseColor("#DBEAFE"))
            micIcon.setColorFilter(Color.parseColor("#2563EB"))
        } else {
            bg.setColor(Color.parseColor("#E5E7EB"))
            micIcon.setColorFilter(Color.parseColor("#6B7280"))
        }
    }

    private fun createFreshRecognizer(component: ComponentName?): SpeechRecognizer? {
        speechRecognizer = try {
            if (component != null) {
                SpeechRecognizer.createSpeechRecognizer(appContext, component)
            } else {
                SpeechRecognizer.createSpeechRecognizer(appContext)
            }
        } catch (_: Throwable) {
            null
        }
        return speechRecognizer
    }

    private fun destroyRecognizer() {
        try {
            speechRecognizer?.cancel()
        } catch (_: Throwable) {
            // 忽略取消异常
        }
        try {
            speechRecognizer?.destroy()
        } catch (_: Throwable) {
            // 忽略销毁异常
        }
        speechRecognizer = null
    }

    private fun buildRecognizerCandidates(): List<ComponentName?> {
        val result = mutableListOf<ComponentName?>()
        if (SpeechRecognizer.isRecognitionAvailable(appContext)) {
            result.add(null)
        }
        val defaultPkg = resolveDefaultRecognizerPackage()
        val services = appContext.packageManager
            .queryIntentServices(Intent(RecognitionService.SERVICE_INTERFACE), 0)
        for (ri in services) {
            val si = ri.serviceInfo ?: continue
            if (!si.exported) continue
            val comp = ComponentName(si.packageName, si.name)
            if (si.packageName != defaultPkg || result.isEmpty()) {
                if (result.none { it == comp }) {
                    result.add(comp)
                }
            }
        }
        return result
    }

    private fun resolveDefaultRecognizerPackage(): String? {
        val raw = runCatching {
            Settings.Secure.getString(appContext.contentResolver, "voice_recognition_service")
        }.getOrNull().orEmpty()
        return raw.substringBefore('/').ifBlank { null }
    }

    companion object {
        private const val READY_TIMEOUT_MS = 3_500L
    }

    private fun findEnabledVoiceImeId(): String? {
        val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
            ?: return null
        return imm.enabledInputMethodList
            .firstOrNull { imi ->
                imi.packageName != context.packageName &&
                    imm.getEnabledInputMethodSubtypeList(imi, true).any { it.mode == "voice" }
            }
            ?.id
    }

    private fun showInputMethodPicker() {
        val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        imm?.showInputMethodPicker()
    }

    private fun openInputMethodSettings() {
        try {
            context.startActivity(
                Intent(Settings.ACTION_INPUT_METHOD_SETTINGS).apply {
                    addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                }
            )
        } catch (_: Throwable) {
            // 忽略跳转异常
        }
    }

    private fun mapErrorMessage(error: Int): String = when (error) {
        SpeechRecognizer.ERROR_AUDIO -> "麦克风录音失败"
        SpeechRecognizer.ERROR_CLIENT -> "语音服务连接异常"
        SpeechRecognizer.ERROR_INSUFFICIENT_PERMISSIONS -> "未获得麦克风权限"
        SpeechRecognizer.ERROR_NETWORK, SpeechRecognizer.ERROR_NETWORK_TIMEOUT -> "语音识别网络超时"
        SpeechRecognizer.ERROR_NO_MATCH -> "未听清，请再说一次"
        SpeechRecognizer.ERROR_RECOGNIZER_BUSY -> "语音服务忙，请重试"
        SpeechRecognizer.ERROR_SERVER -> "系统语音服务返回异常"
        SpeechRecognizer.ERROR_SPEECH_TIMEOUT -> "未检测到说话"
        else -> "语音识别失败 ($error)"
    }

    private fun makeButton(label: String, primary: Boolean, onClick: (TextView) -> Unit): TextView {
        return TextView(context).apply {
            text = label
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            typeface = if (primary) Typeface.DEFAULT_BOLD else Typeface.DEFAULT
            setTextColor(if (primary) Color.WHITE else Color.parseColor("#374151"))
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(if (primary) Color.parseColor("#2563EB") else Color.parseColor("#E5E7EB"))
            }
            gravity = Gravity.CENTER
            setPadding(dp(18), dp(8), dp(18), dp(8))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            ).apply {
                marginStart = dp(6)
                marginEnd = dp(6)
            }
            setOnClickListener { onClick(this) }
        }
    }

    private fun dp(v: Int): Int =
        TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP,
            v.toFloat(),
            context.resources.displayMetrics
        ).toInt()
}
