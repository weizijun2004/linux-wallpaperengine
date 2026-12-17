#include "GLSLContext.h"
#include "WallpaperEngine/Logging/Log.h"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <unistd.h>

#include "SPIRV/GlslangToSpv.h"
#include "glslang/Include/ResourceLimits.h"
#include "glslang/Public/ShaderLang.h"
#include "spirv_glsl.hpp"

using namespace WallpaperEngine::Render::Shaders;

namespace {
constexpr uint32_t kShaderCacheMagic = 0x4C575343u; // "LWSC"
constexpr uint32_t kShaderCacheVersion = 1u;
constexpr uint32_t kMaxCachedShaderBytes = 4u * 1024u * 1024u;

struct ShaderCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t vertexLen;
    uint32_t fragmentLen;
};

uint64_t fnv1aUpdate (uint64_t hash, const void* data, size_t len, uint64_t prime) {
    const auto* bytes = static_cast<const uint8_t*> (data);
    for (size_t i = 0; i < len; ++i) {
	hash ^= static_cast<uint64_t> (bytes[i]);
	hash *= prime;
    }
    return hash;
}
} // namespace

TBuiltInResource BuiltInResource = { .maxLights = 32,
				     .maxClipPlanes = 6,
				     .maxTextureUnits = 32,
				     .maxTextureCoords = 32,
				     .maxVertexAttribs = 64,
				     .maxVertexUniformComponents = 4096,
				     .maxVaryingFloats = 128,
				     .maxVertexTextureImageUnits = 32,
				     .maxCombinedTextureImageUnits = 80,
				     .maxTextureImageUnits = 32,
				     .maxFragmentUniformComponents = 4096,
				     .maxDrawBuffers = 32,
				     .maxVertexUniformVectors = 1024,
				     .maxVaryingVectors = 32,
				     .maxFragmentUniformVectors = 1024,
				     .maxVertexOutputVectors = 32,
				     .maxFragmentInputVectors = 32,
				     .minProgramTexelOffset = -8,
				     .maxProgramTexelOffset = 7,
				     .maxClipDistances = 8,
				     .maxComputeWorkGroupCountX = 65535,
				     .maxComputeWorkGroupCountY = 65535,
				     .maxComputeWorkGroupCountZ = 65535,
				     .maxComputeWorkGroupSizeX = 1024,
				     .maxComputeWorkGroupSizeY = 1024,
				     .maxComputeWorkGroupSizeZ = 64,
				     .maxComputeUniformComponents = 1024,
				     .maxComputeTextureImageUnits = 16,
				     .maxComputeImageUniforms = 8,
				     .maxComputeAtomicCounters = 8,
				     .maxComputeAtomicCounterBuffers = 1,
				     .maxVaryingComponents = 128,
				     .maxVertexOutputComponents = 128,
				     .maxGeometryInputComponents = 64,
				     .maxGeometryOutputComponents = 128,
				     .maxFragmentInputComponents = 128,
				     .maxImageUnits = 8,
				     .maxCombinedImageUnitsAndFragmentOutputs = 8,
				     .maxCombinedShaderOutputResources = 8,
				     .maxImageSamples = 0,
				     .maxVertexImageUniforms = 0,
				     .maxTessControlImageUniforms = 0,
				     .maxTessEvaluationImageUniforms = 0,
				     .maxGeometryImageUniforms = 0,
				     .maxFragmentImageUniforms = 8,
				     .maxCombinedImageUniforms = 8,
				     .maxGeometryTextureImageUnits = 16,
				     .maxGeometryOutputVertices = 256,
				     .maxGeometryTotalOutputComponents = 1024,
				     .maxGeometryUniformComponents = 1024,
				     .maxGeometryVaryingComponents = 64,
				     .maxTessControlInputComponents = 128,
				     .maxTessControlOutputComponents = 128,
				     .maxTessControlTextureImageUnits = 16,
				     .maxTessControlUniformComponents = 1024,
				     .maxTessControlTotalOutputComponents = 4096,
				     .maxTessEvaluationInputComponents = 128,
				     .maxTessEvaluationOutputComponents = 128,
				     .maxTessEvaluationTextureImageUnits = 16,
				     .maxTessEvaluationUniformComponents = 1024,
				     .maxTessPatchComponents = 120,
				     .maxPatchVertices = 32,
				     .maxTessGenLevel = 64,
				     .maxViewports = 16,
				     .maxVertexAtomicCounters = 0,
				     .maxTessControlAtomicCounters = 0,
				     .maxTessEvaluationAtomicCounters = 0,
				     .maxGeometryAtomicCounters = 0,
				     .maxFragmentAtomicCounters = 8,
				     .maxCombinedAtomicCounters = 8,
				     .maxAtomicCounterBindings = 1,
				     .maxVertexAtomicCounterBuffers = 0,
				     .maxTessControlAtomicCounterBuffers = 0,
				     .maxTessEvaluationAtomicCounterBuffers = 0,
				     .maxGeometryAtomicCounterBuffers = 0,
				     .maxFragmentAtomicCounterBuffers = 1,
				     .maxCombinedAtomicCounterBuffers = 1,
				     .maxAtomicCounterBufferSize = 16384,
				     .maxTransformFeedbackBuffers = 4,
				     .maxTransformFeedbackInterleavedComponents = 64,
				     .maxCullDistances = 8,
				     .maxCombinedClipAndCullDistances = 8,
				     .maxSamples = 4,
				     .maxMeshOutputVerticesNV = 256,
				     .maxMeshOutputPrimitivesNV = 512,
				     .maxMeshWorkGroupSizeX_NV = 32,
				     .maxMeshWorkGroupSizeY_NV = 1,
				     .maxMeshWorkGroupSizeZ_NV = 1,
				     .maxTaskWorkGroupSizeX_NV = 32,
				     .maxTaskWorkGroupSizeY_NV = 1,
				     .maxTaskWorkGroupSizeZ_NV = 1,
				     .maxMeshViewCountNV = 4,
				     .limits = {
					 .nonInductiveForLoops = true,
					 .whileLoops = true,
					 .doWhileLoops = true,
					 .generalUniformIndexing = true,
					 .generalAttributeMatrixVectorIndexing = true,
					 .generalVaryingIndexing = true,
					 .generalSamplerIndexing = true,
					 .generalVariableIndexing = true,
					 .generalConstantMatrixVectorIndexing = true,
				     } };

GLSLContext::GLSLContext () : m_cacheDir (resolveCacheDirectory ()) {
    assert (this->sInstance == nullptr);

    glslang::InitializeProcess ();
}

GLSLContext::~GLSLContext () { glslang::FinalizeProcess (); }

GLSLContext& GLSLContext::get () {
    if (sInstance == nullptr) {
	sInstance = std::make_unique<GLSLContext> ();
    }

    return *sInstance;
}

std::filesystem::path GLSLContext::resolveCacheDirectory () {
    std::filesystem::path baseDir;
    if (const char* xdgCache = std::getenv ("XDG_CACHE_HOME"); xdgCache != nullptr && xdgCache[0] != '\0') {
	baseDir = xdgCache;
    } else if (const char* home = std::getenv ("HOME"); home != nullptr && home[0] != '\0') {
	baseDir = std::filesystem::path (home) / ".cache";
    } else {
	return {};
    }

    std::filesystem::path shaderDir = baseDir / "linux-wallpaperengine" / "shaders";
    std::error_code ec;
    std::filesystem::create_directories (shaderDir, ec);
    if (ec) {
	return {};
    }
    return shaderDir;
}

std::string GLSLContext::computeCacheKey (const std::string& vertex, const std::string& fragment) {
    // 128-bit dual-lane FNV-1a hash over cache format version + lengths + exact shader sources
    constexpr uint64_t kPrimeA = 1099511628211ULL;
    constexpr uint64_t kPrimeB = 1469598103934665603ULL;
    uint64_t h1 = 14695981039346656037ULL;
    uint64_t h2 = 0x9e3779b97f4a7c15ULL;

    const uint32_t ver = kShaderCacheVersion;
    const uint64_t vLen = vertex.size ();
    const uint64_t fLen = fragment.size ();
    const uint8_t sep = 0xFFu;

    h1 = fnv1aUpdate (h1, &ver, sizeof (ver), kPrimeA);
    h1 = fnv1aUpdate (h1, &vLen, sizeof (vLen), kPrimeA);
    h1 = fnv1aUpdate (h1, vertex.data (), vertex.size (), kPrimeA);
    h1 = fnv1aUpdate (h1, &sep, sizeof (sep), kPrimeA);
    h1 = fnv1aUpdate (h1, &fLen, sizeof (fLen), kPrimeA);
    h1 = fnv1aUpdate (h1, fragment.data (), fragment.size (), kPrimeA);

    h2 = fnv1aUpdate (h2, &fLen, sizeof (fLen), kPrimeB);
    h2 = fnv1aUpdate (h2, fragment.data (), fragment.size (), kPrimeB);
    h2 = fnv1aUpdate (h2, &sep, sizeof (sep), kPrimeB);
    h2 = fnv1aUpdate (h2, &vLen, sizeof (vLen), kPrimeB);
    h2 = fnv1aUpdate (h2, vertex.data (), vertex.size (), kPrimeB);
    h2 = fnv1aUpdate (h2, &ver, sizeof (ver), kPrimeB);

    std::ostringstream oss;
    oss << std::hex << std::setfill ('0') << std::setw (16) << h1 << std::setw (16) << h2;
    return oss.str ();
}

bool GLSLContext::tryLoadDiskCache (const std::string& key, std::pair<std::string, std::string>& out) const {
    if (this->m_cacheDir.empty ()) {
	return false;
    }

    const std::filesystem::path filePath = this->m_cacheDir / (key + ".glslcache");
    std::error_code ec;
    const auto fileSize = std::filesystem::file_size (filePath, ec);
    if (ec || fileSize < sizeof (ShaderCacheHeader)) {
	return false;
    }

    std::ifstream in (filePath, std::ios::binary);
    if (!in.is_open ()) {
	return false;
    }

    ShaderCacheHeader hdr {};
    in.read (reinterpret_cast<char*> (&hdr), sizeof (hdr));
    if (!in || hdr.magic != kShaderCacheMagic || hdr.version != kShaderCacheVersion
	|| hdr.vertexLen > kMaxCachedShaderBytes || hdr.fragmentLen > kMaxCachedShaderBytes) {
	return false;
    }

    const uint64_t expectedSize
	= sizeof (ShaderCacheHeader) + static_cast<uint64_t> (hdr.vertexLen) + static_cast<uint64_t> (hdr.fragmentLen);
    if (fileSize != expectedSize) {
	return false;
    }

    std::string vertexGlsl (hdr.vertexLen, '\0');
    std::string fragmentGlsl (hdr.fragmentLen, '\0');
    in.read (vertexGlsl.data (), static_cast<std::streamsize> (hdr.vertexLen));
    in.read (fragmentGlsl.data (), static_cast<std::streamsize> (hdr.fragmentLen));
    if (!in) {
	return false;
    }

    out = { std::move (vertexGlsl), std::move (fragmentGlsl) };
    return true;
}

void GLSLContext::saveDiskCache (
    const std::string& key, const std::string& vertexGlsl, const std::string& fragmentGlsl
) const {
    if (this->m_cacheDir.empty () || vertexGlsl.size () > kMaxCachedShaderBytes
	|| fragmentGlsl.size () > kMaxCachedShaderBytes) {
	return;
    }

    const std::filesystem::path finalPath = this->m_cacheDir / (key + ".glslcache");
    const std::filesystem::path tmpPath
	= this->m_cacheDir / (key + ".tmp." + std::to_string (static_cast<long long> (::getpid ())));

    const ShaderCacheHeader hdr {
	.magic = kShaderCacheMagic,
	.version = kShaderCacheVersion,
	.vertexLen = static_cast<uint32_t> (vertexGlsl.size ()),
	.fragmentLen = static_cast<uint32_t> (fragmentGlsl.size ()),
    };

    std::ofstream out (tmpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open ()) {
	return;
    }

    out.write (reinterpret_cast<const char*> (&hdr), sizeof (hdr));
    out.write (vertexGlsl.data (), static_cast<std::streamsize> (vertexGlsl.size ()));
    out.write (fragmentGlsl.data (), static_cast<std::streamsize> (fragmentGlsl.size ()));
    out.flush ();

    const bool ok = static_cast<bool> (out);
    out.close ();

    std::error_code ec;
    if (ok) {
	std::filesystem::rename (tmpPath, finalPath, ec);
    }
    if (!ok || ec) {
	std::filesystem::remove (tmpPath, ec);
    }
}

std::pair<std::string, std::string> GLSLContext::toGlsl (const std::string& vertex, const std::string& fragment) {
    const std::string cacheKey = computeCacheKey (vertex, fragment);

    if (const auto it = this->m_memoryCache.find (cacheKey); it != this->m_memoryCache.end ()) {
	return it->second;
    }

    std::pair<std::string, std::string> cached;
    if (this->tryLoadDiskCache (cacheKey, cached)) {
#if !NDEBUG
	cached.first += "#if 0\n" + vertex + "\n#endif";
	cached.second += "#if 0\n" + fragment + "\n#endif";
#endif
	this->m_memoryCache.emplace (cacheKey, cached);
	return cached;
    }

    glslang::TShader vertexShader (EShLangVertex);

    const char* vertexSource = vertex.c_str ();
    vertexShader.setStrings (&vertexSource, 1);
    vertexShader.setEntryPoint ("main");
    vertexShader.setEnvInput (glslang::EShSourceGlsl, EShLangVertex, glslang::EShClientOpenGL, 330);
    vertexShader.setEnvClient (glslang::EShClientOpenGL, glslang::EShTargetOpenGL_450);
    vertexShader.setEnvTarget (glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
    vertexShader.setAutoMapLocations (true);
    vertexShader.setAutoMapBindings (true);

    if (!vertexShader.parse (&BuiltInResource, 100, false, EShMsgDefault)) {
	sLog.error ("GLSL vertex unit parsing Failed: ", vertexShader.getInfoLog ());
	return { "", "" };
    }
    glslang::TShader fragmentShader (EShLangFragment);

    const char* fragmentSource = fragment.c_str ();
    fragmentShader.setStrings (&fragmentSource, 1);
    fragmentShader.setEntryPoint ("main");
    fragmentShader.setEnvInput (glslang::EShSourceGlsl, EShLangFragment, glslang::EShClientOpenGL, 330);
    fragmentShader.setEnvClient (glslang::EShClientOpenGL, glslang::EShTargetOpenGL_450);
    fragmentShader.setEnvTarget (glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
    fragmentShader.setAutoMapLocations (true);
    fragmentShader.setAutoMapBindings (true);

    if (!fragmentShader.parse (&BuiltInResource, 100, false, EShMsgDefault)) {
	sLog.error ("GLSL fragment unit parsing Failed: ", fragmentShader.getInfoLog ());
	return { "", "" };
    }
    glslang::TProgram program;
    program.addShader (&vertexShader);
    program.addShader (&fragmentShader);

    if (!program.link (EShMsgDefault)) {
	sLog.error ("Program Linking Failed: ", program.getInfoLog ());
	return { "", "" };
    }

    std::vector<uint32_t> spirv;
    glslang::GlslangToSpv (*program.getIntermediate (EShLangVertex), spirv);

    spirv_cross::CompilerGLSL vertexCompiler (spirv);
    spirv_cross::CompilerGLSL::Options options;
    options.version = 330;
    options.es = false;
    vertexCompiler.set_common_options (options);

    spirv.clear ();
    glslang::GlslangToSpv (*program.getIntermediate (EShLangFragment), spirv);

    spirv_cross::CompilerGLSL fragmentCompiler (spirv);
    options.version = 330;
    options.es = false;
    fragmentCompiler.set_common_options (options);

    std::string compiledVertex = vertexCompiler.compile ();
    std::string compiledFragment = fragmentCompiler.compile ();

    if (!compiledVertex.empty () && !compiledFragment.empty ()) {
	this->saveDiskCache (cacheKey, compiledVertex, compiledFragment);
    }

#if !NDEBUG
    compiledVertex += "#if 0\n" + vertex + "\n#endif";
    compiledFragment += "#if 0\n" + fragment + "\n#endif";
#endif

    std::pair<std::string, std::string> result { std::move (compiledVertex), std::move (compiledFragment) };
    if (!result.first.empty () && !result.second.empty ()) {
	this->m_memoryCache.emplace (cacheKey, result);
    }
    return result;
}

std::unique_ptr<GLSLContext> GLSLContext::sInstance = nullptr;