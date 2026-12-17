#pragma once

#include "AudioPlayingDetector.h"
#include <chrono>
#include <cstdint>
#include <pulse/pulseaudio.h>
#include <set>

namespace WallpaperEngine::Audio::Drivers::Detectors {
class PulseAudioPlayingDetector final : public AudioPlayingDetector {
public:
    explicit PulseAudioPlayingDetector (
	Application::ApplicationContext& appContext, const Render::Drivers::Detectors::FullScreenDetector&
    );
    ~PulseAudioPlayingDetector () override;

    void update () override;

    /**
     * @return If there's a ready connection to the PulseAudio server
     */
    [[nodiscard]] bool isConnected () const;

private:
    void connect ();
    void disconnect ();
    void connectionFailed ();
    void onContextReady ();
    void onSinkInputInfo (const pa_sink_input_info* info);
    void onSinkInputRemoved (uint32_t index);

    static void contextStateCallback (pa_context* ctx, void* userdata);
    static void subscribeCallback (pa_context* ctx, pa_subscription_event_type_t type, uint32_t idx, void* userdata);
    static void sinkInputInfoCallback (pa_context* ctx, const pa_sink_input_info* info, int eol, void* userdata);

    pa_mainloop* m_mainloop = nullptr;
    pa_mainloop_api* m_mainloopApi = nullptr;
    pa_context* m_context = nullptr;
    /** Active audible sink-input indices belonging to other processes */
    std::set<uint32_t> m_activeOtherStreams {};
    /** When the current connection attempt started */
    std::chrono::steady_clock::time_point m_connectStarted {};
    /** No new connection is attempted before this point, so a missing server isn't retried every frame */
    std::chrono::steady_clock::time_point m_nextConnectAttempt {};
    /** If the server couldn't be reached, so the failure is only logged once */
    bool m_unreachable = false;
    /** Whether PA_SUBSCRIPTION_MASK_SINK_INPUT has been set up for the current context */
    bool m_subscribed = false;
};
} // namespace WallpaperEngine::Audio::Drivers::Detectors
