#pragma once

#include "Adapters/VectorAdapter.h"
#include "ConsoleObject.h"
#include "EngineObject.h"
#include "InputObject.h"
#include "Modules/ScriptModule.h"
#include "SceneObject.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <glm/vec2.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Data/Model/Types.h"
#include "WallpaperEngine/Media/MediaSource.h"

namespace WallpaperEngine::Media {
class MediaSource;
}
extern "C" {
#include "quickjs.h"
}

namespace WallpaperEngine::Render::Wallpapers {
class CScene;
}

namespace WallpaperEngine::Scripting {
class ScriptPropertiesObject;
namespace Adapters {
    class ScriptableObjectAdapter;
}
using namespace WallpaperEngine::Data::Model;

// Opaque handle returned by createLayerScript. 0 means invalid / not created.
using ScriptLayerHandle = int;
static constexpr ScriptLayerHandle kInvalidLayerHandle = 0;

class ScriptEngine {
public:
    struct LoadedModule {
	std::string key;
	ScriptableObject* layer = nullptr;
	DynamicValue& value;
	JSValue module = JS_UNDEFINED;
	JSValue thisObject = JS_UNDEFINED;
	bool initialized = false;
	bool userPropsApplied = false;
    };
    struct JSObjectAdapters {
	std::unique_ptr<Adapters::VectorAdapter<4>> vec4;
	std::unique_ptr<Adapters::VectorAdapter<3>> vec3;
	std::unique_ptr<Adapters::VectorAdapter<2>> vec2;
	std::unique_ptr<Adapters::ScriptableObjectAdapter> object;
    };

    ~ScriptEngine ();
    ScriptEngine (Render::Wallpapers::CScene& scene, Media::MediaSource& mediaSource);
    ScriptEngine (const ScriptEngine&) = delete;
    ScriptEngine& operator= (const ScriptEngine&) = delete;

    [[nodiscard]] JSRuntime* getRuntime () const { return m_runtime; }
    [[nodiscard]] JSContext* getContext () const { return m_context; }
    [[nodiscard]] JSValue getGlobalThis () const { return m_globalThis; }
    [[nodiscard]] LoadedModule* getRunningModule () const { return m_runningModule; }
    [[nodiscard]] JSValue dynamicToJs (DynamicValue& value) const;

    static void jsToDynamicValue (JSContext* ctx, JSValue val, DynamicValue& source, bool preserveAlpha = false);

    /**
     * Evaluate and register a WallpaperEngine property script.
     */
    void queueScript (const std::string& key, DynamicValue& currentValue, ScriptableObject& object);

    /**
     * Evaluate and register an effect property/shader-constant script,
     * binding `thisLayer` to the owning image layer and `thisObject` to the effect wrapper.
     */
    void queueEffectScript (
	const std::string& key, DynamicValue& currentValue, ScriptableObject& layer, Data::Model::ImageEffect* effect
    );

    /**
     * Dispatch a cursor event (`cursorEnter`, `cursorLeave`, `cursorClick`,
     * `cursorDown`, `cursorUp`, `cursorMove`) to all loaded modules belonging to `objectId`.
     */
    void dispatchCursorEvent (int objectId, const char* eventName, const glm::vec2& worldPos);

    /**
     * Returns a duped JSValue wrapping `object` (cached per ScriptableObject*).
     */
    JSValue getOrCreateLayerObject (ScriptableObject& object);

    /**
     * Returns a duped JSValue wrapping `effect` (cached per ImageEffect*).
     */
    JSValue getOrCreateEffectObject (Data::Model::ImageEffect* effect);

    /**
     * Removes any loaded script modules and cached JS layer wrappers belonging to `layer`
     * before `layer` is destroyed (e.g. if object setup fails partway through).
     */
    void unregisterLayer (ScriptableObject* layer);

    /**
     * Runs a frame tick in the javascript engine. Dispatches any pending events,
     * timeouts, intervals AND calls any init/applyUserProperties/update functions.
     */
    void tick ();

    // -------------------------------------------------------------------
    // Layer-script API (kept intact for compatibility)
    // -------------------------------------------------------------------
    ScriptLayerHandle createLayerScript (
	const std::string& scriptSource, std::map<std::string, UserSettingUniquePtr>& initialScriptProps,
	const std::string& initialText
    );
    void tickLayer (ScriptLayerHandle handle, double time, double deltaTime, double fps);
    std::string layerText (ScriptLayerHandle handle);
    void destroyLayer (ScriptLayerHandle handle);

    [[nodiscard]] const JSObjectAdapters& getAdapters () const { return m_adapters; }
    [[nodiscard]] const Render::Wallpapers::CScene& getScene () const { return m_scene; }
    [[nodiscard]] Render::Wallpapers::CScene& getScene () { return m_scene; }
    [[nodiscard]] const EngineObject& getEngineObject () const { return *m_engineObject; }
    [[nodiscard]] const std::map<std::string, std::unique_ptr<Modules::ScriptModule>>& getModules () const {
	return m_modules;
    }

private:
    void queueModuleInternal (
	const std::string& key, DynamicValue& currentValue, ScriptableObject* layer, JSValue thisObject
    );
    void bindModuleContext (LoadedModule& module);
    JSValue call (JSValue module, int argc, JSValueConst argv[], const char* name);

    void installBuiltins ();
    void notifyMediaMetadata (const Media::MediaSource::MediaInfo& media, bool forceAll = false);
    void notifyMediaThumbnail (const Media::MediaSource::MediaInfo& media, bool force = false);
    void ensureLayerRegistry ();

    JSRuntime* m_runtime = nullptr;
    JSContext* m_context = nullptr;
    JSValue m_globalThis = JS_UNDEFINED;
    Render::Wallpapers::CScene& m_scene;
    std::unique_ptr<EngineObject> m_engineObject;
    std::unique_ptr<InputObject> m_inputObject;
    std::unique_ptr<SceneObject> m_sceneObject;
    std::unique_ptr<ConsoleObject> m_consoleObject;
    std::unique_ptr<ScriptPropertiesObject> m_scriptPropertiesObject;

    std::map<std::string, std::unique_ptr<Modules::ScriptModule>> m_modules = {};
    std::vector<std::unique_ptr<LoadedModule>> m_scriptModules = {};
    std::unordered_map<ScriptableObject*, JSValue> m_layerObjects = {};
    std::unordered_map<Data::Model::ImageEffect*, JSValue> m_effectObjects = {};

    JSClassID m_effectClassId = 0;
    JSClassDef m_effectDefinition {};

    LoadedModule* m_runningModule = nullptr;
    uint64_t m_nextModuleSeq = 0;

    ScriptLayerHandle m_nextLayerId = 1;
    bool m_layerRegistryReady = false;
    std::map<ScriptLayerHandle, bool> m_layerInitialized;
    bool m_builtinsInstalled = false;
    Media::MediaSource& m_mediaSource;
    std::function<void ()> m_unregisterMediaUpdateCallback;
    std::function<void ()> m_unregisterAlbumArtUpdateCallback;
    bool m_initialMediaDispatched = false;
    std::string m_lastMediaTitle;
    std::string m_lastMediaArtist;
    std::string m_lastMediaAlbum;
    Media::MediaSource::PlaybackState m_lastPlaybackState = Media::MediaSource::PlaybackState::Stopped;
    double m_lastMediaPosition = -1.0;
    double m_lastMediaDuration = -1.0;
    std::optional<std::string> m_lastThumbnailUrl;
    bool m_lastHasThumbnail = false;

    JSObjectAdapters m_adapters;
};
} // namespace WallpaperEngine::Scripting
