#pragma once

#include <cstdint>

namespace redclaw::diag {

// Numeric sidecar v1 for the two-runner fixture. Never put content or addresses in a row.
enum class PeerEvent : std::uint64_t {
    kPing = 1,
    kPingSent,
    kPingReceived,
    kPongSent,
    kPongReceived,
    kRttAccepted,
    kFragmentSent,
    kFragmentReceived,
    kAssembled,
    kDecodeBegin,
    kDecodeEnd,
    kPresented,
    kFeedbackMember,
    kFeedbackSent,
    kFeedbackReceived,
    kEncoded,
    kNavigationSent,
    kNavigationReceived,
    kHostControlSent,
    kLocalOverview,
    kOverviewRegion,
    kOverviewVisibility,
    kQaRtpDecision,
};

// Safe on concurrent GUI and runtime threads. The test harness owns the shared
// mapping until both processes exit. Zero event time requests a steady clock sample.
void record_peer_event(
    PeerEvent kind,
    std::uint64_t identity,
    std::uint64_t steady_us = 0,
    std::uint64_t first = 0,
    std::uint64_t second = 0,
    std::uint64_t third = 0,
    std::uint64_t fourth = 0,
    std::uint64_t fifth = 0) noexcept;

}  // namespace redclaw::diag
