#pragma once

#include <filesystem>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace WallpaperEngine::Render::Shaders {
class GLSLContext {
public:
    /**
     * Types of shaders
     */
    enum UnitType { UnitType_Vertex = 0, UnitType_Fragment = 1 };

    GLSLContext ();
    ~GLSLContext ();

    [[nodiscard]] std::pair<std::string, std::string> toGlsl (const std::string& vertex, const std::string& fragment);

    [[nodiscard]] static GLSLContext& get ();

private:
    static std::filesystem::path resolveCacheDirectory ();
    static std::string computeCacheKey (const std::string& vertex, const std::string& fragment);
    [[nodiscard]] bool tryLoadDiskCache (const std::string& key, std::pair<std::string, std::string>& out) const;
    void saveDiskCache (const std::string& key, const std::string& vertexGlsl, const std::string& fragmentGlsl) const;

    std::filesystem::path m_cacheDir;
    std::unordered_map<std::string, std::pair<std::string, std::string>> m_memoryCache;

    static std::unique_ptr<GLSLContext> sInstance;
};
} // namespace WallpaperEngine::Render::Shaders