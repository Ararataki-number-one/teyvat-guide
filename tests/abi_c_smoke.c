/* Stand-alone downstream smoke test: actually compile this as C11, not C++. */
#include "../core/api/gtrack_c_api.h"
#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
_Static_assert(offsetof(gt_pose, layer) == 6 * sizeof(double), "pose layout");
_Static_assert(offsetof(gt_map_info, pixels_per_meter) == 4 * sizeof(uint32_t), "map layout");
_Static_assert(sizeof(gt_bigmap_pose) == 40, "expected additive x64 big map ABI");
_Static_assert(offsetof(gt_bigmap_pose,status)==36,"big map pose layout");
_Static_assert(sizeof(gt_pose) == 56, "expected x64 ABI");
_Static_assert(sizeof(gt_map_info) == 24, "expected x64 ABI");

int main(int argc, char **argv) {
    gt_map_info info;
    gt_pose pose;
    if (argc != 2 || gt_abi_version() != GT_ABI_VERSION) return 1;
    gt_tracker *tracker = gt_open(argv[1]);
    if (!tracker) {
        fprintf(stderr, "open failed: %s\n", gt_last_error());
        return 2;
    }
    int rc = 0;
    if (gt_info(tracker, &info) != 0 || info.width < 80 || info.height < 80
        || !info.layers || info.levels != 4 || !isfinite(info.pixels_per_meter)
        || info.pixels_per_meter <= 0) rc = 3;
    if (!rc && (gt_configure(tracker, 1.0, 0.0, -1) != 0 ||
        gt_seed(tracker, info.width / 2.0, info.height / 2.0, 0, 0.5) != 0 ||
        gt_predict(tracker, 0.6, &pose) != 0 || !isfinite(pose.x) ||
        !isfinite(pose.y) || pose.layer != 0 || gt_reset(tracker) != 0)) rc = 4;
    if (!rc) {
        /* A blank map cannot lock; big-map state must stay independent. */
        static uint8_t blank[256 * 256];
        gt_bigmap_pose world;
        if (gt_bigmap_reset(tracker) != 0 ||
            gt_bigmap_track(tracker, blank, 256, 256, 256, GT_GRAY8,
                            1.0, GT_GLOBAL_ONLY, &world) != 0 ||
            world.status != GT_LOST || world.layer != -1 || !isnan(world.x) || !isnan(world.y))
            rc = 5;
    }
    if (!rc)
        printf("C_ABI_SMOKE version=%d width=%u height=%u layers=%u levels=%u ppm=%.3f\n",
               (int)gt_abi_version(), info.width, info.height, info.layers, info.levels,
               info.pixels_per_meter);
    else fprintf(stderr, "C ABI rc=%d error=%s\n", rc, gt_last_error());
    gt_close(tracker);
    return rc;
}
