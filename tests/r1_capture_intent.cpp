// Portable regression: validate capture policy and ring metadata, not Windows
// driver behavior. A recycled slot still contains old BGRA by design.
#include "app/navigation.hpp"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void check(bool c, const char *why) { if (!c) throw std::runtime_error(why); }
}
int main() try {
    using namespace tg;
    auto f=std::make_unique<CaptureFrame>();
    CaptureIntent gate{4,true,37};
    Target close{4,Kind::chest,25.};
    check(gate.wants_aux(close),"25m boundary must arm");
    check(!gate.wants_aux({4,Kind::chest,25.00001}),"outside boundary captured aux");
    check(!gate.wants_aux({4,Kind::unknown,4.}),"unsupported point kind armed");
    check(!gate.wants_aux({4,Kind::chest,NAN}),"invalid distance armed");
    check(!gate.wants_aux({5,Kind::chest,4.}),"old target armed");
    f->aux_fresh=true; f->aux_target=4; f->gate=37;
    check(gate.matches(*f,close),"fresh matched aux discarded");
    gate.auto_mark=false;
    check(!gate.wants_aux(close) && !gate.matches(*f,close),"manual mode armed");
    gate.auto_mark=true; ++gate.revision;
    check(!gate.matches(*f,close),"old gate revision used");
    f->gate=gate.revision; f->aux_target=5;
    check(!gate.matches(*f,close),"old auxiliary target accepted");
    f->aux_target=4;
    check(!gate.matches(*f,{4,Kind::chest,25.1}),"new measured fix outside accepted");
    f->prompt.bgra[0]=123; f->loot.bgra[0]=246;
    f->invalidate_aux();
    check(f->prompt.bgra[0]==123 && f->loot.bgra[0]==246 && !gate.matches(*f,close),
          "map-only path must invalidate metadata, not spend time clearing old ROI bytes");
    PassBy detector;
    check(!detector.update({4,Kind::chest,8.},10.),"exactly 8m is not entry");
    check(!detector.update({4,Kind::chest,21.},10.125),"false pass-through");
    check(!detector.update({4,Kind::chest,7.99},10.25),"early alarm on entering");
    check(!detector.update({4,Kind::chest,20.},10.375),"exactly 20m is not exit");
    check(detector.update({4,Kind::chest,20.01},10.50),"missed exit hint");
    check(!detector.update({4,Kind::chest,22.},10.625),"duplicate hint");
    detector.update({4,Kind::chest,1.},10.75);
    check(!detector.update({5,Kind::chest,22.},10.875),"point switch leaked enter state");
    detector.update({4,Kind::chest,1.},11.);
    check(!detector.update({4,Kind::chest,22.},12.),"stale hint after tracking gap");
    std::cout << "R1 capture policy: distance, stale ring slot, revision, target and pass-by pass\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';return 1;
}
