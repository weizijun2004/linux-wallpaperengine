#include "EngineObject.h"
#include "ScriptEngine.h"
#include "WallpaperEngine/Audio/AudioContext.h"
#include "WallpaperEngine/Audio/Drivers/Recorders/PlaybackRecorder.h"
#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/Property.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Drivers/Output/Output.h"
#include "WallpaperEngine/Render/RenderContext.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

#include <ranges>
#include <vector>

using namespace WallpaperEngine::Scripting;

extern float g_Time;
extern float g_TimeLast;
extern float g_Daytime;

static uint32_t EngineInstanceId = 0;
std::map<uint32_t, EngineObject&> engineInstances;

namespace {
void defineGetSetProp (
    JSContext* ctx, JSValue obj, const char* name, JSCFunction* getter, JSCFunction* setter
) {
    const JSAtom atom = JS_NewAtom (ctx, name);
    JS_DefinePropertyGetSet (
	ctx, obj, atom, getter ? JS_NewCFunction (ctx, getter, name, 0) : JS_UNDEFINED,
	setter ? JS_NewCFunction (ctx, setter, name, 1) : JS_UNDEFINED, JS_PROP_ENUMERABLE
    );
    JS_FreeAtom (ctx, atom);
}

void logCallbackException (JSContext* ctx, const char* tag) {
    JSValue exc = JS_GetException (ctx);
    if (!JS_IsNull (exc) && !JS_IsUndefined (exc)) {
	const char* str = JS_ToCString (ctx, exc);
	if (str) {
	    sLog.error ("EngineObject [", tag, "]: ", str);
	    JS_FreeCString (ctx, str);
	}
    }
    JS_FreeValue (ctx, exc);
}
} // namespace

JSValue engine_set_value (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) { return JS_EXCEPTION; }

JSValue engine_open_user_shortcut (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_UNDEFINED;
}

JSValue engine_is_running_in_editor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_FALSE;
}

JSValue engine_get_frametime (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_NewFloat64 (ctx, g_Time - g_TimeLast);
}

JSValue engine_get_runtime (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_NewFloat64 (ctx, g_Time);
}

JSValue engine_get_daytime (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_NewFloat64 (ctx, g_Daytime);
}

JSValue engine_get_user_properties (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* engine = static_cast<EngineObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!engine) {
	return JS_NewObject (ctx);
    }
    return engine->buildUserPropertiesObject ();
}

JSValue engine_get_screen_resolution (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* engine = static_cast<EngineObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!engine) {
	return JS_UNDEFINED;
    }

    const auto& output = engine->getScene ().getContext ().getOutput ();
    WallpaperEngine::Data::Model::DynamicValue res (
	glm::vec2 (static_cast<float> (output.getFullWidth ()), static_cast<float> (output.getFullHeight ()))
    );
    return engine->getEngine ().getAdapters ().vec2->instantiate (res, true);
}

JSValue engine_get_canvas_size (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* engine = static_cast<EngineObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!engine) {
	return JS_UNDEFINED;
    }

    WallpaperEngine::Data::Model::DynamicValue size (
	glm::vec2 (
	    static_cast<float> (engine->getScene ().getWidth ()),
	    static_cast<float> (engine->getScene ().getHeight ())
	)
    );
    return engine->getEngine ().getAdapters ().vec2->instantiate (size, true);
}

JSValue engine_clear_interval (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc < 1) {
	return JS_UNDEFINED;
    }

    const auto it = engineInstances.find (magic);
    if (it == engineInstances.end ()) {
	return JS_UNDEFINED;
    }

    int id = 0;
    JS_ToInt32 (ctx, &id, argv[0]);
    it->second.clearInterval (static_cast<uint32_t> (id));
    return JS_UNDEFINED;
}

JSValue engine_clear_timeout (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc < 1) {
	return JS_UNDEFINED;
    }

    const auto it = engineInstances.find (magic);
    if (it == engineInstances.end ()) {
	return JS_UNDEFINED;
    }

    int id = 0;
    JS_ToInt32 (ctx, &id, argv[0]);
    it->second.clearTimeout (static_cast<uint32_t> (id));
    return JS_UNDEFINED;
}

JSValue engine_set_interval (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc < 1) {
	return JS_EXCEPTION;
    }

    int delay = 0;
    if (argc > 1) {
	JS_ToInt32 (ctx, &delay, argv[1]);
    }
    if (delay < 0) {
	delay = 0;
    }

    JSValue function = argv[0];
    if (!JS_IsFunction (ctx, function)) {
	return JS_EXCEPTION;
    }

    const auto it = engineInstances.find (magic);
    if (it == engineInstances.end ()) {
	return JS_EXCEPTION;
    }

    const uint32_t id = it->second.reserveNextIntervalId (function, static_cast<uint64_t> (delay));
    return JS_NewInt32 (ctx, static_cast<int32_t> (id));
}

JSValue engine_set_timeout (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc < 1) {
	return JS_EXCEPTION;
    }

    int delay = 0;
    if (argc > 1) {
	JS_ToInt32 (ctx, &delay, argv[1]);
    }
    if (delay < 0) {
	delay = 0;
    }

    JSValue function = argv[0];
    if (!JS_IsFunction (ctx, function)) {
	return JS_EXCEPTION;
    }

    const auto it = engineInstances.find (magic);
    if (it == engineInstances.end ()) {
	return JS_EXCEPTION;
    }

    const uint32_t id = it->second.reserveNextTimeoutId (function, static_cast<uint64_t> (delay));
    return JS_NewInt32 (ctx, static_cast<int32_t> (id));
}

JSValue engine_register_audio_buffers (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    const auto it = engineInstances.find (magic);
    if (it == engineInstances.end ()) {
	return JS_EXCEPTION;
    }

    int resolution = 16;
    if (argc >= 1 && JS_IsNumber (argv[0])) {
	JS_ToInt32 (ctx, &resolution, argv[0]);
    }

    return it->second.registerAudioBuffers (resolution);
}

EngineObject::EngineObject (ScriptEngine& engine, Render::Wallpapers::CScene& scene) :
    m_scene (scene), m_engine (engine), m_instanceId (++EngineInstanceId), m_classId (0) {
    engineInstances.emplace (this->m_instanceId, *this);

    this->m_definition = { .class_name = "IEngine" };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_classId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_classId, &this->m_definition);

    JSContext* ctx = this->m_engine.getContext ();
    this->m_instance = JS_NewObjectClass (ctx, this->m_classId);

    JS_DupValue (ctx, this->m_instance);
    JS_SetOpaque (this->m_instance, this);

    defineGetSetProp (ctx, this->m_instance, "frametime", engine_get_frametime, engine_set_value);
    defineGetSetProp (ctx, this->m_instance, "runtime", engine_get_runtime, engine_set_value);
    defineGetSetProp (ctx, this->m_instance, "timeOfDay", engine_get_daytime, engine_set_value);
    defineGetSetProp (ctx, this->m_instance, "userProperties", engine_get_user_properties, engine_set_value);
    defineGetSetProp (ctx, this->m_instance, "screenResolution", engine_get_screen_resolution, engine_set_value);
    defineGetSetProp (ctx, this->m_instance, "canvasSize", engine_get_canvas_size, engine_set_value);

    JS_DefinePropertyValueStr (ctx, this->m_instance, "isWallpaper", JS_TRUE, JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (ctx, this->m_instance, "isDesktopDevice", JS_TRUE, JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (ctx, this->m_instance, "AUDIO_RESOLUTION_16", JS_NewInt32 (ctx, 16), JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (ctx, this->m_instance, "AUDIO_RESOLUTION_32", JS_NewInt32 (ctx, 32), JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (ctx, this->m_instance, "AUDIO_RESOLUTION_64", JS_NewInt32 (ctx, 64), JS_PROP_ENUMERABLE);

    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "setInterval",
	JS_NewCFunctionMagic (ctx, engine_set_interval, "setInterval", 2, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "clearInterval",
	JS_NewCFunctionMagic (
	    ctx, engine_clear_interval, "clearInterval", 1, JS_CFUNC_generic_magic, this->m_instanceId
	),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "setTimeout",
	JS_NewCFunctionMagic (ctx, engine_set_timeout, "setTimeout", 2, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "clearTimeout",
	JS_NewCFunctionMagic (ctx, engine_clear_timeout, "clearTimeout", 1, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "registerAudioBuffers",
	JS_NewCFunctionMagic (
	    ctx, engine_register_audio_buffers, "registerAudioBuffers", 1, JS_CFUNC_generic_magic, this->m_instanceId
	),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "openUserShortcut",
	JS_NewCFunction (ctx, engine_open_user_shortcut, "openUserShortcut", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "isRunningInEditor",
	JS_NewCFunction (ctx, engine_is_running_in_editor, "isRunningInEditor", 0), JS_PROP_ENUMERABLE
    );

    // Also expose standard global timer functions
    JSValue globalThis = this->m_engine.getGlobalThis ();
    JS_DefinePropertyValueStr (
	ctx, globalThis, "setInterval",
	JS_NewCFunctionMagic (ctx, engine_set_interval, "setInterval", 2, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalThis, "clearInterval",
	JS_NewCFunctionMagic (
	    ctx, engine_clear_interval, "clearInterval", 1, JS_CFUNC_generic_magic, this->m_instanceId
	),
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalThis, "setTimeout",
	JS_NewCFunctionMagic (ctx, engine_set_timeout, "setTimeout", 2, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalThis, "clearTimeout",
	JS_NewCFunctionMagic (ctx, engine_clear_timeout, "clearTimeout", 1, JS_CFUNC_generic_magic, this->m_instanceId),
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );
}

EngineObject::~EngineObject () {
    JSContext* ctx = this->m_engine.getContext ();

    for (const auto& [id, timeout] : this->m_timeouts) {
	JS_FreeValue (ctx, timeout.callback);
    }
    for (const auto& [id, interval] : this->m_intervals) {
	JS_FreeValue (ctx, interval.callback);
    }
    for (const auto& buf : this->m_audioBuffers) {
	JS_FreeValue (ctx, buf.left);
	JS_FreeValue (ctx, buf.right);
	JS_FreeValue (ctx, buf.average);
    }

    engineInstances.erase (this->m_instanceId);
    this->m_intervals.clear ();
    this->m_timeouts.clear ();
    this->m_audioBuffers.clear ();

    JS_FreeValue (ctx, this->m_instance);
}

uint32_t EngineObject::reserveNextTimeoutId (JSValue function, uint64_t duration) {
    const auto id = ++this->m_nextTimeoutId;

    this->m_timeouts[id] = Timeout {
	.callback = JS_DupValue (this->m_engine.getContext (), function),
	.duration = std::chrono::milliseconds (duration),
	.next = std::chrono::steady_clock::now () + std::chrono::milliseconds (duration),
    };

    return id;
}

uint32_t EngineObject::reserveNextIntervalId (JSValue function, uint64_t duration) {
    const auto id = ++this->m_nextIntervalId;

    this->m_intervals[id] = Timeout {
	.callback = JS_DupValue (this->m_engine.getContext (), function),
	.duration = std::chrono::milliseconds (duration),
	.next = std::chrono::steady_clock::now () + std::chrono::milliseconds (duration),
    };

    return id;
}

void EngineObject::clearInterval (uint32_t id) {
    const auto it = this->m_intervals.find (id);

    if (it == this->m_intervals.end ()) {
	return;
    }

    JS_FreeValue (this->getEngine ().getContext (), it->second.callback);

    this->m_intervals.erase (it);
}

void EngineObject::clearTimeout (uint32_t id) {
    const auto it = this->m_timeouts.find (id);

    if (it == this->m_timeouts.end ()) {
	return;
    }

    JS_FreeValue (this->getEngine ().getContext (), it->second.callback);

    this->m_timeouts.erase (it);
}

JSValue EngineObject::registerAudioBuffers (int resolution) {
    if (resolution <= 16) {
	resolution = 16;
    } else if (resolution <= 32) {
	resolution = 32;
    } else {
	resolution = 64;
    }

    JSContext* ctx = this->m_engine.getContext ();
    auto makeZeroArray = [ctx, resolution] () {
	JSValue arr = JS_NewArray (ctx);
	for (int i = 0; i < resolution; ++i) {
	    JS_SetPropertyUint32 (ctx, arr, static_cast<uint32_t> (i), JS_NewFloat64 (ctx, 0.0));
	}
	return arr;
    };

    JSValue left = makeZeroArray ();
    JSValue right = makeZeroArray ();
    JSValue average = makeZeroArray ();

    this->m_audioBuffers.push_back (
	RegisteredAudioBuffer {
	    .resolution = resolution,
	    .left = JS_DupValue (ctx, left),
	    .right = JS_DupValue (ctx, right),
	    .average = JS_DupValue (ctx, average),
	}
    );

    JSValue result = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, result, "left", left);
    JS_SetPropertyStr (ctx, result, "right", right);
    JS_SetPropertyStr (ctx, result, "average", average);
    return result;
}

void EngineObject::updateAudioBuffers () {
    if (this->m_audioBuffers.empty ()) {
	return;
    }

    JSContext* ctx = this->m_engine.getContext ();
    const auto& recorder = this->m_scene.getAudioContext ().getRecorder ();

    for (const auto& buf : this->m_audioBuffers) {
	const float* src = recorder.audio16;
	if (buf.resolution == 32) {
	    src = recorder.audio32;
	} else if (buf.resolution == 64) {
	    src = recorder.audio64;
	}

	for (int i = 0; i < buf.resolution; ++i) {
	    const double sample = static_cast<double> (src[i]);
	    JS_SetPropertyUint32 (ctx, buf.left, static_cast<uint32_t> (i), JS_NewFloat64 (ctx, sample));
	    JS_SetPropertyUint32 (ctx, buf.right, static_cast<uint32_t> (i), JS_NewFloat64 (ctx, sample));
	    JS_SetPropertyUint32 (ctx, buf.average, static_cast<uint32_t> (i), JS_NewFloat64 (ctx, sample));
	}
    }
}

JSValue EngineObject::buildUserPropertiesObject () const {
    JSContext* ctx = this->m_engine.getContext ();
    JSValue obj = JS_NewObject (ctx);

    for (const auto& [name, prop] : this->m_scene.getScene ().project.properties) {
	if (!prop) {
	    continue;
	}
	JS_SetPropertyStr (ctx, obj, name.c_str (), this->m_engine.dynamicToJs (*prop));
    }

    return obj;
}

void EngineObject::tick () {
    this->updateAudioBuffers ();

    const auto now = std::chrono::steady_clock::now ();
    JSContext* ctx = this->m_engine.getContext ();

    // Collect ready interval IDs first so callbacks can safely call clearInterval/setInterval
    std::vector<uint32_t> readyIntervals;
    for (auto& [id, interval] : this->m_intervals) {
	if (interval.next <= now) {
	    interval.next = now + interval.duration;
	    readyIntervals.push_back (id);
	}
    }

    for (const uint32_t id : readyIntervals) {
	const auto it = this->m_intervals.find (id);
	if (it == this->m_intervals.end ()) {
	    continue;
	}
	JSValue fn = JS_DupValue (ctx, it->second.callback);
	JSValue ret = JS_Call (ctx, fn, JS_UNDEFINED, 0, nullptr);
	if (JS_IsException (ret)) {
	    logCallbackException (ctx, "setInterval");
	}
	JS_FreeValue (ctx, ret);
	JS_FreeValue (ctx, fn);
    }

    std::vector<uint32_t> readyTimeouts;
    for (const auto& [id, timeout] : this->m_timeouts) {
	if (timeout.next <= now) {
	    readyTimeouts.push_back (id);
	}
    }

    for (const uint32_t id : readyTimeouts) {
	const auto it = this->m_timeouts.find (id);
	if (it == this->m_timeouts.end ()) {
	    continue;
	}
	JSValue fn = it->second.callback;
	this->m_timeouts.erase (it);

	JSValue ret = JS_Call (ctx, fn, JS_UNDEFINED, 0, nullptr);
	if (JS_IsException (ret)) {
	    logCallbackException (ctx, "setTimeout");
	}
	JS_FreeValue (ctx, ret);
	JS_FreeValue (ctx, fn);
    }
}
