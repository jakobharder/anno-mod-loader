#pragma once
#include <string>
#include <string_view>

namespace annocodec {
// RDP's typed particle/tick arrays use little-endian length-prefixed binary CDATA.
// XML uses the existing FileDBReader RDP interpreter's CDATA[decimal values] form.
std::string decodeRdp(std::string_view binary);
std::string encodeRdp(std::string_view xml);
}
