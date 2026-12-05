#pragma once

#include "ObjectAdapter.h"

namespace WallpaperEngine::Scripting::Adapters {
class ScriptableObjectAdapter : public ObjectAdapter {
public:
    explicit ScriptableObjectAdapter (ScriptEngine& engine, std::string name);
    ~ScriptableObjectAdapter () override;

    JSValue instantiate (ScriptableObject& object) override;
    JSValue instantiate (Data::Model::DynamicValue& value) override;

    [[nodiscard]] JSClassID getAnimationClassId () const { return m_animationClassId; }
    void releasePrototype ();

private:
    JSClassExoticMethods m_exoticMethods;
    std::string m_name;
    JSValue m_prototype = JS_UNDEFINED;
    JSClassID m_animationClassId = 0;
    JSClassDef m_animationDefinition {};
};
} // namespace WallpaperEngine::Scripting::Adapters
