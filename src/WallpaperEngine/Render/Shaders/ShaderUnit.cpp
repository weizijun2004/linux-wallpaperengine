#include "ShaderUnit.h"

#include "WallpaperEngine/Logging/Log.h"
#include <exception>
#include <regex>
#include <stack>
#include <string>
#include <string_view>
#include <utility>

#include "GLSLContext.h"
#include "WallpaperEngine/Assets/AssetLoadException.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariable.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariableFloat.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariableInteger.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariableVector2.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariableVector3.h"
#include "WallpaperEngine/Render/Shaders/Variables/ShaderVariableVector4.h"

#include "WallpaperEngine/Data/Builders/VectorBuilder.h"
#include "WallpaperEngine/FileSystem/Container.h"

#define SHADER_HEADER(filename)                                                                                        \
    "#version 330\n"                                                                                                   \
    "// ======================================================\n"                                                      \
    "// Processed shader "                                                                                             \
	+ filename                                                                                                     \
	+ "\n"                                                                                                         \
	  "// ======================================================\n"                                                \
	  "precision highp float;\n"                                                                                   \
	  "#define mul(x, y) ((y) * (x))\n"                                                                            \
	  "#define max(x, y) max (y, x)\n"                                                                             \
	  "#define lerp mix\n"                                                                                         \
	  "#define frac fract\n"                                                                                       \
	  "#define CAST2(x) (vec2(x))\n"                                                                               \
	  "#define CAST3(x) (vec3(x))\n"                                                                               \
	  "#define CAST4(x) (vec4(x))\n"                                                                               \
	  "#define CAST3X3(x) (mat3(x))\n"                                                                             \
	  "#define float2 vec2\n"                                                                                      \
	  "#define float3 vec3\n"                                                                                      \
	  "#define float4 vec4\n"                                                                                      \
	  "#define int2 ivec2\n"                                                                                       \
	  "#define int3 ivec3\n"                                                                                       \
	  "#define int4 ivec4\n"                                                                                       \
	  "#define saturate(x) (clamp(x, 0.0, 1.0))\n"                                                                 \
	  "#define texSample2D texture\n"                                                                              \
	  "#define texSample2DLod textureLod\n"                                                                        \
	  "#define log10(x) (log2(x) * 0.301029995663981)\n"                                                           \
	  "#define atan2 atan\n"                                                                                       \
	  "#define fmod(x, y) ((x)-(y)*trunc((x)/(y)))\n"                                                              \
	  "#define ddx dFdx\n"                                                                                         \
	  "#define ddy(x) dFdy(-(x))\n"                                                                                \
	  "#define GLSL 1\n\n";
#define FRAGMENT_SHADER_DEFINES                                                                                        \
    "out vec4 out_FragColor;\n"                                                                                        \
    "#define varying in\n"
#define VERTEX_SHADER_DEFINES                                                                                          \
    "#define attribute in\n"                                                                                           \
    "#define varying out\n"
#define DEFINE_COMBO(name, value) "#define " + name + " " + std::to_string (value) + "\n";

using namespace WallpaperEngine::Render;
using namespace WallpaperEngine::Data::Builders;
using namespace WallpaperEngine::Render::Shaders;

namespace {
void updateBlockCommentState (const std::string& line, bool& inBlockComment) {
    for (size_t i = 0; i < line.size (); ++i) {
	if (!inBlockComment && line[i] == '/' && i + 1 < line.size () && line[i + 1] == '/') {
	    break;
	}
	if (!inBlockComment && line[i] == '/' && i + 1 < line.size () && line[i + 1] == '*') {
	    inBlockComment = true;
	    ++i;
	} else if (inBlockComment && line[i] == '*' && i + 1 < line.size () && line[i + 1] == '/') {
	    inBlockComment = false;
	    ++i;
	}
    }
}

bool parseIncludeDirective (const std::string& line, std::string& outFilename) {
    size_t pos = 0;
    while (pos < line.size () && (line[pos] == ' ' || line[pos] == '\t')) {
	++pos;
    }

    if (line.compare (pos, 8, "#include") != 0) {
	return false;
    }

    pos += 8;
    if (pos < line.size () && line[pos] != ' ' && line[pos] != '\t' && line[pos] != '"') {
	return false;
    }

    const size_t quoteStart = line.find ('"', pos);
    if (quoteStart == std::string::npos) {
	return false;
    }

    const size_t quoteEnd = line.find ('"', quoteStart + 1);
    if (quoteEnd == std::string::npos || quoteEnd <= quoteStart + 1) {
	return false;
    }

    outFilename = line.substr (quoteStart + 1, quoteEnd - quoteStart - 1);
    return true;
}

int preprocessorDepthDelta (const std::string& line) {
    size_t pos = 0;
    while (pos < line.size () && (line[pos] == ' ' || line[pos] == '\t')) {
	++pos;
    }

    if (line.compare (pos, 3, "#if") == 0) {
	const size_t after = pos + 3;
	if (after == line.size () || line[after] == ' ' || line[after] == '\t' || line[after] == '('
	    || line.compare (pos, 6, "#ifdef") == 0 || line.compare (pos, 7, "#ifndef") == 0) {
	    return 1;
	}
    } else if (line.compare (pos, 6, "#endif") == 0) {
	const size_t after = pos + 6;
	if (after == line.size () || line[after] == ' ' || line[after] == '\t' || line[after] == '\r'
	    || line[after] == '/') {
	    return -1;
	}
    }

    return 0;
}

std::string loadAndExpandInclude (
    const WallpaperEngine::Assets::AssetLocator& assetLocator, const std::string& filename, const int depth = 0
) {
    if (depth > 16) {
	return "// include depth limit reached for " + filename + "\n";
    }

    std::string rawContent;
    try {
	rawContent = assetLocator.includeShader (filename);
    } catch (WallpaperEngine::Assets::AssetLoadException&) {
	return "// tried including file " + filename + " but was not found\n";
    }

    std::string result;
    result += "// begin of include from file ";
    result += filename;
    result += "\n";

    size_t lineStart = 0;
    bool inBlockComment = false;
    while (lineStart < rawContent.size ()) {
	const size_t nl = rawContent.find ('\n', lineStart);
	const size_t lineEnd = (nl == std::string::npos) ? rawContent.size () : nl;
	const std::string line = rawContent.substr (lineStart, lineEnd - lineStart);
	const bool hadNewline = (nl != std::string::npos);

	std::string nestedFilename;
	if (!inBlockComment && parseIncludeDirective (line, nestedFilename)) {
	    result += loadAndExpandInclude (assetLocator, nestedFilename, depth + 1);
	} else {
	    result += line;
	    if (hadNewline) {
		result += '\n';
	    }
	}

	updateBlockCommentState (line, inBlockComment);
	lineStart = hadNewline ? (lineEnd + 1) : rawContent.size ();
    }

    if (!result.empty () && result.back () != '\n') {
	result += '\n';
    }
    result += "// end of included from file ";
    result += filename;
    result += "\n";
    return result;
}
} // namespace

ShaderUnit::ShaderUnit (
    const GLSLContext::UnitType type, std::string file, std::string content, const AssetLocator& assetLocator,
    const ShaderConstantMap& constants, const TextureMap& passTextures, const TextureMap& overrideTextures,
    const ComboMap& combos, const ComboMap& overrideCombos
) :
    m_type (type), m_file (std::move (file)), m_content (std::move (content)), m_combos (combos),
    m_overrideCombos (overrideCombos), m_constants (constants), m_passTextures (passTextures),
    m_overrideTextures (overrideTextures), m_link (nullptr), m_assetLocator (assetLocator) {
    // pre-process the shader so the units are clear
    this->preprocess ();
}

void ShaderUnit::preprocess () {
    this->m_preprocessed = this->m_content;
    this->m_includes = "";

    this->preprocessIncludes ();
    this->preprocessRequires ();
    this->preprocessVariables ();

    // replace gl_FragColor with the equivalent
    const std::string from = "gl_FragColor";
    const std::string to = "out_FragColor";

    size_t start_pos = 0;
    while ((start_pos = this->m_preprocessed.find (from, start_pos)) != std::string::npos) {
	this->m_preprocessed.replace (start_pos, from.length (), to);
	start_pos += to.length (); // Handles case where 'to' is a substring of 'from'
    }
}

void ShaderUnit::preprocessVariables () {
    size_t start = 0, end = 0;
    while ((end = this->m_preprocessed.find ('\n', start)) != std::string::npos) {
	// Extract a line from the string
	std::string line = this->m_preprocessed.substr (start, end - start);
	const size_t combo = line.find ("// [COMBO] ");
	const size_t uniform = line.find ("uniform ");
	const size_t comment = line.find ("// ");
	const size_t semicolon = line.find (';');

	if (combo != std::string::npos) {
	    this->parseComboConfiguration (line.substr (combo + strlen ("// [COMBO] ")), 0);
	} else if (
	    uniform != std::string::npos && comment != std::string::npos && semicolon != std::string::npos &&
	    // this check ensures that the comment is after the semicolon (so it's not a commented-out line)
	    // this needs further refining as it's not taking into account block comments
	    semicolon < comment
	) {
	    // uniforms with comments should never have a value assigned, use this fact to detect the required parts
	    const size_t last_space = line.find_last_of (' ', semicolon);

	    if (last_space != std::string::npos) {
		const size_t previous_space = line.find_last_of (' ', last_space - 1);

		if (previous_space != std::string::npos) {
		    // extract type and name
		    std::string type = line.substr (previous_space + 1, last_space - previous_space - 1);
		    std::string name = line.substr (last_space + 1, semicolon - last_space - 1);
		    std::string json = line.substr (comment + 2);

		    this->parseParameterConfiguration (type, name, json);
		}
	    }
	}

	// Move to the next line
	start = end + 1;
    }
}

void ShaderUnit::preprocessIncludes () {
    // Phase 1: Collect top-level #include directives into m_includes (preserving upstream placement before main),
    // while keeping #include directives nested inside #if/#ifdef/#ifndef blocks in place for Phase 3 so their
    // preprocessor guards and preceding #defines (e.g. SOFTBLEND_DEPTH_SAMPLER) remain intact.
    std::string phase1Output;
    phase1Output.reserve (this->m_preprocessed.size ());
    bool hasConditionalIncludes = false;
    int ifDepth = 0;
    bool inBlockComment = false;

    size_t lineStart = 0;
    while (lineStart < this->m_preprocessed.size ()) {
	const size_t nl = this->m_preprocessed.find ('\n', lineStart);
	const size_t lineEnd = (nl == std::string::npos) ? this->m_preprocessed.size () : nl;
	const std::string line = this->m_preprocessed.substr (lineStart, lineEnd - lineStart);
	const bool hadNewline = (nl != std::string::npos);

	if (!inBlockComment) {
	    const int delta = preprocessorDepthDelta (line);
	    if (delta > 0) {
		++ifDepth;
	    } else if (delta < 0 && ifDepth > 0) {
		--ifDepth;
	    }

	    std::string filename;
	    if (parseIncludeDirective (line, filename)) {
		if (ifDepth == 0) {
		    this->m_includes += loadAndExpandInclude (this->m_assetLocator, filename);
		    phase1Output += "//";
		    phase1Output += line;
		    if (hadNewline) {
			phase1Output += '\n';
		    }
		} else {
		    hasConditionalIncludes = true;
		    phase1Output += line;
		    if (hadNewline) {
			phase1Output += '\n';
		    }
		}
	    } else {
		phase1Output += line;
		if (hadNewline) {
		    phase1Output += '\n';
		}
	    }
	} else {
	    phase1Output += line;
	    if (hadNewline) {
		phase1Output += '\n';
	    }
	}

	updateBlockCommentState (line, inBlockComment);
	lineStart = hadNewline ? (lineEnd + 1) : this->m_preprocessed.size ();
    }

    this->m_preprocessed = std::move (phase1Output);

    // Phase 2: Place collected top-level includes before the main function
    if (!this->m_includes.empty ()) {
	size_t start = 0, end = 0;
	bool includesAdded = false;

	while ((start = this->m_preprocessed.find (" main", end)) != std::string::npos) {
	    char value = this->m_preprocessed.at (start + 5);

	    end = start + 5;

	    if (value != ' ' && value != '(') {
		continue;
	    }

	    // main located, search for uniforms and find the latest one available
	    size_t lastAttribute = this->m_preprocessed.rfind ("attribute", start);
	    size_t lastVarying = this->m_preprocessed.rfind ("varying", start);
	    size_t lastUniform = this->m_preprocessed.rfind ("uniform", start);
	    size_t latest = lastAttribute;

	    if (latest == std::string::npos) {
		latest = lastVarying;
	    } else if (latest < lastVarying && lastVarying != std::string::npos) {
		latest = lastVarying;
	    }

	    if (latest == std::string::npos) {
		latest = lastUniform;
	    } else if (latest < lastUniform && lastUniform != std::string::npos) {
		latest = lastUniform;
	    }

	    if (latest < start) {
		// find the end of the current line
		latest = this->m_preprocessed.find ('\n', latest);
	    } else {
		// find the end of the previous line
		latest = this->m_preprocessed.rfind ('\n', start);
	    }

	    // update the function start to point to the end of the previous line
	    // as this will be used to determine the position of the includes
	    start = this->m_preprocessed.rfind ('\n', start);

	    // keeps track of the start and end of ifdefs to look for the right
	    // place to put the includes in
	    std::stack<size_t> ifdefStack;

	    // for this we'll use regex
	    const std::regex ifdef (R"((#if|#endif))");
	    std::smatch match;
	    size_t current = 0;

	    while (
		std::regex_search (this->m_preprocessed.cbegin () + current, this->m_preprocessed.cend (), match, ifdef)) {
		current += match.position ();

		// if it's opening an #ifdef keep track of the start of the block
		if (this->m_preprocessed.substr (current, 3) == "#if") {
		    ifdefStack.push (current++);
		    continue;
		}

		current++;

		if (ifdefStack.empty ()) {
		    continue;
		}

		size_t stackStart = ifdefStack.top ();
		ifdefStack.pop ();

		if (latest > stackStart && latest <= current) {
		    // The insertion point is inside a conditional block.
		    // Move to BEFORE the #if so includes are available to all branches
		    // (e.g. genericropeparticle.vert has #if GS_ENABLED wrapping two main() functions).
		    size_t beforeIfdef = this->m_preprocessed.rfind ('\n', stackStart);
		    latest = (beforeIfdef != std::string::npos) ? beforeIfdef : 0;
		}
	    }

	    latest = std::min (latest, start);

	    // finally insert it there
	    this->m_preprocessed.insert (latest + 1, this->m_includes + '\n');
	    includesAdded = true;
	    break;
	}

	if (!includesAdded) {
	    sLog.exception ("Could not find where to place includes for shader unit ", this->m_file);
	}
    }

    // Phase 3: Expand conditional #include directives in-place inside their #if blocks
    if (hasConditionalIncludes) {
	std::string phase3Output;
	phase3Output.reserve (this->m_preprocessed.size ());
	inBlockComment = false;
	lineStart = 0;

	while (lineStart < this->m_preprocessed.size ()) {
	    const size_t nl = this->m_preprocessed.find ('\n', lineStart);
	    const size_t lineEnd = (nl == std::string::npos) ? this->m_preprocessed.size () : nl;
	    const std::string line = this->m_preprocessed.substr (lineStart, lineEnd - lineStart);
	    const bool hadNewline = (nl != std::string::npos);

	    std::string filename;
	    if (!inBlockComment && parseIncludeDirective (line, filename)) {
		phase3Output += loadAndExpandInclude (this->m_assetLocator, filename);
	    } else {
		phase3Output += line;
		if (hadNewline) {
		    phase3Output += '\n';
		}
	    }

	    updateBlockCommentState (line, inBlockComment);
	    lineStart = hadNewline ? (lineEnd + 1) : this->m_preprocessed.size ();
	}

	this->m_preprocessed = std::move (phase3Output);
    }
}

void ShaderUnit::preprocessRequires () {
    size_t start = 0, end = 0;

    while ((start = this->m_preprocessed.find ("#require", end)) != std::string::npos) {
	const size_t lineEnd = this->m_preprocessed.find_first_of ('\n', start);

	const size_t nameStart = start + std::string ("#require ").length ();

	if (nameStart >= lineEnd) {
	    sLog.error ("Malformed #require directive (no module name) in shader ", this->m_file);
	    end = lineEnd;
	    continue;
	}

	std::string moduleName = this->m_preprocessed.substr (nameStart, lineEnd - nameStart);

	while (!moduleName.empty () && (moduleName.back () == ' ' || moduleName.back () == '\r')) {
	    moduleName.pop_back ();
	}

	if (moduleName.empty ()) {
	    sLog.error ("Malformed #require directive (empty module name) in shader ", this->m_file);
	    end = lineEnd;
	    continue;
	}

	sLog.out ("Resolving require module: ", moduleName, " in shader ", this->m_file);

	std::string moduleCode = this->resolveRequireModule (moduleName);

	// comment out the #require directive
	this->m_preprocessed = this->m_preprocessed.replace (start, 2, "//");

	if (!moduleCode.empty ()) {
	    // insert the generated code directly into m_preprocessed at the #require location
	    // (m_includes was already consumed by preprocessIncludes, so appending there would be lost)
	    this->m_preprocessed.insert (start, moduleCode);
	    end = start + moduleCode.length ();
	} else {
	    end = lineEnd;
	}
    }
}

std::string ShaderUnit::resolveRequireModule (const std::string& moduleName) const {
    if (moduleName == "LightingV1") {
	return this->generateLightingV1 ();
    }

    sLog.error ("Unknown #require module: ", moduleName, " in shader ", this->m_file);
    return "";
}

std::string ShaderUnit::generateLightingV1 () const {
    // PerformLighting_V1 is dynamically generated by Wallpaper Engine based on the scene's
    // light sources. Since linux-wallpaperengine does not yet support light objects, we
    // generate a stub that returns no dynamic light contribution.
    return "// begin of generated module LightingV1\n"
	   "vec3 PerformLighting_V1(vec3 worldPos, vec3 albedo, vec3 normal, vec3 viewDir,\n"
	   "    vec3 specularTint, vec3 baseReflectance, float roughness, float metallic)\n"
	   "{\n"
	   "    return vec3(0.0);\n"
	   "}\n"
	   "// end of generated module LightingV1\n";
}

std::string ShaderUnit::applyLinkedVaryingCompatibility (std::string source) const {
    if (this->m_type != GLSLContext::UnitType_Vertex || this->m_link == nullptr) {
	return source;
    }

    std::regex fragmentVec4Varying (R"(\bvarying\s+vec4\s+([A-Za-z_][A-Za-z0-9_]*)\s*;)");
    std::smatch varyingMatch;
    std::string linked = this->m_link->m_preprocessed;
    size_t linkedOffset = 0;

    while (std::regex_search (linked.cbegin () + linkedOffset, linked.cend (), varyingMatch, fragmentVec4Varying)) {
	const std::string name = varyingMatch[1].str ();
	linkedOffset += varyingMatch.position () + varyingMatch.length ();

	const std::regex vertexVec2Decl ("\\bvarying\\s+vec2\\s+" + name + "\\s*;");
	if (!std::regex_search (source, vertexVec2Decl)) {
	    continue;
	}

	source = std::regex_replace (source, vertexVec2Decl, "varying vec4 " + name + ";");

	const std::regex assignment ("(^|\\n)([ \\t]*)" + name + "\\s*=\\s*([^;\\n]+);");
	std::smatch assignmentMatch;
	size_t offset = 0;
	while (std::regex_search (source.cbegin () + offset, source.cend (), assignmentMatch, assignment)) {
	    const std::string prefix = assignmentMatch[1].str ();
	    const std::string indent = assignmentMatch[2].str ();
	    const std::string expression = assignmentMatch[3].str ();
	    const std::string replacement = prefix + indent + name + " = vec4(" + expression + ", 0.0, 1.0);";
	    const size_t position = offset + assignmentMatch.position ();
	    source.replace (position, assignmentMatch.length (), replacement);
	    offset = position + replacement.length ();
	}
    }

    return source;
}

std::string ShaderUnit::applyFragmentTexCoordCompatibility (std::string source) const {
    if (this->m_type != GLSLContext::UnitType_Fragment) {
	return source;
    }

    const std::regex texCoordBeforeCast2 (R"(\bv_TexCoord\b(\s*[-+*/]\s*CAST2\s*\())");
    const std::regex cast2BeforeTexCoord (R"((CAST2\s*\([^)]+\)\s*[-+*/]\s*)\bv_TexCoord\b)");

    const std::regex wideTexCoordDecl (R"(\bvarying\s+vec[34]\s+v_TexCoord\s*;)");
    if (!std::regex_search (source, wideTexCoordDecl)
	|| (!std::regex_search (source, texCoordBeforeCast2) && !std::regex_search (source, cast2BeforeTexCoord))) {
	return source;
    }

    const std::string original = source;
    source = std::regex_replace (source, texCoordBeforeCast2, "v_TexCoord.xy$1");
    source = std::regex_replace (source, cast2BeforeTexCoord, "$1v_TexCoord.xy");

    if (source != original) {
	sLog.out ("Applied fragment TexCoord vec2 compatibility in ", this->m_file);
    }

    return source;
}

void ShaderUnit::parseComboConfiguration (const std::string& content, const int defaultValue) {
    // TODO: SUPPORT REQUIRES SO WE PROPERLY FOLLOW THE REQUIRED CHAIN
    JSON data;
    try {
	data = JSON::parse (content);
    } catch (const std::exception& e) {
	sLog.error ("Cannot parse combo metadata in shader ", this->m_file, ": ", e.what ());
	return;
    }
    const auto combo = data.require<std::string> ("combo", "cannot parse combo information");
    // ignore type as it seems to be used only on the editor
    // const auto type = data.find ("type");
    const auto defvalue = data.find ("default");

    // check the combos
    const auto entry = this->m_combos.find (combo);
    const auto entryOverride = this->m_overrideCombos.find (combo);

    // add the combo to the found list
    this->m_usedCombos.emplace (combo, true);

    // if the combo was not found in the predefined values this means that the default value in the JSON data can be
    // used so only define the ones that are not already defined
    if (entry == this->m_combos.end () && entryOverride == this->m_overrideCombos.end ()) {
	// if no combo is defined just load the default settings
	if (defvalue == data.end ()) {
	    // TODO: PROPERLY SUPPORT EMPTY COMBOS
	    this->m_discoveredCombos.emplace (combo, defaultValue);
	} else if (defvalue->is_number_float ()) {
	    sLog.exception ("float combos are not supported in shader ", this->m_file, ". ", combo);
	} else if (defvalue->is_number_integer ()) {
	    this->m_discoveredCombos.emplace (combo, defvalue->get<int> ());
	} else if (defvalue->is_string ()) {
	    sLog.exception ("string combos are not supported in shader ", this->m_file, ". ", combo);
	} else {
	    sLog.exception ("cannot parse combo information ", combo, ". unknown type for ", defvalue->dump ());
	}
    }
}

void ShaderUnit::parseParameterConfiguration (
    const std::string& type, const std::string& name, const std::string& content
) {
    JSON data;
    try {
	data = JSON::parse (content);
    } catch (const std::exception& e) {
	sLog.error ("Cannot parse parameter metadata for ", name, " in shader ", this->m_file, ": ", e.what ());
	return;
    }
    const auto material = data.optional ("material");
    const auto defvalue = data.optional ("default");
    // auto range = data.find ("range");
    const auto combo = data.find ("combo");

    // this is not a real parameter
    auto constant = this->m_constants.end ();

    if (material.has_value ()) {
	constant = this->m_constants.find (*material);
    }

    if (constant == this->m_constants.end () && !defvalue.has_value ()) {
	if (type != "sampler2D" && type != "sampler2DComparison") {
	    sLog.exception ("Cannot parse parameter data for ", name, " in shader ", this->m_file);
	}
    }

    Variables::ShaderVariable* parameter = nullptr;

    if (type == "vec4") {
	parameter = new Variables::ShaderVariableVector4 (
	    defvalue.has_value ()
		? static_cast<const WallpaperEngine::Data::JSON::JsonExtensions&> (*defvalue).get<glm::vec4> ()
		: glm::vec4 (0.0f)
	);
    } else if (type == "vec3") {
	parameter = new Variables::ShaderVariableVector3 (
	    defvalue.has_value ()
		? static_cast<const WallpaperEngine::Data::JSON::JsonExtensions&> (*defvalue).get<glm::vec3> ()
		: glm::vec3 (0.0f)
	);
    } else if (type == "vec2") {
	parameter = new Variables::ShaderVariableVector2 (
	    defvalue.has_value ()
		? static_cast<const WallpaperEngine::Data::JSON::JsonExtensions&> (*defvalue).get<glm::vec2> ()
		: glm::vec2 (0.0f)
	);
    } else if (type == "float") {
	float val = 0.0f;
	if (defvalue.has_value ()) {
	    if (defvalue->is_string ()) {
		val = std::stof (defvalue->get<std::string> ());
	    } else {
		val = defvalue->get<float> ();
	    }
	}
	parameter = new Variables::ShaderVariableFloat (val);
    } else if (type == "int") {
	int val = 0;
	if (defvalue.has_value ()) {
	    if (defvalue->is_string ()) {
		val = std::stoi (defvalue->get<std::string> ());
	    } else {
		val = defvalue->get<int> ();
	    }
	}
	parameter = new Variables::ShaderVariableInteger (val);
    } else if (type == "sampler2D" || type == "sampler2DComparison") {
	// samplers can have special requirements, check what sampler we're working with and create definitions
	// if needed
	const auto textureName = data.find ("default");
	constexpr std::string_view prefix = "g_Texture";
	if (!name.starts_with (prefix) || name.size () <= prefix.size ()) {
	    sLog.error ("Unexpected sampler name ", name, " in shader ", this->m_file);
	    return;
	}

	int index = -1;
	try {
	    index = std::stoi (name.substr (prefix.size ()));
	} catch (const std::exception&) {
	    sLog.error ("Cannot parse sampler index from ", name, " in shader ", this->m_file);
	    return;
	}

	if (index < 0) {
	    return;
	}

	const auto requireany = data.find ("requireany");
	const auto require = data.find ("require");

	if (combo != data.end ()) {
	    // if the texture exists (and is not null), add to the combo
	    const auto textureSlotUsed
		= this->m_passTextures.contains (index) || this->m_overrideTextures.contains (index);
	    bool isRequired = false;
	    int comboValue = 1;

	    auto tryParseExpected = [] (const JSON& val, int& out) -> bool {
		if (val.is_number_integer ()) {
		    out = val.get<int> ();
		    return true;
		}
		if (val.is_boolean ()) {
		    out = val.get<bool> () ? 1 : 0;
		    return true;
		}
		if (val.is_string ()) {
		    try {
			out = std::stoi (val.get<std::string> ());
			return true;
		    } catch (const std::exception&) {
			return false;
		    }
		}
		return false;
	    };

	    auto comboMatches = [this] (const std::string& macro, const int expected) -> bool {
		if (const auto ovIt = this->m_overrideCombos.find (macro); ovIt != this->m_overrideCombos.end ()) {
		    return ovIt->second == expected;
		}
		if (const auto it = this->m_combos.find (macro); it != this->m_combos.end ()) {
		    return it->second == expected;
		}
		return false;
	    };

	    if (textureSlotUsed) {
		// the texture exists, so the combo must be set
		isRequired = true;
	    } else if (require != data.end () && require->is_object () && !require->empty ()) {
		// this is required based on certain combo conditions
		if (requireany != data.end () && requireany->is_boolean () && requireany->get<bool> ()) {
		    // any matching macro makes this option required
		    isRequired = false;
		    for (const auto& item : require->items ()) {
			int expected = 0;
			if (tryParseExpected (item.value (), expected) && comboMatches (item.key (), expected)) {
			    isRequired = true;
			    break;
			}
		    }
		} else {
		    // all macros must match for this option to be required
		    isRequired = true;
		    for (const auto& item : require->items ()) {
			int expected = 0;
			if (!tryParseExpected (item.value (), expected) || !comboMatches (item.key (), expected)) {
			    isRequired = false;
			    break;
			}
		    }
		}
	    }

	    if (isRequired && !textureSlotUsed) {
		if (!defvalue.has_value ()) {
		    isRequired = false;
		} else {
		    // there's already a combo providing this value, so it doesn't need to be added
		    if (this->m_combos.contains (*combo) || this->m_overrideCombos.contains (*combo)) {
			isRequired = false;
		    } else if (defvalue->is_string ()) {
			comboValue = std::stoi (defvalue->get<std::string> ());
		    } else if (defvalue->is_number ()) {
			comboValue = *defvalue;
		    } else {
			sLog.exception (
			    "Cannot determine default value for combo ", combo->get<std::string> (),
			    " because it's not specified by the shader and is not given a default value: ", this->m_file
			);
		    }
		}
	    }

	    if (isRequired) {
		// add the new combo to the list
		this->m_discoveredCombos.emplace (*combo, comboValue);
		// textures linked to combos need to be tracked too
		this->m_usedCombos.emplace (*combo, true);
	    }
	}

	if (textureName != data.end () && textureName->is_string ()) {
	    this->m_defaultTextures.emplace (index, *textureName);
	}

	// samplers are not saved, we can ignore them for now
	return;
    } else {
	sLog.error ("Unknown parameter type: ", type, " for ", name, " in shader ", this->m_file);
	return;
    }

    if (material.has_value () && parameter != nullptr) {
	parameter->setIdentifierName (*material);
	parameter->setName (name);

	this->m_parameters.push_back (parameter);
    } else {
	delete parameter;
    }
}

ShaderUnit::~ShaderUnit () {
    for (auto* parameter : this->m_parameters) {
	delete parameter;
    }
    this->m_parameters.clear ();
}

const ComboMap& ShaderUnit::getCombos () const { return this->m_combos; }

const ComboMap& ShaderUnit::getDiscoveredCombos () const { return this->m_discoveredCombos; }

void ShaderUnit::linkToUnit (const ShaderUnit* unit) { this->m_link = unit; }

const ShaderUnit* ShaderUnit::getLinkedUnit () const { return this->m_link; }

const std::string& ShaderUnit::compile () {
    if (!this->m_final.empty ()) {
	return this->m_final;
    }

    this->m_final = SHADER_HEADER (this->m_file);

    if (this->m_type == GLSLContext::UnitType_Fragment) {
	this->m_final += FRAGMENT_SHADER_DEFINES;
    } else {
	this->m_final += VERTEX_SHADER_DEFINES;
    }

    std::map<std::string, bool> addedCombos;

    for (const auto& [name, value] : this->m_overrideCombos) {
	std::string uppercase;
	std::ranges::transform (name, std::back_inserter (uppercase), ::toupper);

	if (!addedCombos.contains (uppercase)) {
	    this->m_final += DEFINE_COMBO (uppercase, value);
	    addedCombos.emplace (uppercase, true);
	}
    }

    // now add all the combos to the source
    for (const auto& [name, value] : this->m_combos) {
	std::string uppercase;
	std::ranges::transform (name, std::back_inserter (uppercase), ::toupper);

	if (!addedCombos.contains (uppercase)) {
	    this->m_final += DEFINE_COMBO (uppercase, value);
	    addedCombos.emplace (uppercase, true);
	}
    }

    for (const auto& [name, value] : this->m_discoveredCombos) {
	std::string uppercase;
	std::ranges::transform (name, std::back_inserter (uppercase), ::toupper);

	if (!addedCombos.contains (uppercase)) {
	    this->m_final += DEFINE_COMBO (uppercase, value);
	    addedCombos.emplace (uppercase, true);
	}
    }

    if (this->m_link != nullptr) {
	for (const auto& [name, value] : this->m_link->getCombos ()) {
	    std::string uppercase;
	    std::ranges::transform (name, std::back_inserter (uppercase), ::toupper);

	    if (!addedCombos.contains (uppercase)) {
		this->m_final += DEFINE_COMBO (uppercase, value);
		addedCombos.emplace (uppercase, true);
	    }
	}

	for (const auto& [name, value] : this->m_link->getDiscoveredCombos ()) {
	    std::string uppercase;
	    std::ranges::transform (name, std::back_inserter (uppercase), ::toupper);

	    if (!addedCombos.contains (uppercase)) {
		this->m_final += DEFINE_COMBO (uppercase, value);
		addedCombos.emplace (uppercase, true);
	    }
	}
    }

    // this should be the rest of the shader
    this->m_final
	+= this->applyFragmentTexCoordCompatibility (this->applyLinkedVaryingCompatibility (this->m_preprocessed));

    // the pass itself handles shader compilation, the unit doesn't have enough information for this step
    return this->m_final;
}

const std::vector<Variables::ShaderVariable*>& ShaderUnit::getParameters () const { return this->m_parameters; }
const TextureMap& ShaderUnit::getTextures () const { return this->m_defaultTextures; }
