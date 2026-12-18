#include "gtrack_c_api.h"
#include "../tracker/tracker.hpp"
#include "../tracker/bigmap.hpp"
#include <cstdio>
#include <exception>
#include <filesystem>

static_assert(sizeof(gt_pose)==56 && sizeof(gt_bigmap_pose)==40);
struct gt_tracker : gt::Tracker {
    std::filesystem::path path;
    std::unique_ptr<gt::BigMap> big;
    int layer{-1};
    explicit gt_tracker(std::filesystem::path p):gt::Tracker(p),path(std::move(p)) {}
    gt::BigMap &bigmap() {
        if(!big) big=std::make_unique<gt::BigMap>(path,layer);
        return *big;
    }
};
namespace {
thread_local char error_text[384]{};
template<class F> int guard(F fn) noexcept {
    error_text[0]=0;
    try { fn(); return 0; }
    catch(const std::exception &e) { std::snprintf(error_text,sizeof(error_text),"%s",e.what()); }
    catch(...) { std::snprintf(error_text,sizeof(error_text),"unknown native failure"); }
    return -1;
}
template<class T> T &required(T *p) {
    if(!p) throw std::invalid_argument("null argument");
    return *p;
}
}
extern "C" {
int32_t gt_abi_version(void) { return GT_ABI_VERSION; }
const char *gt_last_error(void) { return error_text; }
gt_tracker *gt_open(const char *path) {
    gt_tracker *t=nullptr;
    guard([&](){
        if(!path || !*path) throw std::invalid_argument("missing map path");
        t=new gt_tracker(std::filesystem::path(reinterpret_cast<const char8_t *>(path)));
    });
    return t;
}
void gt_close(gt_tracker *t) { delete t; }
int32_t gt_info(gt_tracker *t,gt_map_info *out) {
    return guard([&](){required(out)=required(t).info();});
}
int32_t gt_reset(gt_tracker *t) { return guard([&](){required(t).reset();}); }
int32_t gt_configure(gt_tracker *t,double s,double a,int32_t z) {
    return guard([&](){
        auto &tracker=required(t);
        tracker.configure(s,a,z);
        if(tracker.layer!=z) {tracker.big.reset();tracker.layer=z;}
    });
}
int32_t gt_set_scale_search(gt_tracker *t,int32_t enable) {
    return guard([&](){
        if(enable!=0 && enable!=1) throw std::invalid_argument("invalid scale search flag");
        required(t).scale_search(enable==1);
    });
}
int32_t gt_seed(gt_tracker *t,double x,double y,int32_t z,double time) {
    return guard([&](){required(t).seed(x,y,z,time);});
}
int32_t gt_track(gt_tracker *t,const uint8_t *p,int32_t w,int32_t h,int32_t stride,
                 int32_t format,double time,int32_t flags,gt_pose *out) {
    return guard([&](){
        auto &dest=required(out);
        dest=required(t).track({p,w,h,stride,format==GT_RGB8?3:format,format==GT_RGB8},time,flags);
    });
}
int32_t gt_view_yaw(gt_tracker *t,double *yaw,double *confidence) {
    return guard([&](){
        if(!yaw || !confidence || yaw==confidence)
            throw std::invalid_argument("view yaw needs two distinct outputs");
        auto v=required(t).view();
        *yaw=v.degrees; *confidence=v.confidence;
    });
}
int32_t gt_seed_pose(gt_tracker *t,const gt_pose *p,double time) {
    return guard([&](){required(t).seed_pose(required(p),time);});
}
void gt_cancel(gt_tracker *t) {if(t) t->cancel();}
int32_t gt_bigmap_reset(gt_tracker *t) {
    return guard([&](){required(t).bigmap().reset();});
}
int32_t gt_bigmap_track(gt_tracker *t,const uint8_t *p,int32_t w,int32_t h,int32_t stride,
                       int32_t format,double time,int32_t flags,gt_bigmap_pose *out) {
    return guard([&](){
        auto &dest=required(out);
        dest=required(t).bigmap().track(p,w,h,stride,format,time,flags);
    });
}
int32_t gt_predict(gt_tracker *t,double time,gt_pose *out) {
    return guard([&](){required(out)=required(t).predict(time);});
}
}
