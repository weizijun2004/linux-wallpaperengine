#include <cctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "MediaCover.h"

#include "WallpaperEngine/Assets/AssetLoadException.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Media/MediaSource.h"

using namespace WallpaperEngine::FileSystem;
using namespace WallpaperEngine::FileSystem::Adapters;

namespace {
int hexDigit (const char c) {
    if (c >= '0' && c <= '9') {
	return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
	return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
	return 10 + (c - 'A');
    }
    return -1;
}

std::string percentDecode (const std::string_view input) {
    std::string out;
    out.reserve (input.size ());

    for (size_t i = 0; i < input.size (); ++i) {
	if (input[i] == '%' && i + 2 < input.size ()) {
	    const int hi = hexDigit (input[i + 1]);
	    const int lo = hexDigit (input[i + 2]);
	    if (hi >= 0 && lo >= 0) {
		out.push_back (static_cast<char> ((hi << 4) | lo));
		i += 2;
		continue;
	    }
	}
	out.push_back (input[i]);
    }

    return out;
}

std::optional<std::filesystem::path> resolveMediaFile (const WallpaperEngine::Media::MediaSource& source) {
    const auto& urlOpt = source.getMediaInfo ().url;
    if (!urlOpt.has_value ()) {
	return std::nullopt;
    }

    const std::string& rawUrl = *urlOpt;
    if (!rawUrl.starts_with ("file://")) {
	return std::nullopt;
    }

    const std::string decoded = percentDecode (std::string_view (rawUrl).substr (7));
    return std::filesystem::absolute (decoded);
}
} // namespace

ReadStreamSharedPtr MediaCoverAdapter::open (const std::filesystem::path& path) const {
    if (path != "$mediaThumbnail") {
	throw std::filesystem::filesystem_error (
	    "MediaCoverAdapter only supports $mediaThumbnail", path, std::error_code ()
	);
    }

    if (!source.getMediaInfo ().url.has_value ()) {
	throw std::filesystem::filesystem_error ("Media source does not have a valid URL", path, std::error_code ());
    }

    const std::string& rawUrl = *source.getMediaInfo ().url;
    if (!rawUrl.starts_with ("file://")) {
	throw std::filesystem::filesystem_error (
	    "Only file:// URLs are supported for media covers", rawUrl, std::error_code ()
	);
    }

    const std::filesystem::path file = *resolveMediaFile (source);

    std::error_code ec;
    if (!std::filesystem::exists (file, ec)) {
	throw std::filesystem::filesystem_error ("Media file does not exist", file, ec);
    }

    if (!std::filesystem::is_regular_file (file, ec)) {
	throw std::filesystem::filesystem_error ("Media file is not a regular file", file, ec);
    }

    return std::make_shared<std::ifstream> (file, std::ios::binary);
}

bool MediaCoverAdapter::exists (const std::filesystem::path& path) const {
    if (!path.empty () && path != "$mediaThumbnail") {
	return false;
    }

    const auto fileOpt = resolveMediaFile (source);
    if (!fileOpt.has_value ()) {
	return false;
    }

    std::error_code ec;
    return std::filesystem::exists (*fileOpt, ec) && std::filesystem::is_regular_file (*fileOpt, ec);
}

std::filesystem::path MediaCoverAdapter::physicalPath (const std::filesystem::path& path) const {
    sLog.exception ("MediaCoverAdapter does not support realpath");
}

bool MediaCoverFactory::handlesMountpoint (const std::filesystem::path& path) const {
    return path == "$mediaThumbnail";
}

AdapterSharedPtr MediaCoverFactory::create (const std::filesystem::path& path) const {
    if (path != "$mediaThumbnail") {
	sLog.exception ("MediaCoveradapter only supports $mediaThumbnail");
    }

    return std::make_unique<MediaCoverAdapter> (source);
}
