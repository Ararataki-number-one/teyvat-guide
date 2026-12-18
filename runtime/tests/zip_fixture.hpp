#pragma once
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace {
namespace fs=std::filesystem;
using Vec=std::vector<unsigned char>;
void ensure(bool a,const char* s){ if(!a)throw std::runtime_error(s); }
void u16(Vec& b,std::uint16_t x){b.push_back(static_cast<unsigned char>(x));b.push_back(static_cast<unsigned char>(x>>8));}
void u32(Vec& b,std::uint32_t x){u16(b,std::uint16_t(x));u16(b,std::uint16_t(x>>16));}
std::uint32_t crc(std::string_view v){
    auto c=0xffffffffU;
    for(auto b:v){c^=static_cast<unsigned char>(b);for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320U:0);}
    return ~c;
}
void zip(const fs::path& p,std::string_view json) {
    Vec b;
    const std::string_view name="route.json";
    const auto sz=static_cast<std::uint32_t>(json.size());
    auto pair=[&]{u32(b,sz);u32(b,sz);};
    const auto sig=crc(json);
    u32(b,0x04034b50);u16(b,20);u16(b,0);u16(b,0);u16(b,0);u16(b,0);u32(b,sig);pair();u16(b,10);u16(b,0);
    b.insert(b.end(),name.begin(),name.end());b.insert(b.end(),json.begin(),json.end());
    const auto cd=static_cast<std::uint32_t>(b.size());
    u32(b,0x02014b50);u16(b,20);u16(b,20);u16(b,0);u16(b,0);u16(b,0);u16(b,0);u32(b,sig);pair();
    u16(b,10);u16(b,0);u16(b,0);u16(b,0);u16(b,0);u32(b,0);u32(b,0);
    b.insert(b.end(),name.begin(),name.end());
    const auto len=static_cast<std::uint32_t>(b.size())-cd;
    u32(b,0x06054b50);u16(b,0);u16(b,0);u16(b,1);u16(b,1);u32(b,len);u32(b,cd);u16(b,0);
    std::ofstream f(p,std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()));
    ensure(bool(f),"could not write fixture");
}
struct Temp {
    fs::path dir=fs::temp_directory_path()/("tg-storage-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp(){fs::create_directory(dir);}
    ~Temp(){std::error_code ec;fs::remove_all(dir,ec);}
};
template<class F> void rejects(F func,const char* why) {
    try { func(); }
    catch(const std::exception&) { return; }
    throw std::runtime_error(why);
}
}
