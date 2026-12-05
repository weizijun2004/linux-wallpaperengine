#include "SceneObject.h"

#include "Adapters/ScriptableObjectAdapter.h"
#include "ScriptEngine.h"
#include "ScriptableObject.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using namespace WallpaperEngine;
using namespace WallpaperEngine::Scripting;

namespace {
SceneObject* get_opaque (JSValueConst this_val) {
    JSClassID classId = 0;
    return static_cast<SceneObject*> (JS_GetAnyOpaque (this_val, &classId));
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

JSValue get_bloom (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewBool (ctx, container->getScene ().getScene ().camera.bloom.enabled->value->getBool ());
}

JSValue get_bloomstrength (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.bloom.strength->value->getFloat ());
}

JSValue get_bloomthreshold (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.bloom.threshold->value->getFloat ());
}

JSValue get_clearenabled (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_TRUE;
}

JSValue get_clearcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return container->getEngine ().getAdapters ().vec3->instantiate (
	*container->getScene ().getScene ().colors.clear->value
    );
}

JSValue get_ambientcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return container->getEngine ().getAdapters ().vec3->instantiate (
	*container->getScene ().getScene ().colors.ambient->value
    );
}

JSValue get_skylightcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return container->getEngine ().getAdapters ().vec3->instantiate (
	*container->getScene ().getScene ().colors.skylight->value
    );
}

JSValue get_fov (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.projection.fov->value->getFloat ());
}

JSValue get_nearz (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.projection.nearz->value->getFloat ());
}

JSValue get_farz (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.projection.farz->value->getFloat ());
}

JSValue get_camerafade (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewBool (ctx, container->getScene ().getScene ().camera.fade->value->getBool ());
}

JSValue get_camerashake (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewBool (ctx, container->getScene ().getScene ().camera.shake.enabled->value->getBool ());
}

JSValue get_camerashakespeed (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.shake.speed->value->getFloat ());
}

JSValue get_camerashakeamplitude (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.shake.amplitude->value->getFloat ());
}

JSValue get_camerashakeroughness (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.shake.roughness->value->getFloat ());
}

JSValue get_cameraparallax (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewBool (ctx, container->getScene ().getScene ().camera.parallax.enabled->value->getBool ());
}

JSValue get_cameraparallaxamount (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.parallax.amount->value->getFloat ());
}

JSValue get_cameraparallaxdelay (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.parallax.delay->value->getFloat ());
}

JSValue get_cameraparallaxmouseinfluence (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);

    return JS_NewFloat64 (ctx, container->getScene ().getScene ().camera.parallax.mouseInfluence->value->getFloat ());
}

JSValue get_scene_time (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    return JS_NewFloat64 (ctx, container->getScene ().getTime ());
}

JSValue get_scene_dt (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    return JS_NewFloat64 (ctx, container->getScene ().getDeltaTime ());
}

JSValue get_scene_fps (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    return JS_NewFloat64 (ctx, container->getScene ().getFps ());
}

JSValue get_layer (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_NULL;
    }

    auto* container = get_opaque (this_val);
    if (!container) {
	return JS_NULL;
    }

    JSValue layer = argv[0];

    if (JS_IsNumber (layer)) {
	int id = 0;
	JS_ToInt32 (ctx, &id, layer);

	const auto* object = container->getScene ().getObject (id);
	if (object == nullptr || !object->is<ScriptableObject> ()) {
	    return JS_NULL;
	}

	return container->getEngine ().getOrCreateLayerObject (
	    const_cast<ScriptableObject&> (*object->as<ScriptableObject> ())
	);
    } else if (JS_IsString (layer)) {
	const char* result = JS_ToCString (ctx, layer);
	if (result == nullptr) {
	    return JS_NULL;
	}

	ScopeGuard guard ([&] { JS_FreeCString (ctx, result); });

	for (auto* object : container->getScene ().getObjectsByRenderOrder ()) {
	    if (object->getObject ().name != result) {
		continue;
	    }
	    if (!object->is<ScriptableObject> ()) {
		continue;
	    }

	    return container->getEngine ().getOrCreateLayerObject (*object->as<ScriptableObject> ());
	}
    }

    return JS_NULL;
}

JSValue get_layer_index (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1) {
	return JS_NewInt32 (ctx, -1);
    }

    const auto& objs = container->getScene ().getObjectsByRenderOrder ();

    if (JS_IsNumber (argv[0])) {
	int id = 0;
	JS_ToInt32 (ctx, &id, argv[0]);
	for (size_t i = 0; i < objs.size (); ++i) {
	    if (objs[i]->getId () == id) {
		return JS_NewInt32 (ctx, static_cast<int32_t> (i));
	    }
	}
	return JS_NewInt32 (ctx, -1);
    }

    if (JS_IsString (argv[0])) {
	const char* name = JS_ToCString (ctx, argv[0]);
	if (name == nullptr) {
	    return JS_NewInt32 (ctx, -1);
	}
	ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });
	for (size_t i = 0; i < objs.size (); ++i) {
	    if (objs[i]->getObject ().name == name) {
		return JS_NewInt32 (ctx, static_cast<int32_t> (i));
	    }
	}
	return JS_NewInt32 (ctx, -1);
    }

    if (JS_IsObject (argv[0])) {
	JSValue idVal = JS_GetPropertyStr (ctx, argv[0], "id");
	ScopeGuard guard ([&] { JS_FreeValue (ctx, idVal); });
	if (JS_IsNumber (idVal)) {
	    int id = 0;
	    JS_ToInt32 (ctx, &id, idVal);
	    for (size_t i = 0; i < objs.size (); ++i) {
		if (objs[i]->getId () == id) {
		    return JS_NewInt32 (ctx, static_cast<int32_t> (i));
		}
	    }
	}
    }

    return JS_NewInt32 (ctx, -1);
}

JSValue get_layer_count (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    if (!container) {
	return JS_NewInt32 (ctx, 0);
    }
    return JS_NewInt32 (ctx, static_cast<int32_t> (container->getScene ().getObjectsByRenderOrder ().size ()));
}

JSValue get_layer_at_index (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1 || !JS_IsNumber (argv[0])) {
	return JS_NULL;
    }

    int idx = -1;
    JS_ToInt32 (ctx, &idx, argv[0]);

    const auto& objs = container->getScene ().getObjectsByRenderOrder ();
    if (idx < 0 || static_cast<size_t> (idx) >= objs.size ()) {
	return JS_NULL;
    }

    auto* object = objs[static_cast<size_t> (idx)];
    if (!object->is<ScriptableObject> ()) {
	return JS_NULL;
    }

    return container->getEngine ().getOrCreateLayerObject (*object->as<ScriptableObject> ());
}

JSValue enumerate_layers (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    JSValue arr = JS_NewArray (ctx);
    if (!container) {
	return arr;
    }

    uint32_t outIdx = 0;
    for (auto* object : container->getScene ().getObjectsByRenderOrder ()) {
	if (!object->is<ScriptableObject> ()) {
	    continue;
	}
	JS_SetPropertyUint32 (
	    ctx, arr, outIdx++, container->getEngine ().getOrCreateLayerObject (*object->as<ScriptableObject> ())
	);
    }

    return arr;
}

JSValue sort_layer (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    sLog.debug ("SceneObject::sortLayer called (runtime render order mutation not yet implemented)");
    return JS_UNDEFINED;
}

JSValue create_layer (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    sLog.debug ("SceneObject::createLayer called (returning placeholder layer object)");
    JSValue stub = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, stub, "visible", JS_FALSE);
    JS_SetPropertyStr (ctx, stub, "alpha", JS_NewFloat64 (ctx, 1.0));
    JS_SetPropertyStr (ctx, stub, "name", JS_NewString (ctx, ""));
    JS_SetPropertyStr (ctx, stub, "id", JS_NewInt32 (ctx, -1));
    return stub;
}

JSValue destroy_layer (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    // Safe no-op: hide layer if passed a layer object or index/name, avoid tearing down owned scene pointers mid-frame
    auto* container = get_opaque (this_val);
    if (!container || argc < 1) {
	return JS_UNDEFINED;
    }
    if (JS_IsObject (argv[0])) {
	JS_SetPropertyStr (ctx, argv[0], "visible", JS_FALSE);
    }
    return JS_UNDEFINED;
}

JSValue get_camera_transforms (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    if (!container) {
	return JS_NULL;
    }
    const auto& cam = container->getScene ().getCamera ();
    JSValue obj = JS_NewObject (ctx);
    DynamicValue eyeVal (cam.getEye ());
    DynamicValue centerVal (cam.getCenter ());
    DynamicValue upVal (cam.getUp ());
    JS_SetPropertyStr (ctx, obj, "eye", container->getEngine ().getAdapters ().vec3->instantiate (eyeVal, true));
    JS_SetPropertyStr (ctx, obj, "center", container->getEngine ().getAdapters ().vec3->instantiate (centerVal, true));
    JS_SetPropertyStr (ctx, obj, "up", container->getEngine ().getAdapters ().vec3->instantiate (upVal, true));
    return obj;
}

JSValue set_camera_transforms (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1 || !JS_IsObject (argv[0])) {
	return JS_UNDEFINED;
    }
    auto& cam = container->getScene ().getCamera ();
    auto readVec3 = [ctx] (JSValueConst obj, const char* prop, const glm::vec3& fallback) -> glm::vec3 {
	JSValue v = JS_GetPropertyStr (ctx, obj, prop);
	if (!JS_IsObject (v)) {
	    JS_FreeValue (ctx, v);
	    return fallback;
	}
	DynamicValue dv (fallback);
	ScriptEngine::jsToDynamicValue (ctx, v, dv, false);
	JS_FreeValue (ctx, v);
	return dv.getVec3 ();
    };

    const glm::vec3 eye = readVec3 (argv[0], "eye", cam.getEye ());
    const glm::vec3 center = readVec3 (argv[0], "center", cam.getCenter ());
    const glm::vec3 up = readVec3 (argv[0], "up", cam.getUp ());
    cam.setCameraTransforms (eye, center, up);
    return JS_UNDEFINED;
}

JSValue scene_set_noop (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) { return JS_UNDEFINED; }

template <typename Getter>
JSValue scene_set_bool (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, Getter&& getValue) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1) {
	return JS_UNDEFINED;
    }
    const int b = JS_ToBool (ctx, argv[0]);
    if (b >= 0) {
	getValue (*container).update (b != 0, Data::Model::DynamicValue::UpdateSource::Script);
    }
    return JS_UNDEFINED;
}

template <typename Getter>
JSValue scene_set_float (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, Getter&& getValue) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1) {
	return JS_UNDEFINED;
    }
    double v = 0.0;
    if (JS_ToFloat64 (ctx, &v, argv[0]) == 0) {
	getValue (*container).update (static_cast<float> (v), Data::Model::DynamicValue::UpdateSource::Script);
    }
    return JS_UNDEFINED;
}

template <typename Getter>
JSValue scene_set_vec3 (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, Getter&& getValue) {
    auto* container = get_opaque (this_val);
    if (!container || argc < 1) {
	return JS_UNDEFINED;
    }
    ScriptEngine::jsToDynamicValue (ctx, argv[0], getValue (*container), false);
    return JS_UNDEFINED;
}

JSValue set_bloom (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_bool (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.bloom.enabled->value;
    });
}
JSValue set_bloomstrength (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.bloom.strength->value;
    });
}
JSValue set_bloomthreshold (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.bloom.threshold->value;
    });
}
JSValue set_clearcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_vec3 (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().colors.clear->value;
    });
}
JSValue set_ambientcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_vec3 (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().colors.ambient->value;
    });
}
JSValue set_skylightcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_vec3 (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().colors.skylight->value;
    });
}
JSValue set_fov (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.projection.fov->value;
    });
}
JSValue set_nearz (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.projection.nearz->value;
    });
}
JSValue set_farz (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.projection.farz->value;
    });
}
JSValue set_camerafade (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_bool (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.fade->value;
    });
}
JSValue set_camerashake (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_bool (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.shake.enabled->value;
    });
}
JSValue set_camerashakespeed (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.shake.speed->value;
    });
}
JSValue set_camerashakeamplitude (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.shake.amplitude->value;
    });
}
JSValue set_camerashakeroughness (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.shake.roughness->value;
    });
}
JSValue set_cameraparallax (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_bool (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.parallax.enabled->value;
    });
}
JSValue set_cameraparallaxamount (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.parallax.amount->value;
    });
}
JSValue set_cameraparallaxdelay (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.parallax.delay->value;
    });
}
JSValue set_cameraparallaxmouseinfluence (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return scene_set_float (ctx, this_val, argc, argv, [] (SceneObject& s) -> Data::Model::DynamicValue& {
	return *s.getScene ().getScene ().camera.parallax.mouseInfluence->value;
    });
}

JSValue scene_anim_noop (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) { return JS_UNDEFINED; }
JSValue scene_anim_false (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) { return JS_FALSE; }
JSValue scene_anim_zero (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return JS_NewFloat64 (ctx, 0.0);
}

JSValue get_scene_animation (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    std::string animName;
    if (argc >= 1 && JS_IsString (argv[0])) {
	if (const char* s = JS_ToCString (ctx, argv[0])) {
	    animName = s;
	    JS_FreeCString (ctx, s);
	}
    }

    // Search layers for a matching named timeline animation first
    auto* container = get_opaque (this_val);
    if (container && !animName.empty ()) {
	for (auto* object : container->getScene ().getObjectsByRenderOrder ()) {
	    if (!object->is<ScriptableObject> ()) {
		continue;
	    }
	    JSValue layerObj = container->getEngine ().getOrCreateLayerObject (*object->as<ScriptableObject> ());
	    JSValue getAnimFn = JS_GetPropertyStr (ctx, layerObj, "getAnimation");
	    if (JS_IsFunction (ctx, getAnimFn)) {
		JSValue found = JS_Call (ctx, getAnimFn, layerObj, argc, argv);
		JS_FreeValue (ctx, getAnimFn);
		JS_FreeValue (ctx, layerObj);
		if (!JS_IsNull (found) && !JS_IsUndefined (found) && !JS_IsException (found)) {
		    return found;
		}
		JS_FreeValue (ctx, found);
		continue;
	    }
	    JS_FreeValue (ctx, getAnimFn);
	    JS_FreeValue (ctx, layerObj);
	}
    }

    // Fallback safe animation handle for scene-level animations (e.g. camera zoom)
    JSValue stub = JS_NewObject (ctx);
    JS_SetPropertyStr (ctx, stub, "name", JS_NewString (ctx, animName.c_str ()));
    JS_SetPropertyStr (ctx, stub, "rate", JS_NewFloat64 (ctx, 1.0));
    JS_SetPropertyStr (ctx, stub, "play", JS_NewCFunction (ctx, scene_anim_noop, "play", 0));
    JS_SetPropertyStr (ctx, stub, "pause", JS_NewCFunction (ctx, scene_anim_noop, "pause", 0));
    JS_SetPropertyStr (ctx, stub, "stop", JS_NewCFunction (ctx, scene_anim_noop, "stop", 0));
    JS_SetPropertyStr (ctx, stub, "isPlaying", JS_NewCFunction (ctx, scene_anim_false, "isPlaying", 0));
    JS_SetPropertyStr (ctx, stub, "getFrame", JS_NewCFunction (ctx, scene_anim_zero, "getFrame", 0));
    JS_SetPropertyStr (ctx, stub, "setFrame", JS_NewCFunction (ctx, scene_anim_noop, "setFrame", 1));
    return stub;
}

SceneObject::SceneObject (ScriptEngine& engine, Render::Wallpapers::CScene& scene) :
    m_scene (scene), m_engine (engine), m_classId (0) {
    this->m_definition = { .class_name = "IScene" };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_classId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_classId, &this->m_definition);

    JSContext* ctx = this->m_engine.getContext ();
    this->m_instance = JS_NewObjectClass (ctx, this->m_classId);

    JS_DupValue (ctx, this->m_instance);
    JS_SetOpaque (this->m_instance, this);

    defineGetSetProp (ctx, this->m_instance, "bloom", get_bloom, set_bloom);
    defineGetSetProp (ctx, this->m_instance, "bloomstrength", get_bloomstrength, set_bloomstrength);
    defineGetSetProp (ctx, this->m_instance, "bloomthreshold", get_bloomthreshold, set_bloomthreshold);
    defineGetSetProp (ctx, this->m_instance, "clearenabled", get_clearenabled, scene_set_noop);
    defineGetSetProp (ctx, this->m_instance, "clearcolor", get_clearcolor, set_clearcolor);
    defineGetSetProp (ctx, this->m_instance, "ambientcolor", get_ambientcolor, set_ambientcolor);
    defineGetSetProp (ctx, this->m_instance, "skylightcolor", get_skylightcolor, set_skylightcolor);
    defineGetSetProp (ctx, this->m_instance, "fov", get_fov, set_fov);
    defineGetSetProp (ctx, this->m_instance, "nearz", get_nearz, set_nearz);
    defineGetSetProp (ctx, this->m_instance, "farz", get_farz, set_farz);
    defineGetSetProp (ctx, this->m_instance, "camerafade", get_camerafade, set_camerafade);
    defineGetSetProp (ctx, this->m_instance, "camerashake", get_camerashake, set_camerashake);
    defineGetSetProp (ctx, this->m_instance, "camerashakespeed", get_camerashakespeed, set_camerashakespeed);
    defineGetSetProp (ctx, this->m_instance, "camerashakeamplitude", get_camerashakeamplitude, set_camerashakeamplitude);
    defineGetSetProp (ctx, this->m_instance, "camerashakeroughness", get_camerashakeroughness, set_camerashakeroughness);
    defineGetSetProp (ctx, this->m_instance, "cameraparallax", get_cameraparallax, set_cameraparallax);
    defineGetSetProp (ctx, this->m_instance, "cameraparallaxamount", get_cameraparallaxamount, set_cameraparallaxamount);
    defineGetSetProp (ctx, this->m_instance, "cameraparallaxdelay", get_cameraparallaxdelay, set_cameraparallaxdelay);
    defineGetSetProp (
	ctx, this->m_instance, "cameraparallaxmouseinfluence", get_cameraparallaxmouseinfluence,
	set_cameraparallaxmouseinfluence
    );
    defineGetSetProp (ctx, this->m_instance, "time", get_scene_time, scene_set_noop);
    defineGetSetProp (ctx, this->m_instance, "currentTime", get_scene_time, scene_set_noop);
    defineGetSetProp (ctx, this->m_instance, "dt", get_scene_dt, scene_set_noop);
    defineGetSetProp (ctx, this->m_instance, "fps", get_scene_fps, scene_set_noop);

    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getLayer", JS_NewCFunction (ctx, get_layer, "getLayer", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getAnimation", JS_NewCFunction (ctx, get_scene_animation, "getAnimation", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getLayerIndex", JS_NewCFunction (ctx, get_layer_index, "getLayerIndex", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getLayerCount", JS_NewCFunction (ctx, get_layer_count, "getLayerCount", 0),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getLayerAtIndex", JS_NewCFunction (ctx, get_layer_at_index, "getLayerAtIndex", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "enumerateLayers", JS_NewCFunction (ctx, enumerate_layers, "enumerateLayers", 0),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "sortLayer", JS_NewCFunction (ctx, sort_layer, "sortLayer", 2), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "createLayer", JS_NewCFunction (ctx, create_layer, "createLayer", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "destroyLayer", JS_NewCFunction (ctx, destroy_layer, "destroyLayer", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "getCameraTransforms",
	JS_NewCFunction (ctx, get_camera_transforms, "getCameraTransforms", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_instance, "setCameraTransforms",
	JS_NewCFunction (ctx, set_camera_transforms, "setCameraTransforms", 1), JS_PROP_ENUMERABLE
    );
}

SceneObject::~SceneObject () { JS_FreeValue (this->m_engine.getContext (), this->m_instance); }
