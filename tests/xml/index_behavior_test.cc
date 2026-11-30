#include "xml_operations.h"

#include "catch2/catch.hpp"

#include <cstddef>
#include <memory>

using namespace xmlops8;

TEST_CASE("Asset index rebuilds when document storage is reused")
{
    alignas(pugi::xml_document) std::byte storage[sizeof(pugi::xml_document)];
    const auto make_document = [&storage]() {
        auto* document = new (storage) pugi::xml_document;
        return std::shared_ptr<pugi::xml_document>{document, [](pugi::xml_document* value) {
            value->~xml_document();
        }};
    };

    XmlOperationIndex index;
    {
        auto document = make_document();
        REQUIRE(document->load_string(
            "<AssetList><Assets><Asset><Values><Standard><GUID>100</GUID></Standard>"
            "</Values></Asset></Assets></AssetList>"));
        CHECK(index.FindGuid(document, "100").size() == 1);
    }

    auto document = make_document();
    REQUIRE(document->load_string(
        "<AssetList><Assets><Asset><Values><Standard><GUID>200</GUID></Standard>"
        "</Values></Asset></Assets></AssetList>"));
    CHECK(index.FindGuid(document, "100").empty());
    CHECK(index.FindGuid(document, "200").size() == 1);
}
