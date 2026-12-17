#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

namespace redclaw::net {

// Selected once at process startup. A Host and its pacer must use the same
// mode throughout reconnects. No peer capability or wire change is required.
inline bool protected_backpressure_enabled() {
    static const bool enabled = [] {
        constexpr auto key = "REDCLAW_PROTECTED_BACKPRESSURE";
#if defined(_WIN32) && defined(_MSC_VER)
        char value[2]{};
        std::size_t length = 0;
        return getenv_s(&length, value, sizeof(value), key) == 0 && length == 2 && value[0] == '1';
#else
        const char* value = std::getenv(key);
        return value && std::string_view(value) == "1";
#endif
    }();
    return enabled;
}

inline constexpr std::size_t kProtectedMediaPacketBytes = 1024;

}  // namespace redclaw::net
