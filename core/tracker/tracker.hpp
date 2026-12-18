#pragma once
#include "../api/gtrack_c_api.h"
#include "kalman.hpp"
#include <atomic>
#include "ncc.hpp"
#include "preprocess.hpp"
#include "view.hpp"

namespace gt {
struct Candidate {
    int x{},y{},layer{-1};
    double score{-2}, rotation{};
};
struct Peaks {
    std::array<Candidate,16> items;
    int count{};
    void add(Candidate p,int separation);
};
class Tracker {
    std::atomic<bool> canceled_{};
    Map map_;
    Query query_;
    Cone cone_;
    ViewYaw view_{};
    Motion motion_{};
    Plane region_,edges_;
    Plane local_gray_,local_edge_;
    int patch_x_{},patch_y_{},patch_layer_{-1};
    NccFn ncc_{fast_ncc()},step2_{fast_ncc_step2()};
    Kernel gray_k_,edge_k_;
    double scale_{1}, rotation_{}, last_time_{-1}, heading_{NAN}, quality_{};
    int only_layer_{-1};
    bool auto_angle_{},search_scale_{},seeded_{};
    int misses_{};
    double nominal_{1};
    static constexpr std::array<double,5> ratios{1.,.92,1.08,1.16,.85};
    bool permitted_scale(double scale) const;
    bool relocalize(const Frame &frame,gt_pose &out);
    double accepted_angle_{};
    int make_kernel(int mip,int step,int stride);
    void scan(int z,int mip,int x0,int y0,int width,int height,Peaks &out,double angle,int spacing=1);
    bool polish(const Frame &frame,const Peaks &peaks,gt_pose &out,bool global,
                bool strict=false,bool retry=false);
    bool local(const Frame &frame,double time,gt_pose &out);
    bool global(const Frame &frame,gt_pose &out,bool preferred,bool retry=false);
    gt_pose empty_pose() const;
public:
    explicit Tracker(const std::filesystem::path &path);
    gt_map_info info() const;
    ViewYaw view() const noexcept {return view_;}
    void reset();
    void configure(double scale,double angle,int layer);
    void scale_search(bool enable) {search_scale_=enable;reset();}
    void seed(double x,double y,int layer,double time);
    void seed_pose(const gt_pose &pose,double time);
    void cancel() noexcept {canceled_.store(true,std::memory_order_relaxed);}
    gt_pose track(const Frame &frame,double time,int flags);
    gt_pose predict(double time) const;
};
} // namespace gt
