#include "internal.h"
#include "libs/annocodec/fc.h"
#include <yaml.h>
#include <pugixml.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <locale>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace annobuild {
namespace {
// libyaml supplies the YAML grammar, quoting, flow collections, anchors and tags.
// Resolve plain scalar types using the YAML 1.2 core spellings used by js-yaml.
Json scalar(const std::string& value, const std::string& tag, bool implicit) {
    const bool typed = !implicit && !tag.empty() && tag != YAML_STR_TAG;
    if (!implicit && !typed) return value;
    if (tag == YAML_NULL_TAG || (implicit && (value.empty() || value == "~" || value == "null" || value == "Null" || value == "NULL"))) return nullptr;
    if (tag == YAML_BOOL_TAG || (implicit && (value == "true" || value == "True" || value == "TRUE" || value == "false" || value == "False" || value == "FALSE"))) {
        if (value == "true" || value == "True" || value == "TRUE") return true;
        if (value == "false" || value == "False" || value == "FALSE") return false;
        throw std::runtime_error("Invalid YAML boolean: " + value);
    }
    std::string number = value;
    if (implicit) {
        auto lower = number;
        for (auto& c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (lower == ".inf" || lower == "+.inf" || lower == "-.inf" || lower == ".nan") throw std::runtime_error("CFG YAML requires finite numbers");
    }
    number.erase(std::remove(number.begin(), number.end(), '_'), number.end());
    static const std::regex integer("[+-]?(?:[0-9]+|0[xX][0-9a-fA-F]+|0[oO][0-7]+|0[bB][01]+)");
    static const std::regex real("[+-]?(?:(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?)");
    if (tag == YAML_INT_TAG || std::regex_match(number, integer)) {
        try {
            bool negative = !number.empty() && number.front() == '-';
            size_t start = (!number.empty() && (number.front() == '-' || number.front() == '+')) ? 1 : 0;
            int base = 10;
            if (number.substr(start, 2) == "0x" || number.substr(start, 2) == "0X") { base = 16; start += 2; }
            else if (number.substr(start, 2) == "0o" || number.substr(start, 2) == "0O") { base = 8; start += 2; }
            else if (number.substr(start, 2) == "0b" || number.substr(start, 2) == "0B") { base = 2; start += 2; }
            size_t consumed = 0;
            auto unsignedValue = std::stoull(number.substr(start), &consumed, base);
            if (consumed != number.size() - start) throw std::runtime_error("integer suffix");
            // js-yaml uses JS numbers; doubles reproduce its scalar rounding.
            return negative ? -static_cast<double>(unsignedValue) : static_cast<double>(unsignedValue);
        } catch (const std::exception&) { throw std::runtime_error("Invalid YAML integer: " + value); }
    }
    if (tag == YAML_FLOAT_TAG || std::regex_match(number, real)) {
        std::istringstream stream(number);
        stream.imbue(std::locale::classic());
        double result;
        if (!(stream >> result) || !stream.eof() || !std::isfinite(result)) throw std::runtime_error("Invalid finite YAML number: " + value);
        return result;
    }
    if (typed) throw std::runtime_error("Unsupported YAML scalar tag: " + tag);
    return value;
}
class Yaml {
public:
    explicit Yaml(const std::string& text) {
        if (!yaml_parser_initialize(&parser_)) throw std::runtime_error("Cannot initialize YAML parser");
        yaml_parser_set_input_string(&parser_, reinterpret_cast<const unsigned char*>(text.data()), text.size());
    }
    ~Yaml() { if (eventValid_) yaml_event_delete(&event_); yaml_parser_delete(&parser_); }
    Json parse() {
        advance(); expect(YAML_STREAM_START_EVENT); advance();
        if (event_.type == YAML_STREAM_END_EVENT) return nullptr;
        expect(YAML_DOCUMENT_START_EVENT); advance();
        auto result = node(0);
        expect(YAML_DOCUMENT_END_EVENT); advance();
        expect(YAML_STREAM_END_EVENT);
        return result;
    }
private:
    yaml_parser_t parser_{};
    yaml_event_t event_{};
    bool eventValid_ = false;
    size_t count_ = 0;
    std::map<std::string, Json> anchors_;
    static std::string str(const unsigned char* text) { return text ? reinterpret_cast<const char*>(text) : ""; }
    void expect(yaml_event_type_t type) const {
        if (event_.type != type) throw std::runtime_error("Expected a single YAML document");
    }
    void advance() {
        if (eventValid_) yaml_event_delete(&event_);
        eventValid_ = false;
        if (!yaml_parser_parse(&parser_, &event_)) {
            throw std::runtime_error("YAML line " + std::to_string(parser_.problem_mark.line + 1) + ": " + (parser_.problem ? parser_.problem : "parse error"));
        }
        eventValid_ = true;
    }
    Json node(unsigned depth) {
        if (depth > 128 || ++count_ > 100000) throw std::runtime_error("YAML nesting or node limit exceeded");
        Json result;
        std::string anchor;
        if (event_.type == YAML_ALIAS_EVENT) {
            const auto found = anchors_.find(str(event_.data.alias.anchor));
            if (found == anchors_.end()) throw std::runtime_error("Unknown or recursive YAML alias");
            result = found->second;
            advance(); return result;
        }
        if (event_.type == YAML_SCALAR_EVENT) {
            anchor = str(event_.data.scalar.anchor);
            result = scalar(std::string(reinterpret_cast<const char*>(event_.data.scalar.value), event_.data.scalar.length), str(event_.data.scalar.tag), event_.data.scalar.plain_implicit != 0);
            advance();
        } else if (event_.type == YAML_SEQUENCE_START_EVENT) {
            anchor = str(event_.data.sequence_start.anchor); result = Json::array(); advance();
            while (event_.type != YAML_SEQUENCE_END_EVENT) result.push_back(node(depth + 1));
            advance();
        } else if (event_.type == YAML_MAPPING_START_EVENT) {
            anchor = str(event_.data.mapping_start.anchor); result = Json::object(); std::set<std::string> explicitKeys; advance();
            auto merge = [&](const Json& object) {
                if (!object.is_object()) throw std::runtime_error("YAML merge requires a mapping");
                for (auto item = object.begin(); item != object.end(); ++item) if (!result.contains(item.key())) result[item.key()] = item.value();
            };
            while (event_.type != YAML_MAPPING_END_EVENT) {
                auto key = node(depth + 1);
                if (!key.is_string()) throw std::runtime_error("YAML configuration keys must be strings");
                auto value = node(depth + 1);
                const auto name = key.get<std::string>();
                if (name == "<<") {
                    if (value.is_array()) for (const auto& entry : value) merge(entry);
                    else merge(value);
                } else {
                    if (!explicitKeys.insert(name).second) throw std::runtime_error("Duplicate YAML key: " + name);
                    result[name] = std::move(value);
                }
            }
            advance();
        } else throw std::runtime_error("Invalid YAML value");
        if (!anchor.empty()) anchors_[anchor] = result;
        return result;
    }
};
std::string textValue(const Json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number()) {
        auto text = value.dump();
        if (text == "-0.0" || text == "0.0") return "0";
        const auto exponential=text.find_first_of("eE");
        if (exponential!=std::string::npos) {
            auto mantissa=text.substr(0,exponential);
            const int exponent=std::stoi(text.substr(exponential+1));
            if (mantissa.size()>2 && mantissa.substr(mantissa.size()-2)==".0") mantissa.resize(mantissa.size()-2);
            if (exponent>=-6 && exponent<21) {
                const bool negative=mantissa.front()=='-';
                if (negative) mantissa.erase(0,1);
                const auto dot=mantissa.find('.');
                const int decimal=static_cast<int>(dot==std::string::npos ? mantissa.size() : dot)+exponent;
                if (dot!=std::string::npos) mantissa.erase(dot,1);
                if (decimal<=0) text="0."+std::string(static_cast<size_t>(-decimal),'0')+mantissa;
                else if (static_cast<size_t>(decimal)>=mantissa.size()) text=mantissa+std::string(static_cast<size_t>(decimal)-mantissa.size(),'0');
                else { text=mantissa; text.insert(static_cast<size_t>(decimal),"."); }
                return negative ? "-"+text : text;
            }
            return mantissa+"e"+(exponent>=0 ? "+" : "")+std::to_string(exponent);
        }
        if (text.size() > 2 && text.substr(text.size() - 2) == ".0") text.resize(text.size() - 2);
        return text;
    }
    throw std::runtime_error("CFG values must be strings or numbers");
}
struct Step { std::string name; std::vector<std::pair<std::string,std::string>> conditions; };
std::vector<Step> pathSteps(std::string path) {
    // The old AnnoXml // prefix means direct children of its synthetic root,
    // not the XPath descendant axis. Preserve this small selector language.
    if (path.substr(0, 2) == "//") path.erase(0, 2);
    else if (!path.empty() && path.front() == '/') path.erase(0, 1);
    std::vector<Step> steps;
    std::istringstream stream(path); std::string part;
    while (std::getline(stream, part, '/')) {
        Step step;
        const auto open = part.find('[');
        step.name = part.substr(0, open);
        if (step.name.empty()) throw std::runtime_error("Empty CFG selector step: " + path);
        if (open != std::string::npos) {
            if (part.back() != ']') throw std::runtime_error("Invalid CFG selector: " + path);
            std::string predicates = part.substr(open + 1, part.size() - open - 2);
            size_t offset = 0;
            for (;;) {
                const auto end = predicates.find(" and ", offset);
                auto condition = predicates.substr(offset, end == std::string::npos ? end : end-offset);
                auto equal = condition.find('=');
                if (equal == std::string::npos) throw std::runtime_error("Invalid CFG predicate: " + condition);
                auto trim = [](std::string text) { const auto first=text.find_first_not_of(" \t\r\n"); return first==std::string::npos ? std::string() : text.substr(first,text.find_last_not_of(" \t\r\n")-first+1); };
                auto key = trim(condition.substr(0,equal)), value=trim(condition.substr(equal+1));
                if (value.size() >= 2 && ((value.front()=='\'' && value.back()=='\'') || (value.front()=='"' && value.back()=='"'))) value=value.substr(1,value.size()-2);
                step.conditions.emplace_back(key,value);
                if (end == std::string::npos) break;
                offset=end+5;
            }
        }
        steps.push_back(std::move(step));
    }
    return steps;
}
std::vector<pugi::xml_node> select(pugi::xml_node root, const std::string& path) {
    std::vector<pugi::xml_node> nodes{root};
    for (const auto& step : pathSteps(path)) {
        std::vector<pugi::xml_node> next;
        for (auto parent : nodes) for (auto child : parent.children(step.name.c_str())) {
            bool matches = true;
            for (const auto& condition : step.conditions) {
                auto first = child.child(condition.first.c_str()).first_child();
                if (!first || first.type() != pugi::node_pcdata || std::string(first.value()) != condition.second) { matches=false; break; }
            }
            if (matches) next.push_back(child);
        }
        nodes=std::move(next);
    }
    return nodes;
}
void setValues(pugi::xml_node node, const Json& values) {
    if (!values.is_object()) throw std::runtime_error("CFG modifications require a mapping");
    for (auto item=values.begin(); item!=values.end(); ++item) {
        const auto& value = item.value();
        auto child=node.child(item.key().c_str());
        if (!child) child=node.append_child(item.key().c_str());
        if (value.is_array()) {
            // AnnoXml's array setter replaces the selected parent's children.
            node.remove_children();
            for (const auto& entry : value) node.append_child(item.key().c_str()).text().set(textValue(entry).c_str());
        } else if (value.is_object()) setValues(child,value);
        else {
            const auto text=textValue(value);
            if (child.first_child() && child.first_child().type()!=pugi::node_pcdata && child.first_child().type()!=pugi::node_cdata) throw std::runtime_error("Cannot replace complex CFG element with text: " + item.key());
            child.text().set(text.c_str());
        }
    }
}
void modify(Context& context, pugi::xml_document& doc, const Json& modifications, const fs::path& source) {
    if (modifications.is_null()) return;
    if (!modifications.is_array()) throw std::runtime_error("CFG modifications must be a sequence");
    for (auto entry : modifications) {
        if (!entry.is_object()) throw std::runtime_error("CFG modification must be a mapping");
        std::string action;
        for (const auto* key : {"xpath", "xpath-add", "xpath-remove"}) if (entry.contains(key)) { action=key; break; }
        if (action.empty()) continue;
        const auto path=entry.at(action).get<std::string>();
        if (action=="xpath-remove") {
            const auto slash=path.find_last_of('/');
            auto parents=select(doc,slash==std::string::npos ? "" : path.substr(0,slash));
            if (!parents.empty()) {
                auto children=select(parents.front(),path.substr(slash==std::string::npos ? 0 : slash+1));
                if (!children.empty()) parents.front().remove_child(children.front());
                else context.log("warning: cannot find " + path);
            } else context.log("warning: cannot find " + path);
            continue;
        }
        auto nodes=select(doc,path);
        if (nodes.empty()) { context.log("warning: cannot find " + path); continue; }
        entry.erase(action);
        if (action=="xpath") for (auto node:nodes) setValues(node,entry);
        else if (action=="xpath-add") {
            for (auto item=entry.begin(); item!=entry.end(); ++item) {
                auto child = nodes.front().append_child(item.key().c_str());
                if (item.value().is_string() || item.value().is_number()) {
                    context.log("warning: " + source.u8string() + ": xpath-add " + path + "/" + item.key() +
                        " uses scalar content; adding it as element text.");
                    child.text().set(textValue(item.value()).c_str());
                } else setValues(child, item.value());
            }
        } else nodes.front().parent().remove_child(nodes.front());
    }
}
void loadXml(pugi::xml_document& doc, const fs::path& path) {
    const auto data=readFile(path);
    const auto result=doc.load_buffer(data.data(),data.size(),pugi::parse_full | pugi::parse_ws_pcdata);
    if (!result || !doc.document_element()) throw std::runtime_error("Invalid CFG XML " + path.u8string() + ": " + result.description());
}
std::string xmlText(const pugi::xml_document& doc) {
    std::ostringstream stream;
    doc.save(stream,"",pugi::format_raw | pugi::format_no_declaration);
    return xmlCrlf(stream.str());
}
fs::path stem(const fs::path& path, const std::string& ending) {
    auto name=path.filename().u8string();
    if (name.size()>=ending.size() && name.compare(name.size()-ending.size(),ending.size(),ending)==0) name.resize(name.size()-ending.size());
    return path.parent_path()/fs::u8path(name);
}
}
void convertCfgYaml(Context& context, const std::vector<fs::path>& files, const Json&) {
    for (const auto& relative:files) {
        const auto source=context.source/relative;
        context.depend(source);
        const auto yamlText=readFile(source);
        Yaml parser(yamlText); const auto yaml=parser.parse();
        if (yaml.is_null() || !yaml.contains("variant")) continue;
        const auto& variant=yaml.at("variant");
        auto sourceName=variant.at("source").get<std::string>();
        const std::string variable="${annoRda}";
        const auto variableAt=sourceName.find(variable);
        if (variableAt!=std::string::npos) {
            if (context.annoRda.empty()) throw std::runtime_error("CFG source requires --anno-rda or .vanilla: " + source.u8string());
            sourceName.replace(variableAt,variable.size(),context.annoRda.u8string());
        }
        std::replace(sourceName.begin(),sourceName.end(),'\\','/');
        auto baseSource=fs::u8path(sourceName);
        if (!baseSource.is_absolute()) baseSource=source.parent_path()/baseSource;
        baseSource=baseSource.lexically_normal();
        if (!fs::is_regular_file(baseSource)) throw std::runtime_error("CFG source does not exist: " + baseSource.u8string());
        context.depend(baseSource);
        pugi::xml_document cfg;
        loadXml(cfg,baseSource);
        modify(context,cfg,variant.value("modifications",Json()),source);
        const auto outputStem=stem(context.output/relative,".cfg.yaml");
        writeFile(fs::u8path(outputStem.u8string()+".cfg"),xmlText(cfg));
        const auto sourceStem=stem(baseSource,".cfg");
        const auto variantStem=stem(source,".cfg.yaml");
        auto with=[](const fs::path& name,const char* extension) { return fs::u8path(name.u8string()+extension); };
        if (!fs::exists(with(variantStem,".cf7")) && !fs::exists(with(variantStem,".fc"))) {
            // A missing companion is a dependency too: adding it later must
            // invalidate cached builds when the template lives outside the mod.
            context.depend(with(sourceStem,".cf7"));
            if (fs::exists(with(sourceStem,".cf7"))) {
                pugi::xml_document cf7; loadXml(cf7,with(sourceStem,".cf7"));
                modify(context,cf7,variant.value("cf7",Json()),source);
                writeFile(with(outputStem,".fc"),annocodec::encodeFc(xmlText(cf7)));
            } else {
                context.depend(with(sourceStem,".fc"));
                if (fs::exists(with(sourceStem,".fc"))) writeFile(with(outputStem,".fc"),readFile(with(sourceStem,".fc")));
            }
        }
        if (!fs::exists(with(variantStem,".ifo"))) {
            context.depend(with(sourceStem,".ifo"));
            if (fs::exists(with(sourceStem,".ifo"))) {
                pugi::xml_document ifo; loadXml(ifo,with(sourceStem,".ifo"));
                modify(context,ifo,variant.value("ifo",Json()),source);
                writeFile(with(outputStem,".ifo"),xmlText(ifo));
            }
        }
    }
}
}
