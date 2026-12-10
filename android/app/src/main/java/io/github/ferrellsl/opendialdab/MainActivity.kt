package io.github.ferrellsl.opendialdab

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.BitmapFactory
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.view.View
import android.view.WindowManager
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.ImageView
import android.widget.ListView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import org.xmlpull.v1.XmlPullParser
import java.io.File
import java.util.concurrent.Executors

/**
 * The first OpenDial-DAB screen: pick a source (USB RTL-SDR or an IQ recording), tune or scan
 * Band III, pick a service, and see its DLS text and slideshow. One screen, no service yet:
 * audio stops when the app is closed.
 */
class MainActivity : AppCompatActivity(), DabNative.Listener {

    private val ui = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()   // every native control call runs here

    private lateinit var status: TextView
    private lateinit var channel: Spinner
    private lateinit var btnScan: Button
    private lateinit var gain: SeekBar
    private lateinit var gainText: TextView
    private lateinit var agc: CheckBox
    private lateinit var servicesView: ListView
    private lateinit var nowPlaying: TextView
    private lateinit var dls: TextView
    private lateinit var slide: ImageView

    private val channels = mutableListOf<Pair<String, Int>>()   // name, Hz
    private val found = LinkedHashMap<String, String>()          // channel -> ensemble label (scan)
    private lateinit var channelAdapter: ArrayAdapter<String>

    private data class Svc(val sid: Int, val label: String, val kind: String, val kbps: Int)
    private var services = listOf<Svc>()
    private lateinit var serviceAdapter: ArrayAdapter<String>

    private var sourceName = ""
    private var live = false                // a dongle (tune / scan / gain make sense)
    private var usbConnection: UsbDeviceConnection? = null
    private var gainSteps = IntArray(0)
    @Volatile private var scanning = false
    private var sync = false
    private var snr = 0f
    private var ensemble = ""
    private var playingSid = 0
    private var autoplay = false

    // ---- lifecycle ----

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        // Android 15+ draws edge to edge: keep the content clear of the status and navigation bars.
        val root = findViewById<View>(R.id.root)
        val pad = (12 * resources.displayMetrics.density).toInt()
        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val b = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.setPadding(b.left + pad, b.top + pad, b.right + pad, b.bottom + pad)
            WindowInsetsCompat.CONSUMED
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        status = findViewById(R.id.status)
        channel = findViewById(R.id.channel)
        btnScan = findViewById(R.id.btnScan)
        gain = findViewById(R.id.gain)
        gainText = findViewById(R.id.gainText)
        agc = findViewById(R.id.agc)
        servicesView = findViewById(R.id.services)
        nowPlaying = findViewById(R.id.nowPlaying)
        dls = findViewById(R.id.dls)
        slide = findViewById(R.id.slide)

        DabNative.listener = this

        for (line in DabNative.channels()) {
            val p = line.split('\t')
            channels += p[0] to p[1].toInt()
        }
        channelAdapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, mutableListOf())
        channel.adapter = channelAdapter
        refreshChannels()
        channel.setSelection(channels.indexOfFirst { it.first == "12B" }.coerceAtLeast(0))

        // Dark text on the teal highlight of the service that plays.
        serviceAdapter = object : ArrayAdapter<String>(this, R.layout.item_service, mutableListOf()) {
            override fun getView(position: Int, convertView: View?, parent: android.view.ViewGroup): View {
                val v = super.getView(position, convertView, parent) as TextView
                val on = services.getOrNull(position)?.sid == playingSid && playingSid != 0
                v.setTextColor(ContextCompat.getColor(context, if (on) R.color.bg else R.color.text))
                return v
            }
        }
        servicesView.adapter = serviceAdapter
        servicesView.onItemClickListener = AdapterView.OnItemClickListener { _, _, pos, _ ->
            services.getOrNull(pos)?.let { play(it) }
        }

        findViewById<Button>(R.id.btnUsb).setOnClickListener { connectUsb() }
        findViewById<Button>(R.id.btnFile).setOnClickListener { pickFile.launch(arrayOf("*/*")) }
        findViewById<Button>(R.id.btnTune).setOnClickListener { tuneSelected() }
        btnScan.setOnClickListener { if (scanning) DabNative.stopScan() else scan() }

        gain.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar, p: Int, fromUser: Boolean) { if (fromUser) applyGain() }
            override fun onStartTrackingTouch(sb: SeekBar) {}
            override fun onStopTrackingTouch(sb: SeekBar) {}
        })
        agc.setOnCheckedChangeListener { _, _ -> applyGain() }

        ContextCompat.registerReceiver(this, usbPermission, IntentFilter(ACTION_USB_PERMISSION),
            ContextCompat.RECEIVER_NOT_EXPORTED)

        showSourceControls()
        ui.post(poll)
        handleIntent(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIntent(intent)
    }

    override fun onDestroy() {
        ui.removeCallbacksAndMessages(null)
        unregisterReceiver(usbPermission)
        DabNative.listener = null
        closeSource()
        worker.shutdown()
        super.onDestroy()
    }

    private fun handleIntent(intent: Intent) {
        if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) { connectUsb(); return }
        // For testing: adb shell am start -n <pkg>/.MainActivity --es iqfile <path> --ez autoplay true
        // (the path must be readable by the app, e.g. its private files folder).
        intent.getStringExtra("iqfile")?.let { path ->
            autoplay = intent.getBooleanExtra("autoplay", false)
            val f = File(path)
            val pfd = runCatching { ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY) }.getOrNull()
            if (pfd == null) toast("Cannot open $path") else openRecording(pfd, f.name)
        }
    }

    // ---- sources ----

    private fun closeSource() {
        DabNative.muted = true
        DabNative.stopScan()
        worker.execute {
            DabNative.close()
            DabNative.stopAudio()
        }
        usbConnection?.close()
        usbConnection = null
        live = false
        sync = false
        ensemble = ""
        services = emptyList()
        playingSid = 0
        serviceAdapter.clear()
        nowPlaying.text = ""
        dls.text = ""
        slide.setImageDrawable(null)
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
        worker.execute {
            DabNative.muted = false
            val err = DabNative.openFile(fd, name, s8)
            ui.post {
                if (err.isNotEmpty()) toast(err)
                gainSteps = IntArray(0)
                showSourceControls()
            }
        }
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

    private fun connectUsb() {
        val um = getSystemService(Context.USB_SERVICE) as UsbManager
        val dev = um.deviceList.values.firstOrNull { isRtlSdr(it) }
        if (dev == null) { toast("No RTL-SDR found. Plug it in (USB OTG) and try again."); return }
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
        val fd = conn.fileDescriptor
        worker.execute {
            DabNative.muted = false
            val err = DabNative.openUsb(fd)
            val steps = if (err.isEmpty()) DabNative.gainSteps() else IntArray(0)
            ui.post {
                if (err.isNotEmpty()) { toast(err); usbConnection?.close(); usbConnection = null; return@post }
                live = true
                gainSteps = steps
                gain.max = (steps.size - 1).coerceAtLeast(0)
                // Start around 2/3 of the range: about 30 dB on an R820T, a sane start for Band III.
                gain.progress = steps.size * 2 / 3
                agc.isChecked = false
                showSourceControls()
                applyGain()
                tuneSelected()
            }
        }
    }

    private fun showSourceControls() {
        val vis = if (live) View.VISIBLE else View.GONE
        findViewById<View>(R.id.tuneRow).visibility = vis
        findViewById<View>(R.id.gainRow).visibility = if (live && gainSteps.isNotEmpty()) View.VISIBLE else View.GONE
        updateStatus()
    }

    private fun applyGain() {
        if (gainSteps.isEmpty()) return
        val tenths = gainSteps[gain.progress.coerceIn(0, gainSteps.size - 1)]
        val auto = agc.isChecked
        gain.isEnabled = !auto
        gainText.text = if (auto) "Gain: auto" else "Gain: %.1f dB".format(tenths / 10f)
        worker.execute { DabNative.setGain(tenths, auto) }
    }

    // ---- tuning ----

    private fun selectedChannel(): String = channels[channel.selectedItemPosition.coerceAtLeast(0)].first

    private fun refreshChannels() {
        val sel = channel.selectedItemPosition
        channelAdapter.clear()
        channelAdapter.addAll(channels.map { (name, hz) ->
            val f = "%s  %.3f MHz".format(name, hz / 1e6)
            found[name]?.let { "$f  -  ${it.ifEmpty { "(ensemble)" }}" } ?: f
        })
        if (sel >= 0) channel.setSelection(sel)
    }

    private fun tuneSelected() {
        if (!live || scanning) return
        val ch = selectedChannel()
        resetPlaying()
        worker.execute { DabNative.tune(ch) }
    }

    private fun resetPlaying() {
        sync = false
        ensemble = ""
        services = emptyList()
        playingSid = 0
        serviceAdapter.clear()
        nowPlaying.text = ""
        dls.text = ""
        slide.setImageDrawable(null)
        DabNative.stopAudio()
        updateStatus()
    }

    private fun scan() {
        if (!live) return
        scanning = true
        found.clear()
        refreshChannels()
        resetPlaying()
        btnScan.setText(R.string.stop_scan)
        worker.execute {
            DabNative.scan(1500)
            ui.post {
                scanning = false
                btnScan.setText(R.string.scan)
                refreshChannels()
                val first = found.keys.firstOrNull()
                if (first != null) {
                    channel.setSelection(channels.indexOfFirst { it.first == first })
                    toast("Found ${found.size} ensemble(s)")
                    tuneSelected()
                } else {
                    toast("No ensembles found")
                    updateStatus()
                }
            }
        }
    }

    private fun play(s: Svc) {
        playingSid = s.sid
        serviceAdapter.notifyDataSetChanged()
        nowPlaying.text = s.label
        dls.text = ""
        slide.setImageDrawable(null)
        DabNative.stopAudio()
        worker.execute {
            val ok = DabNative.play(s.sid)
            if (!ok) ui.post { toast("Cannot play ${s.label}") }
        }
    }

    // Every 0.7 s: the service list and the status line.
    private val poll = object : Runnable {
        override fun run() {
            if (!scanning) worker.execute {
                val list = DabNative.services().map {
                    val p = it.split('\t')
                    Svc(p[0].toInt(), p[1], p[2], p[3].toInt())
                }.sortedBy { it.label.lowercase() }
                val ens = DabNative.ensemble()
                ui.post { showServices(list, ens) }
            }
            ui.postDelayed(this, 700)
        }
    }

    private fun showServices(list: List<Svc>, ens: String) {
        ensemble = ens
        if (list != services) {
            services = list
            serviceAdapter.clear()
            serviceAdapter.addAll(list.map { s ->
                if (s.kind == "data") "${s.label}  (data)" else "${s.label}   ${s.kind} ${s.kbps} kbps"
            })
            val i = list.indexOfFirst { it.sid == playingSid }
            if (i >= 0) {
                servicesView.setItemChecked(i, true)
                nowPlaying.text = list[i].label   // labels can come in after the service was picked
            }
            // Autoplay waits for the labels: the FIC names the services after it lists them.
            if (autoplay && playingSid == 0 && list.isNotEmpty() && list.all { it.label.isNotEmpty() }) {
                list.firstOrNull { it.kind != "data" }?.let { autoplay = false; play(it); servicesView.setItemChecked(list.indexOf(it), true) }
            }
        }
        updateStatus()
    }

    private fun updateStatus() {
        if (sourceName.isEmpty()) { status.setText(R.string.no_source); return }
        val b = StringBuilder(sourceName)
        if (scanning) b.append("  |  scanning Band III...")
        else {
            b.append(if (sync) "  |  sync  |  SNR %.0f dB".format(snr) else "  |  no sync")
            if (ensemble.isNotEmpty()) b.append("  |  ").append(ensemble)
        }
        status.text = b
    }

    // ---- engine callbacks (decoder threads) ----

    override fun onSync(sync: Boolean) { ui.post { this.sync = sync; updateStatus() } }
    override fun onSnr(snr: Float) { ui.post { this.snr = snr } }
    override fun onEnsemble(label: String) {}
    override fun onDls(text: String) { ui.post { dls.text = text } }
    override fun onSlide(data: ByteArray) {
        val bmp = BitmapFactory.decodeByteArray(data, 0, data.size) ?: return
        ui.post { slide.setImageBitmap(bmp) }
    }
    override fun onScanFound(channel: String, label: String) {
        ui.post { found[channel] = label; refreshChannels() }
    }
    override fun onEnded() { ui.post { toast("The source stopped"); sync = false; updateStatus() } }

    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_LONG).show()

    companion object {
        const val ACTION_USB_PERMISSION = "io.github.ferrellsl.opendialdab.USB_PERMISSION"
    }
}
