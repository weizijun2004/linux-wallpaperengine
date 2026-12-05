#include "X11FullScreenDetector.h"
#include "WallpaperEngine/Logging/Log.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

#include "WallpaperEngine/Render/Drivers/GLFWOpenGLDriver.h"
#include "WallpaperEngine/Render/Drivers/VideoFactories.h"

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>

#include <cstddef>
#include <vector>

namespace WallpaperEngine::Render::Drivers::Detectors {
namespace {
    bool windowHasAnyAtom (
	Display* display, const Window window, const Atom property, const Atom* targets, const std::size_t targetCount
    ) {
	Atom actualType = None;
	int actualFormat = 0;
	unsigned long nitems = 0;
	unsigned long bytesAfter = 0;
	unsigned char* prop = nullptr;

	if (XGetWindowProperty (
		display, window, property, 0, 1024, False, XA_ATOM, &actualType, &actualFormat, &nitems, &bytesAfter,
		&prop
	    )
	    != Success
	    || prop == nullptr) {
	    return false;
	}

	bool found = false;
	if (actualType == XA_ATOM && actualFormat == 32) {
	    const auto* atoms = reinterpret_cast<const Atom*> (prop);
	    for (unsigned long i = 0; i < nitems && !found; ++i) {
		for (std::size_t j = 0; j < targetCount; ++j) {
		    if (atoms[i] == targets[j]) {
			found = true;
			break;
		    }
		}
	    }
	}

	XFree (prop);
	return found;
    }

    bool queryNetClientList (
	Display* display, const Window root, const Atom netClientListAtom, std::vector<Window>& outWindows
    ) {
	Atom actualType = None;
	int actualFormat = 0;
	unsigned long nitems = 0;
	unsigned long bytesAfter = 0;
	unsigned char* prop = nullptr;

	if (XGetWindowProperty (
		display, root, netClientListAtom, 0, 65536, False, XA_WINDOW, &actualType, &actualFormat, &nitems,
		&bytesAfter, &prop
	    )
	    != Success) {
	    return false;
	}

	const bool valid = (actualType == XA_WINDOW && actualFormat == 32);
	if (valid && prop != nullptr && nitems > 0) {
	    const auto* clientWindows = reinterpret_cast<const Window*> (prop);
	    outWindows.assign (clientWindows, clientWindows + nitems);
	}

	if (prop != nullptr) {
	    XFree (prop);
	}

	return valid;
    }
} // namespace
void CustomXIOErrorExitHandler (Display* dsp, void* userdata) {
    const auto context = static_cast<X11FullScreenDetector*> (userdata);

    sLog.debugerror ("Critical XServer error detected. Attempting to recover...");

    // refetch all the resources
    context->reset ();
}

int CustomXErrorHandler (Display* dpy, XErrorEvent* event) {
    sLog.debugerror ("Detected X error");

    return 0;
}

int CustomXIOErrorHandler (Display* dsp) {
    sLog.debugerror ("Detected X error");

    return 0;
}

X11FullScreenDetector::X11FullScreenDetector (Application::ApplicationContext& appContext, VideoDriver& driver) :
    FullScreenDetector (appContext), m_display (nullptr), m_root (0), m_driver (driver) {
    try {
	// attempt casting to CGLFWOpenGLDriver, this will throw if it's not possible
	// so we can gracely handle the error
	std::ignore = dynamic_cast<GLFWOpenGLDriver&> (this->m_driver);
    } catch (std::exception&) {
	sLog.exception ("X11 FullScreen Detector initialized with the wrong video driver... This is a bug...");
    }

    // do not use previous handler, it might stop the app under weird circumstances
    // these handlers might be replaced by other X11-specific functionality, they
    // should only be used to ignore X11 errors and nothing else
    // so this doesn't affect functionality
    XSetErrorHandler (CustomXErrorHandler);
    XSetIOErrorHandler (CustomXIOErrorHandler);

    this->initialize ();
}

X11FullScreenDetector::~X11FullScreenDetector () { this->stop (); }

bool X11FullScreenDetector::anythingFullscreen () const {
    if (this->m_display == nullptr) {
	return false;
    }

    const auto& glfwDriver = dynamic_cast<const GLFWOpenGLDriver&> (this->m_driver);
    const Window ourWindow = glfwGetX11Window (glfwDriver.getWindow ());
    Window parentWindow = None;

    if (ourWindow != None) {
	Window root = None;
	Window* schildren = nullptr;
	unsigned int numChildren = 0;

	if (XQueryTree (this->m_display, ourWindow, &root, &parentWindow, &schildren, &numChildren)
	    && schildren != nullptr) {
	    XFree (schildren);
	}
    }

    const Atom netClientListAtom = XInternAtom (this->m_display, "_NET_CLIENT_LIST", False);
    const Atom wmWindowTypeAtom = XInternAtom (this->m_display, "_NET_WM_WINDOW_TYPE", False);
    const Atom wmWindowTypeDesktopAtom = XInternAtom (this->m_display, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    const Atom wmWindowTypeDockAtom = XInternAtom (this->m_display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    const Atom wmStateAtom = XInternAtom (this->m_display, "_NET_WM_STATE", False);
    const Atom wmStateFullscreenAtom = XInternAtom (this->m_display, "_NET_WM_STATE_FULLSCREEN", False);
    const Atom ignoredWindowTypes[2] = { wmWindowTypeDesktopAtom, wmWindowTypeDockAtom };

    std::vector<Window> windows;
    if (!queryNetClientList (this->m_display, this->m_root, netClientListAtom, windows)) {
	Window dummyRoot = None;
	Window dummyParent = None;
	Window* children = nullptr;
	unsigned int nchildren = 0;

	if (!XQueryTree (this->m_display, this->m_root, &dummyRoot, &dummyParent, &children, &nchildren)) {
	    return false;
	}

	if (children != nullptr) {
	    windows.assign (children, children + nchildren);
	    XFree (children);
	}
    }

    XWindowAttributes attribs;
    for (const Window win : windows) {
	if (win == None || win == ourWindow
	    || (parentWindow != None && parentWindow != this->m_root && win == parentWindow)) {
	    continue;
	}

	if (!XGetWindowAttributes (this->m_display, win, &attribs) || attribs.map_state != IsViewable) {
	    continue;
	}

	if (windowHasAnyAtom (this->m_display, win, wmWindowTypeAtom, ignoredWindowTypes, 2)) {
	    continue;
	}

	if (windowHasAnyAtom (this->m_display, win, wmStateAtom, &wmStateFullscreenAtom, 1)) {
	    return true;
	}
    }

    return false;
}

void X11FullScreenDetector::reset () {
    this->stop ();
    this->initialize ();
}

void X11FullScreenDetector::initialize () {
    this->m_display = XOpenDisplay (nullptr);

    // set the error handling to try and recover from X disconnections
#ifdef HAVE_XSETIOERROREXITHANDLER
    XSetIOErrorExitHandler (this->m_display, CustomXIOErrorExitHandler, this);
#endif /* HAVE_XSETIOERROREXITHANDLER */

    int xrandr_result, xrandr_error;

    if (!XRRQueryExtension (this->m_display, &xrandr_result, &xrandr_error)) {
	sLog.error ("XRandr is not present, fullscreen detection might not work");
	return;
    }

    this->m_root = DefaultRootWindow (this->m_display);
    XRRScreenResources* screenResources = XRRGetScreenResources (this->m_display, this->m_root);

    if (screenResources == nullptr) {
	sLog.error ("Cannot detect screen sizes using xrandr, fullscreen detection might not work");
	return;
    }

    for (int i = 0; i < screenResources->noutput; i++) {
	const XRROutputInfo* info = XRRGetOutputInfo (this->m_display, screenResources, screenResources->outputs[i]);

	// screen not in use, ignore it
	if (info == nullptr || info->connection != RR_Connected) {
	    continue;
	}

	XRRCrtcInfo* crtc = XRRGetCrtcInfo (this->m_display, screenResources, info->crtc);

	// screen not active, ignore it
	if (crtc == nullptr) {
	    continue;
	}

	// add the screen to the list of screens
	this->m_screens.emplace (std::string (info->name), glm::ivec4 (crtc->x, crtc->y, crtc->width, crtc->height));

	XRRFreeCrtcInfo (crtc);
    }

    XRRFreeScreenResources (screenResources);
}

void X11FullScreenDetector::stop () {
    if (this->m_display == nullptr) {
	return;
    }

    XCloseDisplay (this->m_display);
    this->m_display = nullptr;
}

__attribute__ ((constructor)) void registerX11FullscreenDetector () {
    sVideoFactories.registerFullscreenDetector (
	"x11", [] (ApplicationContext& context, VideoDriver& driver) -> std::unique_ptr<FullScreenDetector> {
	    return std::make_unique<X11FullScreenDetector> (context, driver);
	}
    );
}

} // namespace WallpaperEngine::Render::Drivers::Detectors
