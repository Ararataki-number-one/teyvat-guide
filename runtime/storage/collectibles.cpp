#include "collectibles.hpp"
#include "kinds.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <cmath>
#include <fstream>
#include <unordered_set>

namespace tg {
namespace fs=std::filesystem;
using Json=nlohmann::json;
namespace {
constexpr std::size_t max_bytes=2*1024*1024;
void require(bool ok,const char *msg) {if(!ok) throw std::invalid_argument(msg);}
bool valid_sha(std::string_view s) {
    return s.size()==64 && std::all_of(s.begin(),s.end(),[](char c) {
        return (c>='0'&&c<='9') || (c>='a'&&c<='f');
    });
}
std::string label(const Json &text,std::size_t max) {
    const auto &s=text.get_ref<const std::string&>();
    require(!s.empty() && s.size()<=max &&
        std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32 || c==127;}),
        "official pins: invalid text");
    return s;
}
double coordinate(const Json &j,double bound) {
    require(j.is_number(),"official pins: expected numeric coordinate");
    auto v=j.get<double>();
    require(std::isfinite(v) && v>=0 && v<bound,"official pins: coordinate outside atlas");
    return v;
}
}
std::vector<Point> load_official_collectibles(const Series& s,const gt_map_info& info) {
    if(s.folder.empty()) return {};
    const auto path=s.folder/"official_collectibles.json";
    std::error_code ec;
    const auto status=fs::symlink_status(path,ec);
    if(status.type()==fs::file_type::not_found) return {};
    require(!ec && fs::is_regular_file(status) && !fs::is_symlink(status) &&
            fs::equivalent(fs::canonical(path).parent_path(),s.folder),
            "official pins: expected a regular local file");
    require(info.width && info.height && info.layers && info.layers<=32768 &&
            valid_sha(s.verified_map_sha256),"official pins: verified atlas required");

    // Bound the actual read, not just the size reported in file metadata.
    auto size=fs::file_size(path);
    require(size>0 && size<=max_bytes,"official pins: invalid file size");
    std::ifstream f(path,std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size),'\0');
    require(bool(f.read(bytes.data(),std::streamsize(size))) && f.peek()==std::char_traits<char>::eof(),
            "official pins: file changed or could not be read");
    std::array<std::unordered_set<std::string>,7> keys;
    const auto doc=Json::parse(bytes,[&](int d,Json::parse_event_t e,Json &v) {
        require(d>=0 && d<int(keys.size()),"official pins: excess nesting");
        if(e==Json::parse_event_t::object_start) keys[d].clear();
        if(e==Json::parse_event_t::key)
            require(d>0 && keys[d-1].insert(v.get<std::string>()).second,"official pins: duplicate JSON key");
        return true;
    });
    const auto &version=doc.at("format_version"),&pins=doc.at("pins");
    require(doc.is_object() && doc.size()==4 && version.is_number_integer() && version==1 &&
            doc.at("map_sha256")==s.verified_map_sha256 && pins.is_array() && pins.size()<=official_pin_limit,
            "official pins: invalid schema or atlas SHA-256 mismatch");
    (void)label(doc.at("source"),256);

    std::unordered_set<std::uint64_t> seen;
    std::vector<Point> out;
    out.reserve(pins.size());
    for(const auto &item:pins) {
        require(item.is_object() && item.size()==6,"official pins: unexpected fields");
        const auto &id=item.at("id"),&layer=item.at("layer");
        require(id.is_number_unsigned() && id>0 && id<=UINT64_C(9007199254740991) &&
                seen.insert(id.get<std::uint64_t>()).second,"official pins: invalid or duplicate ID");
        require(layer.is_number_unsigned() && layer<info.layers,"official pins: invalid layer");
        Point p;
        p.id=std::to_string(id.get<std::uint64_t>());
        p.x=coordinate(item.at("x"),info.width); p.y=coordinate(item.at("y"),info.height);
        p.layer=layer.get<int>();
        p.kind=item.at("kind").get<std::string>();
        require(p.kind=="other" || kind_of(p.kind)!=Kind::unknown,"official pins: invalid kind");
        p.label=label(item.at("label"),256);
        out.push_back(std::move(p));
    }
    return out;
}
}
