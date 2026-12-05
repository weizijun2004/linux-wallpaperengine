#include "ScriptPropertiesObject.h"

#include "Adapters/ScriptableObjectAdapter.h"
#include "EngineObject.h"
#include "ScriptEngine.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using namespace WallpaperEngine::Scripting;

static uint32_t ScriptPropertiesObjectInstanceId = 0;
std::map<uint32_t, ScriptPropertiesObject&> scriptPropertiesObjectInstances;

struct OpaqueScriptPropertiesInstance {
    ScriptPropertiesObject& object;
    DynamicValue& value;
    JSValue defaults;
};

struct OpaqueScriptProperties {
    ScriptPropertiesObject& object;
    JSValue defaults;
};

JSValue scriptproperties_property_get (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver) {
    JSClassID classId = 0;

    auto* container = static_cast<OpaqueScriptPropertiesInstance*> (JS_GetAnyOpaque (obj_val, &classId));
    if (!container) {
	return JS_UNDEFINED;
    }

    const char* name = JS_AtomToCString (ctx, atom);

    if (name == nullptr) {
	return JS_EXCEPTION;
    }

    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });

    try {
	auto& properties = container->value.getProperties ();
	const auto it = properties.find (name);

	if (it != properties.end () && it->second && it->second->value) {
	    return container->object.getEngine ().dynamicToJs (*it->second->value);
	}
    } catch (const std::exception&) {
	// Fall through to defaults
    }

    if (!JS_IsUndefined (container->defaults) && JS_HasProperty (ctx, container->defaults, atom) > 0) {
	return JS_GetProperty (ctx, container->defaults, atom);
    }

    return JS_UNDEFINED;
}

int scriptproperties_property_set (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
) {
    // do not support setting properties
    return 0;
}

JSValue scriptpropertiescreator_add (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* container = static_cast<OpaqueScriptProperties*> (JS_GetAnyOpaque (this_val, &classId));

    if (container && argc >= 1 && JS_IsObject (argv[0]) && !JS_IsUndefined (container->defaults)) {
	JSValue nameVal = JS_GetPropertyStr (ctx, argv[0], "name");
	JSValue valVal = JS_GetPropertyStr (ctx, argv[0], "value");
	if (JS_IsString (nameVal)) {
	    const char* nameStr = JS_ToCString (ctx, nameVal);
	    if (nameStr != nullptr) {
		JS_SetPropertyStr (ctx, container->defaults, nameStr, JS_DupValue (ctx, valVal));
		JS_FreeCString (ctx, nameStr);
	    }
	}
	JS_FreeValue (ctx, nameVal);
	JS_FreeValue (ctx, valVal);
    }

    return JS_DupValue (ctx, this_val);
}

JSValue scriptpropertiescreator_finish (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<OpaqueScriptProperties*> (JS_GetAnyOpaque (this_val, &classId));
    if (!container) {
	return JS_NewObject (ctx);
    }

    const auto* module = container->object.getEngine ().getRunningModule ();
    if (module == nullptr) {
	return JS_DupValue (ctx, container->defaults);
    }

    JSValue result = JS_NewObjectClass (ctx, container->object.getPropertiesClassId ());
    JS_SetOpaque (
	result,
	new OpaqueScriptPropertiesInstance {
	    .object = container->object,
	    .value = module->value,
	    .defaults = JS_DupValue (ctx, container->defaults),
	}
    );

    return result;
}

void scriptpropertiescreator_gc_mark (JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    JSClassID classId = 0;
    const auto* p = static_cast<OpaqueScriptProperties*> (JS_GetAnyOpaque (val, &classId));
    if (p && !JS_IsUndefined (p->defaults)) {
	JS_MarkValue (rt, p->defaults, mark_func);
    }
}

void scriptproperties_gc_mark (JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    JSClassID classId = 0;
    const auto* p = static_cast<OpaqueScriptPropertiesInstance*> (JS_GetAnyOpaque (val, &classId));
    if (p && !JS_IsUndefined (p->defaults)) {
	JS_MarkValue (rt, p->defaults, mark_func);
    }
}

void scriptpropertiescreator_finalizer (JSRuntime* rt, JSValueConst val) {
    JSClassID classId = 0;
    const auto* p = static_cast<OpaqueScriptProperties*> (JS_GetAnyOpaque (val, &classId));
    if (p) {
	if (!JS_IsUndefined (p->defaults)) {
	    JS_FreeValueRT (rt, p->defaults);
	}
	delete p;
    }
}

void scriptproperties_finalizer (JSRuntime* rt, JSValueConst val) {
    JSClassID classId = 0;
    const auto* p = static_cast<OpaqueScriptPropertiesInstance*> (JS_GetAnyOpaque (val, &classId));
    if (p) {
	if (!JS_IsUndefined (p->defaults)) {
	    JS_FreeValueRT (rt, p->defaults);
	}
	delete p;
    }
}

JSValue
scriptpropertiescreator_create (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    const auto instance = scriptPropertiesObjectInstances.find (magic);

    if (instance == scriptPropertiesObjectInstances.end ()) {
	return JS_UNDEFINED;
    }

    JSValue creator = JS_NewObjectClass (ctx, instance->second.getCreatorClassId ());

    JS_SetOpaque (
	creator,
	new OpaqueScriptProperties {
	    .object = instance->second,
	    .defaults = JS_NewObject (ctx),
	}
    );

    return creator;
}

ScriptPropertiesObject::ScriptPropertiesObject (ScriptEngine& engine, Render::Wallpapers::CScene& scene) :
    m_scene (scene), m_engine (engine), m_instanceId (++ScriptPropertiesObjectInstanceId), m_creatorClassId (0),
    m_propertiesClassId (0) {
    scriptPropertiesObjectInstances.emplace (this->m_instanceId, *this);

    this->m_exoticMethods = {
	.get_property = scriptproperties_property_get,
	.set_property = scriptproperties_property_set,
    };
    this->m_creatorDefinition = {
	.class_name = "IScriptPropertiesCreator",
	.finalizer = scriptpropertiescreator_finalizer,
	.gc_mark = scriptpropertiescreator_gc_mark,
    };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_creatorClassId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_creatorClassId, &this->m_creatorDefinition);

    JSContext* ctx = this->m_engine.getContext ();
    this->m_creatorPrototype = JS_NewObject (ctx);

    this->m_propertiesDefinition = {
	.class_name = "IScriptProperties",
	.finalizer = scriptproperties_finalizer,
	.gc_mark = scriptproperties_gc_mark,
	.exotic = &this->m_exoticMethods,
    };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_propertiesClassId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_propertiesClassId, &this->m_propertiesDefinition);
    this->m_propertiesPrototype = JS_NewObject (ctx);

    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "addSlider",
	JS_NewCFunction (ctx, scriptpropertiescreator_add, "addSlider", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "addCheckbox",
	JS_NewCFunction (ctx, scriptpropertiescreator_add, "addCheckbox", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "addText",
	JS_NewCFunction (ctx, scriptpropertiescreator_add, "addText", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "addCombo",
	JS_NewCFunction (ctx, scriptpropertiescreator_add, "addCombo", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "addColor",
	JS_NewCFunction (ctx, scriptpropertiescreator_add, "addColor", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_creatorPrototype, "finish",
	JS_NewCFunction (ctx, scriptpropertiescreator_finish, "finish", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, this->m_engine.getGlobalThis (), "createScriptProperties",
	JS_NewCFunctionMagic (
	    ctx, scriptpropertiescreator_create, "createScriptProperties", 0, JS_CFUNC_generic_magic,
	    static_cast<int> (this->m_instanceId)
	),
	JS_PROP_ENUMERABLE
    );

    JS_SetClassProto (ctx, this->m_propertiesClassId, JS_DupValue (ctx, this->m_propertiesPrototype));
    JS_SetClassProto (ctx, this->m_creatorClassId, JS_DupValue (ctx, this->m_creatorPrototype));
}

ScriptPropertiesObject::~ScriptPropertiesObject () {
    scriptPropertiesObjectInstances.erase (this->m_instanceId);
    JS_FreeValue (this->m_engine.getContext (), this->m_creatorPrototype);
    JS_FreeValue (this->m_engine.getContext (), this->m_propertiesPrototype);
}
