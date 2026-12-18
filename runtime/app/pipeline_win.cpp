#include <utility>
#include "pipeline.hpp"
#include "pipeline_policy.hpp"
#include "capture_cadence.hpp"
#include "world_wake.hpp"
#include "minimap_locator.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <semaphore>
#include <roapi.h>

namespace tg {
namespace {
using namespace std::chrono_literals;
struct RoApartment {
    HRESULT init=RoInitialize(RO_INIT_MULTITHREADED);
    ~RoApartment() {if(SUCCEEDED(init)) RoUninitialize();}
};
void below_normal() { SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL); }
void low_index_priority() {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    THREAD_POWER_THROTTLING_STATE state{THREAD_POWER_THROTTLING_CURRENT_VERSION,
        THREAD_POWER_THROTTLING_EXECUTION_SPEED,THREAD_POWER_THROTTLING_EXECUTION_SPEED};
    SetThreadInformation(GetCurrentThread(),ThreadPowerThrottling,&state,sizeof(state));
}
struct Activation {HWND game{}; Layout boxes{}; std::uint64_t generation{};};
struct Scene {
    std::array<Byte,64> items{};
    bool blank{true};
    explicit Scene(const Buffer<240,240> *p=nullptr) {
        if(!p) return;
        int min=255,max=0;
        for(int y=0;y<8;++y) for(int x=0;x<8;++x) {
            auto v=p->at(47+20*x,47+20*y)[1];
            items[y*8+x]=v;min=std::min(min,int(v));max=std::max(max,int(v));
        }
        blank=max-min<12;
    }
    bool matches(const Scene &b) const {
        if(blank || b.blank) return false;
        int n=0,total=0;
        for(std::size_t i=0;i<items.size();++i) {
            int d=std::abs(int(items[i])-b.items[i]);
            total+=d;n+=d>24;
        }
        return n<=13 && total<=12*int(items.size());
    }
};
struct GlobalRequest {
    Buffer<240,240> map;
    Scene scene;
    double time{};
    std::uint64_t epoch{};
};
WorldView view_of(const CaptureFrame &f,const gt_bigmap_pose &p,int steady) {
    WorldView v{};
    if(p.status==GT_LOST || p.layer<0 || !std::isfinite(p.scale) || p.scale<=0 ||
       !f.big_crop.fits(f.client_width,f.client_height)) return v;
    v.width=f.client_width;v.height=f.client_height;v.layer=p.layer;
    v.scale=p.scale*big_side/f.big_crop.w;
    v.x=p.x+v.scale*((v.width-1)*.5-f.big_crop.x-(f.big_crop.w-1)*.5);
    v.y=p.y+v.scale*((v.height-1)*.5-f.big_crop.y-(f.big_crop.h-1)*.5);
    v.settled=steady>=4;
    v.local_fit=p.status==GT_LOCAL;v.measured_time=f.big_time;v.epoch=f.epoch;
    // The confirmed isotropic north-up fit establishes one transform for
    // the client viewport. Projection is not cropped to its sample square.
    v.visible.fill(1);v.confirmed=v.cols*v.rows;
    v.score=p.score;
    return v;
}
bool cut(const Buffer<big_side,big_side> &a,const Buffer<big_side,big_side> &b) {
    int moved=0,sum=0;
    for(int y=8;y<big_side;y+=16) for(int x=8;x<big_side;x+=16) {
        const auto *p=a.at(x,y),*q=b.at(x,y);
        int d=std::abs(p[1]-q[1]);
        moved+=d>=18;sum+=d;
    }
    return moved>=101 || sum>256*15;
}
} // namespace

Tracker open_tracker(const Settings &s) {
    auto path=s.map.u8string();
    Tracker t(gt_open(reinterpret_cast<const char *>(path.c_str())));
    if(!t || gt_configure(t.get(),s.scale,s.rotation,s.layer) ||
       (!s.demo && !s.cli_scale && gt_set_scale_search(t.get(),1)))
        throw std::runtime_error(gt_last_error());
    return t;
}

struct Pipeline::Impl {
    const HWND messages;
    const Settings settings;
    const Route *route; // immutable; owner joins workers before route destruction
    const double ppm;
    Tracker local,global,world;
    Ring<CaptureFrame,3> frames;
    std::counting_semaphore<8> available{0};
    std::atomic<bool> stopping{},world_ready{};
    CaptureIntent intent{};
    std::atomic<Backend> active_backend{Backend::automatic};
    mutable std::mutex state_lock;
    Activation foreground{};
    // Only the capture thread can use the existing capture session; a
    // calibration never selects another backend or opens a second path.
    std::uint64_t locator_token{};bool locate_requested{},locating{};
    struct Located {HWND game;int w,h;Rect box;};std::optional<Located> located;
    gt_tracker *locating_tracker{}; // lifetime guarded by state_lock
    void cancel_locator_locked() {
        ++locator_token;locate_requested=locating=false;located.reset();
        if(locating_tracker) gt_cancel(locating_tracker);
    }
    Fix last_fix{};
    // Receipt for an actual accepted auxiliary frame; presentation only.
    struct MarkReceipt {double source;std::uint64_t epoch,gate;int target;};
    std::optional<MarkReceipt> mark_receipt;
    double aux_time{-1};
    std::uint64_t aux_gate{},aux_epoch{};
    int aux_index{-1};
    Scene latest_scene;
    double latest_source{-1},last_world_source{-1};
    std::uint64_t wake_seq{};
    CaptureDiagnostic diagnostic{};
    TrackingFeedback feedback;
    std::condition_variable wake_capture;
    std::mutex global_lock;
    std::condition_variable global_cv;
    GlobalRequest request;
    bool pending{},busy{},ready{};
    Fix reply{};
    Scene reply_scene;
    WorldWake world_wake;
    std::jthread capture_thread,tracking_thread,global_thread,index_thread;

    void wake_ui() noexcept {
        if(!stopping) world_wake.request([this] {
            return PostMessageW(messages,world_wake_message,0,0)!=FALSE;
        });
    }
    void ping_capture() {++wake_seq;wake_capture.notify_one();} // state_lock held
    void clear_state(bool active,double now) { // state_lock held
        ++intent.revision;aux_time=-1;mark_receipt.reset();
        last_fix={}; latest_scene=Scene{}; latest_source=last_world_source=-1;
        feedback.activate(active,now);
        wake_ui();
    }
    Impl(HWND owner,const Settings &s,const Route &r,double pixels)
      :messages(owner),settings(s),route(&r),ppm(pixels),local(open_tracker(s)),global(open_tracker(s)) {
        try {
            capture_thread=std::jthread([this]{guard([this]{capture_loop();});});
            tracking_thread=std::jthread([this]{guard([this]{tracking_loop();});});
            global_thread=std::jthread([this]{guard([this]{global_loop();});});
            if(!s.demo) index_thread=std::jthread([this] {
                low_index_priority();
                try {
                    auto tracker=open_tracker(settings);
                    if(gt_bigmap_reset(tracker.get())) throw std::runtime_error(gt_last_error());
                    world=std::move(tracker);world_ready=true;
                    std::lock_guard l(state_lock);
                    ping_capture();
                } catch(...) {
                    if(!stopping) PostMessageW(messages,warning_message,4,0);
                }
            });
        } catch(...) {stop();throw;}
    }
    ~Impl() {stop();}
    void stop() {
        if(stopping.exchange(true)) return;
        gt_cancel(local.get());gt_cancel(global.get());
        {std::scoped_lock lock(state_lock,global_lock);cancel_locator_locked();}
        available.release();wake_capture.notify_all();global_cv.notify_all();
    }
    template<class Fn> void guard(Fn body) noexcept {
        try {body();}
        catch(...) {
            {
                std::lock_guard l(state_lock);
                clear_state(foreground.game!=nullptr,seconds());
                diagnostic={CaptureHealth::failed,CapturePhase::none,E_FAIL};
                feedback.capture(CaptureResult::failed,seconds());
            }
            if(!stopping) PostMessageW(messages,warning_message,3,0);
            stop();
        }
    }
    void activate(HWND hwnd,Layout boxes) {
        {
            std::lock_guard lock(state_lock);
            if(foreground.game==hwnd && foreground.boxes==boxes) return;
            cancel_locator_locked();foreground={hwnd,boxes,foreground.generation+1};
            diagnostic={};clear_state(hwnd!=nullptr,seconds());
            ping_capture();
        }
    }
    Rect locate(Capture &capture,const Activation &a,int w,int h,std::uint64_t token,CaptureResult &rc) {
        auto valid=[&] {
            RECT sz{};
            std::lock_guard l(state_lock);
            return !stopping && locator_token==token && foreground.generation==a.generation && GetForegroundWindow()==a.game &&
                !IsIconic(a.game) && GetClientRect(a.game,&sz) && sz.right==w && sz.bottom==h;
        };
        auto frame=std::make_unique<CaptureFrame>();
        double stamp=-1;
        auto grab=[&](Rect box) {
            Layout region{box,{},{}};
            const auto start=seconds();
            do {
                if(!valid()) return false;
                rc=capture.grab(a.game,region,*frame,settings.backend,false,false); // no desktop API outside Capture
                if(rc==CaptureResult::fresh) {
                    const auto now=seconds();
                    if(frame->time>stamp && frame->time<=now && now-frame->time<=.25){
                        stamp=frame->time;return valid();
                    }
                } else if(rc!=CaptureResult::waiting) return false;
                std::this_thread::sleep_for(16ms);
            } while(seconds()-start<.9);
            return false;
        };
        const auto scan=locator::scan_region(w,h);
        if(!scan.fits(w,h) || scan.w>2048 || scan.h>2048 || !grab(scan))return {};
        const auto choices=locator::candidates(frame->map,w,h);
        if(choices.empty()) return {};
        auto tracker=open_tracker(settings);
        {std::lock_guard l(state_lock);if(stopping || token!=locator_token)return {};locating_tracker=tracker.get();}
        struct Clear {Impl *p;~Clear(){std::lock_guard l(p->state_lock);p->locating_tracker=nullptr;}} clear{this};
        for(const auto box:choices) {
            if(!grab(box))return {};
            const auto sampled=Scene(&frame->map);if(sampled.blank)continue;
            gt_pose pose{};gt_reset(tracker.get());
            if(!gt_track(tracker.get(),frame->map.bgra.data(),240,240,960,GT_BGRA8,stamp,GT_GLOBAL_ONLY,&pose) &&
                locator::verified(pose) && valid()) {
                // Reject menu changes, old frames, geometry changes and new
                // protection decisions made while the global proof ran.
                if(!grab(box))return {};
                if(sampled.matches(Scene(&frame->map)))return box;
            }
        }
        return {};
    }
    void capture_loop() {
        below_normal();
        RoApartment apartment;
        Capture capture;
        std::uint64_t seen=0;
        bool warned=false,denied=false;
        double last_probe=-1,last_stamp=-1,mini_lost=-1;bool had_mini=false;
        while(!stopping) {
            Activation a;
            CaptureIntent gate;
            const Route *selected{};
            Fix known;
            std::uint64_t seq=0;
            {
                std::unique_lock lock(state_lock);
                if(!foreground.game) {
                    lock.unlock();capture.reset();active_backend=Backend::automatic;
                    lock.lock();
                    wake_capture.wait(lock,[&]{return stopping || foreground.game;});
                }
                if(stopping) break;
                a=foreground;gate=intent;selected=route;known=last_fix;seq=wake_seq;
            }
            if(seen!=a.generation) {
                capture.reset();seen=a.generation;warned=denied=false;last_probe=last_stamp=mini_lost=-1;had_mini=false;
            }
            auto start=std::chrono::steady_clock::now();
            double now=seconds();
            std::uint64_t token{};bool run_locator=false;
            {std::lock_guard l(state_lock);if(locate_requested && !denied) {
                token=locator_token;run_locator=locating=true;locate_requested=false;
            }}
            if(run_locator) {
                RECT sz{};Rect box{};CaptureResult rc=CaptureResult::waiting;
                if(GetClientRect(a.game,&sz)) try {box=locate(capture,a,sz.right,sz.bottom,token,rc);} catch(...) {box={};}
                active_backend=capture.backend();
                std::lock_guard l(state_lock);
                if(foreground.generation==a.generation) {
                    diagnostic=capture.diagnostic();
                    if(rc==CaptureResult::denied || rc==CaptureResult::failed || rc==CaptureResult::recovering){
                        seen=++foreground.generation;
                        denied=rc==CaptureResult::denied && hard_latch(diagnostic.phase);
                        warned=true;clear_state(true,seconds());feedback.capture(rc,seconds());
                        if(rc!=CaptureResult::recovering)PostMessageW(messages,warning_message,denied?1:2,0);
                    }
                    if(token==locator_token) {locating=false;located=Located{a.game,sz.right,sz.bottom,box};wake_ui();}
                }
                continue;
            }
            if(auto *out=frames.begin_write();out && !denied) {
                Target target{};
                if(gate.auto_mark && known.epoch==a.generation && auto_fix(known,now))
                    target=target_for(*selected,gate.index,known.pose,ppm);
                const bool include_aux=gate.wants_aux(target);
                bool mini=known.valid(now) && !known.local_held;
                bool warm=known.world.valid() && known.world_fresh(now);
                if(mini) last_probe=-1; // candidate can start immediately on the next loss
                if(!mini && had_mini) mini_lost=now;had_mini=mini;
                bool probe=cadence::probe(world_ready.load(),mini,warm,now,last_probe,mini_lost);
                auto rc=capture.grab(a.game,a.boxes,*out,settings.backend,include_aux,probe);
                active_backend=capture.backend();
                now=seconds();
                {
                    std::lock_guard lock(state_lock);
                    if(foreground.generation!=a.generation) continue;
                    diagnostic=capture.diagnostic();
                    if((rc==CaptureResult::fresh || rc==CaptureResult::waiting) && GetForegroundWindow()!=a.game)
                        rc=CaptureResult::recovering; // dropped foreground: invalidate, not a static tick
                    if(rc==CaptureResult::fresh &&
                       out->time>last_stamp && out->time<=now && now-out->time<=.25) {
                        last_stamp=out->time;out->epoch=a.generation;out->gate=gate.revision;
                        out->cold_probe=out->big_fresh && !warm; // already paced by capture (150ms burst, else 450ms)
                        if(out->big_fresh) last_probe=std::chrono::duration<double>(start.time_since_epoch()).count();
                        if(out->aux_fresh) out->aux_target=gate.index;
                        aux_time=out->aux_fresh && include_aux?out->time:-1;
                        aux_epoch=a.generation;aux_gate=gate.revision;aux_index=gate.index;
                        feedback.capture(rc,out->time);
                        latest_scene=Scene(&out->map);latest_source=out->time;
                        // An actual cut or flat frame retracts an old global
                        // answer before any capture-to-tracking queue delay.
                        if(last_fix.pose.status==GT_GLOBAL && !latest_scene.matches(reply_scene))
                            last_fix={};
                        frames.commit();available.release();warned=false;
                    } else if(rc==CaptureResult::denied || rc==CaptureResult::failed ||
                              rc==CaptureResult::recovering) {
                        seen=++foreground.generation;
                        if(locate_requested) {RECT r{};GetClientRect(a.game,&r);locate_requested=false;
                            located=Located{a.game,r.right,r.bottom,{}};}
                        last_probe=last_stamp=mini_lost=-1;had_mini=false;
                        clear_state(true,now);
                        feedback.capture(rc,now);
                        denied=rc==CaptureResult::denied && hard_latch(diagnostic.phase);
                        if(rc!=CaptureResult::recovering) {
                            if(!warned) PostMessageW(messages,warning_message,denied?1:2,0);
                            warned=true;
                        }
                    } else {
                        if(rc==CaptureResult::waiting && GetForegroundWindow()==a.game &&
                           same_content_tick(last_fix,a.generation,capture.unchanged_wgc_source(),latest_source,now)) {
                            last_fix.world.freeze_motion();
                            aux_time=-1; // never retain an "armed" auxiliary receipt on a display-only tick
                        }
                        feedback.capture(CaptureResult::waiting,now);
                    }
                }
            }
            std::unique_lock lock(state_lock);
            now=seconds();
            bool world_now=last_fix.world.valid() && last_fix.world_fresh(now);
            auto interval=diagnostic.phase==CapturePhase::geometry ? std::chrono::milliseconds(400) : cadence::capture(warned || denied,world_now,last_fix.sleeping,last_fix.valid(now) && !last_fix.local_held);
            if(!warned && !denied && !world_now && !last_fix.valid(now) && last_probe>=0){
                const double cold=mini_lost>=0 && now-mini_lost<=1.8?.150:cadence::cold_seconds;
                auto due=std::chrono::milliseconds(std::max(15,int(std::ceil(1000*(last_probe+cold-now)))));
                interval=std::min(interval,std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start)+due);
            }
            wake_capture.wait_until(lock,start+interval,[&]{
                return should_wake_capture(stopping.load(),foreground.generation,seen,wake_seq,seq);
            });
        }
    }
    void global_loop() {
        below_normal(); // active re-acquisition should not compete at idle priority
        std::uint64_t epoch=0;
        while(!stopping) {
            {
                std::unique_lock lock(global_lock);
                global_cv.wait(lock,[&]{return stopping || pending;});
                if(stopping) break;
                pending=false;busy=true;
            }
            if(epoch!=request.epoch) {epoch=request.epoch;gt_reset(global.get());}
            Fix result{};
            result.time=request.time;result.epoch=request.epoch;
            Scene sampled=request.scene;
            int rc=gt_track(global.get(),request.map.bgra.data(),240,240,960,GT_BGRA8,
                            request.time,GT_GLOBAL_ONLY,&result.pose);
            {
                std::scoped_lock lock(state_lock,global_lock);
                busy=false;
                const double now=seconds();
                const bool newest=last_fix.pose.status==GT_LOCAL && last_fix.time>=result.time;
                SeedGate gate{
                    result.epoch,foreground.generation,result.time,latest_source,now,
                    std::max(last_world_source,newest?last_fix.time:-1.),
                    sampled.matches(latest_scene)
                };
                if(!rc && !stopping && result.pose.status==GT_GLOBAL &&
                   foreground.game && GetForegroundWindow()==foreground.game && gate.candidate()) {
                    reply=result;reply_scene=sampled;ready=true;
                    // A delayed result wakes capture and is only a search
                    // hint. A fresh result can draw, with the authentic old
                    // source time and GT_GLOBAL (never an auto-mark fix).
                    if(gate.display() && !last_fix.world.valid() && !last_fix.world.pending) {
                        last_fix=result;
                        feedback.tested(result.time,false,true);
                        wake_ui();
                    }
                    ping_capture();
                }
            }
            if(rc && !stopping) throw std::runtime_error(gt_last_error());
        }
    }
    void submit(const CaptureFrame &frame,const Scene &scene) {
        std::lock_guard lock(global_lock);
        if(!pending && !busy && !ready && !stopping) {
            request.map=frame.map;request.scene=scene;
            request.time=frame.time;request.epoch=frame.epoch;pending=true;
            global_cv.notify_one();
        }
    }
    void tracking_loop() {
        below_normal();
        Detector detector(settings.detector);
        MinimapResume resume;
        std::uint64_t seen=0;
        double last_local=-1,last_cold=-1,last_big=-1;
        Buffer<big_side,big_side> prior_big;
        gt_bigmap_pose past{};
        int still=0,misses=0; WorldHysteresis world_gate;
        auto world_reset=[&] {
            if(world_ready.load()) gt_bigmap_reset(world.get());
            past={};last_big=-1;still=0;world_gate.measured();
        };
        while(!stopping) {
            available.acquire();
            if(stopping) break;
            const auto *frame=frames.begin_read();
            // Registration never chases an old moving viewport when a
            // newer source image is already queued for this one consumer.
            while(last_big>=0 && !world_gate.misses && frame && frame->big_fresh && !frame->cold_probe && !frame->aux_fresh) {
                const auto *newer=frames.begin_read(1);
                // Never skip a cold candidate, a minimap-only/aux sample,
                // a scene transition or a change of activation. Acquire the
                // successor's token *before* releasing the current slot.
                if(!newer || !newer->big_fresh || newer->cold_probe || newer->aux_fresh ||
                   frame->epoch!=seen || newer->epoch!=seen || newer->gate!=frame->gate ||
                   cut(prior_big,frame->big) || cut(frame->big,newer->big) ||
                   !available.try_acquire()) break;
                frames.release();frame=frames.begin_read();
            }
            if(!frame) continue;
            if(seconds()-frame->time>.25) {frames.release();continue;}
            {
                std::lock_guard lock(state_lock);
                if(frame->epoch!=foreground.generation) {frames.release();continue;}
            }
            if(seen!=frame->epoch) {
                seen=frame->epoch;gt_reset(local.get());detector.reset();resume.reset();
                last_local=last_cold=-1;misses=0;world_reset();
            }
            Scene scene(&frame->map);
            Fix seed{};
            Scene seed_scene;
            {
                std::lock_guard lock(global_lock);
                if(ready) {seed=reply;seed_scene=reply_scene;ready=false;}
            }
            SeedGate seed_gate{seed.epoch,seen,seed.time,frame->time,seconds(),
                               std::max(last_local,last_big),scene.matches(seed_scene)};
            bool global_seed=seed.pose.status==GT_GLOBAL && seed_gate.candidate();
            if(global_seed && gt_seed_pose(local.get(),&seed.pose,std::max(seed.time,frame->time-.65)))
                throw std::runtime_error(gt_last_error());

            Fix next{};next.time=frame->time;next.epoch=seen;
            Fix previous;
            {std::lock_guard lock(state_lock);previous=last_fix;}
            if(last_big>=0 && previous.world.valid() && previous.time==last_big &&
               previous.heartbeat>=last_big && previous.heartbeat<=frame->time)
                resume.world(previous.heartbeat);
            if(frame->big_fresh && world_ready.load()) {
                const bool had_view=last_big>=0;
                // A visual cut is a hint about motion, not a failed registration.
                const bool scene_cut=had_view && cut(prior_big,frame->big);
                if(scene_cut) still=0;
                gt_bigmap_pose p{};
                auto solve=[&](int mode) {
                    const int rc=gt_bigmap_track(world.get(),frame->big.bgra.data(),big_side,big_side,4*big_side,
                                                 GT_BGRA8,frame->big_time,mode,&p);
                    if(rc && !stopping) throw std::runtime_error(gt_last_error());
                };
                if(had_view) solve(GT_LOCAL_ONLY);
                if(p.status==GT_LOST && (had_view || frame->cold_probe || frame->big_time>=last_cold+cadence::cold_seconds)) {
                    last_cold=frame->big_time;solve(GT_GLOBAL_ONLY);
                }
                if(p.status!=GT_LOST && seconds()-frame->big_time<=.65) {
                    bool stationary=!scene_cut && p.status==GT_LOCAL &&
                        std::hypot(p.x-past.x,p.y-past.y)/p.scale<=.60 &&
                        128*std::abs(p.scale-past.scale)/p.scale<=.55;
                    still=stationary?std::min(still+1,4):0;
                    next.world=view_of(*frame,p,still);
                    if(next.world.valid()) {
                        next.world.motion_from(previous.world,had_view && !scene_cut &&
                            previous.epoch==seen && !previous.world_held && previous.time==last_big &&
                            previous.world.measured_time==previous.time && previous.heartbeat<previous.time,stationary);
                        next.time=frame->big_time;past=p;prior_big=frame->big;last_big=next.time;
                        world_gate.measured();
                        const bool was_static_mini=previous.epoch==seen && previous.pose.status==GT_LOCAL &&
                            previous.time==last_local && previous.heartbeat>=previous.time &&
                            frame->time>=previous.heartbeat && frame->time-previous.heartbeat<=.65;
                        resume.world(next.time,was_static_mini);last_local=-1;
                        gt_reset(local.get());detector.reset();misses=0;
                        {
                            std::lock_guard lock(state_lock);
                            if(foreground.generation==seen) {
                                bool first=!last_fix.world.valid();
                                last_fix=next;last_world_source=next.time;
                                feedback.tested(next.time,false,true);
                                wake_ui();if(first) ping_capture();
                            }
                        }
                        frames.release();
                        continue;
                    }
                }
                if(had_view && p.status==GT_LOST) {
                    still=0;
                    if(world_gate.failed()) {
                        world_reset();
                        std::lock_guard lock(state_lock);
                        if(foreground.generation==seen && last_fix.world.valid()) {last_fix={};wake_ui();}
                    } else {
                        std::lock_guard lock(state_lock);
                        if(foreground.generation==seen && last_fix.world.valid()) {
                            last_fix.world_held=true; // draw only; a moving view is not clickable
                            last_fix.world.freeze_motion();wake_ui();
                        }
                    }
                }
                next.world={};
            }

            auto hint=scene.blank?std::optional<gt_pose>{}:resume.take(frame->time,global_seed,last_big>=0);
            if(hint && gt_seed_pose(local.get(),&*hint,std::max(0.,frame->time-.075))) {
                hint.reset();gt_reset(local.get());
            }
            // After a long static WGC interval the Kalman clock has
            // legitimately expired. A recent same-content receipt supplies
            // a search *hint* only; this frame still has to verify locally.
            bool static_seed=!hint && !global_seed && (previous.pose.status==GT_LOCAL || previous.pose.status==GT_GLOBAL) &&
                previous.epoch==seen && previous.heartbeat>=previous.time &&
                frame->time-previous.time>1.25 && frame->time>=previous.heartbeat &&
                frame->time-previous.heartbeat<=.65 && !scene.blank;
            if(static_seed && gt_seed_pose(local.get(),&previous.pose,std::max(0.,frame->time-.65)))
                throw std::runtime_error(gt_last_error());
            if(!scene.blank && gt_track(local.get(),frame->map.bgra.data(),240,240,960,GT_BGRA8,
                                       frame->time,GT_LOCAL_ONLY,&next.pose)!=0 && !stopping)
                throw std::runtime_error(gt_last_error());
            if(hint && !resume.confirmed(next.pose,*hint,frame->map.bgra.data())) {
                gt_reset(local.get());next.pose={NAN,NAN,NAN,0,1,0,-1,GT_LOST};
            }
            int confirmed=-1;
            if(next.pose.status==GT_LOCAL) {
                next.local_measured=true;resume.measured(next.pose,frame->time,frame->map.bgra.data());
                if(gt_view_yaw(local.get(),&next.view_yaw,&next.view_confidence))
                    throw std::runtime_error(gt_last_error());
                misses=0;last_local=frame->time;
                if(last_big>=0) world_reset();
                gt_pose now{},future{};
                if(!static_seed && !hint && !global_seed && !gt_predict(local.get(),next.time,&now) &&
                   !gt_predict(local.get(),next.time+.1,&future)) {
                    next.vx=(future.x-now.x)*10.;next.vy=(future.y-now.y)*10.;
                }
                CaptureIntent gate;
                const Route *selected{};
                {std::lock_guard lock(state_lock);gate=intent;selected=route;}
                auto t=target_for(*selected,gate.index,next.pose,ppm);
                if(!static_seed && !hint && !global_seed && auto_fix(next,seconds()) && gate.matches(*frame,t))
                    confirmed=detector.observe(t,*frame);
                else detector.reset();
            } else {
                detector.reset();
                if(last_big>=0) {
                    // No ROI or first three actual failures. Keep the old
                    // verification and its true age; don't publish a mini
                    // miss over it. A measured mini above still wins.
                    if(!scene.blank && world_gate.misses) submit(*frame,scene);
                    frames.release();continue;
                }
                ++misses;
                next.sleeping=scene.blank || misses>=6;
                if(scene.blank || misses>=5) gt_reset(local.get());
                hold_minimap(next,previous,misses,scene.blank,frame->time);
                if(!scene.blank) submit(*frame,scene);
            }
            {
                std::lock_guard lock(state_lock);
                if(foreground.generation==seen) {
                    bool changed=last_fix.world.valid() || last_fix.pose.status!=next.pose.status;
                    // Preserve only a newer, scene-verified global view.
                    if(next.pose.status!=GT_LOST || last_fix.pose.status!=GT_GLOBAL ||
                       !last_fix.valid(seconds()) || !scene.matches(reply_scene))
                        last_fix=next;
                    feedback.tested(frame->time,scene.blank,next.local_measured);
                    if(changed) wake_ui();
                    if(confirmed>=0 && intent.revision==frame->gate && auto_fix(last_fix,seconds())) {
                        mark_receipt=MarkReceipt{frame->time,frame->epoch,frame->gate,confirmed};
                        if(!PostMessageW(messages,mark_message,WPARAM(confirmed),LPARAM(frame->gate)))
                            mark_receipt.reset();
                    }
                }
            }
            frames.release();
        }
    }
};
Pipeline::Pipeline(HWND w,const Settings &s,const Route &r,double ppm)
  :impl_(std::make_unique<Impl>(w,s,r,ppm)){}
Pipeline::~Pipeline()=default;
bool Pipeline::consume_world_wake() noexcept {return impl_->world_wake.consume();}
void Pipeline::activate(HWND w,Layout boxes){impl_->activate(w,boxes);}
void Pipeline::target(const Route &route,int n,AutoMarkMode mode){
    bool enabled=mode!=AutoMarkMode::off;
    std::lock_guard lock(impl_->state_lock);
    auto &i=impl_->intent;
    if(impl_->route!=&route || i.index!=n || i.auto_mark!=enabled || i.mode!=mode) {
        impl_->route=&route;
        i={n,enabled,i.revision+1,mode};impl_->mark_receipt.reset();
    }
}
Fix Pipeline::snapshot() const {
    std::lock_guard l(impl_->state_lock);
    auto f=impl_->last_fix;
    if(f.time!=impl_->latest_source) f.local_measured=false; // newer crop awaiting verification
    return f;
}
TrackingStatus Pipeline::tracking_status(double now) const {
    std::lock_guard l(impl_->state_lock);
    return impl_->feedback.status(now,impl_->last_fix,impl_->active_backend.load());
}
CaptureDiagnostic Pipeline::capture_diagnostic() const {
    std::lock_guard l(impl_->state_lock);return impl_->diagnostic;
}
CaptureHealth Pipeline::capture_health() const {return capture_diagnostic().health;}
bool Pipeline::request_locator(HWND game) {
    auto &p=*impl_;std::lock_guard l(p.state_lock);
    if(!game || p.foreground.game!=game || p.settings.demo || p.locating || p.locate_requested ||
       p.diagnostic.health==CaptureHealth::denied || GetForegroundWindow()!=game)return false;
    p.located.reset();++p.locator_token;p.locate_requested=true;p.ping_capture();return true;
}
bool Pipeline::locator_busy() const{std::lock_guard l(impl_->state_lock);return impl_->locating || impl_->locate_requested || impl_->located.has_value();}
void Pipeline::cancel_locator(){std::lock_guard l(impl_->state_lock);impl_->cancel_locator_locked();}
std::optional<Rect> Pipeline::take_locator(HWND game,int w,int h){
    std::lock_guard l(impl_->state_lock);auto r=std::exchange(impl_->located,std::nullopt);
    if(!r || r->game!=game || r->w!=w || r->h!=h || GetForegroundWindow()!=game)return {};
    return r->box;
}
Backend Pipeline::backend() const {return impl_->active_backend.load();}
bool Pipeline::auxiliary_armed(const Route &r,int index,const Fix &measured,double now) const {
    std::lock_guard lock(impl_->state_lock);
    const auto &i=impl_->intent;
    return impl_->route==&r && i.index==index && i.auto_mark && impl_->foreground.game &&
           impl_->aux_time>=0 && now>=impl_->aux_time && now-impl_->aux_time<=.40 &&
           impl_->aux_gate==i.revision && impl_->aux_index==index &&
           impl_->aux_epoch==impl_->foreground.generation && measured.epoch==impl_->aux_epoch &&
           impl_->latest_source==measured.time && impl_->last_fix.time==measured.time && auto_fix(impl_->last_fix,now) && auto_fix(measured,now) &&
           i.wants_aux(target_for(r,index,measured.pose,impl_->ppm));
}
Fix Pipeline::confirmed_fix(const Route &route,int index,std::uint64_t revision) const {
    std::lock_guard lock(impl_->state_lock);
    const auto &intent=impl_->intent;
    if(impl_->route!=&route || intent.index!=index || !intent.auto_mark ||
       intent.revision!=revision || !impl_->foreground.game ||
       GetForegroundWindow()!=impl_->foreground.game || !impl_->mark_receipt) return {};
    const auto r=*impl_->mark_receipt;
    if(r.target!=index || r.gate!=revision) return {};
    impl_->mark_receipt.reset(); // consume actual detection exactly once
    if(r.epoch!=impl_->foreground.generation || impl_->last_fix.epoch!=r.epoch ||
       impl_->latest_source!=r.source || impl_->last_fix.time!=r.source || !auto_fix(impl_->last_fix,seconds())) return {};
    return impl_->last_fix;
}
} // namespace tg
