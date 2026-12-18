#include "navigator.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <unordered_set>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#include <windows.h>
#endif

namespace tg {
namespace {
using std::vector;
using J=nlohmann::json;
namespace fs=std::filesystem;
constexpr int W=992,H=608,S=8,N=W*H;
constexpr double root2=1.4142135623730950488,inf=std::numeric_limits<double>::infinity();
constexpr int dx[8]={1,-1,0,0,1,-1,1,-1},dy[8]={0,0,1,-1,1,1,-1,-1};
void require(bool ok){if(!ok) throw std::invalid_argument("invalid GPS navigation sidecar");}
double len(NavXY a,NavXY b){return std::hypot(a.x-b.x,a.y-b.y);}
NavXY mix(NavXY a,NavXY b,double t){return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};}
int cell(NavXY a){
    return a.x>=0 && a.y>=0 && a.x<W*S && a.y<H*S ? int(a.y/S)*W+int(a.x/S):-1;
}
NavXY center(int n){return {double((n%W)*S+S/2),double((n/W)*S+S/2)};}
vector<unsigned char> bytes(const fs::path& path,std::size_t max){
    // Fixed local sidecars. Do not follow a substituted leaf or a symlinked ancestor.
    const auto full=fs::absolute(path).lexically_normal();
    #ifdef _WIN32
    require(!full.root_name().native().starts_with(L"\\\\"));
#endif
    auto cur=full.root_path();
    for(const auto& part:full.relative_path()){
        cur/=part; require(!fs::is_symlink(fs::symlink_status(cur)));
#ifdef _WIN32
        const auto attrs=GetFileAttributesW(cur.c_str());
        require(attrs!=INVALID_FILE_ATTRIBUTES && !(attrs&FILE_ATTRIBUTE_REPARSE_POINT));
#endif
    }
    require(fs::is_regular_file(fs::symlink_status(full)));
    auto size=fs::file_size(full);require(size>0 && size<=max);
    std::ifstream f(full,std::ios::binary);vector<unsigned char> b(static_cast<size_t>(size));
    require(bool(f.read(reinterpret_cast<char*>(b.data()),std::streamsize(size))) && f.peek()==EOF);
    return b;
}
bool valid_sha(std::string_view sha){return sha.size()==64 && sha.find_first_not_of("0123456789abcdef")==sha.npos;}
auto parse_anchors(const fs::path& path,std::string_view sha){
    auto b=bytes(path,256*1024);
    std::array<std::unordered_set<std::string>,6> keys;
    auto j=J::parse(b,[&](int d,J::parse_event_t e,J& v){
        require(d>=0 && d<int(keys.size()));
        if(e==J::parse_event_t::object_start) keys[d].clear();
        if(e==J::parse_event_t::key) require(d>0 && keys[d-1].insert(v.get<std::string>()).second);
        return true;
    });
    require(j.is_object() && j.size()==3 && j.at("format_version").is_number_unsigned() &&
            j.at("format_version")==1 && j.at("map_sha256")==std::string(sha));
    const auto& rows=j.at("teleports");require(rows.is_array() && rows.size()<=1024);
    std::unordered_set<std::uint64_t> ids;vector<NavAnchor> out;out.reserve(rows.size());
    for(const auto& r:rows){
        require(r.is_object() && r.size()==6 && r.at("id").is_number_unsigned() &&
                r.at("layer").is_number_unsigned() && r.at("layer")==0 &&
                r.at("x").is_number() && r.at("y").is_number());
        NavAnchor a{{r.at("x").get<double>(),r.at("y").get<double>()},r.at("id").get<uint64_t>(),
            r.at("label").get<std::string>(),r.at("kind").get<std::string>()};
        require(cell(a.point)>=0 && a.id>0 && a.id<=UINT64_C(9007199254740991) && ids.insert(a.id).second &&
            !a.label.empty() && a.label.size()<=256 &&
            std::none_of(a.label.begin(),a.label.end(),[](unsigned char c){return c<32 || c==127;}) &&
            (a.kind=="waypoint" || a.kind=="statue"));
        out.push_back(std::move(a));
    }
    return out;
}
struct Projection{std::size_t edge{};double t{},d{inf};NavXY point{};};
Projection project(std::span<const NavXY> v,NavXY p){
    Projection r;
    if(v.empty()) return r;
    r.d=len(p,v[0]);r.point=v[0];
    for(size_t i=0;i+1<v.size();++i){
        auto a=v[i],b=v[i+1];double x=b.x-a.x,y=b.y-a.y,s=x*x+y*y;
        if(s<=1e-12)continue;
        double t=std::clamp(((p.x-a.x)*x+(p.y-a.y)*y)/s,0.,1.);
        auto hit=mix(a,b,t);double d=len(hit,p);
        if(d<r.d){r={i,t,d,hit};}
    }
    return r;
}
}
// Anchor-only path for recorded/bearing modes. No terrain/grid IO or allocation.
std::vector<NavAnchor> official_nav_anchors(const std::filesystem::path& file,std::string_view sha) noexcept {
    try {if(valid_sha(sha)) return parse_anchors(file,sha);} catch(...) {}
    return {};
}
struct Navigator::Impl{
    vector<unsigned char> terrain;
    vector<NavAnchor> teleports;
    vector<int> component,parent,pos,heap;
    vector<unsigned> seen;
    vector<double> g,f,prefix;
    static constexpr int pivots=6;
    vector<std::array<double,pivots>> metric;int land_component{};
    vector<NavXY> raw,pulled,cooked;
    unsigned stamp{};double floor=10.5;
    bool inside(int x,int y) const{return x>=0 && x<W && y>=0 && y<H;}
    bool pass(int x,int y) const{return inside(x,y) && terrain[y*W+x]<180;}
    void init(){
        auto mw=*std::min_element(terrain.begin(),terrain.end());require(mw>=1);
        floor=std::min(10.5,double(mw));component.resize(N);parent.resize(N);pos.resize(N);
        seen.resize(N);g.resize(N);f.resize(N);heap.reserve(N);
        raw.reserve(budget+4);pulled.reserve(budget+4);cooked.reserve(2*budget+8);prefix.reserve(budget+4);
        // 4-neighbour components exactly match reachability under the no-corner-cut 8-neighbour rule.
        int label=0,largest=0,seed=-1;
        for(int i=0;i<N;++i)if(terrain[i]<180 && !component[i]){
            int count=0;heap.push_back(i);component[i]=++label;
            while(!heap.empty()){
                int at=heap.back();heap.pop_back();++count;int x=at%W,y=at/W;
                for(int k=0;k<4;++k){
                    int xx=x+dx[k],yy=y+dy[k];if(!pass(xx,yy))continue;
                    int q=yy*W+xx;if(component[q])continue;
                    component[q]=label;heap.push_back(q);
                }
            }
            if(count>largest){largest=count;seed=i;land_component=label;}
        }
        // Six load-time Dijkstra landmarks on the largest landmass. Triangle
        // inequality strengthens octile on fjords/ridges without changing A*
        // optimality. Other components still use the admissible octile bound.
        if(largest<4096){land_component=0;return;}
        vector<double> nearest(N,inf);metric.resize(N);
        for(int k0=0;k0<pivots;++k0){
            std::fill(g.begin(),g.end(),inf);std::fill(pos.begin(),pos.end(),-2);
            g[seed]=f[seed]=0.;pos[seed]=0;heap.push_back(seed);
            while(!heap.empty()){
                int v=pop(),x=v%W,y=v/W;
                for(int k=0;k<8;++k){
                    int xx=x+dx[k],yy=y+dy[k];
                    if(!pass(xx,yy) || (k>=4 && (!pass(xx,y)||!pass(x,yy))))continue;
                    int q=yy*W+xx;if(pos[q]==-1)continue;
                    double d=g[v]+.5*(terrain[v]+terrain[q])*(k>=4?root2:1.);
                    if(d>=g[q])continue;
                    g[q]=f[q]=d;
                    if(pos[q]==-2){pos[q]=int(heap.size());heap.push_back(q);}up(pos[q]);
                }
            }
            double largest_gap=-1;
            for(int v=0;v<N;++v)if(component[v]==land_component){
                metric[v][k0]=g[v];nearest[v]=std::min(nearest[v],g[v]);
                if(nearest[v]>largest_gap){largest_gap=nearest[v];seed=v;}
            }
        }
    }
    // Continuous supercover DDA. At a corner both orthogonals must permit passage.
    // Integrate the exact length in each cell, in the same units as the A* edge costs.
    double trace(NavXY a,NavXY b,bool shortcut=false) const{
        int ia=cell(a),ib=cell(b);
        if(ia<0 || ib<0 || !component[ia] || component[ia]!=component[ib])return inf;
        const int cap=shortcut?std::max({42,int(terrain[ia]),int(terrain[ib])}):179;
        const auto safe=[&](int xx,int yy){return inside(xx,yy) && terrain[yy*W+xx]<=cap;};
        int x=ia%W,y=ia/W,ex=ib%W,ey=ib/W;
        double vx=b.x-a.x,vy=b.y-a.y,total=len(a,b)/S;
        int sx=(vx>0)-(vx<0),sy=(vy>0)-(vy<0);
        bool xb=!sx && std::fmod(a.x,double(S))==0,yb=!sy && std::fmod(a.y,double(S))==0;
        auto covered=[&](int xx,int yy){return safe(xx,yy) &&
             (!xb || xx==0 || safe(xx-1,yy)) && (!yb || yy==0 || safe(xx,yy-1));};
        if(!covered(x,y))return inf;
        double tx=sx?((x+(sx>0))*S-a.x)/vx:inf,ty=sy?((y+(sy>0))*S-a.y)/vy:inf;
        double stepx=sx?S/std::abs(vx):inf,stepy=sy?S/std::abs(vy):inf;
        double cost=0,t=0;
        for(int guard=0;guard<=W+H+2;++guard){
            if(!covered(x,y))return inf;
            double next=std::clamp(std::min(tx,ty),t,1.);
            cost+=(next-t)*terrain[y*W+x]*total;
            // At t=1 no new cell has positive length; however diagonal endpoint
            // contact must not slip through two blocked orthogonals.
            if(next>=1.){
                if(x!=ex && y!=ey && (!safe(ex,y)||!safe(x,ey)))return inf;
                return cost;
            }
            bool cx=tx<=ty+1e-12,cy=ty<=tx+1e-12;
            if(cx && cy && (!safe(x+sx,y)||!safe(x,y+sy)))return inf;
            if(cx){x+=sx;tx+=stepx;}if(cy){y+=sy;ty+=stepy;}
            t=next;
        }
        return inf;
    }
    bool prior(int a,int b)const{return f[a]<f[b] || (f[a]==f[b] && g[a]>g[b]);}
    void sw(int i,int j){std::swap(heap[i],heap[j]);pos[heap[i]]=i;pos[heap[j]]=j;}
    void up(int i){while(i){int j=(i-1)/2;if(!prior(heap[i],heap[j]))break;sw(i,j);i=j;}}
    int pop(){int a=heap[0];sw(0,int(heap.size())-1);heap.pop_back();pos[a]=-1;
        for(int i=0;2*i+1<int(heap.size());){int j=2*i+1;
            if(j+1<int(heap.size()) && prior(heap[j+1],heap[j]))++j;
            if(!prior(heap[j],heap[i]))break;sw(i,j);i=j;
        }return a;
    }
    // Fixed indexed heap (one entry/cell). Consistent geometric lower bound:
    // a factor of 10.5 is NOT admissible on a grid containing 10 or 9.
    NavStatus search(NavXY a,NavXY b,int limit,int& expanded,double& cost,double& distance){
        int src=cell(a),dst=cell(b);
        if(src<0 || dst<0 || !component[src] || component[src]!=component[dst])return NavStatus::no_path;
        if(!++stamp){std::fill(seen.begin(),seen.end(),0);++stamp;}
        heap.clear();int ex=dst%W,ey=dst/W;
        auto heuristic=[&](int x,int y){
            int u=std::abs(ex-x),v=std::abs(ey-y);
            double h=floor*(std::max(u,v)+(root2-1)*std::min(u,v));
            if(component[dst]==land_component){
                int q=y*W+x;
                for(int k=0;k<pivots;++k)h=std::max(h,std::abs(metric[dst][k]-metric[q][k]));
            }
            return h;
        };
        seen[src]=stamp;g[src]=0;f[src]=heuristic(src%W,src/W);pos[src]=0;
        heap.push_back(src);parent[src]=-1;
        while(!heap.empty()){
            if(expanded>=limit)return NavStatus::budget;
            int cur=pop();++expanded;if(cur==dst)break;
            int x=cur%W,y=cur/W;
            for(int i=0;i<8;++i){
                int xx=x+dx[i],yy=y+dy[i];
                if(!pass(xx,yy) || (i>=4 && (!pass(xx,y)||!pass(x,yy))))continue;
                int q=yy*W+xx;
                double d=g[cur]+(terrain[cur]+terrain[q])*.5*(i>=4?root2:1.);
                bool fresh=seen[q]!=stamp;
                if(!fresh && (pos[q]<0 || g[q]<=d))continue;
                parent[q]=cur;seen[q]=stamp;g[q]=d;f[q]=d+heuristic(xx,yy);
                if(fresh){pos[q]=int(heap.size());heap.push_back(q);}
                up(pos[q]);
            }
        }
        if(seen[dst]!=stamp || pos[dst]!=-1)return NavStatus::no_path;
        raw.clear();raw.push_back(b);
        for(int q=dst;q>=0;q=parent[q])raw.push_back(center(q));
        raw.push_back(a);std::reverse(raw.begin(),raw.end());
        raw.erase(std::unique(raw.begin(),raw.end()),raw.end());
        if(src==dst && std::isfinite(trace(a,b))){raw.clear();raw.push_back(a);if(a!=b)raw.push_back(b);}
        prefix.clear();prefix.push_back(0);
        for(size_t i=1;i<raw.size();++i){
            double c=trace(raw[i-1],raw[i]);if(!std::isfinite(c))return NavStatus::no_path;
            prefix.push_back(prefix.back()+c);
        }
        pulled.clear();pulled.push_back(a);
        for(size_t i=0;i+1<raw.size();){
            // Bound the probe span; distant endpoints do not bypass intermediate terrain.
            size_t next=std::min(raw.size()-1,i+32);
            for(;next>i+1;--next)if(trace(raw[i],raw[next],true)<=1.025*(prefix[next]-prefix[i])+1.e-9)break;
            pulled.push_back(raw[next]);i=next;
        }
        cooked.clear();cooked.push_back(a);
        for(size_t i=1;i+1<pulled.size();++i){
            auto prev=pulled[i-1],mid=pulled[i],next=pulled[i+1];
            double l=len(prev,mid),r=len(mid,next),cut=std::min({4.,l*.18,r*.18});
            auto before=mix(mid,prev,cut/l),after=mix(mid,next,cut/r);
            double rounded=trace(before,after,true),original=trace(before,mid)+trace(mid,after);
            if(cut>.01 && std::isfinite(rounded) && std::isfinite(original) && rounded<=1.025*original+1.e-9){
                cooked.push_back(before);cooked.push_back(after);
            }else cooked.push_back(mid);
        }
        if(pulled.size()>1)cooked.push_back(b);
        cost=0;distance=0;
        for(size_t i=1;i<cooked.size();++i){
            cost+=trace(cooked[i-1],cooked[i]);distance+=len(cooked[i-1],cooked[i]);
        }
        return std::isfinite(cost)?NavStatus::ready:NavStatus::no_path;
    }
};
Navigator::Navigator()=default;
Navigator::~Navigator()=default;
bool Navigator::load(const fs::path& grid,const fs::path& anchors_file,std::string_view sha) noexcept{
    p_.reset();result_.path.clear();result_.status=NavStatus::no_grid;result_.anchor_label={};
    try{
        require(valid_sha(sha));
        auto data=bytes(grid,60+N);
        constexpr std::array<unsigned char,8> magic={'T','G','N','A','V','1',0,0};
        require(data.size()==60+N && std::equal(magic.begin(),magic.end(),data.begin()));
        auto u32=[&](size_t p){return unsigned(data[p])|(unsigned(data[p+1])<<8)|
            (unsigned(data[p+2])<<16)|(unsigned(data[p+3])<<24);};
        require(u32(8)==W && u32(12)==H && u32(16)==S && u32(20)==W*S && u32(24)==H*S);
        constexpr char hex[]="0123456789abcdef";
        for(int i=0;i<32;++i)require(sha[2*i]==hex[data[28+i]>>4] && sha[2*i+1]==hex[data[28+i]&15]);
        auto p=std::make_unique<Impl>();p->terrain.assign(data.begin()+60,data.end());
        // No anchors is a supported walking-only bundle. An existing malformed
        // or atlas-mismatched anchor file rejects the bundle, never just its bad rows.
        if(!anchors_file.empty() && fs::symlink_status(anchors_file).type()!=fs::file_type::not_found)
            p->teleports=parse_anchors(anchors_file,sha);
        p->init();result_.path.reserve(2*budget+8);p_=std::move(p);
        return true;
    }catch(...){return false;}
}
bool Navigator::ready()const{return bool(p_);}
std::span<const NavAnchor> Navigator::anchors()const{return p_?std::span<const NavAnchor>(p_->teleports):std::span<const NavAnchor>{};}
bool Navigator::clear_segment(NavXY a,NavXY b)const{return p_ && std::isfinite(p_->trace(a,b));}
const NavPlan& Navigator::plan(std::optional<NavXY> live,NavXY target,double ppm,const Teleport* video){
    auto& r=result_;r.path.clear();r.teleport=r.video_anchor=false;r.anchor={};r.anchor_label={};
    r.meters=r.anchor_walk_m=0;r.saved_m=-1;r.expansions=0;r.raw_steps=r.pulled_vertices=0;
    if(!p_){r.status=NavStatus::no_grid;return r;}
    int dst=cell(target);
    if(dst<0 || !(ppm>0) || !std::isfinite(ppm) || (live && cell(*live)<0)){
        r.status=NavStatus::invalid;return r;
    }
    auto& p=*p_;
    if(!p.component[dst]){r.status=NavStatus::no_path;return r;}
    struct Choice{NavXY xy{};std::string_view label;double d{inf};bool video{};};
    // Only anchors in the target's land component can win. Evaluate the
    // three geometrically closest eligible official anchors plus the video anchor.
    std::array<Choice,4> choices{};
    for(const auto& a:p.teleports){
        if(p.component[cell(a.point)]!=p.component[dst])continue;
        auto c=Choice{a.point,a.label,len(a.point,target),false};
        for(int i=0;i<3;++i)if(c.d<choices[i].d)std::swap(c,choices[i]);
    }
    if(video && video->layer==0 && video->realm==Realm::normal && video->realm_index==0){
        NavXY a{video->x,video->y};int q=cell(a);
        if(q>=0 && p.component[q]==p.component[dst])choices[3]=Choice{a,video->label,len(a,target),true};
    }
    // A PLAN, including every candidate, never exceeds 28000 expansions.
    // For distant/no-fix queries, attempt short anchor walks first; this
    // leaves a usable recommendation when a verified long direct A* hits its cap.
    const bool long_walk=live && len(*live,target)>110.*ppm;
    double best=inf,walk_m=-1,anchor_m=0;
    NavStatus walk_status=NavStatus::no_fix;
    bool budget_hit=false;
    auto walk=[&]{
        double cost=inf,length=0;
        walk_status=p.search(*live,target,budget,r.expansions,cost,length);
        budget_hit|=walk_status==NavStatus::budget;
        if(walk_status==NavStatus::ready){
            walk_m=length/ppm;
            if(walk_m<=110. || cost<=best){
                r.raw_steps=std::max(0,int(p.raw.size())-1);r.pulled_vertices=int(p.pulled.size());
                r.path.assign(p.cooked.begin(),p.cooked.end());best=cost;r.teleport=false;
                r.anchor_label={};r.anchor={};r.video_anchor=false;r.anchor_walk_m=0;r.meters=walk_m;
            }
        }
    };
    if(live && !long_walk)walk();
    if(walk_m<0 || walk_m>110.){
        for(const auto& c:choices){
            if(c.d==inf || r.expansions>=budget)continue;
            if(c.d/S*p.floor+540.>=best)continue;
            double cost=inf,length=0;
            // Reserve work for other anchors/direct rather than letting a single
            // straight-line-near but winding anchor consume the entire plan.
            const int limit=std::min(budget,r.expansions+((long_walk || !live)?7000:budget));
            auto state=p.search(c.xy,target,limit,r.expansions,cost,length);
            budget_hit|=state==NavStatus::budget;
            if(state!=NavStatus::ready || cost+540.>=best)continue;
            best=cost+540.;anchor_m=length/ppm;r.raw_steps=std::max(0,int(p.raw.size())-1);r.pulled_vertices=int(p.pulled.size());
                r.path.assign(p.cooked.begin(),p.cooked.end());
            r.teleport=true;r.anchor=c.xy;r.video_anchor=c.video;r.anchor_label=c.label;
            r.anchor_walk_m=r.meters=anchor_m;
        }
    }
    if(long_walk)walk();
    if(best==inf){r.status=budget_hit?NavStatus::budget:(!live && choices[0].d==inf && choices[3].d==inf?
        NavStatus::no_fix:NavStatus::no_path);return r;}
    if(r.teleport && live && walk_status==NavStatus::budget && !long_walk){
        r.path.clear();r.teleport=r.video_anchor=false;r.anchor={};r.anchor_label={};
        r.anchor_walk_m=r.meters=0;r.status=NavStatus::budget;return r;
    }
    if(r.teleport && walk_m>=0)r.saved_m=std::max(0.,walk_m-anchor_m);
    r.status=NavStatus::ready;return r;
}
NavTurn nav_turn(double deg){
    if(!std::isfinite(deg))return NavTurn::straight;
    deg=std::remainder(deg,360.);double a=std::abs(deg);
    if(a<=28.)return NavTurn::straight;
    if(a<65.)return deg<0?NavTurn::slight_left:NavTurn::slight_right;
    if(a<=125.)return deg<0?NavTurn::left:NavTurn::right;
    return NavTurn::uturn;
}
double nav_deviation(std::span<const NavXY> v,NavXY p,double ppm){
    return ppm>0?project(v,p).d/ppm:inf;
}
NavXY nav_lookahead(std::span<const NavXY> v,NavXY p,double ppm,double ahead_m){
    if(v.empty() || !(ppm>0))return p;
    auto hit=project(v,p);auto cur=hit.point;
    double left=std::clamp(ahead_m,18.,26.)*ppm;
    for(size_t i=hit.edge+1;i<v.size();++i){
        double d=len(cur,v[i]);if(left<=d && d>0)return mix(cur,v[i],left/d);
        left-=d;cur=v[i];
    }
    return v.back();
}
NavCue nav_cue(std::span<const NavXY> v,NavXY p,double ppm){
    if(v.empty() || !(ppm>0))return {};
    auto hit=project(v,p);auto cur=hit.point;double distance=0;
    for(size_t i=hit.edge+1;i<v.size();++i){
        distance+=len(cur,v[i])/ppm;cur=v[i];
        if(i+1<v.size()){
            // Rounded corners generally contain a short transition chord;
            // use directions just outside it, not half of the actual turn.
            size_t a=i-1,b=i+1;
            while(a>0 && len(v[a],v[i])<8.)--a;
            while(b+1<v.size() && len(v[b],v[i])<8.)++b;
            double x=v[i].x-v[a].x,y=v[i].y-v[a].y,u=v[b].x-v[i].x,w=v[b].y-v[i].y;
            auto turn=nav_turn(std::atan2(x*w-y*u,x*u+y*w)*180./std::numbers::pi);
            if(turn!=NavTurn::straight)return {turn,distance};
        }
    }
    // A straight approach says "straight" until actually within walking range.
    return {distance<=6.?NavTurn::arrive:NavTurn::straight,distance};
}
}
