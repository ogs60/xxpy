package com.xiaoxiong.inputmethod.pinyin

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import java.net.UnknownHostException
import java.util.concurrent.Executors
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sqrt

/**
 * 原生 AudioRecord 录音 + 云端语音转文字客户端（OpenAI /v1/audio/transcriptions 兼容协议）。
 */
class CloudVoiceClient {

    interface RecordingCallback {
        fun onStarted()
        fun onLevelChanged(level: Float, elapsedSeconds: Int, hasSpeech: Boolean, pausing: Boolean)
        fun onAutoStopRequested()
        fun onNoSpeechTimeout()
        fun onMaxDurationReached()
        fun onError(message: String)
    }

    private val mainHandler = Handler(Looper.getMainLooper())
    private val uploadExecutor = Executors.newSingleThreadExecutor()

    private val lock = Any()
    private var audioRecord: AudioRecord? = null
    private var recordThread: Thread? = null
    private var pcmBuffer: ByteArrayOutputStream? = null

    @Volatile
    private var isRecording = false

    @Volatile
    private var startTimeMs = 0L

    @SuppressLint("MissingPermission")
    fun startRecording(callback: RecordingCallback): Boolean {
        stopRecordingOnly()

        val minBuf = AudioRecord.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT
        )
        val bufferSize = max(if (minBuf > 0) minBuf * 2 else 4096, 4096)

        val recorder = createRecorder(bufferSize)
        if (recorder == null || recorder.state != AudioRecord.STATE_INITIALIZED) {
            try {
                recorder?.release()
            } catch (_: Throwable) {
                // 忽略释放异常
            }
            callback.onError("麦克风初始化失败，请确认权限或是否被其他应用占用")
            return false
        }

        val stream = ByteArrayOutputStream(SAMPLE_RATE * 2 * 10)
        synchronized(lock) {
            audioRecord = recorder
            pcmBuffer = stream
            isRecording = true
            startTimeMs = System.currentTimeMillis()
        }

        try {
            recorder.startRecording()
        } catch (_: Throwable) {
            stopRecordingOnly()
            callback.onError("无法开启麦克风录音，请重试")
            return false
        }

        mainHandler.post { callback.onStarted() }

        val thread = Thread {
            val readBuf = ByteArray(READ_CHUNK_BYTES)
            var lastUiMs = 0L
            var hasDetectedSpeech = false
            var consecutiveSpeechFrames = 0
            var lastSpeechMs = startTimeMs
            var ambientRms = 0.006f
            var ambientSamples = 0

            while (isRecording) {
                val read = try {
                    recorder.read(readBuf, 0, readBuf.size)
                } catch (_: Throwable) {
                    -1
                }
                if (read > 0) {
                    synchronized(lock) {
                        if (pcmBuffer != null && pcmBuffer!!.size() < MAX_PCM_BYTES) {
                            pcmBuffer!!.write(readBuf, 0, read)
                        }
                    }
                    val now = System.currentTimeMillis()
                    val elapsedMs = now - startTimeMs
                    val rawRms = computeRawRms(readBuf, read)

                    if (elapsedMs >= WARMUP_SKIP_MS) {
                        if (!hasDetectedSpeech && (ambientSamples < 4 || rawRms < ambientRms * 1.8f)) {
                            val blended = if (ambientSamples == 0) rawRms else ambientRms * 0.85f + rawRms * 0.15f
                            ambientRms = max(0.002f, min(0.022f, blended))
                            ambientSamples++
                        }

                        val startThreshold = max(MIN_SPEECH_RMS, ambientRms * 2.5f)
                        val activeThreshold = if (hasDetectedSpeech) startThreshold * 0.72f else startThreshold

                        if (rawRms >= activeThreshold) {
                            consecutiveSpeechFrames++
                            if (hasDetectedSpeech || consecutiveSpeechFrames >= 3) {
                                hasDetectedSpeech = true
                                lastSpeechMs = now
                            }
                        } else {
                            consecutiveSpeechFrames = 0
                        }

                        if (hasDetectedSpeech && now - lastSpeechMs >= SILENCE_AUTO_STOP_MS) {
                            isRecording = false
                            mainHandler.post { callback.onAutoStopRequested() }
                            break
                        }
                        if (!hasDetectedSpeech && elapsedMs >= NO_SPEECH_TIMEOUT_MS) {
                            isRecording = false
                            mainHandler.post { callback.onNoSpeechTimeout() }
                            break
                        }
                    }

                    if (now - lastUiMs >= 70L) {
                        lastUiMs = now
                        val level = max(0f, min(1f, rawRms * 6f))
                        val elapsed = (elapsedMs / 1000L).toInt()
                        val speechSnap = hasDetectedSpeech
                        val pausingSnap = speechSnap && (now - lastSpeechMs >= 200L)
                        mainHandler.post {
                            if (isRecording) {
                                callback.onLevelChanged(level, elapsed, speechSnap, pausingSnap)
                            }
                        }
                    }
                    val totalBytes = synchronized(lock) { pcmBuffer?.size() ?: 0 }
                    if (totalBytes >= MAX_PCM_BYTES) {
                        isRecording = false
                        mainHandler.post { callback.onMaxDurationReached() }
                        break
                    }
                } else if (read < 0) {
                    break
                }
            }
        }.apply {
            name = "xxpy-audio-rec"
            start()
        }

        synchronized(lock) {
            recordThread = thread
        }
        return true
    }

    fun stopAndTranscribe(
        config: VoiceConfig,
        onSuccess: (String) -> Unit,
        onError: (String) -> Unit
    ) {
        val pcmBytes = finishAndExtractPcm()
        if (pcmBytes.size < MIN_PCM_BYTES) {
            mainHandler.post { onError("说话时间太短，请按住或说完后再点击「说完」") }
            return
        }

        val wavBytes = wrapPcmAsWav(pcmBytes)
        uploadExecutor.execute {
            try {
                val text = uploadWav(config, wavBytes)
                mainHandler.post {
                    if (text.isNotEmpty()) {
                        onSuccess(text)
                    } else {
                        onError("未识别到清晰语音，请再说一次")
                    }
                }
            } catch (e: VoiceApiException) {
                mainHandler.post { onError(e.message ?: "语音识别失败") }
            } catch (_: UnknownHostException) {
                mainHandler.post { onError("无法连接语音服务器，请检查手机网络") }
            } catch (_: SocketTimeoutException) {
                mainHandler.post { onError("语音识别请求超时，请重试") }
            } catch (t: Throwable) {
                val msg = t.message?.take(60).orEmpty()
                mainHandler.post {
                    onError(if (msg.isNotEmpty()) "识别失败：$msg" else "语音识别网络异常")
                }
            }
        }
    }

    fun stopRecordingOnly() {
        finishAndExtractPcm()
    }

    fun destroy() {
        stopRecordingOnly()
        uploadExecutor.shutdownNow()
    }

    @SuppressLint("MissingPermission")
    private fun createRecorder(bufferSize: Int): AudioRecord? {
        val sources = intArrayOf(
            MediaRecorder.AudioSource.VOICE_RECOGNITION,
            MediaRecorder.AudioSource.MIC
        )
        for (src in sources) {
            val rec = try {
                AudioRecord(
                    src,
                    SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    bufferSize
                )
            } catch (_: Throwable) {
                null
            }
            if (rec != null && rec.state == AudioRecord.STATE_INITIALIZED) {
                return rec
            }
            try {
                rec?.release()
            } catch (_: Throwable) {
                // 忽略释放异常
            }
        }
        return null
    }

    private fun finishAndExtractPcm(): ByteArray {
        isRecording = false
        val threadToJoin: Thread?
        val recorderToStop: AudioRecord?
        synchronized(lock) {
            threadToJoin = recordThread
            recorderToStop = audioRecord
            recordThread = null
            audioRecord = null
        }

        try {
            recorderToStop?.stop()
        } catch (_: Throwable) {
            // 忽略停止异常
        }
        try {
            threadToJoin?.join(600L)
        } catch (_: Throwable) {
            // 忽略等待异常
        }
        try {
            recorderToStop?.release()
        } catch (_: Throwable) {
            // 忽略释放异常
        }

        return synchronized(lock) {
            val data = pcmBuffer?.toByteArray() ?: ByteArray(0)
            pcmBuffer = null
            data
        }
    }

    private fun uploadWav(config: VoiceConfig, wavBytes: ByteArray): String {
        val boundary = "----XiaoXiongVoice${System.currentTimeMillis()}"
        val conn = (URL(config.apiUrl).openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"
            connectTimeout = 12_000
            readTimeout = 25_000
            doInput = true
            doOutput = true
            useCaches = false
            setRequestProperty("Authorization", "Bearer ${config.apiKey}")
            setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
            setRequestProperty("Accept", "application/json")
        }

        try {
            DataOutputStream(conn.outputStream).use { out ->
                // model 字段
                out.writeBytes("--$boundary\r\n")
                out.writeBytes("Content-Disposition: form-data; name=\"model\"\r\n\r\n")
                out.write(config.model.toByteArray(Charsets.UTF_8))
                out.writeBytes("\r\n")

                // file 字段
                out.writeBytes("--$boundary\r\n")
                out.writeBytes("Content-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\n")
                out.writeBytes("Content-Type: audio/wav\r\n\r\n")
                out.write(wavBytes)
                out.writeBytes("\r\n--$boundary--\r\n")
                out.flush()
            }

            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            val body = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }.orEmpty()

            if (code !in 200..299) {
                val detail = extractErrorMessage(body)
                val msg = when (code) {
                    401 -> "API Key 无效或未填写正确，请在小熊拼音首页检查"
                    403 -> "接口拒绝访问 (403)${if (detail.isNotEmpty()) "：$detail" else ""}"
                    429 -> "请求过于频繁或额度超限 (429)"
                    else -> if (detail.isNotEmpty()) "识别失败 ($code)：$detail" else "识别失败 ($code)"
                }
                throw VoiceApiException(msg)
            }

            val rawText = runCatching {
                JSONObject(body).optString("text", "")
            }.getOrDefault(body)

            // 清理少数模型可能附带的 <|zh|> / <|EMO_UNKNOWN|> 控制标记
            return rawText
                .replace(SPECIAL_TAG_REGEX, "")
                .trim()
        } finally {
            conn.disconnect()
        }
    }

    private fun extractErrorMessage(body: String): String {
        if (body.isBlank()) return ""
        return runCatching {
            val obj = JSONObject(body)
            val err = obj.optJSONObject("error")
            err?.optString("message")?.takeIf { it.isNotBlank() }
                ?: obj.optString("message").takeIf { it.isNotBlank() }
                ?: ""
        }.getOrDefault("")
    }

    private fun computeRawRms(pcm: ByteArray, length: Int): Float {
        var sumSq = 0.0
        var count = 0
        var i = 0
        while (i + 1 < length) {
            val lo = pcm[i].toInt() and 0xFF
            val hi = pcm[i + 1].toInt()
            val sample = (hi shl 8) or lo
            val norm = sample / 32768.0
            sumSq += norm * norm
            count++
            i += 2
        }
        if (count == 0) return 0f
        return sqrt(sumSq / count).toFloat()
    }

    private fun wrapPcmAsWav(pcm: ByteArray): ByteArray {
        val totalDataLen = pcm.size + 36
        val byteRate = SAMPLE_RATE * 1 * 16 / 8
        val header = ByteArray(44)
        // RIFF header
        header[0] = 'R'.code.toByte()
        header[1] = 'I'.code.toByte()
        header[2] = 'F'.code.toByte()
        header[3] = 'F'.code.toByte()
        writeIntLE(header, 4, totalDataLen)
        header[8] = 'W'.code.toByte()
        header[9] = 'A'.code.toByte()
        header[10] = 'V'.code.toByte()
        header[11] = 'E'.code.toByte()
        // fmt chunk
        header[12] = 'f'.code.toByte()
        header[13] = 'm'.code.toByte()
        header[14] = 't'.code.toByte()
        header[15] = ' '.code.toByte()
        writeIntLE(header, 16, 16) // PCM chunk size
        writeShortLE(header, 20, 1) // AudioFormat = 1 (PCM)
        writeShortLE(header, 22, 1) // NumChannels = 1
        writeIntLE(header, 24, SAMPLE_RATE)
        writeIntLE(header, 28, byteRate)
        writeShortLE(header, 32, 2) // BlockAlign = 2
        writeShortLE(header, 34, 16) // BitsPerSample = 16
        // data chunk
        header[36] = 'd'.code.toByte()
        header[37] = 'a'.code.toByte()
        header[38] = 't'.code.toByte()
        header[39] = 'a'.code.toByte()
        writeIntLE(header, 40, pcm.size)

        return ByteArray(44 + pcm.size).also { wav ->
            System.arraycopy(header, 0, wav, 0, 44)
            System.arraycopy(pcm, 0, wav, 44, pcm.size)
        }
    }

    private fun writeIntLE(buf: ByteArray, offset: Int, value: Int) {
        buf[offset] = (value and 0xFF).toByte()
        buf[offset + 1] = ((value ushr 8) and 0xFF).toByte()
        buf[offset + 2] = ((value ushr 16) and 0xFF).toByte()
        buf[offset + 3] = ((value ushr 24) and 0xFF).toByte()
    }

    private fun writeShortLE(buf: ByteArray, offset: Int, value: Int) {
        buf[offset] = (value and 0xFF).toByte()
        buf[offset + 1] = ((value ushr 8) and 0xFF).toByte()
    }

    private class VoiceApiException(message: String) : Exception(message)

    companion object {
        private const val SAMPLE_RATE = 16_000
        private const val READ_CHUNK_BYTES = 1_280 // 40ms @ 16kHz 16-bit mono
        private const val MIN_PCM_BYTES = SAMPLE_RATE * 2 / 4 // 0.25s
        private const val MAX_PCM_BYTES = SAMPLE_RATE * 2 * 60 // 60s
        private const val WARMUP_SKIP_MS = 160L
        private const val SILENCE_AUTO_STOP_MS = 500L
        private const val NO_SPEECH_TIMEOUT_MS = 7_000L
        private const val MIN_SPEECH_RMS = 0.011f
        private val SPECIAL_TAG_REGEX = Regex("<\\|[^|]+\\|>")
    }
}
