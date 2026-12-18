/* Stable C ABI v1. UTF-8 paths; C calling convention, default packing.
 * One owner per handle; separate handles may run in parallel. No retained
 * frame pointers. World units: layer-0 source pixels, origin top left,
 * +x right, +y down. All layers share size, origin and world scale. */
#ifndef GTRACK_C_API_H
#define GTRACK_C_API_H
#include <stdint.h>
#if defined(_WIN32) && !defined(GT_STATIC)
# ifdef GT_BUILD
#  define GT_API __declspec(dllexport)
# else
#  define GT_API __declspec(dllimport)
# endif
#elif defined(__GNUC__)
# define GT_API __attribute__((visibility("default")))
#else
# define GT_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
#define GT_ABI_VERSION 1
typedef struct gt_tracker gt_tracker;
/* Values 1, 3, 4 retain their v1 meanings. RGB8 is an additive tag, not
 * a channel count. Both RGB8 and BGR8 consume three bytes per pixel. */
enum gt_format { GT_GRAY8 = 1, GT_BGR8 = 3, GT_BGRA8 = 4, GT_RGB8 = 5 };
enum gt_flags { GT_AUTO = 0, GT_LOCAL_ONLY = 1, GT_GLOBAL_ONLY = 2 };
enum gt_status { GT_LOST = 0, GT_LOCAL = 1, GT_GLOBAL = 2, GT_PREDICTED = 3 };
typedef struct gt_pose {
    double x, y;         /* center in source pixels; NaN when lost */
    double heading;      /* degrees CW from world north, NaN if unavailable */
    double score;        /* weighted NCC, [-1,1] */
    double scale;        /* source pixels per minimap pixel */
    double rotation;     /* CW degrees applied to frame to align with map */
    int32_t layer;       /* zero-based, -1 when lost */
    int32_t status;      /* enum gt_status */
} gt_pose;
/* Additive v1 type. View center (not player), scale in atlas pixels per
 * 256x256 query pixel, score in [0,1]. No heading or prediction. */
typedef struct gt_bigmap_pose {
    double x, y, scale, score;
    int32_t layer, status;
} gt_bigmap_pose;
typedef struct gt_map_info {
    uint32_t width, height, layers, levels;
    double pixels_per_meter;
} gt_map_info;
GT_API int32_t gt_abi_version(void);
GT_API const char *gt_last_error(void); /* thread local; inspect after failure */
/* Keep the mapped file immutable until gt_close. First-touch per-tile
 * checksum verdicts are cached. Publish a new file, never rewrite an open one. */
GT_API gt_tracker *gt_open(const char *gmap_path); /* NULL on error */
GT_API void gt_close(gt_tracker *t);
GT_API int32_t gt_info(gt_tracker *t, gt_map_info *out);
GT_API int32_t gt_reset(gt_tracker *t);
/* Exact scale (e.g. 1), and frame-to-map rotation in degrees (NaN: automatic, slower). Layer -1
 * enables all-layer global search. Default: 1, 0, -1. Resets history. */
GT_API int32_t gt_configure(gt_tracker *t, double scale, double rotation, int32_t layer);
/* Additive opt-in. After gt_configure, enable=1 allows global retries at
 * nominal x {0.85,0.92,1.08,1.16}; LOCAL_ONLY never probes. A successful scale is
 * remembered until reset/reconfigure. Configuration restores exact mode.
 * A toggle resets motion. Only enable=0 or 1 is accepted. */
GT_API int32_t gt_set_scale_search(gt_tracker *t, int32_t enable);
/* Seed the next local search after a manual anchor or a global result. */
GT_API int32_t gt_seed(gt_tracker *t, double x, double y, int32_t layer, double time_sec);
/* Centered, cropped, positive-stride minimap. Times in seconds, nondecreasing
 * until reset. Return 0 on successful call (including GT_LOST), -1 on error.
 * AUTO synchronously relocalizes after a miss. LOCAL_ONLY never scans globally.
 * The crop origin is the integer sample at (width/2,height/2). In pale
 * glare a verified central player arrow may refine the returned player
 * center by <=7 source-map pixels. Recovery requires distinct peaks,
 * high-pass agreement and geometric inliers; its score is capped at .80. */
GT_API int32_t gt_track(gt_tracker *t, const uint8_t *pixels, int32_t width,
    int32_t height, int32_t stride, int32_t format, double time_sec,
    int32_t flags, gt_pose *out);
/* Additive v1 API. Last successfully localized frame, not a prediction.
 * CW degrees from world north, derived only from the cyan/blue-white
 * field of view; confidence is in [0,1]. Unavailable: NaN and zero.
 * A failed/lost track, reset, seed or configuration clears both values.
 * Call before the next gt_track on this handle. gt_pose remains 56 bytes. */
GT_API int32_t gt_view_yaw(gt_tracker *t,double *view_yaw,double *confidence);
/* Seed with a measured rotation as well (for an asynchronous global worker). */
GT_API int32_t gt_seed_pose(gt_tracker *t, const gt_pose *pose, double time_sec);
/* Terminal cancellation. This one call may run concurrently with gt_track;
 * join the processing thread before gt_close. Reopen to resume. */
GT_API void gt_cancel(gt_tracker *t);
GT_API int32_t gt_predict(gt_tracker *t, double time_sec, gt_pose *out);
/* Independent north-up 256x256 map registration. Same pixel formats,
 * flags, return convention and timestamp discipline as gt_track.
 * Reset clears only the big-map history; the first reset also builds the
 * read-only index so callers can prepare off the interactive thread.
 * A gt_configure layer change discards the index. */
GT_API int32_t gt_bigmap_reset(gt_tracker *t);
GT_API int32_t gt_bigmap_track(gt_tracker *t,const uint8_t *pixels,int32_t width,
    int32_t height,int32_t stride,int32_t format,double time_sec,
    int32_t flags,gt_bigmap_pose *out);
#ifdef __cplusplus
}
#endif
#endif
