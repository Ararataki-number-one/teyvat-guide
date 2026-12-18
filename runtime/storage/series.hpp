#pragma once
#include "route.hpp"
#include <memory>

namespace tg {
struct SeriesPart {
    int number{};
    std::string title,role{"main"},cid,file,reason,progress_key;
    std::unique_ptr<Route> route;
    bool verified{};
    bool available() const {return route && verified && reason.empty();}
    bool metadata_only() const {return file.empty();}
};
struct Series {
    std::string bvid,title,map,map_sha256,verified_map_sha256;
    std::filesystem::path folder;
    std::vector<SeriesPart> parts;
    int requested{-1}; // Explicit .groute wins over the persisted series cursor.
    bool explicit_manifest{};
    std::string auto_scope; // nonempty only after full native catalog verification
    double default_scale{}; // optional initial diameter calibration, not a runtime lock
    bool auto_mark_allowed{true},review_opt_in{};
    // V3 ships with a single checked anchor, not a human review. Merely
    // parsing its declaration never grants automatic marking.
    bool anchor_opt_in_requested{},auto_mark_requires_opt_in{};
    int first_route() const;
    int find(int number) const;
    // Validate every coordinate and bind this series to one actual map file.
    // Do not use the hashes in a manifest as proof of a live coordinate space.
    std::string verify(const std::filesystem::path &path,const gt_map_info &info,
                       bool digest=false,bool hashed_default=false);
};
// Explicit series.json (including metadata-only), a route with a matching
// sidecar or embedded BV siblings, or a fully backward-compatible single route.
Series load_series(const std::filesystem::path &entry);
} // namespace tg

