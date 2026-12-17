#include "ScriptEngine.h"

#include "Adapters/ScriptableObjectAdapter.h"
#include "Modules/ColorModule.h"
#include "Modules/MathModule.h"
#include "Modules/ScriptModule.h"
#include "ScriptPropertiesObject.h"
#include "ScriptableObject.h"
#include "WallpaperEngine/Audio/AudioContext.h"
#include "WallpaperEngine/Audio/Drivers/Recorders/PlaybackRecorder.h"
#include "WallpaperEngine/Data/Model/Object.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/CObject.h"
#include "WallpaperEngine/Render/Objects/CSound.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"
#include "WallpaperEngine/Scripting/Builtins.generated.h"
#include "quickjs.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <future>
#include <optional>
#include <poll.h>
#include <ranges>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace WallpaperEngine::Scripting;
using namespace WallpaperEngine::Data::Model;

extern float g_Time;
extern float g_TimeLast;

namespace {
void logJSException (JSContext* ctx, const char* context) {
    JSValue exc = JS_GetException (ctx);
    if (!JS_IsNull (exc) && !JS_IsUndefined (exc)) {
	const char* str = JS_ToCString (ctx, exc);
	if (str) {
	    sLog.error ("ScriptEngine [", context, "]: ", str);
	    JS_FreeCString (ctx, str);
	}
	JSValue stack = JS_GetPropertyStr (ctx, exc, "stack");
	if (!JS_IsUndefined (stack) && !JS_IsNull (stack)) {
	    const char* stackStr = JS_ToCString (ctx, stack);
	    if (stackStr) {
		sLog.debug ("ScriptEngine [", context, "] stack:\n", stackStr);
		JS_FreeCString (ctx, stackStr);
	    }
	}
	JS_FreeValue (ctx, stack);
    }
    JS_FreeValue (ctx, exc);
}

JSValue effect_get_visible (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* effect = static_cast<ImageEffect*> (JS_GetAnyOpaque (this_val, &classId));
    if (!effect || !effect->visible || !effect->visible->value) {
	return JS_FALSE;
    }
    return JS_NewBool (ctx, effect->visible->value->getBool ());
}

JSValue effect_set_visible (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* effect = static_cast<ImageEffect*> (JS_GetAnyOpaque (this_val, &classId));
    if (!effect || !effect->visible || !effect->visible->value || argc < 1) {
	return JS_UNDEFINED;
    }
    const int b = JS_ToBool (ctx, argv[0]);
    if (b >= 0) {
	effect->visible->value->update (b != 0, DynamicValue::UpdateSource::Script);
    }
    return JS_UNDEFINED;
}

JSValue effect_get_name (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* effect = static_cast<ImageEffect*> (JS_GetAnyOpaque (this_val, &classId));
    if (!effect) {
	return JS_UNDEFINED;
    }
    return JS_NewString (ctx, effect->name.c_str ());
}

JSValue effect_get_id (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* effect = static_cast<ImageEffect*> (JS_GetAnyOpaque (this_val, &classId));
    if (!effect) {
	return JS_UNDEFINED;
    }
    return JS_NewInt32 (ctx, effect->id);
}

JSValue effect_get_animation (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSValue global = JS_GetGlobalObject (ctx);
    JSValue layer = JS_GetPropertyStr (ctx, global, "thisLayer");
    JS_FreeValue (ctx, global);
    if (JS_IsObject (layer)) {
	JSValue fn = JS_GetPropertyStr (ctx, layer, "getAnimation");
	if (JS_IsFunction (ctx, fn)) {
	    JSValue ret = JS_Call (ctx, fn, layer, argc, argv);
	    JS_FreeValue (ctx, fn);
	    JS_FreeValue (ctx, layer);
	    return ret;
	}
	JS_FreeValue (ctx, fn);
    }
    JS_FreeValue (ctx, layer);
    return JS_NULL;
}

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
} // namespace

JSModuleDef* scriptengine_module_loader (JSContext* ctx, const char* module, void* opaque) {
    const auto* scriptEngine = static_cast<ScriptEngine*> (opaque);

    const auto& modules = scriptEngine->getModules ();
    const auto it = modules.find (module);

    if (it == modules.end ()) {
	return nullptr;
    }

    return it->second->getDefinition ();
}

JSValue ScriptEngine::dynamicToJs (DynamicValue& value) const {
    switch (value.getType ()) {
	case DynamicValue::Null:
	    return JS_NULL;
	case DynamicValue::String:
	    return JS_NewString (this->m_context, value.getString ().c_str ());
	case DynamicValue::Float:
	    return JS_NewFloat64 (this->m_context, value.getFloat ());
	case DynamicValue::Int:
	    return JS_NewInt32 (this->m_context, value.getInt ());
	case DynamicValue::Boolean:
	    return JS_NewBool (this->m_context, value.getBool ());
	case DynamicValue::Vec2:
	    return this->m_adapters.vec2->instantiate (value);
	case DynamicValue::Vec3:
	    return this->m_adapters.vec3->instantiate (value);
	case DynamicValue::Vec4:
	    return this->m_adapters.vec4->instantiate (value);
	default:
	    return JS_UNDEFINED;
    }
}

void ScriptEngine::jsToDynamicValue (JSContext* ctx, JSValue val, DynamicValue& source, const bool preserveAlpha) {
    if (JS_IsException (val)) {
	return;
    }

    const int tag = JS_VALUE_GET_TAG (val);

    if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_UNINITIALIZED || tag == JS_TAG_NULL) {
	source.update (DynamicValue::UpdateSource::Script);
	return;
    }

    if (tag == JS_TAG_INT) {
	source.update (JS_VALUE_GET_INT (val), DynamicValue::UpdateSource::Script);
	return;
    }

    if (tag == JS_TAG_BOOL) {
	source.update (static_cast<bool> (JS_VALUE_GET_BOOL (val)), DynamicValue::UpdateSource::Script);
	return;
    }

    if (JS_TAG_IS_FLOAT64 (tag)) {
	source.update (static_cast<float> (JS_VALUE_GET_FLOAT64 (val)), DynamicValue::UpdateSource::Script);
	return;
    }

    if (tag == JS_TAG_STRING) {
	const char* str = JS_ToCString (ctx, val);
	source.update (str == nullptr ? std::string {} : std::string (str), DynamicValue::UpdateSource::Script);
	if (str != nullptr) {
	    JS_FreeCString (ctx, str);
	}
	return;
    }

    // look into the object and extract x/y/z/w (or r/g/b/a) properties
    if (tag == JS_TAG_OBJECT) {
	JSValue x = JS_GetPropertyStr (ctx, val, "x");
	JSValue y = JS_GetPropertyStr (ctx, val, "y");
	JSValue z = JS_GetPropertyStr (ctx, val, "z");
	JSValue w = JS_GetPropertyStr (ctx, val, "w");

	if (!JS_IsNumber (x) || !JS_IsNumber (y)) {
	    JS_FreeValue (ctx, x);
	    JS_FreeValue (ctx, y);
	    JS_FreeValue (ctx, z);
	    JS_FreeValue (ctx, w);
	    x = JS_GetPropertyStr (ctx, val, "r");
	    y = JS_GetPropertyStr (ctx, val, "g");
	    z = JS_GetPropertyStr (ctx, val, "b");
	    w = JS_GetPropertyStr (ctx, val, "a");
	}

	ScopeGuard guard ([&] {
	    JS_FreeValue (ctx, x);
	    JS_FreeValue (ctx, y);
	    JS_FreeValue (ctx, z);
	    JS_FreeValue (ctx, w);
	});

	if (!JS_IsNumber (x) || !JS_IsNumber (y)) {
	    sLog.error ("ScriptEngine: vector object returned without numeric x/y components");
	    return;
	}

	double xVal = 0.0, yVal = 0.0, zVal = 0.0, wVal = 0.0;

	JS_ToFloat64 (ctx, &xVal, x);
	JS_ToFloat64 (ctx, &yVal, y);

	if (!JS_IsNumber (z)) {
	    source.update (
		glm::vec2 (static_cast<float> (xVal), static_cast<float> (yVal)), DynamicValue::UpdateSource::Script
	    );
	    return;
	}

	JS_ToFloat64 (ctx, &zVal, z);

	if (!JS_IsNumber (w)) {
	    if (preserveAlpha) {
		const float alpha = source.getVec4 ().a;
		source.update (
		    glm::vec4 (
			static_cast<float> (xVal), static_cast<float> (yVal), static_cast<float> (zVal), alpha
		    ),
		    DynamicValue::UpdateSource::Script
		);
	    } else {
		source.update (
		    glm::vec3 (static_cast<float> (xVal), static_cast<float> (yVal), static_cast<float> (zVal)),
		    DynamicValue::UpdateSource::Script
		);
	    }
	    return;
	}

	JS_ToFloat64 (ctx, &wVal, w);

	source.update (
	    glm::vec4 (
		static_cast<float> (xVal), static_cast<float> (yVal), static_cast<float> (zVal),
		static_cast<float> (wVal)
	    ),
	    DynamicValue::UpdateSource::Script
	);
    }
}

ScriptEngine::ScriptEngine (Wallpapers::CScene& scene, Media::MediaSource& mediaSource) :
    m_scene (scene), m_mediaSource (mediaSource) {
    this->m_unregisterMediaUpdateCallback
	= mediaSource.addMetadataListener ([this] (const Media::MediaSource::MediaInfo& info) {
	      this->notifyMediaMetadata (info, false);
	  });

    this->m_unregisterAlbumArtUpdateCallback
	= mediaSource.addAlbumArtListener ([this] (const Media::MediaSource::MediaInfo& info) {
	      this->notifyMediaThumbnail (info, false);
	  });

    this->m_runtime = JS_NewRuntime ();

    if (!this->m_runtime) {
	sLog.exception ("ScriptEngine: Failed to create JS runtime");
    }

    // debug leaks on termination
    JS_SetDumpFlags (this->m_runtime, JS_DUMP_LEAKS);

    this->m_context = JS_NewContext (this->m_runtime);

    if (!this->m_context) {
	JS_FreeRuntime (this->m_runtime);
	this->m_runtime = nullptr;
	sLog.exception ("ScriptEngine: Failed to create JS context");
    }

    this->m_globalThis = JS_GetGlobalObject (this->m_context);

    this->m_effectDefinition = { .class_name = "IEffect" };
    JS_NewClassID (this->m_runtime, &this->m_effectClassId);
    JS_NewClass (this->m_runtime, this->m_effectClassId, &this->m_effectDefinition);

    this->m_adapters = {
	.vec4 = std::make_unique<Adapters::VectorAdapter<4>> (*this),
	.vec3 = std::make_unique<Adapters::VectorAdapter<3>> (*this),
	.vec2 = std::make_unique<Adapters::VectorAdapter<2>> (*this),
	.object = std::make_unique<Adapters::ScriptableObjectAdapter> (*this, "ILayer"),
    };

    this->m_engineObject = std::make_unique<EngineObject> (*this, scene);
    this->m_inputObject = std::make_unique<InputObject> (*this, scene);
    this->m_sceneObject = std::make_unique<SceneObject> (*this, scene);
    this->m_consoleObject = std::make_unique<ConsoleObject> (*this, scene);
    this->m_scriptPropertiesObject = std::make_unique<ScriptPropertiesObject> (*this, scene);

    auto wemath = std::make_unique<Modules::MathModule> (*this);
    auto wecolor = std::make_unique<Modules::ColorModule> (*this);

    this->m_modules.emplace (wemath->getName (), std::move (wemath));
    this->m_modules.emplace (wecolor->getName (), std::move (wecolor));

    JS_SetModuleLoaderFunc (this->m_runtime, nullptr, scriptengine_module_loader, this);
    // setup scene objects and other things
    this->installBuiltins ();
    // add engine to the global
    JS_DefinePropertyValueStr (
	this->m_context, this->m_globalThis, "engine", this->m_engineObject->getInstance (), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	this->m_context, this->m_globalThis, "input", this->m_inputObject->getInstance (), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	this->m_context, this->m_globalThis, "thisScene", this->m_sceneObject->getInstance (), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	this->m_context, this->m_globalThis, "console", this->m_consoleObject->getInstance (), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	this->m_context, this->m_globalThis, "shared", JS_NewObject (this->m_context), JS_PROP_C_W_E
    );
}

ScriptEngine::~ScriptEngine () {
    if (this->m_unregisterMediaUpdateCallback) {
	this->m_unregisterMediaUpdateCallback ();
    }
    if (this->m_unregisterAlbumArtUpdateCallback) {
	this->m_unregisterAlbumArtUpdateCallback ();
    }

    if (this->m_context) {
	JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisLayer", JS_UNDEFINED);
	JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisObject", JS_UNDEFINED);

	for (auto& module : this->m_scriptModules) {
	    if (module) {
		JS_FreeValue (this->m_context, module->module);
		JS_FreeValue (this->m_context, module->thisObject);
	    }
	}
	this->m_scriptModules.clear ();

	for (auto& val : this->m_layerObjects | std::views::values) {
	    JS_FreeValue (this->m_context, val);
	}
	this->m_layerObjects.clear ();

	for (auto& val : this->m_effectObjects | std::views::values) {
	    JS_FreeValue (this->m_context, val);
	}
	this->m_effectObjects.clear ();

	JS_FreeValue (this->m_context, this->m_globalThis);
	this->m_globalThis = JS_UNDEFINED;
    }

    // Free JS prototypes held by adapters BEFORE freeing JSContext, while keeping
    // the adapter objects alive until AFTER JS_FreeRuntime so GC finalizers
    // (vector_finalizer / scriptableobject_finalizer) never dereference freed adapters.
    if (this->m_adapters.vec4) {
	this->m_adapters.vec4->releasePrototype ();
    }
    if (this->m_adapters.vec3) {
	this->m_adapters.vec3->releasePrototype ();
    }
    if (this->m_adapters.vec2) {
	this->m_adapters.vec2->releasePrototype ();
    }
    if (this->m_adapters.object) {
	this->m_adapters.object->releasePrototype ();
    }

    this->m_consoleObject.reset ();
    this->m_engineObject.reset ();
    this->m_inputObject.reset ();
    this->m_sceneObject.reset ();
    this->m_scriptPropertiesObject.reset ();
    this->m_modules.clear ();

    if (this->m_context) {
	JS_FreeContext (this->m_context);
	this->m_context = nullptr;
    }
    if (this->m_runtime) {
	JS_FreeRuntime (this->m_runtime);
	this->m_runtime = nullptr;
    }

    this->m_adapters.vec4.reset ();
    this->m_adapters.vec3.reset ();
    this->m_adapters.vec2.reset ();
    this->m_adapters.object.reset ();
}

void ScriptEngine::installBuiltins () {
    if (this->m_builtinsInstalled || !this->m_context) {
	return;
    }

    JSValue result = JS_Eval (
	this->m_context, SCENE_SCRIPT_BUILTINS, strlen (SCENE_SCRIPT_BUILTINS), "<scene-script-builtins>",
	JS_EVAL_TYPE_GLOBAL
    );
    if (JS_IsException (result)) {
	logJSException (this->m_context, "installBuiltins");
    }
    JS_FreeValue (this->m_context, result);
    this->m_builtinsInstalled = true;
}

// ---------------------------------------------------------------------------
// Layer-script API (kept intact for compatibility)
// ---------------------------------------------------------------------------

void ScriptEngine::ensureLayerRegistry () {
    if (this->m_layerRegistryReady || !this->m_context) {
	return;
    }
    JSContext* ctx = this->m_context;
    JSValue globalObj = JS_GetGlobalObject (ctx);
    JS_SetPropertyStr (ctx, globalObj, "__textLayers", JS_NewObject (ctx));
    JS_FreeValue (ctx, globalObj);
    this->m_layerRegistryReady = true;
}

ScriptLayerHandle ScriptEngine::createLayerScript (
    const std::string& scriptSource, std::map<std::string, UserSettingUniquePtr>& initialScriptProps,
    const std::string& initialText
) {
    if (!this->m_context) {
	sLog.error ("ScriptEngine: No JS context available");
	return kInvalidLayerHandle;
    }

    this->ensureLayerRegistry ();

    JSContext* ctx = this->m_context;
    JSValue globalObj = JS_GetGlobalObject (ctx);

    JSValue seedProps = JS_NewObject (ctx);

    for (auto& [name, dynVal] : initialScriptProps) {
	JS_SetPropertyStr (ctx, seedProps, name.c_str (), this->dynamicToJs (*dynVal->value));
    }

    JS_SetPropertyStr (ctx, globalObj, "__layerSeedProps", seedProps);
    JS_SetPropertyStr (ctx, globalObj, "__layerSeedText", JS_NewString (ctx, initialText.c_str ()));

    const ScriptLayerHandle id = this->m_nextLayerId++;

    std::string body = scriptSource;
    size_t pos;
    while ((pos = body.find ("'use strict';")) != std::string::npos) {
	body.erase (pos, 13);
    }
    while ((pos = body.find ("\"use strict\";")) != std::string::npos) {
	body.erase (pos, 13);
    }
    while ((pos = body.find ("export ")) != std::string::npos) {
	body.erase (pos, 7);
    }

    std::ostringstream wrapper;
    wrapper
	<< "(function() {\n"
	<< "  var __id = " << id << ";\n"
	<< "  var __props = Object.assign({}, globalThis.__layerSeedProps || {});\n"
	<< "  var thisLayer = { text: String(globalThis.__layerSeedText || '') };\n"
	<< "  var thisScene = {\n"
	<< "    get time()        { var c = globalThis.__sceneCtx; return c ? c.time : 0; },\n"
	<< "    get currentTime() { var c = globalThis.__sceneCtx; return c ? c.time : 0; },\n"
	<< "    get dt()          { var c = globalThis.__sceneCtx; return c ? c.dt   : 0; },\n"
	<< "    get fps()         { var c = globalThis.__sceneCtx; return c ? c.fps  : 60; },\n"
	<< "  };\n"
	<< "  var engine = {\n"
	<< "    get frametime() { var c = globalThis.__sceneCtx; return c ? c.dt : 0; },\n"
	<< "    get time()      { var c = globalThis.__sceneCtx; return c ? c.time : 0; },\n"
	<< "  };\n"
	<< "  function createScriptProperties() {\n"
	<< "    var builder = {\n"
	<< "      addSlider:   function(o){ if (!(o.name in __props)) __props[o.name] = o.value; return builder; },\n"
	<< "      addCheckbox: function(o){ if (!(o.name in __props)) __props[o.name] = o.value; return builder; },\n"
	<< "      addCombo:    function(o){ if (!(o.name in __props)) __props[o.name] = o.value; return builder; },\n"
	<< "      addColor:    function(o){ if (!(o.name in __props)) __props[o.name] = o.value; return builder; },\n"
	<< "      addText:     function(o){ if (!(o.name in __props)) __props[o.name] = o.value; return builder; },\n"
	<< "      finish:      function(){ return __props; }\n"
	<< "    };\n"
	<< "    return builder;\n"
	<< "  }\n"
	<< body
	<< "\n"
	<< "  globalThis.__textLayers[__id] = {\n"
	<< "    thisLayer: thisLayer,\n"
	<< "    thisScene: thisScene,\n"
	<< "    _init:    (typeof init    === 'function') ? init    : null,\n"
	<< "    _destroy: (typeof destroy === 'function') ? destroy : null,\n"
	<< "    _tick:    (typeof update  === 'function')\n"
	<< "              ? function() {\n"
	<< "                  var r = update(thisLayer.text);\n"
	<< "                  if (typeof r === 'string') thisLayer.text = r;\n"
	<< "                }\n"
	<< "              : null,\n"
	<< "    _scriptProperties: (typeof scriptProperties !== 'undefined') ? scriptProperties : __props\n"
	<< "  };\n"
	<< "})();\n";

    const std::string evalScript = wrapper.str ();
    JSValue result = JS_Eval (ctx, evalScript.c_str (), evalScript.size (), "<layer-script>", JS_EVAL_TYPE_GLOBAL);

    JS_SetPropertyStr (ctx, globalObj, "__layerSeedProps", JS_UNDEFINED);
    JS_SetPropertyStr (ctx, globalObj, "__layerSeedText", JS_UNDEFINED);
    JS_FreeValue (ctx, globalObj);

    if (JS_IsException (result)) {
	logJSException (ctx, "createLayerScript");
	JS_FreeValue (ctx, result);
	return kInvalidLayerHandle;
    }
    JS_FreeValue (ctx, result);

    this->m_layerInitialized[id] = false;
    return id;
}

void ScriptEngine::tickLayer (ScriptLayerHandle handle, double time, double deltaTime, double fps) {
    if (!this->m_context || handle == kInvalidLayerHandle) {
	return;
    }
    JSContext* ctx = this->m_context;
    JSValue globalObj = JS_GetGlobalObject (ctx);

    JSValue sceneCtx = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, sceneCtx, "time", JS_NewFloat64 (ctx, time));
    JS_SetPropertyStr (ctx, sceneCtx, "dt", JS_NewFloat64 (ctx, deltaTime));
    JS_SetPropertyStr (ctx, sceneCtx, "fps", JS_NewFloat64 (ctx, fps));
    JS_SetPropertyStr (ctx, globalObj, "__sceneCtx", sceneCtx);

    JSValue layers = JS_GetPropertyStr (ctx, globalObj, "__textLayers");
    JSValue layerObj = JS_GetPropertyUint32 (ctx, layers, static_cast<uint32_t> (handle));
    JS_FreeValue (ctx, layers);

    if (JS_IsUndefined (layerObj) || JS_IsNull (layerObj)) {
	JS_FreeValue (ctx, layerObj);
	JS_FreeValue (ctx, globalObj);
	return;
    }

    auto callHook = [&] (const char* prop, const char* tag) {
	JSValue fn = JS_GetPropertyStr (ctx, layerObj, prop);
	if (JS_IsFunction (ctx, fn)) {
	    JSValue ret = JS_Call (ctx, fn, layerObj, 0, nullptr);
	    if (JS_IsException (ret)) {
		logJSException (ctx, tag);
	    }
	    JS_FreeValue (ctx, ret);
	}
	JS_FreeValue (ctx, fn);
    };

    auto it = this->m_layerInitialized.find (handle);
    if (it != this->m_layerInitialized.end () && !it->second) {
	callHook ("_init", "layer.init");
	it->second = true;
    }
    callHook ("_tick", "layer.update");

    JS_FreeValue (ctx, layerObj);
    JS_FreeValue (ctx, globalObj);
}

std::string ScriptEngine::layerText (ScriptLayerHandle handle) {
    if (!this->m_context || handle == kInvalidLayerHandle) {
	return {};
    }
    JSContext* ctx = this->m_context;
    JSValue globalObj = JS_GetGlobalObject (ctx);
    JSValue layers = JS_GetPropertyStr (ctx, globalObj, "__textLayers");
    JSValue layerObj = JS_GetPropertyUint32 (ctx, layers, static_cast<uint32_t> (handle));

    std::string result;
    if (!JS_IsUndefined (layerObj) && !JS_IsNull (layerObj)) {
	JSValue thisLayer = JS_GetPropertyStr (ctx, layerObj, "thisLayer");
	JSValue textVal = JS_GetPropertyStr (ctx, thisLayer, "text");
	if (!JS_IsUndefined (textVal) && !JS_IsNull (textVal)) {
	    const char* cstr = JS_ToCString (ctx, textVal);
	    if (cstr) {
		result.assign (cstr);
		JS_FreeCString (ctx, cstr);
	    }
	}
	JS_FreeValue (ctx, textVal);
	JS_FreeValue (ctx, thisLayer);
    }

    JS_FreeValue (ctx, layerObj);
    JS_FreeValue (ctx, layers);
    JS_FreeValue (ctx, globalObj);
    return result;
}

void ScriptEngine::destroyLayer (ScriptLayerHandle handle) {
    if (!this->m_context || handle == kInvalidLayerHandle) {
	return;
    }
    JSContext* ctx = this->m_context;
    JSValue globalObj = JS_GetGlobalObject (ctx);
    JSValue layers = JS_GetPropertyStr (ctx, globalObj, "__textLayers");
    JSValue layerObj = JS_GetPropertyUint32 (ctx, layers, static_cast<uint32_t> (handle));

    if (!JS_IsUndefined (layerObj) && !JS_IsNull (layerObj)) {
	JSValue fn = JS_GetPropertyStr (ctx, layerObj, "_destroy");
	if (JS_IsFunction (ctx, fn)) {
	    JSValue ret = JS_Call (ctx, fn, layerObj, 0, nullptr);
	    if (JS_IsException (ret)) {
		logJSException (ctx, "layer.destroy");
	    }
	    JS_FreeValue (ctx, ret);
	}
	JS_FreeValue (ctx, fn);
    }
    JS_FreeValue (ctx, layerObj);
    JS_FreeValue (ctx, layers);
    JS_FreeValue (ctx, globalObj);

    const std::string delScript = "delete globalThis.__textLayers[" + std::to_string (handle) + "];";
    JSValue delResult = JS_Eval (ctx, delScript.c_str (), delScript.size (), "<layer-destroy>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException (delResult)) {
	logJSException (ctx, "layer.destroy.delete");
    }
    JS_FreeValue (ctx, delResult);

    this->m_layerInitialized.erase (handle);
}

// ---------------------------------------------------------------------------
// Unified SceneScript API
// ---------------------------------------------------------------------------

JSValue ScriptEngine::getOrCreateLayerObject (ScriptableObject& object) {
    const auto it = this->m_layerObjects.find (&object);
    if (it != this->m_layerObjects.end ()) {
	return JS_DupValue (this->m_context, it->second);
    }

    JSValue obj = this->m_adapters.object->instantiate (object);
    this->m_layerObjects.emplace (&object, JS_DupValue (this->m_context, obj));
    return obj;
}

JSValue ScriptEngine::getOrCreateEffectObject (ImageEffect* effect) {
    if (effect == nullptr) {
	return JS_UNDEFINED;
    }

    const auto it = this->m_effectObjects.find (effect);
    if (it != this->m_effectObjects.end ()) {
	return JS_DupValue (this->m_context, it->second);
    }

    JSValue obj = JS_NewObjectClass (this->m_context, this->m_effectClassId);
    JS_SetOpaque (obj, effect);
    defineGetSetProp (this->m_context, obj, "visible", effect_get_visible, effect_set_visible);
    defineGetSetProp (this->m_context, obj, "name", effect_get_name, nullptr);
    defineGetSetProp (this->m_context, obj, "id", effect_get_id, nullptr);
    JS_DefinePropertyValueStr (
	this->m_context, obj, "getAnimation",
	JS_NewCFunction (this->m_context, effect_get_animation, "getAnimation", 1), JS_PROP_ENUMERABLE
    );

    this->m_effectObjects.emplace (effect, JS_DupValue (this->m_context, obj));
    return obj;
}

void ScriptEngine::bindModuleContext (LoadedModule& module) {
    this->m_runningModule = &module;

    JSValue layerVal = module.layer ? this->getOrCreateLayerObject (*module.layer) : JS_UNDEFINED;
    JSValue objVal
	= !JS_IsUndefined (module.thisObject) ? JS_DupValue (this->m_context, module.thisObject)
					      : JS_DupValue (this->m_context, layerVal);

    JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisLayer", layerVal);
    JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisObject", objVal);
}

JSValue ScriptEngine::call (JSValue module, int argc, JSValue argv[], const char* name) {
    if (JS_IsUndefined (module) || JS_IsNull (module)) {
	return JS_UNDEFINED;
    }

    JSValue function = JS_GetPropertyStr (this->m_context, module, name);
    ScopeGuard guard ([&] () { JS_FreeValue (this->m_context, function); });

    if (!JS_IsFunction (this->m_context, function)) {
	return JS_UNDEFINED;
    }

    return JS_Call (this->m_context, function, module, argc, argv);
}

void ScriptEngine::queueModuleInternal (
    const std::string& key, DynamicValue& currentValue, ScriptableObject* layer, JSValue thisObject
) {
    const auto source = currentValue.getScriptSource ();

    if (!source.has_value ()) {
	JS_FreeValue (this->m_context, thisObject);
	return;
    }

    for (const auto& existing : this->m_scriptModules) {
	if (existing->key == key && &existing->value == &currentValue && existing->layer == layer) {
	    JS_FreeValue (this->m_context, thisObject);
	    return;
	}
    }

    const std::string uniqueModuleName = key + "#" + std::to_string (++this->m_nextModuleSeq);

    JSValue compiled = JS_Eval (
	this->m_context, source->c_str (), source->size (), uniqueModuleName.c_str (),
	JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
    );

    if (JS_IsException (compiled)) {
	logJSException (this->m_context, key.c_str ());
	JS_FreeValue (this->m_context, compiled);
	JS_FreeValue (this->m_context, thisObject);
	return;
    }

    auto* modDef = static_cast<JSModuleDef*> (JS_VALUE_GET_PTR (compiled));

    auto mod = std::make_unique<LoadedModule> (
	LoadedModule {
	    .key = key,
	    .layer = layer,
	    .value = currentValue,
	    .module = JS_UNDEFINED,
	    .thisObject = thisObject,
	    .initialized = false,
	    .userPropsApplied = false,
	}
    );

    // Bind running module, thisLayer, and thisObject BEFORE top-level module evaluation
    // so createScriptProperties() and top-level code see the proper context.
    this->bindModuleContext (*mod);

    JSValue evalResult = JS_EvalFunction (this->m_context, compiled);

    if (JS_IsException (evalResult)) {
	logJSException (this->m_context, key.c_str ());
	JS_FreeValue (this->m_context, evalResult);
	JS_FreeValue (this->m_context, mod->thisObject);
	mod->thisObject = JS_UNDEFINED;
	this->m_runningModule = nullptr;
	return;
    }

    if (JS_IsPromise (evalResult) && JS_PromiseState (this->m_context, evalResult) == JS_PROMISE_REJECTED) {
	JSValue reason = JS_PromiseResult (this->m_context, evalResult);
	const char* str = JS_ToCString (this->m_context, reason);
	sLog.error ("ScriptEngine [", key, "]: ", str ? str : "module evaluation rejected");
	if (str) {
	    JS_FreeCString (this->m_context, str);
	}
	JS_FreeValue (this->m_context, reason);
	JS_FreeValue (this->m_context, evalResult);
	JS_FreeValue (this->m_context, mod->thisObject);
	mod->thisObject = JS_UNDEFINED;
	this->m_runningModule = nullptr;
	return;
    }

    JS_FreeValue (this->m_context, evalResult);

    mod->module = JS_GetModuleNamespace (this->m_context, modDef);

    if (JS_IsException (mod->module)) {
	logJSException (this->m_context, key.c_str ());
	JS_FreeValue (this->m_context, mod->module);
	mod->module = JS_UNDEFINED;
	JS_FreeValue (this->m_context, mod->thisObject);
	mod->thisObject = JS_UNDEFINED;
	this->m_runningModule = nullptr;
	return;
    }

    this->m_scriptModules.push_back (std::move (mod));
    this->m_runningModule = nullptr;
}

void ScriptEngine::queueScript (const std::string& key, DynamicValue& currentValue, ScriptableObject& object) {
    this->queueModuleInternal (key, currentValue, &object, JS_UNDEFINED);
}

void ScriptEngine::queueEffectScript (
    const std::string& key, DynamicValue& currentValue, ScriptableObject& layer, ImageEffect* effect
) {
    JSValue effectObj = this->getOrCreateEffectObject (effect);
    this->queueModuleInternal (key, currentValue, &layer, effectObj);
}

void ScriptEngine::unregisterLayer (ScriptableObject* layer) {
    if (layer == nullptr || !this->m_context) {
	return;
    }

    for (auto it = this->m_scriptModules.begin (); it != this->m_scriptModules.end ();) {
	if (*it && (*it)->layer == layer) {
	    if (this->m_runningModule == it->get ()) {
		this->m_runningModule = nullptr;
	    }
	    JS_FreeValue (this->m_context, (*it)->module);
	    JS_FreeValue (this->m_context, (*it)->thisObject);
	    it = this->m_scriptModules.erase (it);
	} else {
	    ++it;
	}
    }

    JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisLayer", JS_UNDEFINED);
    JS_SetPropertyStr (this->m_context, this->m_globalThis, "thisObject", JS_UNDEFINED);

    if (const auto it = this->m_layerObjects.find (layer); it != this->m_layerObjects.end ()) {
	JS_FreeValue (this->m_context, it->second);
	this->m_layerObjects.erase (it);
    }

    if (this->m_runtime) {
	JS_RunGC (this->m_runtime);
    }
}

void ScriptEngine::tick () {
    // Advance audio buffers & pending timers/intervals first
    this->m_engineObject->tick ();

    // Run init() and applyUserProperties() for any newly loaded modules first
    for (size_t i = 0; i < this->m_scriptModules.size (); ++i) {
	auto& mod = *this->m_scriptModules[i];
	if (mod.initialized && mod.userPropsApplied) {
	    continue;
	}

	this->bindModuleContext (mod);
	const bool preserveAlpha = (mod.value.getType () == DynamicValue::Vec4);

	if (!mod.initialized) {
	    mod.initialized = true;
	    JSValue initFn = JS_GetPropertyStr (this->m_context, mod.module, "init");
	    if (JS_IsFunction (this->m_context, initFn)) {
		JSValue arg = this->dynamicToJs (mod.value);
		JSValue result = JS_Call (this->m_context, initFn, mod.module, 1, &arg);
		if (JS_IsException (result)) {
		    logJSException (this->m_context, (mod.key + ".init").c_str ());
		} else if (!JS_IsUndefined (result)) {
		    jsToDynamicValue (this->m_context, result, mod.value, preserveAlpha);
		}
		JS_FreeValue (this->m_context, result);
		JS_FreeValue (this->m_context, arg);
	    }
	    JS_FreeValue (this->m_context, initFn);
	}

	if (!mod.userPropsApplied) {
	    mod.userPropsApplied = true;
	    JSValue applyFn = JS_GetPropertyStr (this->m_context, mod.module, "applyUserProperties");
	    if (JS_IsFunction (this->m_context, applyFn)) {
		JSValue userProps = this->m_engineObject->buildUserPropertiesObject ();
		JSValue result = JS_Call (this->m_context, applyFn, mod.module, 1, &userProps);
		if (JS_IsException (result)) {
		    logJSException (this->m_context, (mod.key + ".applyUserProperties").c_str ());
		}
		JS_FreeValue (this->m_context, result);
		JS_FreeValue (this->m_context, userProps);
	    }
	    JS_FreeValue (this->m_context, applyFn);
	}
    }

    // Dispatch initial MPRIS2 media state once modules are initialized
    if (!this->m_initialMediaDispatched) {
	this->m_initialMediaDispatched = true;
	const auto& media = this->m_mediaSource.getMediaInfo ();
	if (media.available) {
	    this->notifyMediaThumbnail (media, true);
	    this->notifyMediaMetadata (media, true);
	}
    }

    for (size_t i = 0; i < this->m_scriptModules.size (); ++i) {
	auto& mod = *this->m_scriptModules[i];
	this->bindModuleContext (mod);

	const bool preserveAlpha = (mod.value.getType () == DynamicValue::Vec4);

	JSValue updateFn = JS_GetPropertyStr (this->m_context, mod.module, "update");
	if (JS_IsFunction (this->m_context, updateFn)) {
	    JSValue arg = this->dynamicToJs (mod.value);
	    JSValue result = JS_Call (this->m_context, updateFn, mod.module, 1, &arg);
	    if (JS_IsException (result)) {
		logJSException (this->m_context, (mod.key + ".update").c_str ());
	    } else if (!JS_IsUndefined (result)) {
		jsToDynamicValue (this->m_context, result, mod.value, preserveAlpha);
	    }
	    JS_FreeValue (this->m_context, result);
	    JS_FreeValue (this->m_context, arg);
	}
	JS_FreeValue (this->m_context, updateFn);
    }

    JSContext* jobCtx = nullptr;
    while (JS_IsJobPending (this->m_runtime)) {
	if (JS_ExecutePendingJob (this->m_runtime, &jobCtx) < 0) {
	    logJSException (jobCtx ? jobCtx : this->m_context, "pendingJob");
	    break;
	}
    }

    this->m_runningModule = nullptr;
}

void ScriptEngine::dispatchCursorEvent (int objectId, const char* eventName, const glm::vec2& worldPos) {
    if (eventName == nullptr || !this->m_context) {
	return;
    }

    JSContext* ctx = this->m_context;

    DynamicValue worldDyn (glm::vec3 (worldPos.x, worldPos.y, 0.0f));
    const auto* normPos = this->m_scene.getMousePositionNormalized ();
    DynamicValue screenDyn (normPos != nullptr ? *normPos : glm::vec2 (0.0f));

    JSValue eventObj = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, eventObj, "worldPosition", this->m_adapters.vec3->instantiate (worldDyn, true));
    JS_SetPropertyStr (ctx, eventObj, "screenPosition", this->m_adapters.vec2->instantiate (screenDyn, true));

    JSValue args[] = { eventObj };

    for (size_t i = 0; i < this->m_scriptModules.size (); ++i) {
	auto& mod = *this->m_scriptModules[i];
	if (mod.layer == nullptr || mod.layer->getId () != objectId) {
	    continue;
	}

	this->bindModuleContext (mod);
	JSValue result = this->call (mod.module, 1, args, eventName);
	if (JS_IsException (result)) {
	    logJSException (ctx, eventName);
	}
	JS_FreeValue (ctx, result);
    }

    JS_FreeValue (ctx, eventObj);
    this->m_runningModule = nullptr;
}

void ScriptEngine::notifyMediaMetadata (const Media::MediaSource::MediaInfo& media, bool forceAll) {
    if (!this->m_context || !this->m_initialMediaDispatched) {
	return;
    }

    const bool propsChanged = forceAll || media.title != this->m_lastMediaTitle
	|| media.artist != this->m_lastMediaArtist || media.album != this->m_lastMediaAlbum;
    const bool playbackChanged = forceAll || media.playbackState != this->m_lastPlaybackState;
    const bool timelineChanged = forceAll || std::abs (media.position - this->m_lastMediaPosition) > 1e-6
	|| std::abs (media.duration - this->m_lastMediaDuration) > 1e-6;

    if (!propsChanged && !playbackChanged && !timelineChanged) {
	return;
    }

    this->m_lastMediaTitle = media.title;
    this->m_lastMediaArtist = media.artist;
    this->m_lastMediaAlbum = media.album;
    this->m_lastPlaybackState = media.playbackState;
    this->m_lastMediaPosition = media.position;
    this->m_lastMediaDuration = media.duration;

    JSContext* ctx = this->m_context;

    JSValue propertiesEvent = JS_UNDEFINED;
    if (propsChanged) {
	propertiesEvent = JS_NewObject (ctx);
	JS_SetPropertyStr (ctx, propertiesEvent, "title", JS_NewString (ctx, media.title.c_str ()));
	JS_SetPropertyStr (ctx, propertiesEvent, "artist", JS_NewString (ctx, media.artist.c_str ()));
	JS_SetPropertyStr (ctx, propertiesEvent, "albumTitle", JS_NewString (ctx, media.album.c_str ()));
    }

    JSValue playbackEvent = JS_UNDEFINED;
    if (playbackChanged) {
	playbackEvent = JS_NewObject (ctx);
	JS_SetPropertyStr (ctx, playbackEvent, "state", JS_NewInt32 (ctx, media.playbackState));
    }

    JSValue mediaTimelineEvent = JS_UNDEFINED;
    if (timelineChanged) {
	mediaTimelineEvent = JS_NewObject (ctx);
	JS_SetPropertyStr (ctx, mediaTimelineEvent, "position", JS_NewFloat64 (ctx, media.position));
	JS_SetPropertyStr (ctx, mediaTimelineEvent, "duration", JS_NewFloat64 (ctx, media.duration));
    }

    auto callAndFree = [&] (LoadedModule& mod, JSValue& eventObj, const char* hook) {
	JSValue args[] = { eventObj };
	JSValue res = this->call (mod.module, 1, args, hook);
	if (JS_IsException (res)) {
	    logJSException (ctx, hook);
	}
	JS_FreeValue (ctx, res);
    };

    for (size_t i = 0; i < this->m_scriptModules.size (); ++i) {
	auto& mod = *this->m_scriptModules[i];
	this->bindModuleContext (mod);
	if (propsChanged) {
	    callAndFree (mod, propertiesEvent, "mediaPropertiesChanged");
	}
	if (playbackChanged) {
	    callAndFree (mod, playbackEvent, "mediaPlaybackChanged");
	}
	if (timelineChanged) {
	    callAndFree (mod, mediaTimelineEvent, "mediaTimelineChanged");
	}
    }

    if (propsChanged) {
	JS_FreeValue (ctx, propertiesEvent);
    }
    if (playbackChanged) {
	JS_FreeValue (ctx, playbackEvent);
    }
    if (timelineChanged) {
	JS_FreeValue (ctx, mediaTimelineEvent);
    }

    this->m_runningModule = nullptr;
}

void ScriptEngine::notifyMediaThumbnail (const Media::MediaSource::MediaInfo& media, bool force) {
    if (!this->m_context || !this->m_initialMediaDispatched) {
	return;
    }

    bool hasThumbnail = false;
    if (media.url.has_value ()) {
	try {
	    const auto tex = this->m_scene.getContext ().resolveTexture ("$mediaThumbnail");
	    hasThumbnail = (tex != nullptr && tex->isReady ());
	} catch (...) {
	    hasThumbnail = false;
	}
    }

    if (!force && hasThumbnail == this->m_lastHasThumbnail && media.url == this->m_lastThumbnailUrl) {
	return;
    }

    this->m_lastHasThumbnail = hasThumbnail;
    this->m_lastThumbnailUrl = media.url;

    JSContext* ctx = this->m_context;

    DynamicValue primaryColorValue (glm::vec3 (0.12f, 0.12f, 0.12f));
    DynamicValue secondaryColorValue (glm::vec3 (0.0f, 0.0f, 0.0f));
    DynamicValue tertiaryColorValue (glm::vec3 (0.25f, 0.25f, 0.25f));
    DynamicValue highContrastColorValue (glm::vec3 (1.0f, 1.0f, 1.0f));

    JSValue primaryColor = this->m_adapters.vec3->instantiate (primaryColorValue, true);
    JSValue secondaryColor = this->m_adapters.vec3->instantiate (secondaryColorValue, true);
    JSValue tertiaryColor = this->m_adapters.vec3->instantiate (tertiaryColorValue, true);
    JSValue highContrastColor = this->m_adapters.vec3->instantiate (highContrastColorValue, true);

    JSValue mediaThumbnailEvent = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, mediaThumbnailEvent, "hasThumbnail", JS_NewBool (ctx, hasThumbnail));
    JS_SetPropertyStr (ctx, mediaThumbnailEvent, "primaryColor", primaryColor);
    JS_SetPropertyStr (ctx, mediaThumbnailEvent, "secondaryColor", secondaryColor);
    JS_SetPropertyStr (ctx, mediaThumbnailEvent, "tertiaryColor", tertiaryColor);
    JS_SetPropertyStr (ctx, mediaThumbnailEvent, "highContrastColor", highContrastColor);

    JSValue mediaThumbnailArgs[] = { mediaThumbnailEvent };

    for (size_t i = 0; i < this->m_scriptModules.size (); ++i) {
	auto& mod = *this->m_scriptModules[i];
	this->bindModuleContext (mod);
	JSValue res = this->call (mod.module, 1, mediaThumbnailArgs, "mediaThumbnailChanged");
	if (JS_IsException (res)) {
	    logJSException (ctx, "mediaThumbnailChanged");
	}
	JS_FreeValue (ctx, res);
    }

    JS_FreeValue (ctx, mediaThumbnailEvent);
    this->m_runningModule = nullptr;
}
