#pragma once
#include "redclaw/net/media_frame_trace.h"
#include "redclaw/net/media_sample_window.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace redclaw::net {

struct EncodedVideoFrameView {
    std::uint64_t frame_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint64_t capture_region_revision = 1;
    std::uint8_t codec = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t timestamp_ms = 0;
    bool keyframe = false;
    std::uint32_t content_rect_x = 0;
    std::uint32_t content_rect_y = 0;
    std::uint32_t content_rect_width = 0;
    std::uint32_t content_rect_height = 0;
    std::span<const std::uint8_t> payload;
};

struct EncodedVideoFragmentPlan {
    std::size_t max_fragment_payload_bytes = 0;
    std::uint16_t fragment_count = 0;
    std::size_t wire_bytes = 0;
};

struct EncodedVideoFragmentView {
    std::uint64_t transport_sequence = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint64_t capture_region_revision = 0;
    std::uint8_t codec = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t timestamp_ms = 0;
    bool keyframe = false;
    std::uint32_t content_rect_x = 0;
    std::uint32_t content_rect_y = 0;
    std::uint32_t content_rect_width = 0;
    std::uint32_t content_rect_height = 0;
    std::uint16_t fragment_index = 0;
    std::uint16_t fragment_count = 0;
    std::uint32_t total_payload_bytes = 0;
    std::span<const std::uint8_t> payload;
};

struct ReassembledEncodedVideoFrame {
    std::uint64_t frame_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint64_t capture_region_revision = 0;
    std::uint8_t codec = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t timestamp_ms = 0;
    bool keyframe = false;
    std::uint32_t content_rect_x = 0;
    std::uint32_t content_rect_y = 0;
    std::uint32_t content_rect_width = 0;
    std::uint32_t content_rect_height = 0;
    std::vector<std::uint8_t> payload;
};

enum class EncodedVideoReassemblyStatus {
    kIncomplete,
    kComplete,
    kDiscarded,
};

struct EncodedVideoReassemblyResult {
    EncodedVideoReassemblyStatus status = EncodedVideoReassemblyStatus::kIncomplete;
    bool abandoned_incomplete_frame = false;
    bool started_frame = false;
    std::uint32_t dropped_incomplete_frames = 0;
    // Fully received but discarded locally while waiting for a keyframe.
    // `frame` carries metadata only for this result.
    bool discarded_complete_dependency = false;
    std::uint32_t dropped_keyframes = 0;
    std::uint64_t dropped_frame_id = 0;
    bool keyframe_required = false;
    ReassembledEncodedVideoFrame frame;
    std::string error;
};

struct EncodedVideoDropSummary {
    std::uint32_t dropped_incomplete_frames = 0;
    std::uint32_t dropped_keyframes = 0;
    std::uint64_t dropped_frame_id = 0;
};

enum class ReceiverAssemblyPressure {
    kStable,
    kMild,
    kDegraded,
    kSevere,
};

enum class AvailableEncodeBudgetPressure {
    kStable,
    kPressure,
    kSevere,
};

struct ReceiverAssemblyQualityWindow {
    std::uint64_t completed_frames = 0;
    std::uint64_t dropped_frames = 0;
    std::uint64_t dropped_keyframes = 0;
    std::uint64_t reassembly_timeouts = 0;
};

struct ReceiverAssemblyQuality {
    ReceiverAssemblyPressure pressure = ReceiverAssemblyPressure::kStable;
    std::uint32_t loss_per_mille = 0;
    std::uint32_t fps_scale_percent = 100;
};

inline constexpr std::uint32_t kRttRecoveryClearBelowMs = 40;
inline constexpr std::uint32_t kRttRecoverySevereMs = 200;

// Only clear RTT can confirm an increase. A delivering low-rate trial
// can back off once within its original deadline as elevated RTT falls.
enum class RttRecoveryState {
    kUnverified,
    kWatching,
    kClear,
    kPressure,
};

[[nodiscard]] std::string_view rtt_recovery_state_name(RttRecoveryState state) noexcept;

struct ReceiverDecodeCapacitySample {
    bool playback_sample_valid = true;
    std::uint64_t reassembled_frames = 0;
    std::uint64_t decoded_frames = 0;
    std::uint64_t window_ms = 0;
    std::uint32_t current_target_fps = 1;
    std::uint32_t maximum_target_fps = 1;
    bool revision_consistent = false;
    bool source_active = false;
    bool network_stable = false;
    bool hard_pressure = false;
    std::uint64_t rate_revision = 0;
    std::uint64_t source_revision = 0;
    bool displayable_caught_up = false;
    // Only populated with independently healthy transport and visible playback.
    bool queue_trial_allowed = false;
    bool presentation_feedback_available = false;
    std::uint64_t matched_feedback_id = 0;
    bool trial_blocked = false;
    RttRecoveryState rtt_recovery_state = RttRecoveryState::kClear;
    bool playback_interrupted = false;
    bool native_send_queue_empty = true;
    std::uint64_t presented_frames = 0;
    std::uint32_t media_queue_ms = 0;

    // Full frames handed to transport during window_ms at this rate revision.
    // Leave empty when either sender snapshot belongs to another revision.
    std::optional<std::uint64_t> transmitted_frames;
    // Zero selects the legacy cadence policy for peers without usable packet feedback.
    // A measured budget includes the local frame cost even while awaiting a probe.
    std::uint32_t wire_bytes_per_frame = 0;
    std::uint32_t probed_target_fps = 0;
    // Generation of a completed cadence probe usable on a clear path.
    // Zero leaves any historical congestion ceiling in force.
    std::uint64_t clear_probe_generation = 0;
    // A recent non-severe Ping on an independently healthy media path.
    // A reused ACK is only usable while crossing a rate reduction.
    std::optional<std::uint32_t> healthy_media_rtt_queue_ms;
    bool reused_rtt_ack = false;
    // Actual wire budget of the tagged train, before local cadence caps.
    std::uint32_t probed_budget_kbps = 0;
};

enum class FrameRateTrialRollback {
    kNone,
    kPlaybackInterrupted,
    kTransportPressure,
    kRttPressure,
    kQueueGrowth,
    kConfirmationTimeout,
    kInsufficientEvidence,
    kSenderUnderfilled,
};

[[nodiscard]] std::string_view frame_rate_trial_rollback_name(
    FrameRateTrialRollback reason) noexcept;

struct ReceiverDecodeCapacityDecision {
    bool valid = false;
    bool pressure = false;
    bool stable = false;
    bool target_changed = false;
    std::uint32_t observed_decode_fps = 0;
    std::uint32_t target_fps = 1;
    std::uint32_t pressure_windows = 0;
    std::uint32_t stable_windows = 0;
    std::uint64_t decrease_total = 0;
    std::uint64_t increase_total = 0;
    FrameRateTrialRollback trial_rollback = FrameRateTrialRollback::kNone;

    // Delivery evidence is populated on the update that resolves a frame-rate trial.
    bool trial_confirmed = false;
    bool trial_landed = false;
    std::uint64_t trial_observed_ms = 0;
    std::uint64_t trial_sent_frames = 0;
    std::uint64_t trial_delivered_frames = 0;
    std::uint64_t trial_baseline_millifps = 0;
    bool trial_active = false;
    std::uint32_t trial_initial_queue_ms = 0;
    std::uint64_t retry_remaining_ms = 0;
    bool intermediate_retry = false;
    std::uint32_t congestion_ceiling_fps = 0;
};

// Host-side frame-rate controller. Supply consecutive counter deltas from the
// same Host sampling interval and mark rate or source transitions as inconsistent.
// update and reset serialize access internally and retain no references to samples.
class ReceiverDecodeCapacityController final {
public:
    [[nodiscard]] ReceiverDecodeCapacityDecision update(
        const ReceiverDecodeCapacitySample& sample);
    void reset();

private:
    struct DeliveryWindow {
        std::uint64_t elapsed_ms = 0;
        std::uint64_t sent = 0;
        std::uint64_t decoded = 0;
        std::uint64_t presented = 0;

        void observe(const ReceiverDecodeCapacitySample& sample) noexcept;
        [[nodiscard]] std::uint64_t delivered() const noexcept;
        [[nodiscard]] bool tracks_sender() const noexcept;
        [[nodiscard]] bool sustains(std::uint32_t target_fps, std::uint64_t minimum_ms) const noexcept;
    };

    struct SlidingDeliveryWindow {
        static constexpr std::size_t kCapacity = 16;
        struct Slice {
            std::uint64_t window_ms = 0;
            std::uint64_t sent = 0;
            std::uint64_t decoded = 0;
            std::uint64_t presented = 0;
        };
        std::array<Slice, kCapacity> slices{};
        std::size_t head = 0;
        std::size_t count = 0;

        void observe(const ReceiverDecodeCapacitySample& sample) noexcept;
        [[nodiscard]] DeliveryWindow tail_window(std::uint64_t min_window_ms) const noexcept;
    };

    struct FrameRateTrial {
        std::uint32_t baseline_fps = 0;
        std::uint32_t candidate_fps = 0;
        bool budget_trial = false;
        // A clear opening train was clipped by the previous low-rate
        // ceiling after the full cooldown. A second train must corroborate it.
        bool clipped_clear_probe = false;
        bool deferred_rtt_pressure = false;
        bool reduced_for_rtt = false;
        std::uint32_t last_delivered_rtt_ms = 0;
        std::uint32_t initial_queue_ms = 0;
        std::uint32_t elevated_queue_ms = 0;
        std::uint32_t elevated_queue_min_ms = 0;
        std::uint64_t source_revision = 0;
        std::uint64_t baseline_millifps = 0;
        std::uint64_t elapsed_ms = 0;
        std::uint64_t observed_rate_revision = 0;
        DeliveryWindow delivery;
        SlidingDeliveryWindow sliding;

        // Replacing a provisional rate invalidates all delivery at the old
        // rate. A pressure reduction retains the original trial deadline.
        void change_candidate(std::uint32_t fps, std::uint32_t queue_ms, bool reduction) noexcept;
    };

    std::mutex mutex_;
    FrameRateTrial trial_;
    std::uint32_t retry_delivery_fps_ = 0;
    std::uint64_t retry_source_revision_ = 0;
    std::uint32_t congestion_ceiling_fps_ = 0;
    std::uint64_t congestion_ceiling_source_revision_ = 0;
    std::uint32_t restore_guard_samples_ = 0;
    std::uint64_t trial_cooldown_ms_ = 0;
    std::uint32_t failed_trial_fps_ = 0;
    // Keep the opening budget before local ceilings through rollback. A
    // small target alone does not establish that capacity used to be low.
    std::uint32_t last_trial_budget_fps_ = 0;
    std::uint32_t last_trial_budget_kbps_ = 0;
    std::uint64_t last_trial_feedback_id_ = 0;
    std::uint64_t last_clear_trial_probe_generation_ = 0;
    std::size_t low_fps_retry_step_ = 0;
    // Empty until a retry is used. Zero denotes an inconclusive retry
    // without a measured cadence budget.
    std::optional<std::uint32_t> quick_retry_budget_fps_;
    std::uint32_t pressure_windows_ = 0;
    std::uint32_t stable_windows_ = 0;
    std::uint64_t decrease_total_ = 0;
    std::uint64_t increase_total_ = 0;
    struct DecodeWindow {
        std::uint64_t elapsed_ms = 0;
        std::uint64_t reassembled = 0;
        std::uint64_t decoded = 0;
        std::uint32_t progress_samples = 0;
        // A second independent train can support a strictly smaller trial
        // during a long backoff. Both samples belong to this healthy window.
        std::uint64_t retry_probe_generation = 0;
        std::uint32_t retry_probe_fps = 0;
        DeliveryWindow delivery;
        SlidingDeliveryWindow recent_playback;

        void reset_playback() noexcept {
            delivery = {};
            recent_playback.count = 0;
            retry_probe_generation = 0;
            retry_probe_fps = 0;
        }
    } decode_window_;
    std::uint64_t healthy_ms_ = 0;
    std::uint64_t rate_revision_ = 0;
    std::uint64_t source_revision_ = 0;
};

struct StreamRttSignal {
    bool valid = false;
    bool relief = false;
    bool high_pressure = false;
    bool severe_pressure = false;
    std::uint32_t baseline_rtt_ms = 0;
    std::uint32_t queue_delay_ms = 0;
};

enum class SentVideoFrameState { kSending, kCompleted, kDropped };
struct SentVideoFrameMetadata {
    std::uint64_t frame_id = 0;
    std::uint64_t steady_send_time_ms = 0;
    std::uint64_t rate_revision = 0;
    std::uint32_t fps = 0;
    std::uint32_t bitrate_kbps = 0;
    bool keyframe = false;
    SentVideoFrameState state = SentVideoFrameState::kSending;
    std::uint16_t sent_fragments = 0;
};

class SentVideoFrameMetadataRing final {
public:
    explicit SentVideoFrameMetadataRing(std::size_t capacity = 256);

    bool record(const SentVideoFrameMetadata& metadata);
    bool finish(std::uint64_t frame_id, SentVideoFrameState state, std::uint16_t fragments);
    [[nodiscard]] std::optional<SentVideoFrameMetadata> find(std::uint64_t frame_id) const;
    void clear();

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;

private:
    std::size_t capacity_ = 0;
    std::deque<SentVideoFrameMetadata> entries_;
};

enum class ReceiverFeedbackFreshness {
    kFresh,
    kDelayed,
    kExpired,
    kStaleRevision,
    kUnknownFrame,
};

struct ReceiverFeedbackAssessment {
    ReceiverFeedbackFreshness freshness = ReceiverFeedbackFreshness::kUnknownFrame;
    std::uint64_t feedback_age_ms = 0;
    std::uint64_t fresh_limit_ms = 250;
    std::uint64_t expired_limit_ms = 1000;
};

struct MediaTransportArrival {
    std::uint64_t transport_sequence = 0;
    std::uint64_t receiver_steady_us = 0;
};

struct MediaTransportFeedbackBatch {
    std::uint64_t feedback_id = 0;
    std::uint64_t observed_rate_revision = 0;
    std::vector<MediaTransportArrival> arrivals;
};

class MediaTransportFeedbackRecorder final {
public:
    bool record(
        std::uint64_t transport_sequence,
        std::uint64_t receiver_steady_us,
        std::uint64_t observed_rate_revision);
    [[nodiscard]] bool feedback_due(std::uint64_t receiver_steady_us) const;
    [[nodiscard]] std::optional<MediaTransportFeedbackBatch> take_feedback(
        std::uint64_t receiver_steady_us);
    void reset();

    [[nodiscard]] std::size_t pending_arrivals() const noexcept;

private:
    std::uint64_t next_feedback_id_ = 1;
    std::uint64_t last_transport_sequence_ = 0;
    std::uint64_t last_feedback_us_ = 0;
    std::uint64_t next_feedback_due_us_ = 0;
    std::uint64_t observed_rate_revision_ = 0;
    std::deque<MediaTransportArrival> pending_;
};

struct SentMediaTransportPacket {
    std::uint64_t transport_sequence = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t steady_send_us = 0;
    std::uint64_t rate_revision = 0;
    std::size_t wire_bytes = 0;
    bool keyframe = false;
    bool first_packet = false;
    std::uint32_t target_fps = 0;
    std::uint32_t target_bitrate_kbps = 0;
    bool application_limited = false;
    std::uint64_t probe_generation = 0;
    // Host monotonic timestamp before handing the packet to the transport.
    std::uint64_t send_begin_us = 0;
};

struct MediaTransportEstimate {
    bool feedback_fresh = false;
    std::uint64_t feedback_sample_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint32_t acknowledged_bitrate_kbps = 0;
    std::uint32_t loss_per_mille = 0;
    std::uint32_t queue_delay_ms = 0;
    std::uint64_t feedback_age_ms = 0;
    std::size_t in_flight_bytes = 0;
    std::uint64_t acknowledged_packets = 0;
    std::uint64_t lost_packets = 0;
    std::uint64_t expired_in_flight_packets = 0;
    std::uint64_t expired_in_flight_bytes = 0;
    std::uint64_t ignored_feedback = 0;
    bool delivery_rate_valid = false;
    bool application_limited = true;
    std::uint32_t delivery_bitrate_kbps = 0;
    std::uint64_t feedback_interval_us = 0;
    std::uint64_t feedback_jitter_us = 0;
    std::uint64_t feedback_round_trip_us = 0;
    std::uint64_t latest_acknowledged_sequence = 0;
    std::size_t acknowledged_batch_bytes = 0;
    std::uint64_t probe_generation = 0;
    std::uint32_t probe_delivery_bitrate_kbps = 0;
    std::size_t probe_acknowledged_bytes = 0;
    bool probe_rate_valid = false;
    // Local snapshot provenance; packet expiry also schedules blocked admission.
    std::uint64_t sampled_host_us = 0, last_feedback_host_us = 0;
    std::uint64_t last_sent_sequence = 0, oldest_in_flight_sent_us = 0;
    // Exact current-revision timing match and the portion excluded by its causal bound.
    std::uint64_t matched_feedback_id = 0;
    std::uint32_t bounded_queue_excess_ms = 0;
    // Last exact packet's wire bits divided by Host handoff-to-ACK time.
    // Zero means unavailable. This can qualify a probe, never a rate increase.
    std::uint32_t matched_packet_kbps = 0;
    // Latest exact arrival matched to a live send in this connection, even
    // after a rate change. Only retires sender debt, never qualifies a probe.
    std::uint64_t serviced_sequence = 0;
};

// Diagnostic only: one latest applied packet, not a packet history or a
// cross-clock one-way latency measurement. Sampling never changes adaptation.
struct MediaTransportTimingSample {
    std::uint64_t sample_count = 0;
    std::uint64_t feedback_id = 0;
    std::uint64_t transport_sequence = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t sent_rate_revision = 0;
    std::uint64_t feedback_rate_revision = 0;
    std::uint64_t feedback_host_us = 0;
    std::uint64_t steady_send_us = 0;
    std::uint64_t receiver_steady_us = 0;
    std::uint64_t anchor_send_us = 0;
    std::uint64_t anchor_arrival_us = 0;
    double relative_transit_us = 0.0;
    double smoothed_relative_transit_us = 0.0;
    // Lower baseline projected by the learned clock rate, not a lifetime min.
    double minimum_smoothed_relative_transit_us = 0.0;
    std::uint32_t queue_delay_ms = 0;
    double clock_rate_ppm = 0.0;
    bool clock_rate_ready = false;
    std::uint32_t raw_queue_ms = 0;
    std::uint32_t feedback_bound_ms = 0;
    // Host-local handoff-to-ACK time for this matched packet. Zero means unavailable.
    std::uint64_t handoff_to_feedback_us = 0;
};

// Call only on the periodic diagnostic path, never for each packet. The RTT
// value is the latest independent RTT snapshot, not this packet's RTT.
[[nodiscard]] std::string format_media_transport_timing_sample(
    const MediaTransportTimingSample& sample,
    std::uint64_t log_host_us,
    std::uint32_t rtt_queue_latest_ms);

class MediaTransportEstimator final {
public:
    explicit MediaTransportEstimator(std::size_t sent_capacity = 4096);
    ~MediaTransportEstimator();

    MediaTransportEstimator(const MediaTransportEstimator&) = delete;
    MediaTransportEstimator& operator=(const MediaTransportEstimator&) = delete;

    bool record_sent(const SentMediaTransportPacket& packet);
    bool apply_feedback(
        const MediaTransportFeedbackBatch& feedback,
        std::uint64_t host_steady_us,
        std::uint64_t current_rate_revision);
    [[nodiscard]] MediaTransportEstimate snapshot(
        std::uint64_t host_steady_us,
        std::uint32_t smoothed_rtt_ms) const;
    [[nodiscard]] std::optional<MediaTransportTimingSample> timing_snapshot() const;
    void reset();

private:
    bool apply_validated_feedback_locked(const MediaTransportFeedbackBatch& feedback,
        std::uint64_t host_steady_us, std::uint64_t current_rate_revision);
    void finish_early_feedback_locked(const SentMediaTransportPacket* packet);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class MediaNetworkPressure {
    kStable,
    kMild,
    kSevere,
};

struct MediaSendDemand {
    std::size_t pending_bytes = 0;
    std::uint32_t target_fps = 0;
    std::uint64_t receiver_frame_period_us = 0;
    bool token_limited = false;
    bool resource_limited = false;
    std::uint64_t probe_end_sequence = 0;
};

struct MediaCongestionSample {
    std::uint64_t now_steady_ms = 0;
    std::uint32_t encoder_target_bitrate_kbps = 0;
    // Demand-derived lower bound for the pacing cap (see
    // resolve_media_pacing_floor_kbps). 0 disables the floor. Only network
    // evidence (queue, loss, RTT) may drain the cap below it, and it is
    // restored after a hold once that pressure has cleared.
    std::uint32_t pacing_floor_kbps = 0;
    std::uint32_t smoothed_rtt_ms = 0;
    std::uint32_t rtt_queue_delay_ms = 0;
    std::uint64_t rtt_sample_id = 0;
    // Host monotonic time of this Ping ACK, in milliseconds. Zero means absent.
    std::uint64_t rtt_ack_steady_ms = 0;
    bool rtt_fresh = false;
    bool local_backpressure = false;
    bool native_send_queue_blocked = false;
    MediaTransportEstimate transport;
    bool recovery_budget_blocked = false;
    bool media_channel_open = false;
    std::size_t buffered_amount = 0;
    MediaSendDemand demand;
    // Periodic Host measurements. Source identity fences cost and probe history.
    std::uint64_t source_revision = 0;
    std::uint64_t rate_revision = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t codec = 0;
    std::uint32_t mean_frame_wire_bytes = 0;
    std::uint32_t maximum_fps = 0;
    bool presentation_advanced = false;
    bool cadence_probe_allowed = false;
};

enum class MediaRecoveryProbePhase {
    kNone,
    kProbing,
    kConfirmed,
    kCancelled,
    kAwaitingClear,
};

// Stable numeric diagnostics for the most recent probe generation.
enum class MediaProbeStop {
    kNone,
    kSourceChanged,
    kControlProtection,
    kBelowFloor,
    kTimeout,
    kPressure,
    kChannelClosed,
    kInvalidTrain,
    kRtt,
    kIneligible,
};
struct MediaRecoveryProbe {
    std::uint64_t generation = 0;
    MediaRecoveryProbePhase phase = MediaRecoveryProbePhase::kNone;
    std::size_t wire_budget_bytes = 0;
    std::uint32_t baseline_rate_kbps = 0;
    bool recovery = true;
    // Nonzero for a bounded train on an ordinary desktop frame. This is the
    // requested test rate. Only matched packet arrivals establish a budget.
    std::uint32_t cadence_probe_kbps = 0;
    MediaProbeStop stop = MediaProbeStop::kNone;
};

struct RttRecoveryObservation {
    RttRecoveryState state = RttRecoveryState::kUnverified;
    std::optional<double> trend_ms_per_second;
    std::size_t sample_count = 0;
    // Reports a transition on the periodic update that observed it.
    bool state_changed = false;
};

struct MediaCongestionDecision {
    std::uint64_t decision_revision = 0;
    MediaNetworkPressure pressure = MediaNetworkPressure::kStable;
    std::uint32_t pacing_bitrate_kbps = 0;
    // Limit a low-rate frame's burst without adding any byte credit.
    std::uint32_t low_rate_burst_kbps = 0;
    bool probe = false;
    bool backoff = false;
    bool isolated_loss = false;
    bool reduce_fps = false;
    std::uint64_t probe_count = 0;
    std::uint64_t backoff_count = 0;
    MediaRecoveryProbe recovery_probe;
    std::size_t in_flight_limit_bytes = 0;
    std::uint64_t feedback_horizon_us = 0;
    std::uint64_t queue_allowance_us = 0;
    std::uint64_t receiver_frame_period_us = 0;
    bool delivery_rate_valid = false;
    std::uint32_t pacing_floor_kbps = 0;
    // Why the pacing cap last moved (persists until the next change):
    // bootstrap_seed, measured_congestion_drain,
    // local_backpressure_floor_hold, demand_floor_restored,
    // measured_headroom_probe, media_probe_confirmed.
    std::string cap_reason;
    std::string reason;
    RttRecoveryObservation rtt_recovery;
    std::uint32_t media_budget_kbps = 0;
    std::uint32_t wire_bytes_per_frame = 0;
    std::uint32_t budget_target_fps = 0;
    bool budget_cut = false;
    bool budget_probed = false;
    bool clear_probe_budget = false;
    // Host-local permission to try a cadence supported by a completed train
    // while older media packets are still draining. Playback must still confirm it.
    bool draining_probe_budget = false;
};

// Pacing floor for an encoder target/max. Codec-agnostic: the encoder budget
// already carries any per-codec scaling. Headroom lets motion bursts and
// keyframes exceed the average encoder rate without waiting on the token bucket.
inline constexpr std::uint32_t kMediaPacingFloorHeadroomPercent = 125;
inline constexpr std::uint32_t kClearLowFpsProbeCeiling = 14;
[[nodiscard]] std::uint32_t resolve_media_pacing_floor_kbps(
    std::uint32_t encoder_target_kbps, std::uint32_t encoder_max_kbps);

class MediaCongestionController final {
public:
    [[nodiscard]] MediaCongestionDecision update(const MediaCongestionSample& sample);
    [[nodiscard]] MediaCongestionDecision on_feedback(
        const MediaTransportEstimate& estimate, const MediaSendDemand& demand,
        std::uint64_t now_ms);
    void reset();

private:
    void update_rtt_recovery_locked(const MediaCongestionSample& sample);
    void observe_media_queue_locked(const MediaCongestionSample& sample);
    bool periodic_queue_pressure_locked(const MediaCongestionSample& sample);
    bool protected_probe_ready_locked(const MediaCongestionSample& sample);
    MediaCongestionDecision update_locked(
        const MediaCongestionSample& sample,
        bool native_queue_vote,
        bool periodic,
        bool periodic_queue_pressure);
    std::mutex mutex_;
    MediaCongestionSample latest_;
    MediaCongestionDecision decision_;
    MediaSampleWindow delivery_samples_;
    MediaSampleWindow queue_noise_;
    std::uint64_t next_probe_ms_ = 0;
    std::uint64_t queue_allowance_us_ = 0;
    std::uint32_t confirmed_rate_kbps_ = 0;
    std::uint32_t bootstrap_rate_kbps_ = 0;
    std::uint32_t rtt_pressure_rounds_ = 0;
    std::uint32_t media_queue_pressure_rounds_ = 0;
    std::uint32_t pacing_bitrate_kbps_ = 0;
    std::uint32_t consecutive_loss_windows_ = 0;
    std::uint64_t probe_count_ = 0;
    std::uint64_t backoff_count_ = 0;
    std::uint64_t periodic_ack_id_ = 0, periodic_rtt_id_ = 0;
    std::uint64_t periodic_queue_ack_ms_ = 0;
    std::uint32_t periodic_queue_ms_ = 0;
    std::uint64_t last_transport_feedback_sample_id_ = 0;
    std::uint64_t last_rtt_sample_id_ = 0;

    struct RttRecoveryPoint {
        std::uint64_t ack_steady_ms = 0;
        std::uint32_t queue_delay_ms = 0;
    };
    static constexpr std::size_t kRttRecoveryPointLimit = 5;
    std::array<RttRecoveryPoint, kRttRecoveryPointLimit> rtt_recovery_points_{};
    std::size_t rtt_recovery_point_count_ = 0;
    std::uint64_t last_recovery_rtt_sample_id_ = 0;
    std::uint64_t last_recovery_rtt_ack_ms_ = 0;

    struct MediaQueueDrain {
        std::uint64_t feedback_id = 0;
        std::uint64_t first_ms = 0;
        std::uint64_t last_ms = 0;
        std::uint64_t first_queue_ms = 0;
        std::uint64_t last_queue_ms = 0;
        unsigned decreases = 0;
    } media_queue_drain_;
    // The early train is available once per elevated queue episode.
    bool draining_probe_used_ = false;
    bool draining_probe_ = false;
    std::uint64_t draining_probe_queue_floor_ms_ = 0;

    MediaRecoveryProbe recovery_probe_;
    std::uint64_t recovery_probe_started_ms_ = 0;
    std::uint32_t recovery_probe_original_rate_ = 0;
    std::uint32_t media_budget_kbps_ = 0;
    std::uint32_t frame_wire_bytes_ = 0;
    std::uint64_t budget_probe_ack_ms_ = 0;
    // Only kAwaitingClear holds a rate. The original ACK starts the budget TTL.
    std::uint32_t held_probe_kbps_ = 0;
    std::uint64_t held_feedback_id_ = 0;
    std::uint64_t last_presentation_ms_ = 0;
    std::uint64_t cadence_probe_revision_ = 0;
    std::uint32_t cadence_probe_ceiling_fps_ = 0;
    bool deep_cap_recovery_ = false;
    bool budget_cut_pending_ = false;
    struct AppliedBudgetCut {
        std::uint32_t target_fps = 0;
        std::uint64_t matched_feedback_id = 0;
        std::uint64_t rtt_sample_id = 0;
    } last_budget_cut_;
    std::uint64_t last_backoff_sample_ms_ = 0;
    std::uint64_t last_network_drain_ms_ = 0;
    enum class PressureBackoff { kNone, kLocal, kNetwork };
    PressureBackoff pressure_backoff_ = PressureBackoff::kNone;
    bool protecting_control_path_ = false;
    std::uint64_t observed_expired_packets_ = 0;
};

// Independent constraints use the same previous cadence, never sequential
// subtraction. Recovery cannot override a pressure cap in the same tick.
[[nodiscard]] std::uint32_t select_stream_target_fps(
    std::uint32_t current_fps, bool encoder_pressure,
    const MediaCongestionDecision& network,
    const ReceiverDecodeCapacityDecision& capacity);

constexpr std::uint32_t kAdaptiveStreamBitrateFloorKbps = 400;
constexpr std::uint32_t kBitrateFirstMinFps = 8;

struct AdaptiveStreamTargetInput {
    std::uint32_t current_fps = 1;
    std::uint32_t current_bitrate_kbps = 0;
    std::uint32_t profile_ceiling_bitrate_kbps = 0;
    std::uint32_t bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps;
    bool hot_rate_control_supported = false;
    bool encoder_pressure = false;
    bool relief_window = false;
    MediaCongestionDecision network;
    ReceiverDecodeCapacityDecision capacity;
};

struct AdaptiveStreamTargetDecision {
    std::uint32_t target_fps = 1;
    std::uint32_t target_bitrate_kbps = 0;
    std::uint32_t target_max_bitrate_kbps = 0;
    bool bitrate_first_active = false;
    bool bitrate_changed = false;
};

// Coordinates bitrate-first adaptation with cadence selection. When live
// encoder rate-control updates are supported, mild/moderate network cuts lower
// encoder bitrate toward the measured media budget while holding a responsive
// FPS floor; once bitrate reaches its floor, or on decode/encoder pressure,
// cadence drops normally (down to 1 FPS under severe limits).
[[nodiscard]] AdaptiveStreamTargetDecision resolve_adaptive_stream_targets(
    const AdaptiveStreamTargetInput& input);

struct PacedEncodedVideoFrame {
    MediaFrameTrace trace;
    bool native_rtp = false;
    std::uint64_t frame_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint64_t capture_region_revision = 1;
    std::uint8_t codec = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t timestamp_ms = 0;
    std::uint32_t target_fps = 0;
    std::uint32_t target_bitrate_kbps = 0;
    std::uint64_t keyframe_refresh_generation = 0;
    // Optional settled-picture refresh, including one that fell back to a
    // normal IDR. Recovery frames displace these before taking encoder capacity.
    bool optional_quality_refresh = false;
    // Uses the long still-frame send deadline. Set only when the extra budget
    // was actually applied.
    bool quality_still_refresh = false;
    // Local-only dependency lease, assigned by the pacer on admission.
    std::uint64_t recovery_generation = 0;
    bool recovery_frame = false;
    bool keyframe = false;
    std::uint32_t content_rect_x = 0;
    std::uint32_t content_rect_y = 0;
    std::uint32_t content_rect_width = 0;
    std::uint32_t content_rect_height = 0;
    std::vector<std::uint8_t> payload;
    std::uint64_t enqueued_us = 0;
};

struct MediaPacerSendResult {
    bool accepted = false;
    bool queued = false;
    std::size_t buffered_amount = 0;
};

struct MediaPacerTransportState {
    bool open = false;
    std::size_t buffered_amount = 0;
};

enum class MediaPacerFrameEventType {
    kSent,
    kDropped,
    kKeyframeRequired,
};

struct MediaPacerFrameEvent {
    MediaPacerFrameEventType type = MediaPacerFrameEventType::kDropped;
    std::uint64_t frame_id = 0;
    std::uint64_t rate_revision = 0;
    std::uint32_t target_fps = 0;
    std::uint32_t target_bitrate_kbps = 0;
    std::uint64_t keyframe_refresh_generation = 0;
    bool keyframe = false;
    std::uint16_t sent_fragments = 0;
    std::uint16_t fragment_count = 0;
    std::size_t wire_bytes = 0;
    std::uint32_t pacing_bitrate_kbps = 0;
    std::uint64_t pacing_duration_ms = 0;
    std::uint64_t deadline_ms = 0;
    std::uint64_t elapsed_us = 0;
    std::string reason;
};

enum class MediaBufferTargetReason { kBootstrap, kMeasuredService, kCongestion, kResourceLimit };

struct MediaPacerTelemetry {
    std::uint32_t pacing_bitrate_kbps = 0;
    std::uint32_t smoothed_rtt_ms = 0;
    std::size_t in_flight_bytes = 0;
    std::size_t in_flight_limit_bytes = 0;
    std::size_t buffered_limit_bytes = 0;
    std::size_t active_depth = 0;
    std::size_t pending_depth = 0;
    std::uint64_t packets_sent = 0;
    std::uint64_t frames_sent = 0;
    std::uint64_t deadline_drops = 0;
    std::uint64_t frame_budget_rejections = 0;
    std::uint64_t pacing_token_deadline_drops = 0;
    std::uint64_t in_flight_deadline_drops = 0;
    std::uint64_t buffered_deadline_drops = 0;
    std::uint64_t channel_deadline_drops = 0;
    std::uint64_t send_failures = 0;
    std::uint64_t in_flight_timeouts = 0;
    bool keyframe_required = false;
    std::uint64_t recovery_generation = 1;
    std::uint64_t dependency_pending_drops = 0;
    std::uint64_t suppressed_keyframe_requests = 0;
    std::uint64_t budget_revision = 0;
    std::uint64_t next_admission_ms = 0;
    std::uint64_t rejected_wire_bytes = 0;
    std::uint64_t probe_wire_bytes = 0;
    // Accepted sends in this probe generation, independent of receiver ACKs.
    std::uint32_t probe_packets_sent = 0;
    std::uint64_t budget_retry_attempt = 0;
    std::size_t pending_bytes = 0;
    std::size_t active_bytes = 0;
    std::size_t retained_bytes = 0;
    std::size_t reserved_bytes = 0;
    std::size_t queue_target_frames = 1;
    std::size_t queue_target_bytes = 0;
    std::uint64_t queue_target_us = 0;
    std::uint64_t oldest_pending_us = 0;
    std::uint64_t timer_lateness_us = 0;
    bool high_resolution_wait = false;
    std::uint64_t token_wait_total_us = 0;
    bool frame_token_limited = false;
    std::uint64_t probe_end_sequence = 0;
    std::uint32_t target_fps = 0;
    bool resource_limited = false;
    bool congested = false;
    MediaBufferTargetReason buffer_target_reason = MediaBufferTargetReason::kBootstrap;
    [[nodiscard]] MediaSendDemand demand() const;
};

inline constexpr std::uint64_t kMediaPacerMaximumFrameDeadlineMs = 5000;
inline constexpr std::uint64_t kMediaPacerRecoveryFrameDeadlineMs = 10000;
// One settled-desktop IDR may cross a slow path. Later frames keep the shorter deadlines.
inline constexpr std::uint64_t kMediaPacerStillFrameDeadlineMs = 30000;
inline constexpr std::uint64_t kEncodedVideoReassemblyTimeoutMs =
    kMediaPacerMaximumFrameDeadlineMs + 500;
inline constexpr std::uint64_t kEncodedKeyframeReassemblyTimeoutMs =
    kMediaPacerRecoveryFrameDeadlineMs + 500;

enum class MediaAdmissionState {
    kReady, kWaitCapacity, kWaitRecovery, kBudgetInfeasible, kStopped, kInvalidFrame
};
struct MediaAdmissionResult {
    MediaAdmissionState state = MediaAdmissionState::kStopped;
    std::uint64_t budget_revision = 0;
    std::uint64_t next_check_ms = 0;
    std::string detail;
    [[nodiscard]] bool ready() const { return state == MediaAdmissionState::kReady; }
};

struct MediaPacerFrameBudget {
    std::uint64_t pacing_duration_ms = 0;
    std::uint64_t guard_duration_ms = 0;
    std::uint64_t deadline_ms = 0;
    bool feasible = false;
};

[[nodiscard]] MediaPacerFrameBudget resolve_media_pacer_frame_budget(
    std::size_t wire_bytes,
    std::uint32_t pacing_bitrate_kbps,
    std::uint32_t smoothed_rtt_ms,
    bool recovery_frame = false,
    bool still_reference = false);

// A settled desktop may replace a soft held picture with one nominal-bitrate
// IDR. The check does not change the submission cadence.
struct StaticStillRefreshInput {
    bool source_static = false;
    bool path_clear = false;
    std::uint32_t held_bitrate_kbps = 0;
    std::uint32_t still_bitrate_kbps = 0;
    std::uint64_t source_revision = 0;
    std::uint64_t requested_revision = 0;
};

[[nodiscard]] bool static_still_refresh_due(const StaticStillRefreshInput& input) noexcept;

constexpr std::size_t kMaxNavigationThumbnailJpegBytes = 512U * 1024U;

struct NavigationThumbnailView {
    std::uint64_t catalog_revision = 0;
    std::uint64_t thumbnail_revision = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string_view display_id;
    std::span<const std::uint8_t> jpeg;
};

struct NavigationThumbnail {
    std::uint64_t catalog_revision = 0;
    std::uint64_t thumbnail_revision = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string display_id;
    std::vector<std::uint8_t> jpeg;
};

bool serialize_navigation_thumbnail(
    const NavigationThumbnailView& thumbnail,
    std::vector<std::uint8_t>* packet,
    std::string* error_detail);

bool parse_navigation_thumbnail(
    std::span<const std::uint8_t> packet,
    NavigationThumbnail* thumbnail,
    std::string* error_detail);

class MediaPacingBudget final {
public:
    void update_rate(std::uint32_t pacing_bitrate_kbps, std::uint64_t now_steady_us);
    [[nodiscard]] std::uint64_t delay_until_available_us(
        std::size_t wire_bytes,
        std::uint64_t now_steady_us);
    bool consume(std::size_t wire_bytes, std::uint64_t now_steady_us);
    void observe_wait(std::uint64_t requested_us, std::uint64_t elapsed_us);
    void suspend(std::uint64_t now_steady_us);
    void set_window_limit(std::size_t bytes);
    [[nodiscard]] std::uint64_t lateness_us() const;
    void reset();

private:
    void refill(std::uint64_t now_steady_us);

    std::uint32_t pacing_bitrate_kbps_ = 0;
    std::uint64_t last_refill_us_ = 0;
    double tokens_bytes_ = 0.0;
    double burst_bytes_ = 0.0;
    bool initialized_ = false;
    std::size_t window_limit_bytes_ = 1024 * 1024;
    MediaSampleWindow lateness_;
};

using MediaPacerSendCallback =
    std::function<MediaPacerSendResult(std::span<const std::uint8_t>)>;
using MediaPacerTransportStateCallback = std::function<MediaPacerTransportState()>;
using MediaPacerPacketSentCallback = std::function<void(const SentMediaTransportPacket&)>;
using MediaPacerFrameEventCallback = std::function<void(const MediaPacerFrameEvent&)>;
using MediaPacerCapacityCallback = std::function<void()>;
// Called only for blocked in-flight admission, outside the pacer mutex. The
// estimator and callback owner must outlive stop(); no network wait is allowed.
using MediaPacerInFlightRefreshCallback =
    std::function<MediaTransportEstimate(std::uint64_t, std::uint32_t)>;

class DesktopMediaSendPacer final {
public:
    class EncodeReservation final {
    public:
        EncodeReservation() = default;
        EncodeReservation(EncodeReservation&& other) noexcept;
        EncodeReservation& operator=(EncodeReservation&& other) noexcept;
        ~EncodeReservation();
        explicit operator bool() const { return owner_ != nullptr; }
        [[nodiscard]] std::size_t payload_limit_bytes() const;
        std::vector<std::uint8_t> payload;
        MediaAdmissionResult submit(PacedEncodedVideoFrame frame);
    private:
        friend class DesktopMediaSendPacer;
        DesktopMediaSendPacer* owner_ = nullptr;
        std::uint64_t generation_ = 0;
        void release();
    };
    DesktopMediaSendPacer();
    ~DesktopMediaSendPacer();

    DesktopMediaSendPacer(const DesktopMediaSendPacer&) = delete;
    DesktopMediaSendPacer& operator=(const DesktopMediaSendPacer&) = delete;

    bool start(
        MediaPacerSendCallback send_callback,
        MediaPacerTransportStateCallback transport_state_callback,
        MediaPacerPacketSentCallback packet_sent_callback,
        MediaPacerFrameEventCallback frame_event_callback,
        MediaPacerCapacityCallback capacity_callback = {},
        MediaFrameTraceRecorder* trace_recorder = nullptr,
        MediaPacerInFlightRefreshCallback in_flight_refresh_callback = {});
    void stop();
    // Source/capture recovery stays in the current feedback sequence space.
    // Pass true only when both transport feedback endpoints start a new epoch.
    void reset(bool reset_transport_sequence = false);
    void update_budget(
        std::uint32_t pacing_bitrate_kbps,
        std::uint32_t smoothed_rtt_ms,
        std::size_t in_flight_bytes,
        const MediaRecoveryProbe* recovery_probe = nullptr,
        const MediaCongestionDecision* policy = nullptr,
        const MediaTransportEstimate* estimate = nullptr);
    void update_policy(const MediaCongestionDecision& decision,
        std::uint32_t smoothed_rtt_ms, std::size_t in_flight_bytes,
        const MediaTransportEstimate* estimate = nullptr);
    [[nodiscard]] EncodeReservation reserve_encode();
    void observe_ack_progress(std::uint64_t acknowledged_packets);
    void notify_writable();

    [[nodiscard]] MediaAdmissionResult admission() const;
    // When recovery is preferred, drop queued optional-quality frames under
    // the same lock that then reads admission. A frame already being sent is
    // left to finish.
    [[nodiscard]] MediaAdmissionResult admit_encode(bool recovery_preferred);
    [[nodiscard]] MediaAdmissionResult submit_frame(PacedEncodedVideoFrame frame);
    [[nodiscard]] bool can_accept_frame() const;
    // Drops queued optional-quality frames, and P-frames that follow one,
    // before a recovery IDR asks for encoder capacity.
    void discard_optional_quality_pending();
    bool submit(PacedEncodedVideoFrame frame, std::string* error_detail = nullptr);
    [[nodiscard]] MediaPacerTelemetry telemetry() const;

private:
    MediaAdmissionResult submit_reserved(PacedEncodedVideoFrame frame, std::uint64_t generation);
    void cancel_reservation(std::uint64_t generation, std::vector<std::uint8_t> payload);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class DesktopStreamEndpointRole {
    kHost,
    kController,
};

enum class DesktopStreamHealth {
    kIdle,
    kCaptureStartupStalled,
    kEncoderStartupStalled,
    kTransmitStartupStalled,
    kReceiveStartupStalled,
    kPlaybackStartupStalled,
    kSendFailures,
    kSendBackpressure,
    kDecodeFailures,
    kRenderFailures,
    kEncodeBackpressure,
    kDirectPipeWriteFailures,
    kNetworkLoss,
    kRelayLoss,
    kPlaybackBacklog,
    kRelayPath,
    kDirectNatPath,
    kHealthy,
};

struct DesktopStreamHealthSample {
    DesktopStreamEndpointRole role = DesktopStreamEndpointRole::kHost;
    bool startup_tracking = false;
    std::uint64_t startup_elapsed_ms = 0;
    std::uint64_t startup_timeout_ms = 0;
    std::uint32_t captured_frames_total = 0;
    std::uint32_t encode_submit_attempts_total = 0;
    std::uint32_t encoded_frames_total = 0;
    std::uint32_t transmitted_frames_total = 0;
    std::uint32_t received_frames_total = 0;
    std::uint32_t reassembled_frames_total = 0;
    std::uint32_t delivered_frames_total = 0;
    bool relay_path = false;
    bool direct_nat_path = false;
    bool encode_backpressure = false;
    std::uint32_t encode_failures = 0;
    std::uint32_t transmit_failures = 0;
    std::uint32_t transmit_backpressure = 0;
    std::uint32_t decode_failures = 0;
    std::uint32_t render_failures = 0;
    std::uint32_t receiver_loss_per_mille = 0;
    std::uint32_t transmitted_frames = 0;
    std::uint32_t received_frames = 0;
    std::uint32_t rendered_frames = 0;
    bool direct_pipe_connected = false;
    std::uint32_t direct_pipe_write_failures = 0;
    std::uint64_t direct_pipe_writer_frames = 0;
    std::uint64_t direct_pipe_reader_frames = 0;
    std::uint64_t direct_pipe_backlog = 0;
};

[[nodiscard]] DesktopStreamHealth classify_desktop_stream_health(
    const DesktopStreamHealthSample& sample);
[[nodiscard]] std::string_view desktop_stream_health_name(
    DesktopStreamHealth health) noexcept;

[[nodiscard]] ReceiverFeedbackAssessment assess_receiver_feedback(
    const std::optional<SentVideoFrameMetadata>& sent_frame,
    std::uint64_t now_steady_ms,
    std::uint32_t smoothed_rtt_ms,
    std::uint64_t observed_rate_revision,
    std::uint64_t current_rate_revision);

class EncodedVideoFrameReassembler {
public:
    [[nodiscard]] EncodedVideoReassemblyResult push(
        const EncodedVideoFragmentView& fragment,
        std::uint64_t now_ms);
    [[nodiscard]] EncodedVideoDropSummary require_keyframe();
    void reset();

    [[nodiscard]] bool has_incomplete_frame() const;
    [[nodiscard]] bool requires_keyframe() const;
    [[nodiscard]] std::uint64_t started_at_ms() const;
    [[nodiscard]] std::uint64_t incomplete_frame_id() const;
    [[nodiscard]] bool expired(std::uint64_t now_steady_ms) const;
    [[nodiscard]] bool keyframe_progressing(std::uint64_t now_steady_ms, std::uint32_t srtt_ms) const;

private:
    void clear_current_frame();

    ReassembledEncodedVideoFrame frame_;
    std::uint16_t next_fragment_index_ = 0;
    std::uint16_t fragment_count_ = 0;
    std::uint32_t total_payload_bytes_ = 0;
    std::size_t received_payload_bytes_ = 0;
    std::uint64_t started_at_ms_ = 0;
    std::uint64_t last_progress_ms_ = 0;
    std::uint64_t discarded_frame_id_ = 0;
    bool awaiting_keyframe_ = true;
};

[[nodiscard]] ReceiverAssemblyQuality evaluate_receiver_assembly_quality(
    const ReceiverAssemblyQualityWindow& window);
[[nodiscard]] std::uint32_t saturating_reduce_stream_target_fps(
    std::uint32_t current_fps,
    std::uint32_t decrement);
[[nodiscard]] StreamRttSignal evaluate_stream_rtt_signal(
    std::uint32_t latest_rtt_ms,
    std::uint32_t minimum_rtt_ms,
    std::uint32_t relief_queue_delay_ms,
    std::uint32_t high_queue_delay_ms,
    std::uint32_t severe_queue_delay_ms);
[[nodiscard]] std::uint32_t resolve_available_encode_budget_gap(
    std::uint32_t captured_frames,
    std::uint32_t encoded_frames,
    std::uint32_t target_budget_frames);
[[nodiscard]] AvailableEncodeBudgetPressure evaluate_available_encode_budget_pressure(
    std::uint32_t captured_frames,
    std::uint32_t encoded_frames,
    std::uint32_t target_budget_frames);

bool build_encoded_video_fragment_plan(
    const EncodedVideoFrameView& frame,
    std::size_t max_packet_bytes,
    EncodedVideoFragmentPlan* plan,
    std::string* error_detail = nullptr);

bool serialize_encoded_video_fragment(
    const EncodedVideoFrameView& frame,
    const EncodedVideoFragmentPlan& plan,
    std::uint16_t fragment_index,
    std::uint64_t transport_sequence,
    std::vector<std::uint8_t>* packet,
    std::string* error_detail = nullptr);

bool parse_encoded_video_fragment(
    std::span<const std::uint8_t> packet,
    EncodedVideoFragmentView* fragment,
    std::string* error_detail = nullptr);

}  // namespace redclaw::net
