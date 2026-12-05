#include "MathModule.h"

#include "WallpaperEngine/Scripting/ScriptEngine.h"

#include <algorithm>

using namespace WallpaperEngine::Scripting::Modules;

static uint32_t MathModuleInstanceId = 0;
std::map<uint32_t, MathModule&> mathModules;

constexpr double kDeg2Rad = 0.01745329251994329576923690768489;
constexpr double kRad2Deg = 57.295779513082320876798154814105;

JSValue wemath_smoothstep (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 3) {
	return JS_EXCEPTION;
    }

    if (!JS_IsNumber (argv[0]) || !JS_IsNumber (argv[1]) || !JS_IsNumber (argv[2])) {
	return JS_EXCEPTION;
    }

    double edge0 = 0.0;
    double edge1 = 1.0;
    double x = 0.0;

    JS_ToFloat64 (ctx, &edge0, argv[0]);
    JS_ToFloat64 (ctx, &edge1, argv[1]);
    JS_ToFloat64 (ctx, &x, argv[2]);

    if (edge0 == edge1) {
	return JS_NewFloat64 (ctx, x < edge0 ? 0.0 : 1.0);
    }

    return JS_NewFloat64 (ctx, glm::smoothstep (edge0, edge1, x));
}

JSValue wemath_mix (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 3) {
	return JS_EXCEPTION;
    }

    if (!JS_IsNumber (argv[0]) || !JS_IsNumber (argv[1]) || !JS_IsNumber (argv[2])) {
	return JS_EXCEPTION;
    }

    double a = 0.0;
    double b = 1.0;
    double value = 0.0;

    JS_ToFloat64 (ctx, &a, argv[0]);
    JS_ToFloat64 (ctx, &b, argv[1]);
    JS_ToFloat64 (ctx, &value, argv[2]);

    return JS_NewFloat64 (ctx, glm::mix (a, b, value));
}

JSValue wemath_clamp (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 3) {
	return JS_EXCEPTION;
    }

    if (!JS_IsNumber (argv[0]) || !JS_IsNumber (argv[1]) || !JS_IsNumber (argv[2])) {
	return JS_EXCEPTION;
    }

    double val = 0.0;
    double minVal = 0.0;
    double maxVal = 1.0;

    JS_ToFloat64 (ctx, &val, argv[0]);
    JS_ToFloat64 (ctx, &minVal, argv[1]);
    JS_ToFloat64 (ctx, &maxVal, argv[2]);

    if (minVal > maxVal) {
	std::swap (minVal, maxVal);
    }

    return JS_NewFloat64 (ctx, std::clamp (val, minVal, maxVal));
}

int wemath_init (JSContext* ctx, JSModuleDef* m) {
    JS_SetModuleExport (ctx, m, "smoothStep", JS_NewCFunction (ctx, wemath_smoothstep, "smoothStep", 3));
    JS_SetModuleExport (ctx, m, "mix", JS_NewCFunction (ctx, wemath_mix, "mix", 3));
    JS_SetModuleExport (ctx, m, "lerp", JS_NewCFunction (ctx, wemath_mix, "lerp", 3));
    JS_SetModuleExport (ctx, m, "clamp", JS_NewCFunction (ctx, wemath_clamp, "clamp", 3));
    JS_SetModuleExport (ctx, m, "deg2rad", JS_NewFloat64 (ctx, kDeg2Rad));
    JS_SetModuleExport (ctx, m, "rad2deg", JS_NewFloat64 (ctx, kRad2Deg));

    return 0;
}

MathModule::MathModule (ScriptEngine& engine) : ScriptModule (engine, "WEMath", wemath_init) {
    this->m_instanceId = ++MathModuleInstanceId;

    JSContext* ctx = this->getEngine ().getContext ();
    JSModuleDef* m = this->getDefinition ();

    JS_AddModuleExport (ctx, m, "smoothStep");
    JS_AddModuleExport (ctx, m, "mix");
    JS_AddModuleExport (ctx, m, "lerp");
    JS_AddModuleExport (ctx, m, "clamp");
    JS_AddModuleExport (ctx, m, "deg2rad");
    JS_AddModuleExport (ctx, m, "rad2deg");

    // Also install as globalThis.WEMath for scripts that omit explicit ES6 imports
    JSValue globalWEMath = JS_NewObject (ctx);
    JS_DefinePropertyValueStr (
	ctx, globalWEMath, "smoothStep", JS_NewCFunction (ctx, wemath_smoothstep, "smoothStep", 3), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEMath, "mix", JS_NewCFunction (ctx, wemath_mix, "mix", 3), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEMath, "lerp", JS_NewCFunction (ctx, wemath_mix, "lerp", 3), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, globalWEMath, "clamp", JS_NewCFunction (ctx, wemath_clamp, "clamp", 3), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (ctx, globalWEMath, "deg2rad", JS_NewFloat64 (ctx, kDeg2Rad), JS_PROP_ENUMERABLE);
    JS_DefinePropertyValueStr (ctx, globalWEMath, "rad2deg", JS_NewFloat64 (ctx, kRad2Deg), JS_PROP_ENUMERABLE);

    JS_DefinePropertyValueStr (
	ctx, this->getEngine ().getGlobalThis (), "WEMath", globalWEMath,
	JS_PROP_ENUMERABLE | JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
    );

    mathModules.emplace (this->m_instanceId, *this);
}

MathModule::~MathModule () { mathModules.erase (this->m_instanceId); }
