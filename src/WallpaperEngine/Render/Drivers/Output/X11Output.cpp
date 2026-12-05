#include "X11Output.h"
#include "GLFWOutputViewport.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Drivers/GLFWOpenGLDriver.h"

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>

#include <algorithm>
#include <climits>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>

using namespace WallpaperEngine::Render::Drivers::Output;

void CustomXIOErrorExitHandler (Display* dsp, void* userdata) {
    const auto context = static_cast<X11Output*> (userdata);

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

X11Output::X11Output (ApplicationContext& context, VideoDriver& driver) :
    Output (context, driver), m_display (nullptr), m_pixmap (None), m_root (None), m_desktopWindow (None),
    m_gc (None), m_imageData (nullptr), m_imageSize (0), m_image (nullptr) {
    // do not use previous handler, it might stop the app under weird circumstances
    XSetErrorHandler (CustomXErrorHandler);
    XSetIOErrorHandler (CustomXIOErrorHandler);

    this->loadScreenInfo ();
}

X11Output::~X11Output () { this->free (); }

void X11Output::reset () {
    // first free whatever we have right now
    this->free ();
    // re-load screen info
    this->loadScreenInfo ();
    // do the same for the detector
    // TODO: BRING BACK THIS FUNCTIONALITY
    // this->m_driver.getFullscreenDetector ().reset ();
}

void X11Output::free () {
    // delete owned viewport objects (m_viewports holds non-owning aliases)
    for (const auto& screen : this->m_screens) {
	delete screen;
    }

    this->m_screens.clear ();
    this->m_viewports.clear ();

    // free all the resources we've got
    if (this->m_image != nullptr) {
	// m_imageData is allocated with new[], so detach before XDestroyImage frees the struct
	this->m_image->data = nullptr;
	XDestroyImage (this->m_image);
	this->m_image = nullptr;
    }

    if (this->m_display != nullptr) {
	if (this->m_gc != None) {
	    XFreeGC (this->m_display, this->m_gc);
	    this->m_gc = None;
	}

	if (this->m_pixmap != None) {
	    XFreePixmap (this->m_display, this->m_pixmap);
	    this->m_pixmap = None;
	}
    }

    delete[] this->m_imageData;
    this->m_imageData = nullptr;
    this->m_imageSize = 0;
    this->m_desktopWindow = None;
    this->m_root = None;

    if (this->m_display != nullptr) {
	XCloseDisplay (this->m_display);
	this->m_display = nullptr;
    }
}

bool X11Output::isDesktopMode () const {
    return this->m_context.settings.render.x11.mode == ApplicationContext::X11_MODE_DESKTOP;
}

Window X11Output::getDesktopWindow () const { return this->m_desktopWindow; }

void* X11Output::getImageBuffer () const { return this->m_imageData; }

bool X11Output::renderVFlip () const { return this->isDesktopMode (); }

bool X11Output::renderMultiple () const { return this->m_viewports.size () > 1; }

bool X11Output::haveImageBuffer () const { return !this->isDesktopMode (); }

uint32_t X11Output::getImageBufferSize () const { return this->m_imageSize; }

void X11Output::loadScreenInfo () {
    this->m_display = XOpenDisplay (nullptr);
    if (this->m_display == nullptr) {
	sLog.error ("Cannot open X11 display");
	return;
    }
    // set the error handling to try and recover from X disconnections
#ifdef HAVE_XSETIOERROREXITHANDLER
    XSetIOErrorExitHandler (this->m_display, CustomXIOErrorExitHandler, this);
#endif /* HAVE_XSETIOERROREXITHANDLER */

    int xrandr_result, xrandr_error;

    if (!XRRQueryExtension (this->m_display, &xrandr_result, &xrandr_error)) {
	sLog.error ("XRandr is not present, cannot detect specified screens, running in window mode");
	return;
    }

    this->m_root = DefaultRootWindow (this->m_display);
    this->m_fullWidth = DisplayWidth (this->m_display, DefaultScreen (this->m_display));
    this->m_fullHeight = DisplayHeight (this->m_display, DefaultScreen (this->m_display));
    XRRScreenResources* screenResources = XRRGetScreenResources (this->m_display, DefaultRootWindow (this->m_display));

    if (screenResources == nullptr) {
	sLog.error ("Cannot detect screen sizes using xrandr, running in window mode");
	return;
    }

    discoverOutputs (screenResources);
    XRRFreeScreenResources (screenResources);
    validateOutputs ();
    initX11Background ();
}

void X11Output::discoverOutputs (XRRScreenResources* screenResources) {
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

	// check if this screen is part of a span group
	bool inSpanGroup = false;
	for (const auto& spanGroup : this->m_context.settings.general.spanGroups) {
	    for (const auto& screen : spanGroup.screens) {
		if (screen == info->name) {
		    inSpanGroup = true;
		    break;
		}
	    }
	    if (inSpanGroup) {
		break;
	    }
	}

	// only keep info of registered screens
	if (inSpanGroup
	    || this->m_context.settings.general.screenBackgrounds.find (info->name)
		!= this->m_context.settings.general.screenBackgrounds.end ()) {
	    sLog.out (
		"Found requested screen: ", info->name, " -> ", crtc->x, "x", crtc->y, ":", crtc->width, "x",
		crtc->height
	    );

	    const int glY
		= this->isDesktopMode () ? (this->m_fullHeight - static_cast<int> (crtc->y + crtc->height)) : crtc->y;
	    auto* vp = new GLFWOutputViewport { { crtc->x, glY, crtc->width, crtc->height }, info->name };
	    vp->globalPosition = { crtc->x, crtc->y };
	    vp->logicalSize = { crtc->width, crtc->height };
	    this->m_screens.push_back (vp);
	    this->m_viewports[info->name] = vp;
	}

	XRRFreeCrtcInfo (crtc);
    }
}

void X11Output::validateOutputs () const {
    bool any = false;

    for (const auto& o : this->m_screens) {
	const auto cur = this->m_context.settings.general.screenBackgrounds.find (o->name);

	if (cur != this->m_context.settings.general.screenBackgrounds.end ()) {
	    any = true;
	    break;
	}

	// also check span groups
	for (const auto& spanGroup : this->m_context.settings.general.spanGroups) {
	    for (const auto& screen : spanGroup.screens) {
		if (screen == o->name) {
		    any = true;
		    break;
		}
	    }
	    if (any) {
		break;
	    }
	}
	if (any) {
	    break;
	}
    }

    if (!any) {
	sLog.error ("No outputs could be initialized, please check the parameters and try again");
	sLog.error ("Detected outputs:");

	for (const auto& o : this->m_screens) {
	    sLog.error ("  ", o->name);
	}

	sLog.error ("Requested: ");

	for (const auto& o : this->m_context.settings.general.screenBackgrounds | std::views::keys) {
	    sLog.error ("  ", o);
	}

	sLog.exception ("Cannot continue...");
    }
}

void X11Output::initX11Background () {
    if (this->isDesktopMode ()) {
	// Size desktop window tightly to the bounding box of requested screens so unused monitors are untouched
	int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
	for (const auto* vp : this->m_screens) {
	    minX = std::min (minX, vp->globalPosition.x);
	    minY = std::min (minY, vp->globalPosition.y);
	    maxX = std::max (maxX, vp->globalPosition.x + vp->logicalSize.x);
	    maxY = std::max (maxY, vp->globalPosition.y + vp->logicalSize.y);
	}
	if (minX < maxX && minY < maxY) {
	    this->m_windowX = minX;
	    this->m_windowY = minY;
	    this->m_fullWidth = maxX - minX;
	    this->m_fullHeight = maxY - minY;
	    for (auto* vp : this->m_screens) {
		const int localX = vp->globalPosition.x - this->m_windowX;
		const int localY = vp->globalPosition.y - this->m_windowY;
		const int glY = this->m_fullHeight - (localY + vp->logicalSize.y);
		vp->viewport = { localX, glY, vp->logicalSize.x, vp->logicalSize.y };
	    }
	}

	const auto& glfwDriver = dynamic_cast<GLFWOpenGLDriver&> (this->m_driver);
	const Window xwin = glfwGetX11Window (glfwDriver.getWindow ());
	this->m_desktopWindow = xwin;

	if (xwin == None) {
	    sLog.exception ("Failed to obtain X11 window handle from GLFW");
	}

	const Atom wmWindowType = XInternAtom (this->m_display, "_NET_WM_WINDOW_TYPE", False);
	const Atom wmWindowTypeDesktop = XInternAtom (this->m_display, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	XChangeProperty (
	    this->m_display, xwin, wmWindowType, XA_ATOM, 32, PropModeReplace,
	    reinterpret_cast<const unsigned char*> (&wmWindowTypeDesktop), 1
	);

	const Atom wmState = XInternAtom (this->m_display, "_NET_WM_STATE", False);
	const Atom wmStates[4] = {
	    XInternAtom (this->m_display, "_NET_WM_STATE_BELOW", False),
	    XInternAtom (this->m_display, "_NET_WM_STATE_STICKY", False),
	    XInternAtom (this->m_display, "_NET_WM_STATE_SKIP_TASKBAR", False),
	    XInternAtom (this->m_display, "_NET_WM_STATE_SKIP_PAGER", False),
	};
	XChangeProperty (
	    this->m_display, xwin, wmState, XA_ATOM, 32, PropModeReplace,
	    reinterpret_cast<const unsigned char*> (wmStates), 4
	);

	const Atom wmDesktop = XInternAtom (this->m_display, "_NET_WM_DESKTOP", False);
	const unsigned long allDesktops = 0xFFFFFFFFUL;
	XChangeProperty (
	    this->m_display, xwin, wmDesktop, XA_CARDINAL, 32, PropModeReplace,
	    reinterpret_cast<const unsigned char*> (&allDesktops), 1
	);

	if (XSizeHints* sizeHints = XAllocSizeHints ()) {
	    sizeHints->flags = USPosition | USSize;
	    sizeHints->x = this->m_windowX;
	    sizeHints->y = this->m_windowY;
	    sizeHints->width = this->m_fullWidth;
	    sizeHints->height = this->m_fullHeight;
	    XSetWMNormalHints (this->m_display, xwin, sizeHints);
	    XFree (sizeHints);
	}

	// Sync properties before GLFW maps the window over its separate Display connection
	XSync (this->m_display, False);

	this->m_driver.resizeWindow ({ this->m_windowX, this->m_windowY, this->m_fullWidth, this->m_fullHeight });
	this->m_driver.showWindow ();
	if (Display* glfwDisplay = glfwGetX11Display ()) {
	    XFlush (glfwDisplay);
	}
	XMoveResizeWindow (this->m_display, xwin, this->m_windowX, this->m_windowY, this->m_fullWidth, this->m_fullHeight);
	XLowerWindow (this->m_display, xwin);
	XFlush (this->m_display);
	return;
    }

    // create pixmap so we can draw things in there
    this->m_pixmap = XCreatePixmap (this->m_display, this->m_root, this->m_fullWidth, this->m_fullHeight, 24);
    this->m_gc = XCreateGC (this->m_display, this->m_pixmap, 0, nullptr);
    // pre-fill it with black
    XFillRectangle (this->m_display, this->m_pixmap, this->m_gc, 0, 0, this->m_fullWidth, this->m_fullHeight);
    // set the window background as our pixmap
    XSetWindowBackgroundPixmap (this->m_display, this->m_root, this->m_pixmap);
    // allocate space for the image's data
    this->m_imageSize = this->m_fullWidth * this->m_fullHeight * 4;
    this->m_imageData = new char[this->m_fullWidth * this->m_fullHeight * 4];
    // create an image so we can copy it over
    this->m_image = XCreateImage (
	this->m_display, CopyFromParent, 24, ZPixmap, 0, this->m_imageData, this->m_fullWidth, this->m_fullHeight, 32, 0
    );
    // setup driver's render changing the window's size
    this->m_driver.resizeWindow ({ this->m_fullWidth, this->m_fullHeight });
}

void X11Output::updateRender () const {
    if (this->isDesktopMode ()) {
	return;
    }

    // put the image back into the screen
    XPutImage (
	this->m_display, this->m_pixmap, this->m_gc, this->m_image, 0, 0, 0, 0, this->m_fullWidth, this->m_fullHeight
    );

    // _XROOTPMAP_ID & ESETROOT_PMAP_ID allow other programs (compositors) to
    // edit the background. Without these, other programs will clear the screen.
    // it also forces the compositor to refresh the background (tested with picom)
    const Atom prop_root = XInternAtom (this->m_display, "_XROOTPMAP_ID", False);
    const Atom prop_esetroot = XInternAtom (this->m_display, "ESETROOT_PMAP_ID", False);
    XChangeProperty (
	this->m_display, this->m_root, prop_root, XA_PIXMAP, 32, PropModeReplace, (unsigned char*)&this->m_pixmap, 1
    );
    XChangeProperty (
	this->m_display, this->m_root, prop_esetroot, XA_PIXMAP, 32, PropModeReplace, (unsigned char*)&this->m_pixmap, 1
    );

    XClearWindow (this->m_display, this->m_root);
    XFlush (this->m_display);
}
