package com.xiaoxiong.inputmethod.pinyin

import android.content.Context
import android.os.Handler
import android.os.Looper
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.concurrent.Executors

data class CandidateItem(
    val text: String,
    val pinyin: String,
    val annotation: String
)

data class EngineState(
    val chineseMode: Boolean = true,
    val handled: Boolean = false,
    val rawInput: String = "",
    val preedit: String = "",
    val highlightedIndex: Int = 0,
    val page: Int = 0,
    val totalPages: Int = 0,
    val totalCandidates: Int = 0,
    val committedText: String? = null,
    val candidates: List<CandidateItem> = emptyList(),
    val associations: List<CandidateItem> = emptyList()
)

object EngineKeys {
    const val CHAR = 1
    const val BACKSPACE = 2
    const val SPACE = 3
    const val ENTER = 4
    const val ESCAPE = 5
    const val PAGE_UP = 6
    const val PAGE_DOWN = 7
    const val SELECT_PREV = 8
    const val SELECT_NEXT = 9
    const val TOGGLE_ENGLISH = 10
    const val SELECT_ASSOC = 11
}

object ShuangpinSchemes {
    const val FULL = 0
    const val XIAOHE = 1
    const val ZIRANMA = 2
    const val MICROSOFT = 3
    const val SOGOU = 4

    val ALL = listOf(FULL, XIAOHE, ZIRANMA, MICROSOFT, SOGOU)

    fun shortName(scheme: Int): String = when (scheme) {
        XIAOHE -> "小鹤"
        ZIRANMA -> "自然码"
        MICROSOFT -> "微软"
        SOGOU -> "搜狗"
        else -> "全拼"
    }

    fun fullName(scheme: Int): String = when (scheme) {
        XIAOHE -> "小鹤双拼"
        ZIRANMA -> "自然码双拼"
        MICROSOFT -> "微软双拼"
        SOGOU -> "搜狗双拼"
        else -> "全拼"
    }
}

/**
 * Rust 核心引擎 JNI 包装层（进程内共享单例，异步加载 55 万词库不阻塞键盘弹出）。
 */
object EngineBridge {
    private const val PAGE_SIZE = 30

    init {
        System.loadLibrary("xiaoxiong_jni")
    }

    private external fun nativeNew(): Long
    private external fun nativeFree(ptr: Long)
    private external fun nativeReset(ptr: Long)
    private external fun nativeLoadDict(ptr: Long, path: String): Int
    private external fun nativeSetUserDict(ptr: Long, path: String): Int
    private external fun nativeSetPageSize(ptr: Long, pageSize: Int)
    private external fun nativeSetShuangpin(ptr: Long, scheme: Int)
    private external fun nativeProcessKey(ptr: Long, keyKind: Int, codepoint: Int): String
    private external fun nativeSelectCandidate(ptr: Long, index: Int): String
    private external fun nativeStateJson(ptr: Long): String

    private const val PREF_NAME = "xiaoxiong_engine_prefs"
    private const val PREF_SHUANGPIN = "shuangpin_scheme"

    private val mainHandler = Handler(Looper.getMainLooper())
    private val bgExecutor = Executors.newSingleThreadExecutor()

    @Volatile
    private var initialized = false
    @Volatile
    private var shuangpinScheme: Int = ShuangpinSchemes.FULL
    private var enginePtr: Long = 0L

    fun ensureInitialized(context: Context) {
        if (initialized) return
        synchronized(this) {
            if (initialized) return
            val appCtx = context.applicationContext
            val saved = appCtx.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
                .getInt(PREF_SHUANGPIN, ShuangpinSchemes.FULL)
                .coerceIn(ShuangpinSchemes.FULL, ShuangpinSchemes.SOGOU)
            shuangpinScheme = saved

            val starter = nativeNew()
            if (starter != 0L) {
                nativeSetPageSize(starter, PAGE_SIZE)
                nativeSetShuangpin(starter, saved)
                val userFile = File(appCtx.filesDir, "user_dict.tsv")
                nativeSetUserDict(starter, userFile.absolutePath)
            }
            enginePtr = starter
            initialized = true

            // 后台线程解压 assets/full.tsv 并构建完整词库引擎后平滑替换
            bgExecutor.execute {
                val dictFile = extractFullDictIfPresent(appCtx) ?: return@execute
                val fullEngine = nativeNew()
                if (fullEngine == 0L) return@execute
                nativeSetPageSize(fullEngine, PAGE_SIZE)
                nativeSetShuangpin(fullEngine, shuangpinScheme)
                nativeLoadDict(fullEngine, dictFile.absolutePath)
                val userFile = File(appCtx.filesDir, "user_dict.tsv")
                nativeSetUserDict(fullEngine, userFile.absolutePath)

                mainHandler.post {
                    installFullEngineWhenIdle(fullEngine)
                }
            }
        }
    }

    fun getShuangpinScheme(context: Context? = null): Int {
        if (!initialized && context != null) {
            ensureInitialized(context)
        }
        return shuangpinScheme
    }

    fun setShuangpinScheme(context: Context, scheme: Int) {
        val valid = scheme.coerceIn(ShuangpinSchemes.FULL, ShuangpinSchemes.SOGOU)
        shuangpinScheme = valid
        context.applicationContext
            .getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            .edit()
            .putInt(PREF_SHUANGPIN, valid)
            .apply()
        val ptr = enginePtr
        if (ptr != 0L) {
            nativeSetShuangpin(ptr, valid)
        }
    }

    fun cycleShuangpinScheme(context: Context): Int {
        val next = (shuangpinScheme + 1) % ShuangpinSchemes.ALL.size
        setShuangpinScheme(context, next)
        return next
    }

    private fun installFullEngineWhenIdle(fullEngine: Long) {
        val current = enginePtr
        if (current != 0L) {
            val st = parseState(nativeStateJson(current))
            if (st.rawInput.isNotEmpty()) {
                mainHandler.postDelayed({ installFullEngineWhenIdle(fullEngine) }, 300L)
                return
            }
        }
        nativeSetShuangpin(fullEngine, shuangpinScheme)
        enginePtr = fullEngine
        if (current != 0L) {
            nativeFree(current)
        }
    }

    private fun extractFullDictIfPresent(context: Context): File? {
        val assetNames = runCatching { context.assets.list("")?.toSet() ?: emptySet() }
            .getOrDefault(emptySet())
        if (!assetNames.contains("full.tsv")) return null

        val target = File(context.filesDir, "full.tsv")
        val assetSize = runCatching {
            context.assets.openFd("full.tsv").use { it.length }
        }.getOrDefault(-1L)

        if (target.exists() && assetSize > 0 && target.length() == assetSize) {
            return target
        }

        return runCatching {
            val tmp = File(context.filesDir, "full.tsv.tmp")
            context.assets.open("full.tsv").use { input ->
                tmp.outputStream().use { output ->
                    input.copyTo(output, bufferSize = 64 * 1024)
                }
            }
            tmp.renameTo(target)
            target
        }.getOrNull()
    }

    fun reset() {
        val ptr = enginePtr
        if (ptr != 0L) nativeReset(ptr)
    }

    fun processKey(keyKind: Int, codepoint: Int = 0): EngineState {
        val ptr = enginePtr
        if (ptr == 0L) return EngineState()
        return parseState(nativeProcessKey(ptr, keyKind, codepoint))
    }

    fun selectCandidate(index: Int): EngineState {
        val ptr = enginePtr
        if (ptr == 0L) return EngineState()
        return parseState(nativeSelectCandidate(ptr, index))
    }

    fun currentState(): EngineState {
        val ptr = enginePtr
        if (ptr == 0L) return EngineState()
        return parseState(nativeStateJson(ptr))
    }

    private fun parseState(json: String): EngineState {
        if (json.isBlank()) return EngineState()
        return try {
            val obj = JSONObject(json)
            val committed = if (obj.isNull("committed_text")) null else obj.optString("committed_text", "")
            EngineState(
                chineseMode = obj.optBoolean("chinese_mode", true),
                handled = obj.optBoolean("handled", false),
                rawInput = obj.optString("raw_input", ""),
                preedit = obj.optString("preedit", ""),
                highlightedIndex = obj.optInt("highlighted_index", 0),
                page = obj.optInt("page", 0),
                totalPages = obj.optInt("total_pages", 0),
                totalCandidates = obj.optInt("total_candidates", 0),
                committedText = committed,
                candidates = parseCandidates(obj.optJSONArray("candidates")),
                associations = parseCandidates(obj.optJSONArray("associations"))
            )
        } catch (_: Exception) {
            EngineState()
        }
    }

    private fun parseCandidates(arr: JSONArray?): List<CandidateItem> {
        if (arr == null) return emptyList()
        val list = ArrayList<CandidateItem>(arr.length())
        for (i in 0 until arr.length()) {
            val item = arr.optJSONObject(i) ?: continue
            list.add(
                CandidateItem(
                    text = item.optString("text", ""),
                    pinyin = item.optString("pinyin", ""),
                    annotation = item.optString("annotation", "")
                )
            )
        }
        return list
    }
}
