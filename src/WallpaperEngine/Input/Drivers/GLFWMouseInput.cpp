#include "GLFWMouseInput.h"
#include <glm/common.hpp>

#include "WallpaperEngine/Render/Drivers/GLFWOpenGLDriver.h"

#ifdef ENABLE_X11
#define GLFW_EXPOSE_NATIVE_X11
#include "WallpaperEngine/Render/Drivers/Output/X11Output.h"
#include <GLFW/glfw3native.h>
#include <X11/Xlib.h>
#endif

using namespace WallpaperEngine::Input::Drivers;

GLFWMouseInput::GLFWMouseInput (const Render::Drivers::GLFWOpenGLDriver& driver) : m_driver (driver) { }

GLFWMouseInput::~GLFWMouseInput () {
#ifdef ENABLE_X11
    if (this->m_x11Display != nullptr) {
	XCloseDisplay (this->m_x11Display);
	this->m_x11Display = nullptr;
    }
#endif
}

void GLFWMouseInput::update () {
    const auto& context = this->m_driver.getApp ().getContext ();
    if (!context.settings.mouse.enabled) {
	this->m_reportedPosition = { 0, 0 };
	this->m_leftClick = MouseClickStatus::Released;
	this->m_rightClick = MouseClickStatus::Released;
	return;
    }

#ifdef ENABLE_X11
    if (context.settings.render.mode == Application::ApplicationContext::DESKTOP_BACKGROUND) {
	if (!this->m_x11InitAttempted) {
	    this->m_x11Display = XOpenDisplay (nullptr);
	    this->m_x11InitAttempted = true;
	}

	if (this->m_x11Display != nullptr) {
	    const Window rootWin = DefaultRootWindow (this->m_x11Display);
	    Window rootRet = None;
	    Window childRet = None;
	    int rootX = 0;
	    int rootY = 0;
	    int winX = 0;
	    int winY = 0;
	    unsigned int mask = 0;

	    if (XQueryPointer (
		    this->m_x11Display, rootWin, &rootRet, &childRet, &rootX, &rootY, &winX, &winY, &mask
		)) {
		const int fullHeight = this->m_driver.getOutput ().getFullHeight ();
		int offsetX = 0;
		int offsetY = 0;
		if (const auto* x11Out
		    = dynamic_cast<const Render::Drivers::Output::X11Output*> (&this->m_driver.getOutput ())) {
		    offsetX = x11Out->getWindowX ();
		    offsetY = x11Out->getWindowY ();
		}
		this->m_mousePosition = {
		    static_cast<double> (rootX - offsetX),
		    static_cast<double> (fullHeight - (rootY - offsetY)),
		};
		this->m_reportedPosition = glm::mix (this->m_reportedPosition, this->m_mousePosition, 1.0);

		bool allowClicks = context.settings.mouse.passthrough;
		if (!allowClicks) {
		    if (childRet == None) {
			allowClicks = true;
		    } else {
			const Window ourX11Win = glfwGetX11Window (this->m_driver.getWindow ());
			if (ourX11Win != None) {
			    if (childRet == ourX11Win) {
				allowClicks = true;
			    } else {
				Window queryRoot = None;
				Window ourParentWin = None;
				Window* children = nullptr;
				unsigned int nchildren = 0;
				if (XQueryTree (
					this->m_x11Display, ourX11Win, &queryRoot, &ourParentWin, &children, &nchildren
				    )) {
				    if (children != nullptr) {
					XFree (children);
				    }
				    if (ourParentWin != None && ourParentWin != rootWin && childRet == ourParentWin) {
					allowClicks = true;
				    }
				}
			    }
			}
		    }
		}

		if (allowClicks) {
		    this->m_leftClick
			= (mask & Button1Mask) != 0 ? MouseClickStatus::Clicked : MouseClickStatus::Released;
		    this->m_rightClick
			= (mask & Button3Mask) != 0 ? MouseClickStatus::Clicked : MouseClickStatus::Released;
		} else {
		    this->m_leftClick = MouseClickStatus::Released;
		    this->m_rightClick = MouseClickStatus::Released;
		}
	    }

	    return;
	}
    }
#endif

    const int leftClickState = glfwGetMouseButton (this->m_driver.getWindow (), GLFW_MOUSE_BUTTON_LEFT);
    const int rightClickState = glfwGetMouseButton (this->m_driver.getWindow (), GLFW_MOUSE_BUTTON_RIGHT);

    this->m_leftClick = leftClickState == GLFW_RELEASE ? MouseClickStatus::Released : MouseClickStatus::Clicked;
    this->m_rightClick = rightClickState == GLFW_RELEASE ? MouseClickStatus::Released : MouseClickStatus::Clicked;

    // update current mouse position
    glfwGetCursorPos (this->m_driver.getWindow (), &this->m_mousePosition.x, &this->m_mousePosition.y);

    // Convert from GLFW coordinate system (Y=0 at top) to OpenGL coordinate system (Y=0 at bottom)
    const glm::ivec2 framebufferSize = this->m_driver.getFramebufferSize ();
    this->m_mousePosition.y = static_cast<double> (framebufferSize.y) - this->m_mousePosition.y;

    // interpolate to the new position
    this->m_reportedPosition = glm::mix (this->m_reportedPosition, this->m_mousePosition, 1.0);
}

glm::dvec2 GLFWMouseInput::position () const { return this->m_reportedPosition; }

WallpaperEngine::Input::MouseClickStatus GLFWMouseInput::leftClick () const { return m_leftClick; }

WallpaperEngine::Input::MouseClickStatus GLFWMouseInput::rightClick () const { return m_rightClick; }