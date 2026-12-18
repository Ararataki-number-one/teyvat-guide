#pragma once
#include "sha256.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif
namespace tg::auto_backup {
namespace fs=std::filesystem;
inline bool recognized(std::string_view s) noexcept {
    if(s.size()!=27 || !s.starts_with("backup_") || s[15]!='_' || !s.ends_with(".json")) return false;
    for(std::size_t i=7;i<22;++i) if(i!=15 && (s[i]<'0'||s[i]>'9')) return false;
    return true;
}
inline std::string filename(std::chrono::system_clock::time_point now) {
    auto t=std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#ifdef _WIN32
    if(gmtime_s(&utc,&t)!=0) return {};
#else
    if(!gmtime_r(&t,&utc)) return {};
#endif
    char buf[48]{};
    if(!std::strftime(buf,sizeof(buf),"backup_%Y%m%d_%H%M%S.json",&utc) || !recognized(buf)) return {};
    return buf;
}
inline bool reparse(const fs::path &p) {
#ifdef _WIN32
    const DWORD attr=GetFileAttributesW(p.c_str());
    return attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
#else
    return fs::is_symlink(fs::symlink_status(p));
#endif
}
inline bool real_directory(const fs::path &p) {
    if(p.empty() || !fs::is_directory(fs::symlink_status(p)) || reparse(p)) return false;
    auto parent=p.parent_path();
    for(;!parent.empty() && parent!=parent.root_path();parent=parent.parent_path())
        if(!fs::is_directory(fs::symlink_status(parent)) || reparse(parent)) return false;
    return true;
}
inline bool owned_regular(const fs::path &p) {
    return fs::is_regular_file(fs::symlink_status(p)) && !reparse(p) && fs::hard_link_count(p)==1;
}
inline std::string sha(const fs::path &p) {
    if(!owned_regular(p)) return {};
    auto n=fs::file_size(p);
    if(n==0 || n>32*1024*1024) return {};
    std::ifstream in(p,std::ios::binary);
    tg::detail::Sha256 h;
    std::array<unsigned char,8192> bytes{};
    while(n) {
        auto cap=std::min<std::uintmax_t>(n,bytes.size());
        if(!in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(cap))) return {};
        h.update({bytes.data(),std::size_t(cap)});
        n-=cap;
    }
    return in.peek()==std::char_traits<char>::eof()?h.finish():std::string{};
}
inline fs::path receipt(const fs::path &path) {
    fs::path out=path;out+= ".tg-auto";return out;
}
inline bool owned(const fs::path &path) {
    const auto token=receipt(path);
    if(!owned_regular(token) || fs::file_size(token)!=65) return false;
    std::ifstream in(token,std::ios::binary);
    std::string expected(65,0);
    if(!in.read(expected.data(),65) || expected.back()!='\n') return false;
    expected.pop_back();
    return expected==sha(path);
}
inline bool publish(const fs::path &from,const fs::path &to) {
#ifdef _WIN32
    // Atomic same-volume rename with no overwrite; unlike vault export this
    // helper must never replace a named user export that happens to collide.
    return MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
#else
    std::error_code ec;
    fs::create_hard_link(from,to,ec);
    if(ec) return false;
    return fs::remove(from,ec) && !ec;
#endif
}
inline std::vector<fs::path> owned_backups(const fs::path &dir) {
    std::vector<fs::path> out;
    if(!real_directory(dir)) return out;
    for(const auto &item:fs::directory_iterator(dir)) {
        const auto raw=item.path().filename().u8string();
        const std::string_view name(reinterpret_cast<const char*>(raw.data()),raw.size());
        if(recognized(name) && owned(item.path())) out.push_back(item.path());
    }
    std::sort(out.begin(),out.end());
    return out;
}
inline void prune(const fs::path &directory) {
    auto own=owned_backups(directory);
    for(std::size_t i=0;i+5<own.size();++i) {
        const auto &p=own[i];
        if(!real_directory(directory) || !owned(p)) continue;
        std::error_code ec;
        if(fs::remove(p,ec) && !ec) fs::remove(receipt(p),ec);
    }
}
class Rolling {
    fs::path directory_;
    bool honor_disk_{};
    std::chrono::steady_clock::time_point last_attempt_{},last_success_{};
public:
    void enable(const fs::path &db,bool honor_disk=false) {
        directory_=fs::absolute(db).parent_path()/"backups";honor_disk_=honor_disk;
    }
    // The supplied exporter uses the ordinary SHA-256-verified vault format;
    // the separate small receipt is only for ownership-aware rotation.
    template<typename Save,typename Write>
    bool after_mutation(Save save,Write write,
                        std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now(),
                        std::chrono::system_clock::time_point utc=std::chrono::system_clock::now()) noexcept {
        using namespace std::chrono_literals;
        const auto zero=std::chrono::steady_clock::time_point{};
        if(directory_.empty() || (last_success_!=zero && now-last_success_<10min) ||
           (last_attempt_!=zero && now-last_attempt_<10s)) return false;
        last_attempt_=now;
        try {
            if(!real_directory(directory_.parent_path())) return false;
            fs::create_directory(directory_);
            if(!real_directory(directory_)) return false;
            if(honor_disk_) {
                const auto prev=owned_backups(directory_);
                if(!prev.empty()) {
                    const auto age=fs::file_time_type::clock::now()-fs::last_write_time(prev.back());
                    if(age>=decltype(age)::zero() && age<10min) return false;
                }
            }
            const auto name=filename(utc);
            if(name.empty()) return false;
            const auto dest=directory_/name, tag=receipt(dest);
            if(fs::exists(fs::symlink_status(dest)) || fs::exists(fs::symlink_status(tag))) return false;
            const auto staged=directory_/(".making_"+std::to_string(now.time_since_epoch().count()));
            if(!fs::create_directory(staged)) return false;
            const auto payload=staged/"progress.json", provenance=staged/"receipt";
            struct Cleanup {
                fs::path stage,payload,receipt;
                ~Cleanup() {
                    if(!real_directory_fail_safe()) return;
                    std::error_code ec;fs::remove(payload,ec);fs::remove(receipt,ec);fs::remove(stage,ec);
                }
                bool real_directory_fail_safe() noexcept {try {return real_directory(stage);} catch(...) {return false;}}
            } cleanup{staged,payload,provenance};
            save(payload);
            const auto digest=sha(payload);
            if(digest.empty()) return false;
            write(provenance,digest+"\n");
            if(!real_directory(staged) || !publish(payload,dest)) return false;
            last_success_=now;
            // If interrupted before the receipt, never treat the orphan as
            // owned; an existing external same-name file is never overwritten.
            if(publish(provenance,tag)) prune(directory_);
            return true;
        } catch(...) {return false;} // progress has already committed
    }
};
}
