#include "WaylandOpenGLDriver.h"
#include "VideoFactories.h"
#include "WallpaperEngine/Application/WallpaperApplication.h"
#include "WallpaperEngine/Logging/Log.h"

#define class _class
#define namespace _namespace
#define static
extern "C" {
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "xdg-shell-protocol.h"
#include <linux/input-event-codes.h>
}
#undef class
#undef namespace
#undef static

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <ranges>
#include <unistd.h>
#include <vector>

using namespace WallpaperEngine::Render::Drivers;

static void handlePointerEnter (
    void* data, struct wl_pointer* wl_pointer, uint32_t serial, struct wl_surface* surface, wl_fixed_t surface_x,
    wl_fixed_t surface_y
) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);
    const auto viewport = driver->surfaceToViewport (surface);
    driver->viewportInFocus = viewport;
    if (!viewport || !viewport->cursorSurface || !viewport->pointer || viewport->pointer->image_count == 0) {
	return;
    }
    const int safeScale = std::max (1, viewport->scale);
    if (wl_surface_get_version (viewport->cursorSurface)
	>= static_cast<uint32_t> (WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)) {
	wl_surface_set_buffer_scale (viewport->cursorSurface, safeScale);
    }
    wl_surface_attach (viewport->cursorSurface, wl_cursor_image_get_buffer (viewport->pointer->images[0]), 0, 0);
    wl_pointer_set_cursor (
	wl_pointer, serial, viewport->cursorSurface,
	static_cast<int32_t> (viewport->pointer->images[0]->hotspot_x) / safeScale,
	static_cast<int32_t> (viewport->pointer->images[0]->hotspot_y) / safeScale
    );
    wl_surface_commit (viewport->cursorSurface);
}

static void
handlePointerLeave (void* data, struct wl_pointer* wl_pointer, uint32_t serial, struct wl_surface* surface) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);
    const auto viewport = driver->surfaceToViewport (surface);
    if (viewport != nullptr) {
	viewport->leftClick = WallpaperEngine::Input::MouseClickStatus::Released;
	viewport->rightClick = WallpaperEngine::Input::MouseClickStatus::Released;
	if (driver->viewportInFocus == viewport) {
	    driver->viewportInFocus = nullptr;
	}
    }
}

static void handlePointerAxis (void* data, wl_pointer* wl_pointer, uint32_t time, uint32_t axis, wl_fixed_t value) { }

static void handlePointerMotion (
    void* data, struct wl_pointer* wl_pointer, uint32_t time, wl_fixed_t surface_x, wl_fixed_t surface_y
) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);

    const auto x = wl_fixed_to_double (surface_x);
    auto y = wl_fixed_to_double (surface_y);

    if (!driver->viewportInFocus) {
	return;
    }

    // Convert from Wayland coordinate system (Y=0 at top) to OpenGL coordinate system (Y=0 at bottom)
    const double viewportHeight = static_cast<double> (driver->viewportInFocus->size.y);
    y = viewportHeight - y;

    driver->viewportInFocus->mousePos = { x * driver->viewportInFocus->scale, y * driver->viewportInFocus->scale };
}

static void handlePointerButton (
    void* data, struct wl_pointer* wl_pointer, uint32_t serial, uint32_t time, uint32_t button, uint32_t button_state
) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);

    if (!driver->viewportInFocus) {
	return;
    }

    if (button == BTN_LEFT) {
	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
	    driver->viewportInFocus->leftClick = WallpaperEngine::Input::MouseClickStatus::Clicked;
	} else if (button_state == WL_POINTER_BUTTON_STATE_RELEASED) {
	    driver->viewportInFocus->leftClick = WallpaperEngine::Input::MouseClickStatus::Released;
	}
    } else if (button == BTN_RIGHT) {
	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
	    driver->viewportInFocus->rightClick = WallpaperEngine::Input::MouseClickStatus::Clicked;
	} else if (button_state == WL_POINTER_BUTTON_STATE_RELEASED) {
	    driver->viewportInFocus->rightClick = WallpaperEngine::Input::MouseClickStatus::Released;
	}
    }
}

constexpr struct wl_pointer_listener pointerListener = { .enter = handlePointerEnter,
							 .leave = handlePointerLeave,
							 .motion = handlePointerMotion,
							 .button = handlePointerButton,
							 .axis = handlePointerAxis };

static void handleCapabilities (void* data, wl_seat* wl_seat, uint32_t capabilities) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);
    auto* ctx = driver->getWaylandContext ();
    const bool hasPointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0;

    if (hasPointer && ctx->pointer == nullptr) {
	ctx->pointer = wl_seat_get_pointer (wl_seat);
	wl_pointer_add_listener (ctx->pointer, &pointerListener, data);
    } else if (!hasPointer && ctx->pointer != nullptr) {
	wl_pointer_destroy (ctx->pointer);
	ctx->pointer = nullptr;
	driver->viewportInFocus = nullptr;
    }
}

constexpr struct wl_seat_listener seatListener = { .capabilities = handleCapabilities };

static void
handleGlobal (void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);

    if (strcmp (interface, wl_compositor_interface.name) == 0) {
	driver->getWaylandContext ()->compositor = static_cast<wl_compositor*> (
	    wl_registry_bind (registry, name, &wl_compositor_interface, std::min<uint32_t> (version, 4u))
	);
    } else if (strcmp (interface, wl_shm_interface.name) == 0) {
	driver->getWaylandContext ()->shm
	    = static_cast<wl_shm*> (wl_registry_bind (registry, name, &wl_shm_interface, 1));
    } else if (strcmp (interface, wl_output_interface.name) == 0) {
	auto* vp = new WallpaperEngine::Render::Drivers::Output::WaylandOutputViewport (driver, name, registry, version);
	driver->m_screens.emplace_back (vp);
	if (driver->isRegistryInitialized ()) {
	    if (driver->getWaylandContext ()->xdgOutputManager) {
		vp->setupXdgOutput (driver->getWaylandContext ()->xdgOutputManager);
	    }
	    wl_display_flush (driver->getWaylandContext ()->display);
	}
    } else if (strcmp (interface, zwlr_layer_shell_v1_interface.name) == 0) {
	driver->getWaylandContext ()->layerShell
	    = static_cast<zwlr_layer_shell_v1*> (wl_registry_bind (registry, name, &zwlr_layer_shell_v1_interface, 1));
    } else if (strcmp (interface, wl_seat_interface.name) == 0) {
	driver->getWaylandContext ()->seat
	    = static_cast<wl_seat*> (wl_registry_bind (registry, name, &wl_seat_interface, 1));
	wl_seat_add_listener (driver->getWaylandContext ()->seat, &seatListener, driver);
    } else if (strcmp (interface, zxdg_output_manager_v1_interface.name) == 0) {
	driver->getWaylandContext ()->xdgOutputManager = static_cast<zxdg_output_manager_v1*> (
	    wl_registry_bind (registry, name, &zxdg_output_manager_v1_interface, std::min (version, 3u))
	);
    }
}

static void handleGlobalRemoved (void* data, struct wl_registry* registry, uint32_t id) {
    const auto driver = static_cast<WaylandOpenGLDriver*> (data);
    driver->onGlobalRemoved (id);
}

constexpr struct wl_registry_listener registryListener = {
    .global = handleGlobal,
    .global_remove = handleGlobalRemoved,
};

void WaylandOpenGLDriver::initEGL () {
    const char* CLIENT_EXTENSIONS = eglQueryString (EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!CLIENT_EXTENSIONS) {
	sLog.exception ("Failed to query EGL Extensions");
    }

    const auto CLIENTEXTENSIONS = std::string (CLIENT_EXTENSIONS);

    if (CLIENTEXTENSIONS.find ("EGL_EXT_platform_base") == std::string::npos) {
	sLog.exception ("EGL_EXT_platform_base not supported by EGL!");
    }

    if (CLIENTEXTENSIONS.find ("EGL_EXT_platform_wayland") == std::string::npos) {
	sLog.exception ("EGL_EXT_platform_wayland not supported by EGL!");
    }

    const auto eglGetPlatformDisplayEXT
	= reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC> (eglGetProcAddress ("eglGetPlatformDisplayEXT"));
    m_eglContext.eglCreatePlatformWindowSurfaceEXT = reinterpret_cast<PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC> (
	eglGetProcAddress ("eglCreatePlatformWindowSurfaceEXT")
    );

    if (!eglGetPlatformDisplayEXT || !m_eglContext.eglCreatePlatformWindowSurfaceEXT) {
	sLog.exception ("EGL did not return EXT proc pointers!");
    }

    m_eglContext.display = eglGetPlatformDisplayEXT (EGL_PLATFORM_WAYLAND_EXT, m_waylandContext.display, nullptr);

    if (m_eglContext.display == EGL_NO_DISPLAY) {
	this->finishEGL ();
	sLog.exception ("eglGetPlatformDisplayEXT failed!");
    }

    if (!eglInitialize (m_eglContext.display, nullptr, nullptr)) {
	this->finishEGL ();
	sLog.exception ("eglInitialize failed!");
    }

    const auto CLIENTEXTENSIONSPOSTINIT = std::string (eglQueryString (m_eglContext.display, EGL_EXTENSIONS));

    if (CLIENTEXTENSIONSPOSTINIT.find ("EGL_KHR_create_context") == std::string::npos) {
	this->finishEGL ();
	sLog.exception ("EGL_KHR_create_context not supported!");
    }

    EGLint matchedConfigs = 0;
    const EGLint CONFIG_ATTRIBUTES[] = {
	EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 1, EGL_GREEN_SIZE, 1, EGL_BLUE_SIZE, 1,
	EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE,
    };

    if (!eglChooseConfig (m_eglContext.display, CONFIG_ATTRIBUTES, &m_eglContext.config, 1, &matchedConfigs)) {
	this->finishEGL ();
	sLog.exception ("eglChooseConfig failed!");
    }

    if (matchedConfigs == 0) {
	this->finishEGL ();
	sLog.exception ("eglChooseConfig failed! (matched 0 configs)");
    }

    if (!eglBindAPI (EGL_OPENGL_API)) {
	this->finishEGL ();
	sLog.exception ("eglBindAPI failed!");
    }

    const EGLint CONTEXT_ATTRIBUTES[] = {
	EGL_CONTEXT_MAJOR_VERSION_KHR,
	3,
	EGL_CONTEXT_MINOR_VERSION_KHR,
	3,
	EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR,
	EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,
	EGL_NONE,
    };

    m_eglContext.context
	= eglCreateContext (m_eglContext.display, m_eglContext.config, EGL_NO_CONTEXT, CONTEXT_ATTRIBUTES);

    if (m_eglContext.context == EGL_NO_CONTEXT) {
	this->finishEGL ();
	sLog.error ("eglCreateContext error " + std::to_string (eglGetError ()));
	sLog.exception ("eglCreateContext failed!");
    }
}

void WaylandOpenGLDriver::finishEGL () const {
    if (m_eglContext.display != EGL_NO_DISPLAY) {
	eglMakeCurrent (m_eglContext.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglTerminate (m_eglContext.display);
    }
    eglReleaseThread ();
}

void WaylandOpenGLDriver::destroyViewport (Output::WaylandOutputViewport* viewport) {
    if (viewport == nullptr) {
	return;
    }

    if (this->viewportInFocus == viewport) {
	this->viewportInFocus = nullptr;
    }

    if (viewport->frameCallback != nullptr) {
	wl_callback_destroy (viewport->frameCallback);
	viewport->frameCallback = nullptr;
    }

    if (viewport->eglSurface != EGL_NO_SURFACE) {
	// Detach EGL context before destroying its bound surface so the GL context (textures/FBOs/shaders)
	// remains intact and can be bound to a recreated surface when the output reconnects.
	if (eglGetCurrentSurface (EGL_DRAW) == viewport->eglSurface
	    || eglGetCurrentSurface (EGL_READ) == viewport->eglSurface) {
	    EGLSurface fallbackSurface = EGL_NO_SURFACE;
	    for (const auto* other : this->m_screens) {
		if (other != viewport && other->eglSurface != EGL_NO_SURFACE) {
		    fallbackSurface = other->eglSurface;
		    break;
		}
	    }
	    if (fallbackSurface != EGL_NO_SURFACE) {
		eglMakeCurrent (m_eglContext.display, fallbackSurface, fallbackSurface, m_eglContext.context);
	    } else {
		eglMakeCurrent (m_eglContext.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	    }
	}
	eglDestroySurface (m_eglContext.display, viewport->eglSurface);
	viewport->eglSurface = EGL_NO_SURFACE;
    }

    if (viewport->eglWindow != nullptr) {
	wl_egl_window_destroy (viewport->eglWindow);
	viewport->eglWindow = nullptr;
    }

    if (viewport->layerSurface != nullptr) {
	zwlr_layer_surface_v1_destroy (viewport->layerSurface);
	viewport->layerSurface = nullptr;
    }

    if (viewport->cursorSurface != nullptr) {
	wl_surface_destroy (viewport->cursorSurface);
	viewport->cursorSurface = nullptr;
    }

    if (viewport->cursorTheme != nullptr) {
	wl_cursor_theme_destroy (viewport->cursorTheme);
	viewport->cursorTheme = nullptr;
	viewport->pointer = nullptr;
    }

    if (viewport->xdgOutput != nullptr) {
	zxdg_output_v1_destroy (viewport->xdgOutput);
	viewport->xdgOutput = nullptr;
    }

    if (viewport->surface != nullptr) {
	wl_surface_destroy (viewport->surface);
	viewport->surface = nullptr;
    }

    if (viewport->output != nullptr) {
	if (this->m_outputRemovedCallback) {
	    this->m_outputRemovedCallback (viewport->output);
	}
	wl_output_destroy (viewport->output);
	viewport->output = nullptr;
    }

    // remove the output from the list
    std::erase (this->m_screens, viewport);

    // reset the viewports
    this->getOutput ().reset ();

    // finally free memory used by the viewport
    delete viewport;
}

void WaylandOpenGLDriver::onLayerClose (Output::WaylandOutputViewport* viewport) {
    sLog.out ("Compositor closed layer surface for output '", viewport->name, "', freeing resources (will recover on reconnect)...");
    this->destroyViewport (viewport);
}

void WaylandOpenGLDriver::onGlobalRemoved (uint32_t id) {
    for (auto* screen : this->m_screens) {
	if (screen->waylandName == id) {
	    sLog.out ("Wayland output '", screen->name, "' removed (global ", id, ")");
	    this->destroyViewport (screen);
	    return;
	}
    }
}

bool WaylandOpenGLDriver::shouldSetupOutput (const std::string& name) const {
    if (name.empty ()) {
	return false;
    }

    if (m_context.settings.general.screenBackgrounds.contains (name)) {
	return true;
    }

    for (const auto& spanGroup : m_context.settings.general.spanGroups) {
	for (const auto& screen : spanGroup.screens) {
	    if (screen == name) {
		return true;
	    }
	}
    }

    return false;
}

void WaylandOpenGLDriver::setupPendingOutputs () {
    // Restart scan after each setupLS() because setupLS() calls wl_display_roundtrip(),
    // which may dispatch handleGlobal/handleGlobalRemoved and mutate m_screens.
    // Newly created layer surfaces set frameReady = true and are presented by the main loop.
    while (true) {
	Output::WaylandOutputViewport* pending = nullptr;
	for (auto* o : this->m_screens) {
	    if (o->layerSurface == nullptr && o->initialized && !o->name.empty ()
		&& this->shouldSetupOutput (o->name)) {
		pending = o;
		break;
	    }
	}
	if (pending == nullptr) {
	    break;
	}

	sLog.out ("Wayland output '", pending->name, "' reconnected/hotplugged; creating layer surface...");
	pending->setupLS ();
    }
}

WaylandOpenGLDriver::WaylandOpenGLDriver (ApplicationContext& context, WallpaperApplication& app) :
    VideoDriver (app, m_mouseInput), m_output (context, *this), m_requestedExit (false), m_context (context),
    m_mouseInput (*this) {
    initWaylandRegistry ();
    initEGL ();
    setupOutputLayerSurfaces ();
    initGLEW ();
}

void WaylandOpenGLDriver::initWaylandRegistry () {
    m_waylandContext.display = wl_display_connect (nullptr);

    if (!m_waylandContext.display) {
	sLog.exception ("Failed to query wayland display");
    }

    m_waylandContext.registry = wl_display_get_registry (m_waylandContext.display);
    wl_registry_add_listener (m_waylandContext.registry, &registryListener, this);

    wl_display_roundtrip (m_waylandContext.display);

    if (!m_waylandContext.compositor || !m_waylandContext.shm || !m_waylandContext.layerShell
	|| this->m_screens.empty ()) {
	sLog.exception ("Failed to bind to required interfaces");
    }

    // If xdg-output-manager is available, use it to get logical output positions and fallback names
    if (m_waylandContext.xdgOutputManager) {
	for (const auto& o : this->m_screens) {
	    o->setupXdgOutput (m_waylandContext.xdgOutputManager);
	}
    } else if (!m_context.settings.general.spanGroups.empty ()) {
	sLog.error ("zxdg_output_manager_v1 is unavailable; screen-span positions will be incorrect.");
    }

    // Always run a second roundtrip so wl_output.name / mode / scale / done (and xdg-output) events arrive
    wl_display_roundtrip (m_waylandContext.display);

    this->m_registryInitialized = true;
}

void WaylandOpenGLDriver::setupOutputLayerSurfaces () {
    bool any = false;

    while (true) {
	Output::WaylandOutputViewport* pending = nullptr;
	for (auto* o : this->m_screens) {
	    if (o->layerSurface == nullptr && this->shouldSetupOutput (o->name)) {
		pending = o;
		break;
	    }
	}
	if (pending == nullptr) {
	    break;
	}

	pending->setupLS ();
	any = true;
    }

    if (!any) {
	sLog.error ("No outputs could be initialized, please check the parameters and try again");
	sLog.error ("Detected outputs:");

	for (const auto& o : this->m_screens) {
	    sLog.error ("  ", o->name);
	}

	sLog.error ("Requested: ");

	for (const auto& o : m_context.settings.general.screenBackgrounds | std::views::keys) {
	    sLog.error ("  ", o);
	}

	for (const auto& spanGroup : m_context.settings.general.spanGroups) {
	    for (const auto& screen : spanGroup.screens) {
		sLog.error ("  ", screen, " (span group)");
	    }
	}

	sLog.exception ("Cannot continue...");
    }
}

void WaylandOpenGLDriver::initGLEW () {
    glewExperimental = GL_TRUE;
    if (const GLenum result = glewInit (); result != GLEW_OK) {
	if (result == GLEW_ERROR_NO_GLX_DISPLAY) {
	    sLog.out ("Failed to initialize GLEW, but continuing with EGL context: No GLX display");
	} else {
	    const char* error = reinterpret_cast<const char*> (glewGetErrorString (result));
	    sLog.error ("Failed to initialize GLEW: ", error ? error : "Unknown error");
	    sLog.exception ("Cannot continue...");
	}
    }
}

WaylandOpenGLDriver::~WaylandOpenGLDriver () {
    if (this->m_readPrepared && this->m_waylandContext.display != nullptr) {
	wl_display_cancel_read (this->m_waylandContext.display);
	this->m_readPrepared = false;
    }

    while (!this->m_screens.empty ()) {
	this->destroyViewport (this->m_screens.back ());
    }

    // stop EGL
    if (m_eglContext.display != EGL_NO_DISPLAY) {
	eglMakeCurrent (m_eglContext.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

	if (m_eglContext.context != EGL_NO_CONTEXT) {
	    eglDestroyContext (m_eglContext.display, m_eglContext.context);
	    m_eglContext.context = EGL_NO_CONTEXT;
	}

	eglTerminate (m_eglContext.display);
	m_eglContext.display = EGL_NO_DISPLAY;
    }
    eglReleaseThread ();

    // Destroy bound Wayland globals before disconnecting
    if (this->m_waylandContext.pointer != nullptr) {
	wl_pointer_destroy (this->m_waylandContext.pointer);
	this->m_waylandContext.pointer = nullptr;
    }
    if (this->m_waylandContext.seat != nullptr) {
	wl_seat_destroy (this->m_waylandContext.seat);
	this->m_waylandContext.seat = nullptr;
    }
    if (this->m_waylandContext.xdgOutputManager != nullptr) {
	zxdg_output_manager_v1_destroy (this->m_waylandContext.xdgOutputManager);
	this->m_waylandContext.xdgOutputManager = nullptr;
    }
    if (this->m_waylandContext.layerShell != nullptr) {
	zwlr_layer_shell_v1_destroy (this->m_waylandContext.layerShell);
	this->m_waylandContext.layerShell = nullptr;
    }
    if (this->m_waylandContext.shm != nullptr) {
	wl_shm_destroy (this->m_waylandContext.shm);
	this->m_waylandContext.shm = nullptr;
    }
    if (this->m_waylandContext.compositor != nullptr) {
	wl_compositor_destroy (this->m_waylandContext.compositor);
	this->m_waylandContext.compositor = nullptr;
    }
    if (this->m_waylandContext.registry != nullptr) {
	wl_registry_destroy (this->m_waylandContext.registry);
	this->m_waylandContext.registry = nullptr;
    }

    // disconnect from wayland display
    if (this->m_waylandContext.display) {
	wl_display_disconnect (this->m_waylandContext.display);
	this->m_waylandContext.display = nullptr;
    }
}

void WaylandOpenGLDriver::flushDisplay () {
    wl_display* display = this->m_waylandContext.display;
    if (display == nullptr || this->m_requestedExit) {
	return;
    }

    while (wl_display_flush (display) == -1) {
	if (errno == EAGAIN) {
	    break;
	}
	if (errno == EINTR) {
	    continue;
	}
	this->m_requestedExit = true;
	break;
    }
}

void WaylandOpenGLDriver::prepareEventWait (std::vector<Application::EventLoop::Watch>& watches) {
    this->m_pollRevents = 0;
    this->m_readPrepared = false;

    wl_display* display = this->m_waylandContext.display;
    if (this->m_requestedExit || display == nullptr) {
	return;
    }

    // Standard Wayland non-blocking poll sequence:
    // 1. Drain any events already buffered on the client side before acquiring the read lock.
    while (wl_display_prepare_read (display) != 0) {
	if (wl_display_dispatch_pending (display) == -1) {
	    this->m_requestedExit = true;
	    return;
	}
    }

    // 2. Flush pending outgoing protocol requests before sleeping in poll().
    short events = Application::EventLoop::READABLE;
    while (wl_display_flush (display) == -1) {
	if (errno == EAGAIN) {
	    events |= Application::EventLoop::WRITABLE;
	    break;
	}
	if (errno == EINTR) {
	    continue;
	}
	wl_display_cancel_read (display);
	this->m_requestedExit = true;
	return;
    }

    this->m_readPrepared = true;
    watches.push_back (Application::EventLoop::Watch {
	.fd = wl_display_get_fd (display),
	.events = events,
	.onReady = [this] (short revents) { this->m_pollRevents = revents; },
    });
}

void WaylandOpenGLDriver::processEvents () {
    wl_display* display = this->m_waylandContext.display;
    if (display == nullptr) {
	this->m_readPrepared = false;
	return;
    }

    if (this->m_readPrepared) {
	this->m_readPrepared = false;
	const short revents = this->m_pollRevents;
	this->m_pollRevents = 0;

	if ((revents & POLLIN) != 0) {
	    if (wl_display_read_events (display) == -1) {
		this->m_requestedExit = true;
	    }
	} else {
	    wl_display_cancel_read (display);
	    if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
		this->m_requestedExit = true;
	    }
	}

	if (!this->m_requestedExit && (revents & POLLOUT) != 0) {
	    this->flushDisplay ();
	}
    }

    if (this->m_requestedExit) {
	return;
    }

    if (wl_display_dispatch_pending (display) == -1) {
	this->m_requestedExit = true;
	return;
    }

    // Create layer surfaces for any hotplugged outputs that finished wl_output.done
    this->setupPendingOutputs ();
    this->flushDisplay ();
}

bool WaylandOpenGLDriver::hasReadyViewport () const {
    for (const auto* screen : this->m_screens) {
	if (screen != nullptr && screen->layerSurface != nullptr && screen->frameReady) {
	    return true;
	}
    }
    return false;
}

bool WaylandOpenGLDriver::hasCatchupViewport () const {
    const uint32_t currentFrame = this->getFrameCounter ();
    if (currentFrame == 0) {
	return false;
    }

    for (const auto* screen : this->m_screens) {
	if (screen != nullptr && screen->layerSurface != nullptr && screen->frameReady
	    && screen->lastPresentedFrame < currentFrame) {
	    return true;
	}
    }
    return false;
}

void WaylandOpenGLDriver::renderViewports (bool catchupOnly) {
    const uint32_t currentFrame = this->getFrameCounter ();
    std::vector<Output::WaylandOutputViewport*> targets;
    targets.reserve (this->m_screens.size ());

    for (const auto& viewport : this->getOutput ().getViewports () | std::views::values) {
	auto* wlViewport = dynamic_cast<Output::WaylandOutputViewport*> (viewport);
	if (wlViewport == nullptr || wlViewport->layerSurface == nullptr || !wlViewport->frameReady) {
	    continue;
	}
	if (catchupOnly && wlViewport->lastPresentedFrame >= currentFrame) {
	    continue;
	}
	targets.push_back (wlViewport);
    }

    for (auto* wlViewport : targets) {
	if (std::find (this->m_screens.begin (), this->m_screens.end (), wlViewport) == this->m_screens.end ()) {
	    continue;
	}
	if (wlViewport->layerSurface == nullptr || !wlViewport->frameReady) {
	    continue;
	}

	wlViewport->rendering = true;
	this->getApp ().update (wlViewport);
	wlViewport->rendering = false;
    }

    if (!targets.empty ()) {
	this->flushDisplay ();
    }
}

void WaylandOpenGLDriver::renderFrame () { this->renderViewports (false); }

void WaylandOpenGLDriver::presentCatchupViewports () { this->renderViewports (true); }

Output::Output& WaylandOpenGLDriver::getOutput () { return this->m_output; }

float WaylandOpenGLDriver::getRenderTime () const {
    return static_cast<float> (std::chrono::duration_cast<std::chrono::microseconds> (
				   std::chrono::steady_clock::now () - renderStart
	   )
				   .count ())
	/ 1000000.0f;
}

bool WaylandOpenGLDriver::closeRequested () { return this->m_requestedExit; }

void WaylandOpenGLDriver::resizeWindow (glm::ivec2 size) { }

void WaylandOpenGLDriver::resizeWindow (glm::ivec4 sizeandpos) { }

void WaylandOpenGLDriver::showWindow () { }

void WaylandOpenGLDriver::hideWindow () { }

glm::ivec2 WaylandOpenGLDriver::getFramebufferSize () const { return glm::ivec2 { 0, 0 }; }

WaylandOpenGLDriver::SEGLContext* WaylandOpenGLDriver::getEGLContext () { return &this->m_eglContext; }

void* WaylandOpenGLDriver::getProcAddress (const char* name) const {
    return reinterpret_cast<void*> (eglGetProcAddress (name));
}

WaylandOpenGLDriver::WaylandContext* WaylandOpenGLDriver::getWaylandContext () { return &this->m_waylandContext; }

Output::WaylandOutputViewport* WaylandOpenGLDriver::surfaceToViewport (const wl_surface* surface) const {
    for (const auto& o : m_screens) {
	if (o->surface == surface) {
	    return o;
	}
    }

    return nullptr;
}

std::string WaylandOpenGLDriver::findOutputName (const wl_output* output) const {
    if (output == nullptr) {
	return {};
    }

    for (const auto* o : this->m_screens) {
	if (o != nullptr && o->output == output) {
	    return o->name;
	}
    }

    return {};
}

void WaylandOpenGLDriver::setOutputRemovedCallback (OutputRemovedCallback callback) {
    this->m_outputRemovedCallback = std::move (callback);
}

__attribute__ ((constructor)) void registerWaylandOpenGL () {
    sVideoFactories.registerDriver (
	ApplicationContext::DESKTOP_BACKGROUND, "wayland",
	[] (ApplicationContext& context, WallpaperApplication& application) -> std::unique_ptr<VideoDriver> {
	    return std::make_unique<WaylandOpenGLDriver> (context, application);
	}
    );
}
