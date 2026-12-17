#pragma once

#ifdef ENABLE_WAYLAND

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glew.h>
#include <chrono>
#include <functional>
#include <string>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>

#include "WallpaperEngine/Application/ApplicationContext.h"
#include "WallpaperEngine/Application/WallpaperApplication.h"
#include "WallpaperEngine/Input/Drivers/WaylandMouseInput.h"
#include "WallpaperEngine/Render/Drivers/Detectors/WaylandFullScreenDetector.h"
#include "WallpaperEngine/Render/Drivers/Output/WaylandOutput.h"
#include "WallpaperEngine/Render/Drivers/Output/WaylandOutputViewport.h"
#include "WallpaperEngine/Render/Drivers/VideoDriver.h"

namespace WallpaperEngine::Application {
class ApplicationContext;
class WallpaperApplication;
} // namespace WallpaperEngine::Application

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct zxdg_output_manager_v1;

namespace WallpaperEngine::Render::Drivers {
using namespace WallpaperEngine::Application;
using namespace WallpaperEngine::Input::Drivers;
class WaylandOpenGLDriver;

namespace Output {
    class WaylandOutputViewport;
    class WaylandOutput;
} // namespace Output

class WaylandOpenGLDriver final : public VideoDriver {
    friend class Output::WaylandOutput;

public:
    using OutputRemovedCallback = std::function<void (wl_output*)>;

    struct SEGLContext {
	EGLDisplay display = EGL_NO_DISPLAY;
	EGLConfig config = nullptr;
	EGLContext context = EGL_NO_CONTEXT;
	PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC eglCreatePlatformWindowSurfaceEXT = nullptr;
    };

    struct WaylandContext {
	wl_display* display = nullptr;
	wl_registry* registry = nullptr;
	wl_compositor* compositor = nullptr;
	wl_shm* shm = nullptr;
	zwlr_layer_shell_v1* layerShell = nullptr;
	wl_seat* seat = nullptr;
	wl_pointer* pointer = nullptr;
	zxdg_output_manager_v1* xdgOutputManager = nullptr;
    };

    explicit WaylandOpenGLDriver (ApplicationContext& context, WallpaperApplication& app);
    ~WaylandOpenGLDriver () override;

    [[nodiscard]] Output::Output& getOutput () override;
    [[nodiscard]] float getRenderTime () const override;
    bool closeRequested () override;
    void resizeWindow (glm::ivec2 size) override;
    void resizeWindow (glm::ivec4 sizeandpos) override;
    void showWindow () override;
    void hideWindow () override;
    [[nodiscard]] glm::ivec2 getFramebufferSize () const override;
    [[nodiscard]] void* getProcAddress (const char* name) const override;
    [[nodiscard]] void* getWaylandDisplay () const override { return this->m_waylandContext.display; }
    [[nodiscard]] bool isEventDriven () const override { return true; }
    void prepareEventWait (std::vector<Application::EventLoop::Watch>& watches) override;
    void processEvents () override;
    [[nodiscard]] bool hasReadyViewport () const override;
    [[nodiscard]] bool hasCatchupViewport () const override;
    void renderFrame () override;
    void presentCatchupViewports () override;

    void onLayerClose (Output::WaylandOutputViewport*);
    void onGlobalRemoved (uint32_t id);
    void destroyViewport (Output::WaylandOutputViewport* viewport);
    Output::WaylandOutputViewport* surfaceToViewport (const wl_surface*) const;
    [[nodiscard]] std::string findOutputName (const wl_output* output) const;
    void setOutputRemovedCallback (OutputRemovedCallback callback);
    [[nodiscard]] bool isRegistryInitialized () const { return this->m_registryInitialized; }

    Output::WaylandOutputViewport* viewportInFocus = nullptr;

    [[nodiscard]] SEGLContext* getEGLContext ();
    [[nodiscard]] WaylandContext* getWaylandContext ();

    /** List of available screens */
    std::vector<Output::WaylandOutputViewport*> m_screens = {};

private:
    /** The output used by the driver */
    Output::WaylandOutput m_output;
    /** The EGL context in use */
    SEGLContext m_eglContext = {};
    /** The Wayland context in use */
    WaylandContext m_waylandContext = {};
    mutable bool m_requestedExit = false;

    void initWaylandRegistry ();
    void setupOutputLayerSurfaces ();
    void setupPendingOutputs ();
    void renderViewports (bool catchupOnly);
    void flushDisplay ();
    [[nodiscard]] bool shouldSetupOutput (const std::string& name) const;
    void initEGL ();
    void initGLEW ();
    void finishEGL () const;

    bool m_registryInitialized = false;
    bool m_readPrepared = false;
    short m_pollRevents = 0;
    OutputRemovedCallback m_outputRemovedCallback {};
    ApplicationContext& m_context;
    WaylandMouseInput m_mouseInput;

    std::chrono::steady_clock::time_point renderStart = std::chrono::steady_clock::now ();
};
} // namespace WallpaperEngine::Render::Drivers
#endif /* ENABLE_WAYLAND */