#pragma once

#include "redclaw/net/desktop_egress.h"
#include "redclaw/net/video_frame_transport.h"

#include <atomic>

namespace redclaw::runtime {

// Per Host session. The pacer outlives every control sender and this object.
// Register before waiting for the existing envelope lock. Control never waits
// for the media thread or holds a media lock across an SDK call.
class DesktopControlPriority final {
public:
    explicit DesktopControlPriority(net::DesktopMediaSendPacer* pacer) : pacer_(pacer) {}

    class Pending final {
    public:
        explicit Pending(DesktopControlPriority& priority) : priority_(priority) {
            if (priority_.pacer_) {
                ++priority_.pending_;
            }
        }
        Pending(const Pending&) = delete;
        Pending& operator=(const Pending&) = delete;

        ~Pending() {
            if (priority_.pacer_ && --priority_.pending_ == 0) {
                priority_.pacer_->notify_writable();
            }
        }

        // Called under the reliable envelope lock after a successful handoff.
        void submitted(std::size_t buffered_bytes) const {
            if (priority_.pacer_) {
                priority_.queued_ = buffered_bytes != 0;
            }
        }

    private:
        DesktopControlPriority& priority_;
    };

    // Called on the sole media worker before each fragment. A control send
    // racing this check can overlap at most the already admitted fragment.
    template<class Drained>
    bool media_writable(Drained control_drained) {
        if (!pacer_) {
            return true;
        }
        if (pending_ != 0 || (queued_ && !control_drained())) {
            ++deferrals_;
            return false;
        }
        return true;
    }

    [[nodiscard]] std::uint64_t deferrals() const { return deferrals_.load(); }

private:
    net::DesktopMediaSendPacer* const pacer_;
    std::atomic<std::uint32_t> pending_{0};
    std::atomic<bool> queued_{false};
    std::atomic<std::uint64_t> deferrals_{0};
};

}  // namespace redclaw::runtime
