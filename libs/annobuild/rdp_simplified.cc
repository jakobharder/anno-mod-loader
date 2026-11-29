#include "build.h"
#include "libs/annocodec/rdp.h"
#include <pugixml.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace annobuild {
namespace {
[[noreturn]] void invalid(const std::string& reason) { throw std::runtime_error("Invalid simplified RDP: " + reason); }
int integer(pugi::xml_node parent, const char* name, int minimum, int maximum) {
    const std::string value=parent.child_value(name);
    size_t used=0;
    long parsed;
    try { parsed=std::stol(value,&used); }
    catch (const std::exception&) { invalid(std::string("invalid ")+name); }
    if (used!=value.size() || parsed<minimum || parsed>maximum) invalid(std::string("out-of-range ")+name);
    return static_cast<int>(parsed);
}
std::vector<double> components(pugi::xml_node tick,const char* name,size_t count) {
    std::istringstream stream(tick.child_value(name));
    stream.imbue(std::locale::classic());
    std::vector<double> result;
    double number;
    while (stream>>number) {
        if (!std::isfinite(number)) invalid(std::string("non-finite ")+name);
        result.push_back(number);
    }
    if (!stream.eof() || result.size()!=count) invalid(std::string(name)+" must contain "+std::to_string(count)+" numbers");
    return result;
}
int scaled(double value,int minimum,int maximum,double factor) {
    // JS Math.round chooses +infinity at a half, unlike std::round for negatives.
    const auto bounded=std::max(static_cast<double>(minimum),std::min(static_cast<double>(maximum),value*factor));
    return static_cast<int>(std::floor(bounded+0.5));
}
std::string array(const std::vector<int>& values) {
    std::string text="CDATA[";
    for (size_t i=0;i<values.size();++i) { if(i) text+=' '; text+=std::to_string(values[i]); }
    return text+"]";
}
void complicate(pugi::xml_document& doc) {
    const auto root=doc.child("Content");
    const auto particles=root.child("Particles");
    const auto frameCount=integer(root,"FrameCount",1,INT32_MAX);
    std::vector<int> starts,ends,materials,positions,rotations,scales,colors;
    size_t totalTicks=0;
    for (auto particle:particles.children("Particle")) {
        const auto start=integer(particle,"StartFrame",0,65535);
        starts.push_back(start);
        materials.push_back(integer(particle,"Material",0,255));
        size_t ticks=0;
        for (auto tick:particle.child("Ticks").children("Tick")) {
            for (auto value:components(tick,"PositionXYZ",3)) positions.push_back(scaled(value,-32767,32767,32767));
            for (auto value:components(tick,"RotationXYZ",3)) rotations.push_back(scaled(value,0,255,256.0/360.0));
            for (auto value:components(tick,"ScaleXYZ",3)) scales.push_back(scaled(value,0,255,255));
            auto argb=components(tick,"ColorARGB",4);
            for (auto value=argb.rbegin();value!=argb.rend();++value) {
                if (*value<0 || *value>255 || std::floor(*value)!=*value) invalid("ColorARGB must contain bytes");
                colors.push_back(static_cast<int>(*value));
            }
            ++ticks;
        }
        if (!ticks) invalid("particle must contain at least one Tick");
        totalTicks+=ticks;
        if (totalTicks>INT32_MAX/6) invalid("too many particle ticks");
        ends.push_back(static_cast<int>((start+ticks-1)%static_cast<size_t>(frameCount)));
    }
    // Keep arbitrary metadata, with the scalar prefix and typed arrays in the
    // order emitted by the existing XML particle transformation.
    pugi::xml_document result;
    auto content=result.append_child("Content");
    for (auto attribute:root.attributes()) content.append_attribute(attribute.name()).set_value(attribute.value());
    content.append_copy(root.child("FrameCount"));
    if(root.child("FrameTime")) content.append_copy(root.child("FrameTime"));
    auto looped=content.append_child("Looped");
    looped.text().set(root.child("Looped") ? root.child_value("Looped") : "0");
    content.append_child("ParticleCount").text().set(std::to_string(starts.size()).c_str());
    for (auto child:root.children()) {
        const std::string name=child.name();
        if (child.type()!=pugi::node_element || name=="FrameCount" || name=="FrameTime" || name=="Looped" || name=="ParticleCount" || name=="Particles" || name=="P_Starts" || name=="P_Ends" || name=="P_Materials" || name=="TotalTickCount" || name=="T_Positions" || name=="T_Rotations" || name=="T_Scales" || name=="T_Colors") continue;
        content.append_copy(child);
    }
    content.append_child("P_Starts").text().set(array(starts).c_str());
    content.append_child("P_Ends").text().set(array(ends).c_str());
    content.append_child("P_Materials").text().set(array(materials).c_str());
    content.append_child("TotalTickCount").text().set(std::to_string(totalTicks).c_str());
    content.append_child("T_Positions").text().set(array(positions).c_str());
    content.append_child("T_Rotations").text().set(array(rotations).c_str());
    content.append_child("T_Scales").text().set(array(scales).c_str());
    content.append_child("T_Colors").text().set(array(colors).c_str());
    doc.reset(result);
}
}
void convertRdp(Context& context,const std::vector<fs::path>& files,const Json&) {
    for (const auto& relative:files) {
        const auto source=context.source/relative;
        context.depend(source);
        const auto text=readFile(source);
        pugi::xml_document doc;
        const auto parsed=doc.load_buffer(text.data(),text.size(),pugi::parse_full | pugi::parse_ws_pcdata);
        if (!parsed || std::string(doc.document_element().name())!="Content") throw std::runtime_error("Invalid RDP XML: "+source.u8string());
        unsigned roots=0;
        for (auto node:doc.children()) {
            if (node.type()==pugi::node_element) ++roots;
            if (node.type()==pugi::node_doctype) throw std::runtime_error("DOCTYPE is unsupported in RDP XML");
        }
        if (roots!=1) throw std::runtime_error("RDP XML requires one Content root");
        std::string raw=text;
        if (doc.child("Content").child("Particles")) {
            complicate(doc);
            std::ostringstream stream;
            doc.save(stream,"",pugi::format_raw | pugi::format_no_declaration);
            raw=stream.str();
        }
        auto target=context.output/relative;
        if (target.extension()==".xml") target.replace_extension();
        writeFile(target,annocodec::encodeRdp(raw));
    }
}
}
