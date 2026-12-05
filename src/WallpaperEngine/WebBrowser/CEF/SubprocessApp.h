#pragma once

#include <map>
#include <string>
#include <vector>

#include "WPSchemeHandlerFactory.h"
#include "WallpaperEngine/WebBrowser/WebBrowserContext.h"
#include "include/cef_app.h"
#include "include/cef_render_process_handler.h"

namespace WallpaperEngine::Application {
class WallpaperApplication;
}

namespace WallpaperEngine::WebBrowser::CEF {
class SubprocessApp : public CefApp, public CefRenderProcessHandler {
public:
    explicit SubprocessApp (WallpaperEngine::Application::WallpaperApplication& application);
    explicit SubprocessApp (std::vector<std::string> workshopIds);

    void OnRegisterCustomSchemes (CefRawPtr<CefSchemeRegistrar> registrar) override;
    [[nodiscard]] CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler () override { return this; }
    void OnContextCreated (
	CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context
    ) override;

protected:
    [[nodiscard]] const WallpaperEngine::Application::WallpaperApplication* getApplication () const;
    [[nodiscard]] const std::map<std::string, WPSchemeHandlerFactory*>& getHandlerFactories () const;
    [[nodiscard]] const std::vector<std::string>& getWorkshopIds () const;

private:
    std::vector<std::string> m_workshopIds = {};
    std::map<std::string, WPSchemeHandlerFactory*> m_handlerFactories = {};
    WallpaperEngine::Application::WallpaperApplication* m_application = nullptr;
    IMPLEMENT_REFCOUNTING (SubprocessApp);
    DISALLOW_COPY_AND_ASSIGN (SubprocessApp);
};
}