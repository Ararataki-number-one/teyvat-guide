#pragma once
#include "../map/gmap.hpp"
#include <cstring>

namespace gt {
// Recenter a previously valid, immutable level-0 patch of the same layer.
// The common rectangle is byte-identical even across clamped map borders.
// Invalidate the caller's cache tag *before* entry: a failed new-tile
// checksum must not leave a partially moved patch marked usable.
inline void move_patch(Map &map,unsigned layer,int x,int y,int dx,int dy,
                       Plane &gray,Plane &edge,Plane &tmp,Plane &tmp_edge) {
    const int w=gray.w,h=gray.h;
    const int sx=std::abs(dx),sy=std::abs(dy);
    if(sx>=w/2 || sy>=h/2) {
        map.region(layer,0,x,y,w,h,gray,&edge);
        return;
    }
    // Source (i+dx,j+dy) becomes destination (i,j). Descend iff a source
    // row is above its destination; memmove handles horizontal overlap.
    int left=std::max(0,-dx),top=std::max(0,-dy);
    for(auto *plane:{&gray,&edge}) for(int k=0;k<h-sy;++k) {
        int j=top+(dy<0?h-sy-1-k:k);
        std::memmove(plane->row(j)+left,plane->row(j+dy)+left+dx,w-sx);
    }
    // Use the normal verified map reader for both entering strips; never
    // sample the old patch beyond the overlap or drop a checksum check.
    auto strip=[&](int i,int j,int width,int height) {
        map.region(layer,0,x+i,y+j,width,height,tmp,&tmp_edge);
        for(int row=0;row<height;++row) {
            std::copy_n(tmp.row(row),width,gray.row(j+row)+i);
            std::copy_n(tmp_edge.row(row),width,edge.row(j+row)+i);
        }
    };
    if(sy) strip(0,dy<0?0:h-sy,w,sy);
    if(sx) strip(dx<0?0:w-sx,top,sx,h-sy);
}
} // namespace gt
