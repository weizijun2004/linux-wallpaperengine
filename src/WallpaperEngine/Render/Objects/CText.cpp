#include "CText.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <string_view>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Data/Model/Object.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Camera.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using namespace WallpaperEngine::Render::Objects;

namespace {
struct FontCatalog {
    std::string defaultSans;
    std::string cjkFallback;
};

std::string toLowerAscii (std::string_view s) {
    std::string out (s);
    std::transform (out.begin (), out.end (), out.begin (), [] (unsigned char c) {
	return static_cast<char> (std::tolower (c));
    });
    return out;
}

const FontCatalog& getFontCatalog () {
    static const FontCatalog catalog = [] () {
	FontCatalog result;
	static constexpr const char* kPrimaryCandidates[] = {
	    "/usr/share/fonts/truetype/DejaVuSans.ttf",
	    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
	    "/usr/share/fonts/TTF/DejaVuSans.ttf",
	    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
	    "/usr/share/fonts/truetype/NotoSans-Regular.ttf",
	    "/usr/share/fonts/truetype/LiberationSans-Regular.ttf",
	    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
	};
	static constexpr const char* kCjkCandidates[] = {
	    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
	    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
	    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
	    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
	    "/usr/share/fonts/truetype/wqy-zenhei.ttc",
	};

	std::error_code ec;
	for (const char* candidate : kPrimaryCandidates) {
	    if (std::filesystem::exists (candidate, ec)) {
		result.defaultSans = candidate;
		break;
	    }
	}
	for (const char* candidate : kCjkCandidates) {
	    if (std::filesystem::exists (candidate, ec)) {
		result.cjkFallback = candidate;
		break;
	    }
	}

	if (!result.defaultSans.empty () && !result.cjkFallback.empty ()) {
	    return result;
	}

	const std::filesystem::path fontsRoot ("/usr/share/fonts");
	if (!std::filesystem::exists (fontsRoot, ec)) {
	    return result;
	}

	const bool hasPresetPrimary = !result.defaultSans.empty ();
	const bool hasPresetCjk = !result.cjkFallback.empty ();
	int bestPrimaryScore = -1;
	int bestCjkScore = -1;

	for (std::filesystem::recursive_directory_iterator it (
		 fontsRoot, std::filesystem::directory_options::skip_permission_denied, ec
	     );
	     !ec && it != std::filesystem::recursive_directory_iterator (); it.increment (ec)) {
	    if (!it->is_regular_file (ec)) {
		continue;
	    }
	    const auto& path = it->path ();
	    const std::string ext = toLowerAscii (path.extension ().string ());
	    if (ext != ".ttf" && ext != ".otf" && ext != ".ttc") {
		continue;
	    }

	    const std::string lowerName = toLowerAscii (path.filename ().string ());

	    if (!hasPresetCjk) {
		int cjkScore = -1;
		if (lowerName.find ("notosanscjk") != std::string::npos
		    || lowerName.find ("sourcehansans") != std::string::npos) {
		    cjkScore = (lowerName.find ("regular") != std::string::npos) ? 100 : 80;
		} else if (lowerName.find ("wqy") != std::string::npos
			   || lowerName.find ("droidsansfallback") != std::string::npos) {
		    cjkScore = 70;
		} else if (lowerName.find ("cjk") != std::string::npos || lowerName.find ("han") != std::string::npos
			   || lowerName.find ("uming") != std::string::npos
			   || lowerName.find ("ukai") != std::string::npos) {
		    cjkScore = 50;
		} else if (lowerName == "dejavusans.ttf" || lowerName == "notosans-regular.ttf") {
		    cjkScore = 10;
		}
		if (cjkScore > bestCjkScore) {
		    bestCjkScore = cjkScore;
		    result.cjkFallback = path.string ();
		}
	    }

	    if (!hasPresetPrimary) {
		int primaryScore = -1;
		if (lowerName == "dejavusans.ttf") {
		    primaryScore = 100;
		} else if (lowerName == "notosans-regular.ttf") {
		    primaryScore = 95;
		} else if (lowerName == "liberationsans-regular.ttf") {
		    primaryScore = 90;
		} else if (lowerName.find ("sans") != std::string::npos
			   && lowerName.find ("regular") != std::string::npos
			   && lowerName.find ("mono") == std::string::npos) {
		    primaryScore = 60;
		} else if (lowerName.find ("sans") != std::string::npos) {
		    primaryScore = 40;
		} else {
		    primaryScore = 10;
		}
		if (primaryScore > bestPrimaryScore) {
		    bestPrimaryScore = primaryScore;
		    result.defaultSans = path.string ();
		}
	    }
	}

	return result;
    }();
    return catalog;
}

std::vector<uint32_t> decodeUtf8 (std::string_view text) {
    std::vector<uint32_t> codepoints;
    codepoints.reserve (text.size ());

    size_t i = 0;
    const size_t n = text.size ();
    while (i < n) {
	const auto b0 = static_cast<uint8_t> (text[i]);
	if (b0 < 0x80) {
	    codepoints.push_back (b0);
	    ++i;
	} else if ((b0 & 0xE0) == 0xC0) {
	    if (i + 1 < n) {
		const auto b1 = static_cast<uint8_t> (text[i + 1]);
		if ((b1 & 0xC0) == 0x80) {
		    const uint32_t cp = (static_cast<uint32_t> (b0 & 0x1F) << 6) | (b1 & 0x3F);
		    if (cp >= 0x80) {
			codepoints.push_back (cp);
			i += 2;
			continue;
		    }
		}
	    }
	    codepoints.push_back (0xFFFD);
	    ++i;
	} else if ((b0 & 0xF0) == 0xE0) {
	    if (i + 2 < n) {
		const auto b1 = static_cast<uint8_t> (text[i + 1]);
		const auto b2 = static_cast<uint8_t> (text[i + 2]);
		if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
		    const uint32_t cp
			= (static_cast<uint32_t> (b0 & 0x0F) << 12) | (static_cast<uint32_t> (b1 & 0x3F) << 6) | (b2 & 0x3F);
		    if (cp >= 0x800 && (cp < 0xD800 || cp > 0xDFFF)) {
			codepoints.push_back (cp);
			i += 3;
			continue;
		    }
		}
	    }
	    codepoints.push_back (0xFFFD);
	    ++i;
	} else if ((b0 & 0xF8) == 0xF0) {
	    if (i + 3 < n) {
		const auto b1 = static_cast<uint8_t> (text[i + 1]);
		const auto b2 = static_cast<uint8_t> (text[i + 2]);
		const auto b3 = static_cast<uint8_t> (text[i + 3]);
		if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
		    const uint32_t cp = (static_cast<uint32_t> (b0 & 0x07) << 18)
			| (static_cast<uint32_t> (b1 & 0x3F) << 12) | (static_cast<uint32_t> (b2 & 0x3F) << 6)
			| (b3 & 0x3F);
		    if (cp >= 0x10000 && cp <= 0x10FFFF) {
			codepoints.push_back (cp);
			i += 4;
			continue;
		    }
		}
	    }
	    codepoints.push_back (0xFFFD);
	    ++i;
	} else {
	    codepoints.push_back (0xFFFD);
	    ++i;
	}
    }

    return codepoints;
}

bool isCjkCodepoint (uint32_t cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F)
	|| (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x20000 && cp <= 0x2FA1F);
}

bool isSpaceCodepoint (uint32_t cp) { return cp == ' ' || cp == '\t'; }

glm::vec2 rotateVec2 (const glm::vec2& value, float angle) {
    const float cosAngle = std::cos (angle);
    const float sinAngle = std::sin (angle);
    return { value.x * cosAngle - value.y * sinAngle, value.x * sinAngle + value.y * cosAngle };
}

const char* kVertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
uniform mat4 uMVP;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = uMVP * vec4(aPos, 0.0, 1.0);
}
)glsl";

const char* kFragmentShader = R"glsl(
#version 330 core
in vec2 vUV;
uniform sampler2D uTexture;
uniform vec4 uColor;
uniform vec4 uBgColor;
uniform int uOpaqueBg;
out vec4 FragColor;
void main() {
    vec4 tex = texture(uTexture, vUV);
    float textCov = tex.r;
    vec4 fg = vec4(uColor.rgb, uColor.a * textCov);
    if (uOpaqueBg != 0) {
        float bgCov = tex.g;
        vec4 bg = vec4(uBgColor.rgb, uBgColor.a * bgCov);
        float outA = fg.a + bg.a * (1.0 - fg.a);
        vec3 outRGB = (outA > 0.0001) ? (fg.rgb * fg.a + bg.rgb * bg.a * (1.0 - fg.a)) / outA : vec3(0.0);
        FragColor = vec4(outRGB, outA);
    } else {
        FragColor = fg;
    }
}
)glsl";

GLuint compileShader (GLenum type, const char* source) {
    GLuint shader = glCreateShader (type);
    glShaderSource (shader, 1, &source, nullptr);
    glCompileShader (shader);

    GLint status = GL_FALSE;
    glGetShaderiv (shader, GL_COMPILE_STATUS, &status);
    if (status != GL_TRUE) {
	char log[1024];
	glGetShaderInfoLog (shader, sizeof (log), nullptr, log);
	sLog.error ("CText shader compile failed: ", log);
	glDeleteShader (shader);
	return 0;
    }
    return shader;
}
} // namespace

CText::CText (Wallpapers::CScene& scene, const Text& text) :
    CObject (scene, text), ScriptableObject (scene, text), m_text (text) {
    this->registerProperty ("color", *text.color->value);
    this->registerProperty ("alpha", *text.alpha->value);
    this->registerProperty ("origin", *text.origin->value);
    this->registerProperty ("scale", *text.scale->value);
    this->registerProperty ("angles", *text.angles->value);
    this->registerProperty ("visible", *text.visible->value);
    this->registerProperty ("pointSize", *text.pointSize->value);
    this->registerProperty ("pointsize", *text.pointSize->value);
    this->registerProperty ("text", *text.text->value);
    this->registerProperty ("maxwidth", *text.maxWidth->value);
}

CText::~CText () {
    if (m_vbo != 0) {
	glDeleteBuffers (1, &m_vbo);
    }
    if (m_vao != 0) {
	glDeleteVertexArrays (1, &m_vao);
    }
    if (m_program != 0) {
	glDeleteProgram (m_program);
    }
    if (m_texture != 0) {
	glDeleteTextures (1, &m_texture);
    }
    if (m_fallbackFace != nullptr) {
	FT_Done_Face (m_fallbackFace);
	m_fallbackFace = nullptr;
    }
    if (m_ftFace != nullptr) {
	FT_Done_Face (m_ftFace);
	m_ftFace = nullptr;
    }
    if (m_ftLibrary != nullptr) {
	FT_Done_FreeType (m_ftLibrary);
	m_ftLibrary = nullptr;
    }
}

void CText::setup () {
    const bool scripted = m_text.text->value->getScriptSource ().has_value ();
    const auto& text = m_text.text->value->getString ();

    if (text.empty () && !scripted && m_text.text->property == nullptr && !m_text.opaqueBackground) {
	return;
    }

    if (!initFreeType ()) {
	return;
    }

    const bool hasPrimary = loadEmbeddedFont () || loadSystemFont ();
    const bool hasFallback = loadFallbackFont ();
    if (!hasPrimary) {
	if (hasFallback) {
	    m_ftFace = m_fallbackFace;
	    m_fallbackFace = nullptr;
	} else {
	    return;
	}
    }

    m_lastPixelSize = computeEffectivePixelSize ();
    m_lastMaxWidth = m_text.maxWidth->value->getFloat ();
    applyPixelSize (m_lastPixelSize);

    buildShader ();
    rebuildTextureFrom (text);

    m_valid = m_texture != 0 && m_program != 0 && m_vao != 0;
}

bool CText::initFreeType () {
    if (FT_Init_FreeType (&m_ftLibrary) == 0) {
	return true;
    }
    sLog.error ("CText: FT_Init_FreeType failed for object ", m_text.name);
    return false;
}

bool CText::loadEmbeddedFont () {
    if (m_text.font.empty () || m_text.font.rfind ("systemfont_", 0) == 0) {
	return false;
    }

    try {
	auto stream = getAssetLocator ().read (m_text.font);
	stream->seekg (0, std::ios::end);
	const auto size = stream->tellg ();
	stream->seekg (0, std::ios::beg);
	m_fontData.resize (static_cast<size_t> (size));
	stream->read (reinterpret_cast<char*> (m_fontData.data ()), size);

	if (FT_New_Memory_Face (
		m_ftLibrary, m_fontData.data (), static_cast<FT_Long> (m_fontData.size ()), 0, &m_ftFace
	    )
	    == 0) {
	    return true;
	}

	sLog.error ("CText: FT_New_Memory_Face failed for '", m_text.font, "', falling back to system font");
    } catch (const std::exception& e) {
	sLog.error ("CText: cannot read font '", m_text.font, "': ", e.what (), ", falling back to system font");
    }

    m_fontData.clear ();
    return false;
}

bool CText::loadSystemFont () {
    const std::string& fontPath = getFontCatalog ().defaultSans;
    if (fontPath.empty ()) {
	sLog.error ("CText: no usable system font found");
	return false;
    }
    if (FT_New_Face (m_ftLibrary, fontPath.c_str (), 0, &m_ftFace) != 0) {
	sLog.error ("CText: FT_New_Face failed for ", fontPath);
	return false;
    }
    return true;
}

bool CText::loadFallbackFont () {
    const std::string& fallbackPath = getFontCatalog ().cjkFallback;
    if (fallbackPath.empty ()) {
	return false;
    }
    if (FT_New_Face (m_ftLibrary, fallbackPath.c_str (), 0, &m_fallbackFace) != 0) {
	m_fallbackFace = nullptr;
	return false;
    }
    return true;
}

void CText::applyPixelSize (unsigned int pixelSize) {
    if (m_ftFace != nullptr) {
	FT_Set_Pixel_Sizes (m_ftFace, 0, static_cast<FT_UInt> (pixelSize));
    }
    if (m_fallbackFace != nullptr) {
	FT_Set_Pixel_Sizes (m_fallbackFace, 0, static_cast<FT_UInt> (pixelSize));
    }
}

FT_Face CText::selectFaceForCodepoint (uint32_t codepoint) const {
    if (m_ftFace != nullptr && FT_Get_Char_Index (m_ftFace, static_cast<FT_ULong> (codepoint)) != 0) {
	return m_ftFace;
    }
    if (m_fallbackFace != nullptr && FT_Get_Char_Index (m_fallbackFace, static_cast<FT_ULong> (codepoint)) != 0) {
	return m_fallbackFace;
    }
    return m_ftFace != nullptr ? m_ftFace : m_fallbackFace;
}

float CText::computeScaleCompensate () const {
    return 1.0f;
}

unsigned int CText::computeEffectivePixelSize () const {
    // Wallpaper Engine evaluates text pointSize at 300 DPI (300/72 = 4.1667 px/pt),
    // matching the editor-recorded bounding boxes across scene.json text layers.
    static constexpr float kWallpaperEngineDpiScale = 300.0f / 72.0f;
    const float pts = std::max (0.1f, m_text.pointSize->value->getFloat ());
    const float px = pts * kWallpaperEngineDpiScale;
    return std::clamp<unsigned int> (static_cast<unsigned int> (std::round (px)), 1u, 512u);
}

CText::ResolvedTransform CText::localTransform (const Object& object) {
    glm::vec3 origin = object.origin->value->getVec3 ();
    glm::vec3 scale = glm::vec3 (1.0f);
    float angle = 0.0f;

    if (object.is<Image> ()) {
	const auto* image = object.as<Image> ();
	scale = image->scale->value->getVec3 ();
	angle = image->angles->value->getVec3 ().z;
    } else if (object.is<Text> ()) {
	const auto* text = object.as<Text> ();
	scale = text->scale->value->getVec3 ();
	angle = text->angles->value->getVec3 ().z;
    } else {
	scale = object.groupScale->value->getVec3 ();
	angle = object.groupAngles->value->getVec3 ().z;
    }

    return { origin, scale, angle };
}

CText::ResolvedTransform CText::resolveTransform (const Object& object) const {
    constexpr int kMaxParentDepth = 32;

    const Object* chain[kMaxParentDepth + 1];
    int count = 0;
    const Object* current = &object;
    chain[count++] = current;

    while (current->parent.has_value ()) {
	if (count > kMaxParentDepth) {
	    sLog.error ("CText: parent transform chain is too deep; possible cycle at object id=", current->id);
	    break;
	}
	const auto* parentObject = this->getScene ().getObject (current->parent.value ());
	if (parentObject == nullptr) {
	    break;
	}
	current = &parentObject->getObject ();
	chain[count++] = current;
    }

    ResolvedTransform resolved = localTransform (*chain[count - 1]);
    for (int i = count - 2; i >= 0; --i) {
	ResolvedTransform local = localTransform (*chain[i]);
	const glm::vec2 offset
	    = rotateVec2 ({ local.origin.x * resolved.scale.x, local.origin.y * resolved.scale.y }, resolved.angle);
	local.origin.x = resolved.origin.x + offset.x;
	local.origin.y = resolved.origin.y + offset.y;
	local.origin.z = resolved.origin.z + local.origin.z * resolved.scale.z;
	resolved = { local.origin, local.scale * resolved.scale, local.angle + resolved.angle };
    }

    return resolved;
}

glm::vec2 CText::computeAnchorOffset () const {
    // Align using glyph content bounds (excluding transparent effect padding) and
    // horizontalalign/verticalalign. Wallpaper Engine's `anchor` field controls
    // screen-edge pinning rather than text pivot alignment.
    const float hx = m_contentSize.x * 0.5f;
    const float hy = m_contentSize.y * 0.5f;

    const std::string halign = toLowerAscii (m_text.alignment);
    const std::string valign = toLowerAscii (m_text.verticalalign);

    float offsetX = 0.0f;
    float offsetY = 0.0f;

    if (halign == "left") {
	offsetX = hx;
    } else if (halign == "right") {
	offsetX = -hx;
    }

    // Scene FBO Y-down convention: negative Y is screen top, positive Y is screen bottom.
    // valign=="top" pins the text top edge to origin.y (+hy); valign=="bottom" pins bottom (-hy).
    if (valign == "top") {
	offsetY = hy;
    } else if (valign == "bottom") {
	offsetY = -hy;
    }

    return { offsetX, offsetY };
}

void CText::rebuildTextureFrom (const std::string& text) {
    const float compensate = computeScaleCompensate ();
    const float maxWidthRaw = m_text.maxWidth->value->getFloat ();
    const int maxWidthPx
	= (m_text.limitWidth && maxWidthRaw > 0.0f) ? std::max (1, static_cast<int> (std::round (maxWidthRaw * compensate))) : 0;
    const int padX = std::max (0, static_cast<int> (std::round (m_text.padding.x * compensate)));
    const int padY = std::max (0, static_cast<int> (std::round (m_text.padding.y * compensate)));

    auto measureCharAdvance = [this] (uint32_t cp) -> int {
	FT_Face face = selectFaceForCodepoint (cp);
	if (face == nullptr || FT_Load_Char (face, static_cast<FT_ULong> (cp), FT_LOAD_DEFAULT) != 0) {
	    return 0;
	}
	return static_cast<int> (face->glyph->advance.x >> 6);
    };

    auto measureLineAdvance = [&measureCharAdvance] (const std::vector<uint32_t>& line) -> int {
	int w = 0;
	for (uint32_t cp : line) {
	    w += measureCharAdvance (cp);
	}
	return w;
    };

    // 1. Decode UTF-8 and split on explicit newlines
    const std::vector<uint32_t> codepoints = decodeUtf8 (text);
    std::vector<std::vector<uint32_t>> rawLines;
    rawLines.emplace_back ();
    for (uint32_t cp : codepoints) {
	if (cp == '\r') {
	    continue;
	}
	if (cp == '\n') {
	    rawLines.emplace_back ();
	} else {
	    rawLines.back ().push_back (cp);
	}
    }

    // 2. Wrap lines when limitWidth && maxWidthPx > 0
    std::vector<std::vector<uint32_t>> lines;
    if (maxWidthPx > 0) {
	for (const auto& rawLine : rawLines) {
	    if (rawLine.empty ()) {
		lines.emplace_back ();
		continue;
	    }

	    // Tokenize into spaces, single CJK chars, and non-space/non-CJK words
	    struct Token {
		std::vector<uint32_t> cps;
		int width = 0;
		bool isSpace = false;
	    };
	    std::vector<Token> tokens;
	    size_t idx = 0;
	    while (idx < rawLine.size ()) {
		const uint32_t cp = rawLine[idx];
		if (isSpaceCodepoint (cp)) {
		    Token tok;
		    tok.isSpace = true;
		    while (idx < rawLine.size () && isSpaceCodepoint (rawLine[idx])) {
			tok.cps.push_back (rawLine[idx]);
			tok.width += measureCharAdvance (rawLine[idx]);
			++idx;
		    }
		    tokens.push_back (std::move (tok));
		} else if (isCjkCodepoint (cp)) {
		    Token tok;
		    tok.cps.push_back (cp);
		    tok.width = measureCharAdvance (cp);
		    tokens.push_back (std::move (tok));
		    ++idx;
		} else {
		    Token tok;
		    while (idx < rawLine.size () && !isSpaceCodepoint (rawLine[idx]) && !isCjkCodepoint (rawLine[idx])) {
			tok.cps.push_back (rawLine[idx]);
			tok.width += measureCharAdvance (rawLine[idx]);
			++idx;
		    }
		    tokens.push_back (std::move (tok));
		}
	    }

	    std::vector<uint32_t> curLine;
	    int curWidth = 0;
	    auto flushLine = [&] () {
		while (!curLine.empty () && isSpaceCodepoint (curLine.back ())) {
		    curLine.pop_back ();
		}
		lines.push_back (std::move (curLine));
		curLine.clear ();
		curWidth = 0;
	    };

	    for (const auto& tok : tokens) {
		if (curLine.empty () && tok.isSpace) {
		    // Keep leading whitespace on explicit lines, skip whitespace immediately after wrap
		    if (lines.empty () || lines.back ().empty ()) {
			curLine.insert (curLine.end (), tok.cps.begin (), tok.cps.end ());
			curWidth += tok.width;
		    }
		    continue;
		}

		if (curWidth + tok.width <= maxWidthPx) {
		    curLine.insert (curLine.end (), tok.cps.begin (), tok.cps.end ());
		    curWidth += tok.width;
		    continue;
		}

		if (!curLine.empty ()) {
		    flushLine ();
		    if (tok.isSpace) {
			continue;
		    }
		}

		if (tok.width <= maxWidthPx) {
		    curLine.insert (curLine.end (), tok.cps.begin (), tok.cps.end ());
		    curWidth += tok.width;
		} else {
		    // Long token exceeds maxWidthPx: break character-by-character
		    for (uint32_t cp : tok.cps) {
			const int cw = measureCharAdvance (cp);
			if (!curLine.empty () && curWidth + cw > maxWidthPx) {
			    flushLine ();
			}
			curLine.push_back (cp);
			curWidth += cw;
		    }
		}
	    }
	    lines.push_back (std::move (curLine));
	}
    } else {
	lines = std::move (rawLines);
    }

    // 3. Enforce maxRows and optional ellipsis
    if (m_text.limitRows && m_text.maxRows > 0 && lines.size () > static_cast<size_t> (m_text.maxRows)) {
	lines.resize (static_cast<size_t> (m_text.maxRows));
	if (m_text.limitUseEllipsis && !lines.empty ()) {
	    auto& last = lines.back ();
	    const std::vector<uint32_t> ellipsis = { '.', '.', '.' };
	    if (maxWidthPx > 0) {
		const int ellipsisWidth = measureLineAdvance (ellipsis);
		while (!last.empty () && measureLineAdvance (last) + ellipsisWidth > maxWidthPx) {
		    last.pop_back ();
		}
	    }
	    last.insert (last.end (), ellipsis.begin (), ellipsis.end ());
	}
    }

    // 4. Measure per-line dimensions and global ascent/descent
    const int faceHeight = m_ftFace ? static_cast<int> (m_ftFace->size->metrics.height >> 6) : 0;
    const int faceAscent = m_ftFace ? static_cast<int> (m_ftFace->size->metrics.ascender >> 6) : 0;
    const int faceDescent = m_ftFace ? static_cast<int> (-(m_ftFace->size->metrics.descender >> 6)) : 0;

    int globalAscent = std::max (faceAscent, static_cast<int> (m_lastPixelSize));
    int globalDescent = std::max (0, faceDescent);

    std::vector<int> lineWidths (lines.size (), 0);
    int maxLineWidth = 0;

    for (size_t li = 0; li < lines.size (); ++li) {
	int penX = 0;
	int maxRight = 0;
	for (uint32_t cp : lines[li]) {
	    FT_Face face = selectFaceForCodepoint (cp);
	    if (face == nullptr || FT_Load_Char (face, static_cast<FT_ULong> (cp), FT_LOAD_RENDER) != 0) {
		continue;
	    }
	    FT_GlyphSlot slot = face->glyph;
	    const int right = penX + slot->bitmap_left + static_cast<int> (slot->bitmap.width);
	    penX += static_cast<int> (slot->advance.x >> 6);
	    maxRight = std::max ({ maxRight, penX, right });
	    globalAscent = std::max (globalAscent, slot->bitmap_top);
	    globalDescent = std::max (globalDescent, static_cast<int> (slot->bitmap.rows) - slot->bitmap_top);
	}
	lineWidths[li] = maxRight;
	maxLineWidth = std::max (maxLineWidth, maxRight);
    }

    const int stepY = std::max ({ 1, faceHeight, globalAscent + globalDescent });
    const int contentWidth = std::max (1, maxLineWidth);
    const int contentHeight = lines.empty ()
	? 1
	: std::max (1, globalAscent + globalDescent + static_cast<int> (lines.size () - 1) * stepY);

    const int width = std::max (1, contentWidth + 2 * padX);
    const int height = std::max (1, contentHeight + 2 * padY);

    // RGBA bitmap: R = text coverage, G = background mask, B = 0, A = 255
    std::vector<uint8_t> pixels (static_cast<size_t> (width) * height * 4, 0);
    const uint8_t bgMask = m_text.opaqueBackground ? 255 : 0;
    for (size_t idx = 0; idx < pixels.size (); idx += 4) {
	pixels[idx + 1] = bgMask;
	pixels[idx + 3] = 255;
    }

    const std::string halign = toLowerAscii (m_text.alignment);
    for (size_t li = 0; li < lines.size (); ++li) {
	int penX = padX;
	if (halign == "right") {
	    penX = width - padX - lineWidths[li];
	} else if (halign != "left") {
	    penX = padX + (contentWidth - lineWidths[li]) / 2;
	}
	const int baselineY = padY + globalAscent + static_cast<int> (li) * stepY;

	for (uint32_t cp : lines[li]) {
	    FT_Face face = selectFaceForCodepoint (cp);
	    if (face == nullptr || FT_Load_Char (face, static_cast<FT_ULong> (cp), FT_LOAD_RENDER) != 0) {
		continue;
	    }
	    FT_GlyphSlot slot = face->glyph;
	    const auto& bmp = slot->bitmap;
	    const int originX = penX + slot->bitmap_left;
	    const int originY = baselineY - slot->bitmap_top;
	    const int pitch = bmp.pitch;

	    for (unsigned int row = 0; row < bmp.rows; ++row) {
		const int dstY = originY + static_cast<int> (row);
		if (dstY < 0 || dstY >= height) {
		    continue;
		}
		const uint8_t* srcRow = (pitch >= 0) ? (bmp.buffer + row * pitch)
						     : (bmp.buffer + (bmp.rows - 1 - row) * (-pitch));
		for (unsigned int col = 0; col < bmp.width; ++col) {
		    const int dstX = originX + static_cast<int> (col);
		    if (dstX < 0 || dstX >= width) {
			continue;
		    }

		    uint8_t cov = 0;
		    if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY) {
			cov = srcRow[col];
		    } else if (bmp.pixel_mode == FT_PIXEL_MODE_MONO) {
			cov = ((srcRow[col >> 3] >> (7 - (col & 7))) & 1) ? 255 : 0;
		    } else if (bmp.pixel_mode == FT_PIXEL_MODE_BGRA) {
			cov = srcRow[col * 4 + 3];
		    }

		    const size_t dstIdx = (static_cast<size_t> (dstY) * width + dstX) * 4;
		    pixels[dstIdx] = std::max (pixels[dstIdx], cov);
		}
	    }

	    penX += static_cast<int> (slot->advance.x >> 6);
	}
    }

    const bool firstUpload = (m_texture == 0);
    if (firstUpload) {
	glGenTextures (1, &m_texture);
    }
    glBindTexture (GL_TEXTURE_2D, m_texture);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data ());
    if (firstUpload) {
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    m_textureSize = { width, height };
    m_quadSize = { static_cast<float> (width), static_cast<float> (height) };
    m_contentSize = { static_cast<float> (contentWidth), static_cast<float> (contentHeight) };
    m_lastRenderedText = text;

    uploadQuadVertices ();
}

void CText::buildShader () {
    GLuint vs = compileShader (GL_VERTEX_SHADER, kVertexShader);
    GLuint fs = compileShader (GL_FRAGMENT_SHADER, kFragmentShader);
    if (vs == 0 || fs == 0) {
	if (vs) {
	    glDeleteShader (vs);
	}
	if (fs) {
	    glDeleteShader (fs);
	}
	return;
    }

    m_program = glCreateProgram ();
    glAttachShader (m_program, vs);
    glAttachShader (m_program, fs);
    glLinkProgram (m_program);
    glDeleteShader (vs);
    glDeleteShader (fs);

    GLint status = GL_FALSE;
    glGetProgramiv (m_program, GL_LINK_STATUS, &status);
    if (status != GL_TRUE) {
	char log[1024];
	glGetProgramInfoLog (m_program, sizeof (log), nullptr, log);
	sLog.error ("CText program link failed: ", log);
	glDeleteProgram (m_program);
	m_program = 0;
	return;
    }

    m_uMVP = glGetUniformLocation (m_program, "uMVP");
    m_uColor = glGetUniformLocation (m_program, "uColor");
    m_uBgColor = glGetUniformLocation (m_program, "uBgColor");
    m_uOpaqueBg = glGetUniformLocation (m_program, "uOpaqueBg");
    m_uTexture = glGetUniformLocation (m_program, "uTexture");
}

void CText::uploadQuadVertices () {
    // Quad centered at local (0, 0), sized in bitmap pixels.
    // In the scene FBO, negative GL y maps to screen top and positive GL y maps
    // to screen bottom (on both vflip=true via presentation and vflip=false via
    // CWallpaper's inverted V-UV + X11 glReadPixels), so UV.v=0 (FT bitmap top)
    // stays at y=-hy (screen top) and UV.v=1 stays at y=+hy (screen bottom).
    const float hx = m_quadSize.x * 0.5f;
    const float hy = m_quadSize.y * 0.5f;
    const float verts[] = {
	// pos        // uv
	-hx, -hy, 0.0f, 0.0f, hx, -hy, 1.0f, 0.0f, hx,  hy, 1.0f, 1.0f,
	-hx, -hy, 0.0f, 0.0f, hx, hy,  1.0f, 1.0f, -hx, hy, 0.0f, 1.0f,
    };

    const bool firstUpload = (m_vao == 0);
    if (firstUpload) {
	glGenVertexArrays (1, &m_vao);
	glGenBuffers (1, &m_vbo);
    }
    glBindVertexArray (m_vao);
    glBindBuffer (GL_ARRAY_BUFFER, m_vbo);
    glBufferData (GL_ARRAY_BUFFER, sizeof (verts), verts, GL_DYNAMIC_DRAW);
    if (firstUpload) {
	glEnableVertexAttribArray (0);
	glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof (float), reinterpret_cast<void*> (0));
	glEnableVertexAttribArray (1);
	glVertexAttribPointer (
	    1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof (float), reinterpret_cast<void*> (2 * sizeof (float))
	);
    }
    glBindVertexArray (0);
}

void CText::render () {
    if (!m_valid) {
	return;
    }
    if (!m_text.visible->value->getBool ()) {
	return;
    }

#if !NDEBUG
    std::string str = "Text " + this->getObject ().name + " (" + std::to_string (this->getObject ().id) + ")";
    glPushDebugGroup (GL_DEBUG_SOURCE_APPLICATION, 0, -1, str.c_str ());
#endif /* DEBUG */

    const std::string& renderedText = m_text.text->value->getString ();
    const unsigned int pixelSize = computeEffectivePixelSize ();
    const float maxWidth = m_text.maxWidth->value->getFloat ();

    if (pixelSize != m_lastPixelSize) {
	m_lastPixelSize = pixelSize;
	m_lastMaxWidth = maxWidth;
	applyPixelSize (m_lastPixelSize);
	rebuildTextureFrom (renderedText);
    } else if (renderedText != m_lastRenderedText || maxWidth != m_lastMaxWidth) {
	m_lastMaxWidth = maxWidth;
	rebuildTextureFrom (renderedText);
    }

    if (!renderedText.empty () || m_text.opaqueBackground) {
	const glm::vec4 color = m_text.color->value->getVec4 ();
	const glm::vec4 bgColor = m_text.backgroundColor->value->getVec4 ();
	const float alpha = m_text.alpha->value->getFloat ();
	const ResolvedTransform resolved = this->resolveTransform (m_text);

	const bool isOrtho = getScene ().getCamera ().isOrthogonal ();
	const glm::vec2 anchorOffset = computeAnchorOffset ();

	glm::mat4 model (1.0f);
	if (isOrtho) {
	    // Match CImage's scene FBO coordinate convention (WE Y-up -> FBO Y-down)
	    const float scene_w = getScene ().getCamera ().getWidth ();
	    const float scene_h = getScene ().getCamera ().getHeight ();
	    const glm::vec3 gl_origin = {
		resolved.origin.x - scene_w * 0.5f,
		scene_h * 0.5f - resolved.origin.y,
		resolved.origin.z,
	    };
	    model = glm::translate (model, gl_origin);
	    if (resolved.angle != 0.0f) {
		model = glm::rotate (model, -resolved.angle, glm::vec3 (0.0f, 0.0f, 1.0f));
	    }
	    model = glm::scale (model, resolved.scale);
	} else {
	    // 3D perspective world coordinates are Y-up; negate local Y so quad UV.v=0
	    // (glyph top, at local -hy) maps to +Y (screen top after camera Y-flip).
	    model = glm::translate (model, resolved.origin);
	    if (resolved.angle != 0.0f) {
		model = glm::rotate (model, resolved.angle, glm::vec3 (0.0f, 0.0f, 1.0f));
	    }
	    model = glm::scale (model, glm::vec3 (resolved.scale.x, -resolved.scale.y, resolved.scale.z));
	}
	model = glm::translate (model, glm::vec3 (anchorOffset.x, anchorOffset.y, 0.0f));

	const glm::mat4 mvp = getScene ().getCamera ().getProjection () * getScene ().getCamera ().getLookAt () * model;

	glColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_CULL_FACE);
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glUseProgram (m_program);
	glUniformMatrix4fv (m_uMVP, 1, GL_FALSE, glm::value_ptr (mvp));
	glUniform4f (m_uColor, color.r, color.g, color.b, color.a * alpha);
	glUniform4f (m_uBgColor, bgColor.r, bgColor.g, bgColor.b, bgColor.a * alpha);
	glUniform1i (m_uOpaqueBg, m_text.opaqueBackground ? 1 : 0);

	glActiveTexture (GL_TEXTURE0);
	glBindTexture (GL_TEXTURE_2D, m_texture);
	glUniform1i (m_uTexture, 0);

	glBindVertexArray (m_vao);
	glDrawArrays (GL_TRIANGLES, 0, 6);
	glBindVertexArray (0);
    }

#if !NDEBUG
    glPopDebugGroup ();
#endif /* DEBUG */
}
