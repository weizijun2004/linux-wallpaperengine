#pragma once

#include "WallpaperEngine/Input/MouseInput.h"

#include <glm/vec2.hpp>

namespace WallpaperEngine::Render::Drivers {
class GLFWOpenGLDriver;
}

#ifdef ENABLE_X11
struct _XDisplay;
#endif

namespace WallpaperEngine::Input::Drivers {
/**
 * Handles mouse input for the background
 */
class GLFWMouseInput final : public MouseInput {
public:
    explicit GLFWMouseInput (const Render::Drivers::GLFWOpenGLDriver& driver);
    ~GLFWMouseInput () override;

    /**
     * Takes current mouse position and updates it
     */
    void update () override;

    /**
     * The virtual pointer's position
     */
    [[nodiscard]] glm::dvec2 position () const override;

    /**
     * @return The status of the mouse's left click
     */
    [[nodiscard]] MouseClickStatus leftClick () const override;

    /**
     * @return The status of the mouse's right click
     */
    [[nodiscard]] MouseClickStatus rightClick () const override;

private:
    const Render::Drivers::GLFWOpenGLDriver& m_driver;

    /**
     * The current mouse position
     */
    glm::dvec2 m_mousePosition = {};
    glm::dvec2 m_reportedPosition = {};
    MouseClickStatus m_leftClick = Released;
    MouseClickStatus m_rightClick = Released;
#ifdef ENABLE_X11
    _XDisplay* m_x11Display = nullptr;
    bool m_x11InitAttempted = false;
#endif
};
} // namespace WallpaperEngine::Input::Drivers
