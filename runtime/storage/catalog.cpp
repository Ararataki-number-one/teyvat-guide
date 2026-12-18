#include "catalog.hpp"
#include "config.hpp"
#include "anchor_policy.hpp"
#include "sha256.hpp"
#include "app/series_navigation.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>

namespace tg {
namespace {
namespace fs=std::filesystem;
using Json=nlohmann::json;
constexpr std::string_view demo_bv="BV1xx0000000";
constexpr std::string_view real_bv="BV1BMgj6MEz4";
// R5 and V3 share this atlas. Neither a filename nor a "reviewed" string
// can promote the original R5 routes to the separately checked V3 set.
constexpr std::string_view supplied_atlas_sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
constexpr std::string_view demo_sha="af640220000cfe6312d4681758da377024df36c03ab6ad03614fb15199054ac3";
// SHA256 of the concatenated ASCII lowercase SHA256(route.json) keys,
// ascending P02..P29. Route keys cover the compiled points and polylines.
std::string pinned_anchor_scope(const Series &s,const std::string &verified_sha) {
    if(!s.anchor_opt_in_requested || !s.auto_mark_requires_opt_in ||
       s.bvid!=real_bv || verified_sha!=supplied_atlas_sha || s.map_sha256!=verified_sha ||
       s.map!="snezhnaya_7_0.gmap" || s.parts.size()!=31)
        return {};
    detail::Sha256 keys;
    for(int n=1;n<=31;++n) {
        const auto &p=s.parts[n-1]; // load_series sorts and rejects duplicates.
        if(p.number!=n) return {};
        if(n==1 || n>=30) {
            if(!p.metadata_only()) return {};
            continue;
        }
        if(!p.available() || p.route->bvid!=real_bv || p.route->part!=n ||
           p.route->map_sha256!=verified_sha || p.route->key.size()!=64) return {};
        const auto &key=p.route->key;
        keys.update({reinterpret_cast<const unsigned char*>(key.data()),key.size()});
    }
    const auto digest=keys.finish();
    return pinned_set(digest,s.default_scale)?digest:std::string{};
}
void check(bool ok,const char *why) {if(!ok) throw std::invalid_argument(why);}
bool present(const fs::path &path) {
    // The throwing overload distinguishes absent from inaccessible. A broken
    // symlink is a broken package, not a reason to pick a different series.
    return fs::symlink_status(path).type()!=fs::file_type::not_found;
}
bool same(const fs::path &a,const fs::path &b) {
    if(a.empty() || b.empty()) return false;
    std::error_code ec;
    if(fs::equivalent(a,b,ec) && !ec) return true;
    const auto u=fs::absolute(a).lexically_normal(),v=fs::absolute(b).lexically_normal();
#ifdef _WIN32
    return !_wcsicmp(u.c_str(),v.c_str());
#else
    return u==v;
#endif
}
fs::path file(const std::string &name) {return fs::path(reinterpret_cast<const char8_t*>(name.c_str()));}
int selected(const Series &s,int number) {
    auto i=s.find(number);
    if(i<0) throw std::invalid_argument("系列中没有 P"+std::to_string(number)+"。请在启动页选择现有分集。");
    if(s.requested>=0 && s.requested!=i)
        throw std::invalid_argument("--part 与指定的 .groute 不一致。");
    return i;
}
// Token for the exact scope offered by a reset dialog, not an authorization
// secret. Include immutable sidecar data, route versions and persisted pin
// generations (including pending/obsolete rows) so an ABA edit invalidates it.
std::string official_revision(const Series &s,const std::vector<Point> &pins,const PinRows &rows) {
    detail::Sha256 h;
    auto field=[&](const Json &j) {
        auto bytes=j.dump();bytes+='\n';
        h.update({reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()});
    };
    field({"official-v1",s.bvid,s.verified_map_sha256});
    for(const auto &part:s.parts) field({part.number,part.progress_key,part.available()});
    for(const auto &p:pins) field({p.id,p.kind,p.x,p.y,p.layer,p.label});
    for(const auto &[id,row]:rows) field({id,row.state,row.updated_at});
    return h.finish();
}
void require_available(const SeriesPart &p) {
    if(!p.available())
        throw std::invalid_argument("P"+std::to_string(p.number)+" 暂不可用："+p.reason+"。请先检查该集路线和地图。");
}
}
void resolve_package(PackageRequest &r,const fs::path &exe_dir,const fs::path &local_dir,bool allow_auto_demo) {
    const bool reset=r.action==CatalogAction::reset_official;
    check(reset || (r.expected_map.empty() && r.expected_bvid.empty() && r.expected_official_revision.empty()),
          "reset confirmation is only valid for official reset");
    check(!reset || (!r.demo && !r.route.empty() && !r.part && r.expected_route.empty()),
          "重置官方点位必须明确选择正式系列。");
    check(r.expected_route.empty() || r.mutates(),"--expect-route requires a progress edit");
    check(!r.pinned_edit() || !r.expected_route.empty(),"请刷新手账并核对该集后再修改。");
    const auto real=exe_dir/"data"/"snezhnaya_7_0"/"series.json";
    const auto demo=demo_files(exe_dir,local_dir,{},{});
    const auto live=local_dir/"progress.sqlite";
    if(!r.demo && r.route.empty()) {
        if(r.mutates())
            throw std::invalid_argument("修改手账必须明确选择 --series 或 --demo。");
        if(present(real)) r.route=real;
        else {
            auto dir=real.parent_path();
            if(present(dir)) {
                check(fs::is_directory(fs::symlink_status(dir)),"正式数据目录无效。");
                for(const auto &entry:fs::directory_iterator(dir)) {
                    auto ext=entry.path().extension();
                    check(ext!=".groute" && ext!=".gmap","发现正式路线或地图，但缺少 series.json。请先修复正式数据包。");
                }
            }
            check(allow_auto_demo && !r.part && r.map.empty() && r.progress.empty(),
                  "尚未安装正式路线。请先学习目标分集，或明确选择 --demo 体验合成演示。");
            r.demo=true;
        }
    }
    if(r.demo) {
        check(r.route.empty() && r.map.empty(),"--demo 不能和正式路线或地图混用。");
        r.route=demo.route;r.progress=demo.progress; // ignore any live --progress override
        check(!same(r.progress,live),"演示和正式进度文件不能指向同一文件。");
    } else {
        check(!same(r.route,demo.route),"演示路线必须使用 --demo，不能写入正式进度。");
        r.bundled_real=same(r.route,real);
        if(r.progress.empty()) r.progress=live;
        check(!same(r.progress,demo.progress),"正式进度不能写入演示数据库。");
    }
    check(fs::is_regular_file(fs::symlink_status(r.route)),
          "找不到可用的路线文件。请保留程序旁的 data 或 demo 完整目录。");
    if(present(r.progress))
        check(fs::is_regular_file(fs::symlink_status(r.progress)),"进度数据库必须是本地常规文件。");
}
Series open_catalog(PackageRequest &r,gt_map_info &info,double scale,double rotation,int layer) {
    auto s=load_series(r.route);
    check(r.demo==(s.bvid==demo_bv),"合成演示与正式路线不匹配。请检查当前数据包。");
    // Applies also to metadata-only status, --route and inferred siblings.
    s.auto_mark_allowed=false; // No manifest flag is proof of route identity.
    check(!r.bundled_real || s.bvid==real_bv,"正式数据包的系列 BV 不匹配。");
    int wanted=-1;
    if(r.part) {
        wanted=selected(s,r.part);
        if(!s.parts[wanted].route) require_available(s.parts[wanted]);
        if(!r.command()) s.requested=wanted;
    }
    int first=wanted>=0?wanted:s.first_route();
    if(first<0) {
        if(r.action==CatalogAction::status) return s; // metadata only: zero verified points
        throw std::invalid_argument("该系列还没有可用路线。请先学习并校对分集，再开始引导。");
    }
    bool hashed_default=false;
    if(r.map.empty()) {
        auto name=s.map.empty()?s.parts[first].route->map:s.map;
        r.map=s.folder/file(name);
        if(!present(r.map) && !r.demo && s.map.empty()) {
            r.map=s.folder/"snezhnaya_7_0.gmap";hashed_default=true;
        }
    }
    check(fs::is_regular_file(fs::symlink_status(r.map)),
          "缺少路线指定的地图。请把对应的 .gmap 放在分集目录中。");
    check(!same(r.progress,r.map) && !same(r.progress,r.route),"进度文件不能指向地图或路线。");
    auto utf=r.map.u8string();
    std::unique_ptr<gt_tracker,decltype(&gt_close)> tracker(
        gt_open(reinterpret_cast<const char*>(utf.c_str())),gt_close);
    if(!tracker || gt_configure(tracker.get(),scale,rotation,layer) || gt_info(tracker.get(),&info))
        throw std::runtime_error(std::string("地图读取失败：")+gt_last_error());
    auto sha=s.verify(r.map,info,true,hashed_default);
    s.verified_map_sha256=sha;r.verified_map_info=info;
    if(s.bvid==real_bv || sha==supplied_atlas_sha) {
        s.auto_scope=pinned_anchor_scope(s,sha);
        s.auto_mark_allowed=!s.auto_scope.empty();
        if(s.bvid==real_bv && sha==supplied_atlas_sha && !s.default_scale) s.default_scale=1.43;
    }
    check(r.demo==(sha==demo_sha),"演示地图不可用于正式数据，正式地图也不可用于演示。");
    if(wanted>=0) require_available(s.parts[wanted]);
    if(s.requested>=0) require_available(s.parts[s.requested]);
    if(r.action!=CatalogAction::status)
        check(std::any_of(s.parts.begin(),s.parts.end(),[](const auto &p){return p.available();}),
              "没有通过地图校验的分集。请检查路线包、地图及 SHA-256。");
    return s;
}

std::string catalog_command(const PackageRequest &r,const Series &s,bool prefer_sqlite) {
    check(r.command(),"missing catalog command");
    int target=r.part?selected(s,r.part):-1;
    if(target>=0) require_available(s.parts[target]);
    const bool reset=r.action==CatalogAction::reset_official;
    if((r.mutates() && !reset) || r.action==CatalogAction::list)
        check(target>=0,"choose a verified part");
    auto markable=[&](const SeriesPart &p) {
        return p.available() && !p.route->points.empty() && (!s.map_sha256.empty() || !p.route->map_sha256.empty());
    };
    if(r.mutates() && !reset) {
        check(!r.pinned_edit() || !r.expected_route.empty(),"请重新核对路线。");
        check(r.expected_route.empty() || r.expected_route==s.parts[target].progress_key,
              "路线已更新。请刷新分集列表，核对目标后重新确认。");
        check(markable(s.parts[target]),"此分集没有目标，或缺少能验证地图的 SHA-256。");
        if(r.action==CatalogAction::item)
            check(r.ordinal>=1 && r.ordinal<=int(s.parts[target].route->points.size()) &&
                  r.value>=0 && r.value<=2,"无效的收集点或进度。");
    }
    std::vector<Point> pins;bool invalid=false;
    if(r.action!=CatalogAction::list && !r.demo && r.verified_map_info.width) {
        try {pins=load_official_collectibles(s,r.verified_map_info);}
        catch(const std::exception &) {invalid=true;}
    }
    if(reset) {
        check(!r.demo && !r.part && r.expected_route.empty() && !pins.empty() && !s.verified_map_sha256.empty() &&
              s.map_sha256==s.verified_map_sha256 && s.explicit_manifest && !s.bvid.empty(),
              "没有通过地图校验的正式系列或官方点位文件；未执行重置。");
        check((r.expected_map.empty() || r.expected_map==s.verified_map_sha256) &&
              (r.expected_bvid.empty() || r.expected_bvid==s.bvid),"地图或系列已改变，请刷新后重新确认。");
    }
    std::unique_ptr<SeriesNavigation> session;
    if(std::any_of(s.parts.begin(),s.parts.end(),[](const auto &p){return p.available();}))
        session=std::make_unique<SeriesNavigation>(s,r.progress,prefer_sqlite,false,
            r.query()?Progress::Access::read_only:Progress::Access::update);
    if(session && !r.demo && r.mutates()) session->enable_automatic_backups(true);
    Json out={{"version",1},{"demo",r.demo},{"bvid",s.bvid},
              {"auto_mark_allowed",!r.demo && s.auto_mark_allowed},{"auto_scope",s.auto_scope},
              {"saved_auto_mode",r.saved_auto_for_status},
              {"auto_mark_requires_opt_in",s.auto_mark_requires_opt_in},
              {"default_scale",r.demo?1.:preferred_scale(0,0,s.default_scale)}};
    // Every command that returns the catalog uses the same shape, including
    // route edits. An older launcher may reuse the edit reply as fresh status.
    if(r.action!=CatalogAction::list) {
        out["map_sha256"]=s.verified_map_sha256;
        if(invalid) out["official_invalid"]=true;
        if(session) session->bind_official(pins);
        if(reset) {
            check(bool(session),"无可验证路线，未执行重置。");
            check(r.expected_official_revision.empty() ||
                  r.expected_official_revision==official_revision(s,pins,session->official_snapshot()),
                  "官方点位或进度已改变，请刷新并重新确认。");
            out["cleared"]=session->clear_official();out["reset_official"]=true;
        }
        out["official_revision"]=session && !pins.empty()?official_revision(s,pins,session->official_snapshot()):"";
        auto &categories=out["official_categories"]=Json::object();
        if(session) for(const auto &p:pins) {
            if(!categories.contains(p.kind)) categories[p.kind]={{"total",0},{"completed",0},{"remaining",0}};
            auto &c=categories[p.kind];
            ++c.at("total").get_ref<Json::number_integer_t&>();
            ++c.at(session->official_state(p.id)?"completed":"remaining").get_ref<Json::number_integer_t&>();
        }
        out["official_total"]=pins.size();out["official_completed"]=session?session->official_count():0;
        out["official_completed_ids"]=session?session->official_completed():std::vector<PinId>{};
    }
    if(r.action==CatalogAction::list) {
        auto &p=s.parts[target];
        auto nav=session->at(target);
        auto &items=out["items"]=Json::array();
        out["number"]=p.number;out["route_key"]=p.progress_key;
        for(std::size_t i=0;i<p.route->points.size();++i) {
            auto &point=p.route->points[i];
            auto status=nav->state(int(i));
            items.push_back({{"ordinal",i+1},{"id",point.id},{"kind",point.kind},{"label",point.label},
                {"segment",point.segment},{"sequence",point.seq},{"hint",point.hint},{"status",status},{"time",point.t},
                {"thumbnail",point.thumbnail},{"has_thumbnail",!point.thumbnail.empty()},
                {"state",status==1?"completed":status==2?"skipped":"pending"}});
            // Keep archive paths between native code and the local launcher.
            // The browser receives only the display label, segment and kind.
            if(auto tp=p.route->teleport_for(point.segment);tp && tp->same_space(point))
                items.back()["teleport"]={{"kind",tp->kind},{"label",tp->label},{"thumbnail",tp->thumbnail}};
        }
    } else {
        if(r.action==CatalogAction::complete || r.action==CatalogAction::reset)
            check(session->bulk(target,r.action==CatalogAction::complete),"分集未能写入。");
        if(r.action==CatalogAction::item)
            check(session->set_item(target,r.ordinal,r.value),"收集点未能写入。");
        out["title"]=s.title;out["current"]=session?session->startup_number():0;
        auto &parts=out["parts"]=Json::array();
        for(std::size_t i=0;i<s.parts.size();++i) {
            const auto &p=s.parts[i];
            auto nav=session?session->at(int(i)):nullptr;
            parts.push_back({{"number",p.number},{"title",p.title},{"available",bool(nav)},{"markable",markable(p)},
                {"reason",p.reason},{"route_key",nav?p.progress_key:""},{"total",nav?p.route->points.size():0},{"completed",nav?nav->completed():0},
                {"remaining",nav?nav->remaining():0},{"skipped",nav?nav->skipped():0}});
        }
    }
    return out.dump(-1,' ',false,Json::error_handler_t::replace);
}
} // namespace tg
