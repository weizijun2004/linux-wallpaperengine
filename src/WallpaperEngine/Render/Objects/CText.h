#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <GL/glew.h>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "WallpaperEngine/Render/CObject.h"
#include "WallpaperEngine/Scripting/ScriptableObject.h"

// Forward-declare FreeType types to avoid leaking the header into users.
struct FT_LibraryRec_;
struct FT_FaceRec_;
typedef struct FT_LibraryRec_* FT_Library;
typedef struct FT_FaceRec_* FT_Face;

namespace WallpaperEngine::Render::Wallpapers {
class CScene;
}

namespace WallpaperEngine::Render::Objects {
using namespace WallpaperEngine::Data::Model;

/**
 * Renders text objects via FreeType-rasterized RGBA textures drawn on a
 * textured quad with its own minimal GLSL shader. Supports UTF-8 decoding,
 * CJK font fallback, multi-line wrapping/ellipsis, alignment, opaque
 * background, parent transform chains, and unified ScriptEngine property
 * updates.
 */
class CText final : virtual public CObject, public Scripting::ScriptableObject {
public:
    CText (Wallpapers::CScene& scene, const Text& text);
    ~CText () override;

    void setup () override;
    void render () override;

private:
    struct ResolvedTransform {
	glm::vec3 origin;
	glm::vec3 scale;
	float angle;
    };

    void rebuildTextureFrom (const std::string& text);
    void buildShader ();
    void uploadQuadVertices ();

    bool initFreeType ();
    bool loadEmbeddedFont ();
    bool loadSystemFont ();
    bool loadFallbackFont ();
    void applyPixelSize (unsigned int pixelSize);
    [[nodiscard]] FT_Face selectFaceForCodepoint (uint32_t codepoint) const;

    [[nodiscard]] float computeScaleCompensate () const;
    [[nodiscard]] unsigned int computeEffectivePixelSize () const;
    [[nodiscard]] glm::vec2 computeAnchorOffset () const;
    [[nodiscard]] static ResolvedTransform localTransform (const Object& object);
    [[nodiscard]] ResolvedTransform resolveTransform (const Object& object) const;

    const Text& m_text;
    std::string m_lastRenderedText;
    unsigned int m_lastPixelSize = 0;
    float m_lastMaxWidth = 0.0f;

    FT_Library m_ftLibrary = nullptr;
    FT_Face m_ftFace = nullptr;
    FT_Face m_fallbackFace = nullptr;
    std::vector<uint8_t> m_fontData;

    GLuint m_texture = 0;
    GLuint m_program = 0;
    GLuint m_vao = 0;
    GLuint m_vbo = 0;

    GLint m_uMVP = -1;
    GLint m_uColor = -1;
    GLint m_uBgColor = -1;
    GLint m_uOpaqueBg = -1;
    GLint m_uTexture = -1;

    glm::ivec2 m_textureSize = { 0, 0 };
    glm::vec2 m_quadSize = { 0.0f, 0.0f };
    glm::vec2 m_contentSize = { 0.0f, 0.0f };

    bool m_valid = false;
};
} // namespace WallpaperEngine::Render::Objects
