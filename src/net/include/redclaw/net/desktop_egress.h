#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

namespace redclaw::net {

// Selected once at process startup. A Host and its pacer must use the same
// mode throughout reconnects. No peer capability or wire change is required.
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

}  // namespace redclaw::net
