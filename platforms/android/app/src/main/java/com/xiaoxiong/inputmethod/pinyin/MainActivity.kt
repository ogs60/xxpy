package com.xiaoxiong.inputmethod.pinyin

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
import android.speech.RecognitionService
import android.speech.RecognizerIntent
import android.speech.SpeechRecognizer
import android.util.TypedValue
import android.view.Gravity
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast

/**
 * 小熊拼音引导设置页（提供一键启用、切换输入法与内置打字测试框）。
 */
class MainActivity : Activity() {

    private lateinit var statusView: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        EngineBridge.ensureInitialized(this)

        val scroll = ScrollView(this).apply {
            setBackgroundColor(Color.parseColor("#F5F7FA"))
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(36), dp(20), dp(24))
        }

        val logo = ImageView(this).apply {
            setImageResource(R.drawable.ic_launcher_bear)
            layoutParams = LinearLayout.LayoutParams(dp(64), dp(64)).apply {
                gravity = Gravity.CENTER_HORIZONTAL
                bottomMargin = dp(12)
            }
        }
        val title = TextView(this).apply {
            text = "小熊拼音"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 24f)
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(Color.parseColor("#111827"))
            gravity = Gravity.CENTER
        }
        val subtitle = TextView(this).apply {
            text = "轻量跨平台拼音输入法 · Rust 内核"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.parseColor("#6B7280"))
            gravity = Gravity.CENTER
            setPadding(0, dp(4), 0, dp(20))
        }

        statusView = TextView(this).apply {
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setPadding(dp(14), dp(12), dp(14), dp(12))
            background = GradientDrawable().apply {
                cornerRadius = dp(10).toFloat()
                setColor(Color.WHITE)
            }
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply {
                bottomMargin = dp(16)
            }
        }

        val enableBtn = makeActionButton("1. 去系统设置启用「小熊拼音」", "#2563EB") {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        }
        val switchBtn = makeActionButton("2. 切换当前输入法为「小熊拼音」", "#0F766E") {
            val imm = getSystemService(InputMethodManager::class.java)
            imm?.showInputMethodPicker()
        }
        val micPermBtn = makeActionButton("3. 开启麦克风权限（用于语音输入）", "#4F46E5") {
            requestVoicePermission()
        }

        val testLabel = TextView(this).apply {
            text = "打字测试区（启用并切换后点下方输入框体验）："
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.parseColor("#374151"))
            setPadding(0, dp(14), 0, dp(8))
        }
        val testBox = EditText(this).apply {
            hint = "试试全拼、简拼、连打记忆或中文标点..."
            minLines = 4
            gravity = Gravity.TOP or Gravity.START
            setPadding(dp(14), dp(12), dp(14), dp(12))
            setTextColor(Color.parseColor("#111827"))
            setHintTextColor(Color.parseColor("#9CA3AF"))
            background = GradientDrawable().apply {
                cornerRadius = dp(10).toFloat()
                setColor(Color.WHITE)
                setStroke(dp(1), Color.parseColor("#D1D5DB"))
            }
        }

        root.addView(logo)
        root.addView(title)
        root.addView(subtitle)
        root.addView(statusView)
        root.addView(enableBtn)
        root.addView(switchBtn)
        root.addView(micPermBtn)
        root.addView(testLabel)
        root.addView(testBox)
        scroll.addView(root)
        setContentView(scroll)
    }

    override fun onResume() {
        super.onResume()
        refreshStatus()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_MIC_PERM) {
            refreshStatus()
            val granted = grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED
            if (granted) {
                Toast.makeText(this, "麦克风权限已开启，可在下方输入框点话筒测试语音", Toast.LENGTH_SHORT).show()
            } else if (!shouldShowRequestPermissionRationale(Manifest.permission.RECORD_AUDIO)) {
                Toast.makeText(this, "请在权限设置中允许麦克风", Toast.LENGTH_LONG).show()
                try {
                    startActivity(
                        Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS).apply {
                            data = Uri.fromParts("package", packageName, null)
                        }
                    )
                } catch (_: Throwable) {
                    // 忽略跳转异常
                }
            } else {
                Toast.makeText(this, "未授予麦克风权限", Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun requestVoicePermission() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            Toast.makeText(this, "麦克风权限已授权", Toast.LENGTH_SHORT).show()
            refreshStatus()
            return
        }
        requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQ_MIC_PERM)
    }

    private fun refreshStatus() {
        val imm = getSystemService(InputMethodManager::class.java)
        val enabled = imm?.enabledInputMethodList?.any { it.packageName == packageName } == true
        val currentId = Settings.Secure.getString(contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD) ?: ""
        val isCurrent = currentId.startsWith("$packageName/")

        val imeLine = when {
            isCurrent -> "输入法状态：已启用，且已设为当前默认输入法 ✓"
            enabled -> "输入法状态：已在系统设置中启用，请点击第 2 步切换使用"
            else -> "输入法状态：尚未启用，请先点击第 1 步在系统设置中勾选「小熊拼音」"
        }

        val micGranted = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        val hasRecognizer = SpeechRecognizer.isRecognitionAvailable(this)
        val hasDialog = VoiceBridgeActivity.canLaunchSystemRecognize(this)
        val services = packageManager
            .queryIntentServices(Intent(RecognitionService.SERVICE_INTERFACE), 0)
            .mapNotNull { it.serviceInfo?.let { si -> "${si.packageName}(exported=${si.exported})" } }
            .distinct()
        val dialogHandlers = packageManager
            .queryIntentActivities(Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH), 0)
            .mapNotNull { it.activityInfo?.packageName }
            .distinct()
        val defaultSvc = runCatching {
            Settings.Secure.getString(contentResolver, "voice_recognition_service")
        }.getOrNull().orEmpty().ifBlank { "未设置" }
        val voiceEngineLine = when {
            hasRecognizer -> "系统语音服务：已检测到后台识别服务（SpeechRecognizer）"
            hasDialog -> "系统语音服务：检测到系统语音弹窗（ACTION_RECOGNIZE_SPEECH）"
            else -> "系统语音服务：未检测到系统公开语音识别接口"
        }
        val detailLine = buildString {
            append("默认识别服务：").append(defaultSvc)
            append("\n后台引擎：").append(if (services.isEmpty()) "无" else services.joinToString(", "))
            append("\n弹窗引擎：").append(if (dialogHandlers.isEmpty()) "无" else dialogHandlers.joinToString(", "))
        }
        val micLine = "麦克风权限：${if (micGranted) "已授权 ✓" else "未授权（点第 3 步开启）"}"

        statusView.text = "$imeLine\n$micLine\n$voiceEngineLine\n$detailLine"
        statusView.setTextColor(
            Color.parseColor(if (isCurrent) "#047857" else "#1F2937")
        )
    }

    companion object {
        private const val REQ_MIC_PERM = 2001
    }

    private fun makeActionButton(label: String, colorHex: String, onClick: () -> Unit): Button {
        return Button(this).apply {
            text = label
            isAllCaps = false
            setTextColor(Color.WHITE)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
            background = GradientDrawable().apply {
                cornerRadius = dp(10).toFloat()
                setColor(Color.parseColor(colorHex))
            }
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(48)
            ).apply {
                bottomMargin = dp(10)
            }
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
