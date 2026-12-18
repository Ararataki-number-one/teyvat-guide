// Archive-level regressions using one real supplied thumbnail. No extraction.
#include "storage/route.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <memory>
#include <string>

namespace {
using Json=nlohmann::json;
void write(const fs::path &p,const Json &manifest,const Vec &picture) {
    std::string json=manifest.dump();
    std::string_view image(reinterpret_cast<const char*>(picture.data()),picture.size());
    Vec b,central;
    auto store=[&](std::string_view name,std::string_view content) {
        const auto off=std::uint32_t(b.size());
        auto metadata=[&](Vec &v) {
            u16(v,20);u16(v,0);u16(v,0);u16(v,0);u16(v,0);
            u32(v,crc(content));u32(v,std::uint32_t(content.size()));u32(v,std::uint32_t(content.size()));
            u16(v,std::uint16_t(name.size()));u16(v,0);
        };
        u32(b,0x04034b50);metadata(b);
        b.insert(b.end(),name.begin(),name.end());b.insert(b.end(),content.begin(),content.end());
        u32(central,0x02014b50);u16(central,20);metadata(central);
        u16(central,0);u16(central,0);u16(central,0);u32(central,0);u32(central,off);
        central.insert(central.end(),name.begin(),name.end());
    };
    store("route.json",json);store("thumbs/t.webp",image);
    const auto at=std::uint32_t(b.size());
    b.insert(b.end(),central.begin(),central.end());
    u32(b,0x06054b50);u16(b,0);u16(b,0);u16(b,2);u16(b,2);
    u32(b,std::uint32_t(central.size()));u32(b,at);u16(b,0);
    std::ofstream stream(p,std::ios::binary);
    stream.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));
    ensure(bool(stream),"fixture write failed");
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    ensure(argc==2 || argc==3,"usage: runtime-r7-teleport-tests SAMPLE [MAP]");
    auto sample=tg::load_route(argv[1]);
    ensure(sample.teleports.size()==6 && sample.waypoints.size()==71 && sample.points.size()==27 &&
           sample.teleport_for(1) && sample.teleport_for(2) && sample.teleport_for(2)->kind=="statue" &&
           !sample.teleport_for(6),"bad V4 sample count or entry type");
    for(const auto &t:sample.teleports)
        ensure(sample.teleport_for(t.segment)==&t && !sample.read_thumb(t.thumbnail).empty(),
               "V4 teleport resolution or image data failed");
    if(argc==3 && !fs::path(argv[2]).empty()) {
        fs::path atlas=argv[2];
        auto s=atlas.u8string();
        std::unique_ptr<gt_tracker,decltype(&gt_close)> map(
            gt_open(reinterpret_cast<const char*>(s.c_str())),gt_close);
        gt_map_info info{};
        ensure(map && !gt_info(map.get(),&info),"map open");
        tg::validate_map(sample,atlas,info);
        sample.teleports[0].x=info.width;
        rejects([&]{tg::validate_geometry(sample,atlas,info);},"X at selected width accepted");
    }
    Temp tmp;
    auto path=tmp.dir/"test.groute";
    auto thumb=sample.read_thumb(sample.teleports.front().thumbnail);
    auto manifest=Json::parse(R"({
      "format_version":1,"map":"a.gmap","points":[],
      "waypoints":[{"t":0,"x":1,"y":2,"layer":0,"segment":7}],
      "teleports":[{"x":5,"y":4,"layer":0,"segment":7,"kind":"waypoint",
                    "label":"巡猎者木屋","thumbnail":"thumbs/t.webp"}]})");
    write(path,manifest,thumb);
    auto good=tg::load_route(path);
    ensure(good.teleport_for(7) && !good.teleport_for(0),"sparse segment ID not found");
    auto bad=[&](const Json &doc,const Vec &data) {
        write(path,doc,data);
        rejects([&]{(void)tg::load_route(path);},"malformed teleport accepted");
    };
    auto altered=manifest;
    altered["teleports"].push_back(manifest["teleports"][0]);bad(altered,thumb);
    for(auto [key,value]:std::vector<std::pair<std::string,Json>>{
           {"x",-1},{"y",65535},{"x","5"},{"x",nullptr},{"layer",1},{"segment",false},
           {"segment",4},{"kind","chest"},{"label","   "},{"label",19},{"label",std::string(257,'x')},
           {"thumbnail",""},{"thumbnail","thumbs/missing.webp"},{"thumbnail","thumbs/../t.webp"}}) {
        auto doc=manifest;doc["teleports"][0][key]=value;bad(doc,thumb);
    }
    for(auto key:{"x","y","segment","layer","kind","label","thumbnail"}) {
        auto doc=manifest;doc["teleports"][0].erase(key);bad(doc,thumb);
    }
    altered=manifest;
    altered["teleports"][0]["x"]=64;
    write(path,altered,thumb);
    auto off=tg::load_route(path);
    rejects([&]{tg::validate_geometry(off,"a.gmap",{64,64,1,4,1.});},"selected atlas bounds bypass");
    altered["map_info"]={{"width",64},{"height",64},{"layers",1}};
    bad(altered,thumb);
    auto corrupt=thumb;corrupt[8]='?';bad(manifest,corrupt);
    auto legacy=manifest;legacy.erase("teleports");zip(path,legacy.dump());
    ensure(tg::load_route(path).teleports.empty(),"legacy v1 without teleports");
    std::cout<<"V4: six entries, 27 collectibles, strict field/geometry/WebP checks; v1 legacy accepted\n";
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
