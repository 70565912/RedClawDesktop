#include "redclaw/net/video_frame_transport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include "media_transport_limits.h"

namespace redclaw::net {
namespace {
using transport_detail::resolve_transport_in_flight_expiry_us;
constexpr std::uint64_t kTransportFeedbackIntervalUs = 100000;
constexpr std::size_t kTransportFeedbackPacketTrigger = 32;
constexpr std::size_t kTransportFeedbackPacketLimit = 64;
constexpr std::uint64_t kTransportEstimateWindowUs = 500000;
constexpr std::uint64_t kQueueBoundMaxGapUs = 5000000;

// A fixed clock offset cancels in transit deltas; a clock *rate* difference
// does not. Estimate that slow trend from the lower envelope, not the latest
// packet or a periodic queue reset. Median long-baseline slopes reject a short
// queue/jitter burst. Storage and work are bounded; fitting runs once per 10 s.
class TransitClockRate final {
public:
    void observe(std::uint64_t send_us, double transit_us) {
        if (bucket_start_us_ == 0) {
            bucket_start_us_ = send_us;
            bucket_min_ = {send_us, transit_us};
            return;
        }
        if (send_us < bucket_start_us_) return;
        if (send_us - bucket_start_us_ < kBucketUs) {
            if (transit_us < bucket_min_.transit_us) bucket_min_ = {send_us, transit_us};
            return;
        }
        points_[next_] = bucket_min_;
        next_ = (next_ + 1) % points_.size();
        count_ = std::min(count_ + 1, points_.size());
        bucket_start_us_ = send_us;
        bucket_min_ = {send_us, transit_us};

        if (count_ < points_.size()) return;
        // Use staggered ~30 s differences, not every pair across the window:
        // a delay step contaminates only three of ten slopes, not a majority.
        constexpr std::size_t kLag = 3;
        std::array<double, kPointCount - kLag> slopes{};
        std::size_t size = 0;
        for (std::size_t i = 0; i + kLag < count_; ++i) {
            const auto& a = points_[(next_ + i) % points_.size()];
            const auto& b = points_[(next_ + i + kLag) % points_.size()];
            const auto elapsed = b.send_us - a.send_us;
            if (elapsed < 2 * kBucketUs || elapsed > 5 * kBucketUs) continue;
            const double slope = (b.transit_us - a.transit_us) / static_cast<double>(elapsed);
            if (std::abs(slope) <= 0.001) slopes[size++] = slope;
        }
        if (size < 5) return;
        std::sort(slopes.begin(), slopes.begin() + size);
        const double median = size % 2 == 0
            ? (slopes[size / 2 - 1] + slopes[size / 2]) / 2.0 : slopes[size / 2];
        // Average the inliers so millisecond receive timestamp quantization
        // does not bias a 30 ppm clock to the nearest 33.3 ppm slope forever.
        // 100 ppm admits two milliseconds over the minimum 20 s baseline.
        double total = 0.0;
        std::size_t inliers = 0;
        for (std::size_t i = 0; i < size; ++i) {
            if (std::abs(slopes[i] - median) <= 0.0001) {
                total += slopes[i];
                ++inliers;
            }
        }
        if (inliers < 3) return;
        rate_ = total / static_cast<double>(inliers);
        ready_ = true;
    }

    [[nodiscard]] double rate() const { return rate_; }
    [[nodiscard]] bool ready() const { return ready_; }

private:
    struct Point { std::uint64_t send_us = 0; double transit_us = 0.0; };
    static constexpr std::uint64_t kBucketUs = 10000000;
    static constexpr std::size_t kPointCount = 13;
    std::array<Point, kPointCount> points_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
    std::uint64_t bucket_start_us_ = 0;
    Point bucket_min_;
    double rate_ = 0.0;
    bool ready_ = false;
};
}  // namespace

bool MediaTransportFeedbackRecorder::record(
    std::uint64_t transport_sequence,
    std::uint64_t receiver_steady_us,
    std::uint64_t observed_rate_revision,
    bool native_rtp) {
    if (transport_sequence == 0 || receiver_steady_us == 0
        || observed_rate_revision == 0
        || transport_sequence <= last_transport_sequence_) {
        return false;
    }
    if (!pending_.empty() && observed_rate_revision_ != observed_rate_revision) {
        next_feedback_due_us_ = receiver_steady_us;
        return false;
    }
    last_transport_sequence_ = transport_sequence;
    observed_rate_revision_ = observed_rate_revision;
    pending_.push_back({transport_sequence, receiver_steady_us});
    if (next_feedback_due_us_ == 0) {
        // When the previous ACK is already an interval old, sparse media can
        // use this feedback slot immediately. Bursts still share one batch.
        const auto interval_start = last_feedback_us_ == 0 ? receiver_steady_us
            : std::min(last_feedback_us_, receiver_steady_us);
        next_feedback_due_us_ = interval_start + kTransportFeedbackIntervalUs;
    }
    // Return credit before a bounded native burst runs dry. Keep the normal
    // timer for sparse traffic and the existing DataChannel batch size.
    if (native_rtp && pending_.size() >= 12) {
        next_feedback_due_us_ = receiver_steady_us;
    }
    return true;
}

bool MediaTransportFeedbackRecorder::feedback_due(
    std::uint64_t receiver_steady_us) const {
    return !pending_.empty()
        && (pending_.size() >= kTransportFeedbackPacketTrigger
            || (next_feedback_due_us_ != 0
                && receiver_steady_us >= next_feedback_due_us_));
}

std::optional<MediaTransportFeedbackBatch> MediaTransportFeedbackRecorder::take_feedback(
    std::uint64_t receiver_steady_us) {
    if (!feedback_due(receiver_steady_us)) {
        return std::nullopt;
    }
    MediaTransportFeedbackBatch feedback;
    feedback.feedback_id = next_feedback_id_++;
    feedback.observed_rate_revision = observed_rate_revision_;
    last_feedback_us_ = receiver_steady_us;
    const std::size_t count = std::min(pending_.size(), kTransportFeedbackPacketLimit);
    feedback.arrivals.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        feedback.arrivals.push_back(pending_.front());
        pending_.pop_front();
    }
    next_feedback_due_us_ = pending_.empty()
        ? 0
        : receiver_steady_us + kTransportFeedbackIntervalUs;
    return feedback;
}

void MediaTransportFeedbackRecorder::reset() {
    next_feedback_id_ = 1;
    last_transport_sequence_ = 0;
    last_feedback_us_ = 0;
    next_feedback_due_us_ = 0;
    observed_rate_revision_ = 0;
    pending_.clear();
}

std::size_t MediaTransportFeedbackRecorder::pending_arrivals() const noexcept {
    return pending_.size();
}

struct MediaTransportEstimator::Impl {
    struct AckSample {
        std::uint64_t receiver_steady_us = 0;
        std::size_t wire_bytes = 0;
    };
    struct OutcomeSample {
        std::uint64_t receiver_steady_us = 0;
        bool received = false;
    };

    explicit Impl(std::size_t capacity)
        : sent_capacity(std::max<std::size_t>(1, capacity)) {}

    mutable std::mutex mutex;
    std::size_t sent_capacity = 0;
    struct Outstanding : SentMediaTransportPacket {
        bool reported_before_revision = false;
    };
    std::deque<Outstanding> sent;
    struct EarlyFeedback {
        MediaTransportFeedbackBatch batch;
        std::uint64_t received_us, current_revision;
    };
    std::optional<EarlyFeedback> early_feedback;
    std::deque<AckSample> acknowledged_window;
    std::deque<OutcomeSample> outcome_window;
    std::uint64_t last_sent_sequence = 0;
    std::uint64_t last_sent_frame_id = 0;
    std::uint64_t last_sent_frame_us = 0;
    std::uint64_t sent_frame_interval_ms = 0;
    std::uint64_t last_feedback_id = 0;
    std::uint64_t last_current_feedback_id = 0;
    std::uint64_t last_processed_sequence = 0;
    std::uint64_t last_feedback_host_us = 0;
    std::uint64_t last_feedback_rate_revision = 0;
    std::size_t in_flight_bytes = 0;
    std::uint64_t acknowledged_packets = 0;
    std::uint64_t lost_packets = 0;
    std::uint64_t expired_in_flight_packets = 0;
    std::uint64_t expired_in_flight_bytes = 0;
    std::uint64_t ignored_feedback = 0;
    bool anchor_ready = false;
    std::uint64_t anchor_send_us = 0;
    std::uint64_t anchor_arrival_us = 0;
    double smoothed_relative_transit_us = 0.0;
    double minimum_smoothed_relative_transit_us = 0.0;
    struct FeedbackBound {
        std::uint64_t upper_us = 0;
        std::uint64_t send_us = 0;
        std::uint64_t revision = 0;
        bool filter_above_bound = false;
    } previous_feedback_bound;
    TransitClockRate clock_rate;
    std::uint64_t last_transit_send_us = 0;
    std::uint32_t acknowledged_bitrate_kbps = 0;
    std::uint32_t loss_per_mille = 0;
    std::uint32_t queue_delay_ms = 0;
    MediaTransportTimingSample timing_sample;
    MediaSampleWindow feedback_intervals;
    MediaSampleWindow feedback_round_trips;
    MediaTransportEstimate delivery;
    struct DeliveryTrain {
        std::uint64_t generation = 0;
        std::uint64_t sequence = 0;
        std::uint64_t first_send_us = 0;
        std::uint64_t first_arrival_us = 0;
        std::uint64_t last_send_us = 0;
        std::uint64_t last_arrival_us = 0;
        std::size_t bytes = 0;
        bool intact = true;
        void start(const SentMediaTransportPacket& packet, std::uint64_t arrival_us) {
            *this = {packet.probe_generation, packet.transport_sequence,
                packet.steady_send_us, arrival_us, packet.steady_send_us, arrival_us, 0, true};
        }
        void add(const SentMediaTransportPacket& packet, std::uint64_t arrival_us) {
            if (sequence == 0 || packet.transport_sequence != sequence + 1
                || packet.steady_send_us < last_send_us || arrival_us < last_arrival_us) {
                intact = false;
                return;
            }
            bytes += packet.wire_bytes;
            sequence = packet.transport_sequence;
            last_send_us = packet.steady_send_us;
            last_arrival_us = arrival_us;
        }
        std::uint32_t rate() const {
            const auto duration = std::max(last_send_us - first_send_us,
                last_arrival_us - first_arrival_us);
            return !intact || duration == 0 ? 0 : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                bytes * 8000ULL / duration, std::numeric_limits<std::uint32_t>::max()));
        }
    } probe_train;
    std::optional<SentMediaTransportPacket> previous_delivery;
    std::uint64_t previous_arrival_us = 0;

    void bound_queue(std::uint64_t upper_us) {
        const auto previous = previous_feedback_bound;
        const bool filter_above_bound = upper_us != 0 && queue_delay_ms * 1000ULL > upper_us;
        previous_feedback_bound = {
            upper_us, timing_sample.steady_send_us, timing_sample.sent_rate_revision, filter_above_bound};
        if (!filter_above_bound || !previous.filter_above_bound || previous.revision != timing_sample.sent_rate_revision
            || timing_sample.steady_send_us < previous.send_us
            || timing_sample.steady_send_us - previous.send_us > kQueueBoundMaxGapUs) {
            return;
        }

        // Two separate batches bracket the new queue on the Host clock. Use
        // the larger bound so a single quick ACK never clears a real queue.
        // Smoothing the bounds by packet count would retain the same old queue
        // as the transit filter at the one-frame-per-second protection rate.
        const auto bound_us = std::max(previous.upper_us, upper_us);
        const auto bound_ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(120000, (bound_us + 999) / 1000));
        timing_sample.feedback_bound_ms = bound_ms;
        if (queue_delay_ms <= bound_ms) return;

        queue_delay_ms = bound_ms;
        timing_sample.queue_delay_ms = bound_ms;
        const auto bounded_transit_us = minimum_smoothed_relative_transit_us + static_cast<double>(bound_us);
        if (timing_sample.relative_transit_us <= bounded_transit_us) {
            // The current forward sample agrees that the excess is filter
            // memory. Remove that memory without moving the clock baseline.
            smoothed_relative_transit_us = std::min(smoothed_relative_transit_us, bounded_transit_us);
        }
    }

    void abandon_probe_packet(const SentMediaTransportPacket& packet) {
        if (packet.probe_generation == 0 || packet.probe_generation < probe_train.generation) return;
        if (probe_train.generation != packet.probe_generation) probe_train.start(packet, 0);
        probe_train.intact = false;
        delivery.probe_rate_valid = false;
    }

    void expire_in_flight(std::uint64_t host_steady_us, std::uint32_t smoothed_rtt_ms) {
        const std::uint64_t timeout_us = resolve_transport_in_flight_expiry_us(smoothed_rtt_ms);
        while (!sent.empty()
               && host_steady_us >= sent.front().steady_send_us
               && host_steady_us - sent.front().steady_send_us >= timeout_us) {
            const auto expired = sent.front();
            abandon_probe_packet(expired);
            sent.pop_front();
            in_flight_bytes = in_flight_bytes >= expired.wire_bytes
                ? in_flight_bytes - expired.wire_bytes
                : 0;
            ++expired_in_flight_packets;
            expired_in_flight_bytes += expired.wire_bytes;
        }
    }

    void prune(std::uint64_t receiver_steady_us) {
        const std::uint64_t cutoff = receiver_steady_us > kTransportEstimateWindowUs
            ? receiver_steady_us - kTransportEstimateWindowUs
            : 0;
        while (!acknowledged_window.empty()
               && acknowledged_window.front().receiver_steady_us < cutoff) {
            acknowledged_window.pop_front();
        }
        while (!outcome_window.empty()
               && outcome_window.front().receiver_steady_us < cutoff) {
            outcome_window.pop_front();
        }

        std::uint64_t acknowledged_bytes = 0;
        for (const auto& sample : acknowledged_window) {
            acknowledged_bytes += sample.wire_bytes;
        }
        if (acknowledged_window.size() >= 2) {
            const std::uint64_t elapsed_us =
                acknowledged_window.back().receiver_steady_us
                - acknowledged_window.front().receiver_steady_us;
            acknowledged_bitrate_kbps = elapsed_us == 0
                ? 0
                : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                    acknowledged_bytes * 8000ULL / elapsed_us,
                    std::numeric_limits<std::uint32_t>::max()));
        } else {
            acknowledged_bitrate_kbps = 0;
        }

        std::uint64_t received = 0;
        std::uint64_t lost = 0;
        for (const auto& sample : outcome_window) {
            if (sample.received) {
                ++received;
            } else {
                ++lost;
            }
        }
        const std::uint64_t total = received + lost;
        loss_per_mille = total == 0
            ? 0
            : static_cast<std::uint32_t>((lost * 1000ULL) / total);
    }
};

MediaTransportEstimator::MediaTransportEstimator(std::size_t sent_capacity)
    : impl_(std::make_unique<Impl>(sent_capacity)) {}

MediaTransportEstimator::~MediaTransportEstimator() = default;

bool MediaTransportEstimator::record_sent(const SentMediaTransportPacket& packet) {
    if (packet.transport_sequence == 0 || packet.frame_id == 0
        || packet.steady_send_us == 0 || packet.rate_revision == 0
        || packet.wire_bytes == 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (packet.transport_sequence <= impl_->last_sent_sequence) {
        return false;
    }
    impl_->sent.push_back({packet});
    if (packet.frame_id != impl_->last_sent_frame_id) {
        if (impl_->last_sent_frame_us != 0 && packet.steady_send_us >= impl_->last_sent_frame_us) {
            impl_->sent_frame_interval_ms = std::min<std::uint64_t>(
                1667, (packet.steady_send_us - impl_->last_sent_frame_us) / 1000);
        }
        impl_->last_sent_frame_id = packet.frame_id;
        impl_->last_sent_frame_us = packet.steady_send_us;
    }
    impl_->last_sent_sequence = packet.transport_sequence;
    impl_->in_flight_bytes += packet.wire_bytes;
    if (impl_->early_feedback) finish_early_feedback_locked(&packet);
    if (impl_->sent.size() > impl_->sent_capacity) {
        impl_->abandon_probe_packet(impl_->sent.front());
        const auto evicted_bytes = impl_->sent.front().wire_bytes;
        impl_->in_flight_bytes -= evicted_bytes;
        impl_->sent.pop_front();
        ++impl_->expired_in_flight_packets;
        impl_->expired_in_flight_bytes += evicted_bytes;
    }
    return true;
}

void MediaTransportEstimator::finish_early_feedback_locked(const SentMediaTransportPacket* packet) {
    auto& early = *impl_->early_feedback;
    // The serial sender can be inside exactly one handoff. A failed send,
    // a different sequence, or an ACK predating handoff cannot prove receipt.
    if (!packet || packet->transport_sequence != early.batch.arrivals.back().transport_sequence
        || early.received_us < (packet->send_begin_us ? packet->send_begin_us : packet->steady_send_us)) {
        early.batch.arrivals.pop_back();
    }
    if (!early.batch.arrivals.empty())
        apply_validated_feedback_locked(early.batch, early.received_us, early.current_revision);
    impl_->early_feedback.reset();
}

bool MediaTransportEstimator::apply_feedback(
    const MediaTransportFeedbackBatch& feedback,
    std::uint64_t host_steady_us,
    std::uint64_t current_rate_revision) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (feedback.feedback_id == 0
        || feedback.feedback_id <= impl_->last_feedback_id
        || feedback.observed_rate_revision == 0
        || feedback.arrivals.empty() || feedback.arrivals.size() > kTransportFeedbackPacketLimit) {
        ++impl_->ignored_feedback;
        return false;
    }
    const auto& pending = impl_->early_feedback;
    std::uint64_t previous_sequence = pending ? pending->batch.arrivals.back().transport_sequence
                                              : impl_->last_processed_sequence;
    std::uint64_t previous_arrival_us = 0;
    for (const auto& arrival : feedback.arrivals) {
        if (arrival.transport_sequence <= previous_sequence
            || arrival.receiver_steady_us == 0
            || (previous_arrival_us != 0
                && arrival.receiver_steady_us < previous_arrival_us)) {
            ++impl_->ignored_feedback;
            return false;
        }
        previous_sequence = arrival.transport_sequence;
        previous_arrival_us = arrival.receiver_steady_us;
    }

    if (feedback.arrivals.size() > 1
        && feedback.arrivals[feedback.arrivals.size() - 2].transport_sequence > impl_->last_sent_sequence) {
        ++impl_->ignored_feedback;
        return false;
    }
    if (impl_->early_feedback) finish_early_feedback_locked(nullptr);
    impl_->last_feedback_id = feedback.feedback_id;
    if (feedback.arrivals.back().transport_sequence > impl_->last_sent_sequence) {
        // Keep the batch intact so one control message contributes one vote.
        // Registration and ACK processing share this mutex, never the transport send.
        impl_->early_feedback.emplace(Impl::EarlyFeedback{feedback, host_steady_us, current_rate_revision});
        return feedback.observed_rate_revision == current_rate_revision;
    }
    return apply_validated_feedback_locked(feedback, host_steady_us, current_rate_revision);
}

bool MediaTransportEstimator::apply_validated_feedback_locked(const MediaTransportFeedbackBatch& feedback,
    std::uint64_t host_steady_us, std::uint64_t current_rate_revision) {
    const bool revision_matches =
        feedback.observed_rate_revision == current_rate_revision;

    std::uint64_t delivered_span_us = 0;
    std::size_t delivered_span_bytes = 0;
    std::size_t batch_bytes = 0;
    std::uint64_t batch_feedback_bound_us = 0;
    std::size_t last_packet_bytes = 0;
    bool app_limited = true;

    for (const auto& arrival : feedback.arrivals) {
        bool blocked_by_newer_revision = false;
        while (!impl_->sent.empty()
               && impl_->sent.front().transport_sequence <= arrival.transport_sequence) {
            const auto sent = impl_->sent.front();
            if (sent.rate_revision > feedback.observed_rate_revision) {
                // A lost first RTP fragment hides a revision transition. Retain
                // only a hint on existing metadata. Do not retire debt until
                // a later ACK proves that this revision has been reached.
                const auto candidate = std::lower_bound(
                    impl_->sent.begin(), impl_->sent.end(), arrival.transport_sequence,
                    [](const auto& entry, auto sequence) { return entry.transport_sequence < sequence; });
                if (candidate != impl_->sent.end() && candidate->transport_sequence == arrival.transport_sequence
                    && candidate->steady_send_us <= host_steady_us) {
                    candidate->reported_before_revision = true;
                }
                blocked_by_newer_revision = true;
                break;
            }
            impl_->sent.pop_front();
            impl_->in_flight_bytes -= sent.wire_bytes;
            const bool received = sent.transport_sequence == arrival.transport_sequence;
            if (!received && sent.reported_before_revision) {
                ++impl_->acknowledged_packets;
                impl_->abandon_probe_packet(sent);
                continue;
            }
            if (revision_matches) {
                impl_->outcome_window.push_back({arrival.receiver_steady_us, received});
            }
            if (!received) {
                impl_->abandon_probe_packet(sent);
                ++impl_->lost_packets;
                continue;
            }
            ++impl_->acknowledged_packets;
            // A rate change cannot undo actual service of an earlier packet.
            // Unknown, expired and missing packets never reach this point.
            impl_->delivery.serviced_sequence = sent.transport_sequence;
            if (!revision_matches) {
                continue;
            }
            impl_->acknowledged_window.push_back({arrival.receiver_steady_us, sent.wire_bytes});
            batch_bytes += sent.wire_bytes;
            // Pair intervals use clocks only within their owning endpoint.
            // Taking the slower span rejects ACK compression. Idle inter-frame
            // gaps are not link-capacity samples; intra-frame trains still are.
            if (impl_->previous_delivery && !sent.application_limited
                && sent.transport_sequence == impl_->previous_delivery->transport_sequence + 1
                && sent.steady_send_us >= impl_->previous_delivery->steady_send_us
                && arrival.receiver_steady_us >= impl_->previous_arrival_us) {
                const auto span = std::max(
                    sent.steady_send_us - impl_->previous_delivery->steady_send_us,
                    arrival.receiver_steady_us - impl_->previous_arrival_us);
                if (span != 0) {
                    delivered_span_us += span;
                    delivered_span_bytes += sent.wire_bytes;
                    app_limited = false;
                }
            }
            impl_->previous_delivery = sent;
            impl_->previous_arrival_us = arrival.receiver_steady_us;
            impl_->delivery.latest_acknowledged_sequence = sent.transport_sequence;
            if (host_steady_us >= sent.steady_send_us) {
                impl_->feedback_round_trips.add(static_cast<double>(host_steady_us - sent.steady_send_us));
            }
            if (sent.probe_generation != 0) {
                if (impl_->probe_train.generation != sent.probe_generation) {
                    impl_->probe_train.start(sent, arrival.receiver_steady_us);
                } else {
                    impl_->probe_train.add(sent, arrival.receiver_steady_us);
                }
                impl_->delivery.probe_generation = sent.probe_generation;
                impl_->delivery.probe_delivery_bitrate_kbps = impl_->probe_train.rate();
                impl_->delivery.probe_acknowledged_bytes = impl_->probe_train.bytes;
                impl_->delivery.probe_rate_valid = impl_->probe_train.rate() != 0;
            }
            double relative_transit_us = 0.0;
            if (!impl_->anchor_ready) {
                impl_->anchor_ready = true;
                impl_->anchor_send_us = sent.steady_send_us;
                impl_->anchor_arrival_us = arrival.receiver_steady_us;
                impl_->smoothed_relative_transit_us = 0.0;
                impl_->minimum_smoothed_relative_transit_us = 0.0;
            } else {
                const auto send_delta = static_cast<std::int64_t>(
                    sent.steady_send_us - impl_->anchor_send_us);
                const auto arrival_delta = static_cast<std::int64_t>(
                    arrival.receiver_steady_us - impl_->anchor_arrival_us);
                relative_transit_us = static_cast<double>(
                    arrival_delta - send_delta);
                impl_->smoothed_relative_transit_us =
                    impl_->smoothed_relative_transit_us * 0.9
                    + relative_transit_us * 0.1;
                // Move the baseline only by learned clock drift. Never reset
                // accumulated real queue or rewrite past samples when the
                // slope changes. Independent RTT/loss/backpressure stay intact.
                if (sent.steady_send_us >= impl_->last_transit_send_us) {
                    impl_->minimum_smoothed_relative_transit_us += impl_->clock_rate.rate()
                        * static_cast<double>(sent.steady_send_us - impl_->last_transit_send_us);
                }
                impl_->minimum_smoothed_relative_transit_us = std::min(
                    impl_->minimum_smoothed_relative_transit_us,
                    impl_->smoothed_relative_transit_us);
                const double queue_us = std::max(
                    0.0,
                    impl_->smoothed_relative_transit_us
                        - impl_->minimum_smoothed_relative_transit_us);
                impl_->queue_delay_ms = static_cast<std::uint32_t>(
                    std::min<double>(queue_us / 1000.0, 120000.0));
            }
            const auto& previous = impl_->timing_sample;
            const bool exact_timing = sent.rate_revision == feedback.observed_rate_revision
                && sent.send_begin_us != 0 && sent.send_begin_us <= sent.steady_send_us
                && host_steady_us >= sent.send_begin_us && host_steady_us >= previous.feedback_host_us
                && sent.steady_send_us >= previous.steady_send_us
                && arrival.receiver_steady_us >= previous.receiver_steady_us;
            // The measured interval includes handoff, the forward path and the
            // ACK's batching/return. Include the peer's 1 ms clock quantization.
            const auto handoff_to_feedback_us = exact_timing ? host_steady_us - sent.send_begin_us : 0;
            batch_feedback_bound_us = exact_timing
                ? std::min<std::uint64_t>(120000000, handoff_to_feedback_us) + 1000 : 0;
            last_packet_bytes = handoff_to_feedback_us != 0 ? sent.wire_bytes : 0;
            impl_->clock_rate.observe(sent.steady_send_us, relative_transit_us);
            impl_->last_transit_send_us = sent.steady_send_us;
            // Fixed-size overwrite under the existing lock: no allocation or
            // disk I/O here. Retain the exact pair before the local sent copy expires.
            impl_->timing_sample = {
                .sample_count = impl_->timing_sample.sample_count + 1,
                .feedback_id = feedback.feedback_id,
                .transport_sequence = sent.transport_sequence,
                .frame_id = sent.frame_id,
                .sent_rate_revision = sent.rate_revision,
                .feedback_rate_revision = feedback.observed_rate_revision,
                .feedback_host_us = host_steady_us,
                .steady_send_us = sent.steady_send_us,
                .receiver_steady_us = arrival.receiver_steady_us,
                .anchor_send_us = impl_->anchor_send_us,
                .anchor_arrival_us = impl_->anchor_arrival_us,
                .relative_transit_us = relative_transit_us,
                .smoothed_relative_transit_us = impl_->smoothed_relative_transit_us,
                .minimum_smoothed_relative_transit_us =
                    impl_->minimum_smoothed_relative_transit_us,
                .queue_delay_ms = impl_->queue_delay_ms,
                .clock_rate_ppm = impl_->clock_rate.rate() * 1000000.0,
                .clock_rate_ready = impl_->clock_rate.ready(),
                .raw_queue_ms = impl_->queue_delay_ms,
                .handoff_to_feedback_us = handoff_to_feedback_us,
            };
        }
        if (!blocked_by_newer_revision) {
            impl_->last_processed_sequence = std::max(
                impl_->last_processed_sequence,
                arrival.transport_sequence);
        }
        if (revision_matches) {
            impl_->prune(arrival.receiver_steady_us);
        }
    }
    if (!revision_matches) {
        // Old-revision acknowledgements remain useful for retiring payload-free
        // sent metadata and bounding the pacer in-flight window. They must not,
        // however, refresh or mutate the current revision's rate estimate.
        ++impl_->ignored_feedback;
        return false;
    }
    impl_->bound_queue(batch_feedback_bound_us);
    impl_->last_feedback_rate_revision = current_rate_revision;
    if (batch_bytes != 0 && impl_->last_feedback_host_us != 0
        && host_steady_us > impl_->last_feedback_host_us) {
        impl_->feedback_intervals.add(static_cast<double>(host_steady_us - impl_->last_feedback_host_us));
    }
    impl_->delivery.delivery_rate_valid = delivered_span_us != 0;
    impl_->delivery.application_limited = app_limited;
    impl_->delivery.delivery_bitrate_kbps = delivered_span_us == 0 ? 0
        : static_cast<std::uint32_t>(std::min<std::uint64_t>(
            delivered_span_bytes * 8000ULL / delivered_span_us,
            std::numeric_limits<std::uint32_t>::max()));
    impl_->delivery.acknowledged_batch_bytes = batch_bytes;
    // Never credit other packets in a batched ACK to the last packet's interval.
    impl_->delivery.matched_packet_kbps = batch_feedback_bound_us == 0 ? 0
        : static_cast<std::uint32_t>(last_packet_bytes * 8000ULL / batch_feedback_bound_us);
    impl_->delivery.feedback_interval_us = static_cast<std::uint64_t>(impl_->feedback_intervals.quantile(0.5));
    impl_->delivery.feedback_jitter_us = static_cast<std::uint64_t>(std::max(0.0,
        impl_->feedback_intervals.quantile(0.95) - impl_->feedback_intervals.quantile(0.5)));
    impl_->delivery.feedback_round_trip_us = static_cast<std::uint64_t>(impl_->feedback_round_trips.quantile(0.95));
    impl_->last_feedback_host_us = host_steady_us;
    impl_->last_current_feedback_id = feedback.feedback_id;
    return true;
}

MediaTransportEstimate MediaTransportEstimator::snapshot(
    std::uint64_t host_steady_us,
    std::uint32_t smoothed_rtt_ms) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->expire_in_flight(host_steady_us, smoothed_rtt_ms);
    MediaTransportEstimate result = impl_->delivery;
    result.sampled_host_us = host_steady_us;
    result.last_feedback_host_us = impl_->last_feedback_host_us;
    result.last_sent_sequence = impl_->last_sent_sequence;
    result.oldest_in_flight_sent_us = impl_->sent.empty() ? 0 : impl_->sent.front().steady_send_us;
    result.feedback_sample_id = impl_->last_current_feedback_id;
    if (!impl_->early_feedback && impl_->timing_sample.feedback_id == result.feedback_sample_id
        && impl_->timing_sample.sent_rate_revision == impl_->last_feedback_rate_revision) {
        result.matched_feedback_id = result.feedback_sample_id;
        result.bounded_queue_excess_ms = impl_->timing_sample.raw_queue_ms - impl_->queue_delay_ms;
    } else {
        result.matched_packet_kbps = 0;
    }
    result.rate_revision = impl_->last_feedback_rate_revision;
    result.acknowledged_bitrate_kbps = impl_->acknowledged_bitrate_kbps;
    result.loss_per_mille = impl_->loss_per_mille;
    result.queue_delay_ms = impl_->queue_delay_ms;
    result.in_flight_bytes = impl_->in_flight_bytes;
    result.acknowledged_packets = impl_->acknowledged_packets;
    result.lost_packets = impl_->lost_packets;
    result.expired_in_flight_packets = impl_->expired_in_flight_packets;
    result.expired_in_flight_bytes = impl_->expired_in_flight_bytes;
    result.ignored_feedback = impl_->ignored_feedback;
    if (impl_->last_feedback_host_us != 0 && host_steady_us >= impl_->last_feedback_host_us) {
        result.feedback_age_ms = (host_steady_us - impl_->last_feedback_host_us) / 1000ULL;
        const std::uint64_t observed_round_us = std::max<std::uint64_t>({
            result.feedback_round_trip_us, result.feedback_interval_us + result.feedback_jitter_us,
            static_cast<std::uint64_t>(smoothed_rtt_ms) * 1000ULL,
            impl_->sent_frame_interval_ms * 1000ULL, 1000ULL});
        const std::uint64_t fresh_limit_ms = std::min<std::uint64_t>(5000,
            (observed_round_us * 3 + 999) / 1000);
        result.feedback_fresh = result.feedback_age_ms <= fresh_limit_ms;
    }
    return result;
}

std::optional<MediaTransportTimingSample> MediaTransportEstimator::timing_snapshot() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->timing_sample.sample_count == 0) {
        return std::nullopt;
    }
    return impl_->timing_sample;
}

std::string format_media_transport_timing_sample(
    const MediaTransportTimingSample& sample,
    std::uint64_t log_host_us,
    std::uint32_t rtt_queue_latest_ms) {
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line << std::fixed << std::setprecision(3)
         << "Runtime media transport timing role=host v=1"
         << " samples=" << sample.sample_count
         << " feedback_id=" << sample.feedback_id
         << " sequence=" << sample.transport_sequence
         << " frame_id=" << sample.frame_id
         << " sent_revision=" << sample.sent_rate_revision
         << " feedback_revision=" << sample.feedback_rate_revision
         << " send_us=" << sample.steady_send_us
         << " recv_us=" << sample.receiver_steady_us
         << " ack_host_us=" << sample.feedback_host_us
         << " log_host_us=" << log_host_us
         << " anchor_send_us=" << sample.anchor_send_us
         << " anchor_recv_us=" << sample.anchor_arrival_us
         << " relative_us=" << sample.relative_transit_us
         << " ewma_us=" << sample.smoothed_relative_transit_us
         << " min_us=" << sample.minimum_smoothed_relative_transit_us
         << " queue_ms=" << sample.queue_delay_ms
         << " rtt_queue_latest_ms=" << rtt_queue_latest_ms
         << " clock_ppm=" << sample.clock_rate_ppm
         << " clock_ready=" << (sample.clock_rate_ready ? 1 : 0)
         << " raw_queue_ms=" << sample.raw_queue_ms
         << " feedback_bound_ms=" << sample.feedback_bound_ms
         << " handoff_to_feedback_us=" << sample.handoff_to_feedback_us;
    return line.str();
}

void MediaTransportEstimator::reset() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->sent.clear();
    impl_->early_feedback.reset();
    impl_->acknowledged_window.clear();
    impl_->outcome_window.clear();
    impl_->last_sent_sequence = 0;
    impl_->last_sent_frame_id = 0;
    impl_->last_sent_frame_us = 0;
    impl_->sent_frame_interval_ms = 0;
    impl_->last_feedback_id = 0;
    impl_->last_current_feedback_id = 0;
    impl_->last_processed_sequence = 0;
    impl_->last_feedback_host_us = 0;
    impl_->last_feedback_rate_revision = 0;
    impl_->in_flight_bytes = 0;
    impl_->acknowledged_packets = 0;
    impl_->lost_packets = 0;
    impl_->expired_in_flight_packets = 0;
    impl_->expired_in_flight_bytes = 0;
    impl_->ignored_feedback = 0;
    impl_->anchor_ready = false;
    impl_->anchor_send_us = 0;
    impl_->anchor_arrival_us = 0;
    impl_->smoothed_relative_transit_us = 0.0;
    impl_->minimum_smoothed_relative_transit_us = 0.0;
    impl_->clock_rate = {};
    impl_->previous_feedback_bound = {};
    impl_->last_transit_send_us = 0;
    impl_->acknowledged_bitrate_kbps = 0;
    impl_->loss_per_mille = 0;
    impl_->queue_delay_ms = 0;
    impl_->timing_sample = {};
    impl_->delivery = {};
    impl_->feedback_intervals.reset();
    impl_->feedback_round_trips.reset();
    impl_->probe_train = {};
    impl_->previous_delivery.reset();
    impl_->previous_arrival_us = 0;
}

}  // namespace redclaw::net
