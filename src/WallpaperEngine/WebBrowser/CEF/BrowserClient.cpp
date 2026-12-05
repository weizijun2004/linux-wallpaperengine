#include "BrowserClient.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine::WebBrowser::CEF;

BrowserClient::BrowserClient (CefRefPtr<CefRenderHandler> ptr, std::function<void ()> onLoadEnd) :
    m_renderHandler (std::move (ptr)), m_onLoadEnd (std::move (onLoadEnd)) { }

CefRefPtr<CefRenderHandler> BrowserClient::GetRenderHandler () { return m_renderHandler; }

CefRefPtr<CefLoadHandler> BrowserClient::GetLoadHandler () { return this; }

CefRefPtr<CefDisplayHandler> BrowserClient::GetDisplayHandler () { return this; }

void BrowserClient::OnLoadEnd (CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode) {
    if (frame && frame->IsMain () && this->m_onLoadEnd) {
	this->m_onLoadEnd ();
    }
}

void BrowserClient::OnLoadError (
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode, const CefString& errorText,
    const CefString& failedUrl
) {
    if (errorCode == ERR_ABORTED) {
	return;
    }
    sLog.error ("CEF load error (", errorCode, "): ", errorText.ToString (), " url=", failedUrl.ToString ());
}

bool BrowserClient::OnConsoleMessage (
    CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message, const CefString& source, int line
) {
    if (level >= LOGSEVERITY_ERROR) {
	sLog.error ("CEF console [", source.ToString (), ":", line, "]: ", message.ToString ());
    }
    return false;
}