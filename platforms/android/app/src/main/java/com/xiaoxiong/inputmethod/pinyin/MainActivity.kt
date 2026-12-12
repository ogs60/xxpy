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
import android.text.InputType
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
    private val schemeButtons = mutableMapOf<Int, Button>()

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

        val schemeLabel = TextView(this).apply {
            text = "拼音输入方案（全拼 / 小熊双拼，也可在键盘顶栏一键切换）："
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.parseColor("#374151"))
            setPadding(0, dp(8), 0, dp(6))
        }
        val schemeCard = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(dp(8), dp(8), dp(8), dp(8))
            background = GradientDrawable().apply {
                cornerRadius = dp(10).toFloat()
                setColor(Color.WHITE)
                setStroke(dp(1), Color.parseColor("#D1D5DB"))
            }
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply {
                bottomMargin = dp(8)
            }
        }
        for (scheme in ShuangpinSchemes.ALL) {
            val btn = makeInlineButton(ShuangpinSchemes.fullName(scheme), "#E5E7EB", "#374151") {
                EngineBridge.setShuangpinScheme(this, scheme)
                refreshStatus()
                Toast.makeText(this, "已切换：${ShuangpinSchemes.fullName(scheme)}", Toast.LENGTH_SHORT).show()
            }
            schemeButtons[scheme] = btn
            schemeCard.addView(
                btn,
                LinearLayout.LayoutParams(0, dp(38), 1f).apply {
                    marginStart = dp(3)
                    marginEnd = dp(3)
                }
            )
        }

        val voiceConfig = VoiceConfig.load(this)
        val voiceCardLabel = TextView(this).apply {
            text = "云端语音设置（推荐硅基流动免费模型 SenseVoiceSmall）："
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.parseColor("#374151"))
            setPadding(0, dp(10), 0, dp(6))
        }
        val voiceCard = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(12), dp(14), dp(12))
            background = GradientDrawable().apply {
                cornerRadius = dp(10).toFloat()
                setColor(Color.WHITE)
                setStroke(dp(1), Color.parseColor("#D1D5DB"))
            }
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply {
                bottomMargin = dp(8)
            }
        }
        val voiceTip = TextView(this).apply {
            text = "前往 cloud.siliconflow.cn 免费注册并创建 API Key，粘贴到下方保存即可直接使用话筒语音输入。"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            setTextColor(Color.parseColor("#6B7280"))
            setPadding(0, 0, 0, dp(8))
        }
        val apiKeyInput = makeConfigInput("粘贴 API Key（例如 sk-...）", voiceConfig.apiKey)
        val apiUrlInput = makeConfigInput("接口地址", voiceConfig.apiUrl)
        val modelInput = makeConfigInput("模型名称", voiceConfig.model)

        val btnRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply {
                topMargin = dp(4)
            }
        }
        val saveVoiceBtn = makeInlineButton("保存语音配置", "#2563EB", "#FFFFFF") {
            VoiceConfig.save(
                context = this,
                apiUrl = apiUrlInput.text.toString(),
                apiKey = apiKeyInput.text.toString(),
                model = modelInput.text.toString()
            )
            val saved = VoiceConfig.load(this)
            apiUrlInput.setText(saved.apiUrl)
            modelInput.setText(saved.model)
            refreshStatus()
            Toast.makeText(
                this,
                if (saved.hasApiKey) "已保存！点键盘话筒即可试用语音输入" else "已保存（请记得填写 API Key）",
                Toast.LENGTH_SHORT
            ).show()
        }
        val resetVoiceBtn = makeInlineButton("恢复默认模型", "#E5E7EB", "#374151") {
            apiUrlInput.setText(VoiceConfig.DEFAULT_API_URL)
            modelInput.setText(VoiceConfig.DEFAULT_MODEL)
            VoiceConfig.save(
                context = this,
                apiUrl = VoiceConfig.DEFAULT_API_URL,
                apiKey = apiKeyInput.text.toString(),
                model = VoiceConfig.DEFAULT_MODEL
            )
            refreshStatus()
            Toast.makeText(this, "已恢复硅基流动默认配置", Toast.LENGTH_SHORT).show()
        }
        btnRow.addView(saveVoiceBtn, LinearLayout.LayoutParams(0, dp(42), 1f).apply { marginEnd = dp(6) })
        btnRow.addView(resetVoiceBtn, LinearLayout.LayoutParams(0, dp(42), 1f).apply { marginStart = dp(6) })

        voiceCard.addView(voiceTip)
        voiceCard.addView(apiKeyInput)
        voiceCard.addView(apiUrlInput)
        voiceCard.addView(modelInput)
        voiceCard.addView(btnRow)

        val testLabel = TextView(this).apply {
            text = "打字测试区（启用并切换后点下方输入框体验）："
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.parseColor("#374151"))
            setPadding(0, dp(10), 0, dp(8))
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
        root.addView(schemeLabel)
        root.addView(schemeCard)
        root.addView(voiceCardLabel)
        root.addView(voiceCard)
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
        val voiceCfg = VoiceConfig.load(this)
        val micLine = "麦克风权限：${if (micGranted) "已授权 ✓" else "未授权（点第 3 步开启）"}"
        val cloudLine = if (voiceCfg.hasApiKey) {
            "云端语音：已配置 API Key ✓（${voiceCfg.model.substringAfterLast('/')}）"
        } else {
            "云端语音：未填写 API Key（请在下方填入后保存）"
        }

        val currentScheme = EngineBridge.getShuangpinScheme(this)
        for ((scheme, btn) in schemeButtons) {
            val selected = (scheme == currentScheme)
            btn.setTextColor(Color.parseColor(if (selected) "#FFFFFF" else "#374151"))
            btn.background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor(if (selected) "#2563EB" else "#F3F4F6"))
            }
        }

        statusView.text = "$imeLine\n当前方案：${ShuangpinSchemes.fullName(currentScheme)}\n$micLine\n$cloudLine"
        statusView.setTextColor(
            Color.parseColor(if (isCurrent) "#047857" else "#1F2937")
        )
    }

    private fun makeConfigInput(hintText: String, initialValue: String): EditText {
        return EditText(this).apply {
            hint = hintText
            setText(initialValue)
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setTextColor(Color.parseColor("#111827"))
            setHintTextColor(Color.parseColor("#9CA3AF"))
            setPadding(dp(10), dp(8), dp(10), dp(8))
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor("#F9FAFB"))
                setStroke(dp(1), Color.parseColor("#E5E7EB"))
            }
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply {
                bottomMargin = dp(8)
            }
        }
    }

    private fun makeInlineButton(
        label: String,
        bgHex: String,
        textHex: String,
        onClick: () -> Unit
    ): Button {
        return Button(this).apply {
            text = label
            isAllCaps = false
            setTextColor(Color.parseColor(textHex))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setPadding(dp(8), dp(4), dp(8), dp(4))
            background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(Color.parseColor(bgHex))
            }
            setOnClickListener { onClick() }
        }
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
