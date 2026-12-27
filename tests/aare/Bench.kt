// SPDX-License-Identifier: MIT
import aap_protobuf.service.control.message.ServiceDiscoveryResponseOuterClass.ServiceDiscoveryResponse
import aap_protobuf.service.inputsource.message.InputReportOuterClass.InputReport
import aap_protobuf.service.inputsource.message.PointerActionOuterClass.PointerAction.*
import aap_protobuf.service.media.sink.message.AudioStreamTypeOuterClass.AudioStreamType.AUDIO_STREAM_GUIDANCE
import aap_protobuf.service.media.sink.message.VideoCodecResolutionTypeOuterClass.VideoCodecResolutionType.VIDEO_800x480
import aap_protobuf.service.media.sink.message.VideoConfigurationOuterClass.VideoConfiguration
import aap_protobuf.service.media.sink.message.VideoFrameRateTypeOuterClass.VideoFrameRateType.VIDEO_FPS_30
import aap_protobuf.service.mediaplayback.message.MediaPlaybackStatusOuterClass.MediaPlaybackStatus
import aap_protobuf.service.mediaplayback.message.MediaPlaybackStatusOuterClass.MediaPlaybackStatus.State.*
import aap_protobuf.service.sensorsource.message.SensorBatchOuterClass.SensorBatch
import java.io.*
import java.net.UnixDomainSocketAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.Channels
import java.nio.channels.SocketChannel
import java.security.KeyFactory
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.security.spec.PKCS8EncodedKeySpec
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import net.prototux.aare.aap.*
import net.prototux.aare.aap.cert.SelfSignedCertificate
import net.prototux.aare.aap.channels.*
import net.prototux.aare.aap.sim.AnnexB

// Each QEMU bulk transfer has a four-byte length. AARE flushes one frame per transfer.
private class Accessory : Transport {
    private val channel = (System.inheritedChannel() as SocketChannel).apply {
        require((remoteAddress as UnixDomainSocketAddress).path.toString().isEmpty())
    }
    override val name = "lab USB"
    private val incoming = DataInputStream(Channels.newInputStream(channel))
    private val outgoing = DataOutputStream(Channels.newOutputStream(channel))
    override val input = object : InputStream() {
        private var remaining = 0
        override fun read(): Int {
            val byte = ByteArray(1)
            read(byte, 0, 1)
            return byte[0].toInt() and 255
        }
        override fun read(data: ByteArray, off: Int, len: Int): Int {
            if (len == 0) return 0
            if (remaining == 0) remaining = incoming.readInt().also { require(it in 1..16384) }
            val n = minOf(len, remaining)
            incoming.readFully(data, off, n)
            remaining -= n
            return n
        }
    }
    override val output = object : ByteArrayOutputStream() {
        override fun flush() {
            if (count == 0) return
            require(count in 1..16384)
            outgoing.writeInt(count)
            writeTo(outgoing)
            outgoing.flush()
            reset()
        }
    }
    override fun close() = channel.close()
}

private class Phone(private val units: AnnexB.Units, private var index: Int) :
    AapSession.Callbacks, VideoChannel.Listener, InputChannel.Listener, SensorChannel.Listener,
    MicrophoneChannel.Listener {
    private lateinit var channels: List<ServiceChannel>
    private lateinit var video: VideoChannel
    private lateinit var speech: AudioChannel
    private lateinit var mic: MicrophoneChannel
    private lateinit var playback: MediaPlaybackChannel
    val done = CountDownLatch(1)
    var passed = false

    override fun onServiceDiscovery(session: AapSession, response: ServiceDiscoveryResponse): List<ServiceChannel> {
        require(response.channelsCount == 8)
        channels = response.channelsList.map { service ->
            when {
                service.hasInputSourceService() -> InputChannel(service, this).also {
                    check(it.keycodes.sorted() == listOf(85, 87, 88, 65538))
                }
                service.hasSensorSourceService() -> SensorChannel(service, this)
                service.hasMediaPlaybackService() -> MediaPlaybackChannel(service).also {
                    check(it.id == 9)
                    playback = it
                }
                service.hasMediaSourceService() -> MicrophoneChannel(service, this,
                    sendSetup = System.getProperty("lab.identity") == null).also { mic = it }
                service.mediaSinkService.videoConfigsCount > 0 -> VideoChannel(service, this).also { video = it }
                service.hasMediaSinkService() -> AudioChannel(service).also {
                    if (it.streamType == AUDIO_STREAM_GUIDANCE) speech = it
                }
                else -> error("Unexpected service")
            }
        }
        return channels
    }

    override fun onRunning(session: AapSession) {
        check(channels.all { it.opened })
        println("RUNNING")
    }

    override fun onClosed(session: AapSession, reason: String, error: Throwable?) {
        // AARE also reports a null error when its goodbye request times out.
        passed = session.closedDuring == AapSession.State.RUNNING && packets == 24 && keys == 8 && ended &&
            (if (index == 1) error is IOException else error == null && reason == "session ended")
        done.countDown()
    }

    override fun chooseConfiguration(configs: List<VideoConfiguration>, preferred: List<Int>): Int {
        val cfg = configs.single()
        println("CONFIG ${cfg.codecResolution} ${cfg.frameRate} ${cfg.density}")
        check(cfg.codecResolution == VIDEO_800x480 && cfg.frameRate == VIDEO_FPS_30)
        return 0
    }
    override fun onVideoStart(index: Int, config: VideoConfiguration) {
        video.sendCodecConfig(units.config, 0, units.config.size)
    }
    private fun draw() {
        val picture = if (navigating) 4 else index
        val frame = units.frames[picture]
        check(frame.key)
        val bytes = frame.data.copyInto(ByteArray(frame.data.size + 10), 10)
        video.sendFrame(bytes, 10, frame.data.size, System.nanoTime() / 1000, true) {}
        println("PICTURE $picture (${frame.data.size} bytes)")
    }
    override fun onVideoFocus(projected: Boolean) {
        println("FOCUS $projected")
        if (projected) draw()
    }
    override fun onKeyFrameNeeded() { error("Key frame dropped") }
    override fun onSensors(batch: SensorBatch) {
        for (sensor in batch.nightModeDataList) println("NIGHT ${sensor.nightMode}")
    }

    // The guest sends one 1020/1022 byte pair per truncated 63812.5 us interval.
    private var packets = 0
    private var start = 0L
    private val samples = ByteBuffer.allocate(12 * 2042).order(ByteOrder.LITTLE_ENDIAN)
    override fun onMicData(data: ByteArray, offset: Int, length: Int, timestampUs: Long) {
        if (packets == 0) start = timestampUs
        check(length == if (packets % 2 == 0) 1020 else 1022)
        check(timestampUs - start == packets / 2 * 63812L + (packets % 2) * 31875)
        samples.put(data, offset, length)
        if (++packets == 24) {
            mic.closeMic()
            val pcm = samples.flip().asShortBuffer()
            val period = List(32) { pcm[32 + it].toInt() }
            check(period.max() - period.min() >= 4000)
            for (i in 0 until pcm.limit()) {
                if (i % 1024 >= 32) check(pcm[i].toInt() == period[i % 32] + (i / 1024) * 16)
            }
            println("MIC OK")
            index = index or 1
            draw()
        }
    }

    // Previous, play/pause, next from the native media tab, then navigation from Home.
    // Each is one down and one up report.
    private var keys = 0
    private var keyTime = 0L
    private var navigating = false
    private fun onKey(report: InputReport) {
        check(!video.focused && !report.hasTouchEvent() && keys < 8)
        check(report.hasTimestamp() && report.timestamp >= keyTime)
        keyTime = report.timestamp
        val key = report.keyEvent.keysList.single()
        check(key.keycode == intArrayOf(88, 85, 87, 65538)[keys / 2])
        check(key.hasDown() && key.down == (keys % 2 == 0))
        check(!key.longpress && key.metastate == 0)
        keys++
        if (keys == 8) navigating = true
        if (!key.down && keys <= 6) {
            // Each media key release moves the phone to the next playback state.
            val (state, seconds) = listOf(PLAYING to 12, PAUSED to 34, STOPPED to 0)[keys / 2 - 1]
            playback.status(MediaPlaybackStatus.newBuilder().setState(state)
                .setMediaSource("AARE Lab").setPlaybackSeconds(seconds).build())
        }
        println("KEY ${key.keycode} ${key.down}")
    }

    private var pressed = false
    private var ended = false
    override fun onInput(report: InputReport) {
        if (report.hasKeyEvent()) return onKey(report)
        val event = report.touchEvent
        val p = event.pointerDataList.single()
        println("TOUCH ${event.action} ${p.x} ${p.y}")
        check(video.focused)
        if (event.action == ACTION_DOWN) pressed = true
        if (event.action != ACTION_UP) return
        check(pressed)
        pressed = false
        when {
            p.x in 30..244 && p.y in 19..72 -> {
                navigating = false
                video.requestNativeFocus()
            }
            p.x in 30..381 && p.y in 360..447 -> {
                check(speech.ready)
                speech.startPlayback()
                val pcm = ByteArray(16010)
                repeat(8000) { pcm[11 + 2 * it] = if (it % 40 < 20) 16 else -16 }
                check(speech.sendPcm(pcm, 10, 16000, System.nanoTime() / 1000))
                mic.openMic()
            }
            p.x in 262..497 && p.y in 19..72 -> {
                ended = true
                println("UNPLUG")
            }
            p.x in 410..769 && p.y in 360..447 -> {
                ended = true
                video.session.stop()
            }
            else -> error("Unexpected tap")
        }
    }
}

private fun identity(): PhoneIdentity {
    val saved = System.getProperty("lab.identity") ?: return SelfSignedCertificate.generate("lab-phone")
        .let { PhoneIdentity(it.certificate, it.keyPair.private) }
    val certificate = File("$saved.der").inputStream().use {
        CertificateFactory.getInstance("X.509").generateCertificate(it) as X509Certificate
    }
    val key = KeyFactory.getInstance("RSA").generatePrivate(PKCS8EncodedKeySpec(File("$saved.key").readBytes()))
    return PhoneIdentity(certificate, key)
}

fun main(args: Array<String>) {
    if (args[0] == "--identity") {
        val pair = SelfSignedCertificate.generate("lab-phone")
        File("${args[1]}.der").writeBytes(pair.certificate.encoded)
        File("${args[1]}.key").writeBytes(pair.keyPair.private.encoded)
        return
    }
    val pin = args[1]
    require(pin.matches(Regex("[0-9a-f]{64}")))
    val reject = args.getOrNull(3) == "--reject"
    val rejected = args.getOrNull(3) == "--rejected"
    val pins = MemoryPinStore().apply { add("guest", if (reject) "0".repeat(64) else pin) }
    val phone = Phone(AnnexB.accessUnits(File(args[0]).readBytes()), args[2].toInt())
    val session = AapSession(Accessory(), identity(),
        PhoneDescription("AARE", "Lab"), phone,
        options = SessionOptions(sendPings = false, pins = pins, peerKey = "guest"))
    session.start()
    check(phone.done.await(60, TimeUnit.SECONDS))
    // Closing a JVM inherited channel detaches stdout and stderr. Report via exit status.
    if (reject) {
        val refused = session.pinRefusal
        check(refused?.changed == true && refused.fingerprint == pin)
        check(session.closedDuring == AapSession.State.HANDSHAKE)
    } else if (rejected) {
        // The unit refused this phone. Its log gives the reason.
        check(session.pinRefusal == null && session.closedDuring == AapSession.State.HANDSHAKE)
    } else {
        check(phone.passed)
    }
}
