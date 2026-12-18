#include "bigmap.hpp"
#include <cstdint>
#include <limits>
#include <utility>
#include <tuple>

namespace gt {
namespace {
// Detect corners at several GMAP pyramid levels. Use a fixed north-up
// descriptor; rotation is deliberately NOT a degree of freedom of the fit.
struct Corner {int x{},y{},score{};};
std::vector<Corner> corners(const Plane &a,int pitch) {
    std::vector<Corner> out;
    for(int y0=12;y0<a.h-12;y0+=pitch) for(int x0=12;x0<a.w-12;x0+=pitch) {
        Corner best{};
        for(int y=y0;y<std::min(a.h-12,y0+pitch);++y) {
            auto row=a.row(y);
            for(int x=x0;x<std::min(a.w-12,x0+pitch);++x) {
                const byte *p=row+x;
                int d=2*a.w;
                if(std::abs(p[2]-p[-2])+std::abs(p[d]-p[-d])<10) continue;
                int xx=0,yy=0,xy=0;
                for(int v:{-d,0,d}) for(int u:{-2,0,2}) {
                    auto q=p+v+u;
                    int gx=q[1]-q[-1],gy=q[a.w]-q[-a.w];
                    xx+=gx*gx;yy+=gy*gy;xy+=gx*gy;
                }
                int score=int((double(xx)*yy-double(xy)*xy)/(1+xx+yy));
                if(score>best.score) best={x,y,score};
            }
        }
        if(best.score>=120) out.push_back(best);
    }
    return out;
}

void blur(const Plane &src,Plane &dst) {
    dst.init(src.w,src.h);
    // Only the border is unfiltered. Avoid a second full-atlas traversal.
    std::copy_n(src.row(0),src.w,dst.row(0));
    if(src.h>1) std::copy_n(src.row(src.h-1),src.w,dst.row(src.h-1));
    for(int y=1;y<src.h-1;++y) {
        auto top=src.row(y-1),mid=src.row(y),bot=src.row(y+1);
        auto d=dst.row(y);
        d[0]=mid[0];d[src.w-1]=mid[src.w-1];
        for(int x=1;x<src.w-1;++x)
            d[x]=byte((4*mid[x]+2*(mid[x-1]+mid[x+1]+top[x]+bot[x])+
                       top[x-1]+top[x+1]+bot[x-1]+bot[x+1]+8)/16);
    }
}

using Bits=std::array<std::uint32_t,6>;
struct Pattern {
    std::array<int,384> delta;
    Pattern(int width,double scale) {
        std::uint32_t state=0xb6143f51;
        auto next=[&]{state=state*1664525+1013904223;return ((state>>16)/65535.-.5)*21;};
        for(auto &d:delta) {
            double x=next(),y=next();
            d=int(std::lround(x*scale))+width*int(std::lround(y*scale));
        }
    }
    Bits describe(const byte *p) const {
        Bits b{};
        for(int i=0;i<192;++i) if(p[delta[2*i]]<p[delta[2*i+1]])
            b[i/32]|=1u<<(i%32);
        return b;
    }
};

struct Feature {int x,y,mip,layer; Bits bits;};
struct Match {double u,v,x,y,approx;int distance,layer;};
struct Index {
    static constexpr int nb=4096,tables=8;
    std::vector<Feature> features;
    std::vector<int> starts,ids;
    static int bucket(const Bits &b,int i) {return nb*i+((b[i/2]>>(16*(i%2)))&(nb-1));}
    void build() {
        starts.assign(nb*tables+1,0);
        for(auto &f:features) for(int i=0;i<tables;++i) ++starts[1+bucket(f.bits,i)];
        for(std::size_t i=1;i<starts.size();++i) starts[i]+=starts[i-1];
        ids.resize(starts.back());
        auto next=starts;
        for(int j=0;j<int(features.size());++j)
            for(int i=0;i<tables;++i) ids[next[bucket(features[j].bits,i)]++]=j;
    }
    static int ones(std::uint32_t x) {
        // Portable branch-free population count, including x64 builds
        // without the optional POPCNT instruction.
        x-=(x>>1)&0x55555555u;
        x=(x&0x33333333u)+((x>>2)&0x33333333u);
        return int((((x+(x>>4))&0x0f0f0f0fu)*0x01010101u)>>24);
    }
    struct Best {int id{-1},distance{68},second{68};double radius{};};
    void consider(const Bits &a,double scale,Best &best) const {
        for(int i=0;i<tables;++i) {
            int key=bucket(a,i),begin=starts[key],end=starts[key+1];
            if(end-begin>112) continue; // nondiscriminative blank/edge patterns
            for(int n=begin;n<end;++n) {
                int id=ids[n];
                const auto &b=features[id].bits;
                int d=0;
                for(int k=0;k<6 && d<best.second;++k) d+=ones(a[k]^b[k]);
                if(d<best.distance) {
                    if(id!=best.id) best.second=best.distance;
                    best.id=id;best.distance=d;best.radius=scale;
                } else if(id!=best.id && d<best.second) best.second=d;
            }
        }
    }
    // Shared between a rolling view and the global index.
    static std::vector<Corner> candidates(const Plane &query,const Plane &smooth,int limit) {
        // Half-resolution close views cover few source-space cells; choose
        // more independent query corners instead of relaxing consensus.
        auto candidates=corners(smooth,query.w<=128?8:12);
        // Flat bright UI glyphs dominate the corner-energy ranking at
        // zoom-out. Prefer distributed terrain support, not white lettering.
        for(auto &p:candidates) {
            int bright=0;
            for(int j=-4;j<=4;j+=2) for(int i=-4;i<=4;i+=2)
                bright+=query.row(p.y+j)[p.x+i]>=234;
            if(bright>=3) p.score/=24;
        }
        if(int(candidates.size())>limit) {
            std::partial_sort(candidates.begin(),candidates.begin()+limit,candidates.end(),
                              [](auto &a,auto &b){return a.score>b.score;});
            candidates.resize(limit);
        }
        return candidates;
    }
    std::vector<Match> matches(const Plane &smooth,const std::vector<Corner> &points,double down) const {
        constexpr std::array<double,5> scales{.70,.84,1.,1.19,1.41};
        std::vector<Pattern> patterns;
        for(double r:scales) patterns.emplace_back(smooth.w,r);
        std::vector<Match> found;
        for(auto p:points) {
            if(p.x<16 || p.y<16 || p.x>=smooth.w-16 || p.y>=smooth.h-16) continue;
            Best best;
            for(int i=0;i<int(scales.size());++i)
                consider(patterns[i].describe(smooth.row(p.y)+p.x),scales[i],best);
            if(best.distance>54 || best.second<=best.distance+1 || (best.distance>=28 && best.distance*10>=best.second*9)) continue;
            auto &f=features[best.id];
            double m=double(1<<f.mip);
            found.push_back({p.x*down,p.y*down,f.x*m,f.y*m,m/(best.radius*down),best.distance,f.layer});
        }
        std::sort(found.begin(),found.end(),[](auto &a,auto &b){return a.distance<b.distance;});
        if(found.size()>160) found.resize(160);
        return found;
    }
};

constexpr int edge=256, big_levels=6;
constexpr double low_scale=.42, high_scale=16.5;
struct Fit {double x{},y{},s{};int layer{-1};};
struct Candidate {Fit f;int support{};};
struct Sample {float u,v,a,b;int q;};
struct Proof {double score{-1};bool accepted{};int quadrants{};};
constexpr std::size_t cap=10;
double offset(const Fit &a,const Fit &b) {
    return a.layer==b.layer ?
        (std::hypot(a.x-b.x,a.y-b.y)+108*std::abs(a.s-b.s))/a.s :
        std::numeric_limits<double>::infinity();
}
bool scale_ok(double s) {return s>=low_scale && s<=high_scale;}
double residual(const Fit &f,const Match &m) {
    double x=m.x-f.x-(m.u-edge*.5+.5)*f.s;
    double y=m.y-f.y-(m.v-edge*.5+.5)*f.s;
    return x*x+y*y;
}
void retain(std::vector<Candidate> &hits,Candidate incoming) {
    for(auto &a:hits) {
        if(offset(a.f,incoming.f)<15.) {
            if(incoming.support>a.support) a=incoming;
            return;
        }
    }
    if(hits.size()<cap) hits.push_back(incoming);
    else {
        auto at=std::min_element(hits.begin(),hits.end(),[](auto a,auto b){return a.support<b.support;});
        if(incoming.support>at->support) *at=incoming;
    }
}
std::vector<Candidate> consensus(const std::vector<Match> &m,double down) {
    std::vector<Candidate> hits;
    int count=int(m.size());
    for(int i=0;i<count;++i) for(int j=0;j<i;++j) {
        auto &a=m[i],&b=m[j];
        if(a.layer!=b.layer) continue;
        double u=b.u-a.u,v=b.v-a.v,d=u*u+v*v;
        if(d<1500) continue;
        double x=b.x-a.x,y=b.y-a.y,s=(u*x+v*y)/d;
        if(s<low_scale*.95 || s>high_scale*1.05 ||
           std::abs(a.approx-s)>.42*s || std::abs(b.approx-s)>.42*s ||
           std::abs(v*x-u*y)>4.5*down*s*std::sqrt(d)) continue;
        Fit f{(a.x+b.x-(a.u+b.u-edge+1)*s)*.5,(a.y+b.y-(a.v+b.v-edge+1)*s)*.5,s,a.layer};
        int support=0;
        double r=9.*down*down*s*s;
        for(auto &q:m) support+=q.layer==a.layer && residual(f,q)<r;
        if(support>=5) retain(hits,{f,support});
    }
    for(auto &[f,n]:hits) {
        for(double tol:{3.4,2.7,2.25}) {
            double u=0,v=0,x=0,y=0,d=0,a=0;
            n=0;
            for(auto &p:m) if(f.layer==p.layer && residual(f,p)<tol*tol*down*down*f.s*f.s) {
                double i=p.u-edge*.5+.5,j=p.v-edge*.5+.5;
                u+=i;v+=j;x+=p.x;y+=p.y;
                d+=i*i+j*j;a+=i*p.x+j*p.y;++n;
            }
            if(n<5 || d*n-u*u-v*v<1) {n=0;break;}
            double s=(a*n-u*x-v*y)/(d*n-u*u-v*v);
            if(s<low_scale*.95 || s>high_scale*1.05) {n=0;break;}
            f={(x-u*s)/n,(y-v*s)/n,std::clamp(s,low_scale,high_scale),f.layer};
        }
    }
    std::erase_if(hits,[](auto &i){return i.support<5;});
    return hits;
}

struct Acc {
    int n{};
    double a{},b{},aa{},ab{},bb{};
    void add(double p,double q) {++n;a+=p;b+=q;aa+=p*p;ab+=p*q;bb+=q*q;}
    double ncc(double threshold) const {
        if(n<8) return -1;
        const double u=aa-a*a/n,v=bb-b*b/n,c=ab-a*b/n;
        if(u<n*threshold || v<n*threshold) return -1;
        return c/std::sqrt(u*v);
    }
};
using Layer=std::array<Plane,big_levels>;
}
struct BigMap::Impl {
    Index index;
    std::vector<Layer> maps;
    Plane query,luma,smooth,half,scratch;
    std::vector<Sample> verify_points,refine_points,search_points;
    std::vector<byte> mask;
    Fit last{},older{};
    double last_time{-1},good_time{-1};
    int first{},history{};
    explicit Impl(const std::filesystem::path &path,int layer) {
        Map map(path);
        auto &h=map.info();
        if(layer < -1 || layer>=int(h.layers)) throw std::invalid_argument("invalid big map layer");
        auto pixels=std::uint64_t(h.width)*h.height;
        const int count=layer<0?int(h.layers):1;
        // Bound working-set cost; an atlas with many large layers must be
        // configured for the desired layer, not silently searched partially.
        while(first<1 && (pixels>>2*first)>40000000) ++first;
        if((pixels>>2*first)*count>100000000)
            throw std::invalid_argument("big map index needs an explicit layer for this atlas");
        maps.resize(h.layers);
        for(int z=0;z<int(h.layers);++z) {
            if(layer>=0 && z!=layer) continue;
            auto &p=maps[z];
            for(int mip=first;mip<big_levels;++mip) {
                if(mip<int(gt::levels)) {
                    auto &lv=map.level(z,mip);
                    map.region(z,mip,0,0,int(lv.width),int(lv.height),p[mip]);
                } else gt::half(p[mip-1],p[mip],scratch);
                if(p[mip].w<32 || p[mip].h<32) break;
                blur(p[mip],smooth);
                Pattern pattern(smooth.w,1.);
                for(auto &c:corners(smooth,mip==0 && pixels>12000000?18:12))
                    index.features.push_back({c.x,c.y,mip,z,pattern.describe(smooth.row(c.y)+c.x)});
            }
        }
        // The query planes are only 256-square after bootstrap. Release
        // temporary full-layer capacities before building the lookup table.
        smooth=Plane{};scratch=Plane{};
        index.build();
    }
    void reset() noexcept {last={};older={};last_time=good_time=-1;history=0;}
    bool prepare(const byte *pix,int stride,int fmt) {
        int bpp=fmt==GT_RGB8?3:fmt;
        luma.init(edge,edge);
        mask.assign(edge*edge,0);
        for(int y=0;y<edge;++y) {
            auto row=pix+std::size_t(y)*stride;
            auto out=luma.row(y);
            for(int x=0;x<edge;++x) {
                const byte *p=row+x*bpp;
                if(bpp==1) out[x]=*p;
                else {
                    int b=p[fmt==GT_RGB8?2:0],g=p[1],r=p[fmt==GT_RGB8?0:2];
                    out[x]=luminance(r,g,b);
                    // Small, saturated glyphs or near-white text may have
                    // strong artificial features. Exclude only active edges
                    // around them below, not an entire bright terrain cell.
                    mask[y*edge+x]=std::max({r,g,b})-std::min({r,g,b})>66;
                }
            }
        }
        blur(luma,query);
        auto sample=[&](std::vector<Sample> &out,int pitch) {
            out.clear();
            for(int y=5;y<edge-5;y+=pitch) for(int x=5;x<edge-5;x+=pitch) {
                auto p=query.row(y)+x;
                int a=*p,e=4*a-p[-3]-p[3]-p[-3*edge]-p[3*edge];
                // Very sharp near-white or saturated marks are likely UI;
                // clipping the remaining high-pass values limits their effect.
                if((mask[y*edge+x] || luma.row(y)[x]>238) && std::abs(e)>19) continue;
                out.push_back({float(x)-127.5f,float(y)-127.5f,float(a),
                               float(std::clamp(e,-48,48)), (x>=128)+2*(y>=128)});
            }
        };
        sample(search_points,17);sample(refine_points,10);sample(verify_points,4);
        Acc a;
        for(auto &p:verify_points) a.add(p.a,p.b);
        return a.n>300 && a.aa-a.a*a.a/a.n>a.n*30 && a.bb-a.b*a.b/a.n>a.n*17;
    }
    const Plane &plane(Fit f,int &mip) const {
        mip=f.s<1.?first:std::clamp(int(std::lround(std::log2(f.s))),first,big_levels-1);
        auto &layer=maps[f.layer];
        while(mip>first && layer[mip].w<32) --mip;
        return layer[mip];
    }
    static float linear(const Plane &map,float x,float y) {
        int i=int(x),j=int(y);
        float a=x-i,b=y-j;
        const byte *p=map.row(j)+i,*q=p+map.w;
        return (1-b)*((1-a)*p[0]+a*p[1])+b*((1-a)*q[0]+a*q[1]);
    }
    Proof score(Fit f,const std::vector<Sample> &points,int mode) const {
        int m;
        const auto &map=plane(f,m);
        float k=1.f/(1<<m);
        float x=f.x*k,y=f.y*k,s=f.s*k,d=std::max(1.5f,3*s);
        Acc raw[4],hp[4],all_a,all_b;
        for(auto &p:points) {
            float u=x+p.u*s,v=y+p.v*s;
            if(u<d || v<d || u>=map.w-d-1 || v>=map.h-d-1) continue;
            float b=linear(map,u,v);
            all_a.add(p.a,b);
            if(mode==0) continue;
            float h=std::clamp(4*b-linear(map,u-d,v)-linear(map,u+d,v)
                                -linear(map,u,v-d)-linear(map,u,v+d),-48.f,48.f);
            all_b.add(p.b,h);
            if(mode==2) {raw[p.q].add(p.a,b);hp[p.q].add(p.b,h);}
        }
        if(all_a.n<points.size()*.45) return {};
        double a=all_a.ncc(12);
        if(mode==0) return {a,false};
        double b=all_b.ncc(12);
        double total=.72*a+.28*b;
        if(mode==1) return {total,false};
        int quadrants=0;
        for(int i=0;i<4;++i) {
            if(raw[i].n<35) continue;
            double c=raw[i].ncc(14),e=hp[i].ncc(12);
            quadrants+=(.72*c+.28*e>=.42 && e>=.27);
        }
        const bool broad=all_a.n>=points.size()*.48 && quadrants>=3 && total>=.65 && b>=.38;
        const bool partial=quadrants>=2 && total>=.72 && b>=.42;
        return {total,broad || partial,quadrants};
    }
    Fit optimize(Fit fit,bool broad,bool outer=false) const {
        // Bounded coarse translation and scale search. Once in the correct
        // basin, each stage uses finer independently sampled photometrics.
        if(broad) {
            Fit winner=fit;
            double best=-2.;
            const int radius=outer?10:4;
            for(int dz=-3;dz<=3;++dz) for(int dy=-radius;dy<=radius;++dy) for(int dx=-radius;dx<=radius;++dx) {
                if(outer && std::max(std::abs(dx),std::abs(dy))<=4) continue;
                Fit p{fit.x+dx*11*fit.s,fit.y+dy*11*fit.s,
                    std::clamp(fit.s*(1+dz*.065),low_scale,high_scale),fit.layer};
                auto s=score(p,search_points,0).score;
                if(s>best) {best=s;winner=p;}
            }
            fit=winner;
        }
        for(double step:{3.4,1.45,.62,.27}) {
            Fit winner=fit;
            double best=-2.;
            for(int dz=-1;dz<=1;++dz) for(int dy=-1;dy<=1;++dy) for(int dx=-1;dx<=1;++dx) {
                Fit p{fit.x+dx*step*fit.s,fit.y+dy*step*fit.s,
                    std::clamp(fit.s*(1+dz*step/64),low_scale,high_scale),fit.layer};
                auto s=score(p,refine_points,1).score;
                if(s>best) {best=s;winner=p;}
            }
            fit=winner;
        }
        return fit;
    }
    // Local-only proposal; use a sparse, independent luminance lattice
    // during descent. No proposal (including exact prediction) is published
    // without the dense high-pass/quadrant proof and displaced rival check.
    Fit fast_optimize(Fit fit) const {
        double best=score(fit,search_points,0).score;
        for(double step:{2.4,1.,.42,.16}) {
            Fit winner=fit;
            for(int dz=-1;dz<=1;++dz) for(int dy=-1;dy<=1;++dy) for(int dx=-1;dx<=1;++dx) {
                if(!dx && !dy && !dz) continue;
                Fit p{fit.x+dx*step*fit.s,fit.y+dy*step*fit.s,
                    std::clamp(fit.s*(1+dz*step/64.),low_scale,high_scale),fit.layer};
                double s=score(p,search_points,0).score;
                if(s>best) {best=s;winner=p;}
            }
            fit=winner;
        }
        return fit;
    }
    std::pair<Fit,Proof> locked(Fit fit,bool fast=false) const {
        auto p=score(fit,verify_points,2);
        if(!p.accepted || (fast && (p.score<.78 || p.quadrants<3))) return {};
        double other=-1;
        // Verify a physically separate peak, not the adjacent subpixel
        // samples of the reported solution. Include a scale-only alias.
        for(int dz:{-1,0,1}) for(int dy:{-1,0,1}) for(int dx:{-1,0,1}) {
            if(!dx && !dy && !dz) continue;
            if(fast && std::abs(dx)+std::abs(dy)+std::abs(dz)!=1) continue;
            Fit rival{fit.x+dx*18*fit.s,fit.y+dy*18*fit.s,
                       std::clamp(fit.s*(1+dz*.19),low_scale,high_scale),fit.layer};
            if(offset(fit,rival)<15) continue;
            other=std::max(other,score(rival,refine_points,1).score);
        }
        if(p.score<other+.06) return {};
        return {fit,p};
    }
    gt_bigmap_pose track(const byte *pixels,int w,int h,int stride,int fmt,double time,int flags) {
        const double nan=std::numeric_limits<double>::quiet_NaN();
        const gt_bigmap_pose lost{nan,nan,0,0,-1,GT_LOST};
        if(!pixels || w!=edge || h!=edge || (fmt!=GT_GRAY8 && fmt!=GT_RGB8 && fmt!=GT_BGR8 && fmt!=GT_BGRA8) ||
           stride<w*(fmt==GT_RGB8?3:fmt) || stride>1<<20 || !std::isfinite(time) || time<0 ||
           time<last_time || (flags!=GT_LOCAL_ONLY && flags!=GT_GLOBAL_ONLY && flags!=GT_AUTO))
            throw std::invalid_argument("invalid 256x256 big map crop, timestamp or flags");
        last_time=time;
        if(time-good_time>1.2) {last={};history=0;}
        if(!prepare(pixels,stride,fmt)) return lost;
        auto publish=[&](Fit f,Proof proof,int status) {
            older=last;last=f;good_time=time;
            history=status==GT_GLOBAL?1:std::min(history+1,2);
            return gt_bigmap_pose{f.x,f.y,f.s,proof.score,f.layer,status};
        };
        if(flags!=GT_GLOBAL_ONLY && history && time-good_time<=1.2) {
            Fit prediction=last;
            if(history>=2) {
                prediction.x+=std::clamp(last.x-older.x,-24*last.s,24*last.s);
                prediction.y+=std::clamp(last.y-older.y,-24*last.s,24*last.s);
                prediction.s=std::clamp(last.s+std::clamp(last.s-older.s,-.15*last.s,.15*last.s),
                                        low_scale,high_scale);
            }
            auto [f,p]=locked(fast_optimize(prediction),true);
            if(!p.accepted) std::tie(f,p)=locked(optimize(prediction,true));
            if(p.accepted) return publish(f,p,GT_LOCAL);
            // One bounded outer annulus for a single-frame flick. Never
            // pay for these offsets after a good fast or ordinary broad
            // proof. Reuse full verification and the 26-rival ambiguity
            // checks, and require strong distributed support this far out.
            std::tie(f,p)=locked(optimize(prediction,true,true));
            if(p.accepted && p.quadrants>=3 && p.score>=.78) return publish(f,p,GT_LOCAL);
        }
        if(flags==GT_LOCAL_ONLY) return lost;
        std::vector<Candidate> candidates;
        // A broad index covers source scale changes continuously through
        // three octaves; the pyramid search is never an arbitrary world
        // position prior. A half-scale query is an extra disjoint proposal.
        for(int down:{1,2}) {
            if(down==1) smooth=query;
            else {gt::half(luma,half,scratch);blur(half,smooth);}
            auto &input=down==1?luma:half;
            auto m=index.matches(smooth,Index::candidates(input,smooth,320),down);
            for(auto i:consensus(m,down)) retain(candidates,i);
        }
        Fit winner{};
        Proof best;
        double runner=-1;
        std::vector<std::pair<Fit,Proof>> evaluated;
        for(auto &i:candidates) {
            auto f=optimize(i.f,false);
            auto p=score(f,verify_points,2);
            // With no trusted history a two-quadrant crop must also have
            // stronger independent, descriptor-level geometric consensus.
            if(p.quadrants==2 && i.support<8) p.accepted=false;
            evaluated.emplace_back(f,p);
            if(p.accepted && p.score>best.score) {best=p;winner=f;}
        }
        if(!best.accepted) return lost;
        for(auto &[f,p]:evaluated)
            if(offset(winner,f)>=15.) runner=std::max(runner,p.score);
        if(best.score<runner+.06 || !locked(winner).second.accepted) return lost;
        return publish(winner,best,GT_GLOBAL);
    }
};
BigMap::BigMap(const std::filesystem::path &p,int layer):impl_(std::make_unique<Impl>(p,layer)){}
BigMap::~BigMap()=default;
void BigMap::reset() noexcept {impl_->reset();}
gt_bigmap_pose BigMap::track(const byte *pixels,int width,int height,int stride,int fmt,double time,int flags) {
    return impl_->track(pixels,width,height,stride,fmt,time,flags);
}
}
