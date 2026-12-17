#include "SDLAudioDriver.h"
#include "WallpaperEngine/Logging/Log.h"

#include <cstring>
#include <ranges>

#define SDL_AUDIO_BUFFER_SIZE 4096

using namespace WallpaperEngine::Audio;
using namespace WallpaperEngine::Audio::Drivers;

void audio_callback (void* userdata, uint8_t* streamData, int length) {
    auto* driver = static_cast<SDLAudioDriver*> (userdata);

    std::memset (streamData, driver->getSpec ().silence, static_cast<std::size_t> (length));

    // if audio is playing do not do anything here!
    if (driver->getAudioDetector ().anythingPlaying ()) {
	return;
    }

    SDL_LockMutex (driver->getStreamMutex ());

    for (const auto& buffer : driver->getStreams () | std::views::values) {
	uint8_t* streamDataPointer = streamData;
	int streamLength = length;

	// sound is not initialized or stopped and is not in loop mode
	// ignore mixing it in
	if (buffer == nullptr || buffer->stream == nullptr || !buffer->stream->isInitialized ()) {
	    continue;
	}

	while (streamLength > 0 && driver->getApplicationContext ().state.general.keepRunning) {
	    if (buffer->audio_buf_index >= buffer->audio_buf_size) {
		// Only bail out once buffered PCM samples are exhausted
		if (buffer->stream->isQueueEmpty ()) {
		    SDL_CondSignal (buffer->stream->getWaitCondition ());
		    break;
		}

		// get more data to fill the buffer
		const int audio_size = buffer->stream->decodeFrame (buffer->audio_buf, sizeof (buffer->audio_buf));

		if (audio_size < 0) {
		    // fallback for errors: silence
		    buffer->audio_buf_size = 1024;
		    std::memset (buffer->audio_buf, driver->getSpec ().silence, buffer->audio_buf_size);
		} else if (audio_size == 0) {
		    // No more decoded bytes available right now; break to avoid spinning under lock
		    buffer->audio_buf_size = 0;
		    buffer->audio_buf_index = 0;
		    break;
		} else {
		    buffer->audio_buf_size = static_cast<unsigned int> (audio_size);
		}

		buffer->audio_buf_index = 0;
	    }

	    int len1 = static_cast<int> (buffer->audio_buf_size - buffer->audio_buf_index);

	    if (len1 <= 0) {
		break;
	    }

	    if (len1 > streamLength) {
		len1 = streamLength;
	    }

	    // mix the audio
	    SDL_MixAudioFormat (
		streamDataPointer, &buffer->audio_buf[buffer->audio_buf_index], driver->getSpec ().format,
		static_cast<Uint32> (len1), driver->getApplicationContext ().state.audio.volume
	    );

	    streamLength -= len1;
	    streamDataPointer += len1;
	    buffer->audio_buf_index += static_cast<unsigned int> (len1);
	}
    }

    SDL_UnlockMutex (driver->getStreamMutex ());
}

SDLAudioDriver::SDLAudioDriver (
    Application::ApplicationContext& applicationContext, Detectors::AudioPlayingDetector& detector,
    Recorders::PlaybackRecorder& recorder
) : AudioDriver (applicationContext, detector, recorder), m_audioSpec () {
    this->m_streamListMutex = SDL_CreateMutex ();

    if (!applicationContext.settings.audio.enabled) {
	sLog.out ("Audio is disabled, not opening any audio device");
	return;
    }

    if (SDL_InitSubSystem (SDL_INIT_AUDIO) < 0) {
	sLog.error ("Cannot initialize SDL audio system, SDL_GetError: ", SDL_GetError ());
	sLog.error ("Continuing without audio support");

	return;
    }

    const SDL_AudioSpec requestedSpec = { .freq = 48000,
					  .format = AUDIO_F32SYS,
					  .channels = 2,
					  .samples = SDL_AUDIO_BUFFER_SIZE,
					  .callback = audio_callback,
					  .userdata = this };

    // Allow frequency adaptation only; keep host-endian float32 stereo so PipeWire/surround devices
    // never negotiate unsupported channel counts or signedness that mismatch FFmpeg resampling.
    this->m_deviceID
	= SDL_OpenAudioDevice (nullptr, false, &requestedSpec, &this->m_audioSpec, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);

    if (this->m_deviceID == 0) {
	sLog.error ("SDL_OpenAudioDevice: ", SDL_GetError ());
	SDL_QuitSubSystem (SDL_INIT_AUDIO);
	return;
    }

    SDL_PauseAudioDevice (this->m_deviceID, 0);

    this->m_initialized = true;
}

SDLAudioDriver::~SDLAudioDriver () {
    if (this->m_initialized) {
	if (this->m_deviceID != 0) {
	    // Stops the SDL audio thread cleanly before clearing stream buffers.
	    SDL_CloseAudioDevice (this->m_deviceID);
	    this->m_deviceID = 0;
	}

	SDL_QuitSubSystem (SDL_INIT_AUDIO);
	this->m_initialized = false;
    }

    if (this->m_streamListMutex != nullptr) {
	SDL_LockMutex (this->m_streamListMutex);
	this->m_streams.clear ();
	SDL_UnlockMutex (this->m_streamListMutex);
	SDL_DestroyMutex (this->m_streamListMutex);
	this->m_streamListMutex = nullptr;
    } else {
	this->m_streams.clear ();
    }
}

int SDLAudioDriver::addStream (AudioStream* stream) {
    const int newStreamId = this->m_lastStreamID;
    this->m_lastStreamID++;

    auto buffer = std::make_unique<SDLAudioBuffer> ();
    buffer->stream = stream;

    SDL_LockMutex (this->m_streamListMutex);
    this->m_streams.insert_or_assign (newStreamId, std::move (buffer));
    SDL_UnlockMutex (this->m_streamListMutex);

    return newStreamId;
}

void SDLAudioDriver::removeStream (int streamId) {
    SDL_LockMutex (this->m_streamListMutex);
    this->m_streams.erase (streamId);
    SDL_UnlockMutex (this->m_streamListMutex);
}

const std::map<int, std::unique_ptr<SDLAudioBuffer>>& SDLAudioDriver::getStreams () const { return this->m_streams; }

AVSampleFormat SDLAudioDriver::getFormat () const {
    switch (this->m_audioSpec.format) {
	case AUDIO_U8:
	case AUDIO_S8:
	    return AV_SAMPLE_FMT_U8;
	case AUDIO_U16MSB:
	case AUDIO_U16LSB:
	case AUDIO_S16LSB:
	case AUDIO_S16MSB:
	    return AV_SAMPLE_FMT_S16;
	case AUDIO_S32LSB:
	case AUDIO_S32MSB:
	    return AV_SAMPLE_FMT_S32;
	case AUDIO_F32LSB:
	case AUDIO_F32MSB:
	    return AV_SAMPLE_FMT_FLT;
	default:
	    sLog.exception ("Cannot convert from SDL format to ffmpeg format, aborting...");
    }
}

int SDLAudioDriver::getSampleRate () const { return this->m_audioSpec.freq; }

int SDLAudioDriver::getChannels () const { return this->m_audioSpec.channels; }

const SDL_AudioSpec& SDLAudioDriver::getSpec () const { return this->m_audioSpec; }

SDL_mutex* SDLAudioDriver::getStreamMutex () const { return this->m_streamListMutex; }