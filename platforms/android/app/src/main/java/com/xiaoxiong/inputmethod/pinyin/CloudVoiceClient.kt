package com.xiaoxiong.inputmethod.pinyin

import android.annotation.SuppressLint
import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.MediaMuxer
import android.media.MediaRecorder
import android.media.audiofx.AcousticEchoCanceler
import android.media.audiofx.NoiseSuppressor
import android.os.Build
import android.os.Handler
import android.os.Looper
import androidx.annotation.RequiresApi
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.File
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
 * 含：临时独占音频焦点（自动暂停/恢复音乐播放）、硬件 AEC/NS 降噪、HTTPS 连接预热、首尾静音裁剪、AAC(.m4a) 高压缩上传与 WAV 自动兜底。
 */
class CloudVoiceClient(
    context: Context,
    private val cacheDir: File
) {

    interface RecordingCallback {
        fun onStarted()
        fun onLevelChanged(level: Float, elapsedSeconds: Int, hasSpeech: Boolean, silenceMs: Long)
        fun onAutoStopRequested()
        fun onNoSpeechTimeout()
        fun onMaxDurationReached()
        fun onError(message: String)
    }

    private data class RecordedClip(
        val rawPcm: ByteArray,
        val firstSpeechByte: Int,
        val lastSpeechByte: Int
    )

    private val mainHandler = Handler(Looper.getMainLooper())
    private val audioManager = context.applicationContext.getSystemService(Context.AUDIO_SERVICE) as? AudioManager
    private val prewarmExecutor = Executors.newSingleThreadExecutor()
    private val uploadExecutor = Executors.newSingleThreadExecutor()

    private val lock = Any()
    private var audioRecord: AudioRecord? = null
    private var recordThread: Thread? = null
    private var pcmBuffer: ByteArrayOutputStream? = null
    private var noiseSuppressor: NoiseSuppressor? = null
    private var echoCanceler: AcousticEchoCanceler? = null
    private var activeFocusRequest: Any? = null
    private var hasLegacyAudioFocus = false
    private var mutedMusicStream = false
    private var savedMusicVolume = -1
    private val audioFocusListener = AudioManager.OnAudioFocusChangeListener { /* 仅用于规范申请/归还临时独占音频焦点 */ }
    private var firstSpeechByteOffset = -1
    private var lastSpeechByteOffset = 0

    @Volatile
    private var isRecording = false

    @Volatile
    private var startTimeMs = 0L

    @Volatile
    private var lastPrewarmMs = 0L

    @Volatile
    private var preferWavFallback = false

    fun prewarm(config: VoiceConfig) {
        if (!config.hasApiKey) return
        val now = System.currentTimeMillis()
        if (now - lastPrewarmMs < PREWARM_COOLDOWN_MS) return
        lastPrewarmMs = now
        prewarmExecutor.execute {
            runCatching {
                val targetUrl = URL(config.apiUrl)
                val healthUrl = URL(targetUrl.protocol, targetUrl.host, targetUrl.port, "/")
                val conn = (healthUrl.openConnection() as HttpURLConnection).apply {
                    requestMethod = "HEAD"
                    connectTimeout = 5_000
                    readTimeout = 5_000
                    useCaches = false
                }
                val code = conn.responseCode
                val stream = if (code in 200..299) conn.inputStream else conn.errorStream
                stream?.use { it.readBytes() }
            }
        }
    }

    @SuppressLint("MissingPermission")
    fun startRecording(callback: RecordingCallback): Boolean {
        stopRecordingOnly()

        // 发起语音前申请临时独占音频焦点，通知音乐/视频软件自动暂停外放
        requestTransientAudioFocus()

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
            abandonTransientAudioFocus()
            callback.onError("麦克风初始化失败，请确认权限或是否被其他应用占用")
            return false
        }

        attachAudioEffects(recorder.audioSessionId)

        val stream = ByteArrayOutputStream(SAMPLE_RATE * 2 * 10)
        synchronized(lock) {
            audioRecord = recorder
            pcmBuffer = stream
            firstSpeechByteOffset = -1
            lastSpeechByteOffset = 0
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
            var candidateStartByte = -1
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
                    val frameStartByte: Int
                    val frameEndByte: Int
                    synchronized(lock) {
                        val buf = pcmBuffer
                        if (buf != null && buf.size() < MAX_PCM_BYTES) {
                            frameStartByte = buf.size()
                            buf.write(readBuf, 0, read)
                            frameEndByte = buf.size()
                        } else {
                            frameStartByte = buf?.size() ?: 0
                            frameEndByte = frameStartByte
                        }
                    }

                    val now = System.currentTimeMillis()
                    val elapsedMs = now - startTimeMs
                    val rawRms = computeRawRms(readBuf, read)

                    if (elapsedMs >= WARMUP_SKIP_MS) {
                        if (!hasDetectedSpeech && (ambientSamples < 4 || rawRms < ambientRms * 1.8f)) {
                            val blended = if (ambientSamples == 0) rawRms else ambientRms * 0.85f + rawRms * 0.15f
                            ambientRms = max(0.002f, min(0.25f, blended))
                            ambientSamples++
                        }

                        val startThreshold = max(MIN_SPEECH_RMS, max(ambientRms * 2.4f, ambientRms + 0.014f))
                        val activeThreshold = if (hasDetectedSpeech) {
                            max(ambientRms * 1.65f, startThreshold * 0.75f)
                        } else {
                            startThreshold
                        }

                        // 只在非语音帧上更新环境底噪，避免轻声词/尾音把 activeThreshold 抬高导致提前断句
                        if (hasDetectedSpeech && rawRms < activeThreshold) {
                            val adapted = ambientRms * 0.92f + rawRms * 0.08f
                            ambientRms = max(0.002f, min(0.25f, adapted))
                        }

                        if (rawRms >= activeThreshold) {
                            if (consecutiveSpeechFrames == 0) {
                                candidateStartByte = frameStartByte
                            }
                            consecutiveSpeechFrames++
                            if (hasDetectedSpeech || consecutiveSpeechFrames >= 3) {
                                if (!hasDetectedSpeech) {
                                    hasDetectedSpeech = true
                                    synchronized(lock) {
                                        if (firstSpeechByteOffset < 0) {
                                            firstSpeechByteOffset = max(0, candidateStartByte)
                                        }
                                    }
                                }
                                lastSpeechMs = now
                                synchronized(lock) {
                                    lastSpeechByteOffset = frameEndByte
                                }
                            }
                        } else {
                            consecutiveSpeechFrames = 0
                            candidateStartByte = -1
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
                        val silenceMsSnap = if (speechSnap) max(0L, now - lastSpeechMs) else 0L
                        mainHandler.post {
                            if (isRecording) {
                                callback.onLevelChanged(level, elapsed, speechSnap, silenceMsSnap)
                            }
                        }
                    }
                    if (frameEndByte >= MAX_PCM_BYTES) {
                        isRecording = false
                        mainHandler.post { callback.onMaxDurationReached() }
                        break
                    }
                } else if (read < 0) {
                    if (isRecording) {
                        isRecording = false
                        mainHandler.post {
                            stopRecordingOnly()
                            callback.onError("录音中断，请重试")
                        }
                    }
                    break
                } else if (!hasDetectedSpeech && System.currentTimeMillis() - startTimeMs >= NO_SPEECH_TIMEOUT_MS) {
                    isRecording = false
                    mainHandler.post { callback.onNoSpeechTimeout() }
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
        val clip = finishAndExtractClip()
        val trimmedPcm = trimSilence(clip)
        if (trimmedPcm.size < MIN_PCM_BYTES) {
            mainHandler.post { onError("说话时间太短，请说完后再试") }
            return
        }

        uploadExecutor.execute {
            try {
                val m4aBytes = if (!preferWavFallback) encodePcmToM4a(trimmedPcm) else null
                val text = if (m4aBytes != null) {
                    try {
                        uploadAudio(config, m4aBytes, "voice.m4a", "audio/mp4")
                    } catch (e: VoiceApiException) {
                        if (e.httpCode == 400 || e.httpCode == 415) {
                            preferWavFallback = true
                            uploadAudio(config, wrapPcmAsWav(trimmedPcm), "voice.wav", "audio/wav")
                        } else {
                            throw e
                        }
                    }
                } else {
                    uploadAudio(config, wrapPcmAsWav(trimmedPcm), "voice.wav", "audio/wav")
                }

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
        finishAndExtractClip()
    }

    fun destroy() {
        stopRecordingOnly()
        prewarmExecutor.shutdownNow()
        uploadExecutor.shutdownNow()
    }

    private fun trimSilence(clip: RecordedClip): ByteArray {
        val raw = clip.rawPcm
        if (clip.firstSpeechByte < 0 || clip.lastSpeechByte <= clip.firstSpeechByte) {
            return raw
        }
        val evenMask = 1.inv()
        val floorStart = min(raw.size, FADE_OUT_SKIP_BYTES)
        val start = max(floorStart, clip.firstSpeechByte - PRE_ROLL_BYTES) and evenMask
        val end = min(raw.size, clip.lastSpeechByte + POST_ROLL_BYTES) and evenMask
        if (end - start < MIN_PCM_BYTES) {
            return raw
        }
        if (start == 0 && end == raw.size) {
            return raw
        }
        return raw.copyOfRange(start, end)
    }

    private fun encodePcmToM4a(pcm: ByteArray): ByteArray? {
        var codec: MediaCodec? = null
        var muxer: MediaMuxer? = null
        var muxerStarted = false
        val outFile = File(cacheDir, "xxpy_voice_${System.nanoTime()}.m4a")
        try {
            val format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, SAMPLE_RATE, 1).apply {
                setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
                setInteger(MediaFormat.KEY_BIT_RATE, AAC_BIT_RATE)
                setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16_384)
            }
            codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC).apply {
                configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                start()
            }
            muxer = MediaMuxer(outFile.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)

            var trackIndex = -1
            var inputOffset = 0
            var inputDone = false
            var outputDone = false
            val info = MediaCodec.BufferInfo()
            val deadlineMs = System.currentTimeMillis() + 1_500L

            while (!outputDone && System.currentTimeMillis() < deadlineMs) {
                if (!inputDone) {
                    val inIdx = codec.dequeueInputBuffer(4_000L)
                    if (inIdx >= 0) {
                        val inBuf = codec.getInputBuffer(inIdx)
                        if (inBuf != null) {
                            if (inputOffset >= pcm.size) {
                                val ptsUs = (pcm.size.toLong() / 2L) * 1_000_000L / SAMPLE_RATE
                                codec.queueInputBuffer(inIdx, 0, 0, ptsUs, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                                inputDone = true
                            } else {
                                inBuf.clear()
                                val chunk = min(inBuf.remaining(), pcm.size - inputOffset)
                                inBuf.put(pcm, inputOffset, chunk)
                                val ptsUs = (inputOffset.toLong() / 2L) * 1_000_000L / SAMPLE_RATE
                                codec.queueInputBuffer(inIdx, 0, chunk, ptsUs, 0)
                                inputOffset += chunk
                            }
                        }
                    }
                }

                while (true) {
                    val outIdx = codec.dequeueOutputBuffer(info, 2_000L)
                    if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        if (!muxerStarted) {
                            trackIndex = muxer.addTrack(codec.outputFormat)
                            muxer.start()
                            muxerStarted = true
                        }
                    } else if (outIdx >= 0) {
                        val outBuf = codec.getOutputBuffer(outIdx)
                        if (outBuf != null &&
                            muxerStarted &&
                            (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 &&
                            info.size > 0
                        ) {
                            outBuf.position(info.offset)
                            outBuf.limit(info.offset + info.size)
                            muxer.writeSampleData(trackIndex, outBuf, info)
                        }
                        codec.releaseOutputBuffer(outIdx, false)
                        if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                            outputDone = true
                            break
                        }
                    } else {
                        break
                    }
                }
            }

            if (!outputDone || !muxerStarted) {
                return null
            }
            // 先正常停止 muxer 写入完整 moov atom 再读取字节
            muxer.stop()
            muxerStarted = false

            if (!outFile.exists()) return null
            val bytes = outFile.readBytes()
            return if (bytes.size in 128 until pcm.size) bytes else null
        } catch (_: Throwable) {
            return null
        } finally {
            runCatching { codec?.stop() }
            runCatching { codec?.release() }
            runCatching { if (muxerStarted) muxer?.stop() }
            runCatching { muxer?.release() }
            runCatching { outFile.delete() }
        }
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

    private fun requestTransientAudioFocus() {
        val am = audioManager ?: return
        synchronized(lock) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                val req = AudioFocusCompat26.request(am, audioFocusListener, mainHandler)
                if (req != null) {
                    activeFocusRequest = req
                }
            } else {
                @Suppress("DEPRECATION")
                val res = am.requestAudioFocus(
                    audioFocusListener,
                    AudioManager.STREAM_MUSIC,
                    AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE
                )
                hasLegacyAudioFocus = (res == AudioManager.AUDIOFOCUS_REQUEST_GRANTED)
            }

            // 抖音等视频软件常忽略临时焦点而不暂停外放，录音期间临时静音媒体流并在结束时恢复
            val alreadyMuted = runCatching { am.isStreamMute(AudioManager.STREAM_MUSIC) }.getOrDefault(false)
            if (!alreadyMuted && !mutedMusicStream) {
                val prevVol = runCatching { am.getStreamVolume(AudioManager.STREAM_MUSIC) }.getOrDefault(-1)
                val adjustOk = runCatching {
                    am.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_MUTE, 0)
                    true
                }.getOrDefault(false)
                val nowMuted = runCatching { am.isStreamMute(AudioManager.STREAM_MUSIC) }.getOrDefault(false)
                if (!nowMuted && prevVol > 0) {
                    val volZeroOk = runCatching {
                        am.setStreamVolume(AudioManager.STREAM_MUSIC, 0, 0)
                        true
                    }.getOrDefault(false)
                    if (volZeroOk) {
                        savedMusicVolume = prevVol
                        mutedMusicStream = true
                    }
                } else if (adjustOk && nowMuted) {
                    savedMusicVolume = -1
                    mutedMusicStream = true
                }
            }
        }
    }

    private fun abandonTransientAudioFocus() {
        val am = audioManager ?: return
        val reqToAbandon: Any?
        val hadLegacy: Boolean
        val shouldUnmuteMusic: Boolean
        val restoreVolume: Int
        synchronized(lock) {
            reqToAbandon = activeFocusRequest
            activeFocusRequest = null
            hadLegacy = hasLegacyAudioFocus
            hasLegacyAudioFocus = false
            shouldUnmuteMusic = mutedMusicStream
            restoreVolume = savedMusicVolume
            mutedMusicStream = false
            savedMusicVolume = -1
        }
        if (shouldUnmuteMusic) {
            if (restoreVolume > 0) {
                runCatching { am.setStreamVolume(AudioManager.STREAM_MUSIC, restoreVolume, 0) }
            } else {
                runCatching { am.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_UNMUTE, 0) }
            }
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && reqToAbandon != null) {
            AudioFocusCompat26.abandon(am, reqToAbandon)
        } else if (hadLegacy) {
            @Suppress("DEPRECATION")
            runCatching { am.abandonAudioFocus(audioFocusListener) }
        }
    }

    @RequiresApi(Build.VERSION_CODES.O)
    private object AudioFocusCompat26 {
        fun request(
            am: AudioManager,
            listener: AudioManager.OnAudioFocusChangeListener,
            handler: Handler
        ): AudioFocusRequest? {
            return runCatching {
                val attrs = AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_ASSISTANT)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                    .build()
                val req = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE)
                    .setAudioAttributes(attrs)
                    .setAcceptsDelayedFocusGain(false)
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(listener, handler)
                    .build()
                val res = am.requestAudioFocus(req)
                if (res == AudioManager.AUDIOFOCUS_REQUEST_GRANTED) req else null
            }.getOrNull()
        }

        fun abandon(am: AudioManager, req: Any) {
            val focusReq = req as? AudioFocusRequest ?: return
            runCatching { am.abandonAudioFocusRequest(focusReq) }
        }
    }

    private fun attachAudioEffects(sessionId: Int) {
        releaseAudioEffects()
        if (NoiseSuppressor.isAvailable()) {
            val ns = runCatching {
                NoiseSuppressor.create(sessionId)?.apply { enabled = true }
            }.getOrNull()
            synchronized(lock) {
                noiseSuppressor = ns
            }
        }
        if (AcousticEchoCanceler.isAvailable()) {
            val aec = runCatching {
                AcousticEchoCanceler.create(sessionId)?.apply { enabled = true }
            }.getOrNull()
            synchronized(lock) {
                echoCanceler = aec
            }
        }
    }

    private fun releaseAudioEffects() {
        val ns: NoiseSuppressor?
        val aec: AcousticEchoCanceler?
        synchronized(lock) {
            ns = noiseSuppressor
            aec = echoCanceler
            noiseSuppressor = null
            echoCanceler = null
        }
        runCatching { ns?.release() }
        runCatching { aec?.release() }
    }

    private fun finishAndExtractClip(): RecordedClip {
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
        releaseAudioEffects()
        try {
            recorderToStop?.release()
        } catch (_: Throwable) {
            // 忽略释放异常
        }
        abandonTransientAudioFocus()

        return synchronized(lock) {
            val data = pcmBuffer?.toByteArray() ?: ByteArray(0)
            val clip = RecordedClip(
                rawPcm = data,
                firstSpeechByte = firstSpeechByteOffset,
                lastSpeechByte = lastSpeechByteOffset
            )
            pcmBuffer = null
            firstSpeechByteOffset = -1
            lastSpeechByteOffset = 0
            clip
        }
    }

    private fun uploadAudio(
        config: VoiceConfig,
        audioBytes: ByteArray,
        fileName: String,
        mimeType: String
    ): String {
        val boundary = "----XiaoXiongVoice${System.currentTimeMillis()}"
        val conn = (URL(config.apiUrl).openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"
            connectTimeout = 10_000
            readTimeout = 20_000
            doInput = true
            doOutput = true
            useCaches = false
            setRequestProperty("Authorization", "Bearer ${config.apiKey}")
            setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
            setRequestProperty("Accept", "application/json")
        }

        return try {
            DataOutputStream(conn.outputStream).use { out ->
                out.writeBytes("--$boundary\r\n")
                out.writeBytes("Content-Disposition: form-data; name=\"model\"\r\n\r\n")
                out.write(config.model.toByteArray(Charsets.UTF_8))
                out.writeBytes("\r\n")

                out.writeBytes("--$boundary\r\n")
                out.writeBytes("Content-Disposition: form-data; name=\"file\"; filename=\"$fileName\"\r\n")
                out.writeBytes("Content-Type: $mimeType\r\n\r\n")
                out.write(audioBytes)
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
                throw VoiceApiException(code, msg)
            }

            val rawText = runCatching {
                JSONObject(body).optString("text", "")
            }.getOrDefault(body)

            rawText
                .replace(SPECIAL_TAG_REGEX, "")
                .trim()
        } catch (t: Throwable) {
            if (t !is VoiceApiException) {
                runCatching { conn.disconnect() }
            }
            throw t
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
        header[0] = 'R'.code.toByte()
        header[1] = 'I'.code.toByte()
        header[2] = 'F'.code.toByte()
        header[3] = 'F'.code.toByte()
        writeIntLE(header, 4, totalDataLen)
        header[8] = 'W'.code.toByte()
        header[9] = 'A'.code.toByte()
        header[10] = 'V'.code.toByte()
        header[11] = 'E'.code.toByte()
        header[12] = 'f'.code.toByte()
        header[13] = 'm'.code.toByte()
        header[14] = 't'.code.toByte()
        header[15] = ' '.code.toByte()
        writeIntLE(header, 16, 16)
        writeShortLE(header, 20, 1)
        writeShortLE(header, 22, 1)
        writeIntLE(header, 24, SAMPLE_RATE)
        writeIntLE(header, 28, byteRate)
        writeShortLE(header, 32, 2)
        writeShortLE(header, 34, 16)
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

    private class VoiceApiException(val httpCode: Int, message: String) : Exception(message)

    companion object {
        private const val SAMPLE_RATE = 16_000
        private const val READ_CHUNK_BYTES = 1_280 // 40ms @ 16kHz 16-bit mono
        private const val MIN_PCM_BYTES = SAMPLE_RATE * 2 / 4 // 0.25s
        private const val MAX_PCM_BYTES = SAMPLE_RATE * 2 * 60 // 60s
        private const val PRE_ROLL_BYTES = SAMPLE_RATE * 2 * 240 / 1000 // 240ms
        private const val FADE_OUT_SKIP_BYTES = SAMPLE_RATE * 2 * 120 / 1000 // 跳过音频焦点刚切走时的 120ms 外放淡出尾音
        private const val POST_ROLL_BYTES = SAMPLE_RATE * 2 * 160 / 1000 // 160ms
        private const val AAC_BIT_RATE = 24_000
        private const val PREWARM_COOLDOWN_MS = 20_000L
        private const val WARMUP_SKIP_MS = 220L
        const val SILENCE_AUTO_STOP_MS = 1_000L
        private const val NO_SPEECH_TIMEOUT_MS = 7_000L
        private const val MIN_SPEECH_RMS = 0.011f
        private val SPECIAL_TAG_REGEX = Regex("<\\|[^|]+\\|>")
    }
}
