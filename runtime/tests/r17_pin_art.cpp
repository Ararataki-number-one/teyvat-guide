#include "overlay/map_pin_art.hpp"
#include "overlay/alpha_damage.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace tg;
using namespace tg::hud;

namespace {
void need(bool ok,const char *message) {if(!ok) throw std::runtime_error(message);}
bool equal(float a,float b) {return std::abs(a-b)<.0001f;}
void file_contract(const std::filesystem::path &folder) {
    need(map_icon_slot(Kind::unknown)==MapIcon::count && map_icon_slot(Kind::other)==MapIcon::count &&
         map_icon_slot(Kind::other,true)==MapIcon::teleport,"missing/teleport slot");
    for(unsigned i=0;i<map_icon_files.size();++i) {
        need(i==8 || unsigned(map_icon_slot(Kind(1+i)))==i,"kind-to-name mismatch");
        std::filesystem::path name(map_icon_files[i]);need(name==name.filename(),"artwork name not fixed basename");
        std::ifstream f(folder/name,std::ios::binary);
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>{}};
        need(map_icon_png(bytes),"bundled artwork rejected");
        for(size_t pos=0;pos<33;++pos) {bytes[pos]^=1;need(!map_icon_png(bytes),"malformed PNG IHDR accepted");bytes[pos]^=1;}
        need(!map_icon_png(std::span(bytes).first(32)),"truncated header accepted");
        bytes.resize(map_icon_limit+1);need(!map_icon_png(bytes),"oversize input accepted");
    }
}
void geometry() {
    using R=PinRole;
    need(equal(world_pin_radius(R::focus,1,10),14) && equal(world_pin_radius(R::focus,2,1),22),"focus clamp");
    need(equal(world_pin_radius(R::route,.4f,1),11) && equal(world_pin_radius(R::route,5,1),17),"route clamp");
    need(equal(world_pin_radius(R::route,1.5f,2),15.75f/float(std::pow(2.,.18))),"zoom law");
    need(equal(world_pin_radius(R::route,1.3f,.05),world_pin_radius(R::route,1.3f,.8)),"low zoom floor");
    need(equal(world_pin_radius(R::other,1.5f,2),.84f*world_pin_radius(R::route,1.5f,2)),"other scale");
    need(equal(world_pin_radius(R::official,.1f,1),8.5f) && equal(world_pin_radius(R::official,2.,1),13.5f),"official clamp");
    need(route_over_official(0,8) && !route_over_official(8,.01),"official 8px radius");
    for(auto role:{R::focus,R::route,R::other,R::official,R::teleport})
        for(bool hot:{false,true}) for(int status:{0,1,2}) {
            const auto m=pin_ink(role,17,status,hot,1);
            need(equal(m.r,17*(hot?1.24f:1.f)) && equal(m.art_alpha,status==1?.36f:1.f),"hover/complete");
            need(m.ink_radius>m.r+m.stroke/2 && (!hot || m.ink_radius>m.hover_r+1.2f) &&
                  (!m.halo_r || m.ink_radius>m.halo_r+1) &&
                  (!m.skip_r || m.ink_radius>m.skip_r+.85f),"rim or halo exceeds damage");
            need(status!=1 || (m.badge_r>0 && m.ink_radius>std::hypot(m.badge_xy,m.badge_xy)+m.badge_r+.65f),"check exceeds damage");
            need(m.opaque_radius==((status!=1 && (role==R::focus || role==R::teleport))?m.r-1:0),"translucent disk occludes pins");
            AlphaTiles old,current;old.reset(384,192);current.reset(384,192);
            const auto mark=[&](AlphaTiles &t,float x){t.add(x-m.ink_radius,64-m.ink_radius,x+m.ink_radius,64+m.ink_radius);};
            mark(old,62);mark(current,290);const auto repaint=current.plan(old);
            need(repaint.cleared_pixels()>0 && repaint.copied_pixels()>0 && repaint.copied_pixels()<384*192,"pin movement alpha clear/copy");
        }
}
}
int main(int argc,char **argv) try {
    need(argc==2,"missing map icon directory");
    file_contract(argv[1]);geometry();
    std::cout<<"9 fixed RGBA8 assets, header mutations, byte limit, DPI/zoom radii, badge/rim/halo extent and alpha transfer passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
