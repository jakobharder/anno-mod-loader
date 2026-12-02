#include "loader2070/loader.h"
#include "catch2/catch.hpp"
#include "pugixml.hpp"

#include <chrono>
#include <fstream>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using loader2070::Bytes;
Bytes bytes(std::string_view text) { return Bytes(text.begin(), text.end()); }
const fs::path assets = "data/config/game/assets.xml";
const std::string warehouse = "<AssetList><Assets><Asset><Values><Standard><GUID>10035</GUID>"
    "</Standard><Warehouse><Capacity>40</Capacity></Warehouse></Values></Asset></Assets></AssetList>";

loader2070::LogSink collectLog(std::string& messages) {
    return [&messages](xmlops8::LogLevel, const xmlops8::LogContext& context, std::string_view message) {
        if (!context.mod_id.empty()) messages += std::string{context.mod_id} + ": ";
        messages += message;
        messages += '\n';
    };
}

struct Folder {
    fs::path path = fs::temp_directory_path() / ("loader2070-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { fs::create_directories(path); }
    ~Folder() { std::error_code error; fs::remove_all(path, error); }
    void write(const fs::path& file, const Bytes& content) {
        const auto target = path / file;
        fs::create_directories(target.parent_path());
        std::ofstream out(target, std::ios::binary);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        REQUIRE(out.good());
    }
    void write(const fs::path& file, std::string_view text) { write(file, bytes(text)); }
};

std::string value(const Bytes& data, const char* xpath) {
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(data.data(), data.size()));
    return doc.select_node(xpath).node().child_value();
}
} // namespace

TEST_CASE("2070 warehouse example uses xmlops8 without game-specific XML changes") {
    Folder mods;
    mods.write("01-warehouse-storage/modinfo.json",
        loader2070::readFile("examples/2070/01-warehouse-storage/modinfo.json"));
    mods.write(fs::path("01-warehouse-storage") / assets,
        loader2070::readFile("examples/2070/01-warehouse-storage/data/config/game/assets.xml"));
    loader2070::Session session(mods.path);
    CHECK(session.pathCount() == 1);
    CHECK(session.contains("././DATA\\config\\game\\Assets.xml"));
    CHECK_FALSE(session.contains("addondata/config/game/assets.xml"));
    CHECK(value(session.compose(assets, bytes(warehouse)), "//Warehouse/Capacity") == "80");
}

TEST_CASE("2070 packages compose alphabetically and keep base and addon paths separate") {
    Folder mods;
    for (const auto* name : {"01-replacement", "02-patch", "-disabled"})
        mods.write(fs::path(name) / "modinfo.json", std::string{"{\"Anno\":5,\"ModID\":\"mod-"} + name + "\",\"Version\":\"1.0.0\"}");
    mods.write(fs::path("01-replacement") / assets, "<Root><Value>1</Value></Root>");
    mods.write(fs::path("02-patch") / assets,
        "<ModOps><ModOp Type='merge' Path='/Root/Value'><Value><ModValue Insert='number(.) + 2'/>"
        "</Value></ModOp></ModOps>");
    mods.write(fs::path("-disabled") / assets, "<Root><Value>99</Value></Root>");
    mods.write("02-patch/addondata/config/game/assets.xml", "<Root><Value>7</Value></Root>");
    loader2070::Session session(mods.path);
    CHECK(session.pathCount() == 2);
    CHECK(value(session.compose(assets, bytes("<Root><Value>0</Value></Root>")), "/Root/Value") == "3");
    CHECK(value(session.compose("addondata/config/game/assets.xml", Bytes{}), "/Root/Value") == "7");
}

TEST_CASE("2070 caches composed files without rereading the game baseline") {
    Folder mods;
    mods.write("test/modinfo.json", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\"}");
    mods.write("test/data/new.bin", Bytes{});
    loader2070::Session session(mods.path);
    unsigned reads = 0;
    const auto read = [&] { ++reads; return bytes("vanilla"); };
    CHECK(session.compose("data/new.bin", read).empty());
    mods.write("test/data/new.bin", "changed");
    CHECK(session.compose("data/new.bin", read).empty());
    CHECK(reads == 1);
    CHECK(session.compose("data/untouched.bin", read) == bytes("vanilla"));
    CHECK(reads == 2);
}

TEST_CASE("2070 includes and folder variables use the shared pipeline") {
    Folder mods;
    mods.write("test/modinfo.json", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\"}");
    mods.write(fs::path("test") / assets, "<ModOps><Include File='/helpers/add.include.xml'/></ModOps>");
    mods.write("test/helpers/add.include.xml",
        "<ModOps><Group Condition='#test'><ModOp Add='/Root'><Included/></ModOp></Group></ModOps>");
    loader2070::Session session(mods.path);
    CHECK(session.pathCount() == 1);
    const auto result = session.compose(assets, bytes("<Root/>"));
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(result.data(), result.size()));
    CHECK(doc.select_node("/Root/Included"));
}

TEST_CASE("2070 rejects circular and outside-package includes") {
    Folder mods;
    mods.write("test/modinfo.json", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\"}");
    mods.write(fs::path("test") / assets, "<ModOps><Include File='/loop.include.xml'/></ModOps>");
    mods.write("test/loop.include.xml", "<ModOps><Include File='/loop.include.xml'/></ModOps>");
    loader2070::Session session(mods.path);
    CHECK_THROWS_WITH(session.compose(assets, bytes("<Root/>")), Catch::Contains("cycles"));
    mods.write("outside.include.xml", "<ModOps><ModOp Add='/Root'><Outside/></ModOp></ModOps>");
    CHECK_THROWS_WITH(loader2070::applyXml(bytes("<Root/>"), mods.path / "test", assets, {},
        bytes("<ModOps><Include File='/../outside.include.xml'/></ModOps>")), Catch::Contains("escapes package"));
}

TEST_CASE("2070 conditions and include diagnostics use declared ModIDs") {
    Folder mods;
    mods.write("load-order-folder/modinfo.json", "{\"Anno\":5,\"ModID\":\"logical-main\",\"Version\":\"1.0.0\"}");
    mods.write("other-folder/modinfo.json", "{\"Anno\":5,\"ModID\":\"logical-dependency\",\"Version\":\"1.0.0\"}");
    mods.write(fs::path("load-order-folder") / assets, "<ModOps><Include File='/helper.include.xml'/></ModOps>");
    mods.write("load-order-folder/helper.include.xml", "<ModOps>"
        "<Group Condition='#logical-main and #logical-dependency'>"
        "<ModOp Add=\"//Asset[Values/Standard/GUID='10035']/Values[Warehouse]/Warehouse\"><Correct/></ModOp></Group>"
        "<Group Condition='#load-order-folder or #other-folder'><ModOp Add='@10035/Warehouse'><Wrong/></ModOp></Group>"
        "</ModOps>");
    std::string messages;
    loader2070::Session session(mods.path, collectLog(messages));
    const auto result = session.compose(assets, bytes(warehouse));
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(result.data(), result.size()));
    CHECK(doc.select_node("//Warehouse/Correct"));
    CHECK_FALSE(doc.select_node("//Warehouse/Wrong"));
    CHECK(messages.find("logical-main: Loading mod") != std::string::npos);
    CHECK(messages.find("logical-main: Patching data/config/game/assets.xml") != std::string::npos);
    CHECK(messages.find("logical-main: Slow XPath") != std::string::npos);
}

TEST_CASE("2070 skips duplicate ModIDs instead of applying two identities") {
    Folder mods;
    for (const auto* folder : {"01-first", "02-duplicate"})
        mods.write(fs::path(folder) / "modinfo.json", "{\"Anno\":5,\"ModID\":\"same-id\",\"Version\":\"1.0.0\"}");
    mods.write(fs::path("01-first") / assets, "<Root><Value>first</Value></Root>");
    mods.write(fs::path("02-duplicate") / assets, "<Root><Value>second</Value></Root>");
    std::string messages;
    loader2070::Session session(mods.path, collectLog(messages));
    CHECK(value(session.compose(assets, Bytes{}), "/Root/Value") == "first");
    CHECK(messages.find("same-id: duplicate ModID") != std::string::npos);
}

TEST_CASE("2070 validates include nesting depth") {
    Folder mod;
    for (unsigned i = 0; i < 34; ++i)
        mod.write(std::to_string(i) + ".include.xml", "<ModOps><Include File='/" + std::to_string(i + 1) + ".include.xml'/></ModOps>");
    CHECK_THROWS_WITH(loader2070::applyXml(bytes("<Root/>"), mod.path, "0.include.xml"), Catch::Contains("depth"));
}

TEST_CASE("2070 accepts empty patches without changing the original bytes") {
    Folder mod;
    const auto source = bytes("<?xml version='1.0'?>\n<Root>  <Item/> </Root>\n");
    for (const auto patch : {"<ModOps/>", "<ModOps><!-- empty --></ModOps>"}) {
        mod.write(assets, patch);
        const auto result = loader2070::applyXml(source, mod.path, assets);
        CHECK(result == source);
    }
}

TEST_CASE("2070 CLI mode reports mod diagnostics and retains successful operations") {
    Folder mod;
    mod.write(assets, "<ModOps><ModOp Type='invalid' Path='/'/><ModOp Remove='/Missing'/>"
        "<ModOp Merge='@10035/Warehouse'><Capacity>80</Capacity></ModOp></ModOps>");
    std::string messages;
    const auto result = loader2070::applyXml(bytes(warehouse), mod.path, assets, {}, {},
        collectLog(messages), {}, false, false);
    CHECK(messages.find("Unknown ModOp invalid") != std::string::npos);
    CHECK(messages.find("No matching node") != std::string::npos);
    CHECK(value(result, "//Warehouse/Capacity") == "80");
}

TEST_CASE("2070 rejects semantic errors and indexes long-form GUID lookups") {
    Folder mod;
    mod.write(assets, "<ModOps><ModOp Remove='/Missing'/></ModOps>");
    CHECK_THROWS_WITH(loader2070::applyXml(bytes("<Root/>"), mod.path, assets), Catch::Contains("No matching node"));
    mod.write(assets, "<ModOps><ModOp Add=\"//Asset[Values/Standard/GUID='10035']/Values/Warehouse\">"
        "<Marker/></ModOp></ModOps>");
    std::string messages;
    const auto result = loader2070::applyXml(bytes(warehouse), mod.path, assets, {}, {},
        collectLog(messages));
    CHECK(messages.find("Slow XPath") == std::string::npos);
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(result.data(), result.size()));
    CHECK(doc.select_node("//Warehouse/Marker"));
}

TEST_CASE("2070 forwards XML warning severity and ModID") {
    Folder mod;
    mod.write("modinfo.json", "{\"Anno\":5,\"ModID\":\"logical-id\",\"Version\":\"1.0.0\"}");
    mod.write(assets, "<ModOps><ModOp Remove='/Missing'/></ModOps>");
    auto level = xmlops8::LogLevel::Info;
    std::string id;
    CHECK_THROWS_WITH(loader2070::applyXml(bytes("<Root/>"), mod.path, assets, {}, {},
        [&](xmlops8::LogLevel actual, const xmlops8::LogContext& context, std::string_view) {
            level = actual;
            id = context.mod_id;
        }), Catch::Contains("No matching node"));
    CHECK(level == xmlops8::LogLevel::Warning);
    CHECK(id == "logical-id");
}

TEST_CASE("2070 uses the fixed ModValue sibling selection from xmlops8") {
    Folder mod;
    mod.write(assets, "<ModOps><ModOp GUID='100' Type='add' Path='Values/Foo'>"
        "<Copied><ModValue Insert='@100/Foo/Value'/></Copied></ModOp></ModOps>");
    const auto result = loader2070::applyXml(bytes("<AssetList><Assets><Asset><Values><Standard><GUID>100</GUID>"
        "</Standard><Foo><Value>42</Value></Foo></Values></Asset></Assets></AssetList>"), mod.path, assets);
    CHECK(value(result, "//Foo/Copied/Value") == "42");
}

TEST_CASE("2070 indexed lookups follow property and GUID mutations") {
    Folder mod;
    mod.write(assets, "<ModOps>"
        "<ModOp GUID='10035' Add=''><Extra><Value>1</Value></Extra></ModOp>"
        "<ModOp Property='Extra' Merge='Value'><Value>2</Value></ModOp>"
        "<ModOp GUID='10035' Replace='Standard/GUID'><GUID>20000</GUID></ModOp>"
        "<ModOp GUID='20000' Merge='Warehouse'><Capacity>99</Capacity></ModOp>"
        "</ModOps>");
    const auto result = loader2070::applyXml(bytes(warehouse), mod.path, assets);
    CHECK(value(result, "//Extra/Value") == "2");
    CHECK(value(result, "//Standard/GUID") == "20000");
    CHECK(value(result, "//Warehouse/Capacity") == "99");
}

TEST_CASE("2070 quality advisories do not hide refused operations") {
    Folder mod;
    std::string source = "<Root>";
    for (int i = 0; i < 5001; ++i) source += "<Item/>";
    source += "</Root>";
    mod.write(assets, "<ModOps><ModOp Add='/Root/Item'><Marker/></ModOp></ModOps>");
    CHECK_THROWS_WITH(loader2070::applyXml(bytes(source), mod.path, assets),
        Catch::Contains("refusing to modify more than 5000 targets"));

    std::string patch = "<ModOps>";
    for (int i = 0; i < 51; ++i)
        patch += "<ModOp Add=\"//Asset[Values/Standard/GUID='10035']/Values[Warehouse]/Warehouse\"><Marker/></ModOp>";
    patch += "</ModOps>";
    mod.write(assets, patch);
    std::string messages;
    const auto result = loader2070::applyXml(bytes(warehouse), mod.path, assets, {}, {},
        collectLog(messages));
    CHECK(messages.find("51 slow operations") != std::string::npos);
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(result.data(), result.size()));
    CHECK(doc.select_nodes("//Warehouse/Marker").size() == 51);
}

TEST_CASE("2070 preserves input XML encoding, BOM, declarations and comments") {
    Folder mod;
    mod.write(assets, "<ModOps><ModOp Replace='/Root/Value'><Value>2</Value></ModOp></ModOps>");
    for (bool bigEndian : {false, true}) {
        Bytes source = bigEndian ? Bytes{char(0xfe), char(0xff)} : Bytes{char(0xff), char(0xfe)};
        for (char c : std::string("<?xml version='1.0' encoding='utf-16'?><!--keep--><?test yes?><Root><Value>1</Value></Root>")) {
            source.push_back(bigEndian ? '\0' : c); source.push_back(bigEndian ? c : '\0');
        }
        const auto result = loader2070::applyXml(source, mod.path, assets);
        REQUIRE(result.size() > 2);
        CHECK(result[0] == source[0]); CHECK(result[1] == source[1]);
        CHECK(value(result, "/Root/Value") == "2");
        pugi::xml_document doc;
        REQUIRE(doc.load_buffer(result.data(), result.size(), pugi::parse_full));
        CHECK(doc.first_child().type() == pugi::node_declaration);
        CHECK(doc.select_node("/comment()")); CHECK(doc.select_node("/processing-instruction()"));
    }
}

TEST_CASE("2070 keeps unsupported modinfo dependencies explicit") {
    Folder mods;
    mods.write("test/modinfo.json", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\",\"ModDependencies\":[\"other\"]}");
    CHECK_THROWS_WITH(loader2070::Session(mods.path), Catch::Contains("dependency ordering"));
}

TEST_CASE("2070 only activates packages with valid mandatory Anno 5 modinfo") {
    for (const auto* metadata : {
        R"json()json",
        R"json({)json",
        R"json([])json",
        R"json(null)json",
        R"json(5)json",
        R"json({})json",
        R"json({"Game": 5, "ModID": "test", "Version": "1.0.0"})json",
        R"json({"Anno": 7, "ModID": "test", "Version": "1.0.0"})json",
        R"json({"Anno": "5", "ModID": "test", "Version": "1.0.0"})json",
        R"json({"Anno": 5.0, "ModID": "test", "Version": "1.0.0"})json",
        R"json({"Anno": 5, "Version": "1.0.0"})json",
        R"json({"Anno": 5, "ModID": 42, "Version": "1.0.0"})json",
        R"json({"Anno": 5, "ModID": " ", "Version": "1.0.0"})json",
        R"json({"Anno": 5, "ModID": "test"})json",
        R"json({"Anno": 5, "ModID": "test", "Version": 1})json",
        R"json({"Anno": 5, "ModID": "test", "Version": "1.0"})json",
        R"json({"Anno": 5, "ModID": "test", "Version": "1.0.0-beta"})json"}) {
        INFO(metadata);
        Folder mods;
        mods.write("01-valid/modinfo.json", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\"}");
        mods.write(fs::path("01-valid") / assets, "<Root><Valid/></Root>");
        mods.write(fs::path("02-invalid") / assets, "<Root><Invalid/></Root>");
        if (*metadata) mods.write("02-invalid/modinfo.json", metadata);
        else mods.write("02-invalid/modinfo.jsonc", "{\"Anno\":5,\"ModID\":\"test\",\"Version\":\"1.0.0\"}");
        std::string messages;
        loader2070::Session session(mods.path, collectLog(messages));
        CHECK(session.pathCount() == 1);
        const auto result = session.compose(assets, Bytes{});
        pugi::xml_document doc;
        REQUIRE(doc.load_buffer(result.data(), result.size()));
        CHECK(doc.select_node("/Root/Valid"));
        CHECK_FALSE(doc.select_node("/Root/Invalid"));
        CHECK(messages.find("skip ") != std::string::npos);
        CHECK(messages.find("02-invalid") != std::string::npos);
    }
}

TEST_CASE("2070 stdin overrides can replace included files") {
    Folder mod;
    mod.write(assets, "<ModOps><Include File='/missing.include.xml'/></ModOps>");
    loader2070::Overrides overrides{{"missing.include.xml", bytes("<ModOps><ModOp Add='/Root'><Stdin/></ModOp></ModOps>")}};
    const auto result = loader2070::applyXml(bytes("<Root/>"), mod.path, assets, {}, {}, {}, overrides);
    pugi::xml_document doc;
    REQUIRE(doc.load_buffer(result.data(), result.size()));
    CHECK(doc.select_node("/Root/Stdin"));
}
