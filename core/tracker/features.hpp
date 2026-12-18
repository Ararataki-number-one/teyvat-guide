#pragma once
#include "../map/image.hpp"
namespace gt {
struct Consensus { int matches{}, inliers{}; double tx{}, ty{}; };
// FAST-9 corners + oriented BRIEF descriptors, then translation RANSAC on
// already scale/rotation-normalized images. Used only to verify global fits.
Consensus verify_features(const Plane &query, const Plane &valid, const Plane &map);
} // namespace gt
