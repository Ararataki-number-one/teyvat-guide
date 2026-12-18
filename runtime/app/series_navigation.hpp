#pragma once
#include "navigation.hpp"
#include "storage/series.hpp"
#include "storage/vault.hpp"
#include "storage/auto_backup.hpp"
#include <memory>
#include <unordered_set>
#include "storage/collectibles.hpp"

namespace tg {
// One UI-thread coordinator. Immutable Route objects outlive all capture threads.
// No mutating operations below are reachable from a proximity suggestion.
class SeriesNavigation {
    struct Page {
        std::unique_ptr<Progress> db;
        std::unique_ptr<Navigation> nav;
    };
    const Series &catalog_;
    std::vector<Page> pages_;
    std::string scope_;
    int active_{-1},undo_part_{-1};
    std::uint64_t revision_{};
    MigrationReport migration_;
    auto_backup::Rolling auto_backup_;
    bool may_write_{};
    void backup_after_edit() noexcept {
        auto_backup_.after_mutation([this](const auto &path){backup(path);},atomic_write);
    }
    // Immutable sidecar identity, independent of route/P and never consumed
    // by Navigation, CaptureIntent, F7/F8 or the current-target cursor.
    std::unordered_set<PinId> official_ids_;
    std::string official_map_;
    PinRows pin_rows_;
    int pin_count_{};
    PinId undo_pin_{};
    double undo_pin_since_{};
    void reload_pins() {
        pin_rows_.clear();pin_count_=0;
        if(!official_ids_.empty() && official_map_==catalog_.verified_map_sha256)
            pin_rows_=pages_[active_].db->pins(official_map_);
        for(const auto &[id,row]:pin_rows_)
            pin_count_+=row.state==1 && official_ids_.contains(id);
    }
    bool restored_focus_{};
    Bindings bindings() const {
        Bindings out;out.reserve(pages_.size());
        for(auto &page:pages_) out.push_back(page.db.get());
        return out;
    }
    void refresh() {
        for(auto &page:pages_) if(page.nav) page.nav->refresh();
        undo_part_=-1;undo_pin_=0;reload_pins();++revision_;
    }

    // Distance to uncollected targets and the actual route polyline. Do not
    // bridge teleport gaps or compare positions between different spaces.
    double distance2(int i,const gt_pose &pose,const Waypoint *space,double limit) const {
        auto &route=*catalog_.parts[i].route;
        auto eligible=[&](const Waypoint &p) {
            if(p.layer!=pose.layer) return false;
            if(!space) return p.realm==Realm::normal;
            return p.realm==space->realm && p.realm_index==space->realm_index;
        };
        auto score=[&](double x,double y) {
            double dx=x-pose.x,dy=y-pose.y;
            limit=std::min(limit,dx*dx+dy*dy);
        };
        bool compatible=false;
        for(auto j:pages_[i].nav->pending()) {
            auto &p=route.points[j];
            if(eligible(p)) {score(p.x,p.y);compatible=true;}
        }
        // A completed old segment alone must not suggest a P whose
        // remaining targets are all on another layer or in another realm.
        if(i!=active_ && !compatible) return limit;
        const Waypoint *prev=nullptr;
        for(auto &p:route.waypoints) {
            if(!eligible(p)) {prev=nullptr;continue;}
            score(p.x,p.y);
            if(prev && p.segment==prev->segment && p.same_space(*prev)) {
                double u=p.x-prev->x,v=p.y-prev->y,d=u*u+v*v;
                if(d>1e-12) {
                    double t=std::clamp(((pose.x-prev->x)*u+(pose.y-prev->y)*v)/d,0.,1.);
                    score(prev->x+t*u,prev->y+t*v);
                }
            }
            prev=&p;
        }
        return limit;
    }
public:
    SeriesNavigation(const Series &s,const std::filesystem::path &db,bool prefer_sqlite=true,bool register_identity=true,
                     Progress::Access access=Progress::Access::update)
      :catalog_(s),pages_(s.parts.size()),may_write_(access==Progress::Access::update) {
        for(int i=0;i<int(s.parts.size());++i) {
            auto &part=s.parts[i];
            if(!part.available()) continue;
            auto &page=pages_[i];
            page.db=std::make_unique<Progress>(db,part.progress_key,prefer_sqlite,access);
        }
        if(register_identity) migration_=register_versions(s,bindings());
        for(int i=0;i<int(s.parts.size());++i) {
            auto &page=pages_[i];
            if(!page.db) continue;
            page.nav=std::make_unique<Navigation>(*s.parts[i].route,*page.db);
            if(active_<0 || (!navigation().remaining() && page.nav->remaining())) active_=i;
        }
        if(active_<0) throw std::runtime_error("no compiled route verified for this map");
        if(s.requested>=0) {
            if(!at(s.requested)) throw std::runtime_error("selected route: "+s.parts[s.requested].reason);
            active_=s.requested;
        }
        scope_=s.bvid.empty()?part().progress_key:s.bvid;
        auto cursor=pages_[active_].db->cursor(scope_);
        auto i=s.find(cursor.part);
        // A changed route may reuse p0001. Never transfer its cursor or state.
        if(at(i) && (s.requested<0 || i==s.requested) && cursor.route==s.parts[i].progress_key) {
            active_=i;restored_focus_=true;
            for(int j:navigation().pending()) if(route().points[j].id==cursor.item) {
                navigation().jump(j);break;
            }
        }
    }
    void enable_automatic_backups(bool honor_disk=false) noexcept {
        if(!may_write_) return;
        try {auto_backup_.enable(pages_[active_].db->database(),honor_disk);} catch(...) {}
    }
    const MigrationReport &migration() const {return migration_;}
    int backup(const std::filesystem::path &path) const {return export_vault(catalog_,bindings(),path);}
    MigrationReport restore(const std::filesystem::path &path) {
        auto out=import_vault(catalog_,bindings(),path,&official_ids_);
        if(out.applied()) {refresh();backup_after_edit();}
        return out;
    }
    void bind_official(const std::vector<Point> &verified_pins) {
        const auto &sha=catalog_.verified_map_sha256;
        if(verified_pins.size()>official_pin_limit || (!verified_pins.empty() &&
           (sha.size()!=64 || sha.find_first_not_of("0123456789abcdef")!=sha.npos)))
            throw std::invalid_argument("unverified official atlas");
        std::unordered_set<PinId> ids;
        for(auto &p:verified_pins) {
            auto id=parse_pin_id(p.id);
            if(!id || !ids.insert(id).second) throw std::invalid_argument("invalid official pin ID");
        }
        official_map_=sha;official_ids_=std::move(ids);undo_pin_=0;reload_pins();++revision_;
    }
    int official_state(std::string_view text) const {
        auto id=parse_pin_id(text);
        if(official_map_!=catalog_.verified_map_sha256 || !official_ids_.contains(id)) return 0;
        auto it=pin_rows_.find(id);
        return it!=pin_rows_.end()?it->second.state:0;
    }
    const PinRows &official_snapshot() const noexcept {return pin_rows_;}
    int clear_official() {
        if(official_ids_.empty() || official_map_.empty() || official_map_!=catalog_.verified_map_sha256)
            throw std::invalid_argument("no verified official sidecar");
        const int cleared=pin_count_;
        pages_[active_].db->clear_map_pins(official_map_,pin_rows_);
        pin_rows_.clear();pin_count_=0;undo_pin_=0;++revision_;
        if(cleared) backup_after_edit();
        return cleared;
    }
    int official_count() const noexcept {return pin_count_;}
    std::vector<PinId> official_completed() const {
        std::vector<PinId> out;out.reserve(pin_count_);
        for(auto &[id,row]:pin_rows_) if(row.state && official_ids_.contains(id)) out.push_back(id);
        return out;
    }
    bool toggle_official(std::string_view map,std::string_view pin,int expected,std::uint64_t revision,double now) {
        const auto id=parse_pin_id(pin);
        if(!std::isfinite(now) || revision_!=revision || !id || !official_ids_.contains(id) ||
           map!=official_map_ || map!=catalog_.verified_map_sha256 || expected!=official_state(pin)) return false;
        auto it=pin_rows_.find(id);
        auto row=pages_[active_].db->flip_pin(catalog_.verified_map_sha256,id,it==pin_rows_.end()?
            std::nullopt:std::optional<PinEntry>(it->second));
        pin_rows_[id]=row;pin_count_+=row.state?1:-1;
        undo_pin_=id;undo_pin_since_=now;undo_part_=-1;++revision_;backup_after_edit();return true;
    }
    const Series &series() const {return catalog_;}
    int current() const {return active_;}
    // Report the same startup choice before and after a batch completion,
    // without changing a stored cursor or reopening any progress database.
    int startup_number() const {
        if(restored_focus_ || catalog_.requested>=0) return part().number;
        int first=-1;
        for(int i=0;i<int(pages_.size());++i) if(at(i)) {
            if(first<0) first=i;
            if(at(i)->remaining()) return catalog_.parts[i].number;
        }
        return first<0?0:catalog_.parts[first].number;
    }
    const SeriesPart &part() const {return catalog_.parts[active_];}
    const Route &route() const {return *part().route;}
    const char *backend() const {return pages_[active_].db->backend();}
    const Navigation *at(int i) const {
        return i>=0 && i<int(pages_.size())?pages_[i].nav.get():nullptr;
    }
    const Navigation &navigation() const {return *pages_[active_].nav;}
    Navigation &navigation() {return *pages_[active_].nav;}
    std::uint64_t revision() const {return revision_;}
    // Called separately after a successful edit. A failed cursor save must
    // never turn the already-committed item into another mark on retry.
    void remember() const {
        int j=navigation().index();
        pages_[active_].db->remember(scope_,part().number,j<0?"":route().points[j].id);
    }
    int next_unfinished() const {
        for(int j=1;j<int(pages_.size());++j) {
            int i=(active_+j)%int(pages_.size());
            if(at(i) && at(i)->remaining()) return i;
        }
        return -1;
    }
    int f7_destination(int suggestion) const {
        if(!navigation().cleared() && suggestion!=active_ && at(suggestion) &&
           at(suggestion)->remaining()) return suggestion;
        return next_unfinished();
    }
    int suggest(const Fix &fix,double now,double ppm) const {
        // "Off route" still requires a fresh, independently measured position.
        // No point when lost, on predictions or on a merely same-named map.
        if(pages_.size()<2 || !fix.valid(now) || !std::isfinite(fix.pose.score) || fix.pose.score<.75 ||
           !(ppm>0) || !std::isfinite(ppm) || route().map_sha256.empty()) return -1;
        auto &nav=navigation();
        const Waypoint *space=nav.index()<0?nullptr:&route().points[nav.index()];
        double best=60.*60.*ppm*ppm;
        if(!nav.cleared() && distance2(active_,fix.pose,space,best)<best) return -1;
        int candidate=-1;
        for(int i=0;i<int(pages_.size());++i) {
            auto p=at(i);
            if(i==active_ || !p || !p->remaining() ||
               catalog_.parts[i].route->map_sha256!=route().map_sha256) continue;
            double d=distance2(i,fix.pose,space,best);
            if(d<best) {best=d;candidate=i;}
        }
        return candidate;
    }
    bool select(int i) {
        if(!at(i)) return false;
        active_=i;++revision_;
        if(navigation().index()<0 && navigation().remaining()) navigation().step(+1);
        return true;
    }
    bool jump(int i) {
        if(!navigation().jump(i)) return false;
        ++revision_;return true;
    }
    bool step(int delta) {
        if(!navigation().step(delta)) return false;
        ++revision_;return true;
    }
    bool mark(int value,double now) {
        bool edited=navigation().mark(value,now);
        if(edited) {undo_part_=active_;undo_pin_=0;}
        ++revision_;if(edited) backup_after_edit();return edited;
    }
    // Receives only the immutable identity captured from a rendered route pin.
    bool toggle_pin(int part,int index,std::string_view key,int expected,std::uint64_t revision,double now) {
        if(revision_!=revision || !at(part) || key.empty() || key!=catalog_.parts[part].progress_key ||
           (catalog_.map_sha256.empty() && catalog_.parts[part].route->map_sha256.empty())) return false;
        if(!pages_[part].nav->toggle_at(index,expected,now,part==active_)) return false;
        undo_pin_=0;undo_part_=part==active_?active_:-1;
        ++revision_;backup_after_edit();return true;
    }
    bool undo_is_official() const {return undo_pin_!=0;}
    int undo_part() const {return undo_pin_?active_:undo_part_;}
    bool can_undo(double now) const {
        return undo_pin_?(official_map_==catalog_.verified_map_sha256 && now>=undo_pin_since_ && now<undo_pin_since_+4.):
               (at(undo_part_) && at(undo_part_)->can_undo(now));
    }
    bool undo(double now) {
        if(!can_undo(now)) return false;
        if(undo_pin_) {
            auto &row=pin_rows_.at(undo_pin_);
            row=pages_[active_].db->flip_pin(catalog_.verified_map_sha256,undo_pin_,row);
            pin_count_+=row.state?1:-1;undo_pin_=0;++revision_;backup_after_edit();return true;
        }
        if(!pages_[undo_part_].nav->undo(now)) return false;
        active_=undo_part_;undo_part_=-1;++revision_;backup_after_edit();return true;
    }
    // A catalog edit addresses one immutable route version and never moves
    // the player's saved part/cursor, even when editing another part.
    bool set_item(int i,int ordinal,int value) {
        if(!at(i) || value<0 || value>2) return false;
        const auto &pts=catalog_.parts[i].route->points;
        if(ordinal<1 || ordinal>int(pts.size())) return false;
        auto &page=pages_[i];
        const bool changed=page.nav->state(ordinal-1)!=value;
        page.db->set(pts[ordinal-1].id,value,true);
        page.nav->refresh();
        undo_pin_=0;if(i==undo_part_) undo_part_=-1;
        ++revision_;
        if(changed) backup_after_edit();
        return true;
    }
    bool bulk(int i,bool complete) {
        if(!at(i) || catalog_.parts[i].route->points.empty()) return false;
        pages_[i].nav->bulk(complete);
        undo_pin_=0;if(i==undo_part_) undo_part_=-1;
        ++revision_;backup_after_edit();return true;
    }
};
} // namespace tg

