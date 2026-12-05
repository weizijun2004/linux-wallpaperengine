#include "ScriptableObjectAdapter.h"

#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include "WallpaperEngine/Data/Model/Object.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Render/Objects/CImage.h"
#include "WallpaperEngine/Render/Objects/CSound.h"
#include "WallpaperEngine/Render/Objects/CText.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"
#include "WallpaperEngine/Scripting/ScriptEngine.h"
#include "WallpaperEngine/Scripting/ScriptableObject.h"

using namespace WallpaperEngine::Data::Model;
using namespace WallpaperEngine::Data::Utils;
using namespace WallpaperEngine::Render::Objects;
using namespace WallpaperEngine::Scripting::Adapters;

#define SCRIPTABLE_OPAQUE_MAGIC 0xdeadbeef

namespace {
struct OpaqueScriptableObjectAdapter {
    unsigned int magic;
    ScriptableObjectAdapter& adapter;
    WallpaperEngine::Scripting::ScriptableObject& object;
    JSValue customProps;
};

struct AnimationControlState {
    CImage* image = nullptr;
    int puppetLayerIndex = -1;
    ImageAnimationLayer* layer = nullptr;
    TimelineAnimation* timeline = nullptr;
    bool playing = false;
    double frame = 0.0;
    float fallbackRate = 1.0f;
    float fallbackBlend = 1.0f;
    bool fallbackVisible = false;
};

std::string canonicalPropertyName (const std::string_view name) {
    if (name == "pointsize") {
	return "pointSize";
    }
    if (name == "maxwidth") {
	return "maxWidth";
    }
    if (name == "parallaxdepth") {
	return "parallaxDepth";
    }
    return std::string (name);
}

DynamicValue* resolveCppProperty (WallpaperEngine::Scripting::ScriptableObject& obj, const std::string& canonical) {
    const auto& props = obj.getProperties ();
    if (const auto it = props.find (canonical); it != props.end ()) {
	return &it->second.value;
    }

    if (canonical == "maxWidth" && obj.getObject ().is<Text> ()) {
	const auto* textData = obj.getObject ().as<Text> ();
	if (textData->maxWidth && textData->maxWidth->value) {
	    return textData->maxWidth->value.get ();
	}
    }

    return nullptr;
}

OpaqueScriptableObjectAdapter* getOpaqueLayer (JSValueConst obj_val) {
    JSClassID classId = 0;
    auto* container = static_cast<OpaqueScriptableObjectAdapter*> (JS_GetAnyOpaque (obj_val, &classId));
    if (!container || container->magic != SCRIPTABLE_OPAQUE_MAGIC) {
	return nullptr;
    }
    return container;
}

AnimationControlState* getAnimationState (JSValueConst obj_val) {
    JSClassID classId = 0;
    return static_cast<AnimationControlState*> (JS_GetAnyOpaque (obj_val, &classId));
}

void animation_finalizer (JSRuntime* rt, JSValueConst val) { delete getAnimationState (val); }

JSValue animation_play (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val)) {
	state->playing = true;
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->playPuppetLayer (static_cast<size_t> (state->puppetLayerIndex));
	}
	if (state->timeline) {
	    state->timeline->play ();
	}
	if (state->layer && state->layer->visible && state->layer->visible->value) {
	    state->layer->visible->value->update (true, DynamicValue::UpdateSource::Script);
	} else {
	    state->fallbackVisible = true;
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_pause (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val)) {
	state->playing = false;
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->pausePuppetLayer (static_cast<size_t> (state->puppetLayerIndex));
	}
	if (state->timeline) {
	    state->timeline->pause ();
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_stop (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val)) {
	state->playing = false;
	state->frame = 0.0;
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->stopPuppetLayer (static_cast<size_t> (state->puppetLayerIndex));
	}
	if (state->timeline) {
	    state->timeline->stop ();
	}
	if (state->layer && state->layer->visible && state->layer->visible->value) {
	    state->layer->visible->value->update (false, DynamicValue::UpdateSource::Script);
	} else {
	    state->fallbackVisible = false;
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_isPlaying (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (!state) {
	return JS_FALSE;
    }
    if (state->image && state->puppetLayerIndex >= 0) {
	return JS_NewBool (ctx, state->image->isPuppetLayerPlaying (static_cast<size_t> (state->puppetLayerIndex)));
    }
    if (state->timeline) {
	return JS_NewBool (ctx, state->timeline->isPlaying ());
    }
    const bool visible = (state->layer && state->layer->visible && state->layer->visible->value)
	? state->layer->visible->value->getBool ()
	: state->fallbackVisible;
    return JS_NewBool (ctx, state->playing && visible);
}

JSValue animation_getFrame (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (!state) {
	return JS_NewFloat64 (ctx, 0.0);
    }
    if (state->image && state->puppetLayerIndex >= 0) {
	return JS_NewFloat64 (ctx, state->image->getPuppetLayerFrame (static_cast<size_t> (state->puppetLayerIndex)));
    }
    if (state->timeline) {
	return JS_NewFloat64 (ctx, state->timeline->getFrame ());
    }
    return JS_NewFloat64 (ctx, state->frame);
}

JSValue animation_setFrame (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val); state && argc >= 1 && JS_IsNumber (argv[0])) {
	double f = 0.0;
	JS_ToFloat64 (ctx, &f, argv[0]);
	state->frame = f;
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->setPuppetLayerFrame (static_cast<size_t> (state->puppetLayerIndex), static_cast<float> (f));
	}
	if (state->timeline) {
	    state->timeline->setFrame (static_cast<float> (f));
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_get_rate (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (!state) {
	return JS_NewFloat64 (ctx, 1.0);
    }
    if (state->image && state->puppetLayerIndex >= 0) {
	return JS_NewFloat64 (ctx, state->image->getPuppetLayerRate (static_cast<size_t> (state->puppetLayerIndex)));
    }
    if (state->timeline) {
	return JS_NewFloat64 (ctx, state->timeline->getRate ());
    }
    if (state->layer && state->layer->rate && state->layer->rate->value) {
	return JS_NewFloat64 (ctx, state->layer->rate->value->getFloat ());
    }
    return JS_NewFloat64 (ctx, state->fallbackRate);
}

JSValue animation_set_rate (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val); state && argc >= 1 && JS_IsNumber (argv[0])) {
	double v = 1.0;
	JS_ToFloat64 (ctx, &v, argv[0]);
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->setPuppetLayerRate (static_cast<size_t> (state->puppetLayerIndex), static_cast<float> (v));
	}
	if (state->timeline) {
	    state->timeline->setRate (static_cast<float> (v));
	}
	if (state->layer && state->layer->rate && state->layer->rate->value) {
	    state->layer->rate->value->update (static_cast<float> (v), DynamicValue::UpdateSource::Script);
	} else {
	    state->fallbackRate = static_cast<float> (v);
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_get_blend (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (!state) {
	return JS_NewFloat64 (ctx, 1.0);
    }
    if (state->image && state->puppetLayerIndex >= 0) {
	return JS_NewFloat64 (ctx, state->image->getPuppetLayerBlend (static_cast<size_t> (state->puppetLayerIndex)));
    }
    if (state->layer && state->layer->blend && state->layer->blend->value) {
	return JS_NewFloat64 (ctx, state->layer->blend->value->getFloat ());
    }
    return JS_NewFloat64 (ctx, state->fallbackBlend);
}

JSValue animation_set_blend (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val); state && argc >= 1 && JS_IsNumber (argv[0])) {
	double v = 1.0;
	JS_ToFloat64 (ctx, &v, argv[0]);
	if (state->image && state->puppetLayerIndex >= 0) {
	    state->image->setPuppetLayerBlend (static_cast<size_t> (state->puppetLayerIndex), static_cast<float> (v));
	}
	if (state->layer && state->layer->blend && state->layer->blend->value) {
	    state->layer->blend->value->update (static_cast<float> (v), DynamicValue::UpdateSource::Script);
	} else {
	    state->fallbackBlend = static_cast<float> (v);
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_get_visible (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (!state) {
	return JS_FALSE;
    }
    if (state->image && state->puppetLayerIndex >= 0) {
	return JS_NewBool (ctx, state->image->isPuppetLayerVisible (static_cast<size_t> (state->puppetLayerIndex)));
    }
    if (state->layer && state->layer->visible && state->layer->visible->value) {
	return JS_NewBool (ctx, state->layer->visible->value->getBool ());
    }
    return JS_NewBool (ctx, state->fallbackVisible);
}

JSValue animation_set_visible (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (auto* state = getAnimationState (this_val); state && argc >= 1) {
	const int b = JS_ToBool (ctx, argv[0]);
	if (b >= 0) {
	    if (state->image && state->puppetLayerIndex >= 0) {
		state->image->setPuppetLayerVisible (static_cast<size_t> (state->puppetLayerIndex), b != 0);
	    }
	    if (state->layer && state->layer->visible && state->layer->visible->value) {
		state->layer->visible->value->update (b != 0, DynamicValue::UpdateSource::Script);
	    } else {
		state->fallbackVisible = (b != 0);
	    }
	}
    }
    return JS_UNDEFINED;
}

JSValue animation_get_name (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    const auto* state = getAnimationState (this_val);
    if (state && state->layer) {
	return JS_NewString (ctx, state->layer->name.c_str ());
    }
    if (state && state->timeline) {
	return JS_NewString (ctx, state->timeline->name.c_str ());
    }
    return JS_NewString (ctx, "");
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

JSValue createAnimationControlObject (
    JSContext* ctx, JSClassID classId, CImage* image, int puppetIdx, ImageAnimationLayer* layer,
    TimelineAnimation* timeline
) {
    JSValue obj = JS_NewObjectClass (ctx, classId);
    auto* state = new AnimationControlState {
	.image = image,
	.puppetLayerIndex = puppetIdx,
	.layer = layer,
	.timeline = timeline,
	.playing = (layer && layer->visible && layer->visible->value)
	    ? layer->visible->value->getBool ()
	    : (timeline ? timeline->isPlaying () : false),
	.frame = timeline ? timeline->getFrame () : 0.0,
    };
    JS_SetOpaque (obj, state);

    JS_DefinePropertyValueStr (ctx, obj, "play", JS_NewCFunction (ctx, animation_play, "play", 0), JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (
	ctx, obj, "pause", JS_NewCFunction (ctx, animation_pause, "pause", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (ctx, obj, "stop", JS_NewCFunction (ctx, animation_stop, "stop", 0), JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (
	ctx, obj, "isPlaying", JS_NewCFunction (ctx, animation_isPlaying, "isPlaying", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, obj, "getFrame", JS_NewCFunction (ctx, animation_getFrame, "getFrame", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, obj, "setFrame", JS_NewCFunction (ctx, animation_setFrame, "setFrame", 1), JS_PROP_ENUMERABLE
    );
    defineGetSetProp (ctx, obj, "rate", animation_get_rate, animation_set_rate);
    defineGetSetProp (ctx, obj, "blend", animation_get_blend, animation_set_blend);
    defineGetSetProp (ctx, obj, "visible", animation_get_visible, animation_set_visible);
    defineGetSetProp (ctx, obj, "name", animation_get_name, nullptr);

    return obj;
}

JSValue layer_play (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (const auto* container = getOpaqueLayer (this_val); container && container->object.is<CSound> ()) {
	container->object.as<CSound> ()->play ();
    }
    return JS_UNDEFINED;
}

JSValue layer_pause (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (const auto* container = getOpaqueLayer (this_val); container && container->object.is<CSound> ()) {
	container->object.as<CSound> ()->pause ();
    }
    return JS_UNDEFINED;
}

JSValue layer_stop (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (const auto* container = getOpaqueLayer (this_val); container && container->object.is<CSound> ()) {
	container->object.as<CSound> ()->stop ();
    }
    return JS_UNDEFINED;
}

JSValue layer_isPlaying (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (const auto* container = getOpaqueLayer (this_val); container && container->object.is<CSound> ()) {
	return JS_NewBool (ctx, container->object.as<CSound> ()->isPlaying ());
    }
    return JS_FALSE;
}

JSValue layer_getEffect (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = getOpaqueLayer (this_val);
    if (!container || argc < 1 || !container->object.is<CImage> ()) {
	return JS_NULL;
    }

    const auto& effects = container->object.as<CImage> ()->getImage ().effects;
    ImageEffect* found = nullptr;

    if (JS_IsNumber (argv[0])) {
	int idx = -1;
	JS_ToInt32 (ctx, &idx, argv[0]);
	if (idx >= 0 && static_cast<size_t> (idx) < effects.size ()) {
	    found = effects[static_cast<size_t> (idx)].get ();
	}
    } else if (JS_IsString (argv[0])) {
	const char* name = JS_ToCString (ctx, argv[0]);
	if (name != nullptr) {
	    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });
	    for (const auto& eff : effects) {
		if (eff->name == name || (eff->effect && eff->effect->name == name)) {
		    found = eff.get ();
		    break;
		}
	    }
	}
    }

    if (found == nullptr) {
	return JS_NULL;
    }

    return container->adapter.getEngine ().getOrCreateEffectObject (found);
}

JSValue layer_getAnimation (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = getOpaqueLayer (this_val);
    if (!container) {
	return JS_NULL;
    }

    CImage* image = container->object.is<CImage> () ? container->object.as<CImage> () : nullptr;
    int puppetIdx = -1;
    ImageAnimationLayer* found = nullptr;
    TimelineAnimation* timeline = nullptr;

    std::string queryName;
    int queryIdx = -1;
    if (argc >= 1 && JS_IsNumber (argv[0])) {
	JS_ToInt32 (ctx, &queryIdx, argv[0]);
    } else if (argc >= 1 && JS_IsString (argv[0])) {
	const char* s = JS_ToCString (ctx, argv[0]);
	if (s != nullptr) {
	    queryName = s;
	    JS_FreeCString (ctx, s);
	}
    }

    // 1. Check puppet animation layers on CImage
    if (image != nullptr) {
	const auto& layers = image->getImage ().animationLayers;
	if (argc == 0 && !layers.empty ()) {
	    puppetIdx = 0;
	    found = layers[0].get ();
	} else if (queryIdx >= 0 && static_cast<size_t> (queryIdx) < layers.size ()) {
	    puppetIdx = queryIdx;
	    found = layers[static_cast<size_t> (queryIdx)].get ();
	} else if (!queryName.empty ()) {
	    puppetIdx = image->findPuppetLayer (queryName);
	    if (puppetIdx >= 0 && static_cast<size_t> (puppetIdx) < layers.size ()) {
		found = layers[static_cast<size_t> (puppetIdx)].get ();
	    }
	}
    }

    // 2. Fallback: check running module's own TimelineAnimation or layer/effect property TimelineAnimations
    if (found == nullptr) {
	if (auto* running = container->adapter.getEngine ().getRunningModule ()) {
	    if (auto* tl = running->value.getTimelineAnimation ()) {
		if (queryName.empty () || tl->name == queryName) {
		    timeline = tl;
		}
	    }
	}
	if (timeline == nullptr) {
	    for (const auto& [k, entry] : container->object.getProperties ()) {
		if (auto* tl = entry.value.getTimelineAnimation ()) {
		    if (queryName.empty () || tl->name == queryName || k == queryName) {
			timeline = tl;
			break;
		    }
		}
	    }
	}
	if (timeline == nullptr && image != nullptr) {
	    for (const auto& eff : image->getImage ().effects) {
		for (const auto& passOvr : eff->passOverrides) {
		    for (const auto& [cn, setting] : passOvr->constants) {
			if (setting && setting->value) {
			    if (auto* tl = setting->value->getTimelineAnimation ()) {
				if (queryName.empty () || tl->name == queryName || cn == queryName) {
				    timeline = tl;
				    break;
				}
			    }
			}
		    }
		    if (timeline != nullptr) {
			break;
		    }
		}
		if (timeline != nullptr) {
		    break;
		}
	    }
	}
    }

    return createAnimationControlObject (
	ctx, container->adapter.getAnimationClassId (), image, puppetIdx, found, timeline
    );
}

JSValue layer_getParent (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = getOpaqueLayer (this_val);
    if (!container || !container->object.getObject ().parent.has_value ()) {
	return JS_NULL;
    }

    const int parentId = *container->object.getObject ().parent;
    const auto* parentObj = container->object.getScene ().getObject (parentId);
    if (parentObj == nullptr || !parentObj->is<WallpaperEngine::Scripting::ScriptableObject> ()) {
	return JS_NULL;
    }

    return container->adapter.getEngine ().getOrCreateLayerObject (
	const_cast<WallpaperEngine::Scripting::ScriptableObject&> (
	    *parentObj->as<WallpaperEngine::Scripting::ScriptableObject> ()
	)
    );
}
} // namespace

void scriptableobject_finalizer (JSRuntime* rt, JSValueConst val);
void scriptableobject_gc_mark (JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func);

JSValue scriptableobject_property_get (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver) {
    auto* container = getOpaqueLayer (obj_val);

    if (!container) {
	return JS_EXCEPTION;
    }

    const char* name = JS_AtomToCString (ctx, atom);

    if (name == nullptr) {
	return JS_EXCEPTION;
    }

    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });

    if (strcmp (name, "name") == 0) {
	return JS_NewString (ctx, container->object.getObject ().name.c_str ());
    }
    if (strcmp (name, "id") == 0) {
	return JS_NewInt32 (ctx, container->object.getId ());
    }
    if (strcmp (name, "size") == 0) {
	if (container->object.is<CImage> ()) {
	    DynamicValue sizeVal (container->object.as<CImage> ()->getSize ());
	    return container->adapter.getEngine ().getAdapters ().vec2->instantiate (sizeVal, true);
	}
	if (container->object.getObject ().is<Text> ()) {
	    DynamicValue sizeVal (container->object.getObject ().as<Text> ()->size);
	    return container->adapter.getEngine ().getAdapters ().vec2->instantiate (sizeVal, true);
	}
    }
    if (strcmp (name, "solid") == 0 && container->object.is<CImage> ()) {
	return JS_NewBool (ctx, container->object.as<CImage> ()->getImage ().solid);
    }

    const std::string canonical = canonicalPropertyName (name);
    if (DynamicValue* property = resolveCppProperty (container->object, canonical); property != nullptr) {
	return container->adapter.getEngine ().dynamicToJs (*property);
    }

    if (!JS_IsUndefined (container->customProps) && JS_HasProperty (ctx, container->customProps, atom) > 0) {
	return JS_GetProperty (ctx, container->customProps, atom);
    }

    JSValue proto = JS_GetPrototype (ctx, obj_val);
    JSValue protoProp = JS_GetProperty (ctx, proto, atom);
    JS_FreeValue (ctx, proto);
    return protoProp;
}

int scriptableobject_property_set (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
) {
    auto* container = getOpaqueLayer (obj_val);

    if (!container) {
	return -1;
    }

    const char* name = JS_AtomToCString (ctx, atom);

    if (name == nullptr) {
	return -1;
    }

    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });

    const std::string canonical = canonicalPropertyName (name);
    if (DynamicValue* property = resolveCppProperty (container->object, canonical); property != nullptr) {
	if (canonical == "text") {
	    const char* str = JS_ToCString (ctx, val);
	    property->update (str ? std::string (str) : std::string {}, DynamicValue::UpdateSource::Script);
	    if (str != nullptr) {
		JS_FreeCString (ctx, str);
	    }
	    return 1;
	}

	const bool preserveAlpha = (canonical == "color" && property->getType () == DynamicValue::Vec4);
	WallpaperEngine::Scripting::ScriptEngine::jsToDynamicValue (ctx, val, *property, preserveAlpha);
	return 1;
    }

    if (!JS_IsUndefined (container->customProps)) {
	JS_SetProperty (ctx, container->customProps, atom, JS_DupValue (ctx, val));
    }

    return 1;
}

ScriptableObjectAdapter::ScriptableObjectAdapter (ScriptEngine& engine, std::string name) :
    ObjectAdapter (engine),
    m_exoticMethods (
	{
	    .get_property = scriptableobject_property_get,
	    .set_property = scriptableobject_property_set,
	}
    ),
    m_name (std::move (name)) {
    this->registerType (
	{
	    .class_name = m_name.c_str (),
	    .finalizer = scriptableobject_finalizer,
	    .gc_mark = scriptableobject_gc_mark,
	    .exotic = &m_exoticMethods,
	}
    );

    JSContext* ctx = this->m_engine.getContext ();

    this->m_animationDefinition = {
	.class_name = "IAnimationLayer",
	.finalizer = animation_finalizer,
    };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_animationClassId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_animationClassId, &this->m_animationDefinition);

    this->m_prototype = JS_NewObject (ctx);
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "play", JS_NewCFunction (ctx, layer_play, "play", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "pause", JS_NewCFunction (ctx, layer_pause, "pause", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "stop", JS_NewCFunction (ctx, layer_stop, "stop", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "isPlaying", JS_NewCFunction (ctx, layer_isPlaying, "isPlaying", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "getEffect", JS_NewCFunction (ctx, layer_getEffect, "getEffect", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "getAnimation", JS_NewCFunction (ctx, layer_getAnimation, "getAnimation", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "getAnimationLayer", JS_NewCFunction (ctx, layer_getAnimation, "getAnimationLayer", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_prototype, "getParent", JS_NewCFunction (ctx, layer_getParent, "getParent", 0), JS_PROP_ENUMERABLE
    );

    JS_SetClassProto (ctx, this->m_classId, JS_DupValue (ctx, this->m_prototype));
}

void ScriptableObjectAdapter::releasePrototype () {
    if (!JS_IsUndefined (this->m_prototype) && this->m_engine.getContext () != nullptr) {
	JS_FreeValue (this->m_engine.getContext (), this->m_prototype);
	this->m_prototype = JS_UNDEFINED;
    }
}

ScriptableObjectAdapter::~ScriptableObjectAdapter () { this->releasePrototype (); }

JSValue ScriptableObjectAdapter::instantiate (ScriptableObject& object) {
    JSValue result = this->ObjectAdapter::instantiate (object);
    JS_SetOpaque (
	result,
	new OpaqueScriptableObjectAdapter {
	    .magic = SCRIPTABLE_OPAQUE_MAGIC,
	    .adapter = *this,
	    .object = object,
	    .customProps = JS_NewObject (this->m_engine.getContext ()),
	}
    );

    return result;
}

void scriptableobject_gc_mark (JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    JSClassID classId = 0;
    const auto* container = static_cast<OpaqueScriptableObjectAdapter*> (JS_GetAnyOpaque (val, &classId));
    if (container == nullptr || container->magic != SCRIPTABLE_OPAQUE_MAGIC) {
	return;
    }
    if (!JS_IsUndefined (container->customProps)) {
	JS_MarkValue (rt, container->customProps, mark_func);
    }
}

void scriptableobject_finalizer (JSRuntime* rt, JSValueConst val) {
    JSClassID classId = 0;

    const auto* container = static_cast<OpaqueScriptableObjectAdapter*> (JS_GetAnyOpaque (val, &classId));

    if (container == nullptr || container->magic != SCRIPTABLE_OPAQUE_MAGIC) {
	return;
    }

    if (!JS_IsUndefined (container->customProps)) {
	JS_FreeValueRT (rt, container->customProps);
    }

    delete container;
}

JSValue ScriptableObjectAdapter::instantiate (DynamicValue& value) {
    throw std::runtime_error ("Cannot create a ScriptableObject instance from a DynamicValue");
}
