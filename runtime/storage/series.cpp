#include "series.hpp"
#include "config.hpp"
#include "sha256.hpp"
#include <nlohmann/json.hpp>
#include <charconv>
#include <fstream>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace tg {
namespace {
namespace fs=std::filesystem;
using Json=nlohmann::json;
void require(bool ok,const char *reason) {if(!ok) throw std::invalid_argument(reason);}
std::string bytes(const fs::path &p) {
    auto utf8=p.u8string();
    return {reinterpret_cast<const char*>(utf8.data()),utf8.size()};
}
fs::path path_of(const std::string &s) {
    return fs::path(reinterpret_cast<const char8_t *>(s.c_str()));
}
std::string folded(std::string s) {
    for(auto &c:s) if(c>='A' && c<='Z') c=char(c+('a'-'A'));
    return s;
}
bool basename_ok(std::string_view s,std::string_view suffix=".groute") {
    if(s.size()<=suffix.size() || s.size()>255 || !s.ends_with(suffix) || s.front()=='.') return false;
    if(std::any_of(s.begin(),s.end(),[](unsigned char c){
        return c<32 || c==127 || c=='/' || c=='\\' || c==':' || c=='*' || c=='?' ||
               c=='"' || c=='<' || c=='>' || c=='|';
    })) return false;
    auto stem=folded(std::string(s.substr(0,s.find('.'))));
    while(!stem.empty() && stem.back()==' ') stem.pop_back();
    return !stem.empty() && stem!="aux" && stem!="con" && stem!="prn" && stem!="nul" &&
           !(stem.size()==4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
             stem.back()>='0' && stem.back()<='9');
}
bool local_regular(const fs::path &path) {
    std::error_code ec;
    if(!fs::is_regular_file(fs::symlink_status(path,ec)) || ec) return false;
    auto resolved=fs::canonical(path,ec);
    return !ec && fs::equivalent(resolved.parent_path(),path.parent_path(),ec) && !ec;
}
std::string useful_title(const Json &value) {
    auto t=value.get<std::string>();
    require(t.size()<=4096 && t.find('\0')==std::string::npos,"invalid series title");
    return t;
}
std::string decimal(const Json &value) {
    std::string s=value.is_string()?value.get<std::string>():value.dump();
    std::uint64_t id{};
    auto end=s.data()+s.size();
    auto rc=std::from_chars(s.data(),end,id);
    require(rc.ec==std::errc{} && rc.ptr==end && id,"invalid series cid");
    return std::to_string(id);
}
Series metadata(const fs::path &manifest) {
    require(local_regular(manifest) && fs::file_size(manifest)<=2*1024*1024,"invalid series file");
    std::ifstream input(manifest,std::ios::binary);
    if(!input) throw std::runtime_error("cannot read series file");
    std::array<std::unordered_set<std::string>,40> keys;
    auto cb=[&](int depth,Json::parse_event_t ev,Json &v) {
        require(depth>=0 && depth<37,"series nesting limit");
        if(ev==Json::parse_event_t::object_start) keys[depth].clear();
        if(ev==Json::parse_event_t::key)
            require(depth && keys[depth-1].insert(v.get<std::string>()).second,"duplicate series JSON key");
        return true;
    };
    auto doc=Json::parse(input,cb);
    require(doc.at("format_version").is_number_integer() && doc.at("format_version")==1,
            "unsupported series format");
    Series s;
    s.folder=manifest.parent_path();
    s.bvid=doc.at("bvid").get<std::string>();
    require(valid_bvid(s.bvid),"invalid series BV identifier");
    s.title=useful_title(doc.at("title"));
    if(doc.contains("default_scale")) {
        auto &v=doc.at("default_scale");
        require(v.is_number() && desktop_scale(v.get<double>()),"invalid series default_scale");
        s.default_scale=v.get<double>();
    }
    if(doc.contains("auto_mark_allowed")) {
        require(doc.at("auto_mark_allowed").is_boolean(),"invalid auto_mark_allowed");
        s.auto_mark_allowed=doc.at("auto_mark_allowed").get<bool>();
    }
    const auto review=doc.value("review_status","");
    if(doc.contains("auto_mark_requires_opt_in")) {
        require(doc.at("auto_mark_requires_opt_in").is_boolean(),"invalid auto_mark_requires_opt_in");
        s.auto_mark_requires_opt_in=doc.at("auto_mark_requires_opt_in").get<bool>();
    }
    if(review=="anchor_verified_v3") {
        s.anchor_opt_in_requested=s.auto_mark_requires_opt_in &&
            doc.contains("auto_mark_allowed") && s.auto_mark_allowed &&
            doc.value("evidence","")=="v3_supplied_video_routes_anchor_checked";
        s.auto_mark_allowed=false; // pending actual map + complete route identity
    }
    if(review=="unreviewed") s.auto_mark_allowed=false;
    s.review_opt_in=review=="reviewed" && doc.contains("auto_mark_allowed") && s.auto_mark_allowed;
    if(doc.contains("map") && !doc.at("map").is_null()) {
        s.map=doc.at("map").get<std::string>();
        require(s.map.empty() || basename_ok(s.map,".gmap"),"invalid series map basename");
    }
    if(doc.contains("map_sha256") && !doc.at("map_sha256").is_null()) {
        s.map_sha256=doc.at("map_sha256").get<std::string>();
        require(s.map_sha256.empty() || (s.map_sha256.size()==64 &&
            std::all_of(s.map_sha256.begin(),s.map_sha256.end(),[](unsigned char c) {
                return (c>='0' && c<='9') || (c>='a' && c<='f');})),"invalid series map SHA-256");
    }
    auto &parts=doc.at("parts");
    require(parts.is_array() && !parts.empty() && parts.size()<=256,"series part limit");
    std::set<int> seen;
    std::set<std::string> names;
    std::vector<fs::path> linked;
    for(auto &o:parts) {
        SeriesPart p;
        auto &part=o.at("part");
        require(part.is_number_unsigned() && part>=1 && part<=INT32_MAX,"invalid part number");
        p.number=part.get<int>();
        require(seen.insert(p.number).second,"duplicate series part");
        p.title=useful_title(o.at("title"));
        if(o.contains("cid")) p.cid=decimal(o.at("cid"));
        p.role=o.at("role").get<std::string>();
        require(p.role=="main" || p.role=="correction" || p.role=="summary","invalid part role");
        if(!o.at("route").is_null()) {
            p.file=o.at("route").get<std::string>();
            require(basename_ok(p.file),"series route must be a portable .groute basename");
            require(names.insert(folded(p.file)).second,"duplicate series route path");
            auto path=s.folder/path_of(p.file);
            if(local_regular(path)) {
                for(auto &other:linked)
                    require(!fs::equivalent(path,other),"aliased series route file");
                linked.push_back(path);
            }
        } else p.reason="no compiled route";
        s.parts.push_back(std::move(p));
    }
    return s;
}
struct Budget {
    std::uint64_t bytes{},nodes{},objects{};
    void charge(const fs::path &path) {
        bytes+=fs::file_size(path);
        require(bytes<=2ull*1024*1024*1024,"aggregate series archive limit");
    }
    void add(const Route &r) {
        nodes+=r.waypoints.size(); objects+=r.points.size();
        require(nodes<=1000000 && objects<=65536,"aggregate series point limit");
    }
};
void finish(Series &s,const std::string &selected) {
    std::sort(s.parts.begin(),s.parts.end(),[](auto &a,auto &b){return a.number<b.number;});
    for(auto &p:s.parts) {
        if(!selected.empty() && p.file==selected) s.requested=int(&p-s.parts.data());
        if(p.title.empty()) p.title=p.file.empty()?"分集":p.file.substr(0,p.file.size()-7);
        if(!p.route) continue;
        auto &r=*p.route;
        if(!r.bvid.empty())
            require(r.bvid==s.bvid && r.part==p.number,"embedded series identity disagrees with manifest");
        p.progress_key=r.key;
        if(!s.bvid.empty() && r.bvid.empty()) {
            // Legacy manifests may be byte-identical in two different P's.
            std::string key=s.bvid+":"+std::to_string(p.number)+":"+r.key;
            detail::Sha256 hash;
            hash.update({reinterpret_cast<const unsigned char*>(key.data()),key.size()});
            p.progress_key=hash.finish();
        }
    }
    if(!selected.empty())
        require(s.requested>=0 && s.parts[s.requested].route,"selected route is missing or invalid");
}
Series linked(Series s,const std::string &selected) {
    Budget budget;
    for(auto &p:s.parts) {
        if(p.metadata_only()) continue;
        auto path=s.folder/path_of(p.file);
        if(!local_regular(path)) {p.reason="missing or not a local regular file"; continue;}
        budget.charge(path);
        try {p.route=std::make_unique<Route>(load_route(path));}
        catch(const std::exception &e) {p.reason=e.what();continue;}
        budget.add(*p.route);
    }
    finish(s,selected);
    return s;
}
} // namespace

Series load_series(const std::filesystem::path &entry) {
    auto path=fs::absolute(entry).lexically_normal();
    if(path.extension()==".json") {
        auto s=metadata(path);
        s.explicit_manifest=true;
        return linked(std::move(s),{});
    }
    auto selected=bytes(path.filename());
    auto sidecar=path.parent_path()/"series.json";
    if(local_regular(sidecar)) {
        auto s=metadata(sidecar);
        for(auto &p:s.parts) if(p.file==selected) return linked(std::move(s),selected);
    }
    Series s;
    s.folder=path.parent_path();
    auto r=std::make_unique<Route>(load_route(path));
    s.bvid=r->bvid;s.title=r->title;
    std::set<int> seen;
    Budget budget;
    auto push=[&](std::unique_ptr<Route> route,std::string file) {
        budget.add(*route);
        SeriesPart p;
        p.number=route->part?route->part:1;
        require(seen.insert(p.number).second,"duplicate embedded series part");
        p.title=route->title;p.file=std::move(file);p.route=std::move(route);
        s.parts.push_back(std::move(p));
    };
    push(std::move(r),selected);
    if(!s.bvid.empty()) {
        // Discovery uses explicit embedded identifiers, never P-like names.
        int entries=0,archives=0;
        for(auto &candidate:fs::directory_iterator(s.folder)) {
            require(++entries<=10000,"directory too large for discovery; use series.json");
            auto name=bytes(candidate.path().filename());
            if(name==selected || !basename_ok(name) || !local_regular(candidate.path())) continue;
            require(++archives<256,"too many sibling archives; use series.json");
            budget.charge(candidate.path());
            std::unique_ptr<Route> other;
            try {other=std::make_unique<Route>(load_route(candidate.path()));}
            catch(const std::exception &) {continue;}
            if(other->bvid==s.bvid) push(std::move(other),name);
        }
    }
    finish(s,selected);
    return s;
}
int Series::first_route() const {
    if(requested>=0) return requested;
    for(int i=0;i<int(parts.size());++i)
        if(parts[i].route && !parts[i].route->points.empty()) return i;
    for(int i=0;i<int(parts.size());++i) if(parts[i].route) return i;
    return -1;
}
int Series::find(int n) const {
    for(int i=0;i<int(parts.size());++i) if(parts[i].number==n) return i;
    return -1;
}
std::string Series::verify(const std::filesystem::path &path,const gt_map_info &info,
                           bool digest,bool hashed_default) {
    std::string sha;
    if(!map.empty()) require(bytes(path.filename())==map,"series map filename mismatch");
    if(digest || !map_sha256.empty()) {
        sha=detail::file_sha256(path);
        require(map_sha256.empty() || sha==map_sha256,"series map SHA-256 mismatch");
    }
    require(std::isfinite(info.pixels_per_meter) && info.pixels_per_meter>0,"invalid map scale");
    for(auto &p:parts) if(p.route) {
        p.verified=false;p.reason.clear();
        try {
            // Only allow the published fallback filename when the route hash
            // proves it is byte for byte the intended map. No path is opened
            // under the route's old name in this branch.
            if(hashed_default && map.empty() && path.filename()=="snezhnaya_7_0.gmap" &&
               !sha.empty() && p.route->map_sha256==sha)
                validate_geometry(*p.route,path_of(p.route->map),info);
            else validate_geometry(*p.route,path,info);
            if(!p.route->map_sha256.empty()) {
                if(sha.empty()) sha=detail::file_sha256(path);
                require(p.route->map_sha256==sha,"route map SHA-256 mismatch");
            }
            p.verified=true;
        } catch(const std::exception &e) {p.reason=e.what();}
    }
    return sha;
}
} // namespace tg

