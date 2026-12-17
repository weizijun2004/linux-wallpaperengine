// This code is a modification of the original projects that can be found at
// https://github.com/if1live/cef-gl-example
// https://github.com/andmcgregor/cefgui
#include "CWeb.h"
#include "WallpaperEngine/WebBrowser/CEF/WPSchemeHandlerFactory.h"

#include <cmath>
#include <sstream>

#include <nlohmann/json.hpp>

#include "WallpaperEngine/Audio/AudioContext.h"
#include "WallpaperEngine/Audio/Drivers/Recorders/PlaybackRecorder.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/Property.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"

using namespace WallpaperEngine::Render;
using namespace WallpaperEngine::Render::Wallpapers;

using namespace WallpaperEngine::WebBrowser;
using namespace WallpaperEngine::WebBrowser::CEF;

CWeb::CWeb (
    const Wallpaper& wallpaper, RenderContext& context, AudioContext& audioContext, WebBrowserContext& browserContext,
    const WallpaperState::TextureUVsScaling& scalingMode, const uint32_t& clampMode
) : CWallpaper (wallpaper, context, audioContext, scalingMode, clampMode), m_browserContext (browserContext) {
    const int initW = context.getOutput ().getFullWidth ();
    const int initH = context.getOutput ().getFullHeight ();
    this->m_width = initW > 0 ? initW : 1920;
    this->m_height = initH > 0 ? initH : 1080;

    // setup framebuffers at full output resolution so CEF starts at the target size
    this->setupFramebuffers ();

    CefWindowInfo window_info;
    window_info.SetAsWindowless (0);

    this->m_renderHandler = new WebBrowser::CEF::RenderHandler (this);

    CefBrowserSettings browserSettings;
    // CEF off-screen rendering supports 1..60 fps
    browserSettings.windowless_frame_rate
	= std::clamp (context.getApp ().getContext ().settings.render.maximumFPS, 1, 60);

    this->m_client = new WebBrowser::CEF::BrowserClient (
	this->m_renderHandler,
	[this, alive = this->m_alive] () {
	    if (*alive) {
		this->onPageLoaded ();
	    }
	}
    );
    // use the custom scheme for the wallpaper's files
    const std::string htmlURL = WPSchemeHandlerFactory::generateSchemeName (this->getWeb ().project.workshopId)
	+ "://root/" + this->getWeb ().filename;
    this->m_browser
	= CefBrowserHost::CreateBrowserSync (window_info, this->m_client, htmlURL, browserSettings, nullptr, nullptr);
}

void CWeb::setSize (const int width, const int height) {
    this->m_width = width > 0 ? width : this->m_width;
    this->m_height = height > 0 ? height : this->m_height;

    // do not refresh the texture if any of the sizes are invalid
    if (this->m_width <= 0 || this->m_height <= 0) {
	return;
    }

    // reconfigure the texture and sync FBO/RenderHandler dimensions
    glBindTexture (GL_TEXTURE_2D, this->getWallpaperTexture ());
    glTexImage2D (
	GL_TEXTURE_2D, 0, GL_RGBA8, this->getWidth (), this->getHeight (), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr
    );
    if (this->m_sceneFBO != nullptr) {
	this->m_sceneFBO->updateResolution (
	    static_cast<uint32_t> (this->m_width), static_cast<uint32_t> (this->m_height),
	    static_cast<uint32_t> (this->m_width), static_cast<uint32_t> (this->m_height)
	);
    }
    if (this->m_renderHandler) {
	this->m_renderHandler->resetTextureSize ();
    }

    // Notify cef that it was resized(maybe it's not even needed)
    if (this->m_browser) {
	this->m_browser->GetHost ()->WasResized ();
    }
}

void CWeb::setPause (const bool newState) {
    if (this->m_browser) {
	this->m_browser->GetHost ()->WasHidden (newState);
    }
}

std::string CWeb::buildUserPropertiesJson () const {
    nlohmann::json propsJson = nlohmann::json::object ();

    for (const auto& [key, prop] : this->getWeb ().project.properties) {
	if (!prop) {
	    continue;
	}

	nlohmann::json entry = nlohmann::json::object ();
	if (prop->is<PropertyBoolean> ()) {
	    entry["value"] = prop->getBool ();
	} else if (prop->is<PropertySlider> ()) {
	    entry["value"] = prop->getFloat ();
	} else if (prop->is<PropertyColor> ()) {
	    const glm::vec3 c = prop->getVec3 ();
	    std::ostringstream oss;
	    oss << c.r << " " << c.g << " " << c.b;
	    entry["value"] = oss.str ();
	} else if (prop->is<PropertyText> ()) {
	    entry["value"] = prop->text;
	} else {
	    switch (prop->getType ()) {
		case DynamicValue::Boolean:
		    entry["value"] = prop->getBool ();
		    break;
		case DynamicValue::Int:
		    entry["value"] = prop->getInt ();
		    break;
		case DynamicValue::Float:
		    entry["value"] = prop->getFloat ();
		    break;
		case DynamicValue::Vec3: {
		    const glm::vec3 c = prop->getVec3 ();
		    std::ostringstream oss;
		    oss << c.r << " " << c.g << " " << c.b;
		    entry["value"] = oss.str ();
		    break;
		}
		default:
		    entry["value"] = prop->getString ();
		    break;
	    }
	}

	propsJson[key] = std::move (entry);
    }

    return propsJson.dump ();
}

void CWeb::onPageLoaded () {
    this->m_pageLoaded = true;

    if (!this->m_browser) {
	return;
    }

    CefRefPtr<CefFrame> frame = this->m_browser->GetMainFrame ();
    if (!frame) {
	return;
    }

    const int fps = std::clamp (this->getContext ().getApp ().getContext ().settings.render.maximumFPS, 1, 60);
    const std::string propsDump = this->buildUserPropertiesJson ();

    std::ostringstream js;
    js << "if (window.wallpaperPropertyListener) {"
       << " if (window.wallpaperPropertyListener.applyGeneralProperties)"
       << "   window.wallpaperPropertyListener.applyGeneralProperties({ fps: " << fps << " });"
       << " if (window.wallpaperPropertyListener.applyUserProperties)"
       << "   window.wallpaperPropertyListener.applyUserProperties(" << propsDump << ");"
       << "}";

    frame->ExecuteJavaScript (js.str (), frame->GetURL (), 0);
}

void CWeb::pushAudioData () {
    if (!this->m_pageLoaded || !this->m_browser || !this->getWeb ().project.supportsAudioProcessing) {
	return;
    }

    CefRefPtr<CefFrame> frame = this->m_browser->GetMainFrame ();
    if (!frame) {
	return;
    }

    const auto& audio64 = this->getAudioContext ().getRecorder ().audio64;
    std::ostringstream js;
    js << "if (window.__weAudioListener) window.__weAudioListener([";
    for (int ch = 0; ch < 2; ++ch) {
	for (int i = 0; i < 64; ++i) {
	    if (ch > 0 || i > 0) {
		js << ',';
	    }
	    const float val = std::isfinite (audio64[i]) ? audio64[i] : 0.0f;
	    js << val;
	}
    }
    js << "]);";

    frame->ExecuteJavaScript (js.str (), frame->GetURL (), 0);
}

void CWeb::renderFrame (const glm::ivec4& viewport) {
    // ensure the viewport matches the window size, and resize if needed
    if (viewport.z != this->getWidth () || viewport.w != this->getHeight ()) {
	this->setSize (viewport.z, viewport.w);
    }

    // ensure the virtual mouse position is up to date
    this->updateMouse (viewport);
    // use the scene's framebuffer by default
    glBindFramebuffer (GL_FRAMEBUFFER, this->getWallpaperFramebuffer ());
    // ensure we render over the whole framebuffer
    glViewport (0, 0, this->getWidth (), this->getHeight ());

    // Cef processes all messages, including OnPaint, which renders frame
    // If there is no OnPaint in message loop, we will not update(render) frame
    //  This means some frames will not have OnPaint call in cef messageLoop
    //  Because of that glClear will result in flickering on higher fps
    //  Do not use glClear until some method to control rendering with cef is supported
    // We might actually try to use cef to execute javascript, and not using off-screen rendering at all
    // But for now let it be like this
    //  glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    CefDoMessageLoopWork ();

    if (!this->m_pageLoaded && this->m_browser && !this->m_browser->IsLoading ()) {
	this->onPageLoaded ();
    }

    this->pushAudioData ();
}

void CWeb::updateMouse (const glm::ivec4& viewport) {
    if (!this->m_browser || viewport.z <= 0 || viewport.w <= 0) {
	return;
    }

    // update virtual mouse position first
    auto& input = this->getContext ().getInputContext ().getMouseInput ();

    const glm::dvec2 position = input.position ();
    const auto leftClick = input.leftClick ();
    const auto rightClick = input.rightClick ();

    CefMouseEvent evt;
    // Set mouse current position. Maybe clamps are not needed
    evt.x = std::clamp (static_cast<int> (position.x - viewport.x), 0, viewport.z);
    // Convert from OpenGL coordinates (Y=0 at bottom) to CEF coordinates (Y=0 at top)
    evt.y = viewport.w - std::clamp (static_cast<int> (position.y - viewport.y), 0, viewport.w);
    evt.modifiers = 0;
    if (leftClick == WallpaperEngine::Input::MouseClickStatus::Clicked) {
	evt.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
    }
    if (rightClick == WallpaperEngine::Input::MouseClickStatus::Clicked) {
	evt.modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
    }

    // Only forward mouse-move IPC to Chromium when pointer position or button modifiers changed
    if (!this->m_hasMouseState || evt.x != this->m_lastMouseX || evt.y != this->m_lastMouseY
	|| evt.modifiers != this->m_lastMouseModifiers) {
	this->m_browser->GetHost ()->SendMouseMoveEvent (evt, false);
	this->m_hasMouseState = true;
	this->m_lastMouseX = evt.x;
	this->m_lastMouseY = evt.y;
	this->m_lastMouseModifiers = evt.modifiers;
    }

    // TODO: ANY OTHER MOUSE EVENTS TO SEND?
    if (leftClick != this->m_leftClick) {
	this->m_browser->GetHost ()->SendMouseClickEvent (
	    evt, CefBrowserHost::MouseButtonType::MBT_LEFT,
	    leftClick == WallpaperEngine::Input::MouseClickStatus::Released, 1
	);
    }

    if (rightClick != this->m_rightClick) {
	this->m_browser->GetHost ()->SendMouseClickEvent (
	    evt, CefBrowserHost::MouseButtonType::MBT_RIGHT,
	    rightClick == WallpaperEngine::Input::MouseClickStatus::Released, 1
	);
    }

    this->m_leftClick = leftClick;
    this->m_rightClick = rightClick;
}

CWeb::~CWeb () {
    *this->m_alive = false;
    if (this->m_renderHandler) {
	this->m_renderHandler->detach ();
    }
    if (this->m_browser) {
	this->m_browser->GetHost ()->CloseBrowser (true);
	this->m_browser = nullptr;
    }
    for (int i = 0; i < 5; ++i) {
	CefDoMessageLoopWork ();
    }
}
