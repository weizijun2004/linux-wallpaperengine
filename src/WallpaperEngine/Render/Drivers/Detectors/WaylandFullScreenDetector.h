#pragma once

#ifdef ENABLE_WAYLAND

#include <cstdint>
#include <glm/vec4.hpp>
#include <map>
#include <set>
#include <string>

#include "FullScreenDetector.h"

struct wl_display;
struct wl_output;
struct wl_registry;
struct zwlr_foreign_toplevel_handle_v1;
struct zwlr_foreign_toplevel_manager_v1;
struct zxdg_output_manager_v1;
struct zxdg_output_v1;

namespace WallpaperEngine::Render::Drivers {
class VideoDriver;
class WaylandOpenGLDriver;

namespace Detectors {

class WaylandFullScreenDetector;

struct WaylandToplevelState {
    zwlr_foreign_toplevel_handle_v1* handle = nullptr;
    bool pendingFullscreen = false;
    bool currentFullscreen = false;
    bool pendingActivated = false;
    bool currentActivated = false;
    std::string pendingAppId {};
    std::string currentAppId {};
    std::set<wl_output*> outputs {};
    WaylandFullScreenDetector* detector = nullptr;
};

struct WaylandOutputBinding {
    uint32_t globalName = 0;
    wl_output* output = nullptr;
    zxdg_output_v1* xdgOutput = nullptr;
    std::string name {};
    WaylandFullScreenDetector* detector = nullptr;
};

class WaylandFullScreenDetector final : public FullScreenDetector {
public:
    explicit WaylandFullScreenDetector (Application::ApplicationContext& appContext, VideoDriver& driver);
    ~WaylandFullScreenDetector () override;

    [[nodiscard]] bool anythingFullscreen () const override;
    void prepareEventWait (std::vector<Application::EventLoop::Watch>& watches) override;
    void processEvents () override;
    void reset () override;

private:
    WaylandOpenGLDriver* m_driver = nullptr;
    wl_display* m_display = nullptr;
    bool m_ownsDisplay = false;
    bool m_readPrepared = false;
    short m_pollRevents = 0;
    wl_registry* m_registry = nullptr;
    zwlr_foreign_toplevel_manager_v1* m_toplevelManager = nullptr;
    zxdg_output_manager_v1* m_xdgOutputManager = nullptr;

    std::set<WaylandToplevelState*> m_toplevels {};
    std::map<uint32_t, WaylandOutputBinding*> m_outputs {};
    std::map<wl_output*, std::string> m_outputNames {};

    void attachXdgOutput (WaylandOutputBinding* binding);

    friend void
    handleGlobal (void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version);
    friend void handleGlobalRemoved (void* data, struct wl_registry* registry, uint32_t id);
    friend void handleToplevel (
	void* data, struct zwlr_foreign_toplevel_manager_v1* manager, struct zwlr_foreign_toplevel_handle_v1* handle
    );
    friend void handleFinished (void* data, struct zwlr_foreign_toplevel_manager_v1* manager);
    friend void toplevelHandleClosed (void* data, struct zwlr_foreign_toplevel_handle_v1* handle);
    friend void outputHandleName (void* data, struct wl_output* output, const char* name);
    friend void xdgOutputHandleName (void* data, struct zxdg_output_v1* xdgOutput, const char* name);
};
} // namespace Detectors
} // namespace WallpaperEngine::Render::Drivers

#endif /* ENABLE_WAYLAND */
