#pragma once

#include "WallpaperEngine/Application/EventLoop.h"
#include "WallpaperEngine/Input/InputContext.h"
#include "WallpaperEngine/Input/MouseInput.h"
#include "WallpaperEngine/Render/Drivers/Output/Output.h"
#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <string>
#include <vector>

namespace WallpaperEngine::Application {
class WallpaperApplication;
}

namespace WallpaperEngine::Input {
class InputContext;
}

namespace WallpaperEngine::Render::Drivers {
namespace Detectors {
    class FullScreenDetector;
}

class VideoDriver {
public:
    explicit VideoDriver (WallpaperApplication& app, Input::MouseInput& mouseInput);
    virtual ~VideoDriver () = default;

    /**
     * @return The current output in use
     */
    [[nodiscard]] virtual Output::Output& getOutput () = 0;
    /**
     * @return The time that has passed since the driver started
     */
    [[nodiscard]] virtual float getRenderTime () const = 0;
    /**
     * @return If a close was requested by the OS
     */
    virtual bool closeRequested () = 0;
    /**
     * @param size The new size for the window
     */
    virtual void resizeWindow (glm::ivec2 size) = 0;
    /**
     * @param positionAndSize The new size and position of the window
     */
    virtual void resizeWindow (glm::ivec4 positionAndSize) = 0;
    /**
     * Shows the window created by the driver
     */
    virtual void showWindow () = 0;
    /**
     * Hides the window created by the driver
     */
    virtual void hideWindow () = 0;
    /**
     * @return The size of the framebuffer available for the driver
     */
    [[nodiscard]] virtual glm::ivec2 getFramebufferSize () const = 0;
    /**
     * @return The number of rendered logical frames since the start of the driver
     */
    [[nodiscard]] virtual uint32_t getFrameCounter () const;
    /**
     * Advances the logical frame counter once per application render tick.
     */
    void advanceFrameCounter ();
    /**
     * @param name
     * @return GetProcAddress for this video driver
     */
    [[nodiscard]] virtual void* getProcAddress (const char* name) const = 0;
    /**
     * @return Native Wayland wl_display* if running on Wayland, otherwise nullptr (used for MPV hwdec interop)
     */
    [[nodiscard]] virtual void* getWaylandDisplay () const { return nullptr; }
    /**
     * @return Native X11 Display* if running on X11, otherwise nullptr (used for MPV hwdec interop)
     */
    [[nodiscard]] virtual void* getX11Display () const { return nullptr; }
    /**
     * @return True when OS/display/fullscreen events wake EventLoop::wait() via file descriptors
     */
    [[nodiscard]] virtual bool isEventDriven () const { return false; }
    /**
     * Registers non-blocking poll() watches before EventLoop::wait().
     */
    virtual void prepareEventWait (std::vector<Application::EventLoop::Watch>&) { }
    /**
     * Finalizes any prepared wait and dispatches pending OS/display events without rendering or sleeping.
     */
    virtual void processEvents () = 0;
    /**
     * @return True if at least one active viewport is ready to receive a newly rendered frame
     */
    [[nodiscard]] virtual bool hasReadyViewport () const { return true; }
    /**
     * @return True if an active viewport became ready after the latest logical frame was simulated
     *         and still needs to present that frame (e.g. staggered multi-monitor vblanks or hotplug).
     */
    [[nodiscard]] virtual bool hasCatchupViewport () const { return false; }
    /**
     * Renders and presents the current frame onto all ready viewports without sleeping.
     */
    virtual void renderFrame () = 0;
    /**
     * Presents the already-simulated current frame to any viewports that became ready after renderFrame().
     */
    virtual void presentCatchupViewports () { }
    /**
     * Re-presents the last rendered frame while paused if the windowing system requires a repaint (e.g. X11 Expose).
     */
    virtual void presentIfNeededWhilePaused () { }
    /**
     * @return The app that owns this driver
     */
    [[nodiscard]] WallpaperApplication& getApp () const;

    /**
     * @return The input context in use by this driver
     */
    [[nodiscard]] Input::InputContext& getInputContext ();

private:
    /** App that owns this driver */
    WallpaperApplication& m_app;
    Input::InputContext m_inputContext;
    uint32_t m_frameCounter = 0;
};
} // namespace WallpaperEngine::Render::Drivers