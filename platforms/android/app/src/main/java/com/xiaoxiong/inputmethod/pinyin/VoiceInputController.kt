package com.xiaoxiong.inputmethod.pinyin

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.provider.Settings
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 语音输入控制器：
 * 使用原生 AudioRecord 录音并调用可配置的云端 ASR 接口（默认硅基流动免费 SenseVoiceSmall），
 * 彻底绕开厂商对系统 SpeechRecognizer 的限制。
 */
@Suppress("UNUSED_PARAMETER")
class VoiceInputController(
    private val context: Context,
    private val onCommitText: (String) -> Unit,
    private val onSwitchInputMethod: (String) -> Unit
) {

    val overlayView: LinearLayout

    private val appContext = context.applicationContext
    private val cloudClient = CloudVoiceClient(appContext, appContext.cacheDir)

    private val micCircle: LinearLayout
    private val micIcon: ImageView
    private val statusText: TextView
    private val previewText: TextView
    private val secondaryBtn: TextView
    private val primaryBtn: TextView

    private var sessionId = 0L
    private var recording = false
    private var activeConfig: VoiceConfig? = null

    private enum class SecondaryAction {
        NONE,
        IME_PICKER,
        IME_SETTINGS
    }

    private enum class PrimaryAction {
        FINISH_LISTENING,
        RETRY,
        REQUEST_PERMISSION,
        OPEN_CONFIG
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
        secondaryBtn = makeButton("切换输入法", primary = false) { _ ->
            when (secondaryAction) {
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
        primaryBtn = makeButton("说完", primary = true) { _ ->
            when (primaryAction) {
                PrimaryAction.FINISH_LISTENING -> {
                    val cfg = activeConfig
                    if (recording && cfg != null) {
                        finishAndTranscribe(sessionId, cfg)
                    }
                }
                PrimaryAction.RETRY -> startVoiceInput()
                PrimaryAction.REQUEST_PERMISSION -> {
                    VoiceBridgeState.scheduleAutoStartVoice()
                    VoiceBridgeActivity.launchPermissionRequest(context)
                }
                PrimaryAction.OPEN_CONFIG -> openMainConfigPage()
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
        // 1) 麦克风权限检查
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            showPermissionState()
            VoiceBridgeState.scheduleAutoStartVoice()
            VoiceBridgeActivity.launchPermissionRequest(context)
            return
        }

        // 2) 检查免费云端语音 API Key 是否已填写
        val config = VoiceConfig.load(appContext)
        if (!config.hasApiKey) {
            showNeedApiKeyState()
            return
        }

        // 3) 启动原生 AudioRecord 录音
        startCloudRecording(config)
    }

    fun dismiss() {
        sessionId++
        recording = false
        cloudClient.stopRecordingOnly()
        overlayView.visibility = View.GONE
        micCircle.scaleX = 1f
        micCircle.scaleY = 1f
    }

    fun destroy() {
        sessionId++
        recording = false
        cloudClient.destroy()
        overlayView.visibility = View.GONE
    }

    private fun startCloudRecording(config: VoiceConfig) {
        val currentSession = ++sessionId
        activeConfig = config
        recording = false

        setMicActiveStyle(true)
        statusText.text = "正在聆听，请说话..."
        previewText.text = "说完停顿 ${AUTO_STOP_LABEL} 秒自动识别上屏（也可手动点「说完」）"
        secondaryAction = SecondaryAction.NONE
        secondaryBtn.visibility = View.GONE
        primaryAction = PrimaryAction.FINISH_LISTENING
        primaryBtn.text = "说完"
        primaryBtn.isEnabled = false
        primaryBtn.visibility = View.VISIBLE
        showOverlay()

        // 录音启动的同时异步预热 HTTPS/TLS 长连接，省去上传前握手耗时
        cloudClient.prewarm(config)

        val started = cloudClient.startRecording(object : CloudVoiceClient.RecordingCallback {
            override fun onStarted() {
                if (currentSession != sessionId) return
                recording = true
                primaryBtn.isEnabled = true
            }

            override fun onLevelChanged(
                level: Float,
                elapsedSeconds: Int,
                hasSpeech: Boolean,
                silenceMs: Long
            ) {
                if (currentSession != sessionId || !recording) return
                val scale = 1f + level * 0.24f
                micCircle.scaleX = scale
                micCircle.scaleY = scale
                val mins = elapsedSeconds / 60
                val secs = elapsedSeconds % 60
                statusText.text = "正在聆听 · %02d:%02d".format(mins, secs)
                previewText.text = when {
                    hasSpeech && silenceMs >= PAUSE_HINT_DELAY_MS -> {
                        val remainMs = (CloudVoiceClient.SILENCE_AUTO_STOP_MS - silenceMs).coerceAtLeast(100L)
                        val tenths = ((remainMs + 99L) / 100L).toInt()
                        "停顿中，${tenths / 10}.${tenths % 10} 秒后自动上屏（继续说可延续）"
                    }
                    hasSpeech -> "正在接收语音，停顿 ${AUTO_STOP_LABEL} 秒自动上屏"
                    else -> "请说话，说完停顿 ${AUTO_STOP_LABEL} 秒自动识别上屏"
                }
            }

            override fun onAutoStopRequested() {
                if (currentSession != sessionId || !recording) return
                finishAndTranscribe(currentSession, config)
            }

            override fun onNoSpeechTimeout() {
                if (currentSession != sessionId || !recording) return
                recording = false
                micCircle.scaleX = 1f
                micCircle.scaleY = 1f
                cloudClient.stopRecordingOnly()
                showErrorState("未检测到说话，请重试")
            }

            override fun onMaxDurationReached() {
                if (currentSession != sessionId || !recording) return
                finishAndTranscribe(currentSession, config)
            }

            override fun onError(message: String) {
                if (currentSession != sessionId) return
                recording = false
                micCircle.scaleX = 1f
                micCircle.scaleY = 1f
                showErrorState(message)
            }
        })

        if (!started) {
            recording = false
        }
    }

    private fun finishAndTranscribe(targetSession: Long, config: VoiceConfig) {
        if (targetSession != sessionId) return
        recording = false
        micCircle.scaleX = 1f
        micCircle.scaleY = 1f
        setMicActiveStyle(false)
        statusText.text = "正在识别文字..."
        previewText.text = "正在发送语音到云端（${config.model.substringAfterLast('/')}）"
        primaryBtn.isEnabled = false
        secondaryBtn.visibility = View.GONE

        cloudClient.stopAndTranscribe(
            config = config,
            onSuccess = { text ->
                if (targetSession != sessionId) return@stopAndTranscribe
                dismiss()
                onCommitText(text)
            },
            onError = { message ->
                if (targetSession != sessionId) return@stopAndTranscribe
                showErrorState(message)
            }
        )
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

    private fun showNeedApiKeyState() {
        setMicActiveStyle(false)
        statusText.text = "请先填写免费语音 API Key"
        previewText.text = "打开桌面「小熊拼音」首页，填入免费硅基流动 Key（cloud.siliconflow.cn）保存后即可语音输入"
        primaryAction = PrimaryAction.OPEN_CONFIG
        primaryBtn.text = "去配置"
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
        previewText.text = "点击“重试”再说一次，或点击“取消”返回键盘"
        primaryAction = PrimaryAction.RETRY
        primaryBtn.text = "重试"
        primaryBtn.isEnabled = true
        primaryBtn.visibility = View.VISIBLE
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

    private fun openMainConfigPage() {
        try {
            context.startActivity(
                Intent(context, MainActivity::class.java).apply {
                    addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                }
            )
        } catch (_: Throwable) {
            // 若系统拦截后台弹窗，提示文字已说明从桌面打开小熊拼音
        }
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

    companion object {
        private const val PAUSE_HINT_DELAY_MS = 400L
        private val AUTO_STOP_LABEL: String =
            if (CloudVoiceClient.SILENCE_AUTO_STOP_MS % 1000L == 0L) {
                (CloudVoiceClient.SILENCE_AUTO_STOP_MS / 1000L).toString()
            } else {
                val tenths = (CloudVoiceClient.SILENCE_AUTO_STOP_MS + 50L) / 100L
                "${tenths / 10}.${tenths % 10}"
            }
    }
}
