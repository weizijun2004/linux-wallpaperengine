#include "VectorAdapter.h"

#include "../ScriptEngine.h"
#include "WallpaperEngine/Data/Utils/SFINAE.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"

#include <cstring>
#include <sstream>
#include <variant>

using namespace WallpaperEngine::Data::Utils;
using namespace WallpaperEngine::Data::Model;
using namespace WallpaperEngine::Scripting::Adapters;

static uint32_t VectorInstanceId = 0;
static uint32_t VectorAdapterInstanceId = 0;
static constexpr int InvalidVectorInstanceId = 0;

// magic value used to ensure the assigned opaque value we got back is valid
#define VEC_OPAQUE_MAGIC 0xdeadbee0
#define VEC_MAGIC_CHECK_EXCEPTION(container, components)                                                               \
    do {                                                                                                               \
	if (!container || container->magic != (int)(VEC_OPAQUE_MAGIC + components)) {                                  \
	    return JS_EXCEPTION;                                                                                       \
	}                                                                                                              \
    } while (0)
#define VEC_MAGIC_CHECK_ERROR(container, components)                                                                   \
    do {                                                                                                               \
	if (!container || container->magic != (int)(VEC_OPAQUE_MAGIC + components)) {                                  \
	    return -1;                                                                                                 \
	}                                                                                                              \
    } while (0)

template <int components> std::map<uint32_t, VectorAdapter<components>&> vectorAdapterInstances;

template <int components> struct VectorOpaqueContainer {
    int magic;
    VectorAdapter<components>& adapter;
    DynamicValue& value;
    uint32_t id;
};

template <int components> auto vector_new () -> decltype (auto) {
    static_assert (components >= 2 && components <= 4, "Unsupported vector type");

    if constexpr (components == 2) {
	return glm::vec2 {};
    } else if constexpr (components == 3) {
	return glm::vec3 {};
    } else if constexpr (components == 4) {
	return glm::vec4 {};
    }
}

template auto vector_new<2> () -> decltype (auto);
template auto vector_new<3> () -> decltype (auto);
template auto vector_new<4> () -> decltype (auto);

template <int components> auto vector_new (float value) -> decltype (auto) {
    static_assert (components >= 2 && components <= 4, "Unsupported vector type");

    if constexpr (components == 2) {
	return glm::vec2 (value);
    } else if constexpr (components == 3) {
	return glm::vec3 (value);
    } else if constexpr (components == 4) {
	return glm::vec4 (value);
    }
}

template auto vector_new<2> (float value) -> decltype (auto);
template auto vector_new<3> (float value) -> decltype (auto);
template auto vector_new<4> (float value) -> decltype (auto);

template <int components> auto vector_get (DynamicValue& value) -> decltype (auto) {
    static_assert (components >= 2 && components <= 4, "Unsupported vector type");

    if constexpr (components == 2) {
	return value.getVec2 ();
    } else if constexpr (components == 3) {
	return value.getVec3 ();
    } else if constexpr (components == 4) {
	return value.getVec4 ();
    }
}

template <int components> bool vector_try_get (JSContext* ctx, JSValue source, decltype (vector_new<components> ())& out) {
    static_assert (components >= 2 && components <= 4, "Unsupported vector type");

    const int tag = JS_VALUE_GET_TAG (source);

    if (tag == JS_TAG_INT) {
	int32_t value = 0;
	JS_ToInt32 (ctx, &value, source);
	out = vector_new<components> (static_cast<float> (value));
	return true;
    }

    if (JS_TAG_IS_FLOAT64 (tag)) {
	double value = 0.0;
	JS_ToFloat64 (ctx, &value, source);
	out = vector_new<components> (static_cast<float> (value));
	return true;
    }

    if (tag == JS_TAG_STRING) {
	const char* str = JS_ToCString (ctx, source);
	if (!str) {
	    return false;
	}
	ScopeGuard guard ([&] { JS_FreeCString (ctx, str); });
	std::istringstream iss (str);
	float vals[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	int idx = 0;
	while (idx < components && (iss >> vals[idx])) {
	    idx++;
	}
	if constexpr (components == 2) {
	    out = glm::vec2 (vals[0], idx >= 2 ? vals[1] : vals[0]);
	} else if constexpr (components == 3) {
	    out = glm::vec3 (vals[0], idx >= 2 ? vals[1] : vals[0], idx >= 3 ? vals[2] : (idx == 1 ? vals[0] : 0.0f));
	} else if constexpr (components == 4) {
	    out = glm::vec4 (
		vals[0], idx >= 2 ? vals[1] : vals[0], idx >= 3 ? vals[2] : (idx == 1 ? vals[0] : 0.0f),
		idx >= 4 ? vals[3] : (idx == 1 ? vals[0] : 0.0f)
	    );
	}
	return true;
    }

    if (tag == JS_TAG_OBJECT) {
	JSValue x = JS_GetPropertyStr (ctx, source, "x");
	JSValue y = JS_GetPropertyStr (ctx, source, "y");
	JSValue z = JS_GetPropertyStr (ctx, source, "z");
	JSValue w = JS_GetPropertyStr (ctx, source, "w");

	if (!JS_IsNumber (x) || !JS_IsNumber (y)) {
	    JS_FreeValue (ctx, x);
	    JS_FreeValue (ctx, y);
	    JS_FreeValue (ctx, z);
	    JS_FreeValue (ctx, w);
	    x = JS_GetPropertyStr (ctx, source, "r");
	    y = JS_GetPropertyStr (ctx, source, "g");
	    z = JS_GetPropertyStr (ctx, source, "b");
	    w = JS_GetPropertyStr (ctx, source, "a");
	}

	ScopeGuard guard ([&] {
	    JS_FreeValue (ctx, x);
	    JS_FreeValue (ctx, y);
	    JS_FreeValue (ctx, z);
	    JS_FreeValue (ctx, w);
	});

	if (!JS_IsNumber (x) || !JS_IsNumber (y)) {
	    return false;
	}

	double xVal = 0.0, yVal = 0.0, zVal = 0.0, wVal = 0.0;
	JS_ToFloat64 (ctx, &xVal, x);
	JS_ToFloat64 (ctx, &yVal, y);

	if constexpr (components >= 3) {
	    if (JS_IsNumber (z)) {
		JS_ToFloat64 (ctx, &zVal, z);
	    }
	}
	if constexpr (components >= 4) {
	    if (JS_IsNumber (w)) {
		JS_ToFloat64 (ctx, &wVal, w);
	    }
	}

	if constexpr (components == 2) {
	    out = glm::vec2 (static_cast<float> (xVal), static_cast<float> (yVal));
	} else if constexpr (components == 3) {
	    out = glm::vec3 (static_cast<float> (xVal), static_cast<float> (yVal), static_cast<float> (zVal));
	} else if constexpr (components == 4) {
	    out = glm::vec4 (
		static_cast<float> (xVal), static_cast<float> (yVal), static_cast<float> (zVal),
		static_cast<float> (wVal)
	    );
	}
	return true;
    }

    return false;
}

template <int components>
JSValue vector_property_get (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver) {
    JSClassID classId = 0;

    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (obj_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    const char* name = JS_AtomToCString (ctx, atom);

    if (name == nullptr) {
	return JS_EXCEPTION;
    }

    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });
    const auto value = vector_get<components> (container->value);

    if (strcmp (name, "x") == 0 || strcmp (name, "r") == 0) {
	return JS_NewFloat64 (ctx, value.x);
    }
    if (strcmp (name, "y") == 0 || strcmp (name, "g") == 0) {
	return JS_NewFloat64 (ctx, value.y);
    }
    if constexpr (components >= 3) {
	if (strcmp (name, "z") == 0 || strcmp (name, "b") == 0) {
	    return JS_NewFloat64 (ctx, value.z);
	}

	if constexpr (components >= 4) {
	    if (strcmp (name, "w") == 0 || strcmp (name, "a") == 0) {
		return JS_NewFloat64 (ctx, value.w);
	    }
	}
    }

    JSValue proto = JS_GetPrototype (ctx, obj_val);
    JSValue prop = JS_GetProperty (ctx, proto, atom);
    JS_FreeValue (ctx, proto);
    return prop;
}

template JSValue vector_property_get<2> (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver);
template JSValue vector_property_get<3> (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver);
template JSValue vector_property_get<4> (JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst receiver);

template <int components>
int vector_property_set (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
) {
    JSClassID classId = 0;
    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (obj_val, &classId));

    VEC_MAGIC_CHECK_ERROR (container, components);

    if (!JS_IsNumber (val)) {
	return -1;
    }

    const char* name = JS_AtomToCString (ctx, atom);

    if (name == nullptr) {
	return -1;
    }

    ScopeGuard guard ([&] { JS_FreeCString (ctx, name); });
    auto vec = vector_get<components> (container->value);
    float* into = nullptr;

    if (strcmp (name, "x") == 0 || strcmp (name, "r") == 0) {
	into = &vec.x;
    } else if (strcmp (name, "y") == 0 || strcmp (name, "g") == 0) {
	into = &vec.y;
    } else if constexpr (components >= 3) {
	if (strcmp (name, "z") == 0 || strcmp (name, "b") == 0) {
	    into = &vec.z;
	} else if constexpr (components >= 4) {
	    if (strcmp (name, "w") == 0 || strcmp (name, "a") == 0) {
		into = &vec.w;
	    }
	}
    }

    if (into == nullptr) {
	return 0;
    }

    double value = 0.0;
    JS_ToFloat64 (ctx, &value, val);

    *into = static_cast<float> (value);

    container->value.update (vec, DynamicValue::UpdateSource::Script);

    return 1;
}

template int vector_property_set<2> (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
);
template int vector_property_set<3> (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
);
template int vector_property_set<4> (
    JSContext* ctx, JSValueConst obj_val, JSAtom atom, JSValueConst val, JSValueConst receiver, int flags
);

template <int components> JSValue vector_copy (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;

    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    return container->adapter.instantiate (container->value, true);
}

template JSValue vector_copy<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_copy<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_copy<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_equals (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc == 0) {
	return JS_FALSE;
    }

    JSClassID classId = 0;

    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) otherVector {};
    if (!vector_try_get<components> (ctx, argv[0], otherVector)) {
	return JS_FALSE;
    }

    const auto vector = vector_get<components> (container->value);

    if constexpr (components == 2) {
	return vector.x == otherVector.x && vector.y == otherVector.y ? JS_TRUE : JS_FALSE;
    } else if constexpr (components == 3) {
	return vector.x == otherVector.x && vector.y == otherVector.y && vector.z == otherVector.z ? JS_TRUE : JS_FALSE;
    } else if constexpr (components == 4) {
	return vector.x == otherVector.x && vector.y == otherVector.y && vector.z == otherVector.z
		&& vector.w == otherVector.w
	    ? JS_TRUE
	    : JS_FALSE;
    }

    return JS_FALSE;
}

template JSValue vector_equals<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_equals<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_equals<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_length (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;

    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    return JS_NewFloat64 (ctx, glm::length (vector_get<components> (container->value)));
}

template JSValue vector_length<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_length<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_length<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
JSValue vector_lengthSqr (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;

    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    const auto v = vector_get<components> (container->value);
    return JS_NewFloat64 (ctx, glm::dot (v, v));
}

template JSValue vector_lengthSqr<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_lengthSqr<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_lengthSqr<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
JSValue vector_constructor (JSContext* ctx, JSValueConst new_target, int argc, JSValueConst* argv, int magic) {
    auto it = vectorAdapterInstances<components>.find (magic);

    if (it == vectorAdapterInstances<components>.end ()) {
	return JS_EXCEPTION;
    }

    JSValue result = it->second.instantiate ();
    JSClassID classId = 0;
    auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (result, &classId));

    if (!container || container->magic != (int)(VEC_OPAQUE_MAGIC + components)) {
	JS_FreeValue (ctx, result);
	return JS_EXCEPTION;
    }

    auto vec = vector_new<components> ();

    if (argc == 1) {
	if (JS_IsString (argv[0])) {
	    if (const char* s = JS_ToCString (ctx, argv[0])) {
		float vals[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		int n = 0;
		const char* p = s;
		while (*p && n < components) {
		    char* end = nullptr;
		    const float v = std::strtof (p, &end);
		    if (end == p) {
			break;
		    }
		    vals[n++] = v;
		    p = end;
		}
		JS_FreeCString (ctx, s);
		if (n == 1) {
		    vals[1] = vals[2] = vals[3] = vals[0];
		}
		if constexpr (components == 2) {
		    vec = glm::vec2 (vals[0], vals[1]);
		} else if constexpr (components == 3) {
		    vec = glm::vec3 (vals[0], vals[1], vals[2]);
		} else if constexpr (components == 4) {
		    vec = glm::vec4 (vals[0], vals[1], vals[2], vals[3]);
		}
	    }
	} else {
	    (void) vector_try_get<components> (ctx, argv[0], vec);
	}
    } else if (argc >= 2) {
	float vals[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	int outIdx = 0;
	for (int i = 0; i < argc && outIdx < components; ++i) {
	    if (JS_IsNumber (argv[i])) {
		double d = 0.0;
		JS_ToFloat64 (ctx, &d, argv[i]);
		vals[outIdx++] = static_cast<float> (d);
	    } else if (JS_IsObject (argv[i])) {
		JSValue x = JS_GetPropertyStr (ctx, argv[i], "x");
		JSValue y = JS_GetPropertyStr (ctx, argv[i], "y");
		JSValue z = JS_GetPropertyStr (ctx, argv[i], "z");
		JSValue w = JS_GetPropertyStr (ctx, argv[i], "w");
		if (JS_IsNumber (x) && outIdx < components) {
		    double d = 0.0;
		    JS_ToFloat64 (ctx, &d, x);
		    vals[outIdx++] = static_cast<float> (d);
		}
		if (JS_IsNumber (y) && outIdx < components) {
		    double d = 0.0;
		    JS_ToFloat64 (ctx, &d, y);
		    vals[outIdx++] = static_cast<float> (d);
		}
		if (JS_IsNumber (z) && outIdx < components) {
		    double d = 0.0;
		    JS_ToFloat64 (ctx, &d, z);
		    vals[outIdx++] = static_cast<float> (d);
		}
		if (JS_IsNumber (w) && outIdx < components) {
		    double d = 0.0;
		    JS_ToFloat64 (ctx, &d, w);
		    vals[outIdx++] = static_cast<float> (d);
		}
		JS_FreeValue (ctx, x);
		JS_FreeValue (ctx, y);
		JS_FreeValue (ctx, z);
		JS_FreeValue (ctx, w);
	    }
	}
	if constexpr (components == 2) {
	    vec = glm::vec2 (vals[0], vals[1]);
	} else if constexpr (components == 3) {
	    vec = glm::vec3 (vals[0], vals[1], vals[2]);
	} else if constexpr (components == 4) {
	    vec = glm::vec4 (vals[0], vals[1], vals[2], vals[3]);
	}
    }

    container->value.update (vec, DynamicValue::UpdateSource::Initialization);

    return result;
}

template JSValue vector_constructor<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
template JSValue vector_constructor<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
template JSValue vector_constructor<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);

template <int components> void vector_finalizer (JSRuntime* rt, JSValueConst val) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (val, &classId));

    if (!container || container->magic != (int)(VEC_OPAQUE_MAGIC + components)) {
	return;
    }

    // free container and the associated DynamicValue if temporal
    if (container->id != InvalidVectorInstanceId) {
	container->adapter.free (container->id);
    }

    delete container;
}

template void vector_finalizer<2> (JSRuntime* rt, JSValueConst val);
template void vector_finalizer<3> (JSRuntime* rt, JSValueConst val);
template void vector_finalizer<4> (JSRuntime* rt, JSValueConst val);

template <int components>
JSValue vector_normalize (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate (container->value, true);
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    const auto v = vector_get<components> (container->value);
    const float len = glm::length (v);
    newContainer->value.update (
	len > 0.0f ? (v / len) : vector_new<components> (), DynamicValue::UpdateSource::Script
    );

    return newVector;
}

template JSValue vector_normalize<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_normalize<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_normalize<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_add (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in add()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	vector_get<components> (container->value) + rhs, DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_add<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_add<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_add<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
JSValue vector_subtract (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in subtract()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	vector_get<components> (container->value) - rhs, DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_subtract<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_subtract<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_subtract<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
JSValue vector_multiply (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in multiply()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	vector_get<components> (container->value) * rhs, DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_multiply<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_multiply<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_multiply<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_divide (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in divide()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	vector_get<components> (container->value) / rhs, DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_divide<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_divide<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_divide<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_dot (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in dot()");
    }

    return JS_NewFloat64 (ctx, glm::dot (vector_get<components> (container->value), rhs));
}

template JSValue vector_dot<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_dot<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_dot<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_cross (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in cross()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::cross (vector_get<components> (container->value), rhs), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_cross<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_mix (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 2) {
	return JS_EXCEPTION;
    }

    if (!JS_IsNumber (argv[1])) {
	return JS_EXCEPTION;
    }

    double amount = 0.0;
    JS_ToFloat64 (ctx, &amount, argv[1]);

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in mix()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::mix (vector_get<components> (container->value), rhs, static_cast<float> (amount)),
	DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_mix<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_mix<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_mix<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_min (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in min()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::min (vector_get<components> (container->value), rhs), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_min<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_min<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_min<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_max (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc != 1) {
	return JS_UNDEFINED;
    }

    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    decltype (vector_new<components> ()) rhs {};
    if (!vector_try_get<components> (ctx, argv[0], rhs)) {
	return JS_ThrowTypeError (ctx, "Invalid vector operand in max()");
    }

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::max (vector_get<components> (container->value), rhs), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_max<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_max<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_max<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_abs (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::abs (vector_get<components> (container->value)), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_abs<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_abs<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_abs<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_sign (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::sign (vector_get<components> (container->value)), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_sign<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_sign<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_sign<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_round (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::round (vector_get<components> (container->value)), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_round<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_round<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_round<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_floor (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (
	glm::floor (vector_get<components> (container->value)), DynamicValue::UpdateSource::Initialization
    );

    return newVector;
}

template JSValue vector_floor<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_floor<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_floor<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components> JSValue vector_ceil (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    JSValue newVector = container->adapter.instantiate ();
    const auto* newContainer = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (newVector, &classId));
    const auto vector = vector_get<components> (container->value);

    VEC_MAGIC_CHECK_EXCEPTION (newContainer, components);

    newContainer->value.update (glm::ceil (vector), DynamicValue::UpdateSource::Initialization);

    return newVector;
}

template JSValue vector_ceil<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_ceil<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_ceil<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
JSValue vector_toString (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    const auto* container = static_cast<VectorOpaqueContainer<components>*> (JS_GetAnyOpaque (this_val, &classId));

    VEC_MAGIC_CHECK_EXCEPTION (container, components);

    return JS_NewString (ctx, container->value.toString ().c_str ());
}

template JSValue vector_toString<2> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_toString<3> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);
template JSValue vector_toString<4> (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv);

template <int components>
VectorAdapter<components>::VectorAdapter (ScriptEngine& engine) :
    ObjectAdapter (engine), m_instanceId (++VectorAdapterInstanceId), m_name ("Vec" + std::to_string (components)),
    m_exoticMethods (
	{
	    .get_property = vector_property_get<components>,
	    .set_property = vector_property_set<components>,
	}
    ) {
    vectorAdapterInstances<components>.emplace (this->m_instanceId, *this);
    this->registerType (
	{
	    .class_name = this->m_name.c_str (),
	    .finalizer = vector_finalizer<components>,
	    .exotic = &this->m_exoticMethods,
	}
    );

    JSContext* ctx = this->m_engine.getContext ();

    // build the prototype for the Vector and assign the required methods
    m_prototype = JS_NewObject (ctx);

    JSValue ctor = JS_NewCFunctionMagic (
	ctx, vector_constructor<components>, this->m_name.c_str (), components, JS_CFUNC_constructor_or_func_magic,
	this->m_instanceId
    );

    JS_SetConstructor (ctx, ctor, m_prototype);
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "copy", JS_NewCFunction (ctx, vector_copy<components>, "copy", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "equals", JS_NewCFunction (ctx, vector_equals<components>, "equals", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "length", JS_NewCFunction (ctx, vector_length<components>, "length", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "lengthSqr", JS_NewCFunction (ctx, vector_lengthSqr<components>, "lengthSqr", 0),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "normalize", JS_NewCFunction (ctx, vector_normalize<components>, "normalize", 0),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "add", JS_NewCFunction (ctx, vector_add<components>, "add", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "subtract", JS_NewCFunction (ctx, vector_subtract<components>, "subtract", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "multiply", JS_NewCFunction (ctx, vector_multiply<components>, "multiply", 1),
	JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "divide", JS_NewCFunction (ctx, vector_divide<components>, "divide", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "dot", JS_NewCFunction (ctx, vector_dot<components>, "dot", 1), JS_PROP_ENUMERABLE
    );
    if constexpr (components == 3) {
	JS_DefinePropertyValueStr (
	    ctx, m_prototype, "cross", JS_NewCFunction (ctx, vector_cross<components>, "cross", 1), JS_PROP_ENUMERABLE
	);
    }
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "mix", JS_NewCFunction (ctx, vector_mix<components>, "mix", 2), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "min", JS_NewCFunction (ctx, vector_min<components>, "min", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "max", JS_NewCFunction (ctx, vector_max<components>, "max", 1), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "abs", JS_NewCFunction (ctx, vector_abs<components>, "abs", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "sign", JS_NewCFunction (ctx, vector_sign<components>, "sign", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "round", JS_NewCFunction (ctx, vector_round<components>, "round", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "floor", JS_NewCFunction (ctx, vector_floor<components>, "floor", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "ceil", JS_NewCFunction (ctx, vector_ceil<components>, "ceil", 0), JS_PROP_ENUMERABLE
    );
    JS_DefinePropertyValueStr (
	ctx, m_prototype, "toString", JS_NewCFunction (ctx, vector_toString<components>, "toString", 0),
	JS_PROP_ENUMERABLE
    );

    JS_SetClassProto (ctx, this->m_classId, JS_DupValue (ctx, m_prototype));
    JS_DefinePropertyValueStr (
	ctx, this->m_engine.getGlobalThis (), this->m_name.c_str (), ctor,
	JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE
    );
}

template <int components> void VectorAdapter<components>::releasePrototype () {
    if (!JS_IsUndefined (this->m_prototype) && this->m_engine.getContext () != nullptr) {
	JS_FreeValue (this->m_engine.getContext (), this->m_prototype);
	this->m_prototype = JS_UNDEFINED;
    }
}

template <int components> VectorAdapter<components>::~VectorAdapter () {
    vectorAdapterInstances<components>.erase (this->m_instanceId);
    this->releasePrototype ();
}

template <int components> JSValue VectorAdapter<components>::instantiate (ScriptableObject& object) {
    throw std::runtime_error ("Cannot create a Vector instance from a ScriptableObject");
}

template <int components> JSValue VectorAdapter<components>::instantiate (DynamicValue& value) {
    JSValue result = this->ObjectAdapter::instantiate (value);
    JS_SetOpaque (
	result,
	new VectorOpaqueContainer<components> {
	    .magic = VEC_OPAQUE_MAGIC + components,
	    .adapter = *this,
	    .value = value,
	    .id = InvalidVectorInstanceId,
	}
    );

    return result;
}

template <int components> JSValue VectorAdapter<components>::instantiate (DynamicValue& source, bool temporal) {
    auto value = std::make_unique<DynamicValue> (source);
    uint32_t id = ++VectorInstanceId;
    JSValue result = this->ObjectAdapter::instantiate (*value);
    JS_SetOpaque (
	result,
	new VectorOpaqueContainer<components> {
	    .magic = VEC_OPAQUE_MAGIC + components,
	    .adapter = *this,
	    .value = *value,
	    .id = id,
	}
    );

    this->m_values.emplace (id, std::move (value));

    return result;
}

template <int components> JSValue VectorAdapter<components>::instantiate () {
    auto value = std::make_unique<DynamicValue> (vector_new<components> ());
    uint32_t id = ++VectorInstanceId;
    JSValue result = this->ObjectAdapter::instantiate (*value);
    JS_SetOpaque (
	result,
	new VectorOpaqueContainer<components> {
	    .magic = VEC_OPAQUE_MAGIC + components,
	    .adapter = *this,
	    .value = *value,
	    .id = id,
	}
    );

    this->m_values.emplace (id, std::move (value));

    return result;
}

template <int components> void VectorAdapter<components>::free (uint32_t vectorId) {
    auto it = this->m_values.find (vectorId);

    if (it != this->m_values.end ()) {
	this->m_values.erase (it);
    }
}

namespace WallpaperEngine::Scripting::Adapters {
template class VectorAdapter<2>;
template class VectorAdapter<3>;
template class VectorAdapter<4>;
} // namespace WallpaperEngine::Scripting::Adapters
