#include "up_trail_graph.hpp"
#include <algorithm>
#include <limits>
#include <unordered_map>
#include <numeric>

namespace tg {
namespace {
NavXY xy(const Waypoint& w) {return {w.x,w.y};}
double distance(NavXY a,NavXY b) {const double dx=a.x-b.x,dy=a.y-b.y;return std::sqrt(dx*dx+dy*dy);}
constexpr double inf=std::numeric_limits<double>::infinity();
struct Limit {};
}
bool UpTrailGraph::valid_forward(const Waypoint& a,const Waypoint& b,double ppm) {
    return ppm>0 && std::isfinite(ppm) && a.same_space(b) && a.segment==b.segment &&
           a.t<=b.t && distance(xy(a),xy(b))<=80.*ppm;
}

struct UpTrailGraph::Impl {
    struct Edge {int from;double cost;TrailKind kind;}; // incoming edge for reverse Dijkstra
    struct Node {const Waypoint* w; int part;std::vector<Edge> in;bool on_edge{};};
    struct Trace {int a,b;};
    struct Snap {int a{-1},b{-1};NavXY at{};double gap{inf};};
    // Endpoint-only leaf nodes: never route *through* a collectible or an
    // anchor. Such a shortcut could bypass the forward/reverse evidence.
    struct AnchorNode {const Teleport* tp;int part,node;double gap;};
    struct PointNode {const Point* p;int part;Snap snap;};
    struct Cell {int x,y,layer,realm,index;bool operator==(const Cell&) const=default;};
    struct Hash {
        size_t operator()(const Cell& c) const {
            uint64_t h=uint32_t(c.x)*uint64_t(0x9e3779b1)^uint32_t(c.y)*uint64_t(0x85ebca77);
            h^=uint32_t(c.layer)*uint64_t(0xc2b2ae3d)^uint32_t(c.realm)*0xc2b2ae35u^uint32_t(c.index);
            return size_t(h^(h>>32));
        }
    };
    struct Bucket {std::vector<int> nodes,traces;};
    const Series& s;double ppm,pitch;
    UpTrailStats stats;
    std::vector<Node> nodes;
    std::vector<Trace> traces;
    std::unordered_map<Cell,Bucket,Hash> grid;
    std::vector<int> comp,run;std::vector<double> prefix;
    std::vector<unsigned char> anchored,allowed;
    std::vector<AnchorNode> anchors;
    std::unordered_map<const Point*,PointNode> points;
    // Fixed-size indexed min heap with decrease-key. A stamp denotes whether
    // distance, position, and next hop belong to the current goal.
    std::vector<int> heap,pos,next; std::vector<double> dist;
    std::vector<TrailKind> kind;
    std::vector<unsigned> stamp;unsigned epoch{};
    UpTrailPlan result;
    Impl(const Series& series,double pp):s(series),ppm(pp),pitch(32.*pp) {}
    int ix(double x) const {return int(std::floor(x/pitch));}
    Cell cell(const Waypoint& w,int x,int y) const {return {x,y,w.layer,int(w.realm),w.realm_index};}
    bool valid(const Waypoint& w) const {
        return std::isfinite(w.x) && std::isfinite(w.y) && std::abs(w.x/pitch)<1e8 && std::abs(w.y/pitch)<1e8;
    }
    template<class F> void near(const Waypoint& w,double radius,F f) const {
        if(grid.empty() || !valid(w))return;
        const double r=radius*ppm;
        for(int y=ix(w.y-r),top=ix(w.y+r);y<=top;++y)
            for(int x=ix(w.x-r),end=ix(w.x+r);x<=end;++x) {
                auto it=grid.find(cell(w,x,y));if(it!=grid.end())f(it->second);
            }
    }
    Snap project(const Waypoint& w,int part,double radius) const {
        Snap out;double best=radius*ppm;best*=best;
        near(w,radius,[&](const Bucket& bucket){
            for(int i:bucket.traces) {
                const auto [a,b]=traces[i];const auto& n=nodes[a];const auto& wa=*n.w;
                if(part>=0 && (n.part!=part || wa.segment!=w.segment))continue;
                auto p=xy(wa),q=xy(*nodes[b].w);
                double dx=q.x-p.x,dy=q.y-p.y,len=dx*dx+dy*dy;
                double u=len?((w.x-p.x)*dx+(w.y-p.y)*dy)/len:0.;
                NavXY loc=u<=0?p:u>=1?q:NavXY{p.x+dx*u,p.y+dy*u};
                double ex=loc.x-w.x,ey=loc.y-w.y,d2=ex*ex+ey*ey;
                if(d2>best || (d2==best && out.a>=0 && a>=out.a))continue;
                best=d2;out={a,b,loc,0};
            }
        });
        if(out.a>=0) out.gap=std::sqrt(best)/ppm;
        return out;
    }
    Snap target(const Point& p,int part) const {
        if(part < -1 || (part>=0 && (size_t(part)>=allowed.size() || !allowed[part])))return {};
        if(part>=0) {
            auto it=points.find(&p);
            if(it!=points.end() && it->second.part==part)return it->second.snap;
        }
        return project(p,part,part<0?45.:25.);
    }
    int root(int v) {while(comp[v]!=v){comp[v]=comp[comp[v]];v=comp[v];}return v;}
    void connect(int a,int b) {a=root(a);b=root(b);if(a!=b)comp[b]=a;}
    void trace(int a,int b) {
        int i=int(traces.size());traces.push_back({a,b});
        auto& w=*nodes[a].w;auto& q=*nodes[b].w;
        for(int y=ix(std::min(w.y,q.y)),end=ix(std::max(w.y,q.y));y<=end;++y)
            for(int x=ix(std::min(w.x,q.x)),last=ix(std::max(w.x,q.x));x<=last;++x)
                grid[cell(w,x,y)].traces.push_back(i);
    }
    void build() {
        auto& sha=s.verified_map_sha256;
        if(!std::isfinite(ppm) || ppm<1e-6 || ppm>1e6 || sha.size()!=64 ||
           sha.find_first_not_of("0123456789abcdef")!=sha.npos || (!s.map_sha256.empty() && s.map_sha256!=sha))return;
        allowed.resize(s.parts.size());
        size_t count=0,npoints=0,nanchors=0;
        for(size_t part=0;part<s.parts.size();++part){
            auto& p=s.parts[part];if(!p.available())continue;
            auto& r=*p.route;
            // A verified SHA on the series may bind an otherwise hashless
            // part; a bare matching filename or declared unverified hash cannot.
            if((r.map_sha256.empty()?s.map_sha256:r.map_sha256)!=sha)continue;
            allowed[part]=1;count+=r.waypoints.size();npoints+=r.points.size();nanchors+=r.teleports.size();
            if(count>250000 || npoints>100000 || nanchors>32000)throw Limit{};
        }
        nodes.reserve(count);traces.reserve(count);grid.reserve(count);points.reserve(npoints);anchors.reserve(nanchors);
        run.resize(count);prefix.resize(count);comp.resize(count);std::iota(comp.begin(),comp.end(),0);size_t comparisons=0;
        for(int part=0;part<int(s.parts.size());++part)if(allowed[part]) {
            auto& r=*s.parts[part].route;++stats.parts;int prev=-1;
            for(auto& w:r.waypoints) {
                if(!valid(w))throw Limit{};
                int id=int(nodes.size());nodes.push_back({&w,part,{},false});
                run[id]=id;
                if(prev>=0 && valid_forward(*nodes[prev].w,w,ppm)){
                    double m=distance(xy(w),xy(*nodes[prev].w))/ppm;
                    run[id]=run[prev];prefix[id]=prefix[prev]+m;
                    nodes[id].in.push_back({prev,m,TrailKind::forward});
                    nodes[prev].in.push_back({id,m*1.35,TrailKind::reverse});
                    nodes[id].on_edge=nodes[prev].on_edge=true;connect(prev,id);trace(prev,id);
                    ++stats.forward_edges;++stats.reverse_edges;stats.recorded_m+=m;
                }
                near(w,18.,[&](const Bucket& bucket){
                    for(int j:bucket.nodes){
                        if(++comparisons>8000000)throw Limit{};
                        const auto& v=nodes[j];
                        if(v.part==part && v.w->segment==w.segment)continue;
                        double m=distance(xy(w),xy(*v.w))/ppm;if(m>18)continue;
                        if(++stats.junctions>500000)throw Limit{};
                        if(v.part!=part)++stats.cross_part_junctions;
                        nodes[id].in.push_back({j,m+3.,TrailKind::junction});
                        nodes[j].in.push_back({id,m+3.,TrailKind::junction});connect(id,j);
                    }
                });
                grid[cell(w,ix(w.x),ix(w.y))].nodes.push_back(id);prev=id;
            }
        }
        stats.waypoints=int(nodes.size());
        // Include isolated samples, but do not promote their neighbours over
        // the 80m continuity boundary to sequential footage.
        for(int i=0;i<int(nodes.size());++i) {
            if(!nodes[i].on_edge) trace(i,i);
            comp[i]=root(i);if(comp[i]==i)++stats.components;
        }
        anchored.resize(count);
        for(int part=0;part<int(s.parts.size());++part)if(allowed[part]) {
            auto& r=*s.parts[part].route;
            for(auto& p:r.points) {
                auto a=project(p,part,25.);
                if(a.a>=0){points.emplace(&p,PointNode{&p,part,a});++stats.point_nodes;}
            }
            for(auto& a:r.teleports){
                int best=-1;double gap=60.;
                near(a,60.,[&](const Bucket& bucket){for(int i:bucket.nodes){
                    auto& v=nodes[i];if(v.part!=part || v.w->segment!=a.segment)continue;
                    auto d=distance(xy(a),xy(*v.w))/ppm;
                    if(d<gap || (d==gap && (best<0 || i<best))){gap=d;best=i;}
                }});
                anchors.push_back({&a,part,best,gap});++stats.anchor_nodes;
                if(best>=0){anchored[comp[best]]=1;++stats.anchor_links;}
            }
        }
        pos.resize(count);dist.resize(count);next.resize(count);kind.resize(count);stamp.resize(count);
        heap.reserve(count);result.legs.reserve(count+5);
    }

    // Distances to the projected goal; strict decreases and nonnegative edge
    // costs ensure every chosen next-hop chain terminates (even for duplicates).
    void offer(int v,double d,int n,TrailKind k) {
        int at;
        if(stamp[v]!=epoch){stamp[v]=epoch;at=int(heap.size());heap.push_back(v);}
        else {if(d>=dist[v] || pos[v]<0)return;at=pos[v];}
        dist[v]=d;next[v]=n;kind[v]=k;
        while(at>0){int parent=(at-1)/2;if(dist[heap[parent]]<=d)break;
            heap[at]=heap[parent];pos[heap[at]]=at;at=parent;}
        heap[at]=v;pos[v]=at;
    }
    void solve(const Snap& g) {
        if(++epoch==0){std::fill(stamp.begin(),stamp.end(),0);++epoch;}
        heap.clear();
        offer(g.a,distance(xy(*nodes[g.a].w),g.at)/ppm,-1,TrailKind::forward);
        offer(g.b,1.35*distance(xy(*nodes[g.b].w),g.at)/ppm,-1,TrailKind::reverse);
        while(!heap.empty()){
            int v=heap.front(),last=heap.back();heap.pop_back();pos[v]=-1;
            if(!heap.empty()){
                int i=0;
                for(int j=1;j<int(heap.size());j=2*i+1) {
                    if(j+1<int(heap.size()) && dist[heap[j+1]]<dist[heap[j]])++j;
                    if(dist[last]<=dist[heap[j]])break;
                    heap[i]=heap[j];pos[heap[i]]=i;i=j;
                }
                heap[i]=last;pos[last]=i;
            }
            for(auto& e:nodes[v].in)offer(e.from,dist[v]+e.cost,v,e.kind);
        }
    }
    struct Walk {int hop{-2};TrailKind first{};double cost{inf};}; // -1 = same trace subedge
    Walk walk(const Snap& a,const Snap& g) const {
        Walk w;
        if(a.a<0 || stamp[a.a]!=epoch)return w;
        if(a.a==g.a && a.b==g.b){
            const auto p=xy(*nodes[a.a].w);
            const bool f=distance(p,g.at)>=distance(p,a.at);
            w={-1,f?TrailKind::forward:TrailKind::reverse,distance(a.at,g.at)/ppm*(f?1.:1.35)};
        }
        auto test=[&](int n,TrailKind k,double mult){
            auto d=distance(a.at,xy(*nodes[n].w))/ppm*mult+dist[n];
            if(d<w.cost)w={n,k,d};
        };
        test(a.a,TrailKind::reverse,1.35);test(a.b,TrailKind::forward,1.);
        w.cost+=a.gap+g.gap;return w;
    }
    // A recorded run is directed and non-branching by construction. Prefer
    // its original forward arc over a shorter reverse/junction detour within
    // the same run. Cross-run alternatives retain their exact weighted costs.
    double forward_m(const Snap& a,const Snap& g) const {
        if(a.a<0 || run[a.a]!=run[g.a])return inf;
        auto offset=[&](const Snap& z){return prefix[z.a]+distance(xy(*nodes[z.a].w),z.at)/ppm;};
        const double d=offset(g)-offset(a);
        return d>=0?d:inf;
    }
    void forward_legs(const Snap& a,const Snap& g) {
        NavXY from=a.at;
        for(int i=a.a+1;i<=g.a;++i){
            leg(from,xy(*nodes[i].w),TrailKind::forward);from=xy(*nodes[i].w);
        }
        leg(from,g.at,TrailKind::forward);
    }
    void leg(NavXY a,NavXY b,TrailKind k) {
        if(a==b)return;
        result.legs.push_back({a,b,k});
        double m=distance(a,b)/ppm;result.meters+=m;if(k==TrailKind::forward)result.confirmed_m+=m;
    }
    // Savings need a complete comparison of recorded forward geometry, not
    // a price for an unwalked lead, estimated junction, tail or reverse drop.
    double confirmed_walk(const Snap& a,const Snap& g,Walk w) const {
        if(w.hop < -1 || a.gap>0 || g.gap>0)return -1.;
        if(w.hop==-1)return w.first==TrailKind::forward || a.at==g.at?w.cost:-1.;
        if(w.first!=TrailKind::forward && a.at!=xy(*nodes[w.hop].w))return -1.;
        for(int v=w.hop;v>=0;v=next[v]){
            int after=next[v];auto dest=after<0?g.at:xy(*nodes[after].w);
            if(kind[v]==TrailKind::junction || (kind[v]!=TrailKind::forward && xy(*nodes[v].w)!=dest))return -1.;
        }
        return w.cost;
    }
    const UpTrailPlan& plan(const Waypoint* live,const Point& p,int part) {
        result.legs.clear();result.reached=result.teleport=false;result.anchor=nullptr;
        result.meters=result.confirmed_m=result.weighted_walk=0.;result.saved_m=-1.;
        auto g=target(p,part);if(g.a<0)return result;
        solve(g);
        Snap a;if(live && live->same_space(p))a=project(*live,-1,30.);
        Walk direct=walk(a,g);
        double direct_forward=forward_m(a,g);
        if(std::isfinite(direct_forward))direct.cost=a.gap+direct_forward+g.gap;
        const AnchorNode* best=nullptr;double best_cost=inf;
        for(auto& x:anchors){
            if(x.node<0 || stamp[x.node]!=epoch)continue;
            double f=forward_m(Snap{x.node,x.node,xy(*nodes[x.node].w),0.},g);
            double c=x.gap+(std::isfinite(f)?f:dist[x.node])+g.gap+120.;
            if(x.part==part && x.tp->segment==p.segment){best=&x;best_cost=c;break;}
            if(c<best_cost){best=&x;best_cost=c;}
        }
        if(!std::isfinite(direct.cost) && !best)return result;
        bool teleport=best && best_cost<direct.cost;
        // The 110m short-walk protection uses physical length, not weighted
        // score: a 100m reverse traversal costs 135 but must not trigger TP.
        if(teleport && std::isfinite(direct.cost)) {
            double length=a.gap+g.gap;
            if(std::isfinite(direct_forward))length+=direct_forward;
            else {
                int v=direct.hop;length+=distance(a.at,v<0?g.at:xy(*nodes[v].w))/ppm;
                for(;v>=0 && length<=110.;v=next[v]){
                    int n=next[v];length+=distance(xy(*nodes[v].w),n<0?g.at:xy(*nodes[n].w))/ppm;
                }
            }
            teleport=length>110.;
        }
        result.weighted_walk=teleport?best_cost-120.:direct.cost;
        int v=-1;
        if(teleport){
            result.teleport=true;result.anchor=best->tp;
            v=best->node;leg(xy(*best->tp),xy(*nodes[v].w),TrailKind::anchor);
            Snap entry{v,v,xy(*nodes[v].w),0.};
            if(std::isfinite(forward_m(entry,g))){forward_legs(entry,g);v=-1;}
        }else{
            leg(xy(*live),a.at,TrailKind::lead);v=direct.hop;
            if(std::isfinite(direct_forward)){forward_legs(a,g);v=-1;}
            else leg(a.at,v<0?g.at:xy(*nodes[v].w),direct.first);
        }
        bool unverified_transfer=false;
        for(;v>=0;v=next[v]){
            int n=next[v];
            if(kind[v]==TrailKind::junction)unverified_transfer=true;
            leg(xy(*nodes[v].w),n<0?g.at:xy(*nodes[n].w),kind[v]);
        }
        leg(g.at,xy(p),TrailKind::tail);result.reached=true;
        if(teleport && !unverified_transfer && result.confirmed_m==result.meters) {
            double before=std::isfinite(direct_forward) && a.gap==0. && g.gap==0.?direct_forward:
                confirmed_walk(a,g,direct);
            if(before>=result.meters)result.saved_m=before-result.meters;
        }
        return result;
    }
};
UpTrailGraph::UpTrailGraph(const Series& series,double ppm):p_(std::make_unique<Impl>(series,ppm)){
    try {p_->build();}catch(const Limit&){p_=std::make_unique<Impl>(series,ppm);p_->stats.budget_exceeded=true;}
}
UpTrailGraph::~UpTrailGraph()=default;
const UpTrailStats& UpTrailGraph::stats() const {return p_->stats;}
bool UpTrailGraph::on_trail(const Point& p,int part) const {return p_->target(p,part).a>=0;}
int UpTrailGraph::live_component(const Waypoint& w) const {
    if(p_->nodes.empty())return -1;
    auto a=p_->project(w,-1,30.);return a.a<0?-1:p_->comp[a.a];
}
bool UpTrailGraph::reachable(const Point& p,int part,int live_comp) const {
    auto g=p_->target(p,part);if(g.a<0)return false;
    int c=p_->comp[g.a];return c==live_comp || p_->anchored[c];
}
const UpTrailPlan& UpTrailGraph::plan(const Waypoint* live,const Point& p,int part){return p_->plan(live,p,part);}
}
