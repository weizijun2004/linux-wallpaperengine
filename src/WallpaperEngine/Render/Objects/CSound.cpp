#include <SDL.h>

#include "CSound.h"

#include "WallpaperEngine/FileSystem/Container.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using namespace WallpaperEngine::Render::Objects;

CSound::CSound (Wallpapers::CScene& scene, const Sound& sound) :
    CObject (scene, sound), ScriptableObject (scene, sound), m_sound (sound) {
    if (sound.volume && sound.volume->value) {
	this->registerProperty ("volume", *sound.volume->value);
    }

    if (this->getContext ().getApp ().getContext ().settings.audio.enabled) {
	this->load ();
    }
}

CSound::~CSound () {
    // free all the sound buffers and streams
    for (const auto& stream : this->m_audioStreams) {
	this->getScene ().getAudioContext ().removeStream (stream.first);
	delete stream.second;
    }

    this->m_audioStreams.clear ();
    this->m_orderedStreams.clear ();
}

void CSound::load () {
    const bool isLoop = this->m_sound.playbackmode.has_value () && this->m_sound.playbackmode == "loop";
    const float volume = (this->m_sound.volume && this->m_sound.volume->value)
	? this->m_sound.volume->value->getFloat ()
	: 1.0f;

    for (const auto& cur : this->m_sound.sounds) {
	auto* stream
	    = new Audio::AudioStream (this->getScene ().getAudioContext (), this->getAssetLocator ().read (cur));

	stream->setRepeat (isLoop);
	stream->setVolume (volume);
	stream->stop ();

	// add the stream to the context so it can be played
	const int streamId = this->getScene ().getAudioContext ().addStream (stream);
	this->m_audioStreams.insert_or_assign (streamId, stream);
	this->m_orderedStreams.push_back (stream);
    }

    if (!this->m_sound.startsilent && !this->m_orderedStreams.empty ()) {
	this->play ();
    }
}

void CSound::render () {
    if (!this->m_sound.volume || !this->m_sound.volume->value) {
	return;
    }

    const float volume = this->m_sound.volume->value->getFloat ();
    for (auto* stream : this->m_orderedStreams) {
	stream->setVolume (volume);
    }
}

void CSound::play () {
    if (this->m_orderedStreams.empty ()) {
	return;
    }

    const bool isLoop = this->m_sound.playbackmode.has_value () && this->m_sound.playbackmode == "loop";
    const bool isRandom = this->m_sound.playbackmode.has_value () && this->m_sound.playbackmode == "random";

    if (isLoop) {
	this->m_paused = false;
	for (auto* stream : this->m_orderedStreams) {
	    stream->play ();
	}
	return;
    }

    if (this->m_paused && this->m_activeStreamIndex < this->m_orderedStreams.size ()) {
	this->m_paused = false;
	this->m_orderedStreams[this->m_activeStreamIndex]->play ();
	return;
    }

    this->m_paused = false;
    for (auto* stream : this->m_orderedStreams) {
	stream->stop ();
    }

    if (isRandom && this->m_orderedStreams.size () > 1) {
	std::uniform_int_distribution<size_t> dist (0, this->m_orderedStreams.size () - 1);
	this->m_activeStreamIndex = dist (this->m_rng);
    } else {
	this->m_activeStreamIndex = 0;
    }

    this->m_orderedStreams[this->m_activeStreamIndex]->play ();
}

void CSound::pause () {
    this->m_paused = true;
    for (auto* stream : this->m_orderedStreams) {
	stream->pause ();
    }
}

void CSound::stop () {
    this->m_paused = false;
    for (auto* stream : this->m_orderedStreams) {
	stream->stop ();
    }
}

bool CSound::isPlaying () const {
    for (const auto* stream : this->m_orderedStreams) {
	if (stream->isPlaying ()) {
	    return true;
	}
    }
    return false;
}
