package com.xiaoxiong.inputmethod.pinyin

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
import android.speech.RecognizerIntent
import android.widget.Toast

/**
 * 进程内轻量桥接状态：用于在权限弹窗 / 系统语音识别 Activity 返回输入法时自动续接。
 */
object VoiceBridgeState {
    @Volatile
    private var autoStartVoiceUntilMs: Long = 0L

    @Volatile
    private var pendingCommittedText: String? = null

    fun scheduleAutoStartVoice(ttlMs: Long = 20_000L) {
        autoStartVoiceUntilMs = System.currentTimeMillis() + ttlMs
    }

    fun consumeAutoStartVoice(): Boolean {
        val until = autoStartVoiceUntilMs
        autoStartVoiceUntilMs = 0L
        return System.currentTimeMillis() <= until
    }

    fun setPendingCommittedText(text: String) {
        pendingCommittedText = text
    }

    fun consumePendingCommittedText(): String? {
        val text = pendingCommittedText
        pendingCommittedText = null
        return text
    }
}

/**
 * 透明桥接 Activity：向系统申请麦克风权限或调起系统语音识别窗口。
 */
class VoiceBridgeActivity : Activity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        when (intent?.getStringExtra(EXTRA_MODE)) {
            MODE_RECOGNIZE -> launchSystemRecognizer()
            else -> requestAudioPermission()
        }
    }

    private fun requestAudioPermission() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            VoiceBridgeState.scheduleAutoStartVoice()
            finish()
            return
        }
        requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQ_RECORD_AUDIO)
    }

    private fun launchSystemRecognizer() {
        val speechIntent = buildRecognizeIntent()
        if (packageManager.resolveActivity(speechIntent, 0) == null) {
            Toast.makeText(this, "当前系统未安装可用的语音识别界面", Toast.LENGTH_SHORT).show()
            finish()
            return
        }
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(speechIntent, REQ_RECOGNIZE_SPEECH)
        } catch (_: Throwable) {
            Toast.makeText(this, "无法启动系统语音识别", Toast.LENGTH_SHORT).show()
            finish()
        }
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_RECORD_AUDIO) {
            val granted = grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED
            if (granted) {
                VoiceBridgeState.scheduleAutoStartVoice()
            } else {
                val blocked = !shouldShowRequestPermissionRationale(Manifest.permission.RECORD_AUDIO)
                if (blocked) {
                    Toast.makeText(this, "请在系统设置中允许小熊拼音使用麦克风", Toast.LENGTH_LONG).show()
                    try {
                        startActivity(
                            Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS).apply {
                                data = Uri.fromParts("package", packageName, null)
                            }
                        )
                    } catch (_: Throwable) {
                        // 忽略设置页跳转异常
                    }
                } else {
                    Toast.makeText(this, "需要麦克风权限才能使用语音输入", Toast.LENGTH_SHORT).show()
                }
            }
        }
        finish()
    }

    @Suppress("DEPRECATION")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_RECOGNIZE_SPEECH && resultCode == RESULT_OK) {
            val result = data
                ?.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS)
                ?.firstOrNull()
                ?.trim()
            if (!result.isNullOrEmpty()) {
                VoiceBridgeState.setPendingCommittedText(result)
            }
        }
        finish()
    }

    companion object {
        private const val EXTRA_MODE = "mode"
        private const val MODE_PERMISSION = "permission"
        private const val MODE_RECOGNIZE = "recognize"
        private const val REQ_RECORD_AUDIO = 1001
        private const val REQ_RECOGNIZE_SPEECH = 1002

        fun launchPermissionRequest(context: Context): Boolean {
            return try {
                context.startActivity(
                    Intent(context, VoiceBridgeActivity::class.java).apply {
                        putExtra(EXTRA_MODE, MODE_PERMISSION)
                        addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    }
                )
                true
            } catch (_: Throwable) {
                false
            }
        }

        fun launchSystemRecognize(context: Context): Boolean {
            return try {
                context.startActivity(
                    Intent(context, VoiceBridgeActivity::class.java).apply {
                        putExtra(EXTRA_MODE, MODE_RECOGNIZE)
                        addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    }
                )
                true
            } catch (_: Throwable) {
                false
            }
        }

        fun canLaunchSystemRecognize(context: Context): Boolean {
            return context.packageManager.resolveActivity(buildRecognizeIntent(), 0) != null
        }

        private fun buildRecognizeIntent(): Intent {
            return Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).apply {
                putExtra(
                    RecognizerIntent.EXTRA_LANGUAGE_MODEL,
                    RecognizerIntent.LANGUAGE_MODEL_FREE_FORM
                )
                putExtra(RecognizerIntent.EXTRA_LANGUAGE, "zh-CN")
                putExtra(RecognizerIntent.EXTRA_PROMPT, "请说中文，说完自动上屏")
            }
        }
    }
}
