#include "../app/live_diag.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
namespace fs=std::filesystem;
void check(bool ok,const char* reason){if(!ok){std::cerr<<reason<<"\n";std::exit(1);}}
std::string read(const fs::path& p) {std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
int main(){
    fs::path dir=fs::temp_directory_path()/("r14-diag-"+std::to_string(
        std::chrono::high_resolution_clock::now().time_since_epoch().count()));
    check(fs::create_directory(dir),"fixture");
    struct Clean{fs::path p; ~Clean(){std::error_code ec;fs::remove_all(p,ec);}} clean{dir};
    auto path=dir/"live_diag.log";
    live_diag::Logger l;live_diag::Sample s;
    check(!l.record(0,s) && !fs::exists(path),"disabled");
    l.set_path(path);s.hr=0x80070005u;s.backend="wgc";s.health="denied";s.phase="affinity";
    s.mini_score=0.9234;s.mini_x=918;s.clicks_ok=42;s.clicks_drop=3;
    check(l.record(50,s),"initial sample");
    auto first=read(path);check(first.ends_with("alt=0 pin=0 clicks=42/3\n"),"click counts");
    check(first.find("backend=wgc health=denied phase=affinity hr=0x80070005")!=std::string::npos,"unsigned hr");
    check(first.find("mini=pending/0.923/918,0")!=std::string::npos,"score and coords");
    s.mini_x++;s.clicks_drop++;check(!l.record(2049,s) && read(path)==first,"2s cap");
    check(l.record(2050,s),"periodic sample");s.hr=0xffffffffu;
    check(l.record(2051,s) && read(path).find("hr=0xFFFFFFFF")!=std::string::npos,"hr transition");
    s.mini_status="lost";check(l.record(2052,s),"track transition");
    s.phase="secret\nforged";check(!l.record(2054,s) && read(path).find("secret")==std::string::npos,"enum-only");
    s.phase="none";s.health="ok";
    std::string full;
    // Fill with intact records, not arbitrary padding mistaken for an owned log.
    while(full.size()+first.size()<=live_diag::byte_cap) full+=first;
    std::ofstream(path,std::ios::binary|std::ios::trunc)<<full;
    std::string view;
    check(live_diag::read_log(path,view)&&view==full,"read-only bounded viewer");
    check(l.record(4055,s) && fs::file_size(path)<768 && read(path).find('Z')==std::string::npos,"in-place rollover");
    std::ofstream(path,std::ios::binary|std::ios::trunc)<<std::string(131072,'Z');
    check(!l.record(6055,s) && fs::file_size(path)==131072,"oversize unrelated log left untouched");
    std::ofstream(path,std::ios::binary|std::ios::trunc)<<"personal file";
    check(!l.record(8055,s) && read(path)=="personal file" && !live_diag::read_log(path,view) && view.empty(),"unrelated text left untouched");
    std::ofstream(path,std::ios::binary|std::ios::trunc)<<first;
    const auto missing=dir/"absent"/"x.log";l.set_path(missing);check(!l.record(0,s)&&!fs::exists(missing),"missing parent is nonfatal");
    std::error_code ec;fs::create_hard_link(path,dir/"link.log",ec);
    if(!ec) {auto saved=read(path);l.set_path(dir/"link.log");check(!l.record(10,s)&&read(path)==saved,"refuse hardlink");fs::remove(dir/"link.log");}
    fs::create_symlink(path,dir/"sym.log",ec);
    if(!ec) {auto saved=read(path);l.set_path(dir/"sym.log");check(!l.record(10,s)&&read(path)==saved,"refuse symlink");}
    fs::create_directory_symlink(dir,dir/"alias",ec);
    if(!ec) {l.set_path(dir/"alias"/"new.log");check(!l.record(10,s)&&!fs::exists(dir/"new.log"),"refuse parent symlink");}
    std::cout<<"PASS live diagnostic UTF-8 format, uint32 HRESULT, periodic/transition, cap and link safety\n";
}
