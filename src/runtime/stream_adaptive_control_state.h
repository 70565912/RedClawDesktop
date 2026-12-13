#pragma once

#include "redclaw/net/video_frame_transport.h"

namespace redclaw::runtime {
inline constexpr std::uint32_t kDesktopStreamTargetFps = 30;

// While the five-second playback hold still blocks a cadence increase,
// a complete low-rate frame can be used to measure the recovered path.
// The caller separately checks the source, revision and playback identity.
inline bool can_probe_during_playback_hold(
    const net::MediaCongestionSample& sample,
    std::uint64_t starvation_ms,
    std::uint64_t sent,
    std::uint64_t decoded,
    std::uint64_t presented) noexcept {
    const auto& t = sample.transport;
    return starvation_ms != 0 && sample.now_steady_ms >= starvation_ms
        && sample.now_steady_ms - starvation_ms >= 2000
        && sample.demand.target_fps > 0 && sample.demand.target_fps <= 3
        && sent != 0 && decoded >= sent && presented >= sent
        && sample.rtt_fresh && sample.rtt_queue_delay_ms < net::kRttRecoveryClearBelowMs
        && sample.buffered_amount == 0 && !sample.recovery_budget_blocked
        && t.rate_revision == sample.rate_revision && t.loss_per_mille == 0
        && t.feedback_fresh && t.matched_feedback_id != 0 && t.matched_feedback_id == t.feedback_sample_id
        && std::uint64_t{t.queue_delay_ms} + t.bounded_queue_excess_ms <= 500U / net::kBitrateFirstMinFps;
}

// Serialize these fields under the Host callback mutex. Reserve a sequence
// before sending, then release the lock for transport I/O.
struct StreamRttTelemetry {
    std::uint64_t next_ping_steady_ms = 0;
    std::uint64_t last_sent_ping_sequence = 0;
    std::uint64_t in_flight_ping_sequence = 0;
    std::uint64_t in_flight_ping_sent_steady_ms = 0;
    std::uint32_t ping_sent_count = 0;
    std::uint32_t ping_ack_count = 0;
    std::uint64_t last_ack_steady_ms = 0;
    std::uint32_t ping_timeout_count = 0;
    std::uint64_t total_rtt_ms = 0;
    std::uint32_t last_rtt_ms = 0;
    std::uint32_t min_rtt_ms = 0;
    std::uint32_t max_rtt_ms = 0;
    std::uint32_t smoothed_rtt_ms = 0;

    void clear_pending_ping() {
        in_flight_ping_sequence = 0;
        in_flight_ping_sent_steady_ms = 0;
    }

    // Check independently of the statistics heartbeat. At low cadence
    // sample successive quarters of a frame period. No catch-up bursts.
    [[nodiscard]] std::uint64_t begin_due_ping(std::uint64_t now_ms, std::uint32_t target_fps) {
        constexpr std::uint64_t interval_ms = 1000;
        constexpr std::uint64_t timeout_ms = 3000;
        if (now_ms < next_ping_steady_ms) {
            return 0;
        }
        if (in_flight_ping_sequence != 0) {
            if (now_ms < in_flight_ping_sent_steady_ms
                || now_ms - in_flight_ping_sent_steady_ms < timeout_ms) {
                return 0;
            }
            ++ping_timeout_count;
        }
        const auto offset_ms = target_fps >= 1 && target_fps <= net::kClearLowFpsProbeCeiling
            ? interval_ms / (4 * target_fps) : 0;
        next_ping_steady_ms = now_ms + interval_ms + offset_ms;
        in_flight_ping_sent_steady_ms = now_ms;
        in_flight_ping_sequence = ++last_sent_ping_sequence;
        return in_flight_ping_sequence;
    }
};

struct StreamAdaptiveControlState {
    std::uint64_t rate_revision = 1;
    std::uint32_t target_fps = kDesktopStreamTargetFps;
    std::uint32_t target_bitrate_kbps = 0;
    std::uint32_t target_max_bitrate_kbps = 0;
    std::uint32_t applied_fps = 0;
    std::uint32_t applied_bitrate_kbps = 0;
    std::uint32_t applied_max_bitrate_kbps = 0;
    std::uint32_t last_capture_fps_hint = 0;
    std::uint32_t last_frame_present_fps_hint = 0;
    std::uint32_t last_source_gap = 0;
    std::uint32_t last_encode_budget_gap = 0;
    std::uint32_t last_encoder_backpressure_delta = 0;
    std::uint32_t last_transmit_failures_delta = 0;
    std::uint32_t last_transmit_backpressure_delta = 0;
    std::uint32_t last_receiver_assembly_loss_per_mille = 0;
    redclaw::net::ReceiverAssemblyPressure last_receiver_assembly_pressure =
        redclaw::net::ReceiverAssemblyPressure::kStable;
    std::uint32_t last_receiver_decode_fps = 0;
    std::uint32_t receiver_decode_pressure_windows = 0;
    std::uint32_t receiver_decode_stable_windows = 0;
    std::uint64_t receiver_decode_fps_decrease_total = 0;
    std::uint64_t receiver_decode_fps_increase_total = 0;
    std::uint32_t last_rtt_ms = 0;
    std::uint32_t last_rtt_baseline_ms = 0;
    std::uint32_t last_rtt_queue_delay_ms = 0;
    std::uint32_t pressure_window_count = 0;
    std::uint32_t relief_window_count = 0;
    std::uint32_t encoder_restart_count = 0;
    std::uint32_t fresh_feedback_count = 0;
    std::uint32_t delayed_feedback_count = 0;
    std::uint32_t expired_feedback_count = 0;
    std::uint32_t stale_revision_feedback_count = 0;
    std::uint32_t unknown_frame_feedback_count = 0;
    std::uint32_t immediate_feedback_rate_change_count = 0;
    std::uint32_t delayed_feedback_queued_count = 0;
    std::uint32_t ignored_feedback_count = 0;
    std::uint64_t last_feedback_age_ms = 0;
    std::uint64_t last_rate_control_attempt_revision = 0;
    std::uint64_t rate_control_restart_fallback_revision = 0;
    std::uint64_t last_playback_starvation_ms = 0;
    std::uint64_t last_reconfigure_ms = 0;
    bool encoder_reconfigure_pending = false;
    bool playback_starvation_pacing_active = false;

    void reset_for_new_peer() {
        // The retained encoder budget belongs to its actual geometry and codec.
        // The cadence and pressure history belong to the old peer.
        ++rate_revision;
        target_fps = kDesktopStreamTargetFps;
        pressure_window_count = relief_window_count = 0;
        last_rtt_ms = last_rtt_baseline_ms = last_rtt_queue_delay_ms = 0;
        last_playback_starvation_ms = 0;
        playback_starvation_pacing_active = false;
        last_rate_control_attempt_revision = rate_control_restart_fallback_revision = 0;
        encoder_reconfigure_pending = false;
    }
};
}  // namespace redclaw::runtime
