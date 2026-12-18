#pragma once
#include <atomic>
namespace tg {
// At most one notification can be outstanding. The snapshot is published
// under its existing mutex before post(); the UI then reads the newest
// snapshot, not the frame that happened to trigger the notification.
class WorldWake {
    std::atomic<bool> queued_{};
public:
    template<class Post> void request(Post post) noexcept {
        if(queued_.exchange(true,std::memory_order_acq_rel)) return;
        if(!post()) queued_.store(false,std::memory_order_release);
    }
    bool consume() noexcept {return queued_.exchange(false,std::memory_order_acq_rel);}
};
} // namespace tg
