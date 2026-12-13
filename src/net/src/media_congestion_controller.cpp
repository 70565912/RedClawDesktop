#include "redclaw/net/video_frame_transport.h"
#include "media_transport_limits.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace redclaw::net {
namespace {
std::uint32_t rate_kbps(double value) {
    return static_cast<std::uint32_t>(std::clamp(value, 1.0,
        static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
}
constexpr std::size_t kPacketBytes = 16 * 1024;
// After a network-evidence drain the cap stays drained at least this long
// before the demand floor is restored, so a genuinely slower path is not
// re-flooded every tick.
constexpr std::uint64_t kPacingFloorHoldMs = 2000;
// The media and reliable control channels share one underlying UDP path.
// Under sustained transport stalls, limit media below the degraded-link
// envelope so new control and ICE traffic does not join the old media queue.
constexpr std::uint32_t kControlProtectionRateKbps = 128;
constexpr std::uint32_t kControlProtectionFeedbackStallMs = 750;
constexpr std::uint32_t kLowFps = 3;
constexpr auto kSpacedBurstKbps = kAdaptiveStreamBitrateFloorKbps * kMediaPacingFloorHeadroomPercent / 100;
constexpr std::uint64_t kBudgetProbeFreshMs = 5000;
constexpr std::uint64_t kDrainObservationWindowMs = 3000;
constexpr std::uint64_t kDrainMinimumSpanMs = 250;
constexpr std::uint64_t kDrainMinimumDropMs = 12;
constexpr std::uint64_t kDrainQueueJitterMs = 8;
constexpr std::uint64_t kDrainMaxFeedbackAgeMs = 1250;
constexpr std::size_t kDrainingProbeFlightBytes = 2 * kPacketBytes;
constexpr std::uint64_t kInteractiveFrameUs = 1000000ULL / kBitrateFirstMinFps;

std::uint32_t frame_rate_for_budget(std::uint32_t kbps, std::uint32_t wire_bytes) {
    if (kbps == 0 || wire_bytes == 0) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(
        std::uint64_t{kbps} * 125 / wire_bytes, 1, UINT32_MAX));
}

std::uint32_t cadence_probe_ceiling(
    std::uint64_t current_fps,
    std::uint32_t maximum_fps,
    bool queue_draining,
    bool deep_cap_recovery) {
    // Preserve a fast first step on a clear path. A queue that is still draining
    // allows only a small step until the sender sees how playback responds.
    const auto step = queue_draining ? (current_fps + 3) / 4 : (current_fps + 1) / 2;
    auto ceiling = current_fps + std::max<std::uint64_t>(2, step);
    if (!queue_draining && deep_cap_recovery && current_fps < 12) {
        // A partially recovered path can still be limited by the old cap.
        // Measure the same bounded train at 5 FPS as at 1 FPS.
        ceiling = 18;
    } else if (current_fps == 1 || (!queue_draining && current_fps <= kLowFps)) {
        // Measure the first recovery budget while the old queue drains. Its
        // higher cadence is eligible only after the queue is clear.
        ceiling = kClearLowFpsProbeCeiling;
    } else if (!queue_draining && deep_cap_recovery && current_fps >= 12 && current_fps < 24) {
        ceiling = std::max<std::uint64_t>(28, ceiling);
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(maximum_fps, ceiling));
}

constexpr std::uint64_t kRttRecoveryFreshMs = 3000;
constexpr std::uint64_t kRttRecoveryWindowMs = 6000;
constexpr std::uint64_t kRttRecoveryMinimumSpanMs = 1000;
constexpr std::uint64_t kRttRecoveryMinimumPairMs = 250;
constexpr std::uint32_t kRttRecoveryPressureMs = 60;
constexpr double kRttRecoveryRisingMsPerSecond = 15.0;
}

std::string_view rtt_recovery_state_name(RttRecoveryState state) noexcept {
    switch (state) {
    case RttRecoveryState::kUnverified:
        return "unverified";
    case RttRecoveryState::kWatching:
        return "watching";
    case RttRecoveryState::kClear:
        return "clear";
    case RttRecoveryState::kPressure:
        return "pressure";
    }
    return "unverified";
}

std::uint32_t resolve_media_pacing_floor_kbps(
    std::uint32_t encoder_target_kbps, std::uint32_t encoder_max_kbps) {
    if (encoder_target_kbps == 0 && encoder_max_kbps == 0) return 0;
    const std::uint64_t headroom = static_cast<std::uint64_t>(encoder_target_kbps)
        * kMediaPacingFloorHeadroomPercent / 100;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(
        std::max<std::uint64_t>(headroom, encoder_max_kbps),
        std::numeric_limits<std::uint32_t>::max()));
}

MediaCongestionDecision MediaCongestionController::update(const MediaCongestionSample& sample) {
    std::lock_guard lock(mutex_);
    const bool queue_vote = sample.native_send_queue_blocked
        && (!latest_.native_send_queue_blocked
            || (sample.transport.feedback_fresh && sample.transport.feedback_sample_id > periodic_ack_id_)
            || (sample.rtt_fresh && sample.rtt_sample_id > periodic_rtt_id_));
    if (sample.rtt_fresh) periodic_rtt_id_ = std::max(periodic_rtt_id_, sample.rtt_sample_id);
    update_rtt_recovery_locked(sample);
    const bool source_changed = sample.source_revision != latest_.source_revision || sample.width != latest_.width
        || sample.height != latest_.height || sample.codec != latest_.codec;
    if (source_changed) {
        frame_wire_bytes_ = media_budget_kbps_ = 0;
        budget_probe_ack_ms_ = last_presentation_ms_ = 0;
        budget_cut_pending_ = false;
        last_budget_cut_ = {};
        deep_cap_recovery_ = false;
        if ((recovery_probe_.phase == MediaRecoveryProbePhase::kProbing
                || recovery_probe_.phase == MediaRecoveryProbePhase::kAwaitingClear)
            && recovery_probe_.cadence_probe_kbps != 0) {
            pacing_bitrate_kbps_ = recovery_probe_original_rate_;
            recovery_probe_.phase = MediaRecoveryProbePhase::kCancelled;
            recovery_probe_.stop = MediaProbeStop::kSourceChanged;
        }
    }
    if (!sample.cadence_probe_allowed || sample.rate_revision != latest_.rate_revision) {
        last_presentation_ms_ = 0;
    }
    if (sample.rate_revision != latest_.rate_revision || source_changed) {
        media_queue_drain_ = {};
        periodic_queue_ack_ms_ = 0;
    }
    if (sample.cadence_probe_allowed && sample.presentation_advanced) {
        last_presentation_ms_ = sample.now_steady_ms;
    }
    if (sample.source_revision != 0 && sample.mean_frame_wire_bytes != 0) {
        frame_wire_bytes_ = frame_wire_bytes_ == 0 ? sample.mean_frame_wire_bytes
            : static_cast<std::uint32_t>((3ULL * frame_wire_bytes_ + sample.mean_frame_wire_bytes + 3) / 4);
    }
    // The last callback may have belonged to the old source even when
    // the rate revision was unchanged. Consume its ID without seeding a slope.
    const bool periodic_queue_pressure = !source_changed && periodic_queue_pressure_locked(sample);
    if (sample.transport.feedback_fresh) {
        periodic_ack_id_ = std::max(periodic_ack_id_, sample.transport.feedback_sample_id);
    }
    latest_ = sample;
    return update_locked(latest_, queue_vote, true, periodic_queue_pressure);
}

MediaCongestionDecision MediaCongestionController::on_feedback(
    const MediaTransportEstimate& estimate, const MediaSendDemand& demand, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    decision_.rtt_recovery.state_changed = false;
    latest_.now_steady_ms = now_ms;
    latest_.transport = estimate;
    // A media ACK is not a new observation of the periodic native-send or
    // receiver-damage signal. Do not replay that edge at every ACK cadence.
    latest_.local_backpressure = false;
    const auto receiver_period = latest_.demand.receiver_frame_period_us;
    latest_.demand = demand;
    latest_.demand.receiver_frame_period_us = receiver_period;
    return update_locked(latest_, false, false, false);
}

void MediaCongestionController::update_rtt_recovery_locked(
    const MediaCongestionSample& sample) {
    auto& observation = decision_.rtt_recovery;
    const auto previous_state = observation.state;
    const auto now_ms = sample.now_steady_ms;
    const auto ack_ms = sample.rtt_ack_steady_ms;
    const bool new_ack = sample.rtt_fresh && sample.rtt_sample_id > last_recovery_rtt_sample_id_
        && ack_ms > last_recovery_rtt_ack_ms_ && ack_ms <= now_ms
        && now_ms - ack_ms <= kRttRecoveryFreshMs;
    const auto check_ms = new_ack ? ack_ms : now_ms;
    if (rtt_recovery_point_count_ != 0
        && check_ms > last_recovery_rtt_ack_ms_
        && check_ms - last_recovery_rtt_ack_ms_ > kRttRecoveryFreshMs) {
        // Keep the ACK watermark so an expired observation cannot be replayed.
        rtt_recovery_point_count_ = 0;
        observation = {};
    }

    auto first = rtt_recovery_points_.begin();
    auto end = first + rtt_recovery_point_count_;
    const auto oldest_ms = now_ms - std::min(now_ms, kRttRecoveryWindowMs);
    const auto oldest = std::find_if(first, end, [oldest_ms](const RttRecoveryPoint& point) {
        return point.ack_steady_ms >= oldest_ms;
    });
    if (oldest != first) {
        end = std::move(oldest, end, first);
    }
    if (new_ack) {
        if (end == rtt_recovery_points_.end()) {
            end = std::move(first + 1, end, first);
        }
        *end++ = {ack_ms, sample.rtt_queue_delay_ms};
        last_recovery_rtt_sample_id_ = sample.rtt_sample_id;
        last_recovery_rtt_ack_ms_ = ack_ms;
    }

    rtt_recovery_point_count_ = static_cast<std::size_t>(end - first);
    if (new_ack || observation.sample_count != rtt_recovery_point_count_) {
        observation.sample_count = rtt_recovery_point_count_;
        observation.trend_ms_per_second.reset();
        if (observation.sample_count >= 3
            && (end - 1)->ack_steady_ms - first->ack_steady_ms >= kRttRecoveryMinimumSpanMs) {
            // Pairwise slopes use the actual ACK times and resist an isolated spike.
            std::array<double, kRttRecoveryPointLimit * (kRttRecoveryPointLimit - 1) / 2> slopes{};
            auto slope_end = slopes.begin();
            for (auto earlier = first; earlier != end; ++earlier) {
                for (auto later = earlier + 1; later != end; ++later) {
                    const auto elapsed_ms = later->ack_steady_ms - earlier->ack_steady_ms;
                    if (elapsed_ms >= kRttRecoveryMinimumPairMs) {
                        const auto delay_change_ms =
                            static_cast<double>(later->queue_delay_ms) - earlier->queue_delay_ms;
                        *slope_end++ = delay_change_ms * 1000.0 / static_cast<double>(elapsed_ms);
                    }
                }
            }
            const auto slope_count = slope_end - slopes.begin();
            if (slope_count != 0) {
                std::sort(slopes.begin(), slope_end);
                observation.trend_ms_per_second =
                    (slopes[(slope_count - 1) / 2] + slopes[slope_count / 2]) / 2.0;
            }
        }
    }

    if (new_ack) {
        const auto queue_ms = sample.rtt_queue_delay_ms;
        const bool confirmed_pair = observation.sample_count >= 2;
        const auto previous_queue_ms = confirmed_pair ? (end - 2)->queue_delay_ms : 0;
        const bool two_elevated = confirmed_pair && previous_queue_ms >= kRttRecoveryClearBelowMs
            && queue_ms >= kRttRecoveryClearBelowMs;
        const bool sustained = two_elevated && previous_queue_ms >= kRttRecoveryPressureMs
            && queue_ms >= kRttRecoveryPressureMs;
        const bool rising = two_elevated
            && observation.trend_ms_per_second.value_or(0) >= kRttRecoveryRisingMsPerSecond;
        if (queue_ms >= kRttRecoverySevereMs || sustained || rising) {
            observation.state = RttRecoveryState::kPressure;
        } else if (confirmed_pair && previous_queue_ms < kRttRecoveryClearBelowMs
            && queue_ms < kRttRecoveryClearBelowMs) {
            observation.state = RttRecoveryState::kClear;
        } else if (observation.state != RttRecoveryState::kPressure) {
            observation.state = RttRecoveryState::kWatching;
        }
    }
    observation.state_changed = observation.state != previous_state;
}

void MediaCongestionController::observe_media_queue_locked(const MediaCongestionSample& sample) {
    const auto& feedback = sample.transport;
    auto& drain = media_queue_drain_;
    if (!feedback.feedback_fresh || feedback.loss_per_mille != 0
        || feedback.rate_revision != sample.rate_revision) {
        drain = {};
        return;
    }
    const auto ack_ms = feedback.last_feedback_host_us / 1000;
    if (feedback.matched_feedback_id == 0 || feedback.matched_feedback_id <= drain.feedback_id
        || ack_ms <= drain.last_ms || ack_ms > sample.now_steady_ms) {
        return;
    }
    // Keep the receiver's full queue estimate for the slope. The causal cap
    // still governs ordinary congestion votes.
    const auto queue_ms = std::uint64_t{feedback.queue_delay_ms} + feedback.bounded_queue_excess_ms;
    if (drain.feedback_id == 0 || ack_ms - drain.first_ms > kDrainObservationWindowMs
        || queue_ms > drain.last_queue_ms) {
        drain = {feedback.matched_feedback_id, ack_ms, ack_ms, queue_ms, queue_ms, 0};
        return;
    }
    if (queue_ms < drain.last_queue_ms) {
        drain.decreases = std::min(2U, drain.decreases + 1);
    }
    drain.feedback_id = feedback.matched_feedback_id;
    drain.last_ms = ack_ms;
    drain.last_queue_ms = queue_ms;
}

bool MediaCongestionController::periodic_queue_pressure_locked(const MediaCongestionSample& sample) {
    // A single-packet frame has no intra-frame delivery rate. Compare the
    // bounded queue at successive adaptation ticks, since individual ACK
    // callbacks can each see only a few milliseconds of a sustained rise.
    const auto& t = sample.transport;
    const auto ack_ms = t.last_feedback_host_us / 1000;
    if (!sample.media_channel_open || protecting_control_path_ || sample.demand.resource_limited
        || sample.demand.target_fps <= kLowFps || frame_wire_bytes_ == 0
        || !t.feedback_fresh || t.rate_revision != sample.rate_revision || t.loss_per_mille != 0
        || t.matched_feedback_id != t.feedback_sample_id || t.matched_feedback_id <= periodic_ack_id_
        || ack_ms == 0 || ack_ms > sample.now_steady_ms || sample.now_steady_ms - ack_ms > kDrainMaxFeedbackAgeMs) {
        periodic_queue_ack_ms_ = 0;
        return false;
    }
    const bool growth = t.application_limited && periodic_queue_ack_ms_ != 0
        && ack_ms > periodic_queue_ack_ms_ && ack_ms - periodic_queue_ack_ms_ <= kDrainMaxFeedbackAgeMs
        && periodic_queue_ms_ * 1000ULL > queue_allowance_us_
        && t.queue_delay_ms > std::uint64_t{periodic_queue_ms_} + kDrainQueueJitterMs;
    // A cadence change resets the slope. Below-offer packet delivery and
    // a new ping over allowance corroborate a severe matched queue.
    // Apply the ordinary measured drain once, even if the ACK callback has
    // already consumed the delivery sample.
    const bool surge = t.delivery_rate_valid && !t.application_limited && t.delivery_bitrate_kbps != 0
        && std::uint64_t{t.delivery_bitrate_kbps} * 125 < std::uint64_t{frame_wire_bytes_} * sample.demand.target_fps
        && sample.rtt_sample_id > last_rtt_sample_id_ && queue_allowance_us_ != 0
        && sample.rtt_queue_delay_ms * 1000ULL > queue_allowance_us_
        && t.queue_delay_ms >= kRttRecoverySevereMs
        && t.queue_delay_ms * 1000ULL > 2 * queue_allowance_us_;
    periodic_queue_ack_ms_ = ack_ms;
    periodic_queue_ms_ = t.queue_delay_ms;
    return (growth || surge) && sample.rtt_fresh && sample.rtt_queue_delay_ms >= kRttRecoveryPressureMs
        && sample.rtt_ack_steady_ms == last_recovery_rtt_ack_ms_ && sample.rtt_sample_id == last_recovery_rtt_sample_id_
        && last_recovery_rtt_ack_ms_ != 0 && sample.now_steady_ms >= last_recovery_rtt_ack_ms_
        && sample.now_steady_ms - last_recovery_rtt_ack_ms_ <= kRttRecoveryFreshMs;
}

bool MediaCongestionController::protected_probe_ready_locked(const MediaCongestionSample& sample) {
    // At 1 FPS the whole packet's serialization delay can exceed the old
    // 30 FPS allowance indefinitely. Require two separate observations
    // within the existing jitter bound before probing. This does not
    // grant capacity or count as a declining queue.
    const auto& t = sample.transport;
    // On a spaced frame, the last small fragment pays the full ACK latency.
    // A valid non-idle delivery span can also justify measuring capacity.
    // Neither observation grants a rate increase.
    const bool delivered_span = t.matched_packet_kbps != 0 && t.delivery_rate_valid && !t.application_limited
        && std::uint64_t{t.delivery_bitrate_kbps} * 90 >= kAdaptiveStreamBitrateFloorKbps * 100ULL;
    if (sample.demand.target_fps != 1 || !sample.cadence_probe_allowed
        || !sample.presentation_advanced || sample.demand.resource_limited
        || sample.recovery_budget_blocked || sample.local_backpressure || sample.native_send_queue_blocked
        || !sample.rtt_fresh || decision_.rtt_recovery.state != RttRecoveryState::kClear
        || sample.buffered_amount != 0 || t.in_flight_bytes > kPacketBytes
        || !t.feedback_fresh || t.feedback_age_ms > kDrainMaxFeedbackAgeMs || t.loss_per_mille != 0
        || t.matched_feedback_id == 0 || t.matched_feedback_id != t.feedback_sample_id
        || t.rate_revision != sample.rate_revision
        || (t.matched_packet_kbps < kAdaptiveStreamBitrateFloorKbps && !delivered_span)
        || (std::uint64_t{t.queue_delay_ms} + t.bounded_queue_excess_ms) * 1000 > kInteractiveFrameUs) {
        media_queue_drain_ = {};
        return false;
    }
    const auto previous = media_queue_drain_;
    observe_media_queue_locked(sample);
    const auto& current = media_queue_drain_;
    if (current.feedback_id <= previous.feedback_id || previous.feedback_id == 0) {
        return false;
    }
    const auto span = current.last_ms - previous.first_ms;
    return span >= kDrainMinimumSpanMs && span <= kDrainObservationWindowMs
        && current.last_queue_ms <= previous.last_queue_ms + kDrainQueueJitterMs;
}

MediaCongestionDecision MediaCongestionController::update_locked(
    const MediaCongestionSample& sample,
    bool native_queue_vote,
    bool periodic,
    bool periodic_queue_pressure) {
    auto& d = decision_;
    ++d.decision_revision;
    d.low_rate_burst_kbps = 0;
    d.probe = d.backoff = d.reduce_fps = d.isolated_loss = false;
    d.budget_cut = d.budget_probed = d.draining_probe_budget = false;
    d.clear_probe_budget = false;
    if (pacing_bitrate_kbps_ == 0) {
        if (sample.encoder_target_bitrate_kbps == 0) return d;
        d.cap_reason = "bootstrap_seed";
        // A bootstrap seed, never a measured capacity or a probing ceiling.
        pacing_bitrate_kbps_ = sample.encoder_target_bitrate_kbps;
        bootstrap_rate_kbps_ = pacing_bitrate_kbps_;
        confirmed_rate_kbps_ = pacing_bitrate_kbps_;
    }
    const auto& t = sample.transport;
    const bool new_feedback = t.feedback_fresh && t.feedback_sample_id != 0
        && t.feedback_sample_id > last_transport_feedback_sample_id_;
    const bool new_rtt = sample.rtt_fresh && sample.rtt_sample_id != 0
        && sample.rtt_sample_id > last_rtt_sample_id_;
    if (new_feedback) last_transport_feedback_sample_id_ = t.feedback_sample_id;
    if (new_rtt) {
        last_rtt_sample_id_ = sample.rtt_sample_id;
    }

    const std::uint64_t packet_us = (kPacketBytes * 8000ULL + pacing_bitrate_kbps_ - 1)
        / pacing_bitrate_kbps_;
    const std::uint64_t horizon = std::max<std::uint64_t>({packet_us, t.feedback_round_trip_us,
        t.feedback_interval_us + t.feedback_jitter_us,
        static_cast<std::uint64_t>(sample.smoothed_rtt_ms) * 1000ULL, 1ULL});
    const auto frame_us = sample.demand.target_fps == 0 ? packet_us
        : std::max<std::uint64_t>(1, 1000000ULL / sample.demand.target_fps);
    const auto noise_us = static_cast<std::uint64_t>(queue_noise_.quantile(0.95));
    if (queue_allowance_us_ == 0) queue_allowance_us_ = std::max(frame_us, packet_us);
    bool protected_probe = protecting_control_path_
        && recovery_probe_.phase == MediaRecoveryProbePhase::kProbing;
    const auto media_queue_us = t.feedback_fresh
        ? static_cast<std::uint64_t>(t.queue_delay_ms) * 1000ULL : 0;
    const auto rtt_queue_us = sample.rtt_fresh
        ? static_cast<std::uint64_t>(sample.rtt_queue_delay_ms) * 1000ULL : 0;
    const auto queue_us = std::max(media_queue_us, rtt_queue_us);
    if (periodic && sample.media_channel_open) {
        const bool feedback_stalled = !t.feedback_fresh && t.feedback_sample_id != 0
            && t.feedback_age_ms >= kControlProtectionFeedbackStallMs
            && t.expired_in_flight_packets > observed_expired_packets_;
        // Drain the queue before media ACKs expire at an interactive cadence.
        // At a low cadence, stall evidence distinguishes another failure from
        // a residual queue that the existing recovery probe can measure.
        const bool severe_ping_queue = new_rtt && sample.rtt_ack_steady_ms != 0
            && sample.demand.target_fps > kLowFps
            && sample.rtt_queue_delay_ms >= kRttRecoverySevereMs;
        observed_expired_packets_ = t.expired_in_flight_packets;
        if (sample.demand.target_fps != 0 && (severe_ping_queue || feedback_stalled)) {
            protecting_control_path_ = true;
            protected_probe = false;
            media_queue_drain_ = {};
        } else if (protecting_control_path_ && !protected_probe && t.feedback_fresh && sample.buffered_amount == 0
            && d.rtt_recovery.state == RttRecoveryState::kClear && media_queue_us <= queue_allowance_us_) {
            protecting_control_path_ = false;
            last_network_drain_ms_ = sample.now_steady_ms;
            d.cap_reason = "control_path_drained";
        } else if (protecting_control_path_ && !protected_probe && frame_wire_bytes_ != 0
            && sample.now_steady_ms >= next_probe_ms_ && protected_probe_ready_locked(sample)) {
            protected_probe = true;
        }
    }
    // Lend headroom to the tagged train only. No new demand floor or
    // learned queue allowance until its matching ACK proves a usable rate.
    const auto allowance = protected_probe ? kInteractiveFrameUs : queue_allowance_us_;
    if (protecting_control_path_ && (!protected_probe || !sample.media_channel_open
        || !t.feedback_fresh || t.loss_per_mille != 0 || sample.native_send_queue_blocked
        || sample.local_backpressure || sample.buffered_amount != 0 || queue_us > allowance
        || !sample.cadence_probe_allowed || sample.recovery_budget_blocked
        || sample.demand.resource_limited || d.rtt_recovery.state != RttRecoveryState::kClear)) {
        deep_cap_recovery_ = true;
        pacing_bitrate_kbps_ = std::min(pacing_bitrate_kbps_, kControlProtectionRateKbps);
        confirmed_rate_kbps_ = pacing_bitrate_kbps_;
        if (recovery_probe_.phase == MediaRecoveryProbePhase::kProbing
            || recovery_probe_.phase == MediaRecoveryProbePhase::kAwaitingClear) {
            recovery_probe_.phase = MediaRecoveryProbePhase::kCancelled;
            recovery_probe_.stop = MediaProbeStop::kControlProtection;
            media_queue_drain_ = {};
        }
        draining_probe_ = false;
        budget_probe_ack_ms_ = 0;
        budget_cut_pending_ = false;
        d.reason = d.cap_reason = "protect_control_path";
        d.low_rate_burst_kbps = kSpacedBurstKbps;
        d.pressure = MediaNetworkPressure::kSevere;
        d.reduce_fps = true;
        d.budget_cut = periodic && sample.demand.target_fps > 1;
        d.budget_target_fps = 1;
        d.wire_bytes_per_frame = frame_wire_bytes_;
        d.media_budget_kbps = pacing_bitrate_kbps_;
        d.pacing_bitrate_kbps = pacing_bitrate_kbps_;
        d.in_flight_limit_bytes = kPacketBytes;
        d.queue_allowance_us = allowance;
        d.feedback_horizon_us = horizon;
        d.delivery_rate_valid = false;
        d.recovery_probe = recovery_probe_;
        return d;
    }
    if (sample.demand.target_fps == 1 && queue_us > allowance) {
        deep_cap_recovery_ = true;
    } else if (sample.demand.target_fps >= 24) {
        deep_cap_recovery_ = false;
    }
    const bool usable_rate = t.feedback_fresh && t.delivery_rate_valid && !t.application_limited;
    if (new_feedback && usable_rate) delivery_samples_.add(t.delivery_bitrate_kbps);
    const auto variation = std::max(0.0,
        delivery_samples_.quantile(0.95) - delivery_samples_.quantile(0.5));
    if (new_feedback) {
        consecutive_loss_windows_ = t.loss_per_mille != 0
            ? std::min<std::uint32_t>(3, consecutive_loss_windows_ + 1) : 0;
    }
    const bool sustained_loss = consecutive_loss_windows_ >= 3 && usable_rate
        && t.delivery_bitrate_kbps + variation < confirmed_rate_kbps_;
    const bool local_pressure = sample.local_backpressure || sample.native_send_queue_blocked;
    const bool pressure = local_pressure || queue_us > allowance || sustained_loss;
    const bool severe = local_pressure || queue_us > allowance * 2;
    if (new_feedback) {
        media_queue_pressure_rounds_ = usable_rate && media_queue_us > allowance
            ? std::min<std::uint32_t>(2, media_queue_pressure_rounds_ + 1) : 0;
    }
    if (new_rtt) rtt_pressure_rounds_ = rtt_queue_us > allowance
        ? std::min<std::uint32_t>(2, rtt_pressure_rounds_ + 1) : 0;
    const bool delivery_pressure = usable_rate
        && t.delivery_bitrate_kbps + variation < confirmed_rate_kbps_;
    d.isolated_loss = new_feedback && t.loss_per_mille != 0 && !pressure;

    observe_media_queue_locked(sample);
    const auto& drain = media_queue_drain_;
    const bool matched_queue_recent = drain.feedback_id != 0 && t.feedback_fresh
        && sample.now_steady_ms >= drain.last_ms
        && sample.now_steady_ms - drain.last_ms <= kDrainMaxFeedbackAgeMs;
    const bool confirmed_media_pressure = (media_queue_pressure_rounds_ >= 2 && delivery_pressure)
        || periodic_queue_pressure;
    const bool drain_safe = matched_queue_recent && sample.rtt_fresh
        && d.rtt_recovery.state == RttRecoveryState::kClear
        && sample.now_steady_ms >= last_recovery_rtt_ack_ms_
        && sample.now_steady_ms - last_recovery_rtt_ack_ms_ <= kRttRecoveryFreshMs
        && rtt_queue_us <= allowance && t.loss_per_mille == 0 && !sustained_loss
        && !local_pressure && sample.buffered_amount == 0
        && sample.media_channel_open && sample.cadence_probe_allowed
        && !sample.recovery_budget_blocked && !sample.demand.resource_limited;
    const bool queue_falling = drain_safe && drain.decreases >= 2
        && drain.last_ms - drain.first_ms >= kDrainMinimumSpanMs
        && drain.first_queue_ms - drain.last_queue_ms >= kDrainMinimumDropMs;
    if (matched_queue_recent && queue_us <= allowance && drain.last_queue_ms * 1000 <= allowance) {
        draining_probe_used_ = false;
    }
    const bool cadence_candidate = sample.cadence_probe_allowed && frame_wire_bytes_ != 0
        && last_presentation_ms_ != 0 && sample.now_steady_ms >= last_presentation_ms_
        && sample.now_steady_ms - last_presentation_ms_ <= 3000
        && sample.demand.target_fps < sample.maximum_fps && !sample.demand.resource_limited
        && t.feedback_fresh && t.matched_feedback_id != 0 && t.rate_revision == sample.rate_revision
        && t.loss_per_mille == 0 && d.rtt_recovery.state == RttRecoveryState::kClear;
    const bool draining_probe_eligible = pressure && !draining_probe_used_ && queue_falling
        && cadence_candidate && t.in_flight_bytes <= kPacketBytes;
    const bool drain_proof_live = recovery_probe_.phase == MediaRecoveryProbePhase::kProbing
        || (recovery_probe_.phase == MediaRecoveryProbePhase::kConfirmed && budget_probe_ack_ms_ != 0
            && sample.now_steady_ms >= budget_probe_ack_ms_
            && sample.now_steady_ms - budget_probe_ack_ms_ <= kBudgetProbeFreshMs);
    const bool draining_probe_safe = draining_probe_ && drain_safe
        && drain_proof_live
        && t.rate_revision == cadence_probe_revision_
        && drain.last_queue_ms <= draining_probe_queue_floor_ms_ + kDrainQueueJitterMs;
    if (draining_probe_safe) {
        draining_probe_queue_floor_ms_ = std::min(draining_probe_queue_floor_ms_, drain.last_queue_ms);
    } else if (draining_probe_ && recovery_probe_.phase == MediaRecoveryProbePhase::kConfirmed) {
        if (sample.rate_revision == cadence_probe_revision_) {
            // The receiver has not applied this vote. Revoke any provisional
            // pacing headroom along with the missed or invalidated vote.
            pacing_bitrate_kbps_ = std::min(pacing_bitrate_kbps_, recovery_probe_original_rate_);
            confirmed_rate_kbps_ = std::min(confirmed_rate_kbps_, recovery_probe_original_rate_);
        }
        budget_probe_ack_ms_ = 0;
        draining_probe_ = false;
    }

    // A short RTT pulse can coincide with the last packet of a valid train.
    // Keep only the measurement. Neither pacing nor cadence may rise until
    // a subsequent matched observation clears the path on the same revision.
    const bool watch_safe = !draining_probe_ && !protected_probe && !pressure
        && sample.cadence_probe_allowed && sample.media_channel_open && !sample.recovery_budget_blocked
        && sample.buffered_amount == 0 && !sample.demand.resource_limited
        && sample.rtt_fresh && last_recovery_rtt_ack_ms_ != 0
        && sample.now_steady_ms >= last_recovery_rtt_ack_ms_
        && sample.now_steady_ms - last_recovery_rtt_ack_ms_ <= kRttRecoveryFreshMs
        && rtt_queue_us <= kInteractiveFrameUs && media_queue_us <= kInteractiveFrameUs
        && t.feedback_fresh && t.loss_per_mille == 0 && t.rate_revision == cadence_probe_revision_
        && sample.rate_revision == cadence_probe_revision_
        && (d.rtt_recovery.state == RttRecoveryState::kWatching || d.rtt_recovery.state == RttRecoveryState::kClear);
    if (recovery_probe_.phase == MediaRecoveryProbePhase::kAwaitingClear) {
        const bool expired = sample.now_steady_ms < budget_probe_ack_ms_
            || sample.now_steady_ms - budget_probe_ack_ms_ > kBudgetProbeFreshMs;
        if (!watch_safe || expired || budget_cut_pending_) {
            recovery_probe_.phase = MediaRecoveryProbePhase::kCancelled;
            recovery_probe_.stop = expired ? MediaProbeStop::kTimeout
                : (pressure ? MediaProbeStop::kPressure : MediaProbeStop::kIneligible);
            budget_probe_ack_ms_ = 0;
        } else if (periodic && drain_safe && sample.presentation_advanced
            && t.matched_feedback_id == t.feedback_sample_id && t.matched_feedback_id > held_feedback_id_
            && drain.last_queue_ms * 1000 <= allowance) {
            media_budget_kbps_ = held_probe_kbps_;
            pacing_bitrate_kbps_ = std::max(pacing_bitrate_kbps_, media_budget_kbps_);
            confirmed_rate_kbps_ = pacing_bitrate_kbps_;
            recovery_probe_.phase = MediaRecoveryProbePhase::kConfirmed;
            d.cap_reason = d.reason = "cadence_probe_rtt_cleared";
        }
    }
    // One authority for ordinary and recovery probes. Only a complete tagged
    // media train confirms capacity; a ping or an arbitrary ACK cannot.
    bool probe_cancelled_for_pressure = false;
    if (recovery_probe_.phase == MediaRecoveryProbePhase::kProbing) {
        const bool completed = new_feedback && sample.demand.probe_end_sequence != 0
            && t.latest_acknowledged_sequence >= sample.demand.probe_end_sequence
            && t.probe_generation == recovery_probe_.generation;
        auto timeout_us = std::min<std::uint64_t>(
            kMediaPacerRecoveryFrameDeadlineMs * 1000, horizon * 3 + t.feedback_jitter_us);
        const bool cadence_probe = recovery_probe_.cadence_probe_kbps != 0;
        if (cadence_probe) {
            // At one FPS the next real frame can arrive a full second after arming.
            timeout_us = std::clamp<std::uint64_t>(
                frame_us + timeout_us, draining_probe_ ? 1500000ULL : 750000ULL, 2500000);
        }
        const bool expired = sample.now_steady_ms >= recovery_probe_started_ms_
            && (sample.now_steady_ms - recovery_probe_started_ms_) * 1000 >= timeout_us;
        const bool probe_pressure = draining_probe_ ? !draining_probe_safe : pressure;
        if (cadence_probe && completed && !expired && !probe_pressure && t.loss_per_mille == 0 && t.probe_rate_valid
            && t.rate_revision == cadence_probe_revision_ && t.rate_revision == sample.rate_revision
            && (!(draining_probe_ || protected_probe) || t.matched_feedback_id == t.feedback_sample_id)
            && t.probe_acknowledged_bytes != 0
            && (d.rtt_recovery.state == RttRecoveryState::kClear
                || (watch_safe && t.matched_feedback_id == t.feedback_sample_id))
            && sample.cadence_probe_allowed
            && sample.now_steady_ms >= last_recovery_rtt_ack_ms_
            && sample.now_steady_ms - last_recovery_rtt_ack_ms_ <= kRttRecoveryFreshMs) {
            // Budget one millisecond of arrival timestamp uncertainty, especially on tiny trains.
            const auto bits = t.probe_acknowledged_bytes * 8000.0;
            const auto conservative = rate_kbps(bits / (bits / t.probe_delivery_bitrate_kbps + 1000.0));
            const auto measured = std::min(conservative, recovery_probe_.cadence_probe_kbps);
            const auto budget = rate_kbps(0.90 * measured);
            if (protected_probe && budget < kAdaptiveStreamBitrateFloorKbps) {
                recovery_probe_.phase = MediaRecoveryProbePhase::kCancelled;
                recovery_probe_.stop = MediaProbeStop::kBelowFloor;
                pacing_bitrate_kbps_ = recovery_probe_original_rate_;
            } else if (d.rtt_recovery.state == RttRecoveryState::kWatching) {
                held_probe_kbps_ = budget;
                held_feedback_id_ = t.matched_feedback_id;
                budget_probe_ack_ms_ = sample.now_steady_ms;
                pacing_bitrate_kbps_ = recovery_probe_original_rate_;
                recovery_probe_.phase = MediaRecoveryProbePhase::kAwaitingClear;
                d.cap_reason = d.reason = "cadence_probe_waiting_for_rtt";
            } else {
                if (protected_probe) {
                    protecting_control_path_ = false;
                    last_network_drain_ms_ = sample.now_steady_ms;
                    queue_allowance_us_ = allowance;
                }
                media_budget_kbps_ = budget;
                budget_probe_ack_ms_ = sample.now_steady_ms;
                const bool awaiting_drain = draining_probe_ && sample.demand.target_fps == 1 && pressure;
                pacing_bitrate_kbps_ = awaiting_drain ? recovery_probe_original_rate_
                    : std::max(recovery_probe_original_rate_, media_budget_kbps_);
                confirmed_rate_kbps_ = pacing_bitrate_kbps_;
                recovery_probe_.phase = MediaRecoveryProbePhase::kConfirmed;
                d.cap_reason = d.reason = draining_probe_ ? "draining_cadence_probe_measured" : "cadence_probe_measured";
            }
        } else if (!cadence_probe && completed && t.probe_rate_valid && !pressure && t.loss_per_mille == 0
            && t.probe_delivery_bitrate_kbps > recovery_probe_original_rate_) {
            confirmed_rate_kbps_ = std::min(pacing_bitrate_kbps_, t.probe_delivery_bitrate_kbps);
            pacing_bitrate_kbps_ = confirmed_rate_kbps_;
            recovery_probe_.phase = MediaRecoveryProbePhase::kConfirmed;
            d.cap_reason = d.reason = "media_probe_confirmed";
        } else if (completed || expired || probe_pressure || !sample.media_channel_open) {
            pacing_bitrate_kbps_ = recovery_probe_original_rate_;
            recovery_probe_.phase = MediaRecoveryProbePhase::kCancelled;
            recovery_probe_.stop = !sample.media_channel_open ? MediaProbeStop::kChannelClosed
                : expired ? MediaProbeStop::kTimeout
                : probe_pressure ? MediaProbeStop::kPressure
                : !t.probe_rate_valid || !t.probe_acknowledged_bytes ? MediaProbeStop::kInvalidTrain
                : d.rtt_recovery.state != RttRecoveryState::kClear ? MediaProbeStop::kRtt
                : MediaProbeStop::kIneligible;
            probe_cancelled_for_pressure = probe_pressure;
            d.reason = draining_probe_ ? "draining_cadence_probe_cancelled"
                : (completed ? "media_probe_no_capacity_gain" : "media_probe_cancelled");
            draining_probe_ = false;
        }
        if (recovery_probe_.phase != MediaRecoveryProbePhase::kProbing) {
            if (protecting_control_path_) {
                media_queue_drain_ = {};
            }
            const auto interval_ms = (horizon + t.feedback_jitter_us + 999) / 1000;
            next_probe_ms_ = sample.now_steady_ms + std::max<std::uint64_t>(interval_ms, cadence_probe ? 1500 : 0);
        }
    }

    // Receiver arrival timestamps can expose forward-path queuing, but one
    // aggregated or clock-adjusting feedback batch is not enough to reduce the
    // path rate. Allow confirmed network pressure to escalate a local drain
    // once even when the pressure episode has not cleared.
    // Independently falling delay can make the old queue exceed its allowance
    // without another congestion episode. Preserve the other pressure votes.
    const bool media_pressure_vote = confirmed_media_pressure
        && !draining_probe_eligible && !draining_probe_safe;
    const bool new_network_evidence
        = ((new_feedback || periodic_queue_pressure) && media_pressure_vote)
        || (new_feedback && sustained_loss)
        || (new_rtt && rtt_pressure_rounds_ >= 2);
    const bool new_pressure_evidence = sample.local_backpressure || native_queue_vote || new_network_evidence;
    if (!pressure) {
        pressure_backoff_ = PressureBackoff::kNone;
        last_budget_cut_ = {};
    }
    const bool can_back_off = pressure_backoff_ == PressureBackoff::kNone
        || (pressure_backoff_ == PressureBackoff::kLocal && new_network_evidence);
    if (pressure && new_pressure_evidence && can_back_off
        && (!probe_cancelled_for_pressure || local_pressure || sustained_loss)
        && (last_backoff_sample_ms_ == 0
            || sample.now_steady_ms >= last_backoff_sample_ms_ + (horizon + 999) / 1000)) {
        // A single low delivery batch may be a keyframe burst or ACK gap.
        // Drain from the robust recent delivery floor; a real path reduction
        // moves that floor after sustained samples, while an outlier cannot
        // collapse the sender by an order of magnitude.
        const auto robust_delivery = delivery_samples_.size() < 3
            ? static_cast<double>(t.delivery_bitrate_kbps)
            : delivery_samples_.quantile(0.5);
        const double delivered = usable_rate
            ? std::min<double>(pacing_bitrate_kbps_,
                std::max<double>(t.delivery_bitrate_kbps, robust_delivery))
            : pacing_bitrate_kbps_;
        // Drain measured excess queue instead of applying a fixed percentage.
        const double drain_us = static_cast<double>(std::max<std::uint64_t>(queue_us, allowance));
        auto drained_kbps = rate_kbps(delivered * static_cast<double>(horizon)
            / (static_cast<double>(horizon) + drain_us));
        d.cap_reason = "measured_congestion_drain";
        if (new_network_evidence) {
            last_network_drain_ms_ = sample.now_steady_ms;
        } else if (sample.pacing_floor_kbps != 0 && drained_kbps < sample.pacing_floor_kbps) {
            // Native buffer pressure alone cannot lower the cap below the
            // demand floor: that buffer depth is itself sized from the cap, so
            // a low cap would keep triggering it. Queue, loss or RTT evidence
            // is required to go lower. FPS reaction below is unchanged.
            drained_kbps = std::min(pacing_bitrate_kbps_,
                std::max(drained_kbps, sample.pacing_floor_kbps));
            d.cap_reason = "local_backpressure_floor_hold";
        }
        pacing_bitrate_kbps_ = drained_kbps;
        confirmed_rate_kbps_ = pacing_bitrate_kbps_;
        last_backoff_sample_ms_ = sample.now_steady_ms;
        next_probe_ms_ = sample.now_steady_ms + (horizon + queue_us + 999) / 1000;
        ++backoff_count_;
        pressure_backoff_ = new_network_evidence ? PressureBackoff::kNetwork : PressureBackoff::kLocal;
        d.backoff = true;
        d.reason = "measured_congestion_drain";
    }
    d.pressure = pressure ? (severe ? MediaNetworkPressure::kSevere : MediaNetworkPressure::kMild)
        : MediaNetworkPressure::kStable;
    // A full native queue still gates sends while the peer is unreachable.
    // Its unchanged level cannot establish ten independent capacity reductions.
    d.reduce_fps = pressure && !sample.demand.resource_limited
        && (sample.local_backpressure || native_queue_vote || sustained_loss || media_pressure_vote
            || (new_rtt && rtt_pressure_rounds_ >= 2));
    const auto current_fps = sample.demand.target_fps;
    const auto cut_ceiling_fps = last_budget_cut_.target_fps == 0
        ? current_fps : std::min(current_fps, last_budget_cut_.target_fps);
    if (d.reduce_fps && frame_wire_bytes_ != 0 && (d.backoff || new_network_evidence || native_queue_vote)) {
        // ACK callbacks can observe a drain between two Host adaptation ticks.
        // Latch the byte budget so the next tick consumes the cut exactly once.
        const auto offered = static_cast<double>(frame_wire_bytes_) * current_fps / 125.0;
        const auto safe_rate = usable_rate && new_network_evidence
            ? std::min(pacing_bitrate_kbps_, t.delivery_bitrate_kbps)
            : pacing_bitrate_kbps_;
        auto cut = usable_rate && new_network_evidence ? safe_rate
            : rate_kbps(std::min<double>(safe_rate, offered * (severe ? 0.5 : 0.85)));
        if (new_network_evidence && t.feedback_fresh && t.acknowledged_bitrate_kbps != 0) {
            cut = std::min(cut, t.acknowledged_bitrate_kbps);
        }
        if ((d.backoff || native_queue_vote || (usable_rate && new_network_evidence))
            && frame_rate_for_budget(cut, frame_wire_bytes_) < cut_ceiling_fps) {
            media_budget_kbps_ = budget_cut_pending_ || last_budget_cut_.target_fps != 0
                ? std::min(media_budget_kbps_, cut) : cut;
            budget_cut_pending_ = true;
        }
        budget_probe_ack_ms_ = 0;
    }
    // An applied byte budget can buy fewer frames as the source grows more
    // expensive. Require a new matched queue or RTT observation before
    // applying a tighter target from that budget.
    if (periodic && pressure && !sample.demand.resource_limited && last_budget_cut_.target_fps != 0) {
        const bool new_queue_pressure = t.feedback_fresh && t.rate_revision == sample.rate_revision
            && t.matched_feedback_id == t.feedback_sample_id
            && t.matched_feedback_id > last_budget_cut_.matched_feedback_id
            && media_queue_us > allowance && !draining_probe_eligible && !draining_probe_safe;
        const bool new_rtt_pressure = sample.rtt_fresh
            && sample.rtt_sample_id > last_budget_cut_.rtt_sample_id && rtt_queue_us > allowance
            && (rtt_pressure_rounds_ >= 2 || d.rtt_recovery.state == RttRecoveryState::kPressure);
        const auto budget_fps = frame_rate_for_budget(media_budget_kbps_, frame_wire_bytes_);
        if ((new_queue_pressure || new_rtt_pressure) && budget_fps != 0
            && budget_fps < cut_ceiling_fps) {
            budget_cut_pending_ = true;
            budget_probe_ack_ms_ = 0;
            d.reduce_fps = true;
        }
    }
    // Never normalize sustained congestion into a larger acceptable queue.
    if (!protected_probe && new_feedback && !pressure && t.loss_per_mille == 0
        && queue_us <= std::max(frame_us, packet_us)) {
        queue_noise_.add(static_cast<double>(queue_us));
        // A backoff increases packet serialization time. It must not increase
        // tolerance while the very same network queue is still present.
        queue_allowance_us_ = std::max(frame_us, packet_us) + noise_us;
    }

    // Probes raise the cap only from non-application-limited delivery samples.
    // At low bitrates most frames fit in one packet, so such samples can be
    // absent indefinitely; the demand floor is the recovery path then.
    // A one-FPS frame period can hide a large queue after the first
    // post-protection train fails. Keep the lower rate through the RTT
    // episode. Fresh clear feedback can still open the next train.
    const bool low_rate_recovery = deep_cap_recovery_ && sample.demand.target_fps != 0
        && sample.demand.target_fps <= kLowFps;
    const bool unresolved_rtt = low_rate_recovery && media_budget_kbps_ == 0 && sample.rtt_fresh
        && (d.rtt_recovery.state == RttRecoveryState::kPressure
            || d.rtt_recovery.state == RttRecoveryState::kWatching);
    if (!protecting_control_path_ && !unresolved_rtt && sample.pacing_floor_kbps != 0 && !pressure
        && pacing_bitrate_kbps_ < sample.pacing_floor_kbps
        && recovery_probe_.phase != MediaRecoveryProbePhase::kAwaitingClear
        && recovery_probe_.phase != MediaRecoveryProbePhase::kProbing
        && (last_network_drain_ms_ == 0
            || sample.now_steady_ms >= last_network_drain_ms_ + kPacingFloorHoldMs)) {
        pacing_bitrate_kbps_ = sample.pacing_floor_kbps;
        confirmed_rate_kbps_ = std::max(confirmed_rate_kbps_, pacing_bitrate_kbps_);
        d.cap_reason = "demand_floor_restored";
    }

    const bool recovery_needed = sample.recovery_budget_blocked && sample.rtt_fresh
        && t.in_flight_bytes == 0 && sample.buffered_amount == 0;
    const bool media_demand = sample.demand.pending_bytes > kPacketBytes
        && sample.demand.token_limited && !sample.demand.resource_limited;
    // Once the path has drained, a train from the preceding revision
    // must not block a measurement at the new rate for its entire TTL.
    const bool clear_recovery = deep_cap_recovery_ && sample.demand.target_fps < 24
        && queue_us <= kDrainQueueJitterMs * 1000 && sample.buffered_amount == 0;
    const bool cadence_request = periodic && cadence_candidate && !budget_cut_pending_
        && (budget_probe_ack_ms_ == 0
            || ((sample.demand.target_fps <= kLowFps || clear_recovery)
                && cadence_probe_revision_ != sample.rate_revision)
            || sample.now_steady_ms - budget_probe_ack_ms_ > kBudgetProbeFreshMs
            || frame_rate_for_budget(media_budget_kbps_, frame_wire_bytes_) <= sample.demand.target_fps);
    const bool start_draining_probe = cadence_request && draining_probe_eligible;
    if ((!pressure || start_draining_probe) && sample.media_channel_open
        && recovery_probe_.phase != MediaRecoveryProbePhase::kAwaitingClear
        && recovery_probe_.phase != MediaRecoveryProbePhase::kProbing
        && (sample.now_steady_ms >= next_probe_ms_ || start_draining_probe)
        && ((new_feedback && usable_rate && media_demand) || recovery_needed || cadence_request)) {
        // A collapsed token rate must not define its own recovery clock. Use
        // actual feedback/ping cadence and a bounded bootstrap packet flight;
        // this grants a probe, not confirmation of that bootstrap capacity.
        const auto bootstrap_rate = std::max(1U, usable_rate ? t.delivery_bitrate_kbps
            : bootstrap_rate_kbps_);
        const auto probe_horizon = recovery_needed ? std::max<std::uint64_t>({
            kPacketBytes * 8000ULL / bootstrap_rate,
            static_cast<std::uint64_t>(sample.smoothed_rtt_ms) * 1000,
            t.feedback_fresh ? t.feedback_interval_us + t.feedback_jitter_us : 0, 1}) : horizon;
        const auto headroom_us = allowance > queue_us ? allowance - queue_us : 0;
        const double confidence = confirmed_rate_kbps_
            / (static_cast<double>(confirmed_rate_kbps_) + variation);
        const auto extra_bytes = std::clamp<std::size_t>(static_cast<std::size_t>(
            confirmed_rate_kbps_ * static_cast<double>(headroom_us) / 8000.0 * confidence),
            kPacketBytes, transport_detail::kMaximumPacerWindowBytes);
        const auto demand_bytes = recovery_needed ? extra_bytes + kPacketBytes : sample.demand.pending_bytes;
        auto probe_bytes = std::min<std::size_t>(demand_bytes,
            transport_detail::kMaximumPacerWindowBytes);
        const auto desired = std::max<double>(confirmed_rate_kbps_,
            static_cast<double>(demand_bytes) * 8000.0 / static_cast<double>(probe_horizon));
        auto candidate = rate_kbps(std::min(desired, confirmed_rate_kbps_
            + extra_bytes * 8000.0 / static_cast<double>(probe_horizon)));
        const bool cadence = cadence_request && !recovery_needed;
        std::uint32_t requested_kbps = 0;
        if (cadence) {
            cadence_probe_ceiling_fps_ = cadence_probe_ceiling(
                sample.demand.target_fps,
                sample.maximum_fps,
                start_draining_probe,
                deep_cap_recovery_);
            // The headroom compensates the safety margin applied to the ACK rate.
            requested_kbps = rate_kbps(
                frame_wire_bytes_ * static_cast<double>(cadence_probe_ceiling_fps_) / (125.0 * 0.90) + 1);
            candidate = std::max(pacing_bitrate_kbps_, requested_kbps);
            // Two full fragments must fit even if the next frame exceeds its
            // recent average. Smaller frames are split by the existing pacer.
            probe_bytes = start_draining_probe ? kDrainingProbeFlightBytes
                : std::clamp<std::size_t>(frame_wire_bytes_, kPacketBytes, 4 * kPacketBytes);
        }
        if (cadence || (candidate > confirmed_rate_kbps_ && probe_bytes > kPacketBytes)) {
            // Every new generation invalidates the previous cadence proof,
            // including an ordinary recovery probe on a new rate revision.
            budget_probe_ack_ms_ = 0;
            recovery_probe_original_rate_ = pacing_bitrate_kbps_;
            pacing_bitrate_kbps_ = candidate;
            ++recovery_probe_.generation;
            recovery_probe_.stop = MediaProbeStop::kNone;
            recovery_probe_.phase = MediaRecoveryProbePhase::kProbing;
            recovery_probe_.wire_budget_bytes = probe_bytes;
            recovery_probe_.baseline_rate_kbps = recovery_probe_original_rate_;
            recovery_probe_.recovery = recovery_needed;
            recovery_probe_.cadence_probe_kbps = requested_kbps;
            draining_probe_ = start_draining_probe;
            if (draining_probe_) {
                draining_probe_used_ = true;
                draining_probe_queue_floor_ms_ = drain.last_queue_ms;
            }
            cadence_probe_revision_ = sample.rate_revision;
            recovery_probe_started_ms_ = sample.now_steady_ms;
            ++probe_count_;
            d.probe = true;
            d.cap_reason = d.reason = draining_probe_ ? "draining_cadence_media_probe"
                : (cadence ? "cadence_media_probe" : "measured_headroom_probe");
        }
    }

    d.media_budget_kbps = media_budget_kbps_;
    d.wire_bytes_per_frame = frame_wire_bytes_;
    d.budget_target_fps = frame_rate_for_budget(media_budget_kbps_, frame_wire_bytes_);
    d.budget_probed = recovery_probe_.phase != MediaRecoveryProbePhase::kAwaitingClear
        && budget_probe_ack_ms_ != 0 && t.rate_revision == sample.rate_revision
        && sample.rate_revision == cadence_probe_revision_ && sample.now_steady_ms >= budget_probe_ack_ms_
        && sample.now_steady_ms - budget_probe_ack_ms_ <= kBudgetProbeFreshMs;
    if (d.budget_probed) {
        d.budget_target_fps = std::min(d.budget_target_fps, cadence_probe_ceiling_fps_);
    }
    d.clear_probe_budget = d.budget_probed && !pressure && drain_safe
        && t.matched_feedback_id == t.feedback_sample_id
        && drain.last_queue_ms * 1000 <= allowance;
    // A short train can use all available slots. On a delayed link leave
    // one capture period between the observed media delay and the next
    // frame. Clear paths retain the full measured recovery jump.
    if (d.budget_probed && !pressure && sample.maximum_fps != 0) {
        const auto capture_us = 1000000ULL / sample.maximum_fps;
        // A short train at low cadence can fit between longer frames.
        // Keep burst headroom until the residual delay is within jitter.
        // Deep-cap probes can measure up to 18 FPS. Crossing the packet
        // spacing threshold cannot make that first burst sustainable.
        const bool limited_train = !draining_probe_
            && (sample.demand.target_fps <= kLowFps || d.budget_target_fps <= kClearLowFpsProbeCeiling)
            && media_queue_us > kDrainQueueJitterMs * 1000ULL;
        if ((media_queue_us > capture_us || limited_train) && frame_wire_bytes_ != 0) {
            const auto spaced_fps = std::max(1ULL, 1000000ULL / (media_queue_us + capture_us));
            // Reserve the same burst headroom as the pacer. A single
            // high-rate probe can arrive between two longer frame sends.
            const auto sustained_kbps = static_cast<std::uint32_t>(
                std::uint64_t{media_budget_kbps_} * 100 / kMediaPacingFloorHeadroomPercent);
            d.budget_target_fps = std::min({d.budget_target_fps,
                static_cast<std::uint32_t>(spaced_fps),
                frame_rate_for_budget(sustained_kbps, frame_wire_bytes_)});
        }
    }
    if (d.budget_probed && draining_probe_ && sample.demand.target_fps == 1) {
        // Keep the rate revision while the measurement is provisional. The
        // first clear, matched feedback can release it without another train.
        d.budget_probed = d.clear_probe_budget;
        if (d.clear_probe_budget) {
            pacing_bitrate_kbps_ = std::max(pacing_bitrate_kbps_, media_budget_kbps_);
            confirmed_rate_kbps_ = pacing_bitrate_kbps_;
        }
    }
    d.pacing_bitrate_kbps = pacing_bitrate_kbps_;
    // Small frames can still delay a ping after the protection cap lifts.
    // The pacer uses the actual frame size and cadence for packet spacing.
    if (frame_wire_bytes_ != 0 && (low_rate_recovery
            || (media_budget_kbps_ != 0 && t.feedback_fresh && sample.demand.target_fps != 0
                && sample.demand.target_fps <= kClearLowFpsProbeCeiling))) {
        d.low_rate_burst_kbps = kSpacedBurstKbps;
    }
    d.draining_probe_budget = d.budget_probed && pressure && draining_probe_safe;
    if (periodic && budget_cut_pending_) {
        budget_cut_pending_ = false;
        d.budget_cut = d.budget_target_fps != 0 && d.budget_target_fps < cut_ceiling_fps;
        if (d.budget_cut && pressure) {
            last_budget_cut_ = {d.budget_target_fps, t.matched_feedback_id, sample.rtt_sample_id};
        }
    }
    d.pacing_floor_kbps = sample.pacing_floor_kbps;
    d.feedback_horizon_us = horizon;
    d.queue_allowance_us = allowance;
    d.receiver_frame_period_us = sample.demand.receiver_frame_period_us;
    d.delivery_rate_valid = usable_rate;
    const auto feedback_bytes = static_cast<double>(pacing_bitrate_kbps_)
        * static_cast<double>(horizon) / 8000.0;
    d.in_flight_limit_bytes = static_cast<std::size_t>(std::clamp(
        feedback_bytes + static_cast<double>(t.acknowledged_batch_bytes),
        static_cast<double>(kPacketBytes),
        static_cast<double>(transport_detail::kMaximumPacerWindowBytes)));
    if (t.feedback_sample_id == 0 || protecting_control_path_) d.in_flight_limit_bytes = kPacketBytes;
    if (draining_probe_ && recovery_probe_.phase == MediaRecoveryProbePhase::kProbing) {
        d.in_flight_limit_bytes = std::min(d.in_flight_limit_bytes, kDrainingProbeFlightBytes);
    }
    d.probe_count = probe_count_;
    d.backoff_count = backoff_count_;
    d.recovery_probe = recovery_probe_;
    if (sample.demand.resource_limited) d.reason = "sender_resource_limited";
    else if (!t.feedback_fresh) d.reason = "feedback_uncertain";
    else if (t.application_limited && !pressure && !d.probe) d.reason = "application_limited";
    return d;
}

void MediaCongestionController::reset() {
    std::lock_guard lock(mutex_);
    latest_ = {};
    const auto revision = decision_.decision_revision;
    decision_ = {};
    decision_.decision_revision = revision + 1;
    delivery_samples_.reset();
    queue_noise_.reset();
    next_probe_ms_ = queue_allowance_us_ = 0;
    confirmed_rate_kbps_ = bootstrap_rate_kbps_ = pacing_bitrate_kbps_ = 0;
    consecutive_loss_windows_ = rtt_pressure_rounds_ = media_queue_pressure_rounds_ = 0;
    probe_count_ = backoff_count_ = 0;
    last_transport_feedback_sample_id_ = last_rtt_sample_id_ = 0;
    rtt_recovery_point_count_ = 0;
    last_recovery_rtt_sample_id_ = 0;
    last_recovery_rtt_ack_ms_ = 0;
    media_queue_drain_ = {};
    draining_probe_used_ = draining_probe_ = false;
    draining_probe_queue_floor_ms_ = 0;
    periodic_ack_id_ = periodic_rtt_id_ = 0;
    periodic_queue_ack_ms_ = periodic_queue_ms_ = 0;
    recovery_probe_ = {};
    recovery_probe_started_ms_ = last_backoff_sample_ms_ = last_network_drain_ms_ = 0;
    recovery_probe_original_rate_ = 0;
    frame_wire_bytes_ = media_budget_kbps_ = 0;
    budget_probe_ack_ms_ = 0;
    held_probe_kbps_ = 0;
    held_feedback_id_ = 0;
    last_presentation_ms_ = cadence_probe_revision_ = 0;
    cadence_probe_ceiling_fps_ = 0;
    deep_cap_recovery_ = false;
    budget_cut_pending_ = false;
    last_budget_cut_ = {};
    pressure_backoff_ = PressureBackoff::kNone;
    protecting_control_path_ = false;
    observed_expired_packets_ = 0;
}
}  // namespace redclaw::net
