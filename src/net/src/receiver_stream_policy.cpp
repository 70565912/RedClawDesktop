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
constexpr std::uint32_t kFirstRecoveryMilestoneFps = 12;
constexpr std::array<std::uint64_t, 4> kLowFpsRetryCooldownsMs{5000, 10000, 20000, 30000};
constexpr std::uint32_t kDecodeProgressSamplesPerWindow = 3;
constexpr std::uint64_t kMinimumDecodeWindowMs = 5000;
constexpr std::uint64_t kMaximumDecodeWindowMs = 30000;
constexpr std::uint64_t kFrameRateTrialDeadlineMs = 15000;
constexpr std::uint64_t kHealthyLandingWindowMs = 8000;
constexpr std::uint32_t kRestoreGuardSamples = 5;
constexpr std::uint64_t kInconclusiveRetryCooldownMs = 5000;
constexpr std::uint64_t kMinimumTrialGainMillifps = 500;
constexpr std::uint64_t kMinimumDeliveredPercent = 95;
constexpr std::uint32_t kSubframeQueueJitterMs = 8;
constexpr std::uint64_t kMaximumWindowFrameDelta = 100000;

bool valid_delivery_slice(const ReceiverDecodeCapacitySample& sample) noexcept {
    return sample.transmitted_frames.has_value()
        && sample.window_ms > 0 && sample.window_ms <= 10000
        && *sample.transmitted_frames <= kMaximumWindowFrameDelta
        && sample.decoded_frames <= kMaximumWindowFrameDelta
        && sample.presented_frames <= kMaximumWindowFrameDelta;
}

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
    case FrameRateTrialRollback::kSenderUnderfilled:
        return "sender_underfilled";
    }
    return "unknown";
}

void ReceiverDecodeCapacityController::DeliveryWindow::observe(
    const ReceiverDecodeCapacitySample& sample) noexcept {
    if (!valid_delivery_slice(sample)) {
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

bool ReceiverDecodeCapacityController::DeliveryWindow::sustains(
    std::uint32_t target_fps,
    std::uint64_t minimum_ms) const noexcept {
    return elapsed_ms >= minimum_ms && tracks_sender()
        && delivered() * 10000 >= std::uint64_t{target_fps} * elapsed_ms * 9;
}

void ReceiverDecodeCapacityController::SlidingDeliveryWindow::observe(
    const ReceiverDecodeCapacitySample& sample) noexcept {
    // The caller checks the slice before updating both trial windows.
    slices[head] = {
        sample.window_ms,
        *sample.transmitted_frames,
        sample.decoded_frames,
        sample.presented_frames,
    };
    head = (head + 1) % kCapacity;
    if (count < kCapacity) {
        ++count;
    }
}

ReceiverDecodeCapacityController::DeliveryWindow
ReceiverDecodeCapacityController::SlidingDeliveryWindow::tail_window(
    std::uint64_t min_window_ms) const noexcept {
    DeliveryWindow result;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t index = (head + kCapacity - 1 - i) % kCapacity;
        const auto& slice = slices[index];
        result.elapsed_ms += slice.window_ms;
        result.sent += slice.sent;
        result.decoded += slice.decoded;
        result.presented += slice.presented;
        if (result.elapsed_ms >= min_window_ms) {
            break;
        }
    }
    return result;
}

void ReceiverDecodeCapacityController::FrameRateTrial::change_candidate(
    std::uint32_t fps,
    std::uint32_t queue_ms,
    bool reduction) noexcept {
    candidate_fps = fps;
    clipped_clear_probe = false;
    reduced_for_rtt = reduction;
    deferred_rtt_pressure = reduction;
    last_delivered_rtt_ms = 0;
    initial_queue_ms = queue_ms;
    elevated_queue_ms = 0;
    elevated_queue_min_ms = 0;
    if (!reduction) {
        elapsed_ms = 0;
    }
    observed_rate_revision = 0;
    delivery = {};
    sliding = {};
}

ReceiverDecodeCapacityDecision ReceiverDecodeCapacityController::update(
    const ReceiverDecodeCapacitySample& sample) {
    std::lock_guard lock(mutex_);
    ReceiverDecodeCapacityDecision decision;
    decision.target_fps = std::max<std::uint32_t>(1, sample.current_target_fps);
    decision.decrease_total = decrease_total_;
    decision.increase_total = increase_total_;
    decision.congestion_ceiling_fps = congestion_ceiling_fps_;

    const bool playback_eligible = sample.playback_sample_valid && !sample.playback_interrupted;
    const bool rtt_clear = sample.rtt_recovery_state == RttRecoveryState::kClear;
    const bool rtt_watching = sample.rtt_recovery_state == RttRecoveryState::kWatching;
    const bool rtt_pressure = sample.rtt_recovery_state == RttRecoveryState::kPressure;
    const bool fresh_matched = sample.matched_feedback_id > last_trial_feedback_id_;
    const bool fresh_trial = fresh_matched && sample.queue_trial_allowed;
    if (fresh_matched) last_trial_feedback_id_ = sample.matched_feedback_id;
    const bool fresh_clear_probe = sample.clear_probe_generation > last_clear_trial_probe_generation_
        && rtt_clear && fresh_matched && sample.network_stable && sample.native_send_queue_empty
        && !sample.hard_pressure && !sample.trial_blocked;
    auto measured_candidate = std::min(sample.maximum_target_fps, sample.probed_target_fps);
    // Keep the intermediate ceiling through replacements and the first
    // guarded steps after low-rate confirmation. A recovered path can
    // still reach the interactive milestone without waiting.
    const auto baseline = trial_.baseline_fps != 0 ? trial_.baseline_fps : decision.target_fps;
    if (baseline <= kLowFpsRecoveryCeiling && congestion_ceiling_fps_ > baseline
        && congestion_ceiling_source_revision_ == sample.source_revision
        && ((restore_guard_samples_ != 0 && measured_candidate < kFirstRecoveryMilestoneFps)
            || std::uint64_t{measured_candidate} * 3 / 4 <= congestion_ceiling_fps_
            || (low_fps_retry_step_ != 0
                && std::uint64_t{measured_candidate} * 3 / 4 < kFirstRecoveryMilestoneFps))) {
        measured_candidate = std::min(measured_candidate, congestion_ceiling_fps_);
    }
    // A high-rate trial can fail on the same tick that control protection
    // forces 1 FPS. Do not carry the high-rate retry delay into that first
    // protected recovery. Actual failed low-rate retries keep their backoff.
    if (sample.current_target_fps <= kLowFpsRecoveryCeiling && low_fps_retry_step_ == 0) {
        trial_cooldown_ms_ = std::min(trial_cooldown_ms_, kLowFpsRetryCooldownsMs.front());
        failed_trial_fps_ = 0;
    }
    trial_cooldown_ms_ -= std::min(trial_cooldown_ms_, sample.window_ms);
    decision.retry_remaining_ms = trial_cooldown_ms_;
    if (trial_cooldown_ms_ == 0 || sample.playback_interrupted || !sample.source_active
        || sample.source_revision != congestion_ceiling_source_revision_) {
        failed_trial_fps_ = 0;
    }
    if (trial_.baseline_fps != 0) {
        if (decision.target_fps == trial_.candidate_fps) {
            decision.trial_initial_queue_ms = trial_.initial_queue_ms;
            trial_.elapsed_ms += std::min(sample.window_ms, kFrameRateTrialDeadlineMs + 1);
            const bool within_deadline = trial_.elapsed_ms <= kFrameRateTrialDeadlineMs;
            const bool playback_interrupted = sample.playback_interrupted || !sample.source_active
                || sample.source_revision != trial_.source_revision;
            // The first cross-revision interval cannot show delivery at the
            // new rate. Allow one bounded serialization transient on a clear
            // low-rate jump. The original queue baseline and deadline stand.
            const auto frame_ms = 1000U / std::max(1U, sample.maximum_target_fps);
            const auto service_ms = std::min(1000U / trial_.candidate_fps, 1000U / kBitrateFirstMinFps);
            const bool intermediate_rate = low_fps_retry_step_ == 0
                && trial_.baseline_fps <= kLowFpsRecoveryCeiling
                && trial_.candidate_fps > kLowFpsRecoveryCeiling
                && trial_.candidate_fps < last_trial_budget_fps_;
            const bool small_delay = trial_.candidate_fps <= kClearLowFpsProbeCeiling
                && sample.media_queue_ms <= service_ms / 2;
            // An isolated Ping may straddle the very first low-rate frame.
            // It buys no delivery credit and cannot extend the trial.
            // A mixed interval after a reduction can still contain an old
            // frame. Beyond jitter, require a fresh Ping whose drop covers
            // the entire media delay. Never allow more than a capture tick
            // of extra queue or count this interval as delivered.
            const auto ping_ms = sample.healthy_media_rtt_queue_ms.value_or(0);
            const bool draining_transition = !sample.reused_rtt_ack
                && std::uint64_t{ping_ms} + sample.media_queue_ms <= trial_.last_delivered_rtt_ms
                && sample.media_queue_ms <= std::uint64_t{trial_.initial_queue_ms} + frame_ms;
            const bool clearing_step = trial_.reduced_for_rtt && rtt_pressure
                && (ping_ms < trial_.last_delivered_rtt_ms
                    || (sample.reused_rtt_ack && ping_ms == trial_.last_delivered_rtt_ms))
                && (draining_transition
                    || sample.media_queue_ms <= std::uint64_t{trial_.initial_queue_ms} + kSubframeQueueJitterMs);
            const bool bounded_watch = trial_.baseline_fps <= kLowFpsRecoveryCeiling
                && ((rtt_watching && sample.network_stable && !sample.reused_rtt_ack) || clearing_step)
                && small_delay && fresh_matched && sample.healthy_media_rtt_queue_ms
                && ping_ms < kRttRecoverySevereMs && ping_ms <= 1000U / trial_.candidate_fps
                && playback_eligible && sample.presented_frames != 0 && sample.displayable_caught_up;
            const bool first_interval = trial_.reduced_for_rtt
                ? trial_.observed_rate_revision == 0 && sample.rate_revision != 0
                : trial_.elapsed_ms == sample.window_ms;
            const bool transition_watch = trial_.budget_trial && first_interval
                && sample.window_ms != 0 && within_deadline
                && (!sample.revision_consistent || !sample.transmitted_frames)
                && ((sample.network_stable && rtt_clear) || bounded_watch) && sample.native_send_queue_empty
                && (sample.media_queue_ms <= service_ms
                    || (trial_.baseline_fps <= kLowFpsRecoveryCeiling
                        && sample.media_queue_ms <= std::min(1000U / kBitrateFirstMinFps, service_ms + frame_ms)));
            const bool elevated = sample.media_queue_ms > std::uint64_t{trial_.initial_queue_ms} + frame_ms;
            // On a measured slow path a complete frame can occupy the link
            // for longer than a capture tick. Only tolerate that delay while
            // this rate is actually reaching the display and the queue levels off.
            const bool subframe = sample.media_queue_ms <= service_ms;
            const auto completed = std::min({sample.transmitted_frames.value_or(0),
                sample.decoded_frames, sample.presented_frames});
            // A completion can straddle adjacent one-second reports. This
            // allowance only defers rollback. Delivery credit stays exact.
            const bool elevated_rise = trial_.elevated_queue_ms != 0
                && sample.media_queue_ms > trial_.elevated_queue_ms;
            const bool bounded_rise = subframe
                && sample.media_queue_ms <= std::uint64_t{trial_.elevated_queue_min_ms} + kSubframeQueueJitterMs;
            const bool delayed_at_open = trial_.initial_queue_ms >= frame_ms
                || (subframe && trial_.initial_queue_ms > kSubframeQueueJitterMs);
            // The first clearing ACK still carries the pressure state
            // until hysteresis completes. Check actual delivery below
            // before allowing this one sample to survive.
            const bool clearing_ack = rtt_pressure && !sample.reused_rtt_ack
                && sample.healthy_media_rtt_queue_ms && ping_ms < kRttRecoveryClearBelowMs && small_delay;
            // At the end of a delivered window a first elevated sample
            // can straddle the half-period boundary. It cannot confirm:
            // watching_growth below still requires the queue to settle.
            const bool settling = rtt_clear && trial_.baseline_fps <= kLowFpsRecoveryCeiling
                && trial_.candidate_fps <= kClearLowFpsProbeCeiling && trial_.elevated_queue_ms == 0
                && sample.media_queue_ms <= service_ms / 2 + kSubframeQueueJitterMs
                && trial_.observed_rate_revision == sample.rate_revision
                && trial_.delivery.elapsed_ms + sample.window_ms >= kMinimumDecodeWindowMs
                && trial_.delivery.sustains(trial_.candidate_fps, kMinimumDecodeWindowMs / 2)
                && completed == sample.transmitted_frames && sample.displayable_caught_up;
            const bool paced_delivery = trial_.budget_trial && (delayed_at_open || small_delay || settling)
                && sample.network_stable && (rtt_clear || rtt_watching || clearing_ack)
                && sample.native_send_queue_empty
                && sample.revision_consistent && playback_eligible && valid_delivery_slice(sample)
                && completed != 0 && (completed + (subframe ? 1 : 0)) * 10000
                    >= std::uint64_t{trial_.candidate_fps} * sample.window_ms * 9
                && sample.media_queue_ms <= frame_ms + service_ms
                && (!elevated_rise || bounded_rise);
            const bool growing_queue = fresh_matched && elevated && !transition_watch && !paced_delivery;
            const bool watching_growth = elevated && (trial_.elevated_queue_ms == 0 || elevated_rise);
            // The last value identifies a plateau. The minimum prevents a
            // series of small increases from walking the allowance upwards.
            // A cross-revision interval has no send delta. Its queue is
            // bounded above, but cannot establish the new rate's slope.
            if (fresh_matched && !transition_watch) {
                trial_.elevated_queue_ms = elevated ? sample.media_queue_ms : 0;
                trial_.elevated_queue_min_ms = trial_.elevated_queue_min_ms == 0
                    ? trial_.elevated_queue_ms : std::min(trial_.elevated_queue_min_ms, trial_.elevated_queue_ms);
            }
            // A healthy, matched budget sample can survive a brief RTT rise.
            // Confirmation still waits for clear RTT within the original deadline.
            const bool healthy_rtt_watch = trial_.budget_trial && rtt_watching
                && fresh_matched && sample.network_stable
                && !sample.hard_pressure && !sample.trial_blocked && !growing_queue;
            auto& delivery = trial_.delivery;
            const bool eligible_slice = (rtt_clear || healthy_rtt_watch) && !playback_interrupted
                && playback_eligible && sample.revision_consistent && valid_delivery_slice(sample);
            // Neither confirmation nor a lower landing may splice samples
            // across a gap. The trial clock continues through the gap.
            if (trial_.observed_rate_revision != sample.rate_revision) {
                trial_.last_delivered_rtt_ms = 0;
            }
            if (!eligible_slice || trial_.observed_rate_revision != sample.rate_revision) {
                delivery = {};
                trial_.sliding = {};
                trial_.observed_rate_revision = sample.rate_revision;
            }
            if (within_deadline && eligible_slice) {
                delivery.observe(sample);
                trial_.sliding.observe(sample);
            }
            const bool clear_feedback = eligible_slice && rtt_clear && fresh_matched
                && (fresh_trial || sample.network_stable);
            const bool confirmation_eligible = within_deadline && clear_feedback && !watching_growth;
            auto required_millifps = trial_.baseline_millifps + kMinimumTrialGainMillifps;
            if (trial_.budget_trial) {
                // A 24+ FPS budget trial requires 24.0 FPS actual delivered playback;
                // lower budget jumps require at least 90% of the proposed cadence.
                required_millifps = std::max<std::uint64_t>(required_millifps,
                    trial_.candidate_fps >= 24 ? 24000ULL : trial_.candidate_fps * 900ULL);
            }
            const auto tail = trial_.sliding.tail_window(kMinimumDecodeWindowMs);
            const auto& evidence = tail.elapsed_ms >= kMinimumDecodeWindowMs ? tail : delivery;
            const auto required_gain = required_millifps * evidence.elapsed_ms;
            const bool sender_exercised_trial = evidence.elapsed_ms >= kMinimumDecodeWindowMs
                && evidence.sent * 1000000 >= required_gain;
            const bool delivery_improved = sender_exercised_trial && evidence.tracks_sender()
                && evidence.delivered() * 1000000 >= required_gain;
            const bool confirmed = confirmation_eligible && delivery_improved;
            const std::uint32_t tail_delivered_fps = evidence.elapsed_ms >= kMinimumDecodeWindowMs
                ? static_cast<std::uint32_t>(evidence.delivered() * 1000 / evidence.elapsed_ms)
                : 0;
            const bool current_sample_delivered = sample.transmitted_frames.value_or(0) != 0
                && sample.decoded_frames != 0 && sample.presented_frames != 0
                && sample.window_ms != 0 && sample.window_ms <= 10000;
            // At low cadence a Ping can wait behind one serialized frame.
            // Allow one conflicting observation, plus the clearing ACK
            // during hysteresis. Pressure breaks delivery continuity above.
            const bool delivered_during_delay = (rtt_pressure || rtt_watching) && trial_.budget_trial
                && trial_.candidate_fps <= kClearLowFpsProbeCeiling && within_deadline
                && sample.healthy_media_rtt_queue_ms && !sample.reused_rtt_ack
                && fresh_matched && sample.native_send_queue_empty && ping_ms < kRttRecoverySevereMs
                && sample.media_queue_ms <= service_ms / 2 && sample.displayable_caught_up
                && playback_eligible && sample.revision_consistent && valid_delivery_slice(sample)
                && completed == *sample.transmitted_frames && current_sample_delivered;
            const auto rate_threshold = std::uint64_t{trial_.candidate_fps} * sample.window_ms * 9;
            const bool fully_delivered = delivered_during_delay && completed * 10000 >= rate_threshold;
            // A send can fall on the preceding counter boundary. Both
            // receiver counters must cover the missing frame. This only
            // buys the first deferral, never delivery credit or a reduction.
            const bool boundary_delivery = intermediate_rate && delivered_during_delay
                && !trial_.deferred_rtt_pressure && (completed + 1) * 10000 >= rate_threshold
                && sample.decoded_frames > completed && sample.presented_frames > completed;
            const bool rtt_within_frame = rtt_pressure && (fully_delivered || boundary_delivery)
                && ping_ms <= 1000U / trial_.candidate_fps
                && (!trial_.deferred_rtt_pressure || ping_ms < kRttRecoveryClearBelowMs);
            // Reduce load on a plateau only if the lower trial still
            // clears the low-rate band. Bound the queue by a quarter
            // of the actual candidate period, including at 6–7 FPS.
            const auto reduced_fps = trial_.candidate_fps * 3 / 4;
            const bool plateau = trial_.deferred_rtt_pressure && trial_.last_delivered_rtt_ms != 0
                && reduced_fps > kLowFpsRecoveryCeiling && sample.media_queue_ms <= 250U / trial_.candidate_fps
                && ping_ms <= trial_.last_delivered_rtt_ms + kSubframeQueueJitterMs;
            const bool reduce_trial = fully_delivered && rtt_pressure && !rtt_within_frame
                && !trial_.reduced_for_rtt && trial_.baseline_fps <= kLowFpsRecoveryCeiling
                && reduced_fps > trial_.baseline_fps && (ping_ms < trial_.last_delivered_rtt_ms || plateau)
                && ping_ms * reduced_fps <= 1000
                && trial_.elapsed_ms + kMinimumDecodeWindowMs <= kFrameRateTrialDeadlineMs;
            trial_.last_delivered_rtt_ms = delivered_during_delay && (completed + 1) * 10000 >= rate_threshold
                ? ping_ms : 0;
            const bool healthy_landing_eligible = trial_.budget_trial && !confirmed
                && confirmation_eligible && current_sample_delivered && !playback_interrupted
                && !sample.hard_pressure && !sample.trial_blocked
                && !growing_queue && !rtt_pressure
                && evidence.elapsed_ms >= kMinimumDecodeWindowMs
                && (delivery.elapsed_ms >= kHealthyLandingWindowMs
                    || trial_.elapsed_ms >= kFrameRateTrialDeadlineMs)
                && evidence.tracks_sender()
                && tail_delivered_fps > trial_.baseline_fps
                && tail_delivered_fps * 2 >= trial_.candidate_fps;
            if (playback_interrupted) {
                decision.trial_rollback = FrameRateTrialRollback::kPlaybackInterrupted;
            } else if (sample.hard_pressure || sample.trial_blocked) {
                decision.trial_rollback = FrameRateTrialRollback::kTransportPressure;
            } else if (growing_queue) {
                decision.trial_rollback = FrameRateTrialRollback::kQueueGrowth;
            } else if (reduce_trial) {
                trial_.change_candidate(reduced_fps, sample.media_queue_ms, true);
                trial_.last_delivered_rtt_ms = ping_ms;
                decision.target_fps = reduced_fps;
                decision.target_changed = true;
                decision.decrease_total = ++decrease_total_;
                decision.trial_active = true;
                return decision;
            } else if (rtt_pressure && !rtt_within_frame && !(transition_watch && clearing_step)) {
                decision.trial_rollback = FrameRateTrialRollback::kRttPressure;
            } else if (!confirmed && !healthy_landing_eligible
                       && trial_.elapsed_ms >= kFrameRateTrialDeadlineMs) {
                if (sender_exercised_trial && !delivery_improved) {
                    decision.trial_rollback = FrameRateTrialRollback::kConfirmationTimeout;
                } else if (trial_.budget_trial && clear_feedback && !sender_exercised_trial
                    && evidence.elapsed_ms >= kMinimumDecodeWindowMs
                    && evidence.sent != 0 && evidence.tracks_sender()) {
                    decision.trial_rollback = FrameRateTrialRollback::kSenderUnderfilled;
                } else {
                    decision.trial_rollback = FrameRateTrialRollback::kInsufficientEvidence;
                }
            }
            if (decision.trial_rollback != FrameRateTrialRollback::kNone) {
                decision.target_changed = true;
                decision.target_fps = trial_.baseline_fps;
                decision.decrease_total = ++decrease_total_;
                const bool network_pressure_rollback =
                    decision.trial_rollback == FrameRateTrialRollback::kTransportPressure
                    || decision.trial_rollback == FrameRateTrialRollback::kQueueGrowth
                    || decision.trial_rollback == FrameRateTrialRollback::kRttPressure;
                // Expiry after an RTT reduction does not erase the pressure
                // that caused it. Retest at most the reduced rate on the
                // same path. A new pressure event still cuts it further.
                const bool expired_reduction = trial_.reduced_for_rtt
                    && decision.trial_rollback == FrameRateTrialRollback::kInsufficientEvidence;
                if (trial_.budget_trial && (network_pressure_rollback || expired_reduction)) {
                    const auto recurrence_ceiling = expired_reduction
                        ? trial_.candidate_fps
                        : std::max<std::uint32_t>(1, (trial_.candidate_fps * 3) / 4);
                    congestion_ceiling_fps_ = congestion_ceiling_fps_ == 0
                        ? recurrence_ceiling : std::min(congestion_ceiling_fps_, recurrence_ceiling);
                    congestion_ceiling_source_revision_ = trial_.source_revision;
                    restore_guard_samples_ = 0;
                }
                const bool inconclusive = decision.trial_rollback == FrameRateTrialRollback::kInsufficientEvidence
                    || decision.trial_rollback == FrameRateTrialRollback::kSenderUnderfilled;
                // At the watch deadline, 36 frames in 6012 ms is a real
                // gain over 5 FPS even though integer division returns 5.
                // Keep only a retry ceiling. Never confirm on a watch.
                const bool watch_gain = healthy_rtt_watch && delivery_improved
                    && trial_.baseline_fps > kLowFpsRecoveryCeiling;
                if (trial_.budget_trial && !playback_interrupted
                    && (decision.trial_rollback == FrameRateTrialRollback::kConfirmationTimeout
                        || inconclusive)
                    && evidence.elapsed_ms >= kMinimumDecodeWindowMs
                    && (tail_delivered_fps > trial_.baseline_fps || watch_gain)) {
                    // A short train can fit while sustained playback cannot.
                    // Retest the intermediate rate the receiver actually delivered.
                    retry_delivery_fps_ = std::max(tail_delivered_fps, trial_.baseline_fps + 1);
                    retry_source_revision_ = trial_.source_revision;
                    trial_cooldown_ms_ = kInconclusiveRetryCooldownMs;
                } else if (trial_.baseline_fps <= kLowFpsRecoveryCeiling) {
                    if (!playback_interrupted) {
                        trial_cooldown_ms_ = kLowFpsRetryCooldownsMs[low_fps_retry_step_];
                        low_fps_retry_step_ = std::min(low_fps_retry_step_ + 1, kLowFpsRetryCooldownsMs.size() - 1);
                    }
                } else if (inconclusive && rtt_clear && !quick_retry_budget_fps_) {
                    trial_cooldown_ms_ = kInconclusiveRetryCooldownMs;
                    quick_retry_budget_fps_ = 0;
                } else {
                    trial_cooldown_ms_ = kLowFpsRetryCooldownsMs.back();
                }
                decision.retry_remaining_ms = trial_cooldown_ms_;
                if (network_pressure_rollback && trial_.budget_trial
                    && trial_cooldown_ms_ > kLowFpsRetryCooldownsMs.front()) {
                    failed_trial_fps_ = trial_.candidate_fps;
                    last_clear_trial_probe_generation_ = std::max(
                        last_clear_trial_probe_generation_, sample.clear_probe_generation);
                }
            } else if (healthy_landing_eligible) {
                // Path is healthy and tracking sender, just below the full
                // candidate target. Land at measured throughput without a 1 FPS
                // cliff rollback or penalty cooldown.
                const auto landed_fps = std::min(tail_delivered_fps, trial_.candidate_fps);
                decision.target_fps = landed_fps;
                decision.target_changed = decision.target_fps != sample.current_target_fps;
                decision.trial_confirmed = true;
                decision.trial_landed = true;
                retry_delivery_fps_ = 0;
                low_fps_retry_step_ = 0;
                quick_retry_budget_fps_.reset();
                trial_cooldown_ms_ = 0;
                restore_guard_samples_ = kRestoreGuardSamples;
                congestion_ceiling_source_revision_ = trial_.source_revision;
            } else if (!confirmed) {
                trial_.deferred_rtt_pressure |= rtt_within_frame;
                DeliveryWindow current_delivery;
                current_delivery.observe(sample);
                // Finish a working intermediate trial before a modest step.
                // Otherwise congestion on that step can discard nearly five
                // seconds of delivery and take us all the way back to 1 FPS.
                // A stale 2 FPS ceiling can survive the entire deep cap.
                // With no residual delay, compare independent trains in
                // whole frames at the current wire cost. A small kbps drop
                // must not cost even one frame of usable capacity.
                bool corroborated = trial_.clipped_clear_probe
                    && sample.probed_budget_kbps >= last_trial_budget_kbps_;
                if (trial_.clipped_clear_probe && !corroborated && fresh_clear_probe
                    && sample.media_queue_ms == 0 && sample.wire_bytes_per_frame != 0) {
                    const auto cost = sample.wire_bytes_per_frame;
                    const auto previous = std::uint64_t{last_trial_budget_kbps_} * 125 / cost;
                    const auto current = std::uint64_t{sample.probed_budget_kbps} * 125 / cost;
                    corroborated = current == previous && current >= measured_candidate;
                }
                // A drained path can already be delivering the first
                // interactive step. A new train with a quarter in reserve
                // can test the next milestone without waiting for expiry.
                const bool needs_drain = intermediate_rate || trial_.candidate_fps >= kBitrateFirstMinFps;
                const bool interactive_recovery = (needs_drain || corroborated)
                    && trial_.candidate_fps < kFirstRecoveryMilestoneFps
                    && std::uint64_t{measured_candidate} * 3 / 4 >= kFirstRecoveryMilestoneFps
                    && sample.media_queue_ms <= kSubframeQueueJitterMs
                    && delivery.sustains(trial_.candidate_fps, 1500);
                const bool reaches_recovery_milestone = interactive_recovery
                    || (!needs_drain && measured_candidate >= kFirstRecoveryMilestoneFps
                        && (low_fps_retry_step_ == 0 || (low_fps_retry_step_ == 1
                            && std::uint64_t{measured_candidate} * 3 / 4 >= kFirstRecoveryMilestoneFps)))
                    || (trial_.candidate_fps < 24 && measured_candidate >= 24);
                if (trial_.budget_trial && !trial_.reduced_for_rtt && fresh_clear_probe && reaches_recovery_milestone
                    && sample.media_queue_ms <= frame_ms
                    && playback_eligible && sample.revision_consistent && current_sample_delivered
                    && current_delivery.tracks_sender() && sample.displayable_caught_up) {
                    // The lower trial remains provisional. Only delivery at
                    // the replacement cadence can confirm it.
                    trial_.change_candidate(measured_candidate, sample.media_queue_ms, false);
                    last_trial_budget_fps_ = sample.probed_target_fps;
                    last_trial_budget_kbps_ = sample.probed_budget_kbps;
                    last_clear_trial_probe_generation_ = sample.clear_probe_generation;
                    decision.target_fps = measured_candidate;
                    decision.target_changed = true;
                    decision.increase_total = ++increase_total_;
                }
                decision.trial_active = true;
                decision.congestion_ceiling_fps = congestion_ceiling_fps_;
                return decision;
            } else {
                decision.trial_confirmed = true;
                retry_delivery_fps_ = 0;
                low_fps_retry_step_ = 0;
                quick_retry_budget_fps_.reset();
                if (trial_.budget_trial) {
                    restore_guard_samples_ = kRestoreGuardSamples;
                    congestion_ceiling_source_revision_ = trial_.source_revision;
                }
            }
            if (decision.trial_confirmed && trial_.budget_trial
                && decision.target_fps > congestion_ceiling_fps_) {
                congestion_ceiling_fps_ = 0;
            }
            decision.trial_observed_ms = evidence.elapsed_ms;
            decision.trial_sent_frames = evidence.sent;
            decision.trial_delivered_frames = evidence.delivered();
            decision.trial_baseline_millifps = trial_.baseline_millifps;
            decision.congestion_ceiling_fps = congestion_ceiling_fps_;
        }
        trial_ = {};
        decode_window_ = {};
        healthy_ms_ = stable_windows_ = 0;
        return decision;
    }
    if (sample.source_revision != congestion_ceiling_source_revision_ || sample.playback_interrupted) {
        congestion_ceiling_fps_ = 0;
        restore_guard_samples_ = 0;
    }
    bool ceiling_reduced_this_tick = false;
    if (restore_guard_samples_ > 0 && (sample.hard_pressure || rtt_pressure)) {
        congestion_ceiling_fps_ = std::max<std::uint32_t>(1, (decision.target_fps * 3) / 4);
        congestion_ceiling_source_revision_ = sample.source_revision;
        restore_guard_samples_ = 0;
        ceiling_reduced_this_tick = true;
        decision.congestion_ceiling_fps = congestion_ceiling_fps_;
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
        decode_window_.reset_playback();
        return decision;
    }
    auto& window = decode_window_;
    window.elapsed_ms += sample.window_ms;
    window.reassembled += sample.reassembled_frames;
    window.decoded += sample.decoded_frames;
    const bool low_fps = decision.target_fps <= kLowFpsRecoveryCeiling;
    const bool clean_playback = rtt_clear && fresh_matched && sample.network_stable
        && !sample.hard_pressure && !sample.trial_blocked && sample.native_send_queue_empty
        && sample.displayable_caught_up && valid_delivery_slice(sample);
    if (failed_trial_fps_ != 0 && !clean_playback) {
        window.reset_playback();
    } else if (rtt_clear) {
        window.delivery.observe(sample);
    }
    // Several missing presentations during loss can poison the entire
    // 30-second decode window at 1 FPS. Only a complete healthy tail and a
    // fresh probe can replace that baseline for a reversible trial.
    auto opening_delivery = window.delivery;
    if (low_fps && clean_playback && sample.presentation_feedback_available) {
        window.recent_playback.observe(sample);
        if (fresh_clear_probe && !opening_delivery.tracks_sender()) {
            const auto recent = window.recent_playback.tail_window(kMinimumDecodeWindowMs);
            if (recent.sustains(decision.target_fps, kMinimumDecodeWindowMs)) {
                opening_delivery = recent;
            }
        }
    } else {
        window.recent_playback.count = 0;
    }
    if (sample.decoded_frames != 0 && window.progress_samples < kDecodeProgressSamplesPerWindow) {
        ++window.progress_samples;
    }
    if (sample.displayable_caught_up) pressure_windows_ = 0;
    const bool trial_eligible = fresh_trial && !sample.trial_blocked && sample.presented_frames != 0;
    const bool stable_increase = sample.network_stable && (!sample.presentation_feedback_available
        || (fresh_matched && !sample.trial_blocked && sample.presented_frames != 0));
    const bool healthy_for_increase = rtt_clear && (stable_increase || trial_eligible)
        && (!low_fps || sample.native_send_queue_empty);
    if (restore_guard_samples_ > 0 && fresh_matched && healthy_for_increase && !sample.hard_pressure) {
        --restore_guard_samples_;
    }
    const bool may_increase = trial_cooldown_ms_ == 0 && healthy_for_increase;
    const bool budget_mode = sample.wire_bytes_per_frame != 0 && sample.presentation_feedback_available;
    if (sample.source_revision != retry_source_revision_ || sample.playback_interrupted) {
        retry_delivery_fps_ = 0;
    }
    auto probed_fps = measured_candidate;
    if (!fresh_clear_probe && congestion_ceiling_fps_ != 0
        && congestion_ceiling_source_revision_ == sample.source_revision) {
        probed_fps = std::min(probed_fps, congestion_ceiling_fps_);
    }
    if (retry_delivery_fps_ > decision.target_fps) {
        probed_fps = std::min(probed_fps, retry_delivery_fps_);
    }
    // A new clear-path measurement can exercise one intermediate rate
    // during a long cooldown. A repeat attempt needs a larger measurement
    // or a strictly lower candidate. The original fallback stays in force.
    // A failed retry needs a full healthy window and new path evidence.
    // An adjacent failure has no smaller integer step. A large jump
    // requires that the original budget itself was low.
    const auto reserved_fps = static_cast<std::uint32_t>(std::uint64_t{probed_fps} * 3 / 4);
    const bool new_range = low_fps && failed_trial_fps_ == decision.target_fps + 1
        && !quick_retry_budget_fps_ && last_trial_budget_fps_ >= failed_trial_fps_
        && last_trial_budget_fps_ <= kLowFpsRecoveryCeiling
        && reserved_fps >= kFirstRecoveryMilestoneFps && sample.media_queue_ms <= 1000U / reserved_fps;
    // A stronger train can justify a lower retry too. Requiring half the
    // new estimate to exceed the failed rate excluded safe smaller steps.
    const auto half_budget = probed_fps / 2;
    const bool stronger_probe = quick_retry_budget_fps_.value_or(0) != 0
        && probed_fps > *quick_retry_budget_fps_
        && (low_fps ? probed_fps >= kFirstRecoveryMilestoneFps && probed_fps > failed_trial_fps_
                    : half_budget > decision.target_fps
                        && (half_budget > failed_trial_fps_ || failed_trial_fps_ > decision.target_fps + 1))
        && window.delivery.elapsed_ms >= kMinimumDecodeWindowMs
        && sample.media_queue_ms <= kSubframeQueueJitterMs;
    // An unsustainable peak can exceed every subsequent measurement.
    // Require two distinct clear trains. An adjacent retry additionally
    // needs more measured bandwidth than the failed trial. Above 3 FPS
    // require a drained path and a quarter in reserve on both trains.
    std::uint32_t paired_step = 0;
    if (decision.target_fps < kFirstRecoveryMilestoneFps && failed_trial_fps_ > decision.target_fps
        && quick_retry_budget_fps_.value_or(0) != 0
        && clean_playback && fresh_clear_probe && sample.probed_target_fps != 0) {
        if (window.retry_probe_generation == 0) {
            window.retry_probe_generation = sample.clear_probe_generation;
            window.retry_probe_fps = sample.probed_target_fps;
        } else if (sample.clear_probe_generation > window.retry_probe_generation
            && window.delivery.sustains(decision.target_fps, kMinimumDecodeWindowMs)
            && sample.media_queue_ms <= (low_fps ? 500U / kBitrateFirstMinFps : kSubframeQueueJitterMs)) {
            const auto pair = std::min(window.retry_probe_fps, sample.probed_target_fps);
            if (failed_trial_fps_ > decision.target_fps + 1) {
                paired_step = std::min({probed_fps, failed_trial_fps_ - 1, pair / 2});
            } else if (std::uint64_t{pair} * (low_fps ? 2 : 3) / 4 >= failed_trial_fps_
                && probed_fps >= failed_trial_fps_
                && last_trial_budget_kbps_ != 0 && sample.probed_budget_kbps > last_trial_budget_kbps_) {
                paired_step = failed_trial_fps_;
            }
        }
    }
    const auto paced_bytes_per_second = std::uint64_t{sample.probed_budget_kbps} * 125 * 100
        / kMediaPacingFloorHeadroomPercent;
    const bool paced = std::uint64_t{probed_fps} * sample.wire_bytes_per_frame <= paced_bytes_per_second;
    // With a confirmed intermediate rate the probe may fund just one
    // additional frame. Try it once only if below the failed step.
    const bool smaller_adjacent = !low_fps && decision.target_fps < kFirstRecoveryMilestoneFps
        && !quick_retry_budget_fps_ && probed_fps == decision.target_fps + 1
        && failed_trial_fps_ > probed_fps && paced && clean_playback
        && sample.media_queue_ms <= 250U / std::max(kBitrateFirstMinFps, probed_fps)
        && window.delivery.sustains(decision.target_fps, kMinimumDecodeWindowMs);
    const bool single_step = smaller_adjacent
        || ((new_range || failed_trial_fps_ > decision.target_fps + (low_fps ? 1U : 0U))
            && (!quick_retry_budget_fps_ || stronger_probe) && probed_fps > decision.target_fps + 1);
    const bool intermediate = (single_step || paired_step > decision.target_fps)
        && trial_cooldown_ms_ != 0 && fresh_clear_probe && healthy_for_increase
        && sample.displayable_caught_up && window.delivery.elapsed_ms >= 2000
        && sample.media_queue_ms <= 1000U / kBitrateFirstMinFps;
    if (intermediate) {
        const auto half_step = decision.target_fps + std::max(1U, (probed_fps - decision.target_fps) / 2);
        if (new_range) {
            probed_fps = reserved_fps;
        } else if (stronger_probe && single_step) {
            probed_fps = low_fps || half_budget == failed_trial_fps_
                ? std::min(half_budget, failed_trial_fps_ - 1) : half_budget;
        } else if (paired_step > decision.target_fps) {
            probed_fps = paired_step;
        } else {
            probed_fps = std::min(half_step, failed_trial_fps_ - (low_fps ? 1U : 0U));
        }
    } else if (low_fps && low_fps_retry_step_ == 0 && sample.probed_budget_kbps != 0
        && probed_fps > kLowFpsRecoveryCeiling + 1
        && (sample.media_queue_ms > kSubframeQueueJitterMs || (!paced && probed_fps < kFirstRecoveryMilestoneFps))) {
        // A short train can fit between sparse frames even when the link
        // cannot sustain that cadence. Test the backed-off rate first so
        // five seconds of real delivery can establish a useful fallback.
        // Preserve the original measurement below for retry comparisons.
        probed_fps = std::max(kLowFpsRecoveryCeiling + 1, reserved_fps);
    }
    if (budget_mode && (may_increase || intermediate) && fresh_matched && probed_fps > decision.target_fps
        && !sample.hard_pressure && opening_delivery.elapsed_ms >= 1000
        && opening_delivery.tracks_sender() && opening_delivery.delivered() != 0
        && (sample.displayable_caught_up || window.decoded + 1 >= window.reassembled)) {
        last_trial_budget_fps_ = sample.probed_target_fps;
        last_trial_budget_kbps_ = sample.probed_budget_kbps;
        trial_ = {
            .baseline_fps = decision.target_fps,
            .candidate_fps = probed_fps,
            .budget_trial = true,
            .clipped_clear_probe = low_fps_retry_step_ >= 2 && may_increase && fresh_clear_probe
                && probed_fps <= kLowFpsRecoveryCeiling && probed_fps == congestion_ceiling_fps_
                && sample.probed_target_fps >= kFirstRecoveryMilestoneFps && sample.probed_budget_kbps != 0,
            .initial_queue_ms = sample.media_queue_ms,
            .source_revision = sample.source_revision,
            .baseline_millifps = opening_delivery.delivered() * 1000000 / opening_delivery.elapsed_ms,
            .elapsed_ms = 0,
            .observed_rate_revision = 0,
            .delivery = {},
            .sliding = {},
        };
        decision.target_fps = probed_fps;
        if (intermediate) {
            decision.intermediate_retry = true;
            decision.retry_remaining_ms = 0;
            trial_cooldown_ms_ = 0;
            failed_trial_fps_ = 0;
            quick_retry_budget_fps_ = sample.probed_target_fps;
        } else if (quick_retry_budget_fps_.value_or(0) != 0) {
            // A normal trial after serving the full cooldown starts a
            // new attempt. Never carry an older train's peak into it.
            quick_retry_budget_fps_.reset();
        }
        if (fresh_clear_probe) {
            last_clear_trial_probe_generation_ = sample.clear_probe_generation;
        }
        decision.target_changed = true;
        decision.trial_active = true;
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
        std::uint32_t maximum_target_fps = std::max<std::uint32_t>(
            1,
            sample.maximum_target_fps);
        if (congestion_ceiling_fps_ != 0
            && congestion_ceiling_source_revision_ == sample.source_revision) {
            maximum_target_fps = std::min(maximum_target_fps, congestion_ceiling_fps_);
        }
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
                    .budget_trial = false,
                    .initial_queue_ms = sample.media_queue_ms,
                    .source_revision = sample.source_revision,
                    .baseline_millifps = delivery.delivered() * 1000000 / delivery.elapsed_ms,
                    .elapsed_ms = 0,
                    .observed_rate_revision = 0,
                    .delivery = {},
                    .sliding = {},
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
    if (!ceiling_reduced_this_tick && decision.stable && !decision.pressure
        && !sample.hard_pressure && rtt_clear && sample.network_stable
        && !sample.trial_blocked && restore_guard_samples_ == 0
        && decision.target_fps >= congestion_ceiling_fps_) {
        congestion_ceiling_fps_ = 0;
    }
    if (decision.pressure || decision.target_changed || expired) {
        window = {};
    }

    decision.pressure_windows = pressure_windows_;
    decision.stable_windows = stable_windows_;
    decision.decrease_total = decrease_total_;
    decision.increase_total = increase_total_;
    decision.trial_active = trial_.baseline_fps != 0;
    decision.congestion_ceiling_fps = congestion_ceiling_fps_;
    return decision;
}

void ReceiverDecodeCapacityController::reset() {
    std::lock_guard lock(mutex_);
    trial_ = {};
    retry_delivery_fps_ = 0;
    retry_source_revision_ = 0;
    congestion_ceiling_fps_ = 0;
    congestion_ceiling_source_revision_ = 0;
    restore_guard_samples_ = 0;
    trial_cooldown_ms_ = last_trial_feedback_id_ = 0;
    failed_trial_fps_ = 0;
    last_trial_budget_fps_ = 0;
    last_trial_budget_kbps_ = 0;
    last_clear_trial_probe_generation_ = 0;
    low_fps_retry_step_ = 0;
    quick_retry_budget_fps_.reset();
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

AdaptiveStreamTargetDecision resolve_adaptive_stream_targets(
    const AdaptiveStreamTargetInput& input) {
    AdaptiveStreamTargetDecision result;
    const std::uint32_t current_fps = std::max(1U, input.current_fps);
    const std::uint32_t raw_fps = select_stream_target_fps(
        current_fps, input.encoder_pressure, input.network, input.capacity);
    result.target_fps = raw_fps;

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
    const bool receiver_decode_cut = input.capacity.target_changed
        && input.capacity.target_fps < current_fps
        && input.capacity.trial_rollback == FrameRateTrialRollback::kNone;
    const bool trial_rolled_back = input.capacity.trial_rollback != FrameRateTrialRollback::kNone;
    const bool network_cut = input.network.budget_cut || input.network.reduce_fps || input.network.backoff;

    if (network_cut && !input.encoder_pressure) {
        // Use a fresh cut budget when present; otherwise use the current
        // drained pacing rate rather than a stale media_budget_kbps from an
        // earlier episode.
        std::uint32_t cut_budget = input.network.pacing_bitrate_kbps;
        if (input.network.budget_cut && input.network.media_budget_kbps != 0) {
            cut_budget = cut_budget != 0
                ? std::min(cut_budget, input.network.media_budget_kbps)
                : input.network.media_budget_kbps;
        }
        if (cut_budget != 0 && cut_budget < current_bitrate) {
            desired_bitrate = std::clamp(cut_budget, floor_kbps, ceiling_kbps);
        } else if (input.network.reduce_fps && can_reduce_bitrate) {
            const std::uint32_t scale_percent =
                input.network.pressure == MediaNetworkPressure::kSevere ? 60U : 80U;
            desired_bitrate = std::clamp(
                static_cast<std::uint32_t>((static_cast<std::uint64_t>(current_bitrate) * scale_percent) / 100ULL),
                floor_kbps,
                ceiling_kbps);
        }
        // Hold a responsive FPS floor only while bitrate actively absorbs
        // congestion above the interactive floor, receiver decode is healthy,
        // and no cadence trial is rolling back on this tick.
        if (can_reduce_bitrate && !receiver_decode_cut && !trial_rolled_back
            && (cut_budget == 0 || cut_budget >= floor_kbps)
            && desired_bitrate < current_bitrate) {
            const std::uint32_t fps_floor = std::min(current_fps, kBitrateFirstMinFps);
            result.target_fps = std::max(raw_fps, fps_floor);
            result.bitrate_first_active = true;
        }
    } else if (!network_cut && !input.encoder_pressure) {
        // Only raise bitrate from explicit probe/confirmation evidence or a
        // sustained healthy relief window, never from demand_floor_restored
        // pacing_bitrate_kbps (which includes a 1.25x headroom floor and would
        // otherwise compound every tick).
        if (input.network.budget_probed && input.network.media_budget_kbps != 0) {
            desired_bitrate = std::max(
                current_bitrate,
                std::clamp(input.network.media_budget_kbps, floor_kbps, ceiling_kbps));
        } else if (input.capacity.trial_confirmed
                   && input.network.pressure == MediaNetworkPressure::kStable
                   && input.network.media_budget_kbps != 0) {
            const std::uint32_t confirmed_budget = input.network.pacing_bitrate_kbps != 0
                ? std::min(input.network.media_budget_kbps, input.network.pacing_bitrate_kbps)
                : input.network.media_budget_kbps;
            desired_bitrate = std::max(
                current_bitrate,
                std::clamp(confirmed_budget, floor_kbps, ceiling_kbps));
        } else if (current_bitrate < ceiling_kbps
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
                   && !input.capacity.trial_active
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
