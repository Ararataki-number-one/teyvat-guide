// R14: optional local diagnostics. No window title, HWND, process name, ID,
// image or arbitrary text; a fixed-size line of numeric and enumerated fields.
#pragma once
#include <array>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <initializer_list>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace live_diag {
inline constexpr std::size_t byte_cap = 64 * 1024;
struct Sample {
    int fg_w{},fg_h{},elev_self{-1},elev_game{-1};
    std::string_view backend{"auto"},health{"ok"},phase{"none"};
    std::uint32_t hr{};
    int roi_x{},roi_y{},roi_w{},roi_h{};
    std::string_view mini_status{"pending"}; double mini_score{}; int mini_x{},mini_y{};
    std::string_view big_status{"pending"}; double big_score{}; int big_x{},big_y{};
    int shown_p{},shown_c{},shown_k{},shown_w{};
    bool alt{},pin{};
    std::uint64_t clicks_ok{},clicks_drop{};
};
namespace detail {
inline bool one(std::string_view s,std::initializer_list<std::string_view> list) {
    for(auto v:list) if(v==s) return true;
    return false;
}
inline bool valid(const Sample& s) {
    auto track=[](auto t){return one(t,{"pending","locked","waiting","lost"});};
    return one(s.backend,{"auto","wgc","dxgi","gdi"}) &&
      one(s.health,{"ok","elevated_fallback","denied","failed"}) &&
      one(s.phase,{"none","affinity","geometry","elevation","wgc_start","wgc_frame","dxgi_start","dxgi_frame","gdi_frame","masked"}) &&
      track(s.mini_status) && track(s.big_status) &&
      s.elev_self>=-1 && s.elev_self<=1 && s.elev_game>=-1 && s.elev_game<=1 &&
      s.fg_w>=0 && s.fg_h>=0 && s.roi_w>=0 && s.roi_h>=0 &&
      s.shown_p>=0 && s.shown_c>=0 && s.shown_k>=0 && s.shown_w>=0;
}
inline std::string score(double d) {
    // Keep decimal points locale-independent; NaN/inf/outliers aren't evidence.
    if(!std::isfinite(d) || std::abs(d)>9999) return "0.000";
    std::array<char,32> buf{};
    auto end=std::to_chars(buf.data(),buf.data()+buf.size(),d,std::chars_format::fixed,3);
    return end.ec==std::errc{} ? std::string(buf.data(),end.ptr) : "0.000";
}
inline std::string format(std::int64_t stamp,const Sample& s) {
    if(!valid(s)) return {};
    auto n=[](auto v){return std::to_string(v);};
    const char* hex="0123456789ABCDEF"; std::string hr(8,'0');
    for(int i=0;i<8;++i) hr[7-i]=hex[(s.hr>>(4*i))&15u];
    return n(stamp)+" | fg="+n(s.fg_w)+"x"+n(s.fg_h)+" | elev="+n(s.elev_self)+"/"+n(s.elev_game)+
      " | backend="+std::string(s.backend)+" health="+std::string(s.health)+" phase="+std::string(s.phase)+" hr=0x"+hr+
      " | roi="+n(s.roi_x)+","+n(s.roi_y)+","+n(s.roi_w)+","+n(s.roi_h)+
      " | mini="+std::string(s.mini_status)+"/"+score(s.mini_score)+"/"+n(s.mini_x)+","+n(s.mini_y)+
      " | big="+std::string(s.big_status)+"/"+score(s.big_score)+"/"+n(s.big_x)+","+n(s.big_y)+
      " | shown="+n(s.shown_p)+","+n(s.shown_c)+","+n(s.shown_k)+","+n(s.shown_w)+
      " | alt="+n(int(s.alt))+" pin="+n(int(s.pin))+" clicks="+n(s.clicks_ok)+"/"+n(s.clicks_drop)+"\n";
}
// A pre-existing file is ours only if every line matches the complete grammar.
// A fixed parser avoids regex backtracking and never reflects untrusted text.
struct Cursor {
    std::string_view tail;
    bool literal(std::string_view s) {
        if(tail.size()<s.size() || tail.substr(0,s.size())!=s) return false;
        tail.remove_prefix(s.size()); return true;
    }
    bool digits(unsigned maxlen,unsigned minlen=1) {
        unsigned n=0;
        while(n<tail.size() && tail[n]>='0' && tail[n]<='9') {if(++n>maxlen) return false;}
        if(n<minlen) return false;
        tail.remove_prefix(n);return true;
    }
    bool integer(){literal("-");return digits(10);}
    bool word(std::initializer_list<std::string_view> list) {
        for(auto choice:list) if(literal(choice)) return true;
        return false;
    }
    bool hex8(){
        for(int i=0;i<8;++i) {
            if(tail.empty()) return false;
            auto c=tail.front();if(!(c>='0'&&c<='9') && !(c>='A'&&c<='F')) return false;
            tail.remove_prefix(1);
        }return true;
    }
    bool track(){
        if(!word({"pending","locked","waiting","lost"}) || !literal("/")) return false;
        literal("-");
        return digits(4)&&literal(".")&&digits(3,3)&&literal("/")&&integer()&&literal(",")&&integer();
    }
    bool line(){
        return digits(12)&&literal(" | fg=")&&digits(10)&&literal("x")&&digits(10)&&
          literal(" | elev=")&&word({"-1","0","1"})&&literal("/")&&word({"-1","0","1"})&&
          literal(" | backend=")&&word({"auto","wgc","dxgi","gdi"})&&literal(" health=")&&
          word({"ok","denied","failed","elevated_fallback"})&&literal(" phase=")&&
          word({"none","affinity","geometry","elevation","wgc_start","wgc_frame","dxgi_start","dxgi_frame","gdi_frame","masked"})&&
          literal(" hr=0x")&&hex8()&&literal(" | roi=")&&integer()&&literal(",")&&integer()&&literal(",")&&
          digits(10)&&literal(",")&&digits(10)&&literal(" | mini=")&&track()&&literal(" | big=")&&track()&&
          literal(" | shown=")&&digits(10)&&literal(",")&&digits(10)&&literal(",")&&digits(10)&&literal(",")&&digits(10)&&
          literal(" | alt=")&&word({"0","1"})&&literal(" pin=")&&word({"0","1"})&&
          literal(" clicks=")&&digits(20)&&literal("/")&&digits(20)&&tail.empty();
    }
};
inline bool parse(std::string_view data){
    if(data.empty()||data.size()>byte_cap) return false;
    while(!data.empty()){
        auto n=data.find('\n');if(n==std::string_view::npos || n>768 || !Cursor{data.substr(0,n)}.line()) return false;
        data.remove_prefix(n+1);
    }return true;
}
#ifdef _WIN32
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h):value(h){}
    ~Handle(){if(value!=INVALID_HANDLE_VALUE) CloseHandle(value);}
    Handle(const Handle&)=delete;
};
inline bool access(const std::filesystem::path& p,const std::string& line,std::string* out) {
    const bool writing=out==nullptr;
    if(!p.is_absolute() || p.root_name().native().size()!=2 || p!=p.lexically_normal()) return false;
    // Refuse reparse points, network/device paths and ADS. Only the opened handle is
    // used for inspection, size checks, truncation and writes (never truncate by name).
    auto dir=p.root_path(); const auto rel=p.lexically_relative(dir);
    if(GetDriveTypeW(dir.c_str())!=DRIVE_FIXED && GetDriveTypeW(dir.c_str())!=DRIVE_REMOVABLE) return false;
    // Hold each actual directory without share-delete/write until the final
    // file has been checked. A renamed or swapped junction must not redirect
    // even the creation of an otherwise empty file outside the requested path.
    struct Dirs {
        std::vector<HANDLE> values; ~Dirs(){for(auto h:values)CloseHandle(h);}
    } dirs;
    const auto count=std::distance(rel.begin(),rel.end());
    if(count<=0 || count>128) return false;
    dirs.values.reserve(static_cast<std::size_t>(count));
    for(const auto& c:rel) {
        const auto& name=c.native();
        if(name.empty() || name.find_first_of(L":*?")!=std::wstring::npos || name.back()==L'.' || name.back()==L' ') return false;
        // Win32 device names remain devices even with a .log extension.
        std::wstring stem=name.substr(0,name.find(L'.'));
        for(auto& ch:stem) if(ch>=L'a' && ch<=L'z') ch-=32;
        if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL"||stem==L"CONIN$"||stem==L"CONOUT$"||
           ((stem.rfind(L"COM",0)==0 || stem.rfind(L"LPT",0)==0) && stem.size()==4 &&
           ((stem[3]>=L'0' && stem[3]<=L'9') || stem[3]==0xb9 || stem[3]==0xb2 || stem[3]==0xb3))) return false;
        dir/=c;
        if(dir!=p){
            auto h=CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(h==INVALID_HANDLE_VALUE) return false;
            dirs.values.push_back(h);
            BY_HANDLE_FILE_INFORMATION info{};
            if(!GetFileInformationByHandle(h,&info) || !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
               (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        }
        const DWORD attrs=GetFileAttributesW(dir.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES){if(dir!=p || GetLastError()!=ERROR_FILE_NOT_FOUND) return false;}
        else if(attrs & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
    SetLastError(ERROR_SUCCESS);
    Handle f(CreateFileW(p.c_str(),writing?GENERIC_READ|GENERIC_WRITE:GENERIC_READ,FILE_SHARE_READ,nullptr,writing?OPEN_ALWAYS:OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT|FILE_ATTRIBUTE_NORMAL,nullptr));
    const bool created=writing && GetLastError()!=ERROR_ALREADY_EXISTS;
    if(f.value==INVALID_HANDLE_VALUE || GetFileType(f.value)!=FILE_TYPE_DISK) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(f.value,&info) || info.nNumberOfLinks!=1 ||
       info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    std::wstring actual(32768,0);
    auto len=GetFinalPathNameByHandleW(f.value,actual.data(),static_cast<DWORD>(actual.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(!len || len>=actual.size()) return false;
    actual.resize(len);
    const std::wstring expected=L"\\\\?\\"+p.native();
    if(CompareStringOrdinal(actual.c_str(),-1,expected.c_str(),-1,TRUE)!=CSTR_EQUAL) return false;
    if(info.nFileSizeHigh || info.nFileSizeLow>byte_cap) return false; // never truncate unknown files
    if(!created){
        std::string old(info.nFileSizeLow,0); DWORD nread=0;
        if(old.empty() || !ReadFile(f.value,old.data(),info.nFileSizeLow,&nread,nullptr) ||
           nread!=info.nFileSizeLow || !parse(old)) return false;
        if(out){*out=std::move(old);return true;}
    }
    const bool rollover=info.nFileSizeLow>byte_cap-line.size();
    LARGE_INTEGER zero{}; if(!SetFilePointerEx(f.value,zero,nullptr,rollover?FILE_BEGIN:FILE_END)) return false;
    if(rollover && !SetEndOfFile(f.value)) return false;
    DWORD written=0;
    return WriteFile(f.value,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) && written==line.size();
}
#else
struct FD {int v;explicit FD(int fd):v(fd){}~FD(){if(v>=0) close(v);}FD(const FD&)=delete;};
inline bool access(const std::filesystem::path& p,const std::string& line,std::string* out) {
    const bool writing=out==nullptr;
    if(!p.is_absolute() || p!=p.lexically_normal() || p.filename().empty()) return false;
    FD d(open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    for(const auto& part:p.parent_path().relative_path()) {
        if(d.v<0) return false;
        int next=openat(d.v,part.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        close(d.v); d.v=next;
    }
    if(d.v<0) return false;
    const int flags=O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK;
    FD f(writing?openat(d.v,p.filename().c_str(),O_RDWR|O_CREAT|O_EXCL|flags,0600):-1);
    const bool created=f.v>=0;
    if(!created && (!writing || errno==EEXIST)) f.v=openat(d.v,p.filename().c_str(),(writing?O_RDWR:O_RDONLY)|flags);
    if(f.v<0 || flock(f.v,(writing?LOCK_EX:LOCK_SH)|LOCK_NB)!=0) return false;
    struct stat st{};
    if(fstat(f.v,&st)!=0 || !S_ISREG(st.st_mode) || st.st_nlink!=1) return false;
    if(st.st_size<0 || st.st_size>static_cast<off_t>(byte_cap)) return false;
    if(!created) {
        std::string old(static_cast<std::size_t>(st.st_size),0);
        if(old.empty() || read(f.v,old.data(),old.size())!=st.st_size || !parse(old)) return false;
        if(out){*out=std::move(old);return true;}
    }
    if(st.st_size>static_cast<off_t>(byte_cap-line.size()) && ftruncate(f.v,0)!=0) return false;
    if(lseek(f.v,0,SEEK_END)<0) return false;
    return write(f.v,line.data(),line.size())==static_cast<ssize_t>(line.size());
}
#endif
}
inline bool read_log(const std::filesystem::path& p,std::string& utf8) noexcept {
    utf8.clear();
    try{return detail::access(p,{},&utf8);}catch(...){utf8.clear();return false;}
}
class Logger {
    std::filesystem::path path_;
    std::string last_;
    std::uint64_t tick_{}; bool attempted_{};
public:
    void set_path(const std::filesystem::path& p) noexcept {
        try {path_=p;} catch(...) {path_.clear();}
        last_.clear(); attempted_=false;
    }
    bool record(std::uint64_t tick_ms,const Sample& s) noexcept {
        try {
            if(path_.empty() || !detail::valid(s)) return false;
            // Only discrete transitions bypass the 2 s throttle; coordinates, scores
            // and growing click counters do not turn this into a per-frame recorder.
            const auto key=std::string(s.backend)+"/"+std::string(s.health)+"/"+std::string(s.phase)+"/"+
                std::to_string(s.hr)+"/"+std::string(s.mini_status)+"/"+std::string(s.big_status)+"/"+
                std::to_string(s.elev_self)+"/"+std::to_string(s.elev_game)+"/"+(s.alt?"1":"0")+(s.pin?"1":"0");
            if(attempted_ && key==last_ && tick_ms>=tick_ && tick_ms-tick_<2000) return false;
            attempted_=true; tick_=tick_ms;last_=key; // throttle failed disk attempts too
            const auto now=std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            auto line=detail::format(now,s);
            return !line.empty() && line.size()<=768 && detail::access(path_,line,nullptr);
        } catch(...) { return false; }
    }
};
}
