#include "app/tracking_feedback.hpp"
#include "app/capture_cadence.hpp"
#include <cstdio>
#include <stdexcept>

using namespace tg;
namespace {
void check(bool ok,const char *msg) { if(!ok) throw std::runtime_error(msg); }
Fix local() {
    Fix f;f.time=1;f.epoch=2;f.pose={120,300,0,.8,1,0,0,GT_LOCAL};
    f.local_measured=true;f.vx=10;return f;
}
Fix world() {
    Fix f;f.time=1;f.epoch=2;
    auto &w=f.world;w.layer=0;w.width=1920;w.height=1080;w.scale=2;w.score=.9;w.confirmed=96;
    return f;
}
void continuity() {
    auto f=local();
    check(f.valid(2.049) && !f.valid(2.051),"UI time limit");
    Fix held;
    for(int i=1;i<=4;++i) {
        held.epoch=2;
        check(hold_minimap(held,f,i,false,1.+i*.20),"short miss should hold");
        check(held.time==1 && held.local_held && !held.local_measured,"held provenance");
        check(held.valid(1.849) && !held.valid(1.851),"held age limit");
        check(std::abs(held.extrapolate(1.8).x-122)<1.e-8,"prediction cap");
        check(!same_content_tick(held,2,1,1,1.1),"failed frames cannot obtain heartbeat");
        f=held;
    }
    check(!hold_minimap(held,f,5,false,1.5) && !hold_minimap(held,f,1,true,1.05) &&
          !hold_minimap(held,f,1,false,1.851),"hold exit");
    held.epoch=4;check(!hold_minimap(held,f,1,false,1.05),"old epoch");
    check(!hold_minimap(held,world(),1,false,1.05),"world cannot seed mini hold");
    auto w=world();check(w.world_fresh(1.649) && !w.world_fresh(1.651),"world age limit");
    WorldHysteresis h;check(!h.failed() && !h.failed(),"first pan hiccup");h.measured();
    check(!h.failed() && !h.failed() && !h.failed() && h.failed(),"four actual tested frames required");
}
void ticks() {
    auto absolute=local();absolute.local_measured=false;absolute.pose.status=GT_GLOBAL;
    for(auto f:{world(),local(),absolute}) {
        const bool map=f.world.valid();
        for(int i=1;i<=80;++i) {
            const double now=1.+i*.065;
            check(!same_content_tick(f,3,1,1,now) && !same_content_tick(f,2,-1,1,now) &&
                  !same_content_tick(f,2,1,1.1,now),"unbound/stale receipt");
            check(same_content_tick(f,2,1,1,now),"same source continuity");
            check(f.time==1 && !f.local_measured && auto_fix(f,now)==false,"heartbeat must not measure/arm");
            check(map?f.world_fresh(now):f.valid(now) && f.extrapolate(now).x==120,
                  "same pixels must not drift or disappear");
        }
        check(!same_content_tick(f,2,1,1,8.),"expired proof resurrection");
    }
    auto g=local();g.pose.status=GT_PREDICTED;
    check(!same_content_tick(g,2,1,1,1.05),"unconfirmed predicted display latched");
    auto w=world();w.world_held=true;
    check(!same_content_tick(w,2,1,1,1.05),"failed map frame latched");
}
void pinned_resume() {
    MinimapResume r;auto f=local();auto &p=f.pose;p.score=.72;
    // Deterministic full-detail field, unchanged, translated, and a
    // different scene. This is an image-identity check, not atlas proof.
    auto a=std::make_unique<Buffer<240,240>>(),b=std::make_unique<Buffer<240,240>>(),c=std::make_unique<Buffer<240,240>>();
    unsigned state=33;
    for(int y=0;y<240;++y) for(int x=0;x<240;++x) {
        state=1664525*state+1013904223;a->bgra[4*(y*240+x)+1]=Byte(state>>24);
        c->bgra[4*(y*240+x)+1]=Byte(~(state>>24));
    }
    for(int y=0;y<240;++y) for(int x=0;x<216;++x)
        b->bgra[4*(y*240+x)+1]=a->bgra[4*(y*240+x+24)+1];
    r.measured(p,1.,a->bgra.data());r.world(2.);r.world(60.7);
    check(r.take(60.8,false,true).has_value() && r.take(60.85,false,true).has_value(),
          "a failed pan probe consumed the pinned hint");
    auto seed=r.take(61.);check(seed.has_value(),"60s pinned hint");
    auto moved=p;moved.x+=24.;check(r.confirmed(moved,p,b->bgra.data()),"24px aligned shift");
    moved.x+=.01;check(!r.confirmed(moved,p,b->bgra.data()),"unbounded resume");
    check(!r.confirmed(p,p,c->bgra.data()),"new terrain/teleport with old seed");
    moved=p;moved.layer=1;check(!r.confirmed(moved,p,a->bgra.data()),"layer mismatch");
    moved=p;moved.scale=1.2;check(!r.confirmed(moved,p,a->bgra.data()),"scale mismatch");
    r.measured(p,1.,a->bgra.data());r.world(1.1);r.world(60.9);
    check(!r.take(61.01),"expired stored measurement");
    r.measured(p,1.,a->bgra.data());r.world(1.1);check(!r.take(1.2,true),"global seed must win");
    r.measured(p,1.,a->bgra.data());r.world(15.,true);check(r.take(15.1).has_value(),"attested static mini on open");
    r.measured(p,1.,a->bgra.data());r.world(15.,false);r.world(15.1);check(!r.take(15.2),"no static receipt on open");
    p.score=.7199;r.measured(p,1.,a->bgra.data());r.world(1.1);check(!r.take(1.2),"low-quality seed");
}
}
int main() try {
    using namespace std::chrono_literals;
    static_assert(cadence::capture(false,true,false,true)==16ms && cadence::capture(false,false,false,true)==65ms &&
        cadence::capture(false,false,false)==85ms && cadence::capture(false,false,true)==220ms);
    continuity();ticks();pinned_resume();
    std::puts("R16 display, source-bound WGC policy, four tested misses, 60s terrain identity: passed");
    return 0;
} catch(const std::exception &e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
