#pragma once

#include "xml_auto_serializer.h"

namespace modloader7_detail {
// Keep the Windows-specific FileDB string conversion out of the frozen engine.
struct ToolSerializer : xmlops7::XmlAutoSerializer {
    static std::shared_ptr<pugi::xml_document> read(const void* data, size_t size, const std::filesystem::path& path);
    static void write(pugi::xml_document* doc, std::ostream& out, const std::filesystem::path& path, bool format);
};
}
