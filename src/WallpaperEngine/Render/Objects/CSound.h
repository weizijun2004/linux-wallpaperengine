#pragma once

#include <map>
#include <random>
#include <vector>

#include "WallpaperEngine/Audio/AudioStream.h"
#include "WallpaperEngine/Render/CObject.h"
#include "WallpaperEngine/Scripting/ScriptableObject.h"

using namespace WallpaperEngine;

namespace WallpaperEngine::Render::Wallpapers {
class CScene;
}

namespace WallpaperEngine::Render::Objects {
using namespace WallpaperEngine::Data::Model;

class CSound final : virtual public CObject, public Scripting::ScriptableObject {
public:
    CSound (Wallpapers::CScene& scene, const Sound& sound);
    ~CSound () override;

    void render () override;

    void play ();
    void pause ();
    void stop ();
    [[nodiscard]] bool isPlaying () const;

protected:
    void load ();

private:
    std::map<int, Audio::AudioStream*> m_audioStreams = {};
    std::vector<Audio::AudioStream*> m_orderedStreams = {};
    size_t m_activeStreamIndex = 0;
    bool m_paused = false;
    std::mt19937 m_rng { std::random_device {} () };

    const Sound& m_sound;
};
} // namespace WallpaperEngine::Render::Objects
