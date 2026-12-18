#include "vault.hpp"
#include "sha256.hpp"
#include "../kinds.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_set>
namespace tg {
namespace {
using Json=nlohmann::json;
namespace fs=std::filesystem;
void require(bool ok,const char *why) {if(!ok) throw std::runtime_error(why);}
bool hex(const std::string &s) {
    return s.size()==64 && s.find_first_not_of("0123456789abcdef")==s.npos;
}
bool identifier(const std::string &s) {
    return !s.empty() && s.size()<=64 &&
        s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==s.npos;
}
std::string digest(const Json &j) {
    auto bytes=j.dump();
    detail::Sha256 h;
    h.update({reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()});
    return h.finish();
}
Json strict(const std::string &raw) {
    std::array<std::unordered_set<std::string>,12> keys;
    std::size_t events=0;
    auto check=[&](int depth,Json::parse_event_t type,Json &val) {
        require(depth>=0 && depth<int(keys.size()) && ++events<2000000,"progress JSON too complex");
        if(type==Json::parse_event_t::object_start) keys[depth].clear();
        if(type==Json::parse_event_t::key)
            require(depth>0 && keys[depth-1].insert(val.get<std::string>()).second,"duplicate progress key");
        return true;
    };
    return Json::parse(raw,check);
}
int number(const Json &n,int lo,int hi) {
    require(n.is_number_unsigned() && n>=lo && n<=hi,"invalid progress number");
    return n.get<int>();
}
// v1: route-only. v2: same routes plus signed, atlas-qualified manual pin
// records. Validate every row before committing even a single route change.
PinRows decode_pins(const Json &group) {
    auto &map=group.at("map_sha256");
    auto &rows=group.at("rows");
    require(group.is_object() && group.size()==2 && map.is_string() &&
            (hex(map.get<std::string>()) || (map=="" && rows.empty())) &&
            rows.is_array() && rows.size()<=65536,"invalid official backup atlas");
    PinRows out;
    for(auto &p:rows) {
        auto &id=p.at("pin_id"),&time=p.at("updated_at");
        require(p.is_object() && p.size()==3 && id.is_number_unsigned() && id>0 && id<=max_pin_id &&
                time.is_number_unsigned() && time<max_pin_id,"invalid official backup row");
        require(out.emplace(id.get<PinId>(),PinEntry{number(p.at("state"),0,1),time.get<std::int64_t>()}).second,
                "duplicate official pin ID in backup");
    }
    return out;
}
Json verified_backup(const fs::path &file) {
    require(fs::is_regular_file(fs::symlink_status(file)) && fs::file_size(file)<=32*1024*1024,
            "backup must be a regular JSON file <=32 MiB");
    std::ifstream in(file,std::ios::binary);
    std::error_code ec;
    auto count=fs::file_size(file,ec);
    require(!ec && count<=32*1024*1024,"backup changed during read");
    std::string raw(static_cast<std::size_t>(count),0);
    require(raw.size()<=32*1024*1024 && in.read(raw.data(),std::streamsize(raw.size())) &&
            in.peek()==std::char_traits<char>::eof(),"incomplete or changing progress backup");
    auto root=strict(raw);
    auto &body=root.at("payload");
    require(root.is_object() && root.size()==2 && root.at("sha256")==digest(body),
            "progress SHA-256 mismatch");
    auto &parts=body.at("parts");
    auto version=number(body.at("format_version"),1,2);
    require(body.is_object() && body.size()==(version==1?3u:4u) && body.at("format")=="TeyvatGuide.progress" &&
            parts.is_array() && !parts.empty() && parts.size()<=256,"invalid backup format");
    if(version==2) (void)decode_pins(body.at("official_progress"));
    return std::move(body);
}
struct Source {
    int part{};
    std::string key,bvid,map;
    std::vector<Point> points;
    std::vector<int> states;
    std::string scope() const {return bvid+":"+std::to_string(part)+":"+map;}
};
Json snapshot_page(const Series &s,int i,const Progress::States *states) {
    auto &p=s.parts.at(i);
    Json points=Json::array();
    for(auto &a:p.route->points)
        points.push_back({{"id",a.id},{"kind",a.kind},{"seq",a.seq},{"x",a.x},{"y",a.y},
            {"layer",a.layer},{"realm",int(a.realm)},{"realm_index",a.realm_index},
            {"state",states && states->contains(a.id)?states->at(a.id):0}});
    return {{"bvid",s.bvid},{"part",p.number},{"route_key",p.progress_key},
            {"map_sha256",p.route->map_sha256},{"points",std::move(points)}};
}
Source decode(const Json &j) {
    require(j.is_object() && j.size()==5,"invalid backup part");
    Source v;
    v.bvid=j.at("bvid").get<std::string>();v.part=number(j.at("part"),1,INT32_MAX);
    v.key=j.at("route_key").get<std::string>();v.map=j.at("map_sha256").get<std::string>();
    require((v.bvid.empty() || valid_bvid(v.bvid)) && hex(v.key) &&
            (v.map.empty() || hex(v.map)),"invalid progress identity");
    auto &points=j.at("points");
    require(points.is_array() && points.size()<=4096,"progress point limit");
    std::set<std::string> ids;
    for(auto &p:points) {
        require(p.is_object() && p.size()==9,"invalid progress row");
        Point a;
        a.id=p.at("id").get<std::string>();a.kind=p.at("kind").get<std::string>();
        require(identifier(a.id) && ids.insert(a.id).second && kind_of(a.kind)!=Kind::unknown,
                "invalid or duplicate backup ID/kind");
        a.seq=number(p.at("seq"),0,99999);a.x=p.at("x").get<double>();a.y=p.at("y").get<double>();
        require(std::isfinite(a.x) && std::isfinite(a.y) && a.x>=0 && a.y>=0 &&
            a.x<65536 && a.y<65536,"invalid progress coordinates");
        a.layer=number(p.at("layer"),0,63);a.realm=Realm(number(p.at("realm"),0,1));
        a.realm_index=number(p.at("realm_index"),0,5);
        require(!a.realm_index || a.realm==Realm::shadow_realm,"invalid backup realm");
        v.points.push_back(std::move(a));v.states.push_back(number(p.at("state"),0,2));
    }
    return v;
}
void validate(const Series &s,const Bindings &pages) {
    require(pages.size()==s.parts.size(),"invalid progress bindings");
    for(std::size_t i=0;i<pages.size();++i) {
        auto &part=s.parts[i];
        require(part.available()==bool(pages[i]) && (!pages[i] || pages[i]->key()==part.progress_key),
                "invalid progress binding");
    }
}
bool compatible(const Point &a,const Point &b) {
    return a.kind==b.kind && a.same_space(b) && (!a.seq || !b.seq || a.seq==b.seq);
}
bool close(const Point &a,const Point &b) {
    double x=a.x-b.x,y=a.y-b.y;
    return x*x+y*y<225.; // strict physical map pixels, not metres
}
bool ordinal(const std::string &id) {
    auto i=id.find_first_of("0123456789");
    return i!=id.npos && id.find_first_not_of("0123456789",i)==id.npos;
}
struct Index {
    const std::vector<Point> &points;
    std::map<std::string,int> ids;
    std::map<std::pair<std::string,int>,int> seq;
    std::map<std::pair<int,int>,std::vector<int>> cells;
    explicit Index(const std::vector<Point> &list):points(list) {
        for(int i=0;i<int(list.size());++i) {
            auto &p=list[i];ids.emplace(p.id,i);
            if(p.seq) {
                auto [it,ok]=seq.emplace(std::pair(p.kind,p.seq),i);
                if(!ok) it->second=-2; // duplicate reviewed number
            }
            cells[{int(p.x/15),int(p.y/15)}].push_back(i);
        }
    }
    int numbered(const Point &p) const {
        auto hit=seq.find({p.kind,p.seq});
        return hit==seq.end()?-1:hit->second;
    }
    int near(const Point &p) const {
        int hit=-1;
        for(int u=-1;u<=1;++u) for(int v=-1;v<=1;++v) {
            auto cell=cells.find({int(p.x/15)+u,int(p.y/15)+v});
            if(cell==cells.end()) continue;
            for(int j:cell->second) if(compatible(p,points[j]) && close(p,points[j])) {
                if(hit!=-1) return -2; // even unequal distances can be ambiguous in a cluster
                hit=j;
            }
        }
        return hit;
    }
};
void plan(const Source &src,const SeriesPart &dest,Progress::Edit &edit,MigrationReport &out) {
    const auto &now=dest.route->points;
    const bool same=src.key==dest.progress_key;
    require(src.map==dest.route->map_sha256,"progress map mismatch");
    require(same || (!src.map.empty() && !src.bvid.empty()),"unverified progress version");
    if(same) require(src.points.size()==now.size(),"route and backup disagree on point count");
    struct Candidate {int index{-1},method{};bool conflict{};};
    std::vector<Candidate> candidates(src.points.size());
    std::vector<int> claims(now.size());
    Index from(src.points),to(now);
    for(int i=0;i<int(src.points.size());++i) {
        auto &a=src.points[i];auto &c=candidates[i];
        if(same) {
            auto &b=now[i];
            require(a.id==b.id && a.kind==b.kind && a.seq==b.seq && a.x==b.x && a.y==b.y &&
                    a.same_space(b),"route identity does not match backup contents");
            c={i,1};
        } else {
            auto exact=to.ids.find(a.id);
            int n=to.numbered(a);
            if(a.seq && (n==-2 || from.numbered(a)==-2)) {c.conflict=true;continue;}
            auto mutually_near=[&](int j) {return to.near(a)==j && from.near(now[j])==i;};
            if(exact!=to.ids.end()) {
                int j=exact->second;auto &b=now[j];
                // Exact identity is preferred, but an ordinal generated by a
                // relearn is NOT a stable identity. Geometry or a reviewed
                // number must corroborate it. Never trade off layer/realm.
                if(compatible(a,b) && close(a,b) && (n<0 || n==j) &&
                   (!ordinal(a.id) || n==j || mutually_near(j))) c={j,1};
                else if(n>=0 && n!=j && ordinal(a.id) && compatible(a,now[n])) c={n,2};
                else {c.conflict=true;continue;}
            } else if(n>=0) {
                if(compatible(a,now[n])) c={n,2};else {c.conflict=true;continue;}
            } else {
                int j=to.near(a);
                if(j>=0 && mutually_near(j)) c={j,3};
                else {c.conflict=j!=-1;continue;}
            }
        }
        if(!same && now[c.index].seq && to.numbered(now[c.index])==-2) {
            c.conflict=true;continue;
        }
        ++claims[c.index]; // include pending siblings to detect many-to-one collisions
    }
    for(std::size_t i=0;i<candidates.size();++i) {
        auto c=candidates[i];
        int state=src.states[i];if(!state) continue;
        if(c.conflict || (c.index>=0 && claims[c.index]!=1)) {++out.conflicts;continue;}
        if(c.index<0) {++out.unmatched;continue;}
        auto &id=now[c.index].id;
        auto existing=edit.to->state(id);
        if(existing) {
            if(existing==state) ++out.existing;
            else ++out.conflicts; // local mark/skip wins; never downgrade either one
            continue;
        }
        require(edit.additions.emplace(id,state).second,"duplicate destination");
        if(c.method==1) ++out.exact;
        else if(c.method==2) ++out.sequence;
        else ++out.nearby;
    }
}
}
std::string MigrationReport::json() const {
    return Json{{"applied",applied()},{"exact",exact},{"sequence",sequence},{"nearby",nearby},
                {"official",official},{"existing",existing},{"conflicts",conflicts},{"unmatched",unmatched},{"versions",versions}}.dump();
}
MigrationReport register_versions(const Series &s,const Bindings &pages) {
    validate(s,pages);
    MigrationReport report;
    if(s.bvid.empty()) return report;
    std::vector<Progress::Edit> edits;
    for(int i=0;i<int(pages.size());++i) {
        auto db=pages[i];
        if(!db || s.parts[i].route->map_sha256.empty() || db->known()) continue;
        auto &dest=s.parts[i];
        std::string scope=s.bvid+":"+std::to_string(dest.number)+":"+dest.route->map_sha256;
        auto &edit=edits.emplace_back(Progress::Edit{db,{},scope,snapshot_page(s,i,nullptr).dump()});
        auto previous=db->predecessor(scope);
        if(previous.empty()) continue;
        auto src=decode(strict(previous));
        require(src.scope()==scope && src.key!=db->key(),"invalid version receipt");
        Progress old(db->database(),src.key,db->sqlite());
        for(std::size_t j=0;j<src.points.size();++j) src.states[j]=old.state(src.points[j].id);
        plan(src,dest,edit,report);++report.versions;
    }
    Progress::commit(std::move(edits));return report;
}
int export_vault(const Series &s,const Bindings &pages,const fs::path &file) {
    validate(s,pages);
    Json parts=Json::array();
    auto contents=Progress::snapshot(pages,s.verified_map_sha256);
    for(int i=0;i<int(pages.size());++i)
        if(pages[i]) parts.push_back(snapshot_page(s,i,&contents.routes[i]));
    require(!parts.empty(),"no verified pages to export");
    if(fs::exists(file)) {
        // Even a CLI path typo must not destroy config/series/R2 progress
        // JSON. Only a valid backup of this series can be replaced.
        auto old=verified_backup(file);
        if(old.contains("official_progress") && !old["official_progress"]["rows"].empty())
            require(old["official_progress"]["map_sha256"]==s.verified_map_sha256,
                    "existing official backup belongs to a different map");
        for(auto &p:old.at("parts")) {
            auto source=decode(p);
            require(source.bvid==s.bvid && (!s.bvid.empty() || source.key==parts[0].at("route_key").get<std::string>()),
                    "existing file belongs to a different series");
        }
    }
    auto count=int(parts.size());
    Json official={{"map_sha256",s.verified_map_sha256},{"rows",Json::array()}};
    if(!s.verified_map_sha256.empty()) {
        for(auto &[id,row]:contents.pins)
            official["rows"].push_back({{"pin_id",id},{"state",row.state},{"updated_at",row.updated_at}});
    }
    Json body{{"format","TeyvatGuide.progress"},{"format_version",2},{"parts",std::move(parts)},
              {"official_progress",std::move(official)}};
    auto sum=digest(body);
    auto data=Json{{"payload",std::move(body)},{"sha256",sum}}.dump()+"\n";
    require(data.size()<=32*1024*1024,"backup size limit");
    atomic_write(file,data);return count;
}
MigrationReport import_vault(const Series &s,const Bindings &pages,const fs::path &file,
                             const std::unordered_set<PinId> *verified_ids) {
    validate(s,pages);
    auto body=verified_backup(file);
    auto &parts=body.at("parts");
    MigrationReport report;
    std::vector<Progress::Edit> edits;
    std::set<int> seen;
    std::size_t size=0;
    for(auto &part:parts) {
        auto src=decode(part);
        size+=src.points.size();
        require(size<=65536 && seen.insert(src.part).second && src.bvid==s.bvid,"wrong series or duplicate progress part");
        int i=s.find(src.part);
        if(i<0 || !pages[i]) {
            for(int n:src.states) report.unmatched+=(n!=0);
            continue;
        }
        auto &edit=edits.emplace_back(Progress::Edit{pages[i]});
        plan(src,s.parts[i],edit,report);
    }
    require(!edits.empty(),"backup has no available matching parts");
    std::optional<Progress::PinMerge> merge;
    if(body.contains("official_progress")) {
        const auto &group=body.at("official_progress");
        auto rows=decode_pins(group);
        if(!rows.empty()) {
            require(group.at("map_sha256")==s.verified_map_sha256,"official backup map mismatch");
            merge=Progress::PinMerge{s.verified_map_sha256,edits.front().to->pins(s.verified_map_sha256),{}};
            for(const auto &[id,row]:rows) {
                if(!verified_ids || !verified_ids->contains(id)) {++report.unmatched;continue;}
                auto it=merge->before.find(id);
                if(it!=merge->before.end()) {
                    if(it->second.state==row.state) ++report.existing;
                    else ++report.conflicts; // preserve local pending tombstones too
                } else {merge->additions.emplace(id,row);++report.official;}
            }
        }
    }
    Progress::commit(std::move(edits),merge?&*merge:nullptr);return report;
}
} // namespace tg
