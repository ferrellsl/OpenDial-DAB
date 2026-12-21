package io.github.ferrellsl.opendialdab

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack

/**
 * The native DAB engine (native-lib.cpp -> dab::Engine -> welle.io).
 *
 * Control functions are called from one worker thread at a time (MainActivity.worker), never
 * from the UI thread: tune and scan take seconds. The cb* functions are called by the engine
 * from its decoder threads: they only copy and hand on to [listener], except cbAudio, which
 * writes straight into the AudioTrack (a blocking write: it paces the decoder).
 */
object DabNative {
    init {
        System.loadLibrary("opendialdab")
    }

    interface Listener {
        fun onSync(sync: Boolean)
        fun onSnr(snr: Float)
        fun onEnsemble(label: String)
        fun onDls(text: String)
        fun onSlide(data: ByteArray)
        fun onScanFound(channel: String, label: String)
        fun onEnded()
        fun onErrors(frame: Int, aac: Int, rsUncorrected: Boolean, rsCorrected: Int)
        fun onMessage(error: Boolean, text: String)
    }

    /** What the decoder says it is playing ("HE-AAC v2 stereo 48 kHz"...), from the latest audio block. */
    @Volatile var audioMode = ""
    @Volatile var audioRate = 0

    @Volatile var listener: Listener? = null

    external fun openUsb(fd: Int): String
    external fun openFile(fd: Int, name: String, s8: Boolean): String
    external fun tune(channel: String): Boolean
    external fun scan(dwellMs: Int)
    external fun stopScan()
    external fun services(): Array<String>
    external fun ensemble(): String
    external fun play(sid: Int): Boolean
    external fun gainSteps(): IntArray
    external fun setGain(tenths: Int, agc: Boolean)
    external fun close()
    external fun channels(): Array<String>
    /** Cover art online: {has song "1"/"0", artist, title, serial, newest slide is the song's own "1"/"0"}. */
    external fun songState(): Array<String>

    // ---- audio ----
    private val audioLock = Any()
    private var track: AudioTrack? = null
    private var trackRate = 0
    @Volatile var muted = false   // set before close(): the decoder thread must not block in write()

    fun stopAudio() {
        synchronized(audioLock) {
            track?.run { pause(); flush(); release() }
            track = null
            trackRate = 0
        }
    }

    @JvmStatic fun cbAudio(pcm: ShortArray, rate: Int, mode: String) {
        audioMode = mode
        audioRate = rate
        if (muted) return
        val t = synchronized(audioLock) {
            if (track == null || rate != trackRate) {
                track?.release()
                val min = AudioTrack.getMinBufferSize(rate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT)
                track = AudioTrack.Builder()
                    .setAudioAttributes(AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setAudioFormat(AudioFormat.Builder()
                        .setSampleRate(rate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(maxOf(min * 4, rate * 4 / 2))   // ~0.5 s
                    .setTransferMode(AudioTrack.MODE_STREAM)
                    .build()
                    .also { it.play() }
                trackRate = rate
            }
            track
        } ?: return
        t.write(pcm, 0, pcm.size)
    }

    @JvmStatic fun cbSync(sync: Boolean) { listener?.onSync(sync) }
    @JvmStatic fun cbSnr(snr: Float) { listener?.onSnr(snr) }
    @JvmStatic fun cbEnsemble(label: String) { listener?.onEnsemble(label) }
    @JvmStatic fun cbDls(text: String) { listener?.onDls(text) }
    @JvmStatic fun cbSlide(data: ByteArray) { listener?.onSlide(data) }
    @JvmStatic fun cbScanFound(channel: String, label: String) { listener?.onScanFound(channel, label) }
    @JvmStatic fun cbEnded() { listener?.onEnded() }
    @JvmStatic fun cbErrors(frame: Int, aac: Int, rsUncorrected: Boolean, rsCorrected: Int) {
        listener?.onErrors(frame, aac, rsUncorrected, rsCorrected)
    }
    @JvmStatic fun cbMessage(error: Boolean, text: String) { listener?.onMessage(error, text) }
}
