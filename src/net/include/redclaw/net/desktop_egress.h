#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

namespace redclaw::net {

// Selected once at process startup. A Host and its pacer must use the same
// mode throughout reconnects. No peer capability or wire change is required.
inline bool desktop_flag_enabled(const char* key) {
#if defined(_WIN32) && defined(_MSC_VER)
    char value[2]{};
    std::size_t length = 0;
    return getenv_s(&length, value, sizeof(value), key) == 0 && length == 2 && value[0] == '1';
#else
    const char* value = std::getenv(key);
    return value && std::string_view(value) == "1";
#endif
}

inline bool protected_backpressure_enabled() {
    static const bool enabled = desktop_flag_enabled("REDCLAW_PROTECTED_BACKPRESSURE");
    return enabled;
}

// Native video can protect control without selecting the experimental
// capture cadence. The sender also checks the negotiated path per frame.
inline bool srtp_control_priority_enabled() {
    static const bool enabled = desktop_flag_enabled("REDCLAW_RTP_VIDEO")
        && desktop_flag_enabled("REDCLAW_SRTP_CONTROL_PRIORITY");
    return enabled;
}

inline constexpr std::size_t kProtectedMediaPacketBytes = 1024;

}  // namespace redclaw::net
