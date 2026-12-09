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
namespace {

constexpr std::uint32_t kLowFpsRecoveryCeiling = 3;
constexpr std::array<std::uint64_t, 4> kLowFpsRetryCooldownsMs{5000, 10000, 20000, 30000};
constexpr std::uint32_t kDecodeProgressSamplesPerWindow = 3;
constexpr std::uint64_t kMinimumDecodeWindowMs = 5000;
constexpr std::uint64_t kMaximumDecodeWindowMs = 30000;
constexpr std::uint64_t kFrameRateTrialDeadlineMs = 15000;
constexpr std::uint64_t kInconclusiveRetryCooldownMs = 5000;
constexpr std::uint64_t kMinimumTrialGainMillifps = 500;
constexpr std::uint64_t kMinimumDeliveredPercent = 95;
constexpr std::uint64_t kMaximumWindowFrameDelta = 100000;

}  // namespace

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

std::string_view frame_rate_trial_rollback_name(FrameRateTrialRollback reason) noexcept {
    switch (reason) {
    case FrameRateTrialRollback::kNone:
        return "none";
    case FrameRateTrialRollback::kPlaybackInterrupted:
        return "playback_interrupted";
    case FrameRateTrialRollback::kTransportPressure:
        return "transport_pressure";
    case FrameRateTrialRollback::kRttPressure:
        return "rtt_pressure";
    case FrameRateTrialRollback::kQueueGrowth:
        return "media_queue_growth";
    case FrameRateTrialRollback::kConfirmationTimeout:
        return "confirmation_timeout";
    case FrameRateTrialRollback::kInsufficientEvidence:
        return "insufficient_evidence";
    }
    return "unknown";
}

void ReceiverDecodeCapacityController::DeliveryWindow::observe(
    const ReceiverDecodeCapacitySample& sample) noexcept {
    if (!sample.transmitted_frames.has_value() || sample.window_ms == 0
        || sample.window_ms > 10000 || *sample.transmitted_frames > kMaximumWindowFrameDelta
        || sample.decoded_frames > kMaximumWindowFrameDelta
        || sample.presented_frames > kMaximumWindowFrameDelta) {
        return;
    }
    elapsed_ms += sample.window_ms;
    sent += *sample.transmitted_frames;
    decoded += sample.decoded_frames;
    presented += sample.presented_frames;
}

std::uint64_t ReceiverDecodeCapacityController::DeliveryWindow::delivered() const noexcept {
    return std::min({sent, decoded, presented});
}

bool ReceiverDecodeCapacityController::DeliveryWindow::tracks_sender() const noexcept {
    // Frame completions and presentation counters cross sampling boundaries independently.
    return sent != 0 && (delivered() + 1) * 100 >= sent * kMinimumDeliveredPercent;
}

ReceiverDecodeCapacityDecision ReceiverDecodeCapacityController::update(
    const ReceiverDecodeCapacitySample& sample) {
    std::lock_guard lock(mutex_);
    ReceiverDecodeCapacityDecision decision;
    decision.target_fps = std::max<std::uint32_t>(1, sample.current_target_fps);
    decision.decrease_total = decrease_total_;
    decision.increase_total = increase_total_;

    const bool playback_eligible = sample.playback_sample_valid && !sample.playback_interrupted;
    const bool rtt_clear = sample.rtt_recovery_state == RttRecoveryState::kClear;
    const bool rtt_pressure = sample.rtt_recovery_state == RttRecoveryState::kPressure;
    const bool fresh_matched = sample.matched_feedback_id > last_trial_feedback_id_;
    const bool fresh_trial = fresh_matched && sample.queue_trial_allowed;
    if (fresh_matched) last_trial_feedback_id_ = sample.matched_feedback_id;
    trial_cooldown_ms_ -= std::min(trial_cooldown_ms_, sample.window_ms);
    if (trial_.baseline_fps != 0) {
        if (decision.target_fps == trial_.candidate_fps) {
            trial_.elapsed_ms += std::min(sample.window_ms, kFrameRateTrialDeadlineMs);
            const bool playback_interrupted = sample.playback_interrupted || !sample.source_active
                || sample.source_revision != trial_.source_revision;
            const bool growing_queue = fresh_matched && sample.media_queue_ms > trial_.initial_queue_ms
                + 1000U / std::max(1U, sample.maximum_target_fps);
            // A brief RTT spike pauses evidence collection without extending the trial deadline.
            auto& delivery = trial_.delivery;
            if (rtt_clear && !playback_interrupted && playback_eligible && sample.revision_consistent) {
                if (trial_.observed_rate_revision != sample.rate_revision) {
                    delivery = {};
                    trial_.observed_rate_revision = sample.rate_revision;
                }
                delivery.observe(sample);
            }
            const bool confirmation_eligible = rtt_clear && playback_eligible
                && sample.revision_consistent && fresh_matched
                && (fresh_trial || sample.network_stable);
            auto required_millifps = trial_.baseline_millifps + kMinimumTrialGainMillifps;
            if (trial_.budget_trial) {
                // A large jump must actually deliver the proposed rate. A 24+
                // trial also needs 24 decoded and presented frames per second.
                required_millifps = std::max<std::uint64_t>(required_millifps,
                    std::max(trial_.candidate_fps * 900ULL, trial_.candidate_fps >= 24 ? 24000ULL : 0ULL));
            }
            const auto required_gain = required_millifps * delivery.elapsed_ms;
            const bool sender_exercised_trial = delivery.elapsed_ms >= kMinimumDecodeWindowMs
                && delivery.sent * 1000000 >= required_gain;
            const bool delivery_improved = sender_exercised_trial && delivery.tracks_sender()
                && delivery.delivered() * 1000000 >= required_gain;
            const bool confirmed = confirmation_eligible && delivery_improved;
            if (playback_interrupted) {
                decision.trial_rollback = FrameRateTrialRollback::kPlaybackInterrupted;
            } else if (sample.hard_pressure || sample.trial_blocked) {
                decision.trial_rollback = FrameRateTrialRollback::kTransportPressure;
            } else if (growing_queue) {
                decision.trial_rollback = FrameRateTrialRollback::kQueueGrowth;
            } else if (rtt_pressure) {
                decision.trial_rollback = FrameRateTrialRollback::kRttPressure;
            } else if (!confirmed && trial_.elapsed_ms >= kFrameRateTrialDeadlineMs) {
                decision.trial_rollback = sender_exercised_trial && !delivery_improved
                    ? FrameRateTrialRollback::kConfirmationTimeout
                    : FrameRateTrialRollback::kInsufficientEvidence;
            }
            if (decision.trial_rollback != FrameRateTrialRollback::kNone) {
                decision.target_changed = true;
                decision.target_fps = trial_.baseline_fps;
                decision.decrease_total = ++decrease_total_;
                if (trial_.budget_trial && !playback_interrupted
                    && (decision.trial_rollback == FrameRateTrialRollback::kConfirmationTimeout
                        || decision.trial_rollback == FrameRateTrialRollback::kInsufficientEvidence)
                    && delivery.elapsed_ms >= kMinimumDecodeWindowMs
                    && delivery.delivered() * 1000 / delivery.elapsed_ms > trial_.baseline_fps) {
                    // A short train can fit while sustained playback cannot.
                    // Retest the intermediate rate the receiver actually delivered.
                    retry_delivery_fps_ = static_cast<std::uint32_t>(delivery.delivered() * 1000 / delivery.elapsed_ms);
                    retry_source_revision_ = trial_.source_revision;
                    trial_cooldown_ms_ = kInconclusiveRetryCooldownMs;
                } else if (trial_.baseline_fps <= kLowFpsRecoveryCeiling) {
                    if (!playback_interrupted) {
                        trial_cooldown_ms_ = kLowFpsRetryCooldownsMs[low_fps_retry_step_];
                        low_fps_retry_step_ = std::min(low_fps_retry_step_ + 1, kLowFpsRetryCooldownsMs.size() - 1);
                    }
                } else if (decision.trial_rollback == FrameRateTrialRollback::kInsufficientEvidence
                           && rtt_clear && !quick_retry_used_) {
                    trial_cooldown_ms_ = kInconclusiveRetryCooldownMs;
                    quick_retry_used_ = true;
                } else {
                    trial_cooldown_ms_ = kLowFpsRetryCooldownsMs.back();
                }
            } else if (!confirmed) {
                return decision;
            } else {
                decision.trial_confirmed = true;
                retry_delivery_fps_ = 0;
                low_fps_retry_step_ = 0;
                quick_retry_used_ = false;
            }
            decision.trial_observed_ms = delivery.elapsed_ms;
            decision.trial_sent_frames = delivery.sent;
            decision.trial_delivered_frames = delivery.delivered();
            decision.trial_baseline_millifps = trial_.baseline_millifps;
        }
        trial_ = {};
        decode_window_ = {};
        healthy_ms_ = stable_windows_ = 0;
        return decision;
    }
    if (!playback_eligible || !sample.revision_consistent || !sample.source_active
        || sample.rate_revision != rate_revision_ || sample.source_revision != source_revision_) {
        pressure_windows_ = 0;
        stable_windows_ = 0;
        decode_window_ = {};
        healthy_ms_ = 0;
        rate_revision_ = sample.rate_revision;
        source_revision_ = sample.source_revision;
    }
    if (!playback_eligible || !sample.revision_consistent || !sample.source_active || sample.window_ms == 0
        || sample.window_ms > 10000 || sample.reassembled_frames > kMaximumWindowFrameDelta
        || sample.decoded_frames > kMaximumWindowFrameDelta) {
        return decision;
    }
    auto& window = decode_window_;
    window.elapsed_ms += sample.window_ms;
    window.reassembled += sample.reassembled_frames;
    window.decoded += sample.decoded_frames;
    if (rtt_clear) {
        window.delivery.observe(sample);
    }
    if (sample.decoded_frames != 0 && window.progress_samples < kDecodeProgressSamplesPerWindow) {
        ++window.progress_samples;
    }
    if (sample.displayable_caught_up) pressure_windows_ = 0;
    const bool low_fps = decision.target_fps <= kLowFpsRecoveryCeiling;
    const bool trial_eligible = fresh_trial && !sample.trial_blocked && sample.presented_frames != 0;
    const bool stable_increase = sample.network_stable && (!sample.presentation_feedback_available
        || (fresh_matched && !sample.trial_blocked && sample.presented_frames != 0));
    const bool healthy_for_increase = rtt_clear && (stable_increase || trial_eligible)
        && (!low_fps || sample.native_send_queue_empty);
    const bool may_increase = trial_cooldown_ms_ == 0 && healthy_for_increase;
    const bool budget_mode = sample.wire_bytes_per_frame != 0 && sample.presentation_feedback_available;
    if (sample.source_revision != retry_source_revision_ || sample.playback_interrupted) {
        retry_delivery_fps_ = 0;
    }
    auto probed_fps = std::min(sample.maximum_target_fps, sample.probed_target_fps);
    if (retry_delivery_fps_ > decision.target_fps) {
        probed_fps = std::min(probed_fps, retry_delivery_fps_);
    }
    if (budget_mode && may_increase && fresh_matched && probed_fps > decision.target_fps
        && !sample.hard_pressure && window.delivery.elapsed_ms >= 1000
        && window.delivery.tracks_sender() && window.delivery.delivered() != 0
        && (sample.displayable_caught_up || window.decoded + 1 >= window.reassembled)) {
        trial_ = {
            .baseline_fps = decision.target_fps,
            .candidate_fps = probed_fps,
            .budget_trial = true,
            .initial_queue_ms = sample.media_queue_ms,
            .source_revision = sample.source_revision,
            .baseline_millifps = window.delivery.delivered() * 1000000 / window.delivery.elapsed_ms,
        };
        decision.target_fps = probed_fps;
        decision.target_changed = true;
        decision.increase_total = ++increase_total_;
        return decision;
    }
    if (sample.hard_pressure || rtt_pressure) {
        healthy_ms_ = 0;
    } else if (may_increase || (low_fps && healthy_for_increase)) {
        // A short low-FPS cooldown can overlap with fresh observations.
        healthy_ms_ += sample.window_ms;
    }
    // Reassembly and GUI progress arrive independently. Wait for several
    // distinct decode updates and end the window on one of those updates.
    const bool sparse_feedback = sample.presentation_feedback_available
        && (sample.decoded_frames == 0 || window.progress_samples < kDecodeProgressSamplesPerWindow);
    const bool expired = window.elapsed_ms >= kMaximumDecodeWindowMs;
    // A long gap can also be a real stall. On a stable path, allow at most
    // one cadence step per expired window of continuing reassembly.
    const bool stalled_playback = sparse_feedback && expired && sample.network_stable;
    if (window.elapsed_ms < kMinimumDecodeWindowMs || window.reassembled < 5
        || (sparse_feedback && !stalled_playback)) {
        if (expired) {
            window = {};
            healthy_ms_ = 0;
            pressure_windows_ = stable_windows_ = 0;
        }
        return decision;
    }
    decision.valid = true;
    const long double observed_decode_fps =
        static_cast<long double>(window.decoded) * 1000.0L / window.elapsed_ms;
    decision.observed_decode_fps = static_cast<std::uint32_t>(std::min<long double>(
        observed_decode_fps,
        static_cast<long double>(std::numeric_limits<std::uint32_t>::max())));
    const long double decode_ratio =
        static_cast<long double>(window.decoded + 1) / static_cast<long double>(window.reassembled);
    // A caught-up displayable position can clear pressure. Only frame counts
    // over a mature window can establish a sustained decode shortfall.
    decision.pressure = !sample.displayable_caught_up && decode_ratio < 0.90L;
    decision.stable = sample.displayable_caught_up || decode_ratio >= 0.95L;
    if (!decision.pressure) pressure_windows_ = 0;

    if (decision.pressure) {
        pressure_windows_ = stalled_playback ? 0 : std::min<std::uint32_t>(pressure_windows_ + 1, 2);
        stable_windows_ = 0;
        healthy_ms_ = 0;
        if ((stalled_playback || pressure_windows_ >= 2) && decision.target_fps > 1) {
            const std::uint32_t capacity_fps = stalled_playback ? decision.target_fps - 1
                : std::max<std::uint32_t>(1, decision.observed_decode_fps);
            decision.target_fps = std::max<std::uint32_t>(
                1,
                std::min(decision.target_fps - 1, capacity_fps));
            decision.target_changed = decision.target_fps != sample.current_target_fps;
            if (decision.target_changed) {
                ++decrease_total_;
                pressure_windows_ = 0;
            }
        }
    } else if (decision.stable && may_increase && (!budget_mode || trial_eligible)) {
        stable_windows_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(5, healthy_ms_ / 1000));
        const std::uint32_t maximum_target_fps = std::max<std::uint32_t>(
            1,
            sample.maximum_target_fps);
        if (stable_windows_ >= 5 && decision.target_fps < maximum_target_fps) {
            if (sample.presentation_feedback_available || !sample.network_stable) {
                const auto& delivery = window.delivery;
                if (delivery.elapsed_ms < kMinimumDecodeWindowMs || !delivery.tracks_sender()) {
                    if (expired) {
                        window = {};
                        healthy_ms_ = stable_windows_ = 0;
                    }
                    return decision;
                }
                trial_ = {
                    .baseline_fps = decision.target_fps,
                    .candidate_fps = decision.target_fps + 1,
                    .initial_queue_ms = sample.media_queue_ms,
                    .source_revision = sample.source_revision,
                    .baseline_millifps = delivery.delivered() * 1000000 / delivery.elapsed_ms,
                };
            }
            ++decision.target_fps;
            decision.target_changed = true;
            ++increase_total_;
            stable_windows_ = 0;
            healthy_ms_ = 0;
        }
    } else if (!decision.stable || sample.hard_pressure) {
        stable_windows_ = 0;
        healthy_ms_ = 0;
    }
    if (decision.pressure || decision.target_changed || expired) {
        window = {};
    }

    decision.pressure_windows = pressure_windows_;
    decision.stable_windows = stable_windows_;
    decision.decrease_total = decrease_total_;
    decision.increase_total = increase_total_;
    return decision;
}

void ReceiverDecodeCapacityController::reset() {
    std::lock_guard lock(mutex_);
    trial_ = {};
    retry_delivery_fps_ = 0;
    retry_source_revision_ = 0;
    trial_cooldown_ms_ = last_trial_feedback_id_ = 0;
    low_fps_retry_step_ = 0;
    quick_retry_used_ = false;
    pressure_windows_ = 0;
    stable_windows_ = 0;
    decrease_total_ = 0;
    increase_total_ = 0;
    decode_window_ = {};
    healthy_ms_ = 0;
    rate_revision_ = source_revision_ = 0;
}

std::uint32_t select_stream_target_fps(
    std::uint32_t current_fps, bool encoder_pressure,
    const MediaCongestionDecision& network,
    const ReceiverDecodeCapacityDecision& capacity) {
    auto target = std::max(1U, current_fps);
    if (encoder_pressure) {
        target = std::min(target, saturating_reduce_stream_target_fps(current_fps, 2));
    }
    if (network.budget_cut && network.budget_target_fps != 0) {
        target = std::min(target, network.budget_target_fps);
    } else if (network.reduce_fps && network.wire_bytes_per_frame == 0) {
        target = std::min(target, saturating_reduce_stream_target_fps(current_fps,
            network.pressure == MediaNetworkPressure::kSevere ? 3 : 1));
    }
    if (capacity.target_changed) {
        if (capacity.target_fps < current_fps) {
            target = std::min(target, capacity.target_fps);
        } else if (target == current_fps && !network.backoff && !network.budget_cut
                   && !network.reduce_fps && !encoder_pressure) {
            target = capacity.target_fps;
        }
    }
    return target;
}

std::uint32_t saturating_reduce_stream_target_fps(
    std::uint32_t current_fps,
    std::uint32_t decrement) {
    if (current_fps <= 1) {
        return 1;
    }
    const std::uint32_t available_reduction = current_fps - 1;
    return current_fps - std::min(decrement, available_reduction);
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
