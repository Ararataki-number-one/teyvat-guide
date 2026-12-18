#include "tracker.hpp"
#include "features.hpp"
#include "glare.hpp"
#include "patch.hpp"
#include <limits>

namespace gt {
namespace {
void check_time(double t) {
    if(!std::isfinite(t) || t<0 || t>1e12) throw std::invalid_argument("invalid timestamp");
}
double fit(double l,double c,double r) {
    double denom=2*(l+r-2*c);
    if(denom>=-1e-5) return 0;
    return std::clamp((l-r)/denom,-.5,.5);
}
}

Tracker::Tracker(const std::filesystem::path &path):map_(path) {
    // Default 240x240 BGRA ROI and scale=1: allocate even the largest local
    // search radius at open. A changed geometry/scale may grow these once.
    constexpr int size=225,patch=size+97+15+64;
    for(auto p:{&query_.gray[0],&query_.weight[0],&query_.radial}) p->data.reserve(size*size);
    query_.mask.data.reserve(240*240);query_.raw.data.reserve(240*240);
    for(auto p:{&local_gray_,&local_edge_,&region_,&edges_}) p->data.reserve(patch*patch);
}
void Peaks::add(Candidate p,int separation) {
    if(p.score<=-.5 || (count==int(items.size()) && p.score<=items[count-1].score)) return;
    int slot=count;
    for(int i=0;i<count;++i) {
        auto &q=items[i];
        if(p.layer==q.layer && std::abs(p.x-q.x)<=separation && std::abs(p.y-q.y)<=separation) {
            if(q.score>=p.score) return;
            slot=i; break;
        }
    }
    if(slot==count) {
        if(count<int(items.size())) ++count;
        else --slot;
    }
    while(slot>0 && items[slot-1].score<p.score) {
        items[slot]=items[slot-1]; --slot;
    }
    items[slot]=p;
}

int Tracker::make_kernel(int mip,int step,int stride) {
    auto &q=query_.gray[mip],&m=query_.weight[mip];
    int r=q.w/2;
    int n=0;
    double sw=0,gray=0,edge=0;
    for(int y=-r+1; y<r; y+=step) for(int x=-r+1; x<r; x+=step) {
        auto w=m.row(r+y)[r+x];
        if(w<124 || n==int(gray_k_.samples.size())) continue;
        float wt=w/255.f;
        int k=y*stride+x;
        float l=q.row(r+y)[r+x];
        int e=scharr_at(q,r+x,r+y);
        if(query_.bright && !mip) {
            if(l<query_.low_cut || l>query_.high_cut) continue;
            int tx=std::min(3,((r+x)<<mip)/query_.cell_size);
            int ty=std::min(3,((r+y)<<mip)/query_.cell_size);
            auto cell=query_.cells[ty*4+tx];
            // Preserve some large-scale terrain while subtracting broad glare.
            l=(l-cell.mean)*cell.gain+.22f*cell.mean;
            // Edge spikes occur along clipped snow, text and dark HUD strokes.
            if(e>=72) wt*=.25f;
        }
        gray_k_.samples[n]={k,wt,l};
        edge_k_.samples[n]={k,wt,float(e)};
        sw+=wt; gray+=wt*l; edge+=wt*e; ++n;
    }
    if(n<15) return 0;
    auto finish=[&](Kernel &k,double sum) {
        double mean=sum/sw, var=0;
        for(int i=0;i<n;++i) {
            auto &s=k.samples[i];
            double d=s.centered-mean;
            var+=s.weight*d*d;
            s.centered=float(d*s.weight);
        }
        k.size=n; k.sum_w=float(sw); k.variance=float(var);
    };
    finish(gray_k_,gray); finish(edge_k_,edge);
    return gray_k_.variance>sw*(mip? .16:2.25) ? n : 0;
}

void Tracker::scan(int z,int mip,int x0,int y0,int width,int height,Peaks &out,double angle,int spacing) {
    if(canceled_.load(std::memory_order_relaxed)) throw std::runtime_error("tracking canceled");
    auto &d=map_.level(z,mip);
    int x1=std::min(int(d.width),x0+width), y1=std::min(int(d.height),y0+height);
    x0=std::max(0,x0); y0=std::max(0,y0);
    if(x0>=x1 || y0>=y1) return;
    int r=query_.gray[mip].w/2;
    int step=std::max(1,(r+8)/9);
    bool coarse=spacing==2 || (x1-x0)*(y1-y0)>2048;
    int rw=x1-x0+2*r+(spacing==2?15:7),rh=y1-y0+2*r;
    Plane *luma=&region_,*gradient=&edges_;
    int ox=x0-r,oy=y0-r;
    if(!mip && (spacing==2 || (!coarse && x1-x0<=97 && y1-y0<=97))) {
        // A movement margin amortizes tile lookups. Every 8-lane gather
        // (including tail lanes) is still covered by the padded rectangle.
        if(patch_layer_!=z || ox<patch_x_ || oy<patch_y_ ||
           ox+rw>patch_x_+local_gray_.w || oy+rh>patch_y_+local_gray_.h) {
            // Fixed dimensions even as dt and search radius vary. Reserve
            // fifteen trailing bytes for the last SIMD step-two gather.
            int pw=2*r+97+15+64,ph=2*r+97+64;
            const int nx=ox-(pw-rw)/2,ny=oy-(ph-rh)/2;
            const bool same=patch_layer_==z && pw==local_gray_.w && ph==local_gray_.h;
            patch_layer_=-1;
            if(same) move_patch(map_,z,nx,ny,nx-patch_x_,ny-patch_y_,
                                local_gray_,local_edge_,region_,edges_);
            else map_.region(z,0,nx,ny,pw,ph,local_gray_,&local_edge_);
            patch_x_=nx;patch_y_=ny;patch_layer_=z;
        }
        ox=patch_x_;oy=patch_y_;luma=&local_gray_;gradient=&local_edge_;
    } else map_.region(z,mip,ox,oy,rw,rh,region_,coarse?nullptr:&edges_);
    if(!make_kernel(mip,step,luma->w)) return;
    float edge_mix=coarse || edge_k_.variance<1.f ? 0.f :(query_.bright?.085f:.24f);
    auto evaluate=spacing==2?step2_:ncc_;
    for(int y=y0;y<y1;y+=spacing) {
        auto row=luma->row(y-oy)+x0-ox;
        for(int x=x0;x<x1;x+=8*spacing) {
            auto values=evaluate(gray_k_,row+x-x0);
            if(edge_mix>0) {
                auto gradients=ncc_(edge_k_,gradient->row(y-oy)+x-ox);
                for(int i=0;i<8;++i) values[i]+=(gradients[i]-values[i])*edge_mix;
            }
            for(int i=0;i<8 && x+i*spacing<x1;++i)
                out.add({x+i*spacing,y,z,values[i],angle},mip?2:4);
        }
    }
}

bool Tracker::polish(const Frame &frame,const Peaks &peaks,gt_pose &out,bool global,
                     bool strict,bool retry) {
    const auto &p=peaks.items[0];
    int r=query_.radius, width=2*r+1;
    int px=p.x-patch_x_,py=p.y-patch_y_;
    bool reused=patch_layer_==p.layer && px>=r+1 && py>=r+1 &&
        px+r+7<local_gray_.w && py+r+1<local_gray_.h;
    if(!reused) {
        map_.region(p.layer,0,p.x-r-1,p.y-r-1,width+10,width+2,region_,&edges_);
        px=py=r+1;
    }
    auto &luma=reused?local_gray_:region_;
    auto &gradient=reused?local_edge_:edges_;
    if(!make_kernel(0,std::max(1,(r+29)/30),luma.w)) return false;
    double score[3][3]{};
    double mix=edge_k_.variance>1 ? (query_.bright?.09:.27) : 0;
    auto rows=[&](const Kernel &k,const Plane &plane) {
        auto ptr=plane.row(py-1)+px-1;
#ifdef GT_HAS_AVX2
        if(ncc_==avx2_ncc) return avx2_polish_rows(k,ptr,plane.w);
#endif
        std::array<Scores,3> out;
        for(int y=0;y<3;++y) out[y]=ncc_(k,ptr+y*plane.w);
        return out;
    };
    auto a=rows(gray_k_,luma),b=rows(edge_k_,gradient);
    for(int y=0;y<3;++y) for(int i=0;i<3;++i)
        score[y][i]=a[y][i]*(1-mix)+b[y][i]*mix;
    double center=score[1][1];
    const double threshold=global?.65:.58;
    const bool recovery=retry || center<threshold;
    // A structural rescue needs a credible, distinctive candidate. Never
    // accept it as the fast substitute for an auto-orientation sweep.
    if(recovery && (!query_.pale_player || strict || center<.45 || p.score<.50 ||
                   peaks.count<2 || p.score-peaks.items[1].score<.08)) return false;
    // Compute this stencil before verify_features reuses region_.
    glare::Shift shift;
    if(query_.pale_player) {
        auto measured=glare::player_shift(frame,scale_,p.rotation);
        if(measured && glare::refine(query_,luma,px,py,score,recovery)>0.) shift=measured;
    }
    if(recovery) {
        // Require both independent channels. Keep a rescued frame below
        // the native automatic-mark threshold, even with perfect detail.
        if(!shift || score[1][1]<threshold) return false;
        center=std::min(global?.80:.73,score[1][1]);
    }
    if(global || recovery) {
        auto &q=query_.gray[0];
        map_.region(p.layer,0,p.x-r,p.y-r,width,width,region_);
        auto c=verify_features(q,query_.weight[0],region_);
        if(c.inliers>=5 && std::hypot(c.tx,c.ty)>3) return false;
        if(recovery && (c.inliers<5 || std::hypot(c.tx,c.ty)>2.)) return false;
        // Texture-poor maps have too few corners. Require stronger NCC there.
        if(center<.75 && c.inliers<3) {
            bool distinctive=peaks.count==1 || p.score-peaks.items[1].score>=.06;
            const bool enough=(center>=.65 && c.inliers>=2) ||
                ((query_.bright || query_.pale_player) && center>=.72 && c.inliers>=1);
            if(!global || !distinctive || !enough) return false;
        }
        // In auto-angle mode a fast bearing proposal may bypass the 36-angle
        // sweep only with stronger, spatially consistent visual evidence.
        if(strict && (center<.75 || c.inliers<8 || std::hypot(c.tx,c.ty)>1.5)) return false;
    }
    // For an ordinary accepted pose keep the original confidence. Fit
    // the measured texture peak first, then move to the pointer center.
    double dx=fit(score[1][0],score[1][1],score[1][2])+shift.x;
    double dy=fit(score[0][1],score[1][1],score[2][1])+shift.y;
    auto &m=map_.info();
    out={std::clamp(p.x+dx,0.,m.width-1.),std::clamp(p.y+dy,0.,m.height-1.),
         NAN,center,scale_,degrees(p.rotation),p.layer,global?GT_GLOBAL:GT_LOCAL};
    return true;
}

bool Tracker::local(const Frame &frame,double time,gt_pose &out) {
    double dt=time-motion_.time;
    if(motion_.layer<0 || dt>1.25) return false;
    int x=int(std::lround(motion_.x.predict(dt))),y=int(std::lround(motion_.y.predict(dt)));
    int radius=std::clamp(int(14+95*dt),16,48);
    if(seeded_) radius=std::max(44,radius);
    radius=std::min(48,radius+misses_*6);
    Peaks peaks{};
    auto run=[&](double angle,bool retry=false) {
        query_.process(frame,scale_,degrees(angle),0,retry);
        Peaks rough{};
        scan(motion_.layer,0,x-radius,y-radius,2*radius+1,2*radius+1,rough,degrees(angle),2);
        // Full-resolution 5x5 gradient-aware refinement. Also refine close
        // competitors so a duplicate patch cannot win by grid parity alone.
        for(int i=0;i<rough.count && i<4;++i) {
            auto &p=rough.items[i];
            // Marginal pale candidates need a separately refined runner-up
            // before a local structural recovery can be considered.
            if(i && p.score<rough.items[0].score-.14 &&
               !(i==1 && query_.pale_player && (retry || rough.items[0].score<.70))) break;
            scan(p.layer,0,p.x-2,p.y-2,5,5,peaks,p.rotation);
        }
    };
    run(accepted_angle_);
    if(auto_angle_) {
        if(!peaks.count || peaks.items[0].score<.84) {
            for(int j=1;j<=3;++j) for(int s:{-1,1}) run(accepted_angle_+s*j*3.);
            if(peaks.count) {
                double a=peaks.items[0].rotation;
                run(a-1); run(a+1);
            }
        }
        if(peaks.count) query_.process(frame,scale_,peaks.items[0].rotation,0);
    }
    auto accept=[&](bool retry) {
        if(!peaks.count || peaks.items[0].score<.5) return false;
        if(peaks.count>1 && peaks.items[0].score<peaks.items[1].score+.025) return false;
        return polish(frame,peaks,out,false,false,retry);
    };
    if(accept(false)) return true;
    if(auto_angle_ || !query_.pale_player || query_.bright ||
       !glare::player_shift(frame,scale_,accepted_angle_)) return false;
    peaks={};
    run(accepted_angle_,true);
    return accept(true);
}

bool Tracker::global(const Frame &frame,gt_pose &out,bool preferred,bool retry) {
    const bool sweep=auto_angle_ && !preferred;
    int top=0;
    while(top<int(levels)-1 && (.46*std::min(frame.w,frame.h)*scale_)/(1<<(top+1))>=8) ++top;
    Peaks peaks{};
    int n=sweep?36:1;
    for(int j=0;j<n;++j) {
        double a=sweep?10.*j:(preferred?accepted_angle_:rotation_);
        query_.process(frame,scale_,a,top,retry);
        if(preferred && (!query_.cyan_player || query_.bright)) return false;
        for(unsigned z=0;z<map_.info().layers;++z) {
            if(only_layer_>=0 && int(z)!=only_layer_) continue;
            auto &d=map_.level(z,top);
            for(int y=0;y<int(d.height);y+=384) for(int x=0;x<int(d.width);x+=768)
                scan(z,top,x,y,std::min(768,int(d.width)-x),std::min(384,int(d.height)-y),peaks,a);
        }
    }
    if(!peaks.count) return false;
    for(int mip=top-1;mip>=0;--mip) {
        Peaks next{};
        int retain=peaks.count;
        // Only prune a clear, high-quality peak. Keep at least one independent
        // runner-up for the ambiguity test; ties, even across layers, survive.
        if(peaks.items[0].score>.80) {
            double floor=peaks.items[0].score-(mip>0?.16:.11);
            while(retain>2 && peaks.items[retain-1].score<floor) --retain;
        }
        bool diverse=query_.cyan_player && !sweep;
        if(diverse) retain=peaks.count;
        for(int i=0;i<retain;++i) {
            auto p=peaks.items[i];
            if(diverse) {
                // Keep an independent descendant of each coarse hypothesis:
                // repeated seams across atlas tiles can otherwise fill the beam.
                int radius=mip==top-1?6:4;
                Peaks one{};
                scan(p.layer,mip,2*p.x-radius,2*p.y-radius,2*radius+1,2*radius+1,one,p.rotation);
                if(one.count) next.add(one.items[0],mip?2:4);
                continue;
            }
            int r=sweep?2:0;
            for(int j=-r;j<=r;++j) {
                double a=degrees(p.rotation+j*std::pow(2.,mip-1));
                if(sweep) query_.process(frame,scale_,a,mip);
                scan(p.layer,mip,2*p.x-3,2*p.y-3,7,7,next,a);
            }
        }
        peaks=next;
        if(!peaks.count) return false;
    }
    auto best=peaks.items[0];
    if(peaks.count>1 && best.score<peaks.items[1].score+.06) return false;
    if(sweep) query_.process(frame,scale_,best.rotation,0);
    return polish(frame,peaks,out,true,preferred,retry);
}

bool Tracker::permitted_scale(double scale) const {
    if(!std::isfinite(scale) || scale<.125 || scale>8) return false;
    for(auto ratio:ratios) {
        if(!search_scale_ && ratio!=1.) continue;
        if(std::abs(nominal_*ratio-scale)<=1e-6) return true;
    }
    return false;
}
bool Tracker::relocalize(const Frame &frame,gt_pose &out) {
    // A successful cached scale gets one normal pass, not a full sweep.
    // A mixed-exposure rerun uses the stricter recovery checks in polish.
    const double previous=scale_;
    auto search=[&](gt_pose &pose,bool preferred) {
        if(global(frame,pose,preferred)) return true;
        // Only a pale mixed-exposure crop with a verified central pointer
        // can request a second normalized pyramid. Do not multiply a
        // 36-angle sweep or retry already-normalized snow a second time.
        return !auto_angle_ && query_.pale_player && !query_.bright &&
               glare::player_shift(frame,scale_,rotation_) &&
               global(frame,pose,false,true);
    };
    auto attempts=[&](bool preferred) {
        scale_=previous;
        if(search(out,preferred)) return true;
        if(!search_scale_) return false;
        for(auto ratio:ratios) {
            double candidate=nominal_*ratio;
            int radius=int(.46*std::min(frame.w,frame.h)*candidate);
            if(radius<12 || radius>512 || !permitted_scale(candidate) ||
               std::abs(candidate-previous)<1e-6) continue;
            scale_=candidate;
            gt_pose found{};
            if(search(found,preferred) && found.score>=.75) {out=found;return true;}
        }
        scale_=previous;
        return false;
    };
    try {
        // A north-up map (or last verified angle) is the common case. Do not
        // multiply the expensive auto sweep by four before checking it.
        if(auto_angle_ && std::isfinite(cyan_heading(frame)) && attempts(true)) return true;
        return attempts(false);
    } catch(...) {scale_=previous;throw;}
}

gt_map_info Tracker::info() const {
    auto &m=map_.info();
    return {m.width,m.height,m.layers,m.nlevels,m.pixels_per_meter};
}
gt_pose Tracker::empty_pose() const {
    return {NAN,NAN,NAN,0.,scale_,accepted_angle_,-1,GT_LOST};
}
void Tracker::reset() {
    scale_=nominal_;view_={};seeded_=false;misses_=0;motion_=Motion{}; last_time_=-1; heading_=NAN; quality_=0; accepted_angle_=rotation_;
}
void Tracker::configure(double scale,double angle,int layer) {
    if(!std::isfinite(scale) || scale<.125 || scale>8 || std::isinf(angle) ||
       layer< -1 || layer>=int(map_.info().layers))
        throw std::invalid_argument("invalid scale, angle or layer");
    nominal_=scale;search_scale_=false; auto_angle_=std::isnan(angle); rotation_=auto_angle_?0:degrees(angle);
    only_layer_=layer; reset();
}
void Tracker::seed(double x,double y,int layer,double time) {
    check_time(time);
    auto &m=map_.info();
    if(!(x>=0 && x<m.width && y>=0 && y<m.height) || layer<0 || layer>=int(m.layers) ||
       (only_layer_>=0 && layer!=only_layer_))
        throw std::invalid_argument("invalid seed");
    auto previous=scale_;
    reset();scale_=previous;
    motion_.seed(x,y,layer,time); seeded_=true;last_time_=time;
}
void Tracker::seed_pose(const gt_pose &p,double time) {
    if(!std::isfinite(p.rotation) || !std::isfinite(p.scale) || p.status==GT_LOST ||
       !permitted_scale(p.scale))
        throw std::invalid_argument("invalid seed pose");
    seed(p.x,p.y,p.layer,time);
    if(search_scale_) scale_=p.scale;
    if(auto_angle_) accepted_angle_=degrees(p.rotation);
    heading_=p.heading; quality_=p.score;
}
gt_pose Tracker::track(const Frame &frame,double time,int flags) {
    view_={};
    check_time(time);
    if(canceled_.load(std::memory_order_relaxed)) throw std::runtime_error("tracking canceled");
    if(time<last_time_) throw std::invalid_argument("timestamp moved backward: call gt_reset first");
    if(!frame.data || frame.w<32 || frame.h<32 || frame.w>2048 || frame.h>2048 ||
       (frame.channels!=1 && frame.channels!=3 && frame.channels!=4) ||
       frame.stride<frame.w*frame.channels || frame.stride>(1<<24) ||
       (flags!=GT_AUTO && flags!=GT_LOCAL_ONLY && flags!=GT_GLOBAL_ONLY))
        throw std::invalid_argument("invalid minimap frame or mode");
    gt_pose pose=empty_pose();
    bool ok=flags!=GT_GLOBAL_ONLY && local(frame,time,pose);
    if(!ok && flags!=GT_LOCAL_ONLY) ok=relocalize(frame,pose);
    last_time_=time;
    if(!ok) {misses_=std::min(misses_+1,5);return empty_pose();}
    misses_=0;seeded_=pose.status==GT_GLOBAL;
    if(pose.status==GT_GLOBAL) motion_.seed(pose.x,pose.y,pose.layer,time);
    else motion_.observe(pose.x,pose.y,time,pose.score);
    pose.heading=degrees(arrow_heading(frame)+pose.rotation);
    view_=cone_.measure(frame,pose.rotation);
    heading_=pose.heading; quality_=pose.score; accepted_angle_=pose.rotation;
    return pose;
}
gt_pose Tracker::predict(double time) const {
    check_time(time);
    if(time<motion_.time) throw std::invalid_argument("prediction before observation");
    double dt=time-motion_.time;
    if(motion_.layer<0 || dt>.5) return empty_pose();
    auto &m=map_.info();
    return {std::clamp(motion_.x.predict(dt),0.,m.width-1.),
            std::clamp(motion_.y.predict(dt),0.,m.height-1.),
            heading_,quality_,scale_,accepted_angle_,motion_.layer,GT_PREDICTED};
}
} // namespace gt
