#pragma once

#include "redclaw/net/video_frame_transport.h"

namespace redclaw::runtime {
inline constexpr std::uint32_t kDesktopStreamTargetFps = 30;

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
