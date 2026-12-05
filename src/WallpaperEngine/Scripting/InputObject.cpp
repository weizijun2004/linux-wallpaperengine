#include "InputObject.h"

#include "EngineObject.h"
#include "ScriptEngine.h"
#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Input/InputContext.h"
#include "WallpaperEngine/Input/MouseInput.h"
#include "WallpaperEngine/Render/Camera.h"
#include "WallpaperEngine/Render/RenderContext.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using namespace WallpaperEngine::Scripting;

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
} // namespace

JSValue get_cursor_world_position (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* input = static_cast<InputObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!input) {
	return JS_UNDEFINED;
    }

    const auto* pos = input->getScene ().getMousePositionNormalized ();
    const float sceneW = input->getScene ().getCamera ().getWidth ();
    const float sceneH = input->getScene ().getCamera ().getHeight ();

    WallpaperEngine::Data::Model::DynamicValue worldPos (glm::vec3 (pos->x * sceneW, pos->y * sceneH, 0.0f));
    return input->getScene ().getScriptEngine ().getAdapters ().vec3->instantiate (worldPos, true);
}

JSValue get_cursor_screen_position (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* input = static_cast<InputObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!input) {
	return JS_UNDEFINED;
    }

    const auto* position = input->getScene ().getMousePositionNormalized ();
    WallpaperEngine::Data::Model::DynamicValue screenPos (*position);
    return input->getScene ().getScriptEngine ().getAdapters ().vec2->instantiate (screenPos, true);
}

JSValue get_cursor_left_down (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* input = static_cast<InputObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!input) {
	return JS_FALSE;
    }

    const bool down = input->getScene ().getContext ().getInputContext ().getMouseInput ().leftClick ()
	== WallpaperEngine::Input::MouseClickStatus::Clicked;
    return JS_NewBool (ctx, down);
}

JSValue get_cursor_right_down (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    JSClassID classId = 0;
    auto* input = static_cast<InputObject*> (JS_GetAnyOpaque (this_val, &classId));
    if (!input) {
	return JS_FALSE;
    }

    const bool down = input->getScene ().getContext ().getInputContext ().getMouseInput ().rightClick ()
	== WallpaperEngine::Input::MouseClickStatus::Clicked;
    return JS_NewBool (ctx, down);
}

JSValue input_set_value (JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) { return JS_EXCEPTION; }

InputObject::InputObject (ScriptEngine& engine, Render::Wallpapers::CScene& scene) :
    m_scene (scene), m_engine (engine), m_classId (0) {
    this->m_definition = { .class_name = "IInput" };
    JS_NewClassID (this->m_engine.getRuntime (), &this->m_classId);
    JS_NewClass (this->m_engine.getRuntime (), this->m_classId, &this->m_definition);

    JSContext* ctx = this->m_engine.getContext ();
    this->m_instance = JS_NewObjectClass (ctx, this->m_classId);

    JS_DupValue (ctx, this->m_instance);
    JS_SetOpaque (this->m_instance, this);

    defineGetSetProp (ctx, this->m_instance, "cursorWorldPosition", get_cursor_world_position, input_set_value);
    defineGetSetProp (ctx, this->m_instance, "cursorScreenPosition", get_cursor_screen_position, input_set_value);
    defineGetSetProp (ctx, this->m_instance, "cursorLeftDown", get_cursor_left_down, input_set_value);
    defineGetSetProp (ctx, this->m_instance, "cursorRightDown", get_cursor_right_down, input_set_value);
}

InputObject::~InputObject () { JS_FreeValue (this->m_engine.getContext (), this->m_instance); }
