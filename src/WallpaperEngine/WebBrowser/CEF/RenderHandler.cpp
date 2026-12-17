#include "RenderHandler.h"
#include "WallpaperEngine/Logging/Log.h"

#include <algorithm>

using namespace WallpaperEngine::WebBrowser::CEF;

RenderHandler::RenderHandler (WallpaperEngine::Render::Wallpapers::CWeb* webdata) : m_webdata (webdata) { }

// Required by CEF
void RenderHandler::GetViewRect (CefRefPtr<CefBrowser> browser, CefRect& rect) {
    if (!this->m_webdata) {
	rect = CefRect (0, 0, 1, 1);
	return;
    }
    rect = CefRect (0, 0, this->m_webdata->getWidth (), this->m_webdata->getHeight ());
}

// Will be executed in CEF message loop
void RenderHandler::OnPaint (
    CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects, const void* buffer,
    const int width, const int height
) {
    // Only paint main view frames; ignore PET_POPUP buffers which have popup-only dimensions
    if (type != PET_VIEW || !this->m_webdata || !buffer || width <= 0 || height <= 0) {
	return;
    }

    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, this->texture ());
    glPixelStorei (GL_UNPACK_ALIGNMENT, 4);

    const bool fullUpload = (width != this->m_texWidth || height != this->m_texHeight || dirtyRects.empty ()
			     || (dirtyRects.size () == 1 && dirtyRects[0].x == 0 && dirtyRects[0].y == 0
				 && dirtyRects[0].width >= width && dirtyRects[0].height >= height));

    if (fullUpload) {
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei (GL_UNPACK_SKIP_PIXELS, 0);
	glPixelStorei (GL_UNPACK_SKIP_ROWS, 0);
	if (width != this->m_texWidth || height != this->m_texHeight) {
	    glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, buffer);
	    this->m_texWidth = width;
	    this->m_texHeight = height;
	} else {
	    glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, width, height, GL_BGRA_EXT, GL_UNSIGNED_BYTE, buffer);
	}
    } else {
	glPixelStorei (GL_UNPACK_ROW_LENGTH, width);
	for (const auto& rect : dirtyRects) {
	    const int x0 = std::clamp (rect.x, 0, width);
	    const int y0 = std::clamp (rect.y, 0, height);
	    const int x1 = std::clamp (rect.x + rect.width, 0, width);
	    const int y1 = std::clamp (rect.y + rect.height, 0, height);
	    const int w = x1 - x0;
	    const int h = y1 - y0;
	    if (w <= 0 || h <= 0) {
		continue;
	    }
	    glPixelStorei (GL_UNPACK_SKIP_PIXELS, x0);
	    glPixelStorei (GL_UNPACK_SKIP_ROWS, y0);
	    glTexSubImage2D (GL_TEXTURE_2D, 0, x0, y0, w, h, GL_BGRA_EXT, GL_UNSIGNED_BYTE, buffer);
	}
	glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei (GL_UNPACK_SKIP_PIXELS, 0);
	glPixelStorei (GL_UNPACK_SKIP_ROWS, 0);
    }

    glBindTexture (GL_TEXTURE_2D, 0);
}

int RenderHandler::getWidth () const { return this->m_webdata->getWidth (); }

int RenderHandler::getHeight () const { return this->m_webdata->getHeight (); }

// Must be the color texture attached to the wallpaper FBO — not the FBO name
// itself. Binding the FBO id as GL_TEXTURE_2D leaves the wallpaper black.
GLuint RenderHandler::texture () const { return this->m_webdata->getWallpaperTexture (); }