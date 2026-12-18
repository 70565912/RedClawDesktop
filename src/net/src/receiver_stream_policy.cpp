#include "redclaw/net/video_frame_transport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace redclaw::net {
ReceiverAssemblyQuality evaluate_receiver_assembly_quality(
    const ReceiverAssemblyQualityWindow& window) {
    ReceiverAssemblyQuality quality;
    const std::uint64_t attempted_frames =
        window.completed_frames > std::numeric_limits<std::uint64_t>::max() - window.dropped_frames
            ? std::numeric_limits<std::uint64_t>::max()
            : window.completed_frames + window.dropped_frames;
    if (attempted_frames > 0) {
        const long double scaled_loss = std::min<long double>(
            1000.0L,
            (static_cast<long double>(window.dropped_frames) * 1000.0L)
                / static_cast<long double>(attempted_frames));
        quality.loss_per_mille = static_cast<std::uint32_t>(scaled_loss);
    }

    if (window.dropped_keyframes > 0
        || window.reassembly_timeouts > 0
        || quality.loss_per_mille >= 250) {
        quality.pressure = ReceiverAssemblyPressure::kSevere;
        quality.fps_scale_percent = 25;
    } else if (quality.loss_per_mille >= 100) {
        quality.pressure = ReceiverAssemblyPressure::kDegraded;
        quality.fps_scale_percent = 50;
    } else if (window.dropped_frames > 0) {
        quality.pressure = ReceiverAssemblyPressure::kMild;
        quality.fps_scale_percent = 80;
    }
    return quality;
}

AdaptiveStreamTargetDecision resolve_adaptive_stream_targets(
    const AdaptiveStreamTargetInput& input) {
    AdaptiveStreamTargetDecision result;
    const std::uint32_t ceiling_kbps = input.profile_ceiling_bitrate_kbps;
    if (ceiling_kbps == 0) {
        result.target_bitrate_kbps = input.current_bitrate_kbps;
        result.target_max_bitrate_kbps = result.target_bitrate_kbps + (result.target_bitrate_kbps / 5);
        return result;
    }

    const std::uint32_t floor_kbps = std::min(
        ceiling_kbps,
        std::max(kAdaptiveStreamBitrateFloorKbps, input.bitrate_floor_kbps));
    if (!input.hot_rate_control_supported || ceiling_kbps <= floor_kbps) {
        result.target_bitrate_kbps = ceiling_kbps;
        result.target_max_bitrate_kbps = ceiling_kbps + (ceiling_kbps / 5);
        result.bitrate_changed = input.current_bitrate_kbps != 0
            && result.target_bitrate_kbps != input.current_bitrate_kbps;
        return result;
    }

    const std::uint32_t current_bitrate = std::clamp(
        input.current_bitrate_kbps != 0 ? input.current_bitrate_kbps : ceiling_kbps,
        floor_kbps,
        ceiling_kbps);
    std::uint32_t desired_bitrate = current_bitrate;

    const bool can_reduce_bitrate = current_bitrate > floor_kbps;
    const bool network_cut = input.network.cut_bitrate || input.network.backoff;
    if (network_cut && !input.encoder_pressure) {
        const auto cut_budget = input.network.pacing_bitrate_kbps;
        if (cut_budget != 0 && cut_budget < current_bitrate) {
            desired_bitrate = std::clamp(cut_budget, floor_kbps, ceiling_kbps);
        } else if (input.network.cut_bitrate && can_reduce_bitrate) {
            const std::uint32_t scale_percent =
                input.network.pressure == MediaNetworkPressure::kSevere ? 60U : 80U;
            desired_bitrate = std::clamp(
                static_cast<std::uint32_t>((static_cast<std::uint64_t>(current_bitrate) * scale_percent) / 100ULL),
                floor_kbps,
                ceiling_kbps);
        }
    } else if (!network_cut && !input.encoder_pressure) {
        if (current_bitrate < ceiling_kbps
                   && input.network.pressure == MediaNetworkPressure::kStable
                   && input.network.cap_reason == "media_probe_confirmed"
                   && input.network.recovery_probe.phase == MediaRecoveryProbePhase::kConfirmed
                   && input.network.pacing_bitrate_kbps > current_bitrate) {
            desired_bitrate = std::clamp(
                input.network.pacing_bitrate_kbps,
                current_bitrate,
                ceiling_kbps);
        } else if (current_bitrate < ceiling_kbps
                   && input.network.pressure == MediaNetworkPressure::kStable
                   && input.relief_window
                   && input.network.recovery_probe.phase != MediaRecoveryProbePhase::kProbing) {
            const std::uint32_t step_kbps = std::max<std::uint32_t>(200, current_bitrate / 5);
            desired_bitrate = std::min(ceiling_kbps, current_bitrate + step_kbps);
        }
    }

    result.target_bitrate_kbps = desired_bitrate;
    result.target_max_bitrate_kbps = desired_bitrate + (desired_bitrate / 5);
    result.bitrate_changed = result.target_bitrate_kbps != current_bitrate;
    return result;
}

bool static_still_refresh_due(const StaticStillRefreshInput& input) noexcept {
    return input.source_static
        && input.path_clear
        && input.still_bitrate_kbps > 0
        && input.held_bitrate_kbps < input.still_bitrate_kbps
        && input.source_revision != input.requested_revision;
}

StreamRttSignal evaluate_stream_rtt_signal(
    std::uint32_t latest_rtt_ms,
    std::uint32_t minimum_rtt_ms,
    std::uint32_t relief_queue_delay_ms,
    std::uint32_t high_queue_delay_ms,
    std::uint32_t severe_queue_delay_ms) {
    StreamRttSignal signal;
    if (latest_rtt_ms == 0
        || minimum_rtt_ms == 0
        || relief_queue_delay_ms > high_queue_delay_ms
        || high_queue_delay_ms > severe_queue_delay_ms) {
        return signal;
    }

    signal.valid = true;
    signal.baseline_rtt_ms = minimum_rtt_ms;
    signal.queue_delay_ms = latest_rtt_ms > minimum_rtt_ms
        ? latest_rtt_ms - minimum_rtt_ms
        : 0;
    signal.severe_pressure = signal.queue_delay_ms >= severe_queue_delay_ms;
    signal.high_pressure = signal.queue_delay_ms >= high_queue_delay_ms;
    signal.relief = signal.queue_delay_ms < relief_queue_delay_ms;
    return signal;
}

std::uint32_t resolve_available_encode_budget_gap(
    std::uint32_t captured_frames,
    std::uint32_t encoded_frames,
    std::uint32_t target_budget_frames) {
    const std::uint32_t available_budget = std::min(
        captured_frames,
        target_budget_frames);
    return available_budget > encoded_frames
        ? (available_budget - encoded_frames)
        : 0;
}

AvailableEncodeBudgetPressure evaluate_available_encode_budget_pressure(
    std::uint32_t captured_frames,
    std::uint32_t encoded_frames,
    std::uint32_t target_budget_frames) {
    const std::uint32_t available_budget = std::min(
        captured_frames,
        target_budget_frames);
    const std::uint32_t gap = resolve_available_encode_budget_gap(
        captured_frames,
        encoded_frames,
        target_budget_frames);
    if (available_budget == 0 || gap == 0) {
        return AvailableEncodeBudgetPressure::kStable;
    }

    const std::uint32_t severe_threshold = std::max<std::uint32_t>(
        7,
        static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(available_budget) + 4ULL) / 5ULL));
    if (gap >= severe_threshold) {
        return AvailableEncodeBudgetPressure::kSevere;
    }

    const std::uint32_t pressure_threshold = std::max<std::uint32_t>(
        3,
        static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(available_budget) + 9ULL) / 10ULL));
    return gap >= pressure_threshold
        ? AvailableEncodeBudgetPressure::kPressure
        : AvailableEncodeBudgetPressure::kStable;
}

DesktopStreamHealth classify_desktop_stream_health(
    const DesktopStreamHealthSample& sample) {
    if (sample.role == DesktopStreamEndpointRole::kHost) {
        if (sample.transmit_failures > 0) {
            return DesktopStreamHealth::kSendFailures;
        }
        if (sample.transmit_backpressure > 0) {
            return DesktopStreamHealth::kSendBackpressure;
        }
        if (sample.encode_failures > 0 || sample.encode_backpressure) {
            return DesktopStreamHealth::kEncodeBackpressure;
        }
        if (sample.startup_tracking
            && sample.startup_timeout_ms > 0
            && sample.startup_elapsed_ms >= sample.startup_timeout_ms
            && sample.transmitted_frames_total == 0) {
            if (sample.captured_frames_total == 0) {
                return DesktopStreamHealth::kCaptureStartupStalled;
            }
            if (sample.encoded_frames_total == 0) {
                return DesktopStreamHealth::kEncoderStartupStalled;
            }
            return DesktopStreamHealth::kTransmitStartupStalled;
        }
        if (sample.receiver_loss_per_mille > 0) {
            return sample.relay_path
                ? DesktopStreamHealth::kRelayLoss
                : DesktopStreamHealth::kNetworkLoss;
        }
        if (sample.transmitted_frames == 0) {
            return DesktopStreamHealth::kIdle;
        }
    } else {
        if (sample.direct_pipe_write_failures > 0) {
            return DesktopStreamHealth::kDirectPipeWriteFailures;
        }
        if (sample.decode_failures > 0) {
            return DesktopStreamHealth::kDecodeFailures;
        }
        if (sample.render_failures > 0) {
            return DesktopStreamHealth::kRenderFailures;
        }
        if (sample.startup_tracking
            && sample.startup_timeout_ms > 0
            && sample.startup_elapsed_ms >= sample.startup_timeout_ms
            && sample.delivered_frames_total == 0) {
            if (sample.received_frames_total == 0) {
                return DesktopStreamHealth::kReceiveStartupStalled;
            }
            return DesktopStreamHealth::kPlaybackStartupStalled;
        }
        if (sample.direct_pipe_connected) {
            if (sample.received_frames == 0
                && sample.direct_pipe_writer_frames == 0
                && sample.direct_pipe_reader_frames == 0) {
                return DesktopStreamHealth::kIdle;
            }
            const std::uint64_t direct_pipe_progress_gap =
                sample.direct_pipe_writer_frames > sample.direct_pipe_reader_frames
                ? (sample.direct_pipe_writer_frames - sample.direct_pipe_reader_frames)
                : 0;
            if (sample.direct_pipe_backlog >= 2 || direct_pipe_progress_gap >= 3) {
                return DesktopStreamHealth::kPlaybackBacklog;
            }
        } else {
            const std::uint32_t playback_gap = sample.received_frames > sample.rendered_frames
                ? (sample.received_frames - sample.rendered_frames)
                : 0;
            if (playback_gap >= 3) {
                return DesktopStreamHealth::kPlaybackBacklog;
            }
            if (sample.received_frames == 0 && sample.rendered_frames == 0) {
                return DesktopStreamHealth::kIdle;
            }
        }
    }

    if (sample.relay_path) {
        return DesktopStreamHealth::kRelayPath;
    }
    if (sample.direct_nat_path) {
        return DesktopStreamHealth::kDirectNatPath;
    }
    return DesktopStreamHealth::kHealthy;
}

std::string_view desktop_stream_health_name(DesktopStreamHealth health) noexcept {
    switch (health) {
    case DesktopStreamHealth::kIdle:
        return "idle";
    case DesktopStreamHealth::kCaptureStartupStalled:
        return "capture_startup_stalled";
    case DesktopStreamHealth::kEncoderStartupStalled:
        return "encoder_startup_stalled";
    case DesktopStreamHealth::kTransmitStartupStalled:
        return "transmit_startup_stalled";
    case DesktopStreamHealth::kReceiveStartupStalled:
        return "receive_startup_stalled";
    case DesktopStreamHealth::kPlaybackStartupStalled:
        return "playback_startup_stalled";
    case DesktopStreamHealth::kSendFailures:
        return "send_failures";
    case DesktopStreamHealth::kSendBackpressure:
        return "send_backpressure";
    case DesktopStreamHealth::kDecodeFailures:
        return "decode_failures";
    case DesktopStreamHealth::kRenderFailures:
        return "render_failures";
    case DesktopStreamHealth::kEncodeBackpressure:
        return "encode_backpressure";
    case DesktopStreamHealth::kDirectPipeWriteFailures:
        return "direct_pipe_write_failures";
    case DesktopStreamHealth::kNetworkLoss:
        return "network_loss";
    case DesktopStreamHealth::kRelayLoss:
        return "relay_loss";
    case DesktopStreamHealth::kPlaybackBacklog:
        return "playback_backlog";
    case DesktopStreamHealth::kRelayPath:
        return "relay_path";
    case DesktopStreamHealth::kDirectNatPath:
        return "direct_nat_path";
    case DesktopStreamHealth::kHealthy:
        return "healthy";
    }
    return "healthy";
}

}  // namespace redclaw::net
