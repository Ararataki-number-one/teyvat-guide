#pragma once
#include <filesystem>
#include <memory>
#include <vector>
#include <map>
#include <optional>
#include <cstdint>
#include <string_view>
#include <string>
#include <unordered_map>
namespace tg {
// System SQLite WAL when available; atomic per-route JSON otherwise.
void atomic_write(const std::filesystem::path&,const std::string&);
struct Resume {
    int part{};
    std::string route,item;
};
// Official IDs are positive exact JSON integers; timestamps are UTC epoch milliseconds.
using PinId=std::int64_t;
inline constexpr PinId max_pin_id=9007199254740991LL;
struct PinEntry {int state{};std::int64_t updated_at{};bool operator==(const PinEntry&) const=default;};
using PinRows=std::map<PinId,PinEntry>;
PinId parse_pin_id(std::string_view) noexcept;
class Progress {
public:
    enum class Access { update, read_only };
    Progress(const std::filesystem::path& database,std::string route_key,bool prefer_sqlite=true,
             Access access=Access::update);
    ~Progress();
    Progress(const Progress&)=delete;
    Progress& operator=(const Progress&)=delete;
    int state(const std::string& id) const;
    void set(const std::string& id,int value,bool guard_snapshot=false);
    // Replace one whole part atomically. 0 restores every item to pending.
    void replace(const std::vector<std::string> &ids,int value);
    Resume cursor(const std::string &scope) const;
    void remember(const std::string &scope,int part,const std::string &item);
    using States=std::unordered_map<std::string,int>;
    struct Edit {
        Progress *to{};
        States additions;    // insert-only; a concurrent change aborts the whole batch
        std::string scope,identity; // register a NEW route version in this transaction
    };
    // All pages of one import use the very same transaction/file replacement.
    struct PinMerge {std::string map;PinRows before, additions;};
    static void commit(std::vector<Edit> edits,const PinMerge *pins=nullptr);
    PinRows pins(const std::string &map) const;
    void clear_map_pins(const std::string &map,const PinRows &expected);
    struct Snapshot {std::vector<States> routes;PinRows pins;};
    static Snapshot snapshot(const std::vector<Progress*> &pages,const std::string &map);
    // Compare the complete row (including its generation), then toggle within
    // the same lock/transaction. An absent row denotes untouched/pending.
    PinEntry flip_pin(const std::string &map,PinId,std::optional<PinEntry> expected);
    const std::string &key() const {return key_;}
    const std::filesystem::path &database() const {return database_;}
    bool sqlite() const {return bool(db_);}
    bool known() const;
    std::string predecessor(const std::string &scope) const;
    const char* backend() const noexcept;
private:
    struct Db;
    std::unique_ptr<Db> db_;
    bool read_only_{},empty_snapshot_{};
    std::filesystem::path file_,database_;
    std::string key_;
    std::unordered_map<std::string,int> values_;
    void save(const States &before) const;
};
}
