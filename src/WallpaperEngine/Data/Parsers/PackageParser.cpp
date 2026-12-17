#include "PackageParser.h"

#include "WallpaperEngine/Data/Utils/BinaryReader.h"
#include "WallpaperEngine/Logging/Log.h"

#include "WallpaperEngine/Data/Assets/Package.h"

#include <fstream>
#include <limits>
#include <memory>

using namespace WallpaperEngine::Data::Parsers;
using namespace WallpaperEngine::Data::Assets;
using namespace WallpaperEngine::Data::Utils;

namespace {
constexpr uint32_t kMaxPackageFileEntries = 1000000u;
}

PackageUniquePtr PackageParser::parse (ReadStreamSharedPtr stream) {
    auto reader = std::make_unique<BinaryReader> (std::move (stream));

    if (const std::string header = reader->nextSizedString (); header.starts_with ("PKGV") == false) {
	sLog.exception ("Expected header to start with PKGV, got ", header);
    }

    auto result = std::make_unique<Package> (Package {
	.file = std::move (reader),
    });

    result->files = parseFileList (*result->file);
    const std::streamoff pos = static_cast<std::streamoff> (result->file->base ().tellg ());
    if (pos < 0 || static_cast<uint64_t> (pos) > std::numeric_limits<uint32_t>::max ()) {
	sLog.exception ("Invalid package base offset");
    }
    result->baseOffset = static_cast<uint32_t> (pos);

    return result;
}

FileEntryList PackageParser::parseFileList (const BinaryReader& stream) {
    FileEntryList result = {};
    const uint32_t filesCount = stream.nextUInt32 ();
    if (filesCount > kMaxPackageFileEntries) {
	sLog.exception ("Package file count exceeds maximum limit: ", filesCount);
    }

    result.reserve (filesCount);

    for (uint32_t i = 0; i < filesCount; i++) {
	result.push_back (
	    std::make_unique<FileEntry> (FileEntry {
		.filename = stream.nextSizedString (), .offset = stream.nextUInt32 (), .length = stream.nextUInt32 () })
	);
    }

    return result;
}
