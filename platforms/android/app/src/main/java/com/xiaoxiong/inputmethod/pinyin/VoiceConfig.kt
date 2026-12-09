package com.xiaoxiong.inputmethod.pinyin

import android.content.Context

/**
 * 云端语音识别配置（默认对接硅基流动免费 SenseVoiceSmall）。
 */
data class VoiceConfig(
    val apiUrl: String,
    val apiKey: String,
    val model: String
) {
    val hasApiKey: Boolean
        get() = apiKey.isNotBlank()

    companion object {
        private const val PREFS_NAME = "xiaoxiong_voice_prefs"
        private const val KEY_API_URL = "api_url"
        private const val KEY_API_KEY = "api_key"
        private const val KEY_MODEL = "model"

        const val DEFAULT_API_URL = "https://api.siliconflow.cn/v1/audio/transcriptions"
        const val DEFAULT_MODEL = "FunAudioLLM/SenseVoiceSmall"

        fun load(context: Context): VoiceConfig {
            val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            val url = prefs.getString(KEY_API_URL, DEFAULT_API_URL).orEmpty().trim().ifEmpty { DEFAULT_API_URL }
            val key = prefs.getString(KEY_API_KEY, "").orEmpty().trim()
            val model = prefs.getString(KEY_MODEL, DEFAULT_MODEL).orEmpty().trim().ifEmpty { DEFAULT_MODEL }
            return VoiceConfig(apiUrl = url, apiKey = key, model = model)
        }

        fun save(context: Context, apiUrl: String, apiKey: String, model: String) {
            val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            prefs.edit()
                .putString(KEY_API_URL, apiUrl.trim().ifEmpty { DEFAULT_API_URL })
                .putString(KEY_API_KEY, apiKey.trim())
                .putString(KEY_MODEL, model.trim().ifEmpty { DEFAULT_MODEL })
                .apply()
        }
    }
}
