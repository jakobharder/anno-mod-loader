#include "xml_operations.h"

#include "catch2/catch.hpp"

#include <cstddef>
#include <memory>
#include <string>

using namespace xmlops8;

namespace {

void ApplyPatch(std::shared_ptr<pugi::xml_document> document, XmlOperationIndex& index, const std::string& patch)
{
    auto context = std::make_shared<XmlOperationContext>(patch.data(), patch.size(), "patch.xml", "test-mod", nullptr);
    auto operations = XmlOperation::GetXmlOperations(context, "patch.xml");
    for (auto& operation : operations) {
        operation.Apply(document, XmlPatchType::Assets, false, &index);
    }
}

} // namespace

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

TEST_CASE("Asset index stays scoped to its document during mutations")
{
    auto first = std::make_shared<pugi::xml_document>();
    REQUIRE(first->load_string("<AssetList><Assets><Asset><Values><Standard><GUID>100</GUID>"
        "</Standard></Values></Asset></Assets></AssetList>"));
    auto second = std::make_shared<pugi::xml_document>();
    REQUIRE(second->load_string("<AssetList><Assets /></AssetList>"));
    XmlOperationIndex index;
    REQUIRE(index.FindGuid(first, "100").size() == 1);

    ApplyPatch(second, index, "<ModOps><ModOp Add='/AssetList/Assets'><Asset><Values><Standard>"
        "<GUID>200</GUID></Standard></Values></Asset></ModOp></ModOps>");

    CHECK_FALSE(index.IsMutating());
    CHECK(index.FindGuid(first, "200").empty());
    CHECK(index.FindGuid(first, "100").size() == 1);
    CHECK(index.FindGuid(second, "200").size() == 1);
}

TEST_CASE("Property index deduplicates selected attributes")
{
    auto document = std::make_shared<pugi::xml_document>();
    REQUIRE(document->load_string("<Asset><Values Name='shared'><Foo /><Foo /></Values></Asset>"));
    const std::string patch = "<ModOps />";
    auto context = std::make_shared<XmlOperationContext>(patch.data(), patch.size(), "patch.xml", "test-mod", nullptr);
    XmlLookup lookup{"../@Name", "", "Foo", "", nullptr, context, context->GetRoot(), false, XmlPatchType::Assets};
    XmlOperationIndex index;
    auto generic = lookup.Select(document);
    auto indexed = lookup.Select(document, {}, nullptr, &index);
    REQUIRE(generic.Nodes().size() == 1);
    REQUIRE(indexed.Nodes().size() == 1);
    CHECK(indexed.Nodes().first() == generic.Nodes().first());
}

TEST_CASE("Temporary content wrappers do not leave indexed assets behind")
{
    auto document = std::make_shared<pugi::xml_document>();
    REQUIRE(document->load_string("<Root><Source><Asset><Values><Standard><GUID>100</GUID>"
        "</Standard><Foo /></Values></Asset></Source><Target /></Root>"));
    XmlOperationIndex index;
    REQUIRE(index.FindGuid(document, "100").size() == 1);

    ApplyPatch(document, index,
        "<ModOps><ModOp Add='/Root/Target' Content='/Root/Source/Asset'>"
        "<Wrapped><ModOpContent /></Wrapped></ModOp></ModOps>");

    CHECK_FALSE(document->child("ModOpTemp"));
    CHECK(index.FindGuid(document, "100").size() == 2);
    CHECK(index.FindProperty(document, "Foo").size() == 2);
}
