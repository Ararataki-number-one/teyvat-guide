#include "progress.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <bit>
#include <charconv>
#include <unordered_set>
#include <string_view>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <cerrno>
#include <dlfcn.h>
#include <unistd.h>
#endif
namespace tg {
namespace {
using json=nlohmann::json;
void demand(bool condition,const char* s){if(!condition) throw std::runtime_error(s);}
bool id_ok(const std::string& id) {
   return !id.empty() && id.size()<=64 && std::all_of(id.begin(),id.end(),[](unsigned char c){
       return (c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z')||c=='_'||c=='-';});
}
void atomic_save(const std::filesystem::path &file,const std::string &data) {
    namespace fs=std::filesystem;
    if(file.has_parent_path()) fs::create_directories(file.parent_path());
    auto temp=file;
    temp+=".tmp."+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    // Exclusive creation: never truncate an unrelated file or follow a
    // pre-existing symlink. Flush the same handle used to write the data.
#ifdef _WIN32
    auto handle=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    demand(handle!=INVALID_HANDLE_VALUE,"cannot create exclusive progress temp file");
    DWORD wrote{};
    bool good=data.size()<=MAXDWORD && WriteFile(handle,data.data(),DWORD(data.size()),&wrote,nullptr)
              && wrote==data.size() && FlushFileBuffers(handle);
    good=CloseHandle(handle) && good;
    if(!good || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());throw std::runtime_error("atomic progress save failed");
    }
#else
    int fd=open(temp.c_str(),O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
    demand(fd>=0,"cannot create exclusive progress temp file");
    std::size_t pos=0;
    while(pos<data.size()) {
        auto n=write(fd,data.data()+pos,data.size()-pos);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) break;
        pos+=std::size_t(n);
    }
    bool good=pos==data.size() && fsync(fd)==0;
    good=close(fd)==0 && good;
    if(!good || rename(temp.c_str(),file.c_str())!=0) {
        unlink(temp.c_str());throw std::runtime_error("atomic progress save failed");
    }
    const auto dir=file.has_parent_path()?file.parent_path():fs::path(".");
    const int dfd=open(dir.c_str(),O_RDONLY|O_CLOEXEC|O_DIRECTORY);
    if(dfd>=0) {const auto synced=fsync(dfd);(void)synced;close(dfd);}
#endif
}
class SharedWriteLock {
#ifdef _WIN32
    HANDLE h{};
#else
    int fd{};
#endif
public:
    // Serialize read-modify-replace across companion processes in JSON mode.
    explicit SharedWriteLock(std::filesystem::path path) {
        path+=".vault3.lock";
#ifdef _WIN32
        h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        demand(h!=INVALID_HANDLE_VALUE,"progress busy; retry in a moment");
#else
        fd=open(path.c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        demand(fd>=0,"cannot open progress lock");
        if(flock(fd,LOCK_EX|LOCK_NB)!=0) {
            close(fd);throw std::runtime_error("progress busy; retry in a moment");
        }
#endif
    }
    SharedWriteLock(const SharedWriteLock&)=delete;
    ~SharedWriteLock() {
#ifdef _WIN32
        CloseHandle(h);
#else
        close(fd);
#endif
    }
};
}

PinId parse_pin_id(std::string_view text) noexcept {
    if(text.empty() || text.front()<'1' || text.front()>'9') return 0;
    PinId n{};
    auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),n);
    return ec==std::errc{} && end==text.data()+text.size() && n<=max_pin_id?n:0;
}
void atomic_write(const std::filesystem::path &p,const std::string &data) {atomic_save(p,data);}
namespace {
std::filesystem::path shared_json(std::filesystem::path path) {
    path+=".vault3.json";return path;
}
// The JSON backend has ONE copy-on-replace unit for statuses, profiles
// and version receipts. R2 per-route files remain readable and untouched.
json read_shared(const std::filesystem::path &base) {
    auto path=shared_json(base);
    if(!std::filesystem::exists(path))
        return {{"states",json::object()},{"versions",json::object()},{"latest",json::object()},{"format_version",3}};
    demand(std::filesystem::is_regular_file(std::filesystem::symlink_status(path)) &&
           std::filesystem::file_size(path)<=64*1024*1024,"invalid or oversized local vault");
    std::ifstream in(path,std::ios::binary);
    auto data=json::parse(in,[](int depth,json::parse_event_t,json&){
        demand(depth<12,"vault depth limit");return true;
    });
    demand(data.at("format_version")==3 && data.at("states").is_object() &&
           data.at("versions").is_object() && data.at("latest").is_object(),"invalid local vault");
    return data;
}
void save_shared(const std::filesystem::path &base,const json &data) {
    auto payload=data.dump()+"\n";
    demand(payload.size()<=64*1024*1024,"local JSON vault size limit");
    atomic_save(shared_json(base),payload);
}
Progress::States parse_states(const json &states) {
    demand(states.is_object() && states.size()<=4096,"progress entry limit");
    Progress::States out;
    for(auto &[id,n]:states.items()) {
        demand(id_ok(id) && n.is_number_integer() && (n==1 || n==2),"invalid progress entry");
        out.emplace(id,n.get<int>());
    }
    return out;
}
}
namespace {
void check_map(const std::string &s) {
    demand(s.size()==64 && s.find_first_not_of("0123456789abcdef")==s.npos,"invalid official atlas hash");
}
void check_pin(PinId id,PinEntry row) {
    demand(id>0 && id<=max_pin_id && (row.state==0 || row.state==1) &&
           row.updated_at>=0 && row.updated_at<max_pin_id,"invalid official progress entry");
}
PinRows shared_pins(const json &all,const std::string &map) {
    PinRows out;
    if(!all.contains("official_progress")) return out;
    const auto &groups=all.at("official_progress");
    demand(groups.is_object(),"invalid official progress");
    if(!groups.contains(map)) return out;
    const auto &rows=groups.at(map);
    demand(rows.is_object() && rows.size()<=65536,"invalid official progress records");
    for(const auto &[key,p]:rows.items()) {
        demand(p.is_array() && p.size()==2 && p[0].is_number_integer() && (p[0]==0 || p[0]==1) &&
               p[1].is_number_integer() && p[1]>=0 && p[1]<max_pin_id,"invalid official progress record");
        auto id=parse_pin_id(key);
        PinEntry row{p[0].get<int>(),p[1].get<std::int64_t>()};
        check_pin(id,row);out.emplace(id,row);
    }
    return out;
}
void shared_pin_write(json &all,const std::string &map,PinId id,PinEntry row) {
    all["official_progress"][map][std::to_string(id)]={row.state,row.updated_at};
}
}
struct Progress::Db {
    struct Connection;
    struct Statement;
    using Destructor=void(*)(void*);
#ifdef _WIN32
    HMODULE module{};
#else
    void* module{};
#endif
    Connection* conn{};
    int (*open)(const char*,Connection**,int,const char*){};
    int (*close)(Connection*){};
    int (*busy)(Connection*,int){};
    const char* (*error)(Connection*){};
    int (*prepare)(Connection*,const char*,int,Statement**,const char**){};
    int (*step)(Statement*){};
    int (*finish)(Statement*){};
    int (*bind_text)(Statement*,int,const char*,int,Destructor){};
    int (*bind_int)(Statement*,int,int){};
    const unsigned char* (*read_text)(Statement*,int){};
    int (*read_int)(Statement*,int){};
    int (*bind_i64)(Statement*,int,long long){};
    long long (*read_i64)(Statement*,int){};

    ~Db() {
        if(conn && close) close(conn);
#ifdef _WIN32
        if(module) FreeLibrary(module);
#else
        if(module) dlclose(module);
#endif
    }
    template<class T> bool symbol(T& target,const char* name) {
#ifdef _WIN32
        auto p=GetProcAddress(module,name);
#else
        auto p=dlsym(module,name);
#endif
        if(!p) return false;
        target=std::bit_cast<T>(p);
        return true;
    }
    bool load() {
#ifdef _WIN32
        module=LoadLibraryExW(L"winsqlite3.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
        module=dlopen("libsqlite3.so.0",RTLD_NOW | RTLD_LOCAL);
#endif
        return module && symbol(open,"sqlite3_open_v2") && symbol(close,"sqlite3_close_v2") &&
            symbol(busy,"sqlite3_busy_timeout") && symbol(error,"sqlite3_errmsg") &&
            symbol(prepare,"sqlite3_prepare_v2") && symbol(step,"sqlite3_step") &&
            symbol(finish,"sqlite3_finalize") && symbol(bind_text,"sqlite3_bind_text") &&
            symbol(bind_int,"sqlite3_bind_int") && symbol(read_text,"sqlite3_column_text") &&
            symbol(read_int,"sqlite3_column_int") && symbol(bind_i64,"sqlite3_bind_int64") &&
            symbol(read_i64,"sqlite3_column_int64");
    }
    void ok(int rc,int expected=0) {
        if(rc!=expected)
            throw std::runtime_error("SQLite progress: "+std::string(conn?error(conn):"could not allocate connection"));
    }
    struct Query {
        Db& owner; Statement* value{};
        Query(Db& d,const char* sql): owner(d){owner.ok(owner.prepare(owner.conn,sql,-1,&value,nullptr));}
        ~Query(){if(value)owner.finish(value);}
        void bind(int at,const std::string& s){owner.ok(owner.bind_text(value,at,s.c_str(),int(s.size()),nullptr));}
        void bind(int at,int n){owner.ok(owner.bind_int(value,at,n));}
        void bind64(int at,std::int64_t n){owner.ok(owner.bind_i64(value,at,n));}
        void done(){owner.ok(owner.step(value),101);}
    };
    void connect(const std::filesystem::path& path,bool read_only) {
        const auto str=path.u8string();
        ok(open(reinterpret_cast<const char*>(str.c_str()),&conn,read_only?0x10001:0x10006,nullptr)); // RO or RW/CREATE, FULLMUTEX
        ok(busy(conn,2500));
        if(read_only) return; // no WAL-mode change, DDL or version receipt
        {
            Query q(*this,"PRAGMA journal_mode=WAL");
            ok(step(q.value),100);
            auto m=read_text(q.value,0);
            if(!m || std::string_view(reinterpret_cast<const char*>(m))!="wal")
                throw std::runtime_error("SQLite progress database does not support WAL on this filesystem");
        }
        Query schema(*this,"CREATE TABLE IF NOT EXISTS progress_v1 (route TEXT NOT NULL, id TEXT NOT NULL, status INTEGER NOT NULL CHECK(status IN (1,2)), PRIMARY KEY(route,id)) WITHOUT ROWID");
        schema.done();
        Query official(*this,"CREATE TABLE IF NOT EXISTS official_progress_v1 (map_sha256 TEXT NOT NULL,"
            "pin_id INTEGER NOT NULL, state INTEGER NOT NULL CHECK(state IN (0,1)), updated_at INTEGER NOT NULL,"
            "PRIMARY KEY(map_sha256,pin_id)) WITHOUT ROWID");
        official.done();
        Query cursor(*this,"CREATE TABLE IF NOT EXISTS series_focus_v2 (scope TEXT PRIMARY KEY,"
            "part INTEGER NOT NULL, route TEXT NOT NULL, item TEXT NOT NULL) WITHOUT ROWID");
        cursor.done();
        Query receipt(*this,"CREATE TABLE IF NOT EXISTS route_versions_v3 (route TEXT NOT NULL UNIQUE,"
            "scope TEXT NOT NULL, identity TEXT NOT NULL)");
        receipt.done();
        Query index(*this,"CREATE INDEX IF NOT EXISTS v3_scope ON route_versions_v3(scope)");
        index.done();
    }
    void read(const std::string& route,std::unordered_map<std::string,int>& table) {
        Query q(*this,"SELECT id, status FROM progress_v1 WHERE route=?1 LIMIT 4097");
        q.bind(1,route);
        int rc=0;
        while((rc=step(q.value))==100) {
            auto v=read_text(q.value,0);
            demand(v!=nullptr,"invalid SQLite progress ID");
            std::string id(reinterpret_cast<const char*>(v));
            auto n=read_int(q.value,1);
            demand(id_ok(id) && n>=1 && n<=2 && table.size()<4096,"SQLite progress schema mismatch");
            table.emplace(std::move(id),n);
        }
        ok(rc,101);
    }
    PinRows pins(const std::string &map) {
        PinRows out;
        // Pre-R10 databases must remain readable in true query-only mode.
        Query exists(*this,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='official_progress_v1'");
        auto rc=step(exists.value);if(rc==101) return out;ok(rc,100);
        Query q(*this,"SELECT pin_id,state,updated_at FROM official_progress_v1 WHERE map_sha256=?1 LIMIT 65537");
        q.bind(1,map);
        while((rc=step(q.value))==100) {
            auto id=read_i64(q.value,0);
            auto state=read_i64(q.value,1);
            demand((state==0 || state==1) && out.size()<65536,"invalid official progress");
            PinEntry row{int(state),read_i64(q.value,2)};check_pin(id,row);
            out.emplace(id,row);
        }
        ok(rc,101);return out;
    }
    void pin_write(const std::string &map,PinId id,PinEntry row) {
        Query q(*this,"INSERT INTO official_progress_v1(map_sha256,pin_id,state,updated_at) VALUES(?1,?2,?3,?4) "
                "ON CONFLICT(map_sha256,pin_id) DO UPDATE SET state=excluded.state,updated_at=excluded.updated_at");
        q.bind(1,map);q.bind64(2,id);q.bind(3,row.state);q.bind64(4,row.updated_at);q.done();
    }
    void write(const std::string& route,const std::string& id,int value) {
        Query q(*this,value==0 ? "DELETE FROM progress_v1 WHERE route=?1 AND id=?2" :
                "INSERT INTO progress_v1(route,id,status) VALUES(?1,?2,?3) ON CONFLICT(route,id) DO UPDATE SET status=excluded.status");
        q.bind(1,route);q.bind(2,id);
        if(value!=0) q.bind(3,value);
        q.done();
    }
};

Progress::Progress(const std::filesystem::path& database,std::string route_key,bool prefer_sqlite,Access access)
    :read_only_(access==Access::read_only) {
    demand(route_key.size()==64 && std::all_of(route_key.begin(),route_key.end(),[](unsigned char c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');}),"invalid progress route key");
    key_=std::move(route_key);database_=database;
    if(!read_only_ && database.has_parent_path()) std::filesystem::create_directories(database.parent_path());
    auto sqlite=std::make_unique<Db>();
    if(prefer_sqlite && sqlite->load()) {
        if(read_only_ && !std::filesystem::exists(database)) {empty_snapshot_=true;return;}
        sqlite->connect(database,read_only_);
        sqlite->read(key_,values_);
        db_=std::move(sqlite);
        return;
    }
    auto shared=read_shared(database);
    if(shared["states"].contains(key_)) {
        values_=parse_states(shared["states"].at(key_));
        return;
    }
    file_=database;
    file_+="."+key_+".json";
    if(!std::filesystem::exists(file_)) return;
    demand(std::filesystem::is_regular_file(file_) && std::filesystem::file_size(file_)<=1024*1024,
           "progress file not regular or too large");
    std::ifstream f(file_,std::ios::binary);
    demand(bool(f),"cannot read progress");
    auto limit=[](int d,json::parse_event_t,json&){demand(d<8,"progress JSON too deep");return true;};
    auto o=json::parse(f,limit);
    demand(o.at("format_version")==1 && o.at("states").is_object(),"unsupported progress format");
    demand(o.at("states").size()<=4096,"progress entry limit");
    for(const auto& [id,s]:o.at("states").items()) {
        demand(id_ok(id) && s.is_number_integer() && (s==1 || s==2),"invalid progress entry");
        values_[id]=s.get<int>();
    }
}
Progress::~Progress()=default;
const char* Progress::backend() const noexcept { return db_?"sqlite-wal":"atomic-json"; }
int Progress::state(const std::string& id) const {
    const auto t=values_.find(id);return t==values_.end()?0:t->second;
}
void Progress::set(const std::string& id,int value,bool guard_snapshot) {
    demand(!read_only_,"read-only progress");
    demand(id_ok(id) && value>=0 && value<=2,"invalid progress operation");
    const int was=state(id);
    if(was==value) return;
    demand(was!=0 || value==0 || values_.size()<4096,"progress entry limit");
    States before;
    if(!db_ || guard_snapshot) before=values_;
    if(value==0) values_.erase(id);else values_[id]=value;
    try {
        if(!db_) save(before);
        else if(!guard_snapshot) db_->write(key_,id,value);
        else {
            Db::Query(*db_,"BEGIN IMMEDIATE").done();
            try {
                States disk;
                db_->read(key_,disk);
                demand(disk==before,"progress changed; reopen before item edit");
                db_->write(key_,id,value);
                Db::Query(*db_,"COMMIT").done();
            } catch(...) {
                try {Db::Query(*db_,"ROLLBACK").done();} catch(...) {}
                throw;
            }
        }
    } catch (...) {
        if(was==0) values_.erase(id);else values_[id]=was;
        throw;
    }
}
void Progress::replace(const std::vector<std::string> &ids,int value) {
    demand(!read_only_,"read-only progress");
    demand((value==0 || value==1) && ids.size()<=4096,"invalid bulk progress operation");
    std::unordered_map<std::string,int> after;
    for(auto &id:ids) {
        demand(id_ok(id),"invalid bulk progress ID");
        demand(after.emplace(id,value).second,"duplicate bulk progress ID");
    }
    for(const auto &[id,state]:values_)
        demand(after.contains(id),"progress contains an unrelated item; reopen before bulk edit");
    if(!value) after.clear();
    if(db_) {
        auto &conn=*db_;
        Db::Query(conn,"BEGIN IMMEDIATE").done();
        try {
            States disk;
            conn.read(key_,disk);
            demand(disk==values_,"progress changed; reopen before bulk edit");
            Db::Query clear(conn,"DELETE FROM progress_v1 WHERE route=?1");
            clear.bind(1,key_);clear.done();
            for(auto &[id,v]:after) conn.write(key_,id,v);
            Db::Query(conn,"COMMIT").done();
        } catch(...) {
            try { Db::Query(conn,"ROLLBACK").done(); } catch(...) {}
            throw;
        }
        values_.swap(after);
    } else {
        values_.swap(after);
        try {save(after);} catch(...) {values_.swap(after);throw;}
    }
}
Resume Progress::cursor(const std::string &scope) const {
    demand(id_ok(scope),"invalid progress cursor scope");
    Resume out;
    if(empty_snapshot_) return {};
    if(db_) {
        if(read_only_) {
            Db::Query exists(*db_,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='series_focus_v2'");
            auto rc=db_->step(exists.value);
            if(rc==101) return {};
            db_->ok(rc,100);
        }
        Db::Query q(*db_,"SELECT part,route,item FROM series_focus_v2 WHERE scope=?1");
        q.bind(1,scope);
        auto rc=db_->step(q.value);
        if(rc==101) return {};
        db_->ok(rc,100);
        auto route=db_->read_text(q.value,1), item=db_->read_text(q.value,2);
        demand(route && item,"invalid stored progress cursor");
        out={db_->read_int(q.value,0),reinterpret_cast<const char *>(route),
            reinterpret_cast<const char *>(item)};
    } else {
        auto name=database_;name+=".cursor."+scope+".json";
        if(!std::filesystem::exists(name)) return {};
        demand(std::filesystem::is_regular_file(name) && std::filesystem::file_size(name)<=1024,
               "invalid progress cursor file");
        std::ifstream file(name,std::ios::binary);
        auto data=json::parse(file);
        out={data.at("part").get<int>(),data.at("route").get<std::string>(),
             data.at("item").get<std::string>()};
    }
    demand(out.part>0 && out.route.size()==64 && id_ok(out.route) &&
           (out.item.empty() || id_ok(out.item)),"invalid progress cursor");
    return out;
}
void Progress::remember(const std::string &scope,int part,const std::string &item) {
    demand(!read_only_,"read-only progress");
    demand(id_ok(scope) && part>0 && (item.empty() || id_ok(item)),"invalid progress cursor");
    if(db_) {
        Db::Query q(*db_,"INSERT OR REPLACE INTO series_focus_v2(scope,part,route,item) "
                         "VALUES(?1,?2,?3,?4)");
        q.bind(1,scope);q.bind(2,part);q.bind(3,key_);q.bind(4,item);q.done();
    } else {
        auto name=database_;name+=".cursor."+scope+".json";
        atomic_save(name,json{{"part",part},{"route",key_},{"item",item}}.dump());
    }
}
void Progress::save(const States &before) const {
    SharedWriteLock lock(database_);
    auto all=read_shared(database_);
    if(all["states"].contains(key_))
        demand(parse_states(all["states"].at(key_))==before,"progress changed; reopen first");
    all["states"][key_]=values_;
    save_shared(database_,all);
}
bool Progress::known() const {
    if(!db_) return read_shared(database_)["versions"].contains(key_);
    Db::Query q(*db_,"SELECT 1 FROM route_versions_v3 WHERE route=?1");
    q.bind(1,key_);
    auto rc=db_->step(q.value);
    if(rc==101) return false;
    db_->ok(rc,100);return true;
}
std::string Progress::predecessor(const std::string &scope) const {
    if(!db_) {
        auto data=read_shared(database_);
        if(!data["latest"].contains(scope)) return {};
        return data.at("versions").at(data["latest"].at(scope).get<std::string>()).get<std::string>();
    }
    Db::Query q(*db_,"SELECT identity FROM route_versions_v3 WHERE scope=?1 ORDER BY rowid DESC LIMIT 1");
    q.bind(1,scope);
    auto rc=db_->step(q.value);
    if(rc==101) return {};
    db_->ok(rc,100);
    auto s=db_->read_text(q.value,0);demand(s!=nullptr,"bad route identity");
    return reinterpret_cast<const char *>(s);
}
PinRows Progress::pins(const std::string &map) const {
    check_map(map);
    if(empty_snapshot_) return {};
    return db_?db_->pins(map):shared_pins(read_shared(database_),map);
}
Progress::Snapshot Progress::snapshot(const std::vector<Progress*> &pages,const std::string &map) {
    if(!map.empty()) check_map(map);
    auto i=std::find_if(pages.begin(),pages.end(),[](auto p){return p!=nullptr;});
    demand(i!=pages.end(),"no verified progress to snapshot");auto first=*i;
    for(auto p:pages) demand(!p || (p->database_==first->database_ && p->sqlite()==first->sqlite()),
                              "cannot snapshot unrelated databases");
    Snapshot out;out.routes.resize(pages.size());
    if(first->empty_snapshot_) return out;
    if(first->db_) {
        auto &conn=*first->db_;
        Db::Query(conn,"BEGIN").done();
        try {
            for(std::size_t n=0;n<pages.size();++n) if(pages[n]) conn.read(pages[n]->key_,out.routes[n]);
            if(!map.empty()) out.pins=conn.pins(map);
            Db::Query(conn,"COMMIT").done();
        } catch(...) {try {Db::Query(conn,"ROLLBACK").done();} catch(...) {} throw;}
    } else {
        // One atomic replacement unit; older per-route files are immutable
        // once migrated, so fallback values are safe for unrepresented keys.
        auto data=read_shared(first->database_);
        auto &states=data.at("states");
        for(std::size_t n=0;n<pages.size();++n) if(auto p=pages[n])
            out.routes[n]=states.contains(p->key_)?parse_states(states.at(p->key_)):p->values_;
        if(!map.empty()) out.pins=shared_pins(data,map);
    }
    return out;
}
PinEntry Progress::flip_pin(const std::string &map,PinId id,std::optional<PinEntry> expected) {
    demand(!read_only_,"read-only progress");check_map(map);check_pin(id,expected.value_or(PinEntry{}));
    auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    PinEntry next{1-expected.value_or(PinEntry{}).state,
                  std::max<std::int64_t>(now,expected.value_or(PinEntry{}).updated_at+1)};
    check_pin(id,next);
    auto check=[&](const PinRows &rows){
        auto it=rows.find(id);
        demand((it==rows.end() && !expected && rows.size()<65536) ||
               (it!=rows.end() && expected && it->second==*expected),
               "official pin changed; reopen before editing");
    };
    if(db_) {
        Db::Query(*db_,"BEGIN IMMEDIATE").done();
        try {
            check(db_->pins(map));db_->pin_write(map,id,next);
            Db::Query(*db_,"COMMIT").done();
        } catch(...) {try {Db::Query(*db_,"ROLLBACK").done();} catch(...) {} throw;}
    } else {
        SharedWriteLock lock(database_);
        auto all=read_shared(database_);
        check(shared_pins(all,map));shared_pin_write(all,map,id,next);save_shared(database_,all);
    }
    return next;
}
// Remove this atlas only, including explicit pending tombstones. Compare under
// the same write transaction as deletion; do not move any route cursor/receipt.
void Progress::clear_map_pins(const std::string &map,const PinRows &expected) {
    demand(!read_only_,"read-only progress");check_map(map);
    if(db_) {
        Db::Query(*db_,"BEGIN IMMEDIATE").done();
        try {
            demand(db_->pins(map)==expected,"official progress changed; refresh and confirm again");
            Db::Query erase(*db_,"DELETE FROM official_progress_v1 WHERE map_sha256=?1");
            erase.bind(1,map);erase.done();Db::Query(*db_,"COMMIT").done();
        } catch(...) {try {Db::Query(*db_,"ROLLBACK").done();} catch(...) {} throw;}
    } else {
        SharedWriteLock lock(database_);
        auto data=read_shared(database_);
        demand(shared_pins(data,map)==expected,"official progress changed; refresh and confirm again");
        if(data.contains("official_progress") && data["official_progress"].erase(map))
            save_shared(database_,data);
    }
}
void Progress::commit(std::vector<Edit> edits,const PinMerge *pins) {
    if(edits.empty()) return;
    auto first=edits.front().to;
    demand(first!=nullptr,"missing progress page");
    std::unordered_set<std::string> seen;
    std::vector<States> staged;
    for(auto &e:edits) {
        auto t=e.to;
        demand(t && !t->read_only_ && t->database_==first->database_ && t->sqlite()==first->sqlite() &&
               seen.insert(t->key_).second,"invalid/duplicate progress batch target");
        demand(e.scope.empty()==e.identity.empty() && e.identity.size()<=2*1024*1024,
               "invalid route identity");
        auto &next=staged.emplace_back(t->values_);
        for(auto &[id,v]:e.additions)
            demand(id_ok(id) && (v==1 || v==2) && next.emplace(id,v).second,"non-additive import");
        demand(next.size()<=4096,"too many progress records");
    }
    if(pins) {
        check_map(pins->map);
        demand(pins->before.size()+pins->additions.size()<=65536,"official progress limit");
        for(auto &[id,row]:pins->additions) {
            check_pin(id,row);demand(!pins->before.contains(id),"non-additive official merge");
        }
    }
    if(first->db_) {
        auto &conn=*first->db_;
        Db::Query(conn,"BEGIN IMMEDIATE").done();
        try {
            if(pins) {
                demand(conn.pins(pins->map)==pins->before,"official progress changed; reopen before importing");
                for(auto &[id,row]:pins->additions) conn.pin_write(pins->map,id,row);
            }
            for(auto &e:edits) {
                auto &t=*e.to;
                States disk;
                conn.read(t.key_,disk);
                demand(t.values_==disk,"progress changed; reopen before importing");
                for(auto &[id,v]:e.additions) conn.write(t.key_,id,v);
                if(!e.identity.empty()) {
                    Db::Query q(conn,"INSERT INTO route_versions_v3(route,scope,identity) VALUES(?1,?2,?3)");
                    q.bind(1,t.key_);q.bind(2,e.scope);q.bind(3,e.identity);q.done();
                }
            }
            Db::Query(conn,"COMMIT").done();
        } catch(...) {
            try {Db::Query(conn,"ROLLBACK").done();} catch(...) {}
            throw;
        }
    } else {
        SharedWriteLock lock(first->database_);
        auto data=read_shared(first->database_);
        if(pins) {
            demand(shared_pins(data,pins->map)==pins->before,"official progress changed; reopen before importing");
            for(auto &[id,row]:pins->additions) shared_pin_write(data,pins->map,id,row);
        }
        for(std::size_t i=0;i<edits.size();++i) {
            auto &e=edits[i];
            auto &t=*e.to;
            if(data["states"].contains(t.key_))
                demand(parse_states(data["states"].at(t.key_))==t.values_,"progress changed; reopen first");
            data["states"][t.key_]=staged[i];
            if(!e.identity.empty()) {
                demand(!data["versions"].contains(t.key_),"route version changed during import");
                data["versions"][t.key_]=e.identity;data["latest"][e.scope]=t.key_;
            }
        }
        save_shared(first->database_,data);
    }
    for(std::size_t i=0;i<edits.size();++i) edits[i].to->values_.swap(staged[i]);
}
} // namespace tg
