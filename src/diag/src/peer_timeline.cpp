#include "redclaw/diag/peer_timeline.h"

#include <chrono>
#include <string_view>

#if defined(_WIN32) && !defined(NDEBUG)
#include <windows.h>
#endif

namespace redclaw::diag {
#if defined(_WIN32) && !defined(NDEBUG)
namespace {
constexpr std::size_t kCapacity = 524288;
constexpr std::size_t kWords = 8;

// The random name is passed only to the fixture's process tree. Never open
// a file from an environment variable or write diagnostics to the network.
struct SharedTimeline {
    alignas(8) LONG64* data = nullptr;

    SharedTimeline() noexcept {
        wchar_t name[80]{};
        const auto size = GetEnvironmentVariableW(L"REDCLAW_QA_TIMELINE_V1", name, 80);
        constexpr std::wstring_view prefix = L"Local\\RedClawTimeline-";
        if (size != prefix.size() + 32 || !std::wstring_view(name).starts_with(prefix)
            || std::wstring_view(name).find_first_not_of(L"0123456789abcdef", prefix.size())
                != std::wstring_view::npos) {
            return;
        }
        auto mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        if (!mapping) return;
        data = static_cast<LONG64*>(MapViewOfFile(
            mapping, FILE_MAP_WRITE, 0, 0, (1 + kCapacity) * kWords * sizeof(LONG64)));
        CloseHandle(mapping);
    }

    ~SharedTimeline() {
        if (data) UnmapViewOfFile(data);
    }
};
}  // namespace

void record_peer_event(
    PeerEvent kind,
    std::uint64_t identity,
    std::uint64_t steady_us,
    std::uint64_t first,
    std::uint64_t second,
    std::uint64_t third,
    std::uint64_t fourth,
    std::uint64_t fifth) noexcept {
    static SharedTimeline timeline;
    if (!timeline.data) return;
    const auto index = static_cast<std::uint64_t>(InterlockedIncrement64(timeline.data));
    if (index == 0 || index > kCapacity) return;
    auto* row = timeline.data + index * kWords;
    row[1] = steady_us ? steady_us : std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    row[2] = identity;
    row[3] = first;
    row[4] = second;
    row[5] = third;
    row[6] = fourth;
    row[7] = fifth;
    if (kind == PeerEvent::kPing) {
        // Align Windows packet event UTC with this process's monotonic clock.
        FILETIME time{};
        GetSystemTimePreciseAsFileTime(&time);
        const auto ticks = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
        row[7] = (ticks - 116444736000000000ULL) / 10;
    }
    // A killed writer leaves a zero tag, detectable independently of overflow.
    InterlockedExchange64(row, static_cast<LONG64>(kind));
}
#else
void record_peer_event(
    PeerEvent, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
    std::uint64_t, std::uint64_t, std::uint64_t) noexcept {}
#endif
}  // namespace redclaw::diag
