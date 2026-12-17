#include "WaylandOutputViewport.h"
#include "WallpaperEngine/Logging/Log.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <string>

#define class _class
#define namespace _namespace
#define static
extern "C" {
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "xdg-shell-protocol.h"
}
#undef class
#undef namespace
#undef static

using namespace WallpaperEngine::Render::Drivers;
using namespace WallpaperEngine::Render::Drivers::Output;

static void handleLSConfigure (void* data, zwlr_layer_surface_v1* surface, uint32_t serial, uint32_t w, uint32_t h) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);
    viewport->size = { w, h };
    viewport->logicalSize = { w, h };
    viewport->viewport = { 0, 0, viewport->size.x * viewport->scale, viewport->size.y * viewport->scale };
    viewport->resize ();

    zwlr_layer_surface_v1_ack_configure (surface, serial);
}

static void handleLSClosed (void* data, zwlr_layer_surface_v1* surface) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);

    viewport->getDriver ()->onLayerClose (viewport);
}

static void geometry (
    void* data, wl_output* output, int32_t x, int32_t y, int32_t width_mm, int32_t height_mm, int32_t subpixel,
    const char* make, const char* model, int32_t transform
) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);
    // only use geometry position as fallback if xdg-output hasn't provided one
    if (!viewport->hasXdgLogicalPosition) {
	viewport->globalPosition = { x, y };
    }
    sLog.debug ("SPAN DEBUG geometry: output '", viewport->name, "' position=(", x, ",", y, ") transform=", transform);
}

static void mode (void* data, wl_output* output, uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
    if ((flags & WL_OUTPUT_MODE_CURRENT) == 0) {
	return;
    }

    const auto viewport = static_cast<WaylandOutputViewport*> (data);

    // Physical mode dimensions are unrotated; once a layer surface exists, zwlr_layer_surface_v1.configure
    // provides the authoritative post-transform logical size (important for rotated/portrait outputs).
    if (!viewport->layerSurface) {
	viewport->size = { width, height };
	viewport->viewport = { 0, 0, viewport->size.x * viewport->scale, viewport->size.y * viewport->scale };
    }

    if (viewport->initialized) {
	viewport->getDriver ()->getOutput ().reset ();
    }
}

static void done (void* data, wl_output* wl_output) { static_cast<WaylandOutputViewport*> (data)->initialized = true; }

static void scale (void* data, wl_output* wl_output, int32_t scale) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);

    viewport->scale = scale;

    if (viewport->layerSurface) {
	viewport->resize ();
    }

    if (viewport->initialized) {
	viewport->getDriver ()->getOutput ().reset ();
    }
}

static void name (void* data, wl_output* wl_output, const char* name) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);

    if (name) {
	viewport->name = name;
    }

    // ensure the output is updated with the new name too
    viewport->getDriver ()->getOutput ().reset ();
}

static void description (void* data, wl_output* wl_output, const char* description) {
    // ignored
}

static void surfaceFrameCallback (void* data, struct wl_callback* cb, uint32_t time) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);

    wl_callback_destroy (cb);

    if (viewport->frameCallback == cb) {
	viewport->frameCallback = nullptr;
    }

    // Only record compositor readiness; WallpaperApplication's main loop drives rendering.
    viewport->frameReady = true;
}

constexpr struct wl_callback_listener frameListener = { .done = surfaceFrameCallback };

constexpr wl_output_listener outputListener
    = { .geometry = geometry, .mode = mode, .done = done, .scale = scale, .name = name, .description = description };

constexpr struct zwlr_layer_surface_v1_listener layerSurfaceListener = {
    .configure = handleLSConfigure,
    .closed = handleLSClosed,
};

static void xdgOutputLogicalPosition (void* data, struct zxdg_output_v1* xdg_output, int32_t x, int32_t y) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);
    viewport->globalPosition = { x, y };
    viewport->hasXdgLogicalPosition = true;
    sLog.debug ("SPAN DEBUG xdg-output logical_position: '", viewport->name, "' position=(", x, ",", y, ")");
}

static void xdgOutputLogicalSize (void* data, struct zxdg_output_v1* xdg_output, int32_t width, int32_t height) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);
    viewport->logicalSize = { width, height };
    if (viewport->initialized) {
	viewport->getDriver ()->getOutput ().reset ();
    }
}

static void xdgOutputDone (void* data, struct zxdg_output_v1* xdg_output) {
    // deprecated since xdg-output v3, compositor uses wl_output.done instead
}

static void xdgOutputName (void* data, struct zxdg_output_v1* xdg_output, const char* name) {
    const auto viewport = static_cast<WaylandOutputViewport*> (data);
    // Fallback for compositors exposing wl_output < v4 where wl_output.name is not emitted
    if (name && viewport->name.empty ()) {
	viewport->name = name;
	viewport->getDriver ()->getOutput ().reset ();
    }
}

static void xdgOutputDescription (void* data, struct zxdg_output_v1* xdg_output, const char* description) {
    // ignored
}

constexpr struct zxdg_output_v1_listener xdgOutputListener = {
    .logical_position = xdgOutputLogicalPosition,
    .logical_size = xdgOutputLogicalSize,
    .done = xdgOutputDone,
    .name = xdgOutputName,
    .description = xdgOutputDescription,
};

WaylandOutputViewport::WaylandOutputViewport (
    WaylandOpenGLDriver* driver, uint32_t waylandName, struct wl_registry* registry, uint32_t outputVersion
) : OutputViewport ({ 0, 0, 0, 0 }, "", true), size ({ 0, 0 }), waylandName (waylandName), m_driver (driver) {
    // Bind up to wl_output v4 (clamped to compositor's advertised version for broad Wayland compatibility)
    const uint32_t bindVersion = std::max<uint32_t> (1u, std::min<uint32_t> (outputVersion, 4u));
    this->output = static_cast<wl_output*> (wl_registry_bind (registry, waylandName, &wl_output_interface, bindVersion));
    wl_output_add_listener (output, &outputListener, this);
}

void WaylandOutputViewport::setupXdgOutput (zxdg_output_manager_v1* manager) {
    this->xdgOutput = zxdg_output_manager_v1_get_xdg_output (manager, this->output);
    zxdg_output_v1_add_listener (this->xdgOutput, &xdgOutputListener, this);
}

void WaylandOutputViewport::setupLS () {
    surface = wl_compositor_create_surface (m_driver->getWaylandContext ()->compositor);

    zwlr_layer_shell_v1_layer wlrLayer;
    switch (m_driver->getApp ().getContext ().settings.render.wayland.layer) {
	case WallpaperEngine::Application::ApplicationContext::WAYLAND_LAYER_BACKGROUND:
	    wlrLayer = ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
	    break;
	case WallpaperEngine::Application::ApplicationContext::WAYLAND_LAYER_TOP:
	    wlrLayer = ZWLR_LAYER_SHELL_V1_LAYER_TOP;
	    break;
	case WallpaperEngine::Application::ApplicationContext::WAYLAND_LAYER_OVERLAY:
	    wlrLayer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
	    break;
	case WallpaperEngine::Application::ApplicationContext::WAYLAND_LAYER_BOTTOM:
	default:
	    wlrLayer = ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
	    break;
    }

    layerSurface = zwlr_layer_shell_v1_get_layer_surface (
	m_driver->getWaylandContext ()->layerShell, surface, output, wlrLayer, "linux-wallpaperengine"
    );

    if (!layerSurface) {
	sLog.exception ("Failed to get a layer surface");
    }

    wl_region* region = wl_compositor_create_region (m_driver->getWaylandContext ()->compositor);
    if (m_driver->getApp ().getContext ().settings.mouse.enabled) {
	wl_region_add (region, 0, 0, INT32_MAX, INT32_MAX);
    }

    // Mark the surface as fully opaque so the compositor can skip rendering
    // anything below it and avoid alpha-blending. Wallpapers are by definition
    // the bottommost visible content, so this is always a win.
    wl_region* opaqueRegion = wl_compositor_create_region (m_driver->getWaylandContext ()->compositor);
    wl_region_add (opaqueRegion, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_set_opaque_region (surface, opaqueRegion);
    wl_region_destroy (opaqueRegion);

    zwlr_layer_surface_v1_set_size (layerSurface, 0, 0);
    zwlr_layer_surface_v1_set_anchor (
	layerSurface,
	ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
	    | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
    );
    zwlr_layer_surface_v1_set_keyboard_interactivity (layerSurface, false);
    zwlr_layer_surface_v1_add_listener (layerSurface, &layerSurfaceListener, this);
    zwlr_layer_surface_v1_set_exclusive_zone (layerSurface, -1);
    wl_surface_set_input_region (surface, region);
    wl_region_destroy (region);
    wl_surface_commit (surface);
    wl_display_roundtrip (m_driver->getWaylandContext ()->display);

    const int eglWidth = std::max (1, size.x * scale);
    const int eglHeight = std::max (1, size.y * scale);
    eglWindow = wl_egl_window_create (surface, eglWidth, eglHeight);
    eglSurface = m_driver->getEGLContext ()->eglCreatePlatformWindowSurfaceEXT (
	m_driver->getEGLContext ()->display, m_driver->getEGLContext ()->config, eglWindow, nullptr
    );
    wl_display_flush (m_driver->getWaylandContext ()->display);

    int cursorSize = 24;
    if (const char* envCursorSize = getenv ("XCURSOR_SIZE"); envCursorSize && *envCursorSize) {
	try {
	    const int parsed = std::stoi (envCursorSize);
	    if (parsed > 0 && parsed <= 256) {
		cursorSize = parsed;
	    }
	} catch (const std::exception&) {
	    cursorSize = 24;
	}
    }

    const char* cursorThemeName = getenv ("XCURSOR_THEME");
    if (cursorThemeName && !*cursorThemeName) {
	cursorThemeName = nullptr;
    }

    this->cursorTheme
	= wl_cursor_theme_load (cursorThemeName, cursorSize * scale, m_driver->getWaylandContext ()->shm);
    if (!this->cursorTheme && cursorThemeName != nullptr) {
	this->cursorTheme = wl_cursor_theme_load (nullptr, cursorSize * scale, m_driver->getWaylandContext ()->shm);
    }

    if (this->cursorTheme) {
	pointer = wl_cursor_theme_get_cursor (this->cursorTheme, "left_ptr");
	cursorSurface = wl_compositor_create_surface (m_driver->getWaylandContext ()->compositor);
    } else {
	sLog.error ("Could not load Wayland cursor theme; continuing without custom wallpaper cursor");
	pointer = nullptr;
	cursorSurface = nullptr;
    }

    if (eglMakeCurrent (
	    m_driver->getEGLContext ()->display, eglSurface, eglSurface, m_driver->getEGLContext ()->context
	)
	== EGL_FALSE) {
	sLog.exception ("Failed to make egl current");
    }

    // Frame pacing is done with our own wl_surface_frame callback (see swapOutput).
    // With the default swap interval of 1, eglSwapBuffers additionally throttles on
    // the EGL surface's internal frame callback, so every frame waits for two
    // vblanks and a 60Hz output only ever gets 30fps.
    eglSwapInterval (m_driver->getEGLContext ()->display, 0);

    // Mark surface ready so the main loop presents the first frame on the next tick.
    this->frameReady = true;
    this->lastPresentedFrame = 0;

    this->m_driver->getOutput ().reset ();
}

WaylandOpenGLDriver* WaylandOutputViewport::getDriver () const { return this->m_driver; }

void WaylandOutputViewport::makeCurrent () {
    const EGLBoolean result = eglMakeCurrent (
	m_driver->getEGLContext ()->display, eglSurface, eglSurface, m_driver->getEGLContext ()->context
    );

    if (result == EGL_FALSE) {
	sLog.error ("Couldn't make egl current");
    }
}

void WaylandOutputViewport::swapOutput () {
    this->callbackInitialized = true;

    this->makeCurrent ();

    if (this->frameCallback != nullptr) {
	wl_callback_destroy (this->frameCallback);
	this->frameCallback = nullptr;
    }

    // Configure buffer scale and request the frame callback BEFORE eglSwapBuffers(),
    // since Wayland EGL performs the atomic attach + damage + commit inside eglSwapBuffers().
    if (wl_surface_get_version (this->surface) >= static_cast<uint32_t> (WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)) {
	wl_surface_set_buffer_scale (this->surface, std::max (1, this->scale));
    }

    this->frameCallback = wl_surface_frame (this->surface);
    wl_callback_add_listener (this->frameCallback, &frameListener, this);
    this->frameReady = false;
    this->lastPresentedFrame = this->m_driver->getFrameCounter ();

    eglSwapBuffers (m_driver->getEGLContext ()->display, this->eglSurface);
}

void WaylandOutputViewport::resize () {
    if (this->size.x <= 0 || this->size.y <= 0) {
	return;
    }

    const int safeScale = std::max (1, this->scale);
    const int pixelW = this->size.x * safeScale;
    const int pixelH = this->size.y * safeScale;
    this->viewport = { 0, 0, pixelW, pixelH };

    if (this->eglWindow != nullptr) {
	wl_egl_window_resize (this->eglWindow, pixelW, pixelH, 0, 0);
    }

    this->getDriver ()->getOutput ().reset ();
}
