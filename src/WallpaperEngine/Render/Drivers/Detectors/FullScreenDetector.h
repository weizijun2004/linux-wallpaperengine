#pragma once

#include <vector>

#include "WallpaperEngine/Application/ApplicationContext.h"
#include "WallpaperEngine/Application/EventLoop.h"

namespace WallpaperEngine::Render::Drivers::Detectors {
class FullScreenDetector {
public:
    explicit FullScreenDetector (Application::ApplicationContext& appContext);
    virtual ~FullScreenDetector () = default;

    /**
     * @return If anything is fullscreen
     */
    [[nodiscard]] virtual bool anythingFullscreen () const;
    /**
     * Registers non-blocking poll() watches if this detector owns its own event fd.
     */
    virtual void prepareEventWait (std::vector<Application::EventLoop::Watch>&) { }
    /**
     * Finalizes any prepared wait and dispatches pending events without blocking.
     */
    virtual void processEvents () { }
    /**
     * Restarts the fullscreen detector, specially useful if there's any resources tied to the output driver
     */
    virtual void reset ();
    /**
     * @return The application context using this detector
     */
    [[nodiscard]] Application::ApplicationContext& getApplicationContext () const;

private:
    Application::ApplicationContext& m_applicationContext;
};
} // namespace WallpaperEngine::Render::Drivers::Detectors