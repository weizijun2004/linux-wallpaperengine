#include <bit>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "BinaryReader.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine::Data::Utils;

namespace {
constexpr size_t kMaxNullTerminatedStringBytes = 16u * 1024u * 1024u;
constexpr uint32_t kMaxSizedStringBytes = 64u * 1024u * 1024u;

void readExact (std::istream& input, char* out, size_t size) {
    if (size == 0) {
	return;
    }
    input.read (out, static_cast<std::streamsize> (size));
    if (input.gcount () != static_cast<std::streamsize> (size)) {
	sLog.exception ("Unexpected end of binary stream (wanted ", size, " bytes, got ", input.gcount (), ")");
    }
}
} // namespace

BinaryReader::BinaryReader (ReadStreamSharedPtr file) : m_input (std::move (file)) { }

uint32_t BinaryReader::nextUInt32 () const {
    char buffer[4];
    readExact (*this->m_input, buffer, 4);

    const uint32_t b0 = static_cast<unsigned char> (buffer[0]);
    const uint32_t b1 = static_cast<unsigned char> (buffer[1]);
    const uint32_t b2 = static_cast<unsigned char> (buffer[2]);
    const uint32_t b3 = static_cast<unsigned char> (buffer[3]);

    if constexpr (std::endian::native == std::endian::little) {
	return (b3 << 24) | (b2 << 16) | (b1 << 8) | b0;
    } else {
	return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
    }
}

int BinaryReader::nextInt () const { return static_cast<int> (this->nextUInt32 ()); }

float BinaryReader::nextFloat () const {
    float result = 0.0f;
    static_assert (std::endian::native == std::endian::little, "Only little endian is supported for floats");

    readExact (*this->m_input, reinterpret_cast<char*> (&result), sizeof (result));

    return result;
}

std::string BinaryReader::nextNullTerminatedString () const {
    std::string output;

    while (true) {
	const char c = this->next ();
	if (c == '\0') {
	    break;
	}
	if (output.size () >= kMaxNullTerminatedStringBytes) {
	    sLog.exception ("Null-terminated string exceeds maximum allowed size");
	}
	output += c;
    }

    return output;
}

std::string BinaryReader::nextSizedString () const {
    const uint32_t length = this->nextUInt32 ();
    if (length > kMaxSizedStringBytes) {
	sLog.exception ("Sized string length exceeds maximum allowed size: ", length);
    }

    std::string output (length, '\0');
    readExact (*this->m_input, output.data (), length);

    return output;
}

void BinaryReader::next (char* out, size_t size) const { readExact (*this->m_input, out, size); }

char BinaryReader::next () const {
    char buffer = '\0';
    readExact (*this->m_input, &buffer, 1);
    return buffer;
}

std::istream& BinaryReader::base () const { return *this->m_input; }
