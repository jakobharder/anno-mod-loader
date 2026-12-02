#include "xml_operations.h"
#include "mod_folder_check.h"
#include "xml_operations_log.h"
#include "libs/xmlops8/src/xml_logging.h"

#include "catch2/catch.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Entry {
    xmlops8::LogLevel level;
    xmlops8::LogType type;
    std::string mod_id;
    std::string other_mod_id;
    std::string message;
};

// Restores logger defaults (stdout, Info, no observer) when a test ends.
struct LoggerGuard {
    ~LoggerGuard() { xmlops8::logging::Reset(); }
};

std::string ReadAll(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream content;
    content << file.rdbuf();
    return content.str();
}

} // namespace

TEST_CASE("standalone formatting matches the shared logger inside an observer", "[logging]")
{
    LoggerGuard guard;
    std::ostringstream text;
    std::string forwarded;
    xmlops8::logging::SetSink(xmlops8::logging::MakeStreamSink(text));
    xmlops8::logging::SetTimestamps(false);
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        forwarded += xmlops8::logging::FormatLine(static_cast<xmlops8::logging::Level>(level), context, message, false);
    });
    xmlops8::LogWarn({xmlops8::LogType::Quality, "test-mod"}, "Keep this warning");
    xmlops8::LogError({xmlops8::LogType::ModOpSyntax, "test-mod"}, "Keep this error");
    CHECK(forwarded == text.str());
    CHECK(forwarded.starts_with("[warning] test-mod: Keep this warning"));
    CHECK(forwarded.find("[error] test-mod: Keep this error") != std::string::npos);
    CHECK(std::regex_search(xmlops8::logging::FormatLine(xmlops8::logging::Level::Info, {}, "Ready"),
        std::regex{R"(^\[[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}\] \[info\] Ready)"}));
}

TEST_CASE("log file lines keep the established format", "[logging]")
{
    LoggerGuard guard;
    const auto root = std::filesystem::temp_directory_path() / "xmlops-logging-test";
    const auto path = root / "nested" / "mod-loader.log";

    REQUIRE(xmlops8::InitLog(path));
    xmlops8::LogInfo({ .mod_id = "" }, "a {} message {0}");
    xmlops8::LogWarn({ .mod_id = "my-mod" }, "warned");
    xmlops8::LogError({ .mod_id = "" }, "failed");
    xmlops8::logging::Debug("not written");
    xmlops8::logging::Reset(); // closes the file

    const auto content = ReadAll(path);
#ifdef _WIN32
    const std::string eol = "\r\n";
#else
    const std::string eol = "\n";
#endif
    const std::regex line(R"(\[\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}\] \[(\w+)\] ([^\r\n]*))");
    std::vector<std::pair<std::string, std::string>> parsed;
    for (std::sregex_iterator it(content.begin(), content.end(), line), end; it != end; ++it) {
        parsed.emplace_back((*it)[1], (*it)[2]);
    }

    REQUIRE(parsed.size() == 3);
    CHECK(parsed[0] == std::make_pair(std::string("info"), std::string("a {} message {0}"))); // verbatim
    CHECK(parsed[1] == std::make_pair(std::string("warning"), std::string("my-mod: warned"))); // mod id prefix
    CHECK(parsed[2] == std::make_pair(std::string("error"), std::string("failed")));
    CHECK(content.size() >= eol.size());
    CHECK(content.compare(content.size() - eol.size(), eol.size(), eol) == 0);

    std::filesystem::remove_all(root);
}

TEST_CASE("init reports an unopenable log file", "[logging]")
{
    LoggerGuard guard;
    const auto root = std::filesystem::temp_directory_path() / "xmlops-logging-test-dir";
    std::filesystem::create_directories(root);
    CHECK_FALSE(xmlops8::InitLog(root)); // a directory can't be opened as file
    std::filesystem::remove_all(root);
}

TEST_CASE("log callback receives level, mod id and message", "[logging]")
{
    LoggerGuard guard;
    std::ostringstream text;
    xmlops8::logging::SetSink(xmlops8::logging::MakeStreamSink(text));
    xmlops8::logging::SetTimestamps(false);

    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    xmlops8::LogInfo({ .mod_id = "" }, "generic");
    xmlops8::LogWarn({ .mod_id = "mod-a" }, "problem {}");
    xmlops8::LogError({ .mod_id = "mod-b" }, "boom");
    xmlops8::LogError({ xmlops8::LogType::Incompatible, "mod-c", "mod-x" }, "{}: {} {}", "formatted", 42, std::string_view{"args"});
    xmlops8::logging::Debug("below level"); // filtered like in the file

    REQUIRE(entries.size() == 4);
    CHECK(entries[3].mod_id == "mod-c");
    CHECK(entries[3].type == xmlops8::LogType::Incompatible);
    CHECK(entries[3].other_mod_id == "mod-x");
    CHECK(entries[0].type == xmlops8::LogType::General);
    CHECK(entries[0].other_mod_id.empty());
    CHECK(entries[3].message == "formatted: 42 args");
    CHECK(entries[0].level == xmlops8::LogLevel::Info);
    CHECK(entries[0].mod_id.empty());
    CHECK(entries[0].message == "generic");
    CHECK(entries[1].level == xmlops8::LogLevel::Warning);
    CHECK(entries[1].mod_id == "mod-a");
    CHECK(entries[1].message == "problem {}");
    CHECK(entries[2].level == xmlops8::LogLevel::Error);
    CHECK(entries[2].mod_id == "mod-b");
    CHECK(entries[2].message == "boom");

    // The line has the mod id prefix, the callback message doesn't.
    CHECK(text.str().find("[warning] mod-a: problem {}") != std::string::npos);
    CHECK(text.str().find("[info] generic") != std::string::npos);

    xmlops8::SetLogCallback({});
    xmlops8::LogError({ .mod_id = "mod-d" }, "after removal");
    CHECK(entries.size() == 4);
}

TEST_CASE("xml operation messages are assigned to their mod", "[logging]")
{
    LoggerGuard guard;
    std::ostringstream text;
    xmlops8::logging::SetSink(xmlops8::logging::MakeStreamSink(text));
    xmlops8::logging::SetTimestamps(false);

    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    const std::string broken = "<ModOps><Unclosed></ModOps";
    std::map<std::string, std::string> variables;
    xmlops8::XmlOperationContext context(broken.data(), broken.size(), "data/a.xml", "my-mod-id", &variables);

    REQUIRE(entries.size() == 1);
    CHECK(entries[0].level == xmlops8::LogLevel::Error);
    CHECK(entries[0].mod_id == "my-mod-id");
    CHECK(entries[0].type == xmlops8::LogType::XmlParse);
    CHECK(entries[0].message.rfind("Failed to parse: ", 0) == 0);
    CHECK(entries[0].message.find("(data/a.xml:") != std::string::npos);
    CHECK(text.str().find("[error] my-mod-id: " + entries[0].message) == 0);
}

TEST_CASE("slow operation warnings are deduplicated and summarized", "[logging][quality]")
{
    LoggerGuard guard;
    std::ostringstream text;
    xmlops8::logging::SetSink(xmlops8::logging::MakeStreamSink(text));
    xmlops8::logging::SetTimestamps(false);

    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    std::string patch = "<ModOps>";
    for (int i = 0; i < 11; ++i) {
        patch += R"(<ModOp Type="add" Path="//Asset[Values/Standard/GUID='1']"><Marker /></ModOp>)";
    }
    patch += "</ModOps>";

    std::map<std::string, std::string> variables;
    auto context = std::make_shared<xmlops8::XmlOperationContext>(
        patch.data(), patch.size(), "data/base/config/export/assets.xml", "slow-mod", &variables);
    auto operations = xmlops8::XmlOperation::GetXmlOperations(context, "data/base/config/export/assets.xml");
    auto target = std::make_shared<pugi::xml_document>();
    REQUIRE(target->load_string("<AssetList><Asset><Values><Standard><GUID>1</GUID></Standard></Values></Asset></AssetList>"));

    for (auto& operation : operations) {
        operation.Apply(target, xmlops8::XmlPatchType::Assets, false);
    }
    context->LogSlowOperationSummary();
    context->LogSlowOperationSummary();

    REQUIRE(context->GetSlowOperationCount() == 11);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].level == xmlops8::LogLevel::Warning);
    CHECK(entries[0].type == xmlops8::LogType::Quality);
    CHECK(entries[0].mod_id == "slow-mod");
    CHECK(entries[0].message.find("Slow XPath pattern") == 0);
    CHECK(entries[0].message.find("assets.xml:1") != std::string::npos);
    CHECK(entries[1].level == xmlops8::LogLevel::Warning);
    CHECK(entries[1].type == xmlops8::LogType::Quality);
    CHECK(entries[1].message == "This mod harms your loading time with 11 slow operations.");
}

TEST_CASE("asset guid predicate with a Values step is rewritten and not slow", "[logging][quality]")
{
    LoggerGuard guard;
    xmlops8::SetLogCallback([](xmlops8::LogLevel, const xmlops8::LogContext&, std::string_view) {});

    const auto count_slow_operations = [](const std::string& path) {
        const std::string patch = "<ModOps><ModOp Type=\"add\" Path=\"" + path + "\"><Marker /></ModOp></ModOps>";
        std::map<std::string, std::string> variables;
        auto context = std::make_shared<xmlops8::XmlOperationContext>(
            patch.data(), patch.size(), "data/base/config/export/assets.xml", "rewrite-mod", &variables);
        auto operations = xmlops8::XmlOperation::GetXmlOperations(context, "data/base/config/export/assets.xml");
        auto target = std::make_shared<pugi::xml_document>();
        REQUIRE(target->load_string("<AssetList><Assets><Asset><Values><Standard><GUID>1</GUID></Standard>"
                                    "</Values></Asset></Assets></AssetList>"));
        for (auto& operation : operations) {
            operation.Apply(target, xmlops8::XmlPatchType::Assets, false);
        }
        return context->GetSlowOperationCount();
    };

    // Rewritten to the indexed GUID lookup, whatever the quote style.
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID='1']/Values") == 0);
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID=&quot;1&quot;]/Values") == 0);
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID='1']/Values/Standard") == 0);
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID=&quot;1&quot;]/Values/Standard") == 0);

    // Not rewritable (no Values step, predicate on Values): still reported as slow.
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID='1']") == 1);
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID=&quot;1&quot;]") == 1);
    CHECK(count_slow_operations("//Asset[Values/Standard/GUID='1']/Values[Standard]") == 1);
}

TEST_CASE("slow operation summary requires more than ten operations", "[logging][quality]")
{
    LoggerGuard guard;
    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    const std::string patch = "<ModOps />";
    std::map<std::string, std::string> variables;
    xmlops8::XmlOperationContext context(
        patch.data(), patch.size(), "data/base/config/export/assets.xml", "small-mod", &variables);
    for (int i = 0; i < 10; ++i) {
        context.TrackSlowOperation("future-pattern", "Future slow pattern");
    }
    context.LogSlowOperationSummary();

    REQUIRE(context.GetSlowOperationCount() == 10);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].message.find("Future slow pattern") == 0);
}

TEST_CASE("slow operation summary is an error above fifty operations", "[logging][quality]")
{
    LoggerGuard guard;
    std::ostringstream text;
    xmlops8::logging::SetSink(xmlops8::logging::MakeStreamSink(text));

    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    const std::string patch = "<ModOps />";
    std::map<std::string, std::string> variables;
    xmlops8::XmlOperationContext context(
        patch.data(), patch.size(), "data/base/config/export/assets.xml", "very-slow-mod", &variables);
    for (int i = 0; i < 51; ++i) {
        context.TrackSlowOperation("future-pattern", "Future slow pattern");
    }
    context.LogSlowOperationSummary();

    REQUIRE(context.GetSlowOperationCount() == 51);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].level == xmlops8::LogLevel::Warning);
    CHECK(entries[1].level == xmlops8::LogLevel::Error);
    CHECK(entries[1].type == xmlops8::LogType::Quality);
    CHECK(entries[1].message == "This mod harms your loading time with 51 slow operations.");
}

TEST_CASE("collision-prone mod folder names are reported as quality warnings", "[logging][quality]")
{
    LoggerGuard guard;
    std::vector<Entry> entries;
    xmlops8::SetLogCallback([&](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
        entries.push_back({level, context.type, std::string(context.mod_id), std::string(context.other_mod_id), std::string(message)});
    });

    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "xmlops-folder-check-test";
    fs::remove_all(root);
    fs::create_directories(root / "data" / "ModGraphics" / "nested");
    fs::create_directories(root / "modgraphics");
    fs::create_directories(root / "data" / "my-unique-mod");
    fs::create_directories(root / "data" / "decorations" / "modgraphics" / "city");
    std::ofstream(root / "data" / "modgraphics.txt") << "a file, not a folder";

    CHECK(xmlops8::CheckModFolderNames(root, "folder-mod") == 3);
    REQUIRE(entries.size() == 3);
    for (const auto& entry : entries) {
        CHECK(entry.level == xmlops8::LogLevel::Warning);
        CHECK(entry.type == xmlops8::LogType::Quality);
        CHECK(entry.mod_id == "folder-mod");
        CHECK(entry.message.find("prone to collisions") != std::string::npos);
        CHECK(entry.message.find("more unique name") != std::string::npos);
    }
    CHECK(entries[0].message.find("\"modgraphics/\"") != std::string::npos);
    CHECK(entries[1].message.find("\"data/ModGraphics/\"") != std::string::npos);
    CHECK(entries[2].message.find("\"data/decorations/modgraphics/\"") != std::string::npos);

    entries.clear();
    fs::remove_all(root / "modgraphics");
    fs::remove_all(root / "data" / "ModGraphics");
    fs::remove_all(root / "data" / "decorations" / "modgraphics");
    CHECK(xmlops8::CheckModFolderNames(root, "folder-mod") == 0);
    CHECK(entries.empty());
    CHECK(xmlops8::CheckModFolderNames(root / "missing", "folder-mod") == 0);

    fs::remove_all(root);
}
