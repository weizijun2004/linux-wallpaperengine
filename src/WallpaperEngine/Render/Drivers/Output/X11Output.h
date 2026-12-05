#pragma once

#include <glm/vec4.hpp>
#include <map>
#include <string>

#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

#include "Output.h"
#include "WallpaperEngine/Render/Drivers/VideoDriver.h"

namespace WallpaperEngine::Render::Drivers::Output {
class X11Output final : public Output {
public:
    X11Output (ApplicationContext& context, VideoDriver& driver);
    ~X11Output () override;

    void reset () override;

    bool renderVFlip () const override;
    bool renderMultiple () const override;
    bool haveImageBuffer () const override;
    void* getImageBuffer () const override;
    uint32_t getImageBufferSize () const override;
    void updateRender () const override;
    [[nodiscard]] Window getDesktopWindow () const;
    [[nodiscard]] int getWindowX () const { return this->m_windowX; }
    [[nodiscard]] int getWindowY () const { return this->m_windowY; }

private:
    [[nodiscard]] bool isDesktopMode () const;
    void loadScreenInfo ();
    void discoverOutputs (XRRScreenResources* screenResources);
    void validateOutputs () const;
    void initX11Background ();
    void free ();

    Display* m_display = nullptr;
    Pixmap m_pixmap;
    Window m_root;
    Window m_desktopWindow = None;
    int m_windowX = 0;
    int m_windowY = 0;
    GC m_gc;
    char* m_imageData = nullptr;
    uint32_t m_imageSize = 0;
    XImage* m_image = nullptr;
    std::vector<OutputViewport*> m_screens = {};
};
} // namespace WallpaperEngine::Render::Drivers::Output