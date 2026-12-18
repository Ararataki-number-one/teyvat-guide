#pragma once
#include "navigation.hpp"
#include <span>
#include <utility>
#include <tuple>

namespace tg {
struct RouteSlice {
    std::array<int,128> edges{}; // source index of second endpoint
    std::array<int,32> symbols{}; // current target is rendered separately
    int edge_count{},point_count{},visited{},examined{};
    bool simplified{};
    double progress{};
};

// Static AABB trees. Index edges (not just endpoints), so a long crossing
// segment cannot disappear merely because both endpoints are off the minimap.
// Group lookup never scans unrelated layers/segments. Build only on route load.
class RouteIndex {
    struct Bounds {
        double left,top,right,bottom,from,to;
        void extend(const Bounds &b) {
            left=std::min(left,b.left);top=std::min(top,b.top);
            right=std::max(right,b.right);bottom=std::max(bottom,b.bottom);
            from=std::min(from,b.from);to=std::max(to,b.to);
        }
        double distance2(double x,double y) const {
            double u=std::clamp(x,left,right)-x,v=std::clamp(y,top,bottom)-y;
            return u*u+v*v;
        }
        double time_gap(double t) const {return std::abs(t-std::clamp(t,from,to));}
    };
    struct Node {
        Bounds box;
        int begin,end,left{-1},right{-1};
    };
    using Key=std::tuple<int,int,Realm,int>;
    struct Group {Key key;int root;};
    struct Tree {
        std::vector<int> ids;
        std::vector<Node> nodes;
        std::vector<Group> groups;
    };
    std::span<const Waypoint> path_;
    std::span<const Point> points_;
    Tree edges_,symbols_;
    static Key key(const Waypoint &p) {return {p.layer,p.segment,p.realm,p.realm_index};}
    template<bool Points> const Waypoint &source(int i) const {
        if constexpr(Points) return points_[i];
        else return path_[i];
    }
    template<bool Points> Bounds bounds(int i) const {
        const auto &a=source<Points>(i);
        const auto &b=source<Points>(i-(!Points));
        return {std::min(a.x,b.x),std::min(a.y,b.y),std::max(a.x,b.x),std::max(a.y,b.y),
                std::min(a.t,b.t),std::max(a.t,b.t)};
    }
    template<bool Points> int build_node(Tree &tree,int begin,int end) const {
        Bounds box=bounds<Points>(tree.ids[begin]);
        for(int i=begin+1;i<end;++i) box.extend(bounds<Points>(tree.ids[i]));
        int id=int(tree.nodes.size());
        tree.nodes.push_back({box,begin,end});
        if(end-begin>8) {
            bool x=box.right-box.left>=box.bottom-box.top;
            auto center=[&](int i) {
                auto b=bounds<Points>(i);
                return x?.5*b.left+.5*b.right:.5*b.top+.5*b.bottom;
            };
            int mid=begin+(end-begin)/2;
            std::nth_element(tree.ids.begin()+begin,tree.ids.begin()+mid,tree.ids.begin()+end,
                [&](int a,int b){auto u=center(a),v=center(b);return u==v?a<b:u<v;});
            int left=build_node<Points>(tree,begin,mid),right=build_node<Points>(tree,mid,end);
            tree.nodes[id].left=left;tree.nodes[id].right=right;
        }
        return id;
    }
    template<bool Points> void build(Tree &tree,int size) {
        tree.ids.reserve(size);
        for(int i=Points?0:1;i<size;++i) {
            if constexpr(!Points) if(key(path_[i-1])!=key(path_[i])) continue;
            tree.ids.push_back(i);
        }
        auto group=[&](int i){return key(source<Points>(i));};
        std::sort(tree.ids.begin(),tree.ids.end(),[&](int a,int b){return group(a)<group(b);});
        for(int i=0;i<int(tree.ids.size());) {
            auto k=group(tree.ids[i]);int j=i+1;
            while(j<int(tree.ids.size()) && group(tree.ids[j])==k) ++j;
            tree.groups.push_back({k,build_node<Points>(tree,i,j)});i=j;
        }
    }
    template<class Visit>
    static void query(const Tree &tree,const Point &target,double x,double y,double r,
                      RouteSlice &out,Visit visit) {
        auto k=key(target);
        auto it=std::lower_bound(tree.groups.begin(),tree.groups.end(),k,
            [](const Group &a,Key b){return a.key<b;});
        if(it==tree.groups.end() || it->key!=k) return;
        int budget=256;
        auto walk=[&](auto self,int id)->bool {
            if(!budget) return false;
            --budget;++out.visited;
            auto &n=tree.nodes[id];
            if(n.box.distance2(x,y)>r*r) return true;
            if(n.left<0) {
                for(int i=n.begin;i<n.end;++i) {
                    ++out.examined;
                    if(!visit(tree.ids[i])) return false;
                }
                return true;
            }
            int a=n.left,b=n.right;
            auto priority=[&](int index) {
                auto &box=tree.nodes[index].box;
                return std::pair{box.distance2(x,y),box.time_gap(target.t)};
            };
            if(priority(b)<priority(a)) std::swap(a,b);
            return self(self,a) && self(self,b);
        };
        if(!walk(walk,it->root)) out.simplified=true;
    }
public:
    RouteIndex(std::span<const Waypoint> path,std::span<const Point> points)
        :path_(path),points_(points) {
        build<false>(edges_,int(path_.size()));
        build<true>(symbols_,int(points_.size()));
    }
    explicit RouteIndex(const Route &route):RouteIndex(route.waypoints,route.points){}
    // World-pixel radius. Dense clusters are simplified to a bounded batch.
    RouteSlice slice(int current,const gt_pose &pose,double radius) const {
        RouteSlice out{};
        if(current<0 || current>=int(points_.size()) || pose.status==GT_LOST ||
           !(radius>0) || !std::isfinite(pose.x) || !std::isfinite(pose.y)) return out;
        auto &p=points_[current];
        if(p.layer!=pose.layer) return out;
        double lower=0;
        if(current && key(points_[current-1])==key(p) && points_[current-1].t<=p.t)
            lower=points_[current-1].t;
        out.progress=lower;
        double best=radius*radius;
        query(edges_,p,pose.x,pose.y,radius,out,[&](int i) {
            auto &a=path_[i-1],&b=path_[i];
            double dx=b.x-a.x,dy=b.y-a.y,len2=dx*dx+dy*dy;
            if(len2<1e-10) return true;
            auto u=std::clamp(((pose.x-a.x)*dx+(pose.y-a.y)*dy)/len2,0.,1.);
            auto ex=pose.x-a.x-u*dx,ey=pose.y-a.y-u*dy;
            double dist=ex*ex+ey*ey;
            if(dist>radius*radius) return true;
            double t=a.t+(b.t-a.t)*u;
            if(t>=lower && t<=p.t && dist<=best) {best=dist;out.progress=t;}
            out.edges[out.edge_count++]=i;
            return out.edge_count<int(out.edges.size());
        });
        std::sort(out.edges.begin(),out.edges.begin()+out.edge_count);
        query(symbols_,p,pose.x,pose.y,radius,out,[&](int i) {
            if(i==current || bounds<true>(i).distance2(pose.x,pose.y)>radius*radius) return true;
            out.symbols[out.point_count++]=i;
            return out.point_count<int(out.symbols.size());
        });
        return out;
    }
};
} // namespace tg
