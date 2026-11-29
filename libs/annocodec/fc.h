#pragma once
#include <string>
#include <string_view>

// Tooling codec. Deliberately independent of the frozen in-game xmlops codecs.
// CF7 uses AnnoFCConverter's CDATA[<byte count> <signed int32> ...] notation.
namespace annocodec {
std::string decodeFc(std::string_view binary);
std::string encodeFc(std::string_view cf7);
}
