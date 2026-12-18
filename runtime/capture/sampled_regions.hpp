#pragma once
#include "frame.hpp"

namespace tg {
// Same predicates/limits as the actual sampler. Windows overlapping a sample
// must separately pass the affinity/style gate; titles never grant access.
// A window outside these ROIs contributes no pixels to this frame.
struct SampledRegions {
    std::array<Rect,4> boxes{};
    int count{};
    bool valid{},big{};
    SampledRegions(const Layout &l,int width,int height,bool aux,bool probe) {
        auto add=[&](Rect r) {
            boxes[count++]=r;
            return r.fits(width,height) && r.w<=2048 && r.h<=2048;
        };
        valid=add(l.map);
        if(aux) {
            const bool prompt_ok=add(l.prompt),loot_ok=add(l.loot);
            valid=valid && prompt_ok && loot_ok;
        }
        auto crop=bigmap_crop(width,height);
        big=probe && crop.fits(width,height) && crop.w<=2048 && crop.h<=2048;
        if(big) add(crop);
    }
    // Inclusive upper-left, exclusive lower-right, like IntersectRect.
    // The source origin comes from a verified ClientToScreen corner pair.
    bool touches(int ox,int oy,int left,int top,int right,int bottom) const noexcept {
        if(!valid) return true; // fail closed; caller also denies invalid ROIs separately
        if(left>=right || top>=bottom) return false;
        for(int i=0;i<count;++i) {
            const auto &r=boxes[i];
            std::int64_t x=std::int64_t(ox)+r.x,y=std::int64_t(oy)+r.y;
            if(x<right && y<bottom && x+r.w>left && y+r.h>top) return true;
        }
        return false;
    }
};
} // namespace tg
