#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tg {
struct AlphaRect {
    int left{},top{},right{},bottom{};
    bool empty() const {return right<=left || bottom<=top;}
    std::uint64_t area() const {
        return empty()?0:std::uint64_t(right-left)*std::uint64_t(bottom-top);
    }
    void include(AlphaRect r) {
        if(r.empty()) return;
        if(empty()) {*this=r;return;}
        left=std::min(left,r.left);top=std::min(top,r.top);
        right=std::max(right,r.right);bottom=std::max(bottom,r.bottom);
    }
    bool operator==(const AlphaRect &) const=default;
};
struct AlphaPlan {
    std::vector<AlphaRect> copy,clear;
    AlphaRect dirty;
    std::uint64_t copied_pixels() const {
        std::uint64_t n=0;
        for(const auto &r:copy) n+=r.area();
        return n;
    }
    std::uint64_t cleared_pixels() const {
        std::uint64_t n=0;
        for(const auto &r:clear) n+=r.area();
        return n;
    }
};

// D2D still owns the original antialiased artwork. These are conservative
// damage tiles, never hit regions. Actual premultiplied alpha decides hits.
class AlphaTiles {
    static constexpr int pitch=32;
    int width_{},height_{},cols_{},rows_{};
    std::vector<std::uint8_t> marked_;
    template<class Test>
    std::vector<AlphaRect> runs(Test on,int bridge=0) const {
        std::vector<AlphaRect> out;
        // Adjacent rows with identical run bounds become one GPU command.
        std::vector<int> previous,current;
        for(int y=0;y<rows_;++y) {
            current.clear();
            int scan=0;
            while(scan<cols_) {
                while(scan<cols_ && !on(y*cols_+scan)) ++scan;
                if(scan==cols_) break;
                const int first=scan++;
                int last=first;
                while(scan<cols_ && scan-last<=bridge+1) {
                    if(on(y*cols_+scan)) last=scan;
                    ++scan;
                }
                // We may have examined one gap past the last marked cell.
                scan=last+1;
                const int left=first*pitch,right=std::min((last+1)*pitch,width_);
                const int bottom=std::min((y+1)*pitch,height_);
                auto it=std::lower_bound(previous.begin(),previous.end(),left,
                    [&](int i,int x){return out[i].left<x;});
                if(it!=previous.end() && out[*it].left==left && out[*it].right==right) {
                    out[*it].bottom=bottom;current.push_back(*it);
                } else {
                    current.push_back(int(out.size()));
                    out.push_back({left,y*pitch,right,bottom});
                }
            }
            previous.swap(current);
        }
        return out;
    }
    static std::uint64_t cost(const std::vector<AlphaRect> &rects) {
        // Small copies have nonzero driver overhead. Compare transfer plus
        // a conservative 8 KiB equivalent per requested GPU copy, not a
        // benchmark of how a particular driver schedules those commands.
        std::uint64_t n=2048*rects.size();
        for(const auto &r:rects) n+=r.area();
        return n;
    }
public:
    static constexpr std::size_t max_gpu_copies=120;
    void reset(int w=0,int h=0) {
        width_=std::clamp(w,0,16384);height_=std::clamp(h,0,16384);
        cols_=(width_+pitch-1)/pitch;rows_=(height_+pitch-1)/pitch;
        marked_.assign(std::size_t(cols_)*rows_,0);
    }
    void clear() {std::fill(marked_.begin(),marked_.end(),0);}
    void full() {std::fill(marked_.begin(),marked_.end(),1);}
    void add(double left,double top,double right,double bottom) {
        if(!std::isfinite(left) || !std::isfinite(top) ||
           !std::isfinite(right) || !std::isfinite(bottom) || right<=left || bottom<=top) return;
        int a=int(std::floor(std::clamp(left,0.,double(width_))));
        int b=int(std::floor(std::clamp(top,0.,double(height_))));
        int c=int(std::ceil(std::clamp(right,0.,double(width_))));
        int d=int(std::ceil(std::clamp(bottom,0.,double(height_))));
        if(a>=c || b>=d) return;
        a/=pitch;b/=pitch;c=(c-1)/pitch;d=(d-1)/pitch;
        for(int y=b;y<=d;++y)
            std::fill(marked_.begin()+y*cols_+a,marked_.begin()+y*cols_+c+1,1);
    }
    AlphaPlan plan(const AlphaTiles &previous) const {
        const bool compatible=previous.width_==width_ && previous.height_==height_;
        auto on=[&](int i){return marked_[i]!=0;};
        AlphaPlan out;
        auto exact=runs(on);
        for(const auto &r:exact) out.dirty.include(r);
        if(!out.dirty.empty()) {
            if(exact.size()>max_gpu_copies || cost(exact)>out.dirty.area()+2048) {
                // Compare two increasingly wider bridges against a single
                // bounded copy. All candidates strictly cover current ink;
                // any included gap comes from the freshly transparent GPU image.
                out.copy={out.dirty};
                auto candidate=runs(on,1);
                if(candidate.size()<=max_gpu_copies && cost(candidate)<cost(out.copy))
                    out.copy.swap(candidate);
                if(out.copy.size()==1) {
                    candidate=runs(on,3);
                    if(candidate.size()<=max_gpu_copies && cost(candidate)<cost(out.copy))
                        out.copy.swap(candidate);
                }
            } else out.copy.swap(exact);
        }
        if(compatible) {
            out.clear=runs([&](int i){return previous.marked_[i] && !on(i);});
            for(const auto &r:out.clear) out.dirty.include(r);
        }
        return out;
    }
};
} // namespace tg
