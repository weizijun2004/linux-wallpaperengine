#include <cctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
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

int base64Val (unsigned char c) {
    if (c >= 'A' && c <= 'Z') {
	return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
	return 26 + (c - 'a');
    }
    if (c >= '0' && c <= '9') {
	return 52 + (c - '0');
    }
    if (c == '+' || c == '-') {
	return 62;
    }
    if (c == '/' || c == '_') {
	return 63;
    }
    return -1;
}

std::optional<std::string> decodeBase64DataUri (const std::string_view rawUrl) {
    if (!rawUrl.starts_with ("data:")) {
	return std::nullopt;
    }
    const size_t comma = rawUrl.find (',');
    if (comma == std::string_view::npos) {
	return std::nullopt;
    }
    const std::string_view header = rawUrl.substr (0, comma);
    if (header.find (";base64") == std::string_view::npos) {
	return std::nullopt;
    }
    const std::string_view payload = rawUrl.substr (comma + 1);
    std::string decoded;
    decoded.reserve ((payload.size () * 3) / 4);

    int val = 0;
    int valb = -8;
    for (unsigned char c : payload) {
	if (c == '=') {
	    break;
	}
	const int d = base64Val (c);
	if (d < 0) {
	    continue;
	}
	val = (val << 6) + d;
	valb += 6;
	if (valb >= 0) {
	    decoded.push_back (static_cast<char> ((val >> valb) & 0xFF));
	    valb -= 8;
	}
    }

    if (decoded.empty ()) {
	return std::nullopt;
    }
    return decoded;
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
    if (rawUrl.starts_with ("data:")) {
	auto decoded = decodeBase64DataUri (rawUrl);
	if (!decoded.has_value ()) {
	    throw std::filesystem::filesystem_error ("Invalid data: URL for media cover", rawUrl, std::error_code ());
	}
	return std::make_shared<std::istringstream> (std::move (*decoded), std::ios::binary);
    }

    if (!rawUrl.starts_with ("file://")) {
	throw std::filesystem::filesystem_error (
	    "Only file:// and data: URLs are supported for media covers", rawUrl, std::error_code ()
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

    const auto& urlOpt = source.getMediaInfo ().url;
    if (!urlOpt.has_value ()) {
	return false;
    }

    if (urlOpt->starts_with ("data:")) {
	return urlOpt->find (";base64,") != std::string::npos;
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
