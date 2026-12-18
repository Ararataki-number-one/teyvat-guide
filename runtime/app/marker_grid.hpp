#pragma once
#include "series_navigation.hpp"
#include "up_trail_graph.hpp"
#include "overlay/hud_interaction.hpp"
#include "storage/collectibles.hpp"
#include <tuple>
#include <climits>
#include <optional>

namespace tg {

// Used before caps/clustering/hit geometry on both maps. An active route
// target remains visible regardless of any display-only completion filter.
inline constexpr bool visible_completion(bool hide_completed,int state,bool is_current_target) {
    return is_current_target || !hide_completed || state!=1;
}
// The table holds stable indices, never ephemeral progress state. Route data
// belongs to the Series. Optional atlas-verified manual-only points belong to
// this object, have no route identity and cannot enter navigation/marking.
class MarkerGrid {
    using Cell=std::tuple<int,Realm,int,int,int>; // layer / realm / index / row / column
    static constexpr int pitch=128;
    static int cell(double v) {return int(std::floor(std::clamp(v,-65536.,1048576.)/pitch));}
    struct Entry {Cell key;int part,index;};
    std::vector<Entry> entries_;
    const Series *series_{};
    std::vector<Point> extras_;
    static const std::string &atlas(const Series &s,const Route &r) {
        return r.map_sha256.empty()?s.map_sha256:r.map_sha256;
    }
public:
    struct Marker {const Point *point{};int part{},index{},state{};double distance2{};};
    explicit MarkerGrid(const Series &s,std::vector<Point> extra={})
      :series_(&s),extras_(std::move(extra)) {
        auto append=[&](const std::vector<Point> &items,int part) {
            for(int i=0;i<int(items.size());++i) {
                const auto &p=items[i];
                if(!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
                entries_.push_back({{p.layer,p.realm,p.realm_index,cell(p.y),cell(p.x)},part,i});
            }
        };
        for(int j=0;j<int(s.parts.size());++j)
            if(s.parts[j].available()) append(s.parts[j].route->points,j);
        if(extras_.size()>official_pin_limit) throw std::invalid_argument("official pins: grid limit");
        append(extras_,-1);
        std::sort(entries_.begin(),entries_.end(),[](const auto &a,const auto &b) {
            return std::tie(a.key,a.part,a.index)<std::tie(b.key,b.part,b.index);
        });
    }
    std::size_t size() const {return entries_.size();}

    const Point* official(std::string_view id) const {
        for(const auto& p:extras_) if(p.id==id) return &p;
        return nullptr;
    }
    // Read-only GPS selection, never a route-cursor or progress mutation.
    // Skipped is not collected. No "current target always drawn" exception:
    // the user's category filter applies to every candidate in this search.
    std::optional<Marker> nearest_uncollected(const SeriesNavigation& s,const gt_pose& pose,
        bool include_other,bool include_official,MarkerFilter filter,const UpTrailGraph* graph=nullptr) const {
        if(series_!=&s.series() || (pose.status!=GT_GLOBAL && pose.status!=GT_LOCAL) ||
           pose.layer<0 || !std::isfinite(pose.x) || !std::isfinite(pose.y)) return {};
        const int current=s.navigation().index();
        const Point* focus=current<0?nullptr:&s.route().points[current];
        const auto realm=focus?focus->realm:Realm::normal;
        const int ri=focus?focus->realm_index:0;
        const auto& sha=atlas(*series_,s.route());
        std::optional<Marker> best;
        Waypoint origin;origin.x=pose.x;origin.y=pose.y;origin.layer=pose.layer;origin.realm=realm;origin.realm_index=ri;
        int component=graph?graph->live_component(origin):-1,best_rank=3;
        const Cell first{pose.layer,realm,ri,INT_MIN,INT_MIN},last{pose.layer,realm,ri,INT_MAX,INT_MAX};
        auto it=std::lower_bound(entries_.begin(),entries_.end(),first,
            [](const Entry& e,const Cell& k){return e.key<k;});
        for(;it!=entries_.end() && it->key<=last;++it) {
            const bool local=it->part>=0 && it->part==s.current();
            const Point* p;
            if(it->part<0) {
                if(!include_official) continue;
                p=&extras_[it->index];
            } else {
                auto& r=*series_->parts[it->part].route;
                if(!local && (!include_other || sha.empty() || sha!=atlas(*series_,r))) continue;
                p=&r.points[it->index];
            }
            if(!filter_allows(filter,kind_of(p->kind),local,false)) continue;
            const double dx=pose.x-p->x,dy=pose.y-p->y,d2=dx*dx+dy*dy;
            // Group 0: a mapped goal reachable from this fix or from a
            // recorded anchor. When none exist, prefer an official bearing
            // over a disconnected/off-route authored point.
            const int rank=!graph || graph->reachable(*p,it->part,component)?0:it->part<0?1:2;
            if(best && (rank>best_rank || (rank==best_rank && best->distance2<=d2)))continue;
            const int state=it->part<0?s.official_state(p->id):s.at(it->part)->state(it->index);
            if(state!=1){best=Marker{p,it->part,it->part<0?-1:it->index,state,d2};best_rank=rank;}
        }
        return best;
    }

    // Uncapped streaming query used for BOTH renderers. Exact rectangle
    // first; the caller applies the circle/occlusion mask in client pixels.
    // Current, uncollected, skipped and completed points all participate.
    template<class Emit>
    int visit(const SeriesNavigation &s,int layer,double cx,double cy,double rx,double ry,
              bool include_other,bool include_official,Emit emit,int budget=65536) const {
        if(series_!=&s.series() || layer<0 || !std::isfinite(cx) || !std::isfinite(cy) ||
           !std::isfinite(rx) || !std::isfinite(ry) || rx<=0 || ry<=0) return 0;
        const auto &route=s.route();
        const auto &hash=atlas(*series_,route);
        int current=s.navigation().index();
        const Point *focus=current<0?nullptr:&route.points[current];
        auto realm=focus?focus->realm:Realm::normal;
        int realm_index=focus?focus->realm_index:0;
        int examined=0;
        const int left=cell(cx-rx),right=cell(cx+rx);
        const int top=cell(cy-ry),bottom=cell(cy+ry);
        for(int y=top;y<=bottom;++y) {
            Cell first{layer,realm,realm_index,y,left},last{layer,realm,realm_index,y,right};
            auto it=std::lower_bound(entries_.begin(),entries_.end(),first,
                                     [](const Entry &e,const Cell &k){return e.key<k;});
            for(;it!=entries_.end() && it->key<=last;++it) {
                if(examined==budget) return examined;
                ++examined;
                const Navigation *nav=nullptr;
                const Point *p=nullptr;
                if(it->part<0) {
                    if(!include_official) continue;
                    p=&extras_[it->index];
                }
                else {
                    const bool local=it->part==s.current();
                    if(!local && !include_other) continue;
                    nav=s.at(it->part);
                    if(!nav) continue;
                    const auto &r=*series_->parts[it->part].route;
                    if(!local && (hash.empty() || hash!=atlas(*series_,r))) continue;
                    p=&r.points[it->index];
                }
                double dx=cx-p->x,dy=cy-p->y;
                if(std::abs(dx)>rx || std::abs(dy)>ry) continue;
                emit(Marker{p,it->part,nav?it->index:-1,nav?nav->state(it->index):s.official_state(p->id),dx*dx+dy*dy});
            }
        }
        return examined;
    }

    // Only a measured, same-layer pose can be submitted by the UI. Focus
    // wins inside 25m; outside that bound a verified uncollected official
    // point within 18m is the only alternative. A map center is not a pose.
    std::optional<Marker> proximity(const SeriesNavigation &s,const gt_pose &p,const Point *custom,double ppm,bool include_official=true,bool readonly_focus=false) const {
        if(series_!=&s.series() || !(ppm>0) || !std::isfinite(ppm) || !std::isfinite(p.x) || !std::isfinite(p.y) ||
           p.layer<0 || (p.status!=GT_GLOBAL && p.status!=GT_LOCAL)) return {};
        const int index=s.navigation().index();
        auto focus=custom?custom:index>=0?&s.route().points[index]:nullptr;
        if(!readonly_focus && focus && focus->layer==p.layer && focus->realm==Realm::normal && !focus->realm_index &&
           (custom?!s.official_state(custom->id):s.navigation().state(index)!=1)) {
            double d2=std::pow(focus->x-p.x,2)+std::pow(focus->y-p.y,2);
            if(d2<=625*ppm*ppm) return Marker{focus,custom?-1:s.current(),custom?-1:index,0,d2};
        }
        if(!include_official)return {};
        std::optional<Marker> best;
        visit(s,p.layer,p.x,p.y,18*ppm,18*ppm,false,true,[&](Marker m){
            if(m.part<0 && !m.state && m.point->realm==Realm::normal && !m.point->realm_index && m.distance2<=324*ppm*ppm && (!best || m.distance2<best->distance2)) best=m;
        });
        return best;
    }
    // R7's bounded nearest-neighbour benchmark/API only. Never used to
    // draw the R8 maps: it intentionally excludes the focus and cleared Ps.
    static constexpr int foreign_limit=40;
    struct Batch {
        std::array<Marker,32> local{};
        std::array<Marker,foreign_limit> other{};
        int here{},away{},examined{};
        bool capped{};
    };
    Batch query(const SeriesNavigation &s,const gt_pose &pose,double radius,bool include_other,MarkerFilter filter=MarkerFilter::all,bool hide_completed=false) const {
        Batch out;
        if(pose.status!=GT_LOCAL && pose.status!=GT_GLOBAL) return out;
        auto add=[&](auto &rows,int &count,Marker m) {
            int at=count;
            if(at==int(rows.size())) {
                out.capped=true;
                if(rows[at-1].distance2<=m.distance2) return;
                --at;
            } else ++count;
            while(at && rows[at-1].distance2>m.distance2) {rows[at]=rows[at-1];--at;}
            rows[at]=m;
        };
        out.examined=visit(s,pose.layer,pose.x,pose.y,radius,radius,include_other,false,[&](Marker m) {
            if(!visible_completion(hide_completed,m.state,m.part==s.current() && m.index==s.navigation().index()) ||
               m.part<0 || m.distance2>radius*radius ||
               !show_marker(filter,kind_of(m.point->kind),m.part,m.index,s.current(),s.navigation().index())) return;
            if(m.part==s.current()) {
                if(m.index!=s.navigation().index()) add(out.local,out.here,m);
            } else if(m.state!=1 && !s.at(m.part)->cleared()) add(out.other,out.away,m);
        },512);
        if(out.examined==512) out.capped=true;
        return out;
    }
};
} // namespace tg
