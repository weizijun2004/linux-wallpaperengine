#include "SubprocessApp.h"
#include "WPSchemeHandlerFactory.h"
#include "WallpaperEngine/Data/Model/Project.h"

#include <ranges>

using namespace WallpaperEngine::WebBrowser::CEF;

SubprocessApp::SubprocessApp (WallpaperEngine::Application::WallpaperApplication& application) :
    m_application (&application) {
    for (const auto& info : this->m_application->getBackgrounds () | std::views::values) {
	this->m_workshopIds.push_back (info->workshopId);
	this->m_handlerFactories[info->workshopId] = new WPSchemeHandlerFactory (*info);
    }
}

SubprocessApp::SubprocessApp (std::vector<std::string> workshopIds) : m_workshopIds (std::move (workshopIds)) { }

void SubprocessApp::OnRegisterCustomSchemes (CefRawPtr<CefSchemeRegistrar> registrar) {
    // register all the needed schemes, "wp" + the background id is going to be our scheme
    for (const auto& workshopId : this->m_workshopIds) {
	registrar->AddCustomScheme (
	    WPSchemeHandlerFactory::generateSchemeName (workshopId),
	    CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE | CEF_SCHEME_OPTION_CORS_ENABLED
		| CEF_SCHEME_OPTION_FETCH_ENABLED
	);
    }
}

const WallpaperEngine::Application::WallpaperApplication* SubprocessApp::getApplication () const {
    return this->m_application;
}

const std::map<std::string, WPSchemeHandlerFactory*>& SubprocessApp::getHandlerFactories () const {
    return this->m_handlerFactories;
}

const std::vector<std::string>& SubprocessApp::getWorkshopIds () const { return this->m_workshopIds; }

void SubprocessApp::OnContextCreated (
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context
) {
    static constexpr const char* kPreloadScript =
	"window.wallpaperRegisterAudioListener = function(cb) { window.__weAudioListener = cb; };"
	"window.wallpaperRegisterMediaStatusListener = function(cb) { window.__weMediaStatusListener = cb; };"
	"window.wallpaperRegisterMediaPropertiesListener = function(cb) { window.__weMediaPropsListener = cb; };"
	"window.wallpaperRegisterMediaPlaybackListener = function(cb) { window.__weMediaPlaybackListener = cb; };"
	"window.wallpaperRegisterMediaThumbnailListener = function(cb) { window.__weMediaThumbListener = cb; };"
	"window.wallpaperRegisterMediaTimelineListener = function(cb) { window.__weMediaTimelineListener = cb; };";

    if (context && context->IsValid ()) {
	CefRefPtr<CefV8Value> retval;
	CefRefPtr<CefV8Exception> exception;
	context->Eval (kPreloadScript, frame ? frame->GetURL () : CefString (), 1, retval, exception);
    } else if (frame) {
	frame->ExecuteJavaScript (kPreloadScript, frame->GetURL (), 0);
    }
}