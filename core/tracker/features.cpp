#include "features.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace gt {
namespace {
struct Point {
    int x{},y{},score{};
    std::array<std::uint64_t,4> bits{};
};
constexpr int limit=180;
struct Features {
    std::array<Point,limit> points{};
    int size{};
    auto begin() {return points.begin();}
    auto end() {return points.begin()+size;}
    void push(Point p) {
        // Bounded min-heap: never allocate one feature per map cell.
        auto stronger=[](const Point &a,const Point &b){return a.score>b.score;};
        if(size<limit) {
            points[size++]=p;
            if(size==limit) std::make_heap(begin(),end(),stronger);
        } else if(p.score>points.front().score) {
            std::pop_heap(begin(),end(),stronger);
            points.back()=p;std::push_heap(begin(),end(),stronger);
        }
    }
};
constexpr std::array<int,16> dx{0,1,2,3,3,3,2,1,0,-1,-2,-3,-3,-3,-2,-1};
constexpr std::array<int,16> dy{-3,-3,-2,-1,0,1,2,3,3,3,2,1,0,-1,-2,-3};
int fast9(const Plane &a,int x,int y) {
    int m=a.row(y)[x],lo=m-13,hi=m+13;
    // Every cyclic run of nine includes an adjacent cardinal pair.
    int n=a.row(y-3)[x],e=a.row(y)[x+3],s=a.row(y+3)[x],w=a.row(y)[x-3];
    if(!(((n>hi || s>hi) && (e>hi || w>hi)) ||
         ((n<lo || s<lo) && (e<lo || w<lo)))) return 0;
    std::uint32_t high=0,low=0;
    int sum=0;
    for(int k=0;k<16;++k) {
        int v=a.row(y+dy[k])[x+dx[k]];
        high|=std::uint32_t(v>hi)<<k;low|=std::uint32_t(v<lo)<<k;
        sum+=std::abs(v-m);
    }
    auto run9=[](std::uint32_t mask) {
        mask|=mask<<16;
        auto run=mask&(mask>>1);
        run&=run>>2;run&=run>>4;
        return (run&(mask>>8))!=0;
    };
    return run9(high)||run9(low)?sum:0;
}
// Quantize descriptor orientation (not map or view yaw) at 2 degrees. Build
// each BRIEF sampling pair once, rather than 512 trig/rounds per corner.
struct Patterns {
    struct Offset {std::int8_t x,y;};
    static constexpr int angles=180;
    std::array<std::array<Offset,512>,angles> rows;
    Patterns() {
        for(int i=0;i<angles;++i) {
            double theta=i*(2*std::numbers::pi/angles),c=std::cos(theta),s=std::sin(theta);
            std::uint32_t state=0x81ab19u;
            auto coord=[&]{state=state*1664525u+1013904223u;return int((state>>16)%15)-7;};
            for(auto &item:rows[i]) {
                int x=coord(),y=coord();
                item={std::int8_t(std::lround(c*x-s*y)),std::int8_t(std::lround(s*x+c*y))};
            }
        }
    }
};
void describe(Point &p,const Plane &a) {
    int mx=0,my=0;
    for(int y=-7;y<=7;++y) for(int x=-7;x<=7;++x) if(x*x+y*y<=49) {
        int v=a.row(p.y+y)[p.x+x];mx+=v*x;my+=v*y;
    }
    static const Patterns bank;
    constexpr int count=Patterns::angles;
    double theta=std::atan2(double(my),double(mx));
    int bin=(int(std::lround(theta*(count/(2*std::numbers::pi))))+count)%count;
    const auto &pairs=bank.rows[bin];
    auto sample=[&](int n) {
        auto d=pairs[n];
        return a.row(p.y+d.y)[p.x+d.x];
    };
    for(int i=0;i<256;++i) if(sample(2*i)<sample(2*i+1))
        p.bits[i/64]|=std::uint64_t(1)<<(i%64);
}
Features extract(const Plane &a,const Plane &valid) {
    Features f;
    for(int by=11;by<a.h-11;by+=8) for(int bx=11;bx<a.w-11;bx+=8) {
        Point best{};
        for(int y=by;y<std::min(by+8,a.h-11);++y)
            for(int x=bx;x<std::min(bx+8,a.w-11);++x) {
                if(valid.row(y)[x]<125) continue;
                int score=fast9(a,x,y);
                if(score>best.score) best={x,y,score};
            }
        if(best.score) f.push(best);
    }
    for(auto &p:f) describe(p,a);
    return f;
}
} // namespace

Consensus verify_features(const Plane &query,const Plane &valid,const Plane &map) {
    auto a=extract(query,valid),b=extract(map,valid);
    struct Match {int x,y;};
    std::array<Match,limit> matches;
    int count=0;
    for(auto &p:a) {
        // A best distance <=77 needs a runner-up of at most 103 to resolve
        // the ratio test. Larger distances are equivalent to the sentinel.
        int best=104,next=104;
        Match shift{};
        for(auto &q:b) {
            int d=0;
            for(int k=0;k<4 && d<next;++k) d+=std::popcount(p.bits[k]^q.bits[k]);
            if(d<best) {next=best;best=d;shift={q.x-p.x,q.y-p.y};}
            else if(d<next) next=d;
        }
        if(best<78 && best*4<next*3) matches[count++]=shift;
    }
    Consensus result{count};
    // Exhaustive 1-point translation consensus (deterministic RANSAC).
    for(int i=0;i<count;++i) {
        int n=0;double x=0,y=0;
        for(int j=0;j<count;++j) {
            auto q=matches[j];
            int u=matches[i].x-q.x,v=matches[i].y-q.y;
            if(u*u+v*v<=4) {++n;x+=q.x;y+=q.y;}
        }
        if(n>result.inliers) {result.inliers=n;result.tx=x/n;result.ty=y/n;}
    }
    return result;
}
} // namespace gt
