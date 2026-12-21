package io.github.ferrellsl.opendialdab

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.text.TextPaint
import android.util.TypedValue
import android.view.Gravity
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.HorizontalScrollView
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupMenu
import android.widget.PopupWindow
import android.widget.SeekBar
import android.widget.TableLayout
import android.widget.TableRow
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import com.google.android.material.button.MaterialButton
import com.google.android.material.card.MaterialCardView
import org.xmlpull.v1.XmlPullParser
import java.io.File
import java.util.Locale
import java.util.concurrent.Executors
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The OpenDial-DAB screen, laid out like OpenDial's (see activity_main.xml):
 * the VFD shows the Band III channel's frequency, ❮ ❯ step through the channels (only the ones
 * a scan found, once you have scanned), the chip under it picks one of the ensemble's services,
 * ⚙ holds the source / scan / gain menu, and below: favorites, the slideshow, the service name,
 * its programme type, the DLS text and the signal line with its details.
 *
 * Audio plays only while the app is open (no background service yet).
 */
class MainActivity : AppCompatActivity(), DabNative.Listener {

    private val ui = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()   // every native control call runs here

    // ---- views ----
    private lateinit var root: LinearLayout
    private lateinit var vfdPanel: View
    private lateinit var vfdGhost: TextView
    private lateinit var vfdFreq: TextView
    private lateinit var vfdChannel: TextView
    private lateinit var vfdUnit: TextView
    private lateinit var pauseButton: ImageButton
    private lateinit var programRow: LinearLayout
    private lateinit var presetScroll: HorizontalScrollView
    private lateinit var presetRow: LinearLayout
    private lateinit var presetHint: TextView
    private lateinit var nowImage: ImageView
    private lateinit var stationName: TextView
    private lateinit var presetStar: TextView
    private lateinit var programName: TextView
    private lateinit var statusHint: TextView
    private lateinit var songTitle: TextView
    private lateinit var startButton: Button
    private lateinit var signalDot: TextView
    private lateinit var signalLine: TextView
    private lateinit var signalArrow: TextView
    private lateinit var signalTable: TableLayout
    private lateinit var debugToggle: Button
    private lateinit var debugText: TextView

    // ---- state ----
    private val channels = mutableListOf<Pair<String, Int>>()     // name, Hz (Band III, 5A..13F)
    private val found = LinkedHashMap<String, String>()            // channel -> ensemble label, from a scan
    private var channel = "12B"                                    // what the VFD shows
    private var source = Source.NONE
    private var lastSource = Source.NONE
    private var sourceName = ""
    private var usbConnection: UsbDeviceConnection? = null
    private var gainSteps = IntArray(0)
    private var gainIndex = -1
    private var agc = false
    @Volatile private var scanning = false

    private data class Svc(val sid: Int, val label: String, val kind: String, val kbps: Int,
                           val pty: Int, val subch: Int, val protection: String, val short: String)
    private var services = listOf<Svc>()
    private var ensemble = ""
    private var eid = 0
    private var playingSid = 0
    private var pendingSid = 0          // a favorite on another channel: play once the service shows up
    private var paused = false
    private var autoplay = false

    private var sync = false
    private var everSynced = false
    private var snr = 0f
    private var frameErrors = 0L
    private var aacErrors = 0L
    private var rsCorrected = 0L
    private var rsUncorrected = 0L
    private var lastErrorAt = 0L
    private var dls = ""
    private var slide: Bitmap? = null
    private var slideBytes: ByteArray? = null    // what [slide] was made from
    private var slideLive = false                // received now (not the one kept from last time)

    // cover art online
    private lateinit var blocked: BlockList
    private var coverBytes: ByteArray? = null
    private var coverBmp: Bitmap? = null
    private var shownBytes: ByteArray? = null    // what the picture shows (for "Block this picture")
    private var shownWhat = ""

    private var detailsOpen = false
    private var debugOpen = false
    private val log = ArrayDeque<String>()

    private var programPopup: PopupWindow? = null
    private var shownProgramsKey = ""
    private var shownPresetsKey = ""
    private var logoVersion = 0

    private enum class Source { NONE, USB, FILE }

    // ---- lifecycle ----

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // OpenDial's dark look: true black behind everything.
        if (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES)
            theme.applyStyle(R.style.ThemeOverlay_OpenDialDAB_Black, true)
        setContentView(R.layout.activity_main)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        root = findViewById(R.id.root)
        vfdPanel = findViewById(R.id.vfd_panel)
        vfdGhost = findViewById(R.id.vfd_ghost)
        vfdFreq = findViewById(R.id.vfd_freq)
        vfdChannel = findViewById(R.id.vfd_channel)
        vfdUnit = findViewById(R.id.vfd_unit)
        pauseButton = findViewById(R.id.pause_button)
        programRow = findViewById(R.id.program_row)
        presetScroll = findViewById(R.id.preset_scroll)
        presetRow = findViewById(R.id.preset_row)
        presetHint = findViewById(R.id.preset_hint)
        nowImage = findViewById(R.id.now_image)
        stationName = findViewById(R.id.station_name)
        presetStar = findViewById(R.id.preset_star)
        programName = findViewById(R.id.program_name)
        statusHint = findViewById(R.id.status_hint)
        songTitle = findViewById(R.id.song_title)
        startButton = findViewById(R.id.start_button)
        signalDot = findViewById(R.id.signal_dot)
        signalLine = findViewById(R.id.signal_line)
        signalArrow = findViewById(R.id.signal_arrow)
        signalTable = findViewById(R.id.signal_table)
        debugToggle = findViewById(R.id.debug_toggle)
        debugText = findViewById(R.id.debug_text)

        keepClearOfSystemBars()
        DabNative.listener = this
        blocked = BlockList(File(filesDir, "blocked_pictures.txt"))
        CoverArt.log = { line -> ui.post { addLog("Cover art: $line") } }
        nowImage.setOnLongClickListener { blockPicture() }

        for (line in DabNative.channels()) {
            val p = line.split('\t')
            channels += p[0] to p[1].toInt()
        }
        val prefs = getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        channel = prefs.getString(KEY_CHANNEL, "12B") ?: "12B"
        prefs.getString(KEY_FOUND, "")!!.split('\n').filter { it.isNotEmpty() }.forEach {
            val p = it.split('\t'); found[p[0]] = p.getOrElse(1) { "" }
        }
        detailsOpen = prefs.getBoolean(KEY_DETAILS_OPEN, false)
        debugOpen = prefs.getBoolean(KEY_DEBUG_OPEN, false)
        agc = prefs.getBoolean(KEY_AGC, false)
        gainIndex = prefs.getInt(KEY_GAIN, -1)

        findViewById<View>(R.id.tune_down).setOnClickListener { step(up = false) }
        findViewById<View>(R.id.tune_up).setOnClickListener { step(up = true) }
        vfdPanel.setOnClickListener { showChannelDialog() }
        vfdPanel.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> fitVfd() }
        pauseButton.setOnClickListener { togglePause() }
        findViewById<View>(R.id.stop_button).setOnClickListener { stopRadio() }
        findViewById<View>(R.id.settings_button).setOnClickListener { showSettingsMenu(it) }
        startButton.setOnClickListener { startRadio() }
        presetStar.setOnClickListener { togglePreset() }
        findViewById<View>(R.id.signal_box).setOnClickListener {
            detailsOpen = !detailsOpen
            prefs.edit().putBoolean(KEY_DETAILS_OPEN, detailsOpen).apply()
            refreshScreen()
        }
        debugToggle.setOnClickListener {
            debugOpen = !debugOpen
            prefs.edit().putBoolean(KEY_DEBUG_OPEN, debugOpen).apply()
            refreshScreen()
        }

        ContextCompat.registerReceiver(this, usbPermission, IntentFilter(ACTION_USB_PERMISSION),
            ContextCompat.RECEIVER_NOT_EXPORTED)

        showFrequency()
        refreshScreen()
        ui.post(poll)
        if (!handleIntent(intent)) {
            // Plugged in already? Start on it, like OpenDial does.
            if (findRtlSdr() != null) connectUsb()
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIntent(intent)
    }

    override fun onDestroy() {
        ui.removeCallbacksAndMessages(null)
        programPopup?.dismiss()
        unregisterReceiver(usbPermission)
        DabNative.listener = null
        closeSource()
        worker.shutdown()
        super.onDestroy()
    }

    private fun keepClearOfSystemBars() {
        val l = root.paddingLeft; val t = root.paddingTop; val r = root.paddingRight; val b = root.paddingBottom
        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.setPadding(l + bars.left, t + bars.top, r + bars.right, b + bars.bottom)
            insets
        }
    }

    /** True if the intent started something. */
    private fun handleIntent(intent: Intent): Boolean {
        if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) { connectUsb(); return true }
        // For testing: adb shell am start -n <pkg>/.MainActivity --es iqfile <path> --ez autoplay true
        // (the path must be readable by the app, e.g. its private files folder).
        val path = intent.getStringExtra("iqfile") ?: return false
        autoplay = intent.getBooleanExtra("autoplay", false)
        val f = File(path)
        val pfd = runCatching { ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY) }.getOrNull()
        if (pfd == null) toast("Cannot open $path") else openRecording(pfd, f.name)
        return true
    }

    // ------------------------------------------------------------------ sources

    private fun closeSource() {
        DabNative.muted = true
        DabNative.stopScan()
        worker.execute {
            DabNative.close()
            DabNative.stopAudio()
        }
        usbConnection?.close()
        usbConnection = null
        source = Source.NONE
        scanning = false
        resetPlaying()
    }

    private val pickFile = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri == null) return@registerForActivityResult
        val pfd = runCatching { contentResolver.openFileDescriptor(uri, "r") }.getOrNull()
        if (pfd == null) { toast("Cannot open the file"); return@registerForActivityResult }
        openRecording(pfd, uri.lastPathSegment?.substringAfterLast('/') ?: "recording")
    }

    private fun openRecording(pfd: ParcelFileDescriptor, name: String) {
        closeSource()
        val fd = pfd.detachFd()
        val s8 = name.contains(".s8", ignoreCase = true)
        sourceName = name
        source = Source.FILE
        lastSource = Source.FILE
        // A recording made on a known channel says so in its name ("12B.iq"); else the VFD shows "IQ".
        channel = Regex("(?<![0-9A-Za-z])(5[A-D]|[6-9][A-D]|1[0-2][A-D]|13[A-F])(?![0-9A-Za-z])", RegexOption.IGNORE_CASE)
            .find(name)?.value?.uppercase() ?: ""
        addLog("Opened $name")
        showFrequency()
        worker.execute {
            DabNative.muted = paused
            val err = DabNative.openFile(fd, name, s8)
            ui.post {
                if (err.isNotEmpty()) { toast(err); source = Source.NONE }
                gainSteps = IntArray(0)
                refreshScreen()
            }
        }
        refreshScreen()
    }

    private fun isRtlSdr(d: UsbDevice): Boolean {
        val p = resources.getXml(R.xml.device_filter)
        while (p.next() != XmlPullParser.END_DOCUMENT) {
            if (p.eventType == XmlPullParser.START_TAG && p.name == "usb-device") {
                val v = p.getAttributeIntValue(null, "vendor-id", -1)
                val pr = p.getAttributeIntValue(null, "product-id", -1)
                if (v == d.vendorId && pr == d.productId) return true
            }
        }
        return false
    }

    private fun findRtlSdr(): UsbDevice? =
        (getSystemService(Context.USB_SERVICE) as UsbManager).deviceList.values.firstOrNull { isRtlSdr(it) }

    private fun connectUsb() {
        val um = getSystemService(Context.USB_SERVICE) as UsbManager
        val dev = findRtlSdr()
        if (dev == null) { toast("No RTL-SDR found. Plug it in (USB OTG) and try again."); refreshScreen(); return }
        if (um.hasPermission(dev)) { openUsb(dev); return }
        val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        val pi = PendingIntent.getBroadcast(this, 0, Intent(ACTION_USB_PERMISSION).setPackage(packageName), flags)
        um.requestPermission(dev, pi)
    }

    private val usbPermission = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val dev: UsbDevice? = if (Build.VERSION.SDK_INT >= 33)
                i.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            else @Suppress("DEPRECATION") i.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            if (i.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false) && dev != null) openUsb(dev)
            else toast("USB permission was not given")
        }
    }

    private fun openUsb(dev: UsbDevice) {
        closeSource()
        val um = getSystemService(Context.USB_SERVICE) as UsbManager
        val conn = um.openDevice(dev)
        if (conn == null) { toast("The RTL-SDR did not open"); return }
        usbConnection = conn
        sourceName = dev.productName ?: "RTL-SDR"
        if (channel.isEmpty()) channel = getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_CHANNEL, "12B") ?: "12B"
        val fd = conn.fileDescriptor
        addLog("Opening $sourceName")
        worker.execute {
            DabNative.muted = paused
            val err = DabNative.openUsb(fd)
            val steps = if (err.isEmpty()) DabNative.gainSteps() else IntArray(0)
            ui.post {
                if (err.isNotEmpty()) {
                    toast(err); addLog(err); usbConnection?.close(); usbConnection = null; refreshScreen(); return@post
                }
                source = Source.USB
                lastSource = Source.USB
                gainSteps = steps
                // Start around 2/3 of the range: about 30 dB on an R820T, a sane start for Band III.
                if (gainIndex !in steps.indices) gainIndex = steps.size * 2 / 3
                applyGain()
                if (found.isEmpty()) scan() else tune(channel)
            }
        }
    }

    private fun applyGain() {
        if (gainSteps.isEmpty()) return
        val tenths = gainSteps[gainIndex.coerceIn(0, gainSteps.size - 1)]
        val auto = agc
        worker.execute { DabNative.setGain(tenths, auto) }
        getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putInt(KEY_GAIN, gainIndex).putBoolean(KEY_AGC, agc).apply()
    }

    private fun gainText(): String =
        if (gainSteps.isEmpty()) "-"
        else if (agc) "auto"
        else String.format(Locale.US, "%.1f dB", gainSteps[gainIndex.coerceIn(0, gainSteps.size - 1)] / 10f)

    // ------------------------------------------------------------------ ⏸ ⏹ / start

    private fun togglePause() {
        if (source == Source.NONE) { startRadio(); return }
        paused = !paused
        DabNative.muted = paused
        if (paused) DabNative.stopAudio()
        refreshScreen()
    }

    private fun stopRadio() {
        if (source == Source.NONE) return
        addLog("Stopped")
        closeSource()
        refreshScreen()
    }

    private fun startRadio() {
        paused = false
        when {
            findRtlSdr() != null -> connectUsb()
            lastSource == Source.FILE -> pickFile.launch(arrayOf("*/*"))
            else -> connectUsb()
        }
    }

    // ------------------------------------------------------------------ tuning

    /** The channels ❮ ❯ step through: the ones a scan found, or all of Band III before a scan. */
    private fun stepChannels(): List<String> =
        if (found.isNotEmpty()) channels.map { it.first }.filter { it in found } else channels.map { it.first }

    private fun step(up: Boolean) {
        if (source != Source.USB) { if (source == Source.NONE) toast(getString(R.string.plug_in)); return }
        if (scanning) return
        val list = stepChannels()
        if (list.isEmpty()) return
        val i = list.indexOf(channel)
        val next = if (i < 0) list.first()
                   else list[(i + if (up) 1 else -1 + list.size) % list.size]
        tune(next)
    }

    private fun tune(ch: String) {
        channel = ch
        getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_CHANNEL, ch).apply()
        showFrequency()
        if (source != Source.USB || scanning) { refreshScreen(); return }
        resetPlaying()
        addLog("Tune $ch")
        worker.execute { DabNative.tune(ch) }
        refreshScreen()
    }

    private fun showChannelDialog() {
        if (source == Source.FILE) return
        val names = channels.map { (name, hz) ->
            val f = String.format(Locale.US, "%-4s %.3f MHz", name, hz / 1e6)
            found[name]?.let { "$f   ${it.ifEmpty { "(ensemble)" }}" } ?: f
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle(R.string.pick_channel)
            .setSingleChoiceItems(names, channels.indexOfFirst { it.first == channel }) { d, which ->
                d.dismiss()
                tune(channels[which].first)
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun scan() {
        if (source != Source.USB) { toast(getString(R.string.plug_in)); return }
        if (scanning) { DabNative.stopScan(); return }
        scanning = true
        found.clear()
        resetPlaying()
        addLog("Scanning Band III")
        refreshScreen()
        worker.execute {
            DabNative.scan(1500)
            ui.post {
                scanning = false
                saveFound()
                addLog("Scan found ${found.size} ensemble(s)")
                val first = found.keys.firstOrNull()
                if (first != null) {
                    toast("Found ${found.size} ensemble(s)")
                    tune(if (channel in found) channel else first)
                } else {
                    toast("No ensembles found")
                    refreshScreen()
                }
            }
        }
    }

    private fun saveFound() {
        getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putString(KEY_FOUND, found.entries.joinToString("\n") { "${it.key}\t${it.value}" }).apply()
    }

    private fun resetPlaying() {
        sync = false
        everSynced = false
        ensemble = ""
        eid = 0
        services = emptyList()
        playingSid = 0
        dls = ""
        slide = null
        slideBytes = null
        slideLive = false
        frameErrors = 0; aacErrors = 0; rsCorrected = 0; rsUncorrected = 0; lastErrorAt = 0
        DabNative.audioMode = ""
        DabNative.stopAudio()
        programPopup?.dismiss()
    }

    // ------------------------------------------------------------------ VFD

    private fun showFrequency() {
        val hz = channels.firstOrNull { it.first == channel }?.second
        if (hz == null) {
            vfdFreq.text = "---.---"   // no channel (a recording): dashes, like an idle tuner
            vfdChannel.text = if (source == Source.FILE) "IQ" else "--"
        } else {
            vfdFreq.text = String.format(Locale.US, "%.3f", hz / 1e6).padStart(7, '!')
            vfdChannel.text = channel
        }
        fitVfd()
    }

    /** OpenDial's fitVfd: smaller digits (never below half) when the panel is too narrow. */
    private fun fitVfd() {
        val room = vfdPanel.width - vfdPanel.paddingLeft - vfdPanel.paddingRight
        if (room <= 0) return
        val metrics = resources.displayMetrics
        val column = vfdUnit.parent as View
        val columnWidth = maxOf(vfdUnit.paint.measureText(vfdUnit.text.toString()),
                                vfdChannel.paint.measureText("13F")) +
                          (column.layoutParams as ViewGroup.MarginLayoutParams).marginStart + 2 * metrics.density
        val padding = vfdGhost.paddingLeft + vfdGhost.paddingRight
        val fullSize = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, VFD_DIGITS_SP, metrics)
        val wanted = TextPaint(vfdGhost.paint).apply { textSize = fullSize }.measureText(vfdGhost.text.toString())
        val fits = room - columnWidth - padding
        val size = if (wanted <= fits) fullSize else maxOf(fullSize / 2, fullSize * fits / wanted)
        if (abs(vfdGhost.textSize - size) >= 0.5f) {
            vfdGhost.setTextSize(TypedValue.COMPLEX_UNIT_PX, size)
            vfdFreq.setTextSize(TypedValue.COMPLEX_UNIT_PX, size)
        }
    }

    // ------------------------------------------------------------------ ⚙

    private fun showSettingsMenu(anchor: View) {
        val m = PopupMenu(this, anchor)
        m.menu.add(0, 1, 0, if (scanning) getString(R.string.stop_scan) else getString(R.string.menu_scan))
            .isEnabled = source == Source.USB
        m.menu.add(0, 2, 1, R.string.menu_usb)
        m.menu.add(0, 3, 2, R.string.menu_file)
        m.menu.add(0, 4, 3, R.string.menu_gain).isEnabled = gainSteps.isNotEmpty()
        m.menu.add(0, 6, 4, R.string.menu_cover)
        m.menu.add(0, 5, 5, R.string.menu_about)
        m.setOnMenuItemClickListener {
            when (it.itemId) {
                6 -> showCoverArtDialog()
                1 -> scan()
                2 -> { paused = false; connectUsb() }
                3 -> { paused = false; pickFile.launch(arrayOf("*/*")) }
                4 -> showGainDialog()
                5 -> showAbout()
            }
            true
        }
        m.show()
    }

    private fun showGainDialog() {
        if (gainSteps.isEmpty()) return
        val pad = dpToPx(20)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(pad, pad / 2, pad, 0) }
        val label = TextView(this)
        val bar = SeekBar(this).apply { max = gainSteps.size - 1; progress = gainIndex.coerceIn(0, gainSteps.size - 1) }
        val auto = CheckBox(this).apply { setText(R.string.gain_auto); isChecked = agc }
        fun show() {
            bar.isEnabled = !auto.isChecked
            label.text = if (auto.isChecked) getString(R.string.gain_auto)
                         else String.format(Locale.US, "%.1f dB", gainSteps[bar.progress] / 10f)
        }
        bar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar, p: Int, fromUser: Boolean) {
                if (fromUser) { gainIndex = p; applyGain(); show() }
            }
            override fun onStartTrackingTouch(sb: SeekBar) {}
            override fun onStopTrackingTouch(sb: SeekBar) {}
        })
        auto.setOnCheckedChangeListener { _, on -> agc = on; applyGain(); show() }
        box.addView(label); box.addView(bar); box.addView(auto)
        show()
        AlertDialog.Builder(this).setTitle(R.string.gain_title).setView(box)
            .setPositiveButton(android.R.string.ok, null).show()
    }

    private fun showAbout() {
        val version = runCatching { packageManager.getPackageInfo(packageName, 0).versionName }.getOrNull() ?: ""
        AlertDialog.Builder(this)
            .setTitle("${getString(R.string.app_name)} $version")
            .setMessage(R.string.about_text)
            .setPositiveButton(android.R.string.ok, null)
            .show()
    }

    // ------------------------------------------------------------------ services (OpenDial's program chip)

    private fun audioServices() = services.filter { it.kind != "data" }

    private fun updateProgramButtons() {
        val list = audioServices()
        val current = list.firstOrNull { it.sid == playingSid }
        val key = list.joinToString(";") { "${it.sid}=${it.label}" } + " sel=$playingSid"
        if (key == shownProgramsKey) return
        shownProgramsKey = key
        programRow.removeAllViews()
        if (list.isEmpty()) { programPopup?.dismiss(); return }
        val chip = MaterialButton(this, null, com.google.android.material.R.attr.materialButtonStyle)
        chip.isAllCaps = false
        chip.minWidth = 0
        chip.minimumWidth = 0
        chip.setPaddingRelative(dpToPx(16), chip.paddingTop, dpToPx(8), chip.paddingBottom)
        chip.text = current?.label?.ifEmpty { null } ?: getString(R.string.services_chip, list.size)
        chip.icon = ContextCompat.getDrawable(this, R.drawable.ic_chevron_right)
        chip.iconGravity = MaterialButton.ICON_GRAVITY_TEXT_END
        chip.iconSize = dpToPx(26)
        chip.iconPadding = dpToPx(4)
        chip.contentDescription = getString(R.string.program_picker)
        chip.setOnClickListener { showProgramPopup(chip) }
        programRow.addView(chip, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        programPopup?.let { (it.contentView as? ViewGroup)?.let { card -> fillProgramStrip(stripOf(card)) } }
    }

    private fun stripOf(card: ViewGroup): LinearLayout =
        ((card.getChildAt(0) as HorizontalScrollView).getChildAt(0)) as LinearLayout

    /** The strip of all the ensemble's services, over the screen from the chip to the right edge. */
    private fun showProgramPopup(chip: View) {
        programPopup?.dismiss()
        val rootAt = IntArray(2).also { root.getLocationInWindow(it) }
        val chipAt = IntArray(2).also { chip.getLocationInWindow(it) }
        val left = chipAt[0] - dpToPx(10)
        val width = rootAt[0] + root.width - root.paddingRight - left

        val strip = LinearLayout(this)
        strip.orientation = LinearLayout.HORIZONTAL
        strip.gravity = Gravity.CENTER_VERTICAL
        val scroll = HorizontalScrollView(this)
        scroll.isFillViewport = true
        scroll.isHorizontalScrollBarEnabled = false
        scroll.isHorizontalFadingEdgeEnabled = true
        scroll.setFadingEdgeLength(dpToPx(32))
        scroll.addView(strip, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        val card = MaterialCardView(this)
        card.radius = dpToPx(14).toFloat()
        card.cardElevation = dpToPx(8).toFloat()
        card.setContentPadding(dpToPx(10), dpToPx(8), dpToPx(10), dpToPx(8))
        card.addView(scroll)

        val popup = PopupWindow(card, width, ViewGroup.LayoutParams.WRAP_CONTENT, true)
        popup.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        popup.isOutsideTouchable = true
        popup.elevation = dpToPx(8).toFloat()
        popup.setTouchInterceptor { _, _ ->
            root.removeCallbacks(closeProgramPopup)
            root.postDelayed(closeProgramPopup, PROGRAM_POPUP_MS)
            false
        }
        popup.setOnDismissListener {
            root.removeCallbacks(closeProgramPopup)
            if (programPopup === popup) programPopup = null
        }
        programPopup = popup
        stripWidth = width - dpToPx(20)
        fillProgramStrip(strip)
        popup.showAtLocation(root, Gravity.TOP or Gravity.START, left, chipAt[1] - dpToPx(8))
        root.postDelayed(closeProgramPopup, PROGRAM_POPUP_MS)
    }

    private var stripWidth = 0
    private val closeProgramPopup = Runnable { programPopup?.dismiss() }

    /** One button per service: "OpenDial Tone" over "DAB+ 64k". Same width when they fit, else they scroll. */
    private fun fillProgramStrip(strip: LinearLayout) {
        strip.removeAllViews()
        val list = audioServices()
        var selected: View? = null
        for ((i, s) in list.withIndex()) {
            val sel = s.sid == playingSid
            val style = if (sel) com.google.android.material.R.attr.materialButtonStyle
                        else com.google.android.material.R.attr.materialButtonOutlinedStyle
            val b = MaterialButton(this, null, style)
            b.isAllCaps = false
            b.minWidth = dpToPx(96)
            b.minimumWidth = dpToPx(96)
            b.setPaddingRelative(dpToPx(14), b.paddingTop, dpToPx(14), b.paddingBottom)
            b.minLines = 2
            b.maxLines = 2
            b.ellipsize = android.text.TextUtils.TruncateAt.END
            b.text = "${s.label.ifEmpty { String.format("%04X", s.sid) }}\n${s.kind} ${s.kbps}k"
            b.setOnClickListener { programPopup?.dismiss(); play(s) }
            val lp = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            lp.marginEnd = if (i < list.size - 1) dpToPx(8) else 0
            strip.addView(b, lp)
            if (sel) selected = b
        }
        val gaps = dpToPx(8) * (strip.childCount - 1)
        var widest = 0
        for (i in 0 until strip.childCount) {
            val c = strip.getChildAt(i)
            c.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED)
            widest = maxOf(widest, c.measuredWidth)
        }
        val equal = stripWidth > 0 && widest * strip.childCount + gaps <= stripWidth
        for (i in 0 until strip.childCount) {
            val lp = strip.getChildAt(i).layoutParams as LinearLayout.LayoutParams
            lp.width = if (equal) 0 else ViewGroup.LayoutParams.WRAP_CONTENT
            lp.weight = if (equal) 1f else 0f
        }
        val sv = strip.parent as? HorizontalScrollView
        val b = selected
        if (sv != null && b != null) sv.post { sv.smoothScrollTo(maxOf(0, b.left - (sv.width - b.width) / 2), 0) }
    }

    private fun play(s: Svc) {
        playingSid = s.sid
        pendingSid = 0
        dls = ""
        slideBytes = runCatching { logoFile(channel, s.sid).takeIf { it.exists() }?.readBytes() }.getOrNull()
        slide = slideBytes?.let { BitmapFactory.decodeByteArray(it, 0, it.size) }
        slideLive = false
        frameErrors = 0; aacErrors = 0; rsCorrected = 0; rsUncorrected = 0; lastErrorAt = 0
        DabNative.audioMode = ""
        DabNative.stopAudio()
        addLog("Play ${s.label} (${String.format("%04X", s.sid)})")
        worker.execute {
            val ok = DabNative.play(s.sid)
            if (!ok) ui.post { toast("Cannot play ${s.label}") }
        }
        refreshScreen()
    }

    // ------------------------------------------------------------------ favorites (OpenDial's presets)

    private data class Preset(val channel: String, val sid: Int, val label: String, val short: String) {
        fun encode() = "$channel\t$sid\t$label\t$short"
        companion object {
            fun decode(line: String): Preset? {
                val p = line.split('\t')
                if (p.size < 4) return null
                return Preset(p[0], p[1].toIntOrNull() ?: return null, p[2], p[3])
            }
        }
    }

    private fun loadPresets(): MutableList<Preset> =
        getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_PRESETS, "")!!
            .split('\n').mapNotNull { Preset.decode(it) }.toMutableList()

    private fun savePresets(list: List<Preset>) {
        getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putString(KEY_PRESETS, list.joinToString("\n") { it.encode() }).apply()
        shownPresetsKey = ""
    }

    private fun togglePreset() {
        val s = services.firstOrNull { it.sid == playingSid } ?: return
        val list = loadPresets()
        val i = list.indexOfFirst { it.channel == channel && it.sid == s.sid }
        if (i >= 0) list.removeAt(i) else list += Preset(channel, s.sid, s.label, s.short)
        savePresets(list)
        refreshScreen()
    }

    private fun tunePreset(p: Preset) {
        if (p.channel == channel && source != Source.NONE) {
            services.firstOrNull { it.sid == p.sid }?.let { play(it) } ?: run { pendingSid = p.sid }
            return
        }
        if (source != Source.USB) { toast(getString(R.string.plug_in)); return }
        tune(p.channel)
        pendingSid = p.sid
    }

    private fun updatePresets() {
        val presets = loadPresets()
        val currentIndex = presets.indexOfFirst { it.channel == channel && it.sid == playingSid }
        val isPreset = currentIndex >= 0
        presetStar.text = if (isPreset) "★" else "☆"
        presetStar.setTextColor(if (isPreset) color(R.color.preset_star_on) else stationName.currentTextColor)
        presetStar.contentDescription = getString(if (isPreset) R.string.preset_remove else R.string.preset_add)

        val key = presets.joinToString("|") { it.encode() } + "|$currentIndex|$logoVersion"
        if (key == shownPresetsKey) return
        shownPresetsKey = key

        presetHint.visibility = if (presets.isEmpty()) View.VISIBLE else View.GONE
        presetScroll.visibility = if (presets.isEmpty()) View.GONE else View.VISIBLE
        presetRow.removeAllViews()
        val inflater = LayoutInflater.from(this)
        for ((i, p) in presets.withIndex()) {
            val tile = inflater.inflate(R.layout.item_preset, presetRow, false) as MaterialCardView
            tile.findViewById<TextView>(R.id.preset_title).text = p.label
            val hz = channels.firstOrNull { it.first == p.channel }?.second
            tile.findViewById<TextView>(R.id.preset_freq).text =
                if (hz != null) String.format(Locale.US, "%s  %.3f", p.channel, hz / 1e6) else p.channel.ifEmpty { "IQ" }
            val logo = loadLogo(p.channel, p.sid)
            val logoView = tile.findViewById<ImageView>(R.id.preset_logo)
            val initials = tile.findViewById<TextView>(R.id.preset_initials)
            logoView.setImageBitmap(logo)
            logoView.visibility = if (logo != null) View.VISIBLE else View.GONE
            initials.text = p.short.ifEmpty { p.label.take(8) }
            initials.visibility = if (logo == null) View.VISIBLE else View.GONE
            val playing = i == currentIndex
            tile.strokeWidth = dpToPx(if (playing) 2 else 1)
            tile.strokeColor = color(if (playing) R.color.preset_tile_current else R.color.preset_tile_edge)
            tile.setOnClickListener { tunePreset(p) }
            tile.setOnLongClickListener {
                AlertDialog.Builder(this)
                    .setTitle(p.label)
                    .setMessage(R.string.preset_remove_question)
                    .setPositiveButton(R.string.preset_remove) { _, _ ->
                        savePresets(loadPresets().filterNot { it == p }); refreshScreen()
                    }
                    .setNegativeButton(android.R.string.cancel, null)
                    .show()
                true
            }
            presetRow.addView(tile)
        }
    }

    /** The last slide of a service, kept as its "logo" for the favorites and while waiting for a new one. */
    private fun logoFile(ch: String, sid: Int) = File(File(filesDir, "slides"), "${ch.ifEmpty { "IQ" }}_${sid}.img")

    private fun loadLogo(ch: String, sid: Int): Bitmap? {
        val f = logoFile(ch, sid)
        return if (f.exists()) BitmapFactory.decodeFile(f.path) else null
    }

    private fun saveLogo(ch: String, sid: Int, data: ByteArray) {
        runCatching {
            val f = logoFile(ch, sid)
            f.parentFile?.mkdirs()
            f.writeBytes(data)
            logoVersion++
        }
    }

    // ------------------------------------------------------------------ cover art online

    /**
     * The slide, unless a song is on and the slide isn't the song's own: then the cover from
     * online, when that is on and found. The rules are in engine/cover/dabsong.hpp (the native
     * side tracks the song and the slides); blocked pictures are never shown.
     */
    private fun picture(running: Boolean): Bitmap? {
        if (!running || playingSid == 0) { shownBytes = null; return null }
        val st = DabNative.songState()
        val hasSong = st[0] == "1"
        val songArt = slideLive && st[4] == "1"
        val slideOk = slideBytes != null && slide != null && !blocked.isBlocked(slideBytes)
        val want = CoverArtPrefs.online(this) && hasSong && !(slideOk && songArt)
        val cover = if (want) CoverArt.picture(this, st[1], st[2])?.takeIf { !blocked.isBlocked(it) } else null
        if (cover !== coverBytes) {
            coverBytes = cover
            coverBmp = cover?.let { BitmapFactory.decodeByteArray(it, 0, it.size) }
        }
        val (bmp, bytes, what) = when {
            cover != null && coverBmp != null -> Triple(coverBmp, cover, "cover art from online")
            slideOk -> Triple(slide, slideBytes, "the station's slide")
            else -> Triple(null, null, "none")
        }
        val desc = if (hasSong) "$what (${st[1]} / ${st[2]})" else what
        if (desc != shownWhat) { shownWhat = desc; addLog("Picture: $desc") }
        shownBytes = bytes
        return bmp
    }

    private fun blockPicture(): Boolean {
        val b = shownBytes ?: return false
        val m = PopupMenu(this, nowImage)
        m.menu.add(0, 1, 0, R.string.block_picture)
        m.setOnMenuItemClickListener {
            blocked.block(b)
            toast(getString(R.string.blocked_toast))
            refreshScreen()
            true
        }
        m.show()
        return true
    }

    private fun showCoverArtDialog() {
        val pad = dpToPx(20)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(pad, pad / 2, pad, 0) }
        val on = CheckBox(this).apply { setText(R.string.cover_online); isChecked = CoverArtPrefs.online(this@MainActivity) }
        val note = TextView(this).apply { setText(R.string.cover_note); setPadding(0, 0, 0, pad / 2) }
        fun spinnerOf(labels: List<String>, sel: Int) = android.widget.Spinner(this).apply {
            adapter = android.widget.ArrayAdapter(this@MainActivity, android.R.layout.simple_spinner_dropdown_item, labels)
            setSelection(sel)
        }
        val mbs = CoverArtPrefs.SIZES_MB
        val days = CoverArtPrefs.DAYS
        val sizeSpin = spinnerOf(mbs.map { "$it MB" }, mbs.indexOf(CoverArtPrefs.cacheMb(this).toInt()).coerceAtLeast(0))
        val daySpin = spinnerOf(days.map { if (it == 365) "1 year" else "$it days" },
                                days.indexOf(CoverArtPrefs.maxDays(this).toInt()).coerceAtLeast(0))
        val usage = TextView(this)
        fun showUsage() {
            val (bytes, n) = CoverArt.usage(this)
            usage.text = getString(R.string.cover_usage, n, bytes / 1048576.0, blocked.count)
        }
        val clear = android.widget.Button(this).apply {
            setText(R.string.cover_clear)
            setOnClickListener { CoverArt.clear(this@MainActivity); showUsage(); toast(getString(R.string.cover_cleared)) }
        }
        val unblock = android.widget.Button(this).apply {
            setText(R.string.cover_unblock)
            setOnClickListener { blocked.clear(); showUsage(); refreshScreen() }
        }
        fun label(id: Int) = TextView(this).apply { setText(id); setPadding(0, pad / 2, 0, 0) }
        box.addView(on); box.addView(note)
        box.addView(label(R.string.cover_size)); box.addView(sizeSpin)
        box.addView(label(R.string.cover_days)); box.addView(daySpin)
        box.addView(usage); box.addView(clear); box.addView(unblock)
        showUsage()
        AlertDialog.Builder(this).setTitle(R.string.cover_title).setView(android.widget.ScrollView(this).apply { addView(box) })
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val oldMb = CoverArtPrefs.cacheMb(this).toInt()
                val oldDays = CoverArtPrefs.maxDays(this).toInt()
                CoverArtPrefs.setOnline(this, on.isChecked)
                CoverArtPrefs.setCacheMb(this, mbs[sizeSpin.selectedItemPosition])
                CoverArtPrefs.setMaxDays(this, days[daySpin.selectedItemPosition])
                if (oldMb != mbs[sizeSpin.selectedItemPosition] || oldDays != days[daySpin.selectedItemPosition])
                    CoverArt.trimSoon(this)
                refreshScreen()
            }
            .setNegativeButton(android.R.string.cancel, null).show()
    }

    // ------------------------------------------------------------------ the screen

    private fun refreshScreen() {
        val running = source != Source.NONE
        val current = services.firstOrNull { it.sid == playingSid }

        vfdChannel.setTextColor(color(if (sync) R.color.vfd_on else R.color.vfd_ghost))
        pauseButton.setImageResource(if (running && !paused) R.drawable.ic_btn_pause else R.drawable.ic_btn_play)
        pauseButton.contentDescription = getString(if (running && !paused) R.string.pause else R.string.play)

        updateProgramButtons()
        updatePresets()

        // The slideshow (or the last one we kept for this service), or the song's cover from online
        val pic = picture(running)
        nowImage.setImageBitmap(pic)
        nowImage.visibility = if (pic != null) View.VISIBLE else View.GONE

        // Name, "DAB+ · Pop Music", DLS
        stationName.text = when {
            current != null -> current.label.ifEmpty { String.format("%04X", current.sid) }
            ensemble.isNotEmpty() -> ensemble
            running -> sourceName
            else -> getString(R.string.app_name)
        }
        presetStar.visibility = if (current != null) View.VISIBLE else View.INVISIBLE
        programName.text = when {
            current != null -> listOfNotNull(current.kind, ptyName(current.pty)).joinToString(" · ")
            ensemble.isNotEmpty() -> getString(R.string.services_count, ensemble, audioServices().size)
            else -> ""
        }
        programName.visibility = if (programName.text.isEmpty()) View.GONE else View.VISIBLE
        setTextOrHide(songTitle, if (current != null) dls else "")

        val hint = when {
            !running -> getString(R.string.plug_in)
            scanning -> getString(R.string.scanning)
            paused -> getString(R.string.paused)
            !sync -> getString(R.string.no_sync)
            current == null && audioServices().isNotEmpty() -> getString(R.string.choose_service)
            else -> ""
        }
        setTextOrHide(statusHint, hint)
        startButton.visibility = if (running) View.GONE else View.VISIBLE

        updateSignal(running, current)

        debugToggle.setText(if (debugOpen) R.string.hide_debug else R.string.show_debug)
        debugText.visibility = if (debugOpen) View.VISIBLE else View.GONE
        if (debugOpen) debugText.text = log.joinToString("\n")
    }

    private fun setTextOrHide(v: TextView, text: String) {
        v.text = text
        v.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
    }

    private fun updateSignal(running: Boolean, s: Svc?) {
        val recentErrors = SystemClock.elapsedRealtime() - lastErrorAt < 3000
        val dot = when {
            !running || scanning -> R.color.signal_off
            sync && !recentErrors -> R.color.signal_good
            sync -> R.color.signal_holding
            everSynced -> R.color.signal_lost
            else -> R.color.signal_off
        }
        signalDot.setTextColor(color(dot))
        signalLine.text = when {
            !running -> "Radio off"
            scanning -> "Scanning…"
            !sync -> if (everSynced) "Sync lost" else "Searching…"
            else -> {
                val kind = s?.let { "${it.kind} ${it.kbps}k" } ?: "DAB"
                String.format(Locale.US, "%-10s SNR %.0f dB  errors %d", kind, snr, frameErrors + aacErrors + rsUncorrected)
            }
        }
        signalArrow.text = if (detailsOpen) "▴" else "▾"
        signalTable.visibility = if (detailsOpen) View.VISIBLE else View.GONE
        if (detailsOpen) showDetails(signalDetails(running, s))
    }

    private fun signalDetails(running: Boolean, s: Svc?): List<Pair<String, String>> {
        fun f(format: String, vararg args: Any) = String.format(Locale.US, format, *args)
        val rows = mutableListOf<Pair<String, String>>()
        val hz = channels.firstOrNull { it.first == channel }?.second
        rows += "Source" to if (running) sourceName else "off"
        rows += "Channel" to (if (hz != null) f("%s  (%.3f MHz)", channel, hz / 1e6) else "-")
        rows += "Sync" to if (sync) "yes" else "no"
        rows += "SNR" to if (sync) f("%.1f dB", snr) else "-"
        rows += "Ensemble" to if (ensemble.isNotEmpty()) f("%s  (%04X)", ensemble, eid) else "-"
        rows += "Services" to if (services.isNotEmpty()) f("%d audio, %d data", audioServices().size, services.size - audioServices().size) else "-"
        if (s != null) {
            rows += "Service" to f("%s  (SId %04X)", s.label, s.sid)
            rows += "Type" to (ptyName(s.pty) ?: "none")
            rows += "Audio" to f("%s, %d kbit/s", s.kind, s.kbps)
            val mode = DabNative.audioMode
            if (mode.isNotEmpty()) rows += "Decoder" to mode
            if (DabNative.audioRate > 0) rows += "Sample rate" to f("%d Hz", DabNative.audioRate)
            rows += "Sub-channel" to f("%d, protection %s", s.subch, s.protection.ifEmpty { "-" })
            rows += "Frame errors" to f("%d", frameErrors)
            if (s.kind == "DAB+") {
                rows += "AAC errors" to f("%d", aacErrors)
                rows += "RS errors" to f("%d fixed, %d not", rsCorrected, rsUncorrected)
            }
        }
        rows += "Gain" to gainText()
        return rows
    }

    private fun showDetails(rows: List<Pair<String, String>>) {
        if (signalTable.childCount != rows.size) {
            signalTable.removeAllViews()
            for (i in rows.indices) {
                val name = TextView(this)
                name.textSize = 12f
                name.alpha = 0.7f
                name.setPadding(0, 0, dpToPx(16), dpToPx(3))
                val value = TextView(this)
                value.textSize = 12f
                value.setPadding(0, 0, 0, dpToPx(3))
                val row = TableRow(this)
                row.addView(name)
                row.addView(value)
                signalTable.addView(row)
            }
        }
        for ((i, pair) in rows.withIndex()) {
            val row = signalTable.getChildAt(i) as TableRow
            (row.getChildAt(0) as TextView).text = pair.first
            (row.getChildAt(1) as TextView).text = pair.second
        }
    }

    /** DAB programme types (ETSI TS 101 756, table 12: the international table, as RDS outside North America). */
    private fun ptyName(pty: Int): String? = PTY.getOrNull(pty)?.ifEmpty { null }

    // ------------------------------------------------------------------ polling

    // Every 0.7 s: the service list (the FIC keeps arriving) and the screen.
    private val poll = object : Runnable {
        override fun run() {
            if (!scanning && source != Source.NONE) worker.execute {
                val list = DabNative.services().map {
                    val p = it.split('\t')
                    Svc(p[0].toInt(), p[1], p[2], p[3].toInt(), p.getOrNull(4)?.toIntOrNull() ?: 0,
                        p.getOrNull(5)?.toIntOrNull() ?: 0, p.getOrElse(6) { "" }, p.getOrElse(7) { "" })
                }.sortedBy { it.label.lowercase() }
                val ens = DabNative.ensemble().split('\t')
                ui.post { showServices(list, ens[0], ens.getOrNull(1)?.toIntOrNull() ?: 0) }
            } else refreshScreen()
            ui.postDelayed(this, 700)
        }
    }

    private fun showServices(list: List<Svc>, ens: String, id: Int) {
        if (source == Source.NONE) return
        ensemble = ens
        eid = id
        services = list
        if (ens.isNotEmpty() && source == Source.USB && channel.isNotEmpty() && found[channel] != ens) {
            found[channel] = ens; saveFound()
        }
        // A favorite on this channel, waiting for its service
        if (pendingSid != 0) list.firstOrNull { it.sid == pendingSid && it.label.isNotEmpty() }?.let { play(it) }
        // Autoplay (test hook) waits for the labels: the FIC names the services after it lists them.
        if (autoplay && playingSid == 0 && list.isNotEmpty() && list.all { it.label.isNotEmpty() }) {
            (list.firstOrNull { it.kind == "DAB+" } ?: list.firstOrNull { it.kind != "data" })?.let { autoplay = false; play(it) }
        }
        refreshScreen()
    }

    // ------------------------------------------------------------------ engine callbacks (decoder threads)

    override fun onSync(sync: Boolean) {
        ui.post {
            this.sync = sync
            if (sync) everSynced = true
            refreshScreen()
        }
    }
    override fun onSnr(snr: Float) { ui.post { this.snr = snr } }
    override fun onEnsemble(label: String) {}
    override fun onDls(text: String) { ui.post { dls = text; refreshScreen() } }
    override fun onSlide(data: ByteArray) {
        val bmp = BitmapFactory.decodeByteArray(data, 0, data.size) ?: return
        ui.post {
            if (playingSid == 0) return@post
            slide = bmp
            slideBytes = data
            slideLive = true
            saveLogo(channel, playingSid, data)
            refreshScreen()
        }
    }
    override fun onScanFound(channel: String, label: String) {
        ui.post { found[channel] = label; addLog("Found $channel ${label}"); refreshScreen() }
    }
    override fun onEnded() { ui.post { addLog("The source stopped"); sync = false; refreshScreen() } }
    override fun onErrors(frame: Int, aac: Int, rsUncorrected: Boolean, rsCorrected: Int) {
        ui.post {
            frameErrors += frame
            aacErrors += aac
            this.rsCorrected += rsCorrected
            if (rsUncorrected) this.rsUncorrected++
            if (frame > 0 || aac > 0 || rsUncorrected) lastErrorAt = SystemClock.elapsedRealtime()
        }
    }
    override fun onMessage(error: Boolean, text: String) { ui.post { addLog(if (error) "error: $text" else text) } }

    private fun addLog(line: String) {
        val t = String.format(Locale.US, "%tT", System.currentTimeMillis())
        log.addLast("$t  $line")
        android.util.Log.i("OpenDialDAB", line)
        while (log.size > 200) log.removeFirst()
        if (debugOpen) debugText.text = log.joinToString("\n")
    }

    // ------------------------------------------------------------------ helpers

    private fun color(id: Int): Int = ContextCompat.getColor(this, id)
    private fun dpToPx(dp: Int): Int = (dp * resources.displayMetrics.density).roundToInt()
    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_LONG).show()

    companion object {
        const val ACTION_USB_PERMISSION = "io.github.ferrellsl.opendialdab.USB_PERMISSION"
        private const val PREFS = "ui"
        private const val KEY_CHANNEL = "channel"
        private const val KEY_FOUND = "found"
        private const val KEY_PRESETS = "presets"
        private const val KEY_DETAILS_OPEN = "details_open"
        private const val KEY_DEBUG_OPEN = "debug_open"
        private const val KEY_GAIN = "gain_index"
        private const val KEY_AGC = "agc"
        private const val VFD_DIGITS_SP = 40f
        private const val PROGRAM_POPUP_MS = 6000L
        private val PTY = arrayOf(
            "", "News", "Current Affairs", "Information", "Sport", "Education", "Drama", "Culture",
            "Science", "Varied", "Pop Music", "Rock Music", "Easy Listening", "Light Classical",
            "Serious Classical", "Other Music", "Weather", "Finance", "Children's Programs",
            "Social Affairs", "Religion", "Phone In", "Travel", "Leisure", "Jazz Music",
            "Country Music", "National Music", "Oldies Music", "Folk Music", "Documentary")
    }
}
