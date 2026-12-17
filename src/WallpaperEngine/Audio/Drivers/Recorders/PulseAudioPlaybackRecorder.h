#pragma once

#include "PlaybackRecorder.h"
#include "kiss_fftr.h"
#include <chrono>
#include <pulse/pulseaudio.h>
#include <string>

#define WAVE_BUFFER_SIZE 1024

namespace WallpaperEngine::Audio::Drivers::Recorders {
class PlaybackRecorder;

class PulseAudioPlaybackRecorder final : public PlaybackRecorder {
public:
    /**
     * Struct that contains all the required data for the PulseAudio callbacks
     */
    struct PulseAudioData {
	kiss_fftr_cfg kisscfg = nullptr;
	uint8_t* audioBuffer = nullptr;
	uint8_t* audioBufferTmp = nullptr;
	size_t currentWritePointer = 0;
	bool fullFrameReady = false;
	pa_stream* captureStream = nullptr;
	std::string monitorName {};
    };

    PulseAudioPlaybackRecorder ();
    ~PulseAudioPlaybackRecorder () override;

    void update () override;

private:
    void connect ();
    void disconnect ();
    void connectionFailed ();
    [[nodiscard]] bool isConnected () const;

    pa_mainloop* m_mainloop = nullptr;
    pa_mainloop_api* m_mainloopApi = nullptr;
    pa_context* m_context = nullptr;
    PulseAudioData m_captureData;
    std::chrono::steady_clock::time_point m_connectStarted {};
    std::chrono::steady_clock::time_point m_nextConnectAttempt {};
    bool m_unreachable = false;

    float m_audioFFTbuffer[WAVE_BUFFER_SIZE] = { 0.0f };
    kiss_fft_cpx m_FFTinfo[WAVE_BUFFER_SIZE / 2 + 1] = { { .r = 0.0f, .i = 0.0f } };
    float m_FFTdestination64[64] = { 0 };
    float m_FFTdestination32[32] = { 0 };
    float m_FFTdestination16[16] = { 0 };
};
} // namespace WallpaperEngine::Audio::Drivers::Recorders
