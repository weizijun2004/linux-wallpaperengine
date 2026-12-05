#include "ColorModule.h"

#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Scripting/ScriptEngine.h"

#include <cmath>

using namespace WallpaperEngine::Scripting::Modules;
using namespace WallpaperEngine::Data::Utils;

#define min_f(a, b, c) (fminf (a, fminf (b, c)))
#define max_f(a, b, c) (fmaxf (a, fmaxf (b, c)))

static uint32_t ColorModuleInstanceId = 0;
std::map<uint32_t, ColorModule&> colorModules;

namespace {
bool extractVec3Components (JSContext* ctx, JSValueConst obj, double& outX, double& outY, double& outZ) {
    JSValue x = JS_GetPropertyStr (ctx, obj, "x");
    JSValue y = JS_GetPropertyStr (ctx, obj, "y");
    JSValue z = JS_GetPropertyStr (ctx, obj, "z");

    if (!JS_IsNumber (x) || !JS_IsNumber (y) || !JS_IsNumber (z)) {
	JS_FreeValue (ctx, x);
	JS_FreeValue (ctx, y);
	JS_FreeValue (ctx, z);
	x = JS_GetPropertyStr (ctx, obj, "r");
	y = JS_GetPropertyStr (ctx, obj, "g");
	z = JS_GetPropertyStr (ctx, obj, "b");
    }

    ScopeGuard guard ([&] {
	JS_FreeValue (ctx, x);
	JS_FreeValue (ctx, y);
	JS_FreeValue (ctx, z);
    });

    if (!JS_IsNumber (x) || !JS_IsNumber (y) || !JS_IsNumber (z)) {
	return false;
    }

    JS_ToFloat64 (ctx, &outX, x);
    JS_ToFloat64 (ctx, &outY, y);
    JS_ToFloat64 (ctx, &outZ, z);
    return true;
}

JSValue makeVec3Result (JSContext* ctx, const uint32_t instanceId, const float x, const float y, const float z) {
    const auto it = colorModules.find (instanceId);
    if (it == colorModules.end ()) {
	return JS_UNDEFINED;
    }

    WallpaperEngine::Data::Model::DynamicValue vec (glm::vec3 (x, y, z));
    return it->second.getEngine ().getAdapters ().vec3->instantiate (vec, true);
}
} // namespace

JSValue wecolor_rgb2hsv (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc != 1 || !JS_IsObject (argv[0])) {
	return JS_EXCEPTION;
    }

    double xVal = 0.0, yVal = 0.0, zVal = 0.0;
    if (!extractVec3Components (ctx, argv[0], xVal, yVal, zVal)) {
	return JS_EXCEPTION;
    }

    float h = 0.0f, s = 0.0f, v = 0.0f;
    const float r = static_cast<float> (xVal);
    const float g = static_cast<float> (yVal);
    const float b = static_cast<float> (zVal);

    const float max = max_f (r, g, b);
    const float min = min_f (r, g, b);

    v = max;

    if (max == 0.0f || max - min == 0.0f) {
	s = 0.0f;
	h = 0.0f;
    } else {
	s = (max - min) / max;

	if (max == r) {
	    h = 60.0f * ((g - b) / (max - min)) + 0.0f;
	} else if (max == g) {
	    h = 60.0f * ((b - r) / (max - min)) + 120.0f;
	} else {
	    h = 60.0f * ((r - g) / (max - min)) + 240.0f;
	}
    }

    if (h < 0.0f) {
	h += 360.0f;
    }

    return makeVec3Result (ctx, static_cast<uint32_t> (magic), h, s, v);
}

JSValue wecolor_hsv2rgb (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc != 1 || !JS_IsObject (argv[0])) {
	return JS_EXCEPTION;
    }

    double xVal = 0.0, yVal = 0.0, zVal = 0.0;
    if (!extractVec3Components (ctx, argv[0], xVal, yVal, zVal)) {
	return JS_EXCEPTION;
    }

    float hue = std::fmod (static_cast<float> (xVal), 360.0f);
    if (hue < 0.0f) {
	hue += 360.0f;
    }
    const float sat = static_cast<float> (yVal);
    const float val = static_cast<float> (zVal);

    const int hi = static_cast<int> (hue / 60.0f) % 6;
    const float f = (hue / 60.0f) - static_cast<float> (hi);
    const float p = val * (1.0f - sat);
    const float q = val * (1.0f - sat * f);
    const float t = val * (1.0f - sat * (1.0f - f));

    float r = 0.0f, g = 0.0f, b = 0.0f;
    switch (hi) {
	case 0:
	    r = val, g = t, b = p;
	    break;
	case 1:
	    r = q, g = val, b = p;
	    break;
	case 2:
	    r = p, g = val, b = t;
	    break;
	case 3:
	    r = p, g = q, b = val;
	    break;
	case 4:
	    r = t, g = p, b = val;
	    break;
	case 5:
	    r = val, g = p, b = q;
	    break;
	default:
	    break;
    }

    return makeVec3Result (ctx, static_cast<uint32_t> (magic), r, g, b);
}

JSValue wecolor_normalizecolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc != 1 || !JS_IsObject (argv[0])) {
	return JS_EXCEPTION;
    }

    double xVal = 0.0, yVal = 0.0, zVal = 0.0;
    if (!extractVec3Components (ctx, argv[0], xVal, yVal, zVal)) {
	return JS_EXCEPTION;
    }

    return makeVec3Result (
	ctx, static_cast<uint32_t> (magic), static_cast<float> (xVal / 255.0), static_cast<float> (yVal / 255.0),
	static_cast<float> (zVal / 255.0)
    );
}

JSValue wecolor_expandcolor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    if (argc != 1 || !JS_IsObject (argv[0])) {
	return JS_EXCEPTION;
    }

    double xVal = 0.0, yVal = 0.0, zVal = 0.0;
    if (!extractVec3Components (ctx, argv[0], xVal, yVal, zVal)) {
	return JS_EXCEPTION;
    }

    return makeVec3Result (
	ctx, static_cast<uint32_t> (magic), static_cast<float> (xVal * 255.0), static_cast<float> (yVal * 255.0),
	static_cast<float> (zVal * 255.0)
    );
}

int wecolor_init (JSContext* ctx, JSModuleDef* m) {
    JSValue priv = JS_GetModulePrivateValue (ctx, m);
    int32_t instanceId = 0;
    JS_ToInt32 (ctx, &instanceId, priv);
    JS_FreeValue (ctx, priv);

    JS_SetModuleExport (
	ctx, m, "rgb2hsv",
	JS_NewCFunctionMagic (ctx, wecolor_rgb2hsv, "rgb2hsv", 1, JS_CFUNC_generic_magic, instanceId)
    );
    JS_SetModuleExport (
	ctx, m, "hsv2rgb",
	JS_NewCFunctionMagic (ctx, wecolor_hsv2rgb, "hsv2rgb", 1, JS_CFUNC_generic_magic, instanceId)
    );
    JS_SetModuleExport (
	ctx, m, "normalizeColor",
	JS_NewCFunctionMagic (ctx, wecolor_normalizecolor, "normalizeColor", 1, JS_CFUNC_generic_magic, instanceId)
    );
    JS_SetModuleExport (
	ctx, m, "expandColor",
	JS_NewCFunctionMagic (ctx, wecolor_expandcolor, "expandColor", 1, JS_CFUNC_generic_magic, instanceId)
    );

    return 0;
}

ColorModule::ColorModule (ScriptEngine& engine) : ScriptModule (engine, "WEColor", wecolor_init) {
    this->m_instanceId = ++ColorModuleInstanceId;

    JSContext* ctx = this->getEngine ().getContext ();
    JSModuleDef* m = this->getDefinition ();

    JS_SetModulePrivateValue (ctx, m, JS_NewInt32 (ctx, static_cast<int32_t> (this->m_instanceId)));

    JS_AddModuleExport (ctx, m, "rgb2hsv");
    JS_AddModuleExport (ctx, m, "hsv2rgb");
    JS_AddModuleExport (ctx, m, "normalizeColor");
    JS_AddModuleExport (ctx, m, "expandColor");

    // Also install as globalThis.WEColor for scripts that omit explicit ES6 imports
    JSValue globalWEColor = JS_NewObject (ctx);
    JS_DefinePropertyValueStr (
	ctx, globalWEColor, "rgb2hsv",
	JS_NewCFunctionMagic (
	    ctx, wecolor_rgb2hsv, "rgb2hsv", 1, JS_CFUNC_generic_magic, static_cast<int> (this->m_instanceId)
	),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEColor, "hsv2rgb",
	JS_NewCFunctionMagic (
	    ctx, wecolor_hsv2rgb, "hsv2rgb", 1, JS_CFUNC_generic_magic, static_cast<int> (this->m_instanceId)
	),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEColor, "normalizeColor",
	JS_NewCFunctionMagic (
	    ctx, wecolor_normalizecolor, "normalizeColor", 1, JS_CFUNC_generic_magic,
	    static_cast<int> (this->m_instanceId)
	),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEColor, "expandColor",
	JS_NewCFunctionMagic (
	    ctx, wecolor_expandcolor, "expandColor", 1, JS_CFUNC_generic_magic, static_cast<int> (this->m_instanceId)
	),
	JS_PROP_ENUMERABLE
    );

    JS_DefinePropertyValueStr (
	ctx, this->getEngine ().getGlobalThis (), "WEColor", globalWEColor,
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );

    colorModules.emplace (this->m_instanceId, *this);
}

ColorModule::~ColorModule () { colorModules.erase (this->m_instanceId); }
