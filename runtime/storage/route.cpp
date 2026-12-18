#include "route.hpp"
#include "sha256.hpp"
#include "../kinds.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace tg {
namespace {
using json = nlohmann::json;
using Byte = unsigned char;
using Bytes = std::vector<Byte>;
constexpr std::uint64_t KiB = 1024, MiB = 1024*KiB;
[[noreturn]] void bad(std::string_view what) { throw std::runtime_error(std::string(what)); }
void demand(bool b, std::string_view what) { if(!b) bad(what); }
std::uint16_t u16(const Byte* p) { return std::uint16_t(p[0]) | (std::uint16_t(p[1])<<8); }
std::uint32_t u32(const Byte* p) { return u16(p) | (std::uint32_t(u16(p+2))<<16); }
std::uint32_t crc32(const Bytes& b) {
    static const auto tab=[]{
        std::array<std::uint32_t,256> t{};
        for(std::uint32_t i=0;i<256;++i) {
            auto n=i;
            for(int j=0;j<8;++j) n=(n>>1)^((n&1)?0xedb88320U:0);
            t[i]=n;
        }
        return t;
    }();
    std::uint32_t c=~0U;
    for(auto v:b) c=(c>>8)^tab[(c^v)&255];
    return ~c;
}
Bytes read_at(std::ifstream& in, std::uint64_t off, std::size_t n) {
    Bytes b(n);
    in.seekg(static_cast<std::streamoff>(off));
    demand(bool(in), "archive seek failed");
    if(n) demand(bool(in.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(n))),"archive truncated");
    return b;
}
bool ascii_name(std::string_view s) {
    return !s.empty() && s.size()<=64 && std::all_of(s.begin(),s.end(),[](unsigned char c) {
        return (c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_' || c=='-';
    });
}
bool thumb_name(std::string_view n) {
    return n.starts_with("thumbs/") && n.ends_with(".webp") &&
           n.size()>12 && ascii_name(n.substr(7,n.size()-12));
}
bool map_name(std::string_view n) {
    if(n.size()<6 || n.size()>255 || !n.ends_with(".gmap")) return false;
    return std::none_of(n.begin(),n.end(),[](unsigned char c) {
        return c<32 || c=='/' || c=='\\' || c==':' || c=='*' || c=='?' || c=='"' || c=='<' || c=='>' || c=='|';
    });
}
json parse(const Bytes& b) {
    std::array<std::unordered_set<std::string>,40> keys;
    auto cb=[&](int depth, json::parse_event_t ev, json& j){
        demand(depth>=0 && depth<37, "JSON nesting limit");
        if(ev==json::parse_event_t::object_start) keys[unsigned(depth)].clear();
        if(ev==json::parse_event_t::key) {
            demand(depth>0, "invalid JSON key depth");
            demand(keys[unsigned(depth-1)].insert(j.get<std::string>()).second, "duplicate JSON key");
        }
        return true;
    };
    return json::parse(b.begin(),b.end(),cb);
}
std::int32_t int32n(const json& v, const char* desc) {
    demand(v.is_number_integer(),"expected nonnegative integer");
    if(v.is_number_unsigned()) {
        const auto n=v.get<std::uint64_t>();
        demand(n<=std::uint64_t(INT32_MAX),desc);
        return std::int32_t(n);
    }
    const auto n=v.get<std::int64_t>();
    demand(n>=0 && n<=INT32_MAX,desc);
    return std::int32_t(n);
}
double finite(const json& v) {
    demand(v.is_number(),"expected number");
    const auto n=v.get<double>();
    demand(std::isfinite(n), "nonfinite coordinate/time");
    return n;
}
Waypoint waypoint(const json& o) {
    Waypoint w;
    w.x=finite(o.at("x")); w.y=finite(o.at("y")); w.t=finite(o.at("t"));
    demand(w.t>=0,"negative time");
    w.layer=int32n(o.at("layer"),"layer range"); w.segment=int32n(o.at("segment"),"segment range");
    if(o.contains("realm")) {
        demand(o.at("realm")=="shadow_realm","invalid realm");
        w.realm=Realm::shadow_realm;
    }
    if(o.contains("realm_index")) {
        w.realm_index=int32n(o.at("realm_index"),"realm index range");
        demand(w.realm==Realm::shadow_realm && w.realm_index>=1 && w.realm_index<=5,
               "realm_index requires shadow_realm and 1..5");
    }
    return w;
}
}

Route::Route(const std::filesystem::path& file): file_(file) {
    const auto n=std::filesystem::file_size(file);
    demand(n>=22 && n<=144*MiB,"archive size limit");
    std::ifstream in(file,std::ios::binary);
    demand(bool(in),"cannot open route ZIP");
    const auto last=read_at(in,n-std::min<std::uintmax_t>(n,65557),std::size_t(std::min<std::uintmax_t>(n,65557)));
    std::size_t eocd=last.size();
    for (std::size_t i=last.size()-22;;--i) {
        if(u32(last.data()+i)==0x06054b50U && i+22+u16(last.data()+i+20)==last.size()) {eocd=i;break;}
        if(!i) break;
    }
    demand(eocd<last.size(),"ZIP end record not found");
    const auto ep=last.data()+eocd;
    const auto count=u16(ep+10);
    const auto cd_size=u32(ep+12),cd_off=u32(ep+16);
    const auto end=n-last.size()+eocd;
    demand(u16(ep+4)==0 && u16(ep+6)==0 && u16(ep+8)==count && count>0 && count<=4097,"ZIP disk/entry limit");
    demand(cd_size<=2*MiB && std::uint64_t(cd_off)+cd_size==end,"invalid ZIP directory range");
    const auto cd=read_at(in,cd_off,cd_size);
    std::uint64_t total=0;
    std::size_t cur=0;
    std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges;
    for(unsigned j=0;j<count;++j) {
        demand(cur+46<=cd.size(),"short ZIP directory");
        const auto d=cd.data()+cur;
        demand(u32(d)==0x02014b50U && u16(d+10)==0 && (u16(d+8)&~0x0800U)==0 && u16(d+34)==0,
               "only single-disk non-encrypted ZIP_STORED with concrete sizes");
        const auto name_len=u16(d+28), extra_len=u16(d+30), comment_len=u16(d+32);
        const auto next=cur+46U+name_len+extra_len+comment_len;
        demand(next<=cd.size() && name_len>0 && name_len<=128,"invalid ZIP member name length");
        const std::string name(reinterpret_cast<const char*>(d+46),name_len);
        demand((j==0 && name=="route.json") || (j>0 && thumb_name(name)),
               "ZIP needs route.json first, then flat thumbs/*.webp");
        const auto size=u32(d+24);
        const std::uint64_t local=u32(d+42);
        const auto crc=u32(d+16);
        demand(size==u32(d+20) && size<=(name=="route.json"?8*MiB:512*KiB),"ZIP member size limit");
        total+=size;
        demand(total<=128*MiB && local+30<=cd_off,"ZIP member range limit");
        const auto l=read_at(in,local,30);
        demand(u32(l.data())==0x04034b50U && u16(l.data()+6)==u16(d+8) && u16(l.data()+8)==0 &&
               u32(l.data()+14)==crc && u32(l.data()+18)==size && u32(l.data()+22)==size &&
               u16(l.data()+26)==name_len,"ZIP local metadata disagrees with directory");
        const auto payload=local+30+name_len+u16(l.data()+28);
        demand(payload+size<=cd_off,"ZIP payload out of range");
        const auto ln=read_at(in,local+30,name_len);
        demand(std::memcmp(name.data(),ln.data(),name_len)==0,"ZIP local member name mismatch");
        demand(members_.emplace(name,Entry{local,payload,size,crc}).second,"duplicate ZIP member name");
        ranges.emplace_back(local,payload+size);
        cur=next;
    }
    demand(cur==cd.size(),"extra bytes in ZIP directory");
    std::sort(ranges.begin(),ranges.end());
    demand(members_.at("route.json").local==ranges.front().first,"route.json must be first stored member");
    for(std::size_t i=1;i<ranges.size();++i)
        demand(ranges[i-1].second<=ranges[i].first,"overlapping ZIP members");

    auto manifest=read("route.json");
    detail::Sha256 digest; digest.update(manifest); key=digest.finish();
    auto o=parse(manifest);
    demand(o.is_object() && int32n(o.at("format_version"),"route format version")==1,"unsupported route format");
    if(o.contains("series")) {
        auto &series=o.at("series");
        bvid=series.at("bvid").get<std::string>();
        part=int32n(series.at("part"),"series part range");
        demand(valid_bvid(bvid) && part>0,"invalid embedded series identity");
    }
    map=o.at("map").get<std::string>();
    demand(map_name(map),"map must be a portable .gmap basename");
    if(o.contains("map_sha256")) {
        map_sha256=o.at("map_sha256").get<std::string>();
        demand(map_sha256.empty() || (map_sha256.size()==64 && std::all_of(map_sha256.begin(),map_sha256.end(),
            [](unsigned char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})),"invalid map SHA-256");
    }
    if(o.contains("title")) { title=o.at("title").get<std::string>(); demand(title.size()<=1024,"title too long"); }
    const auto& wp=o.at("waypoints");
    const auto& pts=o.at("points");
    demand(wp.is_array() && wp.size()<=50000 && pts.is_array() && pts.size()<=4096,"route list limits");
    std::unordered_set<std::string> ids;
    double prev=-1;
    for(const auto& v:wp) {
        auto p=waypoint(v);
        demand(p.t>=prev,"waypoints must be time ordered");
        prev=p.t;
        waypoints.push_back(p);
    }
    for(const auto& v:pts) {
        Point p;
        static_cast<Waypoint&>(p)=waypoint(v);
        p.id=v.at("id").get<std::string>();
        p.kind=v.at("kind").get<std::string>();
        p.hint=v.at("hint").get<std::string>();
        p.thumbnail=v.at("thumbnail").get<std::string>();
        if(v.contains("label")) {
            const auto &label=v.at("label");
            if(label.is_string()) p.label=label.get<std::string>();
            else if(label.is_number_integer()) p.label=label.dump();
            if(p.label.size()>256 || p.label.find('\0')!=std::string::npos) p.label.clear();
        }
        // Only a reviewed collection number is an identity. Ignore OCR candidates
        // and never synthesize it from the point's ordinal in the route.
        for(const char *field:{"collection_id","seq"}) if(v.contains(field)) {
            int n=int32n(v.at(field),"collection number out of range");
            demand(n>0 && n<=99999 && (!p.seq || p.seq==n),"invalid/conflicting collection number");
            p.seq=n;
        }
        if(v.contains("reviewed")) demand(v.at("reviewed").is_boolean(),"reviewed must be boolean");
        if(!v.value("reviewed",false)) p.seq=0;
        demand(ascii_name(p.id) && ids.insert(p.id).second,"invalid or duplicate point ID");
        demand(kind_of(p.kind)!=Kind::unknown,"invalid point kind");
        demand(p.hint.size()<=16384,"hint too long");
        demand(p.thumbnail.empty() || (thumb_name(p.thumbnail) && members_.contains(p.thumbnail)),
               "thumbnail reference is missing");
        points.push_back(std::move(p));
    }
    if(o.contains("teleports")) {
        const auto &rows=o.at("teleports");
        demand(rows.is_array() && rows.size()<=4096,"invalid teleports list");
        if(rows.empty()) return;
        // Waypoint-only transitions are legitimate. For point-only legacy
        // segments the first point describes the entry's physical layer.
        std::unordered_map<std::int32_t,const Waypoint*> starts;
        for(const auto& w:waypoints) starts.try_emplace(w.segment,&w);
        for(const auto& p:points) starts.try_emplace(p.segment,&p);
        std::unordered_set<std::int32_t> seen;
        std::unordered_set<std::string> verified,refs;
        for(const auto& p:points) if(!p.thumbnail.empty()) refs.insert(p.thumbnail);
        // Even when no atlas was supplied, GMAP v1 caps each axis and the
        // number of layers. validate_geometry also checks actual map bounds.
        int width=65535,height=65535,layers=64;
        if(o.contains("map_info")) {
            const auto& info=o.at("map_info");
            width=int32n(info.at("width"),"invalid map_info.width");
            height=int32n(info.at("height"),"invalid map_info.height");
            layers=int32n(info.at("layers"),"invalid map_info.layers");
            demand(width>=32 && width<=65535 && height>=32 && height<=65535 &&
                   std::uint64_t(width)*height<=268435456 && layers>=1 && layers<=64,
                   "invalid teleport map bounds");
        }
        teleports.reserve(rows.size());
        for(const auto& v:rows) {
            auto seg=int32n(v.at("segment"),"teleport segment range");
            auto start=starts.find(seg);
            demand(start!=starts.end() && seen.insert(seg).second,"unknown or duplicate teleport segment");
            Teleport p;
            static_cast<Waypoint&>(p)=*start->second;
            p.x=finite(v.at("x")); p.y=finite(v.at("y"));
            demand(p.x>=0 && p.x<width && p.y>=0 && p.y<height &&
                   int32n(v.at("layer"),"teleport layer range")==p.layer && p.layer<layers,
                   "teleport outside map or inconsistent segment entry layer");
            p.kind=v.at("kind").get<std::string>();
            demand(p.kind=="waypoint" || p.kind=="statue","invalid teleport kind");
            p.label=v.at("label").get<std::string>();
            demand(p.label.size()<=256 && p.label.find_first_not_of(' ')!=std::string::npos &&
                   std::none_of(p.label.begin(),p.label.end(),[](unsigned char c){return c<32 || c==127;}),
                   "invalid teleport label");
            p.thumbnail=v.at("thumbnail").get<std::string>();
            demand(thumb_name(p.thumbnail) && members_.contains(p.thumbnail),"missing teleport thumbnail");
            if(verified.insert(p.thumbnail).second) (void)checked_thumb(p.thumbnail,true);
            refs.insert(p.thumbnail);
            teleports.push_back(std::move(p));
        }
        demand(refs.size()+1==members_.size(),"unreferenced route thumbnail");
    }
}
const Teleport* Route::teleport_for(std::int32_t segment) const {
    auto i=std::find_if(teleports.begin(),teleports.end(),
                        [segment](const Teleport& t){return t.segment==segment;});
    return i==teleports.end()?nullptr:&*i;
}
std::vector<Byte> Route::read(std::string_view name) const {
    const auto m=members_.find(std::string(name));
    demand(m!=members_.end(),"missing ZIP member");
    std::ifstream in(file_,std::ios::binary);
    demand(bool(in),"cannot reopen route ZIP");
    auto data=read_at(in,m->second.payload,m->second.size);
    demand(crc32(data)==m->second.crc,"route member CRC mismatch");
    return data;
}
std::vector<Byte> Route::read_thumb(const std::string& name) const {
    if(name.empty()) return {};
    return checked_thumb(name,false);
}
std::vector<Byte> Route::checked_thumb(const std::string& name,bool teleport) const {
    demand(thumb_name(name),"invalid thumbnail path");
    auto d=read(name);
    demand(d.size()>=20 && std::memcmp(d.data(),"RIFF",4)==0 && std::memcmp(d.data()+8,"WEBP",4)==0 &&
           std::uint64_t(u32(d.data()+4))+8==d.size(),"bad WebP header");
    // Inspect coded dimensions before handing bytes to the platform decoder.
    // Thumbnail cards are static; reject animated canvases and overlarge decode surfaces.
    unsigned width=0,height=0,canvas_w=0,canvas_h=0;
    std::size_t at=12;
    for(;at+8<=d.size();) {
        const auto* tag=d.data()+at;
        const std::uint64_t len=u32(tag+4);
        const auto end=at+8+len+(len&1);
        demand(end<=d.size(),"truncated WebP chunk");
        const auto* b=tag+8;
        auto is=[&](const char* magic){ return std::memcmp(tag,magic,4)==0; };
        if(is("VP8X")) {
            demand(len==10 && !(b[0]&2) && canvas_w==0 && width==0,"invalid or animated WebP canvas");
            canvas_w=1U+b[4]+(unsigned(b[5])<<8)+(unsigned(b[6])<<16);
            canvas_h=1U+b[7]+(unsigned(b[8])<<8)+(unsigned(b[9])<<16);
        } else if(is("VP8 ")) {
            demand(len>=10 && width==0 && !(b[0]&1) && b[3]==0x9d && b[4]==0x01 && b[5]==0x2a,
                   "invalid WebP lossy frame header");
            width=u16(b+6)&0x3fff;
            height=u16(b+8)&0x3fff;
        } else if(is("VP8L")) {
            demand(len>=5 && width==0 && b[0]==0x2f,"invalid WebP lossless frame header");
            auto dimensions=u32(b+1);
            width=1+(dimensions&0x3fff);
            height=1+((dimensions>>14)&0x3fff);
        } else {
            demand(!is("ANIM") && !is("ANMF"),"animated route thumbnail rejected");
        }
        at=std::size_t(end);
    }
    demand(at==d.size() && width>0 && height>0 && width<=1920 && height<=1080 &&
           (!canvas_w || (canvas_w==width && canvas_h==height)), "WebP thumbnail dimensions outside bounds");
    demand(!teleport || (width==480 && height==270),"teleport thumbnail must be 480x270");
    return d;
}


Route load_route(const std::filesystem::path& file) { return Route(file); }
void validate_geometry(const Route& route,const std::filesystem::path& path,const gt_map_info& info) {
    const auto basename=path.filename().u8string();
    const std::string name(reinterpret_cast<const char*>(basename.data()),basename.size());
    demand(name==route.map,"route map filename differs from selected map");
    demand(info.width>0 && info.height>0 && info.layers>0 && info.levels==4,"invalid map metadata");
    auto check=[&](const Waypoint& p){
        demand(p.x>=0 && p.y>=0 && p.x<info.width && p.y<info.height &&
               p.layer>=0 && std::uint32_t(p.layer)<info.layers,"route coordinate outside map or layer");
    };
    for(const auto& p:route.waypoints) check(p);
    for(const auto& p:route.points) check(p);
    for(const auto& p:route.teleports) check(p);
}
void validate_map(const Route& route,const std::filesystem::path& path,const gt_map_info& info) {
    validate_geometry(route,path,info);
    if(!route.map_sha256.empty()) demand(detail::file_sha256(path)==route.map_sha256,"route map SHA-256 mismatch");
}
}
