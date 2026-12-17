#include "WaylandFullScreenDetector.h"

#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Drivers/VideoFactories.h"
#include "WallpaperEngine/Render/Drivers/WaylandOpenGLDriver.h"

#define class _class
#define namespace _namespace
#define static
extern "C" {
#include "wlr-foreign-toplevel-management-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
}
#undef class
#undef namespace
#undef static

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <set>
#include <string>
#include <string_view>

namespace WallpaperEngine::Render::Drivers::Detectors {

namespace {

    bool icontains (std::string_view haystack, std::string_view needle) {
	if (needle.empty ()) {
	    return true;
	}
	if (haystack.empty ()) {
	    return false;
	}

	auto toLower = [] (unsigned char c) {
	    if (c >= 'A' && c <= 'Z') {
		return static_cast<unsigned char> (c - 'A' + 'a');
	    }
	    return c;
	};

	for (size_t i = 0; i + needle.size () <= haystack.size (); ++i) {
	    bool match = true;
	    for (size_t j = 0; j < needle.size (); ++j) {
		if (toLower (static_cast<unsigned char> (haystack[i + j]))
		    != toLower (static_cast<unsigned char> (needle[j]))) {
		    match = false;
		    break;
		}
	    }
	    if (match) {
		return true;
	    }
	}

	return false;
    }

    bool isRelevant (
	const WallpaperEngine::Application::ApplicationContext& ctx, const bool fullscreen, const bool activated,
	const std::string& appId
    ) {
	if (!fullscreen) {
	    return false;
	}

	if (ctx.settings.render.pauseOnFullscreenOnlyWhenActive && !activated) {
	    return false;
	}

	if (!appId.empty ()) {
	    for (const auto& ignore : ctx.settings.render.fullscreenPauseIgnoreAppIds) {
		if (ignore.empty ()) {
		    continue;
		}
		if (icontains (appId, ignore)) {
		    return false;
		}
	    }
	}

	return true;
    }

    void toplevelHandleTitle (void*, struct zwlr_foreign_toplevel_handle_v1*, const char*) { }

    void toplevelHandleAppId (void* data, struct zwlr_foreign_toplevel_handle_v1*, const char* appId) {
	const auto state = static_cast<WaylandToplevelState*> (data);
	state->pendingAppId = appId ? appId : "";
    }

    void toplevelHandleOutputEnter (void* data, struct zwlr_foreign_toplevel_handle_v1*, struct wl_output* output) {
	const auto state = static_cast<WaylandToplevelState*> (data);
	if (output != nullptr) {
	    state->outputs.insert (output);
	}
    }

    void toplevelHandleOutputLeave (void* data, struct zwlr_foreign_toplevel_handle_v1*, struct wl_output* output) {
	const auto state = static_cast<WaylandToplevelState*> (data);
	if (output != nullptr) {
	    state->outputs.erase (output);
	}
    }

    void
    toplevelHandleParent (void*, struct zwlr_foreign_toplevel_handle_v1*, struct zwlr_foreign_toplevel_handle_v1*) { }

    void toplevelHandleState (void* data, struct zwlr_foreign_toplevel_handle_v1*, struct wl_array* state) {
	const auto toplevel = static_cast<WaylandToplevelState*> (data);
	const auto begin = static_cast<uint32_t*> (state->data);

	toplevel->pendingFullscreen = false;
	toplevel->pendingActivated = false;

	for (auto it = begin; it < begin + state->size / sizeof (uint32_t); ++it) {
	    if (*it == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) {
		toplevel->pendingFullscreen = true;
	    }
	    if (*it == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) {
		toplevel->pendingActivated = true;
	    }
	}
    }

    void toplevelHandleDone (void* data, struct zwlr_foreign_toplevel_handle_v1*) {
	const auto toplevel = static_cast<WaylandToplevelState*> (data);
	toplevel->currentFullscreen = toplevel->pendingFullscreen;
	toplevel->currentActivated = toplevel->pendingActivated;
	toplevel->currentAppId = toplevel->pendingAppId;
    }

    void outputHandleGeometry (
	void*, struct wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t
    ) { }

    void outputHandleMode (void*, struct wl_output*, uint32_t, int32_t, int32_t, int32_t) { }

    void outputHandleDone (void*, struct wl_output*) { }

    void outputHandleScale (void*, struct wl_output*, int32_t) { }

    void outputHandleDescription (void*, struct wl_output*, const char*) { }

    void xdgOutputHandleLogicalPosition (void*, struct zxdg_output_v1*, int32_t, int32_t) { }

    void xdgOutputHandleLogicalSize (void*, struct zxdg_output_v1*, int32_t, int32_t) { }

    void xdgOutputHandleDone (void*, struct zxdg_output_v1*) { }

    void xdgOutputHandleDescription (void*, struct zxdg_output_v1*, const char*) { }

} // anonymous namespace

void outputHandleName (void* data, struct wl_output* output, const char* name) {
    const auto binding = static_cast<WaylandOutputBinding*> (data);
    if (name && *name) {
	binding->name = name;
	binding->detector->m_outputNames[output] = binding->name;
    }
}

void xdgOutputHandleName (void* data, struct zxdg_output_v1*, const char* name) {
    const auto binding = static_cast<WaylandOutputBinding*> (data);
    if (name && *name && binding->name.empty ()) {
	binding->name = name;
	binding->detector->m_outputNames[binding->output] = binding->name;
    }
}

void toplevelHandleClosed (void* data, struct zwlr_foreign_toplevel_handle_v1* handle) {
    const auto toplevel = static_cast<WaylandToplevelState*> (data);
    if (toplevel->detector != nullptr) {
	toplevel->detector->m_toplevels.erase (toplevel);
    }
    zwlr_foreign_toplevel_handle_v1_destroy (handle);
    delete toplevel;
}

constexpr struct zwlr_foreign_toplevel_handle_v1_listener toplevelHandleListener = {
    .title = toplevelHandleTitle,
    .app_id = toplevelHandleAppId,
    .output_enter = toplevelHandleOutputEnter,
    .output_leave = toplevelHandleOutputLeave,
    .state = toplevelHandleState,
    .done = toplevelHandleDone,
    .closed = toplevelHandleClosed,
    .parent = toplevelHandleParent,
};

constexpr struct wl_output_listener detectorOutputListener = {
    .geometry = outputHandleGeometry,
    .mode = outputHandleMode,
    .done = outputHandleDone,
    .scale = outputHandleScale,
    .name = outputHandleName,
    .description = outputHandleDescription,
};

constexpr struct zxdg_output_v1_listener detectorXdgOutputListener = {
    .logical_position = xdgOutputHandleLogicalPosition,
    .logical_size = xdgOutputHandleLogicalSize,
    .done = xdgOutputHandleDone,
    .name = xdgOutputHandleName,
    .description = xdgOutputHandleDescription,
};

void handleToplevel (
    void* data, struct zwlr_foreign_toplevel_manager_v1*, struct zwlr_foreign_toplevel_handle_v1* handle
) {
    const auto detector = static_cast<WaylandFullScreenDetector*> (data);
    const auto toplevel = new WaylandToplevelState {
	.handle = handle,
	.detector = detector,
    };
    detector->m_toplevels.insert (toplevel);
    zwlr_foreign_toplevel_handle_v1_add_listener (handle, &toplevelHandleListener, toplevel);
}

void handleFinished (void* data, struct zwlr_foreign_toplevel_manager_v1* manager) {
    const auto detector = static_cast<WaylandFullScreenDetector*> (data);
    if (detector != nullptr && detector->m_toplevelManager == manager) {
	detector->m_toplevelManager = nullptr;
    }
    zwlr_foreign_toplevel_manager_v1_destroy (manager);
}

constexpr struct zwlr_foreign_toplevel_manager_v1_listener toplevelManagerListener = {
    .toplevel = handleToplevel,
    .finished = handleFinished,
};

void WaylandFullScreenDetector::attachXdgOutput (WaylandOutputBinding* binding) {
    if (!this->m_xdgOutputManager || !binding || binding->xdgOutput || !binding->output) {
	return;
    }
    binding->xdgOutput = zxdg_output_manager_v1_get_xdg_output (this->m_xdgOutputManager, binding->output);
    if (binding->xdgOutput) {
	zxdg_output_v1_add_listener (binding->xdgOutput, &detectorXdgOutputListener, binding);
    }
}

void handleGlobal (void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    const auto detector = static_cast<WaylandFullScreenDetector*> (data);
    if (strcmp (interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
	if (detector->m_toplevelManager != nullptr) {
	    zwlr_foreign_toplevel_manager_v1_destroy (detector->m_toplevelManager);
	    detector->m_toplevelManager = nullptr;
	}
	const uint32_t bindVersion = std::max<uint32_t> (1u, std::min<uint32_t> (version, 3u));
	detector->m_toplevelManager = static_cast<zwlr_foreign_toplevel_manager_v1*> (
	    wl_registry_bind (registry, name, &zwlr_foreign_toplevel_manager_v1_interface, bindVersion)
	);
	if (detector->m_toplevelManager) {
	    zwlr_foreign_toplevel_manager_v1_add_listener (
		detector->m_toplevelManager, &toplevelManagerListener, detector
	    );
	}
    } else if (detector->m_ownsDisplay && strcmp (interface, wl_output_interface.name) == 0) {
	const uint32_t bindVersion = std::max<uint32_t> (1u, std::min<uint32_t> (version, 4u));
	auto* output = static_cast<wl_output*> (wl_registry_bind (registry, name, &wl_output_interface, bindVersion));
	if (output) {
	    auto* binding = new WaylandOutputBinding {
		.globalName = name,
		.output = output,
		.xdgOutput = nullptr,
		.name = {},
		.detector = detector,
	    };
	    wl_output_add_listener (output, &detectorOutputListener, binding);
	    detector->m_outputs[name] = binding;
	    detector->attachXdgOutput (binding);
	}
    } else if (detector->m_ownsDisplay && strcmp (interface, zxdg_output_manager_v1_interface.name) == 0) {
	if (detector->m_xdgOutputManager != nullptr) {
	    zxdg_output_manager_v1_destroy (detector->m_xdgOutputManager);
	    detector->m_xdgOutputManager = nullptr;
	}
	const uint32_t bindVersion = std::max<uint32_t> (1u, std::min<uint32_t> (version, 3u));
	detector->m_xdgOutputManager = static_cast<zxdg_output_manager_v1*> (
	    wl_registry_bind (registry, name, &zxdg_output_manager_v1_interface, bindVersion)
	);
	for (auto& [_, binding] : detector->m_outputs) {
	    detector->attachXdgOutput (binding);
	}
    }
}

void handleGlobalRemoved (void* data, struct wl_registry*, uint32_t id) {
    const auto detector = static_cast<WaylandFullScreenDetector*> (data);
    const auto it = detector->m_outputs.find (id);
    if (it == detector->m_outputs.end ()) {
	return;
    }

    WaylandOutputBinding* binding = it->second;
    if (binding != nullptr) {
	if (binding->output != nullptr) {
	    detector->m_outputNames.erase (binding->output);
	    for (auto* toplevel : detector->m_toplevels) {
		toplevel->outputs.erase (binding->output);
	    }
	}
	if (binding->xdgOutput != nullptr) {
	    zxdg_output_v1_destroy (binding->xdgOutput);
	}
	if (binding->output != nullptr) {
	    wl_output_destroy (binding->output);
	}
	delete binding;
    }
    detector->m_outputs.erase (it);
}

constexpr struct wl_registry_listener registryListener = {
    .global = handleGlobal,
    .global_remove = handleGlobalRemoved,
};

WaylandFullScreenDetector::WaylandFullScreenDetector (
    Application::ApplicationContext& appContext, VideoDriver& driver
) : FullScreenDetector (appContext) {
    if (auto* wlDriver = dynamic_cast<WaylandOpenGLDriver*> (&driver);
	wlDriver != nullptr && wlDriver->getWaylandContext ()->display != nullptr) {
	// Option A: share WaylandOpenGLDriver's existing wl_display and wl_output bindings.
	this->m_driver = wlDriver;
	this->m_display = wlDriver->getWaylandContext ()->display;
	this->m_ownsDisplay = false;
	this->m_driver->setOutputRemovedCallback ([this] (wl_output* removedOutput) {
	    for (auto* toplevel : this->m_toplevels) {
		toplevel->outputs.erase (removedOutput);
	    }
	});
    } else {
	// Fallback when running a non-Wayland driver (e.g. GLFW preview window) inside a Wayland session.
	this->m_display = wl_display_connect (nullptr);
	if (!this->m_display) {
	    sLog.exception ("Failed to query wayland display");
	}
	this->m_ownsDisplay = true;
    }

    this->m_registry = wl_display_get_registry (this->m_display);
    wl_registry_add_listener (this->m_registry, &registryListener, this);
    wl_display_roundtrip (this->m_display); // bind globals (toplevel manager, plus outputs if standalone)
    if (!this->m_toplevelManager) {
	sLog.out ("Fullscreen detection not supported by your Wayland compositor");
    } else {
	wl_display_roundtrip (this->m_display); // load initial toplevel states (and output names if standalone)
    }
}

WaylandFullScreenDetector::~WaylandFullScreenDetector () {
    if (this->m_readPrepared && this->m_display != nullptr) {
	wl_display_cancel_read (this->m_display);
	this->m_readPrepared = false;
    }

    if (this->m_driver != nullptr) {
	this->m_driver->setOutputRemovedCallback (nullptr);
	this->m_driver = nullptr;
    }

    for (auto* toplevel : this->m_toplevels) {
	if (toplevel->handle != nullptr) {
	    zwlr_foreign_toplevel_handle_v1_destroy (toplevel->handle);
	}
	delete toplevel;
    }
    this->m_toplevels.clear ();

    for (auto& [_, binding] : this->m_outputs) {
	if (binding->xdgOutput != nullptr) {
	    zxdg_output_v1_destroy (binding->xdgOutput);
	}
	if (binding->output != nullptr) {
	    wl_output_destroy (binding->output);
	}
	delete binding;
    }
    this->m_outputs.clear ();
    this->m_outputNames.clear ();

    if (this->m_xdgOutputManager != nullptr) {
	zxdg_output_manager_v1_destroy (this->m_xdgOutputManager);
	this->m_xdgOutputManager = nullptr;
    }
    if (this->m_toplevelManager != nullptr) {
	zwlr_foreign_toplevel_manager_v1_destroy (this->m_toplevelManager);
	this->m_toplevelManager = nullptr;
    }
    if (this->m_registry != nullptr) {
	wl_registry_destroy (this->m_registry);
	this->m_registry = nullptr;
    }
    if (this->m_ownsDisplay && this->m_display != nullptr) {
	wl_display_disconnect (this->m_display);
    }
    this->m_display = nullptr;
}

void WaylandFullScreenDetector::prepareEventWait (std::vector<Application::EventLoop::Watch>& watches) {
    // When sharing WaylandOpenGLDriver's wl_display, the driver already polls and dispatches it.
    if (!this->m_ownsDisplay || this->m_display == nullptr || this->m_toplevelManager == nullptr) {
	return;
    }

    this->m_pollRevents = 0;
    this->m_readPrepared = false;

    while (wl_display_prepare_read (this->m_display) != 0) {
	if (wl_display_dispatch_pending (this->m_display) == -1) {
	    return;
	}
    }

    short events = Application::EventLoop::READABLE;
    while (wl_display_flush (this->m_display) == -1) {
	if (errno == EAGAIN) {
	    events |= Application::EventLoop::WRITABLE;
	    break;
	}
	if (errno == EINTR) {
	    continue;
	}
	wl_display_cancel_read (this->m_display);
	return;
    }

    this->m_readPrepared = true;
    watches.push_back (Application::EventLoop::Watch {
	.fd = wl_display_get_fd (this->m_display),
	.events = events,
	.onReady = [this] (short revents) { this->m_pollRevents = revents; },
    });
}

void WaylandFullScreenDetector::processEvents () {
    if (!this->m_ownsDisplay || this->m_display == nullptr) {
	return;
    }

    if (this->m_readPrepared) {
	this->m_readPrepared = false;
	const short revents = this->m_pollRevents;
	this->m_pollRevents = 0;

	if ((revents & POLLIN) != 0) {
	    wl_display_read_events (this->m_display);
	} else {
	    wl_display_cancel_read (this->m_display);
	}

	if ((revents & POLLOUT) != 0) {
	    wl_display_flush (this->m_display);
	}
    }

    wl_display_dispatch_pending (this->m_display);
}

bool WaylandFullScreenDetector::anythingFullscreen () const {
    if (!this->m_toplevelManager || !this->m_display) {
	return false;
    }

    // Pure in-memory check: events are already dispatched by EventLoop (no per-frame roundtrip).
    const auto& ctx = this->getApplicationContext ();
    std::set<std::string> managedOutputs;

    if (this->m_driver != nullptr) {
	// Only consider currently connected outputs that have active layer surfaces on this instance,
	// so disconnecting a secondary monitor (or DPMS sleep) never blocks fullscreen pause on the remaining one.
	for (const auto& [screenName, viewport] : this->m_driver->getOutput ().getViewports ()) {
	    if (viewport != nullptr && !screenName.empty ()) {
		managedOutputs.insert (screenName);
	    }
	}
	if (managedOutputs.empty ()) {
	    return false;
	}
    } else {
	for (const auto& [screen, _] : ctx.settings.general.screenBackgrounds) {
	    if (!screen.empty () && screen.rfind ("span:", 0) != 0) {
		managedOutputs.insert (screen);
	    }
	}
	for (const auto& spanGroup : ctx.settings.general.spanGroups) {
	    for (const auto& screen : spanGroup.screens) {
		if (!screen.empty ()) {
		    managedOutputs.insert (screen);
		}
	    }
	}
    }

    if (managedOutputs.empty ()) {
	for (const auto* toplevel : this->m_toplevels) {
	    if (isRelevant (ctx, toplevel->currentFullscreen, toplevel->currentActivated, toplevel->currentAppId)) {
		return true;
	    }
	}
	return false;
    }

    std::set<std::string> coveredOutputs;
    for (const auto* toplevel : this->m_toplevels) {
	if (!isRelevant (ctx, toplevel->currentFullscreen, toplevel->currentActivated, toplevel->currentAppId)) {
	    continue;
	}

	// If the compositor does not report output_enter for this toplevel, fall back safely to global pause
	if (toplevel->outputs.empty ()) {
	    return true;
	}

	for (wl_output* out : toplevel->outputs) {
	    if (this->m_driver != nullptr) {
		const std::string outName = this->m_driver->findOutputName (out);
		if (!outName.empty () && managedOutputs.contains (outName)) {
		    coveredOutputs.insert (outName);
		}
	    } else {
		const auto it = this->m_outputNames.find (out);
		if (it != this->m_outputNames.end () && managedOutputs.contains (it->second)) {
		    coveredOutputs.insert (it->second);
		}
	    }
	}

	if (coveredOutputs.size () == managedOutputs.size ()) {
	    return true;
	}
    }

    return false;
}

void WaylandFullScreenDetector::reset () { }

__attribute__ ((constructor)) void registerWaylandFullscreenDetector () {
    sVideoFactories.registerFullscreenDetector (
	"wayland", [] (ApplicationContext& context, VideoDriver& driver) -> std::unique_ptr<FullScreenDetector> {
	    return std::make_unique<WaylandFullScreenDetector> (context, driver);
	}
    );
}

} // namespace WallpaperEngine::Render::Drivers::Detectors
