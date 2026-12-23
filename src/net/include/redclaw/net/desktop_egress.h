#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

namespace redclaw::net {

// Process-start flags only. The live media path (native RTP vs RCVF) is latched
// per authenticated session generation in the runtime; do not re-sample it on
// every frame or packet. No peer capability or wire change is required for these
// process flags.
inline bool desktop_flag_enabled(const char* key, bool default_value = false) {
#if defined(_WIN32) && defined(_MSC_VER)
    char value[2]{};
    std::size_t length = 0;
    if (getenv_s(&length, value, sizeof(value), key) != 0) {
        return false;
    }
    return length == 0 ? default_value : length == 2 && value[0] == '1';
#else
    const char* value = std::getenv(key);
    return value ? std::string_view(value) == "1" : default_value;
#endif
}

inline bool protected_backpressure_enabled() {
    static const bool enabled = desktop_flag_enabled("REDCLAW_PROTECTED_BACKPRESSURE");
    return enabled;
}

// Request native video on both desktop roles when built with the video SDK.
// Actual media routing still depends on the negotiated peer capability.
bool desktop_video_track_enabled();

inline constexpr std::size_t kProtectedMediaPacketBytes = 1024;

// Soft control-path watermark pauses non-lease traffic. Lease-critical input
// keeps a reserved budget up to the hard watermark so a busy feedback path
// cannot starve the Host's 3000 ms input lease (audit M5).
[[nodiscard]] inline bool should_pause_remote_input_for_control_congestion(
    bool lease_critical,
    std::size_t buffered_amount,
    std::size_t soft_watermark,
    std::size_t hard_watermark) noexcept {
    if (buffered_amount >= hard_watermark) {
        return true;
    }
    return buffered_amount >= soft_watermark && !lease_critical;
}

}  // namespace redclaw::net
