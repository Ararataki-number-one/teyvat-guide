#pragma once
#include "capture/frame.hpp"
#include "../../core/api/gtrack_c_api.h"
#include <vector>
namespace tg::locator {
inline Rect scan_region(int width,int height){return {0,0,width*35/100,height*4/10};}
inline bool verified(const gt_pose &p){return p.status==GT_GLOBAL && p.layer>=0 && std::isfinite(p.x) &&
    std::isfinite(p.y) && std::isfinite(p.score) && p.score>=.72 && p.score<=1.;}
inline bool cyan(const Byte *p){return p[0]>=175 && p[1]>=160 && p[2]<=95 && int(p[0])-int(p[2])>=85;}
inline std::vector<Rect> candidates(const Buffer<240,240> &image,int width,int height){
    if(width<320 || height<180 || width>16384 || height>16384) return {};
    const Rect scan=scan_region(width,height),base=hud_layout(width,height).map;
    const double k=std::min(width/1920.,height/1080.);
    std::vector<Byte> mask(240*240);
    for(int i=0;i<int(mask.size());++i) mask[i]=cyan(&image.bgra[4*i]);
    struct Dot {int x,y;double cost;};
    std::vector<Dot> dots;std::vector<int> queue;
    for(int i=0;i<int(mask.size());++i) if(mask[i]) {
        queue.clear();queue.push_back(i);mask[i]=0;int sx=0,sy=0,x0=240,y0=240,x1=0,y1=0;
        for(size_t j=0;j<queue.size();++j){
            const int u=queue[j],x=u%240,y=u/240;
            sx+=x;sy+=y;x0=std::min(x0,x);x1=std::max(x1,x);y0=std::min(y0,y);y1=std::max(y1,y);
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
                const int xx=x+dx,yy=y+dy,n=yy*240+xx;
                if(xx>=0 && xx<240 && yy>=0 && yy<240 && mask[n]){mask[n]=0;queue.push_back(n);}
            }
        }
        if(queue.size()<3 || queue.size()>800) continue;
        const double dx=(x1-x0+1)*scan.w/240.,dy=(y1-y0+1)*scan.h/240.;
        if(dx>48*k || dy>48*k || dx<2*k || dy<2*k)continue;
        int x=int(std::lround((sx/double(queue.size())+.5)*scan.w/240.));
        int y=int(std::lround((sy/double(queue.size())+.5)*scan.h/240.));
        dots.push_back({x,y,std::hypot(x-(base.x+base.w*.5),y-(base.y+base.h*.5))});
    }
    std::stable_sort(dots.begin(),dots.end(),[](auto &a,auto &b){return a.cost<b.cost;});
    std::vector<Rect> out;
    for(size_t j=0;j<std::min<size_t>(4,dots.size());++j) for(int n:{210,200,224}){
        int w=int(std::lround(n*k));Rect r{dots[j].x-w/2,dots[j].y-w/2,w,w};
        if(w>=32 && w<=2048 && r.fits(width,height) && std::find(out.begin(),out.end(),r)==out.end())out.push_back(r);
    }
    return out;
}
}
