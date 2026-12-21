#include "../../src/net/src/media_egress_window.h"
#include "../../src/runtime/desktop_egress.h"
#include "redclaw/protocol/stream_control_protocol.h"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <thread>
#include <mutex>

namespace {
using namespace redclaw::net;
using namespace std::chrono_literals;
using redclaw::runtime::DesktopControlPriority;

PacedEncodedVideoFrame make_frame(std::size_t payload_bytes) {
    PacedEncodedVideoFrame frame;
    frame.frame_id = 1;
    frame.rate_revision = 1;
    frame.codec = 1;
    frame.keyframe = true;
    frame.width = 1280;
    frame.height = 720;
    frame.target_fps = 30;
    frame.target_bitrate_kbps = 1600;
    frame.payload.assign(payload_bytes, 0x55);
    return frame;
}

TEST(ProtectedBackpressure, PreservesBitrateCutWithoutCadenceSteps) {
    AdaptiveStreamTargetInput input;
    input.current_bitrate_kbps = 1600;
    input.profile_ceiling_bitrate_kbps = 2000;
    input.bitrate_floor_kbps = 400;
    input.hot_rate_control_supported = true;
    input.network.pressure = MediaNetworkPressure::kSevere;
    input.network.pacing_bitrate_kbps = 128;
    input.network.cut_bitrate = true;
    const auto candidate = resolve_adaptive_stream_targets(input);
    EXPECT_EQ(candidate.target_bitrate_kbps, 400U);
    input.current_bitrate_kbps = candidate.target_bitrate_kbps;
    input.network = {};
    input.relief_window = true;
    EXPECT_GT(resolve_adaptive_stream_targets(input).target_bitrate_kbps, 400U);
}

TEST(ProtectedBackpressure, RateDropRepricesLastFragmentAndExpiryDoesNotClearDebt) {
    transport_detail::MediaEgressWindow window;
    window.configure(2000, 20, 16384);
    window.submitted(1, 1024, 100000);
    window.submitted(2, 1024, 105000);
    window.submitted(3, 1024, 110000);
    window.configure(128, 800, 16384);
    EXPECT_EQ(window.limit(), 2944U);
    EXPECT_EQ(window.spacing_delay_us(111000, 128), 63000U);
    EXPECT_EQ(window.outstanding(), 3072U);
    window.observe(4);
    EXPECT_EQ(window.outstanding(), 3072U);
    const auto retry = window.retry_at_us(1024);
    EXPECT_EQ(retry, 110000 + transport_detail::resolve_transport_in_flight_expiry_us(800));
    window.submitted(4, 1024, retry);
    window.configure(2000, 20, 16384);
    window.observe(3);
    EXPECT_EQ(window.outstanding(), 4096U);
    EXPECT_GT(window.retry_at_us(100), retry);
    window.observe(4);
    EXPECT_EQ(window.outstanding(), 0U);
    EXPECT_EQ(window.retry_at_us(1024), 0U);
}

TEST(ProtectedBackpressure, NewerArrivalReleasesPrefixOnce) {
    transport_detail::MediaEgressWindow window;
    window.configure(262, 15, 16384);
    window.submitted(1, 1024, 100000);
    window.submitted(2, 800, 140000);
    window.submitted(3, 300, 180000);
    window.observe(2);
    window.observe(2);
    window.observe(1);
    EXPECT_EQ(window.outstanding(), 300U);
    window.configure(262, 15, 1500);
    EXPECT_EQ(window.limit(), 1500U);
}

TEST(ProtectedBackpressure, ControlPreemptsBetweenFragmentsAndWaitsForNativeDrain) {
    ASSERT_TRUE(protected_backpressure_enabled());
    std::mutex mutex;
    std::condition_variable cv;
    bool drained = false;
    bool completed = false;
    bool blocked = false;
    std::size_t submitted = 0;
    std::size_t maximum = 0;
    DesktopMediaSendPacer pacer;
    DesktopControlPriority priority(&pacer);
    std::optional<DesktopControlPriority::Pending> first;
    std::optional<DesktopControlPriority::Pending> second;
    struct StopBeforeSenders {
        DesktopMediaSendPacer& owner;
        ~StopBeforeSenders() { owner.stop(); }
    } stop_on_exit{pacer};
    ASSERT_TRUE(pacer.start(
        [&](std::span<const std::uint8_t> data) {
            std::lock_guard lock(mutex);
            maximum = std::max(maximum, data.size());
            if (++submitted == 1) {
                first.emplace(priority);
                second.emplace(priority);
            }
            return MediaPacerSendResult{.accepted = true};
        },
        [&] {
            std::lock_guard lock(mutex);
            const bool ready = priority.media_writable([&] { return drained; });
            blocked = !ready;
            cv.notify_all();
            return MediaPacerTransportState{.open = ready};
        },
        [&](const SentMediaTransportPacket& packet) {
            MediaTransportEstimate estimate;
            estimate.latest_acknowledged_sequence = packet.transport_sequence;
            pacer.update_budget(10000, 10, 0, nullptr, nullptr, &estimate);
        },
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            completed = event.type == MediaPacerFrameEventType::kSent;
            cv.notify_all();
        }));
    pacer.update_budget(10000, 10, 0);
    ASSERT_TRUE(pacer.submit(make_frame(16000)));
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(lock, 2s, [&] { return blocked; }));
    EXPECT_EQ(submitted, 1U);
    first.reset();
    EXPECT_FALSE(priority.media_writable([] { return true; }));
    second->submitted(67);
    blocked = false;
    second.reset();
    ASSERT_TRUE(cv.wait_for(lock, 2s, [&] { return blocked; }));
    EXPECT_EQ(submitted, 1U);
    drained = true;
    pacer.notify_writable();
    ASSERT_TRUE(cv.wait_for(lock, 2s, [&] { return completed; }));
    EXPECT_GT(submitted, 1U);
    EXPECT_LE(maximum, kProtectedMediaPacketBytes);
    EXPECT_GE(priority.deferrals(), 3U);
    lock.unlock();
    pacer.stop();
}

TEST(ProtectedBackpressure, SourceChangeDuringSdkCallKeepsOnlyTheAcceptedFragment) {
    std::mutex mutex;
    std::condition_variable cv;
    bool reset = false;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [&](std::span<const std::uint8_t>) {
            pacer.reset(false);
            std::lock_guard lock(mutex);
            reset = true;
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [](const SentMediaTransportPacket&) {},
        [](const MediaPacerFrameEvent&) {},
        [&] {
            std::lock_guard lock(mutex);
            cv.notify_all();
        }));
    pacer.update_budget(262, 10, 0);
    ASSERT_TRUE(pacer.submit(make_frame(6000)));
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(lock, 2s, [&] { return reset && !pacer.telemetry().active_depth; }));
    lock.unlock();
    EXPECT_EQ(pacer.telemetry().in_flight_bytes, kProtectedMediaPacketBytes);
    EXPECT_EQ(pacer.telemetry().frames_sent, 0U);
    EXPECT_TRUE(pacer.telemetry().keyframe_required);
    pacer.stop();
}

TEST(ProtectedBackpressure, ExpiredEstimatorCannotRefillAndSourceResetKeepsDebt) {
    ASSERT_TRUE(protected_backpressure_enabled());
    std::mutex mutex;
    std::condition_variable cv;
    bool sent = false;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; },
        [](const SentMediaTransportPacket&) {},
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            sent = event.type == MediaPacerFrameEventType::kSent;
            cv.notify_all();
        }));
    pacer.update_budget(128, 10, 0);
    ASSERT_TRUE(pacer.submit(make_frame(1888)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(cv.wait_for(lock, 2s, [&] { return sent; }));
    }
    MediaTransportEstimate estimate;
    estimate.expired_in_flight_packets = 2;
    pacer.update_budget(128, 10, 0, nullptr, nullptr, &estimate);
    EXPECT_EQ(pacer.telemetry().in_flight_bytes, 2048U);
    EXPECT_FALSE(pacer.can_accept_frame());
    pacer.reset(false);
    EXPECT_FALSE(pacer.can_accept_frame());
    estimate.latest_acknowledged_sequence = 1;
    estimate.serviced_sequence = 1;
    pacer.update_budget(128, 10, 0, nullptr, nullptr, &estimate);
    EXPECT_TRUE(pacer.can_accept_frame());
    EXPECT_EQ(pacer.telemetry().in_flight_bytes, 1024U);
    pacer.reset(true);
    EXPECT_EQ(pacer.telemetry().in_flight_bytes, 0U);
    pacer.stop();
}

// Exercise the production sender and ACK batcher against a single modelled
// FIFO. Its rate is known here to isolate serialization, not inferred by a
// simulated controller. A hypothetical control packet arrives after each send.
void measure_shared_exit(bool native_rtp) {
    struct Arrival {
        std::uint64_t sequence;
        std::uint64_t due_us;
    };
    constexpr std::uint64_t bytes_per_second = 32 * 1024;
    constexpr std::size_t payload_bytes = 15 * (1024 - 80);
    std::mutex mutex;
    std::deque<Arrival> arrivals;
    std::uint64_t tail_us = 0;
    std::uint64_t peak_wait_us = 0;
    std::size_t bytes = 0;
    std::size_t packets = 0;
    std::atomic<bool> done = false;
    MediaTransportFeedbackRecorder receiver;
    MediaTransportEstimator estimator;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket& packet) {
            std::lock_guard lock(mutex);
            EXPECT_TRUE(estimator.record_sent(packet));
            ++packets;
            bytes += packet.wire_bytes;
            tail_us = std::max(tail_us, packet.steady_send_us)
                + (packet.wire_bytes * 1000000ULL + bytes_per_second - 1) / bytes_per_second;
            peak_wait_us = std::max(peak_wait_us, tail_us - packet.steady_send_us);
            arrivals.push_back({packet.transport_sequence, tail_us});
        },
        [&](const MediaPacerFrameEvent& event) {
            done = event.type == MediaPacerFrameEventType::kSent;
        }));
    pacer.update_budget(262, 10, 0);
    auto frame = make_frame(payload_bytes);
    if (native_rtp) {
        frame.native_rtp = true;
        frame.capture_region_revision = 1;
        frame.payload[0] = 0;
        frame.payload[1] = 0;
        frame.payload[2] = 1;
        frame.payload[3] = 0x65;
    }
    ASSERT_TRUE(pacer.submit(std::move(frame)));
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!done && std::chrono::steady_clock::now() < deadline) {
        const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        {
            std::lock_guard lock(mutex);
            while (!arrivals.empty() && arrivals.front().due_us <= now) {
                EXPECT_TRUE(receiver.record(arrivals.front().sequence, arrivals.front().due_us, 1));
                arrivals.pop_front();
            }
        }
        if (auto batch = receiver.take_feedback(now)) {
            ASSERT_TRUE(estimator.apply_feedback(*batch, now, 1));
            const auto estimate = estimator.snapshot(now, 10);
            pacer.update_budget(262, 10, estimate.in_flight_bytes, nullptr, nullptr, &estimate);
        }
        std::this_thread::sleep_for(1ms);
    }
    pacer.stop();
    ASSERT_TRUE(done);
    if (native_rtp) {
        ASSERT_FALSE(protected_backpressure_enabled());
        EXPECT_GT(packets, 10U);
        EXPECT_GT(bytes, payload_bytes);
        EXPECT_LE(peak_wait_us, 2 * 37000U);
        EXPECT_GE(estimator.snapshot(tail_us, 10).acknowledged_packets, 8U);
    } else if (protected_backpressure_enabled()) {
        EXPECT_EQ(bytes, payload_bytes + packets * 80);
        EXPECT_EQ(packets, 15U);
        EXPECT_GE(estimator.snapshot(tail_us, 10).acknowledged_packets, 10U);
        EXPECT_LE(peak_wait_us, 2 * 31250U);
    } else {
        EXPECT_EQ(bytes, payload_bytes + packets * 80);
        EXPECT_EQ(packets, 1U);
        EXPECT_GE(peak_wait_us, 430000U);
    }
    std::cout << "protected=" << protected_backpressure_enabled()
              << " srtp=" << native_rtp << " priority=" << (native_rtp || protected_backpressure_enabled())
              << " packets=" << packets << " forward_bytes=" << bytes
              << " model_peak_wait_us=" << peak_wait_us << '\n';
}

TEST(SharedExit, MeasuresQueuedVideoAt32KiBPerSecond) {
    measure_shared_exit(false);
}

TEST(NativeExit, OldRateReceiptRetiresOnlyMatchedDebt) {
    MediaTransportEstimator estimator;
    transport_detail::MediaEgressWindow window;
    window.configure(1818, 29, 32768);
    for (std::uint64_t sequence = 10594; sequence <= 10597; ++sequence) {
        const auto sent_us = 1000000 + (sequence - 10594) * 14000;
        ASSERT_TRUE(estimator.record_sent({sequence, 1817, sent_us, 7, 1200}));
        window.submitted(sequence, 1200, sent_us);
    }
    window.configure(128, 360, 32768);
    ASSERT_NE(window.retry_at_us(1200), 0U);
    ASSERT_FALSE(estimator.apply_feedback({799, 7, {{10595, 2000000}, {10596, 2048000},
        {10597, 2080000}}}, 1100000, 8));
    auto estimate = estimator.snapshot(1100000, 360);
    EXPECT_EQ(estimate.serviced_sequence, 10597U);
    EXPECT_EQ(estimate.lost_packets, 1U);
    EXPECT_EQ(estimate.latest_acknowledged_sequence, 0U);
    EXPECT_EQ(estimate.feedback_sample_id, 0U);
    EXPECT_FALSE(estimate.delivery_rate_valid);
    EXPECT_FALSE(estimate.probe_rate_valid);
    window.observe(estimate.serviced_sequence);
    EXPECT_EQ(window.retry_at_us(1200), 0U);
    ASSERT_TRUE(estimator.record_sent({10598, 1817, 1110000, 8, 1200}));
    EXPECT_FALSE(estimator.apply_feedback({800, 7, {{10598, 2100000}}}, 1150000, 8));
    EXPECT_EQ(estimator.snapshot(1150000, 29).serviced_sequence, 10597U);
    EXPECT_EQ(estimator.snapshot(3000000, 29).serviced_sequence, 10597U);
    estimator.reset();
    EXPECT_EQ(estimator.snapshot(3100000, 29).serviced_sequence, 0U);
}

TEST(NativeExit, RecoveryUsesAckCreditButStopsAtTheFlightLimit) {
    if (protected_backpressure_enabled()) {
        GTEST_SKIP() << "Native track only";
    }
    MediaCongestionDecision policy;
    policy.pacing_bitrate_kbps = 512;
    policy.decision_revision = 1;
    policy.in_flight_limit_bytes = 4800;
    policy.ack_clock_until_us = UINT64_MAX;
    policy.ack_rate_revision = 1;
    std::mutex mutex;
    std::condition_variable cv;
    bool complete = false;
    std::size_t bytes = 0;
    std::uint64_t last_sequence = 0;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket& packet) {
            std::lock_guard lock(mutex);
            bytes += packet.wire_bytes;
            last_sequence = packet.transport_sequence;
            cv.notify_one();
        },
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            complete = event.type == MediaPacerFrameEventType::kSent;
            cv.notify_one();
        }));
    pacer.update_policy(policy, 10, 0);
    auto frame = make_frame(22500);
    frame.native_rtp = true;
    frame.recovery_frame = true;
    frame.capture_region_revision = 1;
    frame.payload[0] = frame.payload[1] = 0;
    frame.payload[2] = 1;
    frame.payload[3] = 0x65;
    ASSERT_TRUE(pacer.submit(std::move(frame)));

    std::unique_lock lock(mutex);
    for (int i = 0; i < 8 && !complete; ++i) {
        ASSERT_TRUE(cv.wait_for(lock, 1s, [&] {
            return complete || bytes + 1200 > policy.in_flight_limit_bytes;
        }));
        if (i == 0) {
            const auto submitted = last_sequence;
            EXPECT_FALSE(cv.wait_for(lock, 30ms, [&] { return last_sequence != submitted; }));
        }
        EXPECT_LE(bytes, policy.in_flight_limit_bytes);
        MediaTransportEstimate receipt;
        receipt.serviced_sequence = last_sequence;
        bytes = 0;
        lock.unlock();
        pacer.update_policy(policy, 10, 0, &receipt);
        lock.lock();
    }
    EXPECT_TRUE(complete);
    EXPECT_GT(last_sequence, 16U);
    lock.unlock();
    pacer.stop();
    EXPECT_EQ(pacer.telemetry().token_wait_total_us, 0U);
}

TEST(NativeExit, UsesTrackWithUnmodifiedCadence) {
    if (protected_backpressure_enabled()) {
        GTEST_SKIP() << "The R30 cadence experiment has its own queue test";
    }
    measure_shared_exit(true);
}

TEST(ProtectedBackpressure, ReportsBatchedFeedbackPayloadAt32KiBPerSecond) {
    using namespace redclaw::protocol;
    MediaTransportFeedbackRecorder recorder;
    std::uint64_t count = 0;
    std::uint64_t arrivals = 0;
    std::size_t bytes = 0;
    const std::uint64_t start = 10000000000ULL;
    // Ten seconds at 32 one-KiB fragments/s, then flush the tail. No idle ACKs.
    for (std::uint64_t ms = 0; ms <= 10200; ++ms) {
        const auto now = start + ms * 1000;
        if (arrivals < 320 && ms * 1000 >= arrivals * 31250) {
            ASSERT_TRUE(recorder.record(10001 + arrivals, now, 1));
            ++arrivals;
        }
        auto batch = recorder.take_feedback(now);
        if (!batch) {
            continue;
        }
        StreamControlMessageV1 message;
        message.type = StreamControlMessageTypeV1::kMediaTransportFeedback;
        message.session_epoch = "runtime-controller-1797500000000";
        message.message_id = 1000 + batch->feedback_id;
        message.sent_at_ms = 1797500000000ULL + ms;
        message.transport_feedback_id = batch->feedback_id;
        message.observed_rate_revision = 1;
        for (const auto& arrival : batch->arrivals) {
            message.media_transport_arrivals.push_back({
                .transport_sequence = arrival.transport_sequence,
                .receiver_steady_us = arrival.receiver_steady_us,
            });
        }
        const auto encoded = serialize_stream_control_message_v1(message);
        ASSERT_FALSE(encoded.empty());
        ASSERT_TRUE(parse_stream_control_message_v1(encoded).ok);
        bytes += encoded.size();
        ++count;
    }
    EXPECT_EQ(arrivals, 320U);
    EXPECT_EQ(count, 100U);
    EXPECT_FALSE(recorder.take_feedback(start + 20000000));
    std::cout << "feedback_seconds=10 fragments=" << arrivals << " batches=" << count
              << " serialized_bytes=" << bytes << '\n';
}
}  // namespace
