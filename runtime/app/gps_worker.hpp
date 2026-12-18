#pragma once
#include "trail_display.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace tg {
// Only the latest generation publishes. The UI retains a const snapshot;
// graph topology is shared read-only, all graph search scratch belongs here.
class GpsWorker {
    struct Job {
        std::uint64_t serial;
        std::optional<Waypoint> from;
        const Point *goal; // immutable Series/MarkerGrid outlive the worker
        int part;
        double ppm;
        const Teleport *anchor;
        NavigationMode mode;
    };
    UpTrailGraph *graph_;
    std::filesystem::path dir_;
    std::string sha_;
    std::vector<NavAnchor> official_;
    std::unique_ptr<Navigator> terrain_;
    std::atomic<unsigned> grid_attempts_{};
    std::mutex mu_;
    std::condition_variable wake_;
    std::optional<Job> pending_;
    std::shared_ptr<const TrailDisplay> result_;
    std::uint64_t generation_{};
    bool stop_{};
    std::thread thread_;
    std::shared_ptr<TrailDisplay> solve(const Job &j) {
        auto out=std::make_shared<TrailDisplay>();
        const auto &g=*j.goal;
        const NavXY goal{g.x,g.y};
        if(graph_ && j.mode!=NavigationMode::video) {
            const auto &p=graph_->plan(j.from?&*j.from:nullptr,g,j.part);
            if(p.reached) {
                out->source=TrailSource::recorded;out->status=NavStatus::ready;
                out->teleport=p.teleport;out->meters=p.meters;out->confirmed_m=p.confirmed_m;
                out->saved_m=p.saved_m;out->anchor_walk_m=p.meters;
                if(p.anchor) {out->anchor={p.anchor->x,p.anchor->y};out->name(p.anchor->label);}
                if(p.legs.empty()) out->path.push_back(goal); // already coincident; draw no edge
                for(const auto &leg:p.legs) {
                    if(out->path.empty()) out->path.push_back(leg.a);
                    if(!(out->path.back()==leg.a)) throw std::logic_error("non-contiguous trail");
                    out->path.push_back(leg.b);out->provenance.push_back(leg.kind);
                }
                return out;
            }
        }
        const bool surface=g.layer==0 && g.realm==Realm::normal && g.realm_index==0;
        // The ONLY access to the raster, after recorded routing genuinely fails
        // and the user opts in. A mode switch invalidates the old generation.
        if(j.mode==NavigationMode::terrain_guess && surface) {
            if(!terrain_) {
                terrain_=std::make_unique<Navigator>();++grid_attempts_;
                terrain_->load(dir_/"nav_grid.bin",dir_/"official_teleports.json",sha_);
            }
            std::optional<NavXY> origin;
            if(j.from && j.from->same_space(g)) origin=NavXY{j.from->x,j.from->y};
            const auto &p=terrain_->plan(origin,goal,j.ppm,j.anchor);
            if(p.status==NavStatus::ready && !p.path.empty()) {
                static_cast<NavPlan&>(*out)=p;out->name(p.anchor_label);
                out->source=TrailSource::estimated;out->saved_m=-1.;return out;
            }
            out->status=p.status;
        } else out->status=NavStatus::no_path;
        if(surface) {
            double best=INFINITY;
            for(auto &a:official_) {
                const auto d=std::hypot(a.point.x-g.x,a.point.y-g.y);
                if(d<best) {best=d;out->suggestion=true;out->anchor=a.point;out->name(a.label);}
            }
        }
        return out;
    }
    void loop() {
        official_=official_nav_anchors(dir_/"official_teleports.json",sha_);
        for(;;) {
            std::unique_lock lock(mu_);
            wake_.wait(lock,[&]{return stop_ || pending_;});
            if(stop_) return;
            auto j=*pending_;pending_.reset();lock.unlock();
            std::shared_ptr<TrailDisplay> plan;
            try {plan=solve(j);}
            catch(...) {plan=std::make_shared<TrailDisplay>();plan->status=NavStatus::invalid;}
            lock.lock();
            if(generation_==j.serial && !stop_) result_=std::move(plan);
        }
    }
public:
    GpsWorker(const std::filesystem::path &dir,std::string_view sha, UpTrailGraph *graph)
        :graph_(graph),dir_(dir),sha_(sha) {
        thread_=std::thread([this] {
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
#endif
            loop();
        });
    }
    ~GpsWorker() {{std::lock_guard lock(mu_);stop_=true;}wake_.notify_one();thread_.join();}
    unsigned grid_load_attempts() const {return grid_attempts_.load();}
    void submit(std::optional<Waypoint> live,const Point &goal,int part,double ppm,const Teleport *tp,
                NavigationMode mode,bool keep) {
        {std::lock_guard lock(mu_);
         pending_=Job{++generation_,live,&goal,part,ppm,tp,mode};if(!keep) result_.reset();}
        wake_.notify_one();
    }
    std::shared_ptr<const TrailDisplay> read() {
        std::lock_guard lock(mu_);return result_;
    }
};
} // namespace tg
