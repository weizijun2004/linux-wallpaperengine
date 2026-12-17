#include "PulseAudioPlaybackRecorder.h"
#include "WallpaperEngine/Logging/Log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <glm/common.hpp>
#include <iterator>

namespace {
constexpr std::chrono::milliseconds CONNECT_TIMEOUT { 2000 };
constexpr std::chrono::seconds RECONNECT_INTERVAL { 5 };
constexpr int MAX_EVENTS_PER_FRAME = 32;

float movetowards (float current, float target, float maxDelta) {
    if (std::fabs (target - current) <= maxDelta) {
	return target;
    }

    return current + glm::sign (target - current) * maxDelta;
}
} // namespace

namespace WallpaperEngine::Audio::Drivers::Recorders {
void pa_stream_notify_cb (pa_stream* stream, void* /*userdata*/) {
    switch (pa_stream_get_state (stream)) {
	case PA_STREAM_FAILED:
	    sLog.error ("Cannot open stream for capture. Audio processing is disabled");
	    break;
	case PA_STREAM_READY:
	    sLog.debug ("Capture stream ready");
	    break;
	default:
	    break;
    }
}

void pa_stream_read_cb (pa_stream* stream, const size_t /*nbytes*/, void* userdata) {
    auto* recorder = static_cast<PulseAudioPlaybackRecorder::PulseAudioData*> (userdata);

    // Careful when to pa_stream_peek() and pa_stream_drop()!
    // c.f. https://www.freedesktop.org/software/pulseaudio/doxygen/stream_8h.html#ac2838c449cde56e169224d7fe3d00824
    const uint8_t* data = nullptr;
    size_t currentSize = 0;
    if (pa_stream_peek (stream, reinterpret_cast<const void**> (&data), &currentSize) != 0) {
	sLog.error ("Failed to peek at stream data...");
	return;
    }

    if (data == nullptr && currentSize == 0) {
	// No data in the buffer, ignore.
	return;
    }

    if (data == nullptr && currentSize > 0) {
	// Hole in the buffer: drop exactly once and return.
	if (pa_stream_drop (stream) != 0) {
	    sLog.error ("Failed to drop a hole while capturing!");
	}
	return;
    }

    if (currentSize > 0 && data != nullptr) {
	const size_t dataToCopy = std::min (currentSize, WAVE_BUFFER_SIZE - recorder->currentWritePointer);
	const size_t end = recorder->currentWritePointer + dataToCopy;

	if (end == WAVE_BUFFER_SIZE) {
	    const size_t remainingAfterFirst = currentSize - dataToCopy;
	    if (const size_t numberOfFullBuffers = remainingAfterFirst / WAVE_BUFFER_SIZE; numberOfFullBuffers > 0) {
		// Multiple full buffers arrived: keep the newest complete frame plus any trailing remainder.
		const size_t startOfLastBuffer = std::max (
		    dataToCopy + (numberOfFullBuffers - 1) * WAVE_BUFFER_SIZE, currentSize - WAVE_BUFFER_SIZE
		);
		std::memcpy (recorder->audioBuffer, &data[startOfLastBuffer], WAVE_BUFFER_SIZE * sizeof (uint8_t));
		recorder->currentWritePointer = currentSize - startOfLastBuffer - WAVE_BUFFER_SIZE;
		if (recorder->currentWritePointer > 0) {
		    std::memcpy (
			recorder->audioBufferTmp, &data[startOfLastBuffer + WAVE_BUFFER_SIZE],
			recorder->currentWritePointer * sizeof (uint8_t)
		    );
		}
	    } else {
		// Fill the current frame, swap buffers, and preserve any trailing bytes (< WAVE_BUFFER_SIZE).
		std::memcpy (&recorder->audioBufferTmp[recorder->currentWritePointer], data, dataToCopy * sizeof (uint8_t));
		std::swap (recorder->audioBuffer, recorder->audioBufferTmp);

		recorder->currentWritePointer = remainingAfterFirst;
		if (remainingAfterFirst > 0) {
		    std::memcpy (recorder->audioBufferTmp, &data[dataToCopy], remainingAfterFirst * sizeof (uint8_t));
		}
	    }

	    recorder->fullFrameReady = true;
	} else {
	    std::memcpy (&recorder->audioBufferTmp[recorder->currentWritePointer], data, dataToCopy * sizeof (uint8_t));
	    recorder->currentWritePointer += dataToCopy;
	}
    }

    if (pa_stream_drop (stream) != 0) {
	sLog.error ("Failed to drop data after peeking");
    }
}

void pa_server_info_cb (pa_context* ctx, const pa_server_info* info, void* userdata) {
    if (info == nullptr || info->default_sink_name == nullptr || info->default_sink_name[0] == '\0') {
	return;
    }

    auto* recorder = static_cast<PulseAudioPlaybackRecorder::PulseAudioData*> (userdata);

    pa_sample_spec spec {};
    spec.format = PA_SAMPLE_U8;
    spec.rate = 44100;
    spec.channels = 1;

    std::string monitor_name (info->default_sink_name);
    monitor_name += ".monitor";

    // Keep a healthy stream that already records the default sink's monitor.
    if (recorder->captureStream != nullptr) {
	const pa_stream_state_t state = pa_stream_get_state (recorder->captureStream);
	const char* device = state == PA_STREAM_READY ? pa_stream_get_device_name (recorder->captureStream) : nullptr;
	const bool current = state == PA_STREAM_READY
	    ? (device != nullptr && monitor_name == device)
	    : (state == PA_STREAM_CREATING && recorder->monitorName == monitor_name);
	if (current) {
	    return;
	}
    }

    if (recorder->captureStream != nullptr) {
	pa_stream_set_state_callback (recorder->captureStream, nullptr, nullptr);
	pa_stream_set_read_callback (recorder->captureStream, nullptr, nullptr);
	pa_stream_disconnect (recorder->captureStream);
	pa_stream_unref (recorder->captureStream);
	recorder->captureStream = nullptr;
    }
    recorder->monitorName = monitor_name;

    recorder->captureStream = pa_stream_new (ctx, "output monitor", &spec, nullptr);
    if (recorder->captureStream == nullptr) {
	sLog.error ("Failed to create PulseAudio capture stream");
	return;
    }

    pa_stream_set_state_callback (recorder->captureStream, &pa_stream_notify_cb, userdata);
    pa_stream_set_read_callback (recorder->captureStream, &pa_stream_read_cb, userdata);

    // 10 ms capture fragments, 750 ms max buffer (divide by 1000 ms/s)
    pa_buffer_attr attr {};
    const uint32_t bytesPerSec = static_cast<uint32_t> (pa_bytes_per_second (&spec));
    attr.fragsize = std::max<uint32_t> (1u, bytesPerSec * 10u / 1000u);
    attr.maxlength = attr.fragsize + bytesPerSec * 750u / 1000u;
    attr.minreq = static_cast<uint32_t> (-1);
    attr.prebuf = static_cast<uint32_t> (-1);
    attr.tlength = static_cast<uint32_t> (-1);

    if (pa_stream_connect_record (recorder->captureStream, monitor_name.c_str (), &attr, PA_STREAM_ADJUST_LATENCY)
	!= 0) {
	sLog.error ("Failed to connect to input for recording");
    }
}

void pa_context_subscribe_cb (pa_context* ctx, pa_subscription_event_type_t /*t*/, uint32_t /*idx*/, void* userdata) {
    // Re-check default sink on server/sink/source changes (e.g. speakers <-> headphones switch)
    if (pa_operation* o = pa_context_get_server_info (ctx, &pa_server_info_cb, userdata); o != nullptr) {
	pa_operation_unref (o);
    }
}

void pa_context_notify_cb (pa_context* ctx, void* userdata) {
    switch (pa_context_get_state (ctx)) {
	case PA_CONTEXT_READY:
	    {
		pa_context_set_subscribe_callback (ctx, pa_context_subscribe_cb, userdata);
		// Include PA_SUBSCRIPTION_MASK_SERVER so default sink switches immediately rebind the monitor stream.
		const auto mask = static_cast<pa_subscription_mask_t> (
		    PA_SUBSCRIPTION_MASK_SERVER | PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE
		);
		if (pa_operation* o = pa_context_subscribe (ctx, mask, nullptr, nullptr); o != nullptr) {
		    pa_operation_unref (o);
		}

		if (pa_operation* o2 = pa_context_get_server_info (ctx, &pa_server_info_cb, userdata); o2 != nullptr) {
		    pa_operation_unref (o2);
		}
		break;
	    }
	case PA_CONTEXT_FAILED:
	    sLog.error ("PulseAudio recorder context failed; will retry automatically");
	    break;
	default:
	    break;
    }
}

PulseAudioPlaybackRecorder::PulseAudioPlaybackRecorder () :
    m_captureData (
	{ .kisscfg = kiss_fftr_alloc (WAVE_BUFFER_SIZE, 0, nullptr, nullptr),
	  .audioBuffer = new uint8_t[WAVE_BUFFER_SIZE] (),
	  .audioBufferTmp = new uint8_t[WAVE_BUFFER_SIZE] () }
    ) {
    this->m_mainloop = pa_mainloop_new ();
    if (this->m_mainloop == nullptr) {
	sLog.error ("Failed to allocate PulseAudio mainloop for audio processing");
	return;
    }
    this->m_mainloopApi = pa_mainloop_get_api (this->m_mainloop);
    this->connect ();
}

PulseAudioPlaybackRecorder::~PulseAudioPlaybackRecorder () {
    this->disconnect ();

    delete[] this->m_captureData.audioBufferTmp;
    delete[] this->m_captureData.audioBuffer;
    free (this->m_captureData.kisscfg);

    if (this->m_mainloop != nullptr) {
	pa_mainloop_free (this->m_mainloop);
	this->m_mainloop = nullptr;
    }
}

bool PulseAudioPlaybackRecorder::isConnected () const {
    return this->m_context != nullptr && pa_context_get_state (this->m_context) == PA_CONTEXT_READY;
}

void PulseAudioPlaybackRecorder::connect () {
    if (this->m_mainloopApi == nullptr) {
	return;
    }

    const auto now = std::chrono::steady_clock::now ();
    this->m_connectStarted = now;
    this->m_nextConnectAttempt = now + RECONNECT_INTERVAL;

    this->m_context = pa_context_new (this->m_mainloopApi, "wallpaperengine-audioprocessing");
    if (this->m_context == nullptr) {
	this->connectionFailed ();
	return;
    }

    pa_context_set_state_callback (this->m_context, &pa_context_notify_cb, &this->m_captureData);

    // Non-blocking connect: update() drives handshake & auto-reconnect without ever hanging startup.
    if (pa_context_connect (this->m_context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
	this->connectionFailed ();
    }
}

void PulseAudioPlaybackRecorder::disconnect () {
    if (this->m_captureData.captureStream != nullptr) {
	pa_stream_set_state_callback (this->m_captureData.captureStream, nullptr, nullptr);
	pa_stream_set_read_callback (this->m_captureData.captureStream, nullptr, nullptr);
	pa_stream_disconnect (this->m_captureData.captureStream);
	pa_stream_unref (this->m_captureData.captureStream);
	this->m_captureData.captureStream = nullptr;
    }
    this->m_captureData.monitorName.clear ();
    this->m_captureData.currentWritePointer = 0;
    this->m_captureData.fullFrameReady = false;

    if (this->m_context != nullptr) {
	pa_context_set_state_callback (this->m_context, nullptr, nullptr);
	pa_context_set_subscribe_callback (this->m_context, nullptr, nullptr);
	pa_context_disconnect (this->m_context);
	pa_context_unref (this->m_context);
	this->m_context = nullptr;
    }
}

void PulseAudioPlaybackRecorder::connectionFailed () {
    if (!this->m_unreachable) {
	sLog.error ("Cannot reach PulseAudio server for audio processing; retrying in background");
    }
    this->m_unreachable = true;
    this->disconnect ();
}

void PulseAudioPlaybackRecorder::update () {
    if (this->m_mainloop != nullptr) {
	// Drain all queued capture/context events per frame to prevent latency backlog.
	for (int event = 0; event < MAX_EVENTS_PER_FRAME && pa_mainloop_iterate (this->m_mainloop, 0, nullptr) > 0;
	     event++) { }

	if (!this->isConnected ()) {
	    if (this->m_context == nullptr) {
		if (std::chrono::steady_clock::now () >= this->m_nextConnectAttempt) {
		    this->connect ();
		}
	    } else {
		const bool connecting = PA_CONTEXT_IS_GOOD (pa_context_get_state (this->m_context));
		if (!connecting || std::chrono::steady_clock::now () - this->m_connectStarted >= CONNECT_TIMEOUT) {
		    this->connectionFailed ();
		}
	    }
	} else if (this->m_unreachable) {
	    sLog.out ("Reconnected to PulseAudio server; audio processing resumed");
	    this->m_unreachable = false;
	}
    }

    // interpolate current values to the destination
    for (int i = 0; i < 64; i++) {
	this->audio64[i] = movetowards (this->audio64[i], this->m_FFTdestination64[i], 0.3f);
	if (i >= 32) {
	    continue;
	}
	this->audio32[i] = movetowards (this->audio32[i], this->m_FFTdestination32[i], 0.3f);
	if (i >= 16) {
	    continue;
	}
	this->audio16[i] = movetowards (this->audio16[i], this->m_FFTdestination16[i], 0.3f);
    }

    if (!this->m_captureData.fullFrameReady) {
	return;
    }

    this->m_captureData.fullFrameReady = false;

    // convert audio data to deltas so the fft library can properly handle it
    for (int i = 0; i < WAVE_BUFFER_SIZE; i++) {
	this->m_audioFFTbuffer[i] = (this->m_captureData.audioBuffer[i] - 128) / 128.0f;
    }

    // perform full fft pass
    kiss_fftr (this->m_captureData.kisscfg, this->m_audioFFTbuffer, this->m_FFTinfo);

    std::fill (std::begin (this->m_FFTdestination32), std::end (this->m_FFTdestination32), 0.0f);
    std::fill (std::begin (this->m_FFTdestination16), std::end (this->m_FFTdestination16), 0.0f);

    // Reduce FFT bins into 64 / 32 / 16 bands with proper per-resolution weighting and non-negative clamp.
    for (int band = 0; band < 64; band++) {
	const int index = band * 2;
	const float re = this->m_FFTinfo[index].r;
	const float im = this->m_FFTinfo[index].i;
	const float magSq = re * re + im * im;
	const float logMag = (magSq > 0.0f) ? std::max (0.0f, 0.35f * std::log10 (magSq)) : 0.0f;

	const float w64 = static_cast<float> (2.0 - std::exp ((1.0 - band / 63.0) - 0.5));
	const float w32 = static_cast<float> (2.0 - std::exp ((1.0 - (band >> 1) / 31.0) - 0.5));
	const float w16 = static_cast<float> (2.0 - std::exp ((1.0 - (band >> 2) / 15.0) - 0.5));

	this->m_FFTdestination64[band] = std::min (1.0f, logMag * w64);
	this->m_FFTdestination32[band >> 1]
	    = std::max (this->m_FFTdestination32[band >> 1], std::min (1.0f, logMag * w32));
	this->m_FFTdestination16[band >> 2]
	    = std::max (this->m_FFTdestination16[band >> 2], std::min (1.0f, logMag * w16));
    }
}

} // namespace WallpaperEngine::Audio::Drivers::Recorders