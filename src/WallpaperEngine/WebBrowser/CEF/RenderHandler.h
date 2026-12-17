#pragma once

#include "WallpaperEngine/Render/Wallpapers/CWeb.h"
#include "include/cef_browser.h"

namespace WallpaperEngine::Render::Wallpapers {
class CWeb;
}

namespace WallpaperEngine::WebBrowser::CEF {
// *************************************************************************
//! \brief Private implementation to handle CEF events to draw the web page.
// *************************************************************************
class RenderHandler : public CefRenderHandler {
public:
    explicit RenderHandler (WallpaperEngine::Render::Wallpapers::CWeb* webdata);

    //! \brief
    ~RenderHandler () override = default;

    void detach () { this->m_webdata = nullptr; }
    void resetTextureSize () {
	this->m_texWidth = 0;
	this->m_texHeight = 0;
    }

    //! \brief CefRenderHandler interface
    void GetViewRect (CefRefPtr<CefBrowser> browser, CefRect& rect) override;

    //! \brief CefRenderHandler interface
    //! Update the OpenGL texture.
    void OnPaint (
	CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects, const void* buffer, int width,
	int height
    ) override;

    //! \brief CefBase interface
    IMPLEMENT_REFCOUNTING (RenderHandler);

private:
    WallpaperEngine::Render::Wallpapers::CWeb* m_webdata = nullptr;
    int m_texWidth = 0;
    int m_texHeight = 0;

    [[nodiscard]] int getWidth () const;
    [[nodiscard]] int getHeight () const;

    //! \brief Return the OpenGL texture handle
    [[nodiscard]] GLuint texture () const;
};
} // namespace WallpaperEngine::WebBrowser::CEF