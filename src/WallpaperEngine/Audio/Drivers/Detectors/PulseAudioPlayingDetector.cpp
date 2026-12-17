#include "PulseAudioPlayingDetector.h"
#include "WallpaperEngine/Logging/Log.h"

#include <cstdlib>
#include <unistd.h>

namespace WallpaperEngine::Audio::Drivers::Detectors {
namespace {
    // how long the server gets to accept a new connection
    constexpr std::chrono::milliseconds CONNECT_TIMEOUT { 2000 };
    // how long to wait before trying to reach the server again
    constexpr std::chrono::seconds RECONNECT_INTERVAL { 5 };
    // upper bound of non-blocking server events handled per frame
    constexpr int MAX_EVENTS_PER_FRAME = 64;
} // namespace

void PulseAudioPlayingDetector::sinkInputInfoCallback (
    pa_context* /*ctx*/, const pa_sink_input_info* info, int eol, void* userdata
) {
    if (eol != 0 || info == nullptr || userdata == nullptr) {
	return;
    }

    static_cast<PulseAudioPlayingDetector*> (userdata)->onSinkInputInfo (info);
}

void PulseAudioPlayingDetector::subscribeCallback (
    pa_context* ctx, pa_subscription_event_type_t type, uint32_t idx, void* userdata
) {
    auto* detector = static_cast<PulseAudioPlayingDetector*> (userdata);
    if (detector == nullptr) {
	return;
    }

    const auto facility = static_cast<pa_subscription_event_type_t> (type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK);
    if (facility != PA_SUBSCRIPTION_EVENT_SINK_INPUT) {
	return;
    }

    const auto eventType = static_cast<pa_subscription_event_type_t> (type & PA_SUBSCRIPTION_EVENT_TYPE_MASK);
    if (eventType == PA_SUBSCRIPTION_EVENT_REMOVE) {
	detector->onSinkInputRemoved (idx);
	return;
    }

    // Async non-blocking refresh of the single changed/new sink-input
    if (pa_operation* op = pa_context_get_sink_input_info (ctx, idx, &sinkInputInfoCallback, detector); op != nullptr) {
	pa_operation_unref (op);
    }
}

void PulseAudioPlayingDetector::contextStateCallback (pa_context* ctx, void* userdata) {
    auto* detector = static_cast<PulseAudioPlayingDetector*> (userdata);
    if (detector == nullptr || ctx != detector->m_context) {
	return;
    }

    if (pa_context_get_state (ctx) == PA_CONTEXT_READY) {
	detector->onContextReady ();
    }
}

void PulseAudioPlayingDetector::onContextReady () {
    if (this->m_context == nullptr || this->m_subscribed) {
	return;
    }

    this->m_activeOtherStreams.clear ();
    this->m_subscribed = true;

    pa_context_set_subscribe_callback (this->m_context, &subscribeCallback, this);

    if (pa_operation* subOp = pa_context_subscribe (this->m_context, PA_SUBSCRIPTION_MASK_SINK_INPUT, nullptr, nullptr);
	subOp != nullptr) {
	pa_operation_unref (subOp);
    }

    // Seed initial state asynchronously once upon connect
    if (pa_operation* listOp = pa_context_get_sink_input_info_list (this->m_context, &sinkInputInfoCallback, this);
	listOp != nullptr) {
	pa_operation_unref (listOp);
    }
}

void PulseAudioPlayingDetector::onSinkInputInfo (const pa_sink_input_info* info) {
    if (info == nullptr) {
	return;
    }

    // Ignore corked (paused) streams, muted streams, zero-volume streams, and our own process.
    bool isAudibleOther = false;
    if (info->corked == 0 && info->mute == 0 && pa_cvolume_avg (&info->volume) != PA_VOLUME_MUTED
	&& info->proplist != nullptr) {
	const char* pidStr = pa_proplist_gets (info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
	if (pidStr != nullptr && std::strtol (pidStr, nullptr, 10) != getpid ()) {
	    isAudibleOther = true;
	}
    }

    if (isAudibleOther) {
	this->m_activeOtherStreams.insert (info->index);
    } else {
	this->m_activeOtherStreams.erase (info->index);
    }
}

void PulseAudioPlayingDetector::onSinkInputRemoved (uint32_t index) { this->m_activeOtherStreams.erase (index); }

PulseAudioPlayingDetector::PulseAudioPlayingDetector (
    Application::ApplicationContext& appContext,
    const Render::Drivers::Detectors::FullScreenDetector& fullscreenDetector
) : AudioPlayingDetector (appContext, fullscreenDetector) {
    this->m_mainloop = pa_mainloop_new ();
    if (this->m_mainloop == nullptr) {
	sLog.error ("Failed to allocate PulseAudio mainloop for audio detection");
	return;
    }
    this->m_mainloopApi = pa_mainloop_get_api (this->m_mainloop);

    this->connect ();
}

PulseAudioPlayingDetector::~PulseAudioPlayingDetector () {
    this->disconnect ();

    if (this->m_mainloop != nullptr) {
	pa_mainloop_free (this->m_mainloop);
	this->m_mainloop = nullptr;
    }
}

bool PulseAudioPlayingDetector::isConnected () const {
    return this->m_context != nullptr && pa_context_get_state (this->m_context) == PA_CONTEXT_READY;
}

void PulseAudioPlayingDetector::connect () {
    if (this->m_mainloopApi == nullptr) {
	return;
    }

    const auto now = std::chrono::steady_clock::now ();

    this->m_connectStarted = now;
    this->m_nextConnectAttempt = now + RECONNECT_INTERVAL;
    this->m_subscribed = false;
    this->m_activeOtherStreams.clear ();
    this->m_context = pa_context_new (this->m_mainloopApi, "wallpaperengine");

    if (this->m_context == nullptr) {
	this->connectionFailed ();
	return;
    }

    pa_context_set_state_callback (this->m_context, &contextStateCallback, this);

    if (pa_context_connect (this->m_context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
	this->connectionFailed ();
    }
}

void PulseAudioPlayingDetector::disconnect () {
    this->m_activeOtherStreams.clear ();
    this->m_subscribed = false;

    if (this->m_context == nullptr) {
	return;
    }

    pa_context_set_state_callback (this->m_context, nullptr, nullptr);
    pa_context_set_subscribe_callback (this->m_context, nullptr, nullptr);
    pa_context_disconnect (this->m_context);
    pa_context_unref (this->m_context);
    this->m_context = nullptr;
}

void PulseAudioPlayingDetector::connectionFailed () {
    if (!this->m_unreachable) {
	sLog.error ("Cannot reach the PulseAudio server, detection of playing audio paused until it's back");
    }

    this->m_unreachable = true;
    this->disconnect ();
}

void PulseAudioPlayingDetector::update () {
    if (!this->getApplicationContext ().settings.audio.automute) {
	this->setIsPlaying (false);
	return;
    }

    if (this->m_mainloop != nullptr) {
	// Drain all pending non-blocking subscription/info events without stalling the render loop.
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
	} else {
	    if (this->m_unreachable) {
		sLog.out ("Reconnected to the PulseAudio server, detection of playing audio resumed");
		this->m_unreachable = false;
	    }
	    if (!this->m_subscribed) {
		this->onContextReady ();
	    }
	}
    }

    // Compute final state locally and publish via a single atomic store (no per-frame false blip).
    const bool mutedByOtherAudio
	= this->getFullscreenDetector ().anythingFullscreen () || !this->m_activeOtherStreams.empty ();
    this->setIsPlaying (mutedByOtherAudio);
}
} // namespace WallpaperEngine::Audio::Drivers::Detectors
