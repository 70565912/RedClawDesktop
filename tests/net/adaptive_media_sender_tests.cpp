#include "redclaw/net/video_frame_transport.h"
#include "redclaw/session/frame_cadence.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>

namespace {
using namespace redclaw::net;

TEST(AdaptiveDelivery, CompressionIdleAndProbeAttribution) {
    MediaTransportEstimator estimator;
    MediaTransportFeedbackBatch feedback{1, 1, {}};
    for (std::uint64_t i = 1; i <= 6; ++i) {
        SentMediaTransportPacket packet{i, 1, 1000000 + i * 10000, 1, 10000};
        packet.probe_generation = 7;
        packet.application_limited = i == 1;
        ASSERT_TRUE(estimator.record_sent(packet));
        feedback.arrivals.push_back({i, 9000000 + i * 1000}); // compressed arrivals
    }
    ASSERT_TRUE(estimator.apply_feedback(feedback, 1100000, 1));
    auto estimate = estimator.snapshot(1100000, 15);
    EXPECT_TRUE(estimate.delivery_rate_valid);
    EXPECT_FALSE(estimate.application_limited);
    EXPECT_EQ(estimate.delivery_bitrate_kbps, 8000U);
    EXPECT_EQ(estimate.probe_delivery_bitrate_kbps, 8000U);
    EXPECT_EQ(estimate.probe_generation, 7U);
    EXPECT_EQ(estimate.probe_acknowledged_bytes, 50000U); // exclude first packet boundary
    SentMediaTransportPacket idle{7, 2, 2100000, 1, 1000};
    idle.application_limited = true;
    ASSERT_TRUE(estimator.record_sent(idle));
    ASSERT_TRUE(estimator.apply_feedback({2, 1, {{7, 10100000}}}, 2200000, 1));
    estimate = estimator.snapshot(2200000, 15);
    EXPECT_TRUE(estimate.application_limited);
    EXPECT_FALSE(estimate.delivery_rate_valid);
    EXPECT_FALSE(estimator.apply_feedback(feedback, 2200001, 1));
    EXPECT_EQ(estimator.snapshot(2200001, 15).latest_acknowledged_sequence, 7U);
    for (std::uint64_t i = 8; i <= 11; ++i) {
        SentMediaTransportPacket p{i, 3, 3000000 + i * 1000, 1, 10000};
        p.probe_generation = 8;
        ASSERT_TRUE(estimator.record_sent(p));
    }
    ASSERT_TRUE(estimator.apply_feedback({3, 1, {{9, 11009000}, {10, 11010000}}}, 3100000, 1));
    ASSERT_TRUE(estimator.apply_feedback({4, 1, {{11, 12011000}}}, 3200000, 1));
    estimate = estimator.snapshot(3200000, 15);
    EXPECT_EQ(estimate.loss_per_mille, 0U); // Short loss window no longer contains the lost first probe packet.
    EXPECT_EQ(estimate.probe_generation, 8U);
    EXPECT_FALSE(estimate.probe_rate_valid); // The entire probe still failed.
    MediaTransportEstimator bounded(2);
    for (std::uint64_t i = 1; i <= 3; ++i) {
        SentMediaTransportPacket p{i, 1, 1000000 + i * 1000, 1, 10000};
        p.probe_generation = 1;
        ASSERT_TRUE(bounded.record_sent(p));
    }
    ASSERT_TRUE(bounded.apply_feedback({1, 1, {{2, 9002000}, {3, 9003000}}}, 1100000, 1));
    EXPECT_FALSE(bounded.snapshot(1100000, 15).probe_rate_valid); // Eviction is not an ACK either.
}

TEST(AdaptivePacing, QuantizedWaitRetainsCreditWithoutIdleBurst) {
    for (const std::uint32_t rate : {750U, 3806U, 34000U}) {
        MediaPacingBudget budget;
        std::uint64_t now = 1000000;
        budget.update_rate(rate, now);
        constexpr std::size_t packet = 16384;
        constexpr unsigned packets = 400;
        const auto first = now;
        for (unsigned i = 0; i < packets; ++i) {
            auto wait = budget.delay_until_available_us(packet, now);
            if (wait) {
                const auto elapsed = ((wait + 15999) / 16000) * 16000;
                budget.observe_wait(wait, elapsed);
                now += elapsed;
            }
            ASSERT_TRUE(budget.consume(packet, now));
        }
        const double ideal_us = (packets * packet - 16464.0) * 8000.0 / rate;
        EXPECT_NEAR(static_cast<double>(now - first), ideal_us, 32000.0);
        RecordProperty("pacing_" + std::to_string(rate) + "_elapsed_us", std::to_string(now - first));
        budget.suspend(now + 10000000);
        EXPECT_LE(budget.lateness_us(), 16000U);
        unsigned immediate = 0;
        while (budget.consume(packet, now + 10000000)) ++immediate;
        EXPECT_LE(immediate, 1U);
    }
}

TEST(AdaptivePacing, RationalCadenceDoesNotAccumulateMillisecondRounding) {
    for (const auto fps : {24U, 30U, 59U, 60U}) {
        redclaw::session::FrameCadence cadence;
        std::uint64_t now = 1000;
        for (unsigned i = 0; i < fps * 120; ++i) {
            cadence.advance(now, fps);
            now = ((cadence.due_ms() + 9) / 10) * 10;
        }
        EXPECT_EQ(cadence.due_ms(), 121000U);
        cadence.advance(500000, fps);
        EXPECT_GT(cadence.due_ms(), 500000U);
        EXPECT_LE(cadence.due_ms(), 500000U + (1000 + fps - 1) / fps);
    }
}

TEST(AdaptivePacing, CaptureCadenceCapsReadyFramesAndAllowsAnImmediateRestart) {
    redclaw::session::FrameCadence cadence;
    std::uint32_t captured = 0;
    for (std::uint64_t now_ms = 1000; now_ms < 3000; ++now_ms) {
        if (now_ms >= cadence.due_ms()) {
            ++captured;
            cadence.advance(now_ms, 30);
        }
    }
    EXPECT_EQ(captured, 60U);
    ASSERT_GT(cadence.due_ms(), 2999U);

    // A recovery or geometry change can take the first frame of a new cadence immediately.
    cadence.reset();
    EXPECT_EQ(cadence.due_ms(), 0U);
    cadence.advance(2999, 30);
    EXPECT_EQ(cadence.due_ms(), 3033U);
}

TEST(AdaptivePacing, EncodeUpshiftReplacesTheOldDeadlineWithoutSendingInABurst) {
    redclaw::session::FrameCadence cadence;
    cadence.advance(4614, 1);
    EXPECT_EQ(cadence.due_ms(1), 5614U);
    EXPECT_EQ(cadence.due_ms(13), 4691U);

    cadence.advance(4860, 13);
    EXPECT_EQ(cadence.due_ms(13), 4937U);
    EXPECT_EQ(cadence.due_ms(1), 4937U);
    EXPECT_EQ(cadence.due_ms(26), 4899U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(AdaptivePacing, MediaUpshiftDoesNotWaitForThePreviousOneFpsSlot) {
    using namespace std::chrono_literals;
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<std::uint64_t> send_times;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket& packet) {
            {
                std::lock_guard lock(mutex);
                send_times.push_back(packet.steady_send_us);
            }
            ready.notify_one();
        }, {}));
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 12000;
    policy.in_flight_limit_bytes = 16 * 1024;
    pacer.update_policy(policy, 10, 0);
    const auto submit_frame = [&](std::uint64_t id, std::uint32_t fps) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = frame.rate_revision = id;
        frame.codec = 1;
        frame.width = 640;
        frame.height = 360;
        frame.target_fps = fps;
        frame.target_bitrate_kbps = 1000;
        frame.keyframe = true;
        frame.payload.resize(320);
        return pacer.submit(std::move(frame));
    };
    ASSERT_TRUE(submit_frame(1, 1));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1500ms, [&] { return send_times.size() == 1; }));
    }
    ASSERT_TRUE(submit_frame(2, 18));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1500ms, [&] { return send_times.size() == 2; }));
        EXPECT_GE(send_times[1] - send_times[0], 50000U);
        EXPECT_LT(send_times[1] - send_times[0], 800000U);
    }
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(AdaptivePacing, ProbeBoundaryDoesNotPauseOrdinaryMedia) {
    using namespace std::chrono_literals;
    DesktopMediaSendPacer pacer;
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<MediaPacerFrameEvent> terminal;
    std::atomic<std::uint64_t> packets{0};
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) {
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket&) { ++packets; },
        [&](const MediaPacerFrameEvent& event) {
            if (event.type == MediaPacerFrameEventType::kKeyframeRequired) return;
            {
                std::lock_guard lock(mutex);
                terminal = event;
            }
            ready.notify_one();
        }));
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 12000;
    policy.in_flight_limit_bytes = 512 * 1024;
    policy.feedback_horizon_us = 100000;
    policy.recovery_probe = {
        .generation = 1,
        .phase = MediaRecoveryProbePhase::kProbing,
        .wire_budget_bytes = 2 * 16 * 1024,
        .baseline_rate_kbps = 8000,
        .recovery = false,
    };
    pacer.update_policy(policy, 20, 0);
    PacedEncodedVideoFrame frame;
    frame.frame_id = frame.rate_revision = frame.codec = 1;
    frame.width = 640;
    frame.height = 360;
    frame.target_fps = 30;
    frame.target_bitrate_kbps = 3806;
    frame.keyframe = true;
    frame.payload.assign(100000, 0x55);
    ASSERT_TRUE(pacer.submit(std::move(frame)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 2s, [&] { return terminal.has_value(); }));
    }
    const auto telemetry = pacer.telemetry();
    pacer.stop();
    ASSERT_EQ(terminal->type, MediaPacerFrameEventType::kSent);
    EXPECT_GT(packets.load(), 2U);
    EXPECT_GT(telemetry.probe_end_sequence, 0U);
    EXPECT_EQ(telemetry.deadline_drops, 0U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(AdaptivePacing, LateCadenceRequestWaitsForAFullTrainWithinTheByteLimit) {
    using namespace std::chrono_literals;
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 3200;
    policy.in_flight_limit_bytes = 65536;
    std::vector<SentMediaTransportPacket> sent;
    std::mutex mutex;
    std::condition_variable ready;
    std::uint64_t completed = 0;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [&] {
            if (policy.decision_revision == 1) {
                // The first frame has already been packetized as a single packet.
                ++policy.decision_revision;
                policy.recovery_probe.generation = 7;
                policy.recovery_probe.phase = MediaRecoveryProbePhase::kProbing;
                policy.recovery_probe.wire_budget_bytes = 16384;
                policy.recovery_probe.baseline_rate_kbps = 3200;
                policy.recovery_probe.cadence_probe_kbps = 1600;
                pacer.update_policy(policy, 10, 0);
            }
            return MediaPacerTransportState{.open = true};
        },
        [&](const SentMediaTransportPacket& packet) { sent.push_back(packet); },
        [&](const MediaPacerFrameEvent& event) {
            if (event.type == MediaPacerFrameEventType::kSent) {
                std::lock_guard lock(mutex);
                completed = event.frame_id;
                ready.notify_one();
            }
        }));
    pacer.update_policy(policy, 10, 0);
    for (unsigned id = 1; id <= 2; ++id) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = id;
        frame.rate_revision = frame.codec = 1;
        frame.width = 640;
        frame.height = 360;
        frame.target_fps = 5;
        frame.target_bitrate_kbps = 3200;
        frame.keyframe = id == 1;
        frame.payload.resize(id == 1 ? 8000 : 18000);
        ASSERT_TRUE(pacer.submit(std::move(frame)));
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 2s, [&] { return completed == id; }));
        if (id == 1) {
            EXPECT_EQ(pacer.telemetry().probe_end_sequence, 0U);
            EXPECT_EQ(pacer.telemetry().probe_packets_sent, 0U);
        }
    }
    EXPECT_EQ(pacer.telemetry().probe_packets_sent, 2U);
    pacer.stop();
    ASSERT_GE(sent.size(), 3U);
    EXPECT_EQ(sent[0].probe_generation, 0U);
    EXPECT_EQ(sent[1].probe_generation, 7U);
    EXPECT_EQ(sent[2].probe_generation, 7U);
    EXPECT_LE(sent[1].wire_bytes + sent[2].wire_bytes, 16384U);
    EXPECT_EQ(sent.back().probe_generation, 0U);
}

TEST(AdaptivePacing, SmallCadenceProbeReassemblesOneRealFrameWithABoundedTrain) {
    using namespace std::chrono_literals;
    EncodedVideoFrameReassembler reassembler;
    std::vector<std::uint8_t> assembled;
    std::vector<SentMediaTransportPacket> sent;
    std::mutex mutex;
    std::condition_variable ready;
    bool complete = false;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [&](std::span<const std::uint8_t> bytes) {
            EncodedVideoFragmentView fragment;
            if (!parse_encoded_video_fragment(bytes, &fragment)) {
                return MediaPacerSendResult{};
            }
            auto result = reassembler.push(fragment, fragment.transport_sequence);
            if (result.status == EncodedVideoReassemblyStatus::kComplete) {
                assembled = std::move(result.frame.payload);
            }
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket& p) { sent.push_back(p); },
        [&](const MediaPacerFrameEvent& e) {
            if (e.type == MediaPacerFrameEventType::kSent) {
                std::lock_guard lock(mutex);
                complete = true;
                ready.notify_one();
            }
        }));
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 3196;
    policy.in_flight_limit_bytes = 16384;
    policy.recovery_probe.generation = 4;
    policy.recovery_probe.phase = MediaRecoveryProbePhase::kProbing;
    policy.recovery_probe.wire_budget_bytes = 16384;
    policy.recovery_probe.baseline_rate_kbps = 200;
    policy.recovery_probe.recovery = false;
    policy.recovery_probe.cadence_probe_kbps = 125;
    pacer.update_policy(policy, 10, 0);
    PacedEncodedVideoFrame frame;
    frame.frame_id = frame.rate_revision = frame.codec = 1;
    frame.width = 640;
    frame.height = 360;
    frame.target_fps = 1;
    frame.target_bitrate_kbps = 3196;
    frame.keyframe = true;
    const std::vector<std::uint8_t> payload(320, 0x6d);
    frame.payload = payload;
    ASSERT_TRUE(pacer.submit(std::move(frame)));
    {
        std::unique_lock lock(mutex);
        EXPECT_TRUE(ready.wait_for(lock, 2s, [&] { return complete; }));
    }
    const auto telemetry = pacer.telemetry();
    pacer.stop();
    EXPECT_EQ(assembled, payload);
    ASSERT_EQ(sent.size(), 4U);
    for (const auto& packet : sent) {
        EXPECT_EQ(packet.probe_generation, policy.recovery_probe.generation);
    }
    MediaTransportEstimator estimator;
    MediaTransportFeedbackBatch feedback{1, 1, {}};
    for (std::size_t i = 0; i < sent.size(); ++i) {
        if (i != 0) {
            const auto gap_us = (sent[i - 1].wire_bytes * 8000ULL
                + policy.recovery_probe.cadence_probe_kbps - 1) / policy.recovery_probe.cadence_probe_kbps;
            EXPECT_GE(sent[i].send_begin_us, sent[i - 1].send_begin_us + gap_us);
        }
        ASSERT_TRUE(estimator.record_sent(sent[i]));
        feedback.arrivals.push_back({sent[i].transport_sequence, sent[i].send_begin_us + 8000000});
    }
    const auto feedback_us = sent.back().steady_send_us + 10000;
    ASSERT_TRUE(estimator.apply_feedback(feedback, feedback_us, 1));
    const auto estimate = estimator.snapshot(feedback_us, 10);
    EXPECT_TRUE(estimate.probe_rate_valid);
    EXPECT_EQ(estimate.probe_generation, policy.recovery_probe.generation);
    EXPECT_LE(estimate.probe_delivery_bitrate_kbps, policy.recovery_probe.cadence_probe_kbps * 2);
    EXPECT_EQ(telemetry.probe_end_sequence, sent.back().transport_sequence);
    EXPECT_EQ(telemetry.probe_packets_sent, 4U);
    EXPECT_LE(telemetry.probe_wire_bytes, policy.recovery_probe.wire_budget_bytes);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(AdaptivePacing, KeyframeHistoryAndReceiverEchoDoNotBuildLatency) {
    using namespace std::chrono_literals;
    std::mutex mutex;
    std::condition_variable ready;
    std::atomic<std::uint64_t> sent{0};
    std::atomic<bool> delay_first{true};
    // Join callbacks before their synchronization state is destroyed, including
    // an early return from a failed assertion.
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [&](std::span<const std::uint8_t>) {
            if (delay_first.exchange(false)) std::this_thread::sleep_for(150ms);
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [](const SentMediaTransportPacket&) {},
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            if (event.type == MediaPacerFrameEventType::kSent) ++sent;
            ready.notify_all();
        },
        [&] {
            // Pair with the waiter's mutex so readiness cannot change and
            // notify between its predicate check and entering the wait.
            std::lock_guard lock(mutex);
            ready.notify_all();
        }));
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 100000;
    policy.in_flight_limit_bytes = 512 * 1024;
    policy.feedback_horizon_us = 20000;
    policy.receiver_frame_period_us = 250000;
    pacer.update_policy(policy, 10, 0);
    const auto make_frame = [](std::uint64_t id, bool keyframe) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = id;
        frame.rate_revision = 1;
        frame.codec = 1;
        frame.width = 640;
        frame.height = 360;
        frame.target_fps = 30;
        frame.target_bitrate_kbps = 3806;
        frame.keyframe = keyframe;
        frame.payload.assign(1000, static_cast<std::uint8_t>(id));
        return frame;
    };
    ASSERT_TRUE(pacer.submit(make_frame(1, true)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1s, [&] { return sent.load() == 1 && pacer.can_accept_frame(); }));
    }
    EXPECT_EQ(pacer.telemetry().queue_target_frames, 0U);
    const auto started = std::chrono::steady_clock::now();
    for (std::uint64_t id = 2; id <= 5; ++id) {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1s, [&] { return pacer.can_accept_frame(); }));
        lock.unlock();
        ASSERT_TRUE(pacer.submit(make_frame(id, false)));
    }
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1s, [&] { return sent.load() == 5; }));
    }
    const auto elapsed = std::chrono::steady_clock::now() - started;
    pacer.stop();
    EXPECT_LT(elapsed, 500ms);
}

TEST(AdaptivePacing, TokenLimitedServiceDoesNotExpandFrameQueue) {
    using namespace std::chrono_literals;
    std::mutex mutex;
    std::condition_variable ready;
    std::atomic<std::uint64_t> sent{0};
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) {
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [](const SentMediaTransportPacket&) {},
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            if (event.type == MediaPacerFrameEventType::kSent) ++sent;
            ready.notify_all();
        },
        [&] {
            std::lock_guard lock(mutex);
            ready.notify_all();
        }));
    MediaCongestionDecision policy;
    policy.decision_revision = 1;
    policy.pacing_bitrate_kbps = 1500;
    policy.in_flight_limit_bytes = 512 * 1024;
    policy.feedback_horizon_us = 100000;
    pacer.update_policy(policy, 10, 0);
    const auto make_frame = [](std::uint64_t id, bool keyframe, std::size_t bytes) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = id;
        frame.rate_revision = 1;
        frame.codec = 1;
        frame.width = 640;
        frame.height = 360;
        frame.target_fps = 30;
        frame.target_bitrate_kbps = 3806;
        frame.keyframe = keyframe;
        frame.payload.assign(bytes, static_cast<std::uint8_t>(id));
        return frame;
    };
    ASSERT_TRUE(pacer.submit(make_frame(1, true, 1000)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 1s, [&] { return sent.load() == 1 && pacer.can_accept_frame(); }));
    }
    ASSERT_TRUE(pacer.submit(make_frame(2, false, 64 * 1024)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 2s, [&] { return sent.load() == 2; }));
    }
    const auto telemetry = pacer.telemetry();
    pacer.stop();
    EXPECT_TRUE(telemetry.frame_token_limited);
    EXPECT_EQ(telemetry.queue_target_frames, 0U);
    EXPECT_LE(telemetry.queue_target_us, 50000U);
}

TEST(AdaptiveController, NoDemandOrUnrelatedAcknowledgementCannotConfirmProbe) {
    MediaCongestionController controller;
    MediaCongestionSample s;
    s.now_steady_ms = 1000;
    s.encoder_target_bitrate_kbps = 3806;
    s.media_channel_open = s.rtt_fresh = true;
    s.smoothed_rtt_ms = 10;
    s.demand.target_fps = 30;
    s.transport.feedback_fresh = s.transport.delivery_rate_valid = true;
    s.transport.application_limited = false;
    s.transport.delivery_bitrate_kbps = 3806;
    s.transport.feedback_interval_us = s.transport.feedback_round_trip_us = 100000;
    for (unsigned i = 1; i <= 20; ++i) {
        s.now_steady_ms += 100;
        s.transport.feedback_sample_id = i;
        EXPECT_FALSE(controller.update(s).probe);
    }
    s.demand.pending_bytes = 200000;
    s.demand.token_limited = true;
    ++s.transport.feedback_sample_id;
    const auto probe = controller.update(s);
    ASSERT_TRUE(probe.probe);
    EXPECT_GT(probe.pacing_bitrate_kbps, s.encoder_target_bitrate_kbps);
    ++s.transport.feedback_sample_id;
    s.transport.acknowledged_packets += 1000;
    EXPECT_EQ(controller.update(s).recovery_probe.phase, MediaRecoveryProbePhase::kProbing);
    s.demand.probe_end_sequence = 9;
    s.transport.latest_acknowledged_sequence = 9;
    s.transport.probe_generation = probe.recovery_probe.generation;
    s.transport.probe_rate_valid = true;
    s.transport.probe_delivery_bitrate_kbps = probe.pacing_bitrate_kbps;
    ++s.transport.feedback_sample_id;
    EXPECT_EQ(controller.update(s).recovery_probe.phase, MediaRecoveryProbePhase::kConfirmed);
}

// The virtual network generates packet arrival spans from capacity; it does
// not echo the controller's requested rate as a successful probe result.
TEST(AdaptiveController, GeneratedPathsConvergeDrainAndRecoverWithoutRetuning) {
    for (unsigned seed = 1; seed <= 12; ++seed) {
        SCOPED_TRACE(seed);
        std::mt19937 rng(seed);
        const std::uint32_t high = 26000 + rng() % 70000;
        const std::uint32_t low = 1000 + rng() % 5000;
        const std::uint32_t rtt = 5 + rng() % 250;
        MediaTransportEstimator estimator;
        MediaCongestionController controller;
        MediaCongestionSample s;
        s.encoder_target_bitrate_kbps = 3806;
        s.media_channel_open = s.rtt_fresh = true;
        s.smoothed_rtt_ms = rtt;
        s.demand = {.pending_bytes = 512 * 1024, .target_fps = 30, .token_limited = true};
        std::uint64_t now = 1000000, sequence = 0;
        s.now_steady_ms = now / 1000;
        auto d = controller.update(s);
        std::uint32_t highest = d.pacing_bitrate_kbps, lowest = highest;
        for (unsigned round = 1; round <= 180; ++round) {
            const auto base_capacity = round > 60 && round <= 110 ? low : high;
            // Continuous capacity drift plus a competing flow, without any
            // per-path controller tuning. Abrupt drop/recovery remain above.
            const double competition = round % 31 >= 20 ? 0.7 : 1.0;
            const auto capacity = static_cast<std::uint32_t>(base_capacity * competition
                * (1.0 + 0.15 * std::sin(round * 0.2)));
            s.smoothed_rtt_ms = rtt + static_cast<std::uint32_t>(rtt * 0.2 * (1 + std::sin(round * 0.13)));
            const auto send_gap = std::max<std::uint64_t>(1, 16384ULL * 8000 / d.pacing_bitrate_kbps);
            const auto receive_gap = std::max(send_gap, 16384ULL * 8000 / capacity);
            const bool probing = d.recovery_probe.phase == MediaRecoveryProbePhase::kProbing;
            const auto packets = probing ? std::clamp<std::size_t>(d.recovery_probe.wire_budget_bytes / 16384, 2, 8) : 8;
            MediaTransportFeedbackBatch feedback{round, 1, {}};
            const auto lost_packet = rng() % 23 == 0 ? rng() % packets : packets;
            for (std::size_t p = 0; p < packets; ++p) {
                SentMediaTransportPacket sent{++sequence, round, now + (p + 1) * send_gap, 1, 16384};
                sent.application_limited = p == 0;
                sent.probe_generation = probing ? d.recovery_probe.generation : 0;
                ASSERT_TRUE(estimator.record_sent(sent));
                // Sparse independent loss blocks probes; congestion loss is
                // accompanied by capacity/queue evidence, not a fixed loss %.
                if (p != lost_packet)
                    feedback.arrivals.push_back({sequence, 90000000 + now + (p + 1) * receive_gap});
            }
            // Vary reverse-path aggregation/jitter independently of delivery.
            now += packets * receive_gap + s.smoothed_rtt_ms * 1000ULL
                + rng() % (1000 + s.smoothed_rtt_ms * 500);
            ASSERT_TRUE(estimator.apply_feedback(feedback, now, 1));
            s.transport = estimator.snapshot(now, s.smoothed_rtt_ms);
            s.now_steady_ms = now / 1000;
            s.rtt_sample_id = round;
            s.rtt_queue_delay_ms = static_cast<std::uint32_t>((receive_gap - send_gap) * packets / 1000);
            s.demand.probe_end_sequence = probing ? sequence : 0;
            d = controller.update(s);
            EXPECT_GT(d.pacing_bitrate_kbps, 0U);
            EXPECT_LE(d.in_flight_limit_bytes, 1024U * 1024U);
            if (round <= 60) highest = std::max(highest, d.pacing_bitrate_kbps);
            if (round > 60 && round <= 110) lowest = std::min(lowest, d.pacing_bitrate_kbps);
        }
        EXPECT_GT(highest, 3806U);
        EXPECT_LT(lowest, highest);
        EXPECT_GT(d.pacing_bitrate_kbps, lowest);
        RecordProperty("path_" + std::to_string(seed) + "_peak_kbps", highest);
    }
}

TEST(AdaptiveController, CongestionFreezesAllowanceAndRecoveryDoesNotUseCollapsedTokenClock) {
    MediaCongestionController controller;
    MediaCongestionSample s;
    s.encoder_target_bitrate_kbps = 3806;
    s.smoothed_rtt_ms = 10;
    s.rtt_fresh = s.media_channel_open = true;
    s.demand.target_fps = 30;
    s.rtt_queue_delay_ms = 900;
    s.now_steady_ms = 1000;
    std::uint64_t allowance = 0;
    MediaCongestionDecision d;
    for (unsigned i = 1; i <= 12; ++i) {
        s.rtt_sample_id = i;
        d = controller.update(s);
        if (i == 1) allowance = d.queue_allowance_us;
        EXPECT_EQ(d.queue_allowance_us, allowance);
        EXPECT_NE(d.pressure, MediaNetworkPressure::kStable);
        s.now_steady_ms += (d.feedback_horizon_us + 999) / 1000 + 1;
    }
    const auto collapsed = d.pacing_bitrate_kbps;
    s.now_steady_ms += 300000;
    s.rtt_queue_delay_ms = 0;
    ++s.rtt_sample_id;
    s.recovery_budget_blocked = true;
    d = controller.update(s);
    EXPECT_TRUE(d.probe);
    EXPECT_GT(d.pacing_bitrate_kbps, collapsed);
    EXPECT_LE(d.recovery_probe.wire_budget_bytes, 2U * 16384U);
    EXPECT_EQ(d.in_flight_limit_bytes, 16384U);
    EXPECT_FALSE(d.delivery_rate_valid);
}

TEST(AdaptiveController, MediaEventsDoNotReplayAnOldRttOrLocalPressureObservation) {
    for (const bool local : {false, true}) {
        MediaCongestionController controller;
        MediaCongestionSample s;
        s.encoder_target_bitrate_kbps = 3806;
        s.now_steady_ms = 1000;
        s.demand.target_fps = 30;
        s.media_channel_open = s.rtt_fresh = true;
        s.rtt_sample_id = 1;
        s.rtt_queue_delay_ms = local ? 0 : 220;
        s.local_backpressure = local;
        const auto first = controller.update(s);
        if (local) {
            ASSERT_TRUE(first.backoff);
        } else {
            ASSERT_FALSE(first.backoff);
            ++s.rtt_sample_id;
            s.now_steady_ms += 500;
            ASSERT_TRUE(controller.update(s).backoff);
        }
        for (std::uint64_t ack = 1; ack <= 8; ++ack) {
            MediaTransportEstimate t;
            t.feedback_fresh = true;
            t.feedback_sample_id = ack;
            const auto decision = controller.on_feedback(t, s.demand, 1000 + ack * 1000);
            EXPECT_FALSE(decision.backoff);
            EXPECT_FALSE(decision.cut_bitrate);
            EXPECT_EQ(decision.backoff_count, 1U);
        }
    }
}

TEST(AdaptiveController, UncertainForwardQueueCannotCascadeRateCollapse) {
    MediaCongestionController controller;
    MediaCongestionSample s;
    s.encoder_target_bitrate_kbps = 8000;
    s.media_channel_open = s.rtt_fresh = true;
    s.smoothed_rtt_ms = 10;
    s.demand.target_fps = 30;
    s.transport.feedback_fresh = s.transport.delivery_rate_valid = true;
    s.transport.application_limited = false;
    s.transport.delivery_bitrate_kbps = 8000;
    s.transport.feedback_interval_us = s.transport.feedback_round_trip_us = 100000;
    s.now_steady_ms = 1000;
    for (unsigned i = 1; i <= 8; ++i) {
        s.transport.feedback_sample_id = i;
        s.now_steady_ms += 200;
        ASSERT_FALSE(controller.update(s).backoff);
    }

    s.transport.queue_delay_ms = 200;
    s.transport.delivery_bitrate_kbps = 4000;
    s.now_steady_ms += 200;
    ++s.transport.feedback_sample_id;
    EXPECT_FALSE(controller.update(s).backoff);
    s.now_steady_ms += 200;
    ++s.transport.feedback_sample_id;
    const auto drained = controller.update(s);
    ASSERT_TRUE(drained.backoff);
    ASSERT_EQ(drained.backoff_count, 1U);
    ASSERT_LT(drained.pacing_bitrate_kbps, 8000U);
    ASSERT_GT(drained.pacing_bitrate_kbps, 2000U);

    for (unsigned i = 0; i < 12; ++i) {
        s.now_steady_ms += 500;
        ++s.transport.feedback_sample_id;
        if (i >= 3) {
            s.transport.delivery_rate_valid = false;
            s.transport.delivery_bitrate_kbps = 0;
        }
        const auto repeated = controller.update(s);
        EXPECT_FALSE(repeated.backoff);
        EXPECT_EQ(repeated.backoff_count, 1U);
        EXPECT_EQ(repeated.pacing_bitrate_kbps, drained.pacing_bitrate_kbps);
    }

    s.transport.queue_delay_ms = 0;
    s.transport.delivery_rate_valid = true;
    s.transport.delivery_bitrate_kbps = drained.pacing_bitrate_kbps;
    s.now_steady_ms += 500;
    ++s.transport.feedback_sample_id;
    EXPECT_FALSE(controller.update(s).backoff);
}

TEST(AdaptiveController, FailedProbeCancelsIncrementBeforeBaselineBackoff) {
    MediaCongestionController controller;
    MediaCongestionSample s;
    s.encoder_target_bitrate_kbps = 8000;
    s.media_channel_open = s.rtt_fresh = true;
    s.smoothed_rtt_ms = 10;
    s.demand.target_fps = 30;
    s.transport.feedback_fresh = s.transport.delivery_rate_valid = true;
    s.transport.application_limited = false;
    s.transport.delivery_bitrate_kbps = 8000;
    s.transport.feedback_interval_us = s.transport.feedback_round_trip_us = 100000;
    s.now_steady_ms = 1000;
    for (unsigned i = 1; i <= 8; ++i) {
        s.transport.feedback_sample_id = i;
        s.now_steady_ms += 200;
        (void)controller.update(s);
    }
    s.demand.pending_bytes = 512 * 1024;
    s.demand.token_limited = true;
    ++s.transport.feedback_sample_id;
    const auto probe = controller.update(s);
    ASSERT_TRUE(probe.probe);
    ASSERT_GT(probe.pacing_bitrate_kbps, 8000U);

    s.now_steady_ms += 200;
    ++s.transport.feedback_sample_id;
    ++s.rtt_sample_id;
    s.rtt_queue_delay_ms = 200;
    s.transport.queue_delay_ms = 200;
    s.transport.delivery_bitrate_kbps = 500;
    const auto cancelled = controller.update(s);
    EXPECT_EQ(cancelled.recovery_probe.phase, MediaRecoveryProbePhase::kCancelled);
    EXPECT_FALSE(cancelled.backoff);
    EXPECT_EQ(cancelled.backoff_count, 0U);
    EXPECT_EQ(cancelled.pacing_bitrate_kbps, 8000U);
}

// HEVC at the measured live bitrate fits most frames in one packet, so
// feedback is application-limited almost continuously: no delivery samples, no
// probes. These tests model that feedback shape (target 2664, max 3196 kbps).
MediaCongestionSample hevc_application_limited_sample(std::uint32_t floor_kbps) {
    MediaCongestionSample s;
    s.now_steady_ms = 1000;
    s.encoder_target_bitrate_kbps = 2664;
    s.pacing_floor_kbps = floor_kbps;
    s.media_channel_open = s.rtt_fresh = true;
    s.smoothed_rtt_ms = 10;
    s.demand.target_fps = 30;
    s.transport.feedback_fresh = true;
    s.transport.application_limited = true;
    s.transport.delivery_rate_valid = false;
    s.transport.feedback_interval_us = s.transport.feedback_round_trip_us = 50000;
    return s;
}

TEST(AdaptiveController, PacingFloorFollowsEncoderBudgetWithHeadroom) {
    EXPECT_EQ(resolve_media_pacing_floor_kbps(0, 0), 0U);
    EXPECT_EQ(resolve_media_pacing_floor_kbps(2664, 3196), 3330U);
    EXPECT_EQ(resolve_media_pacing_floor_kbps(2664, 4000), 4000U);
    EXPECT_EQ(resolve_media_pacing_floor_kbps(3806, 0), 4757U);
}

TEST(AdaptiveController, ApplicationLimitedBackpressureCollapsesCapWithoutFloor) {
    MediaCongestionController controller;
    auto s = hevc_application_limited_sample(0);
    MediaCongestionDecision d;
    for (unsigned i = 1; i <= 12; ++i) {
        s.now_steady_ms += 500;
        s.local_backpressure = true;
        ++s.rtt_sample_id;
        d = controller.update(s);
        s.local_backpressure = false;
        s.now_steady_ms += 500;
        d = controller.update(s);
    }
    EXPECT_LT(d.pacing_bitrate_kbps, s.encoder_target_bitrate_kbps / 4);
    for (unsigned i = 1; i <= 60; ++i) {
        s.now_steady_ms += 500;
        ++s.transport.feedback_sample_id;
        d = controller.update(s);
    }
    EXPECT_LT(d.pacing_bitrate_kbps, s.encoder_target_bitrate_kbps / 4)
        << "application-limited feedback cannot probe the collapsed cap back up";
}

TEST(AdaptiveController, ApplicationLimitedLocalBackpressureNeverDrainsBelowDemandFloor) {
    MediaCongestionController controller;
    const auto floor_kbps = resolve_media_pacing_floor_kbps(2664, 3196);
    auto s = hevc_application_limited_sample(floor_kbps);
    MediaCongestionDecision d = controller.update(s);
    EXPECT_GE(d.pacing_bitrate_kbps, floor_kbps);
    bool held = false;
    for (unsigned i = 1; i <= 40; ++i) {
        s.now_steady_ms += 500;
        s.local_backpressure = true;
        ++s.transport.feedback_sample_id;
        d = controller.update(s);
        held |= d.cap_reason == "local_backpressure_floor_hold";
        EXPECT_GE(d.pacing_bitrate_kbps, floor_kbps);
        EXPECT_TRUE(d.pressure != MediaNetworkPressure::kStable);
        s.local_backpressure = false;
        s.now_steady_ms += 500;
        d = controller.update(s);
        EXPECT_GE(d.pacing_bitrate_kbps, floor_kbps);
    }
    EXPECT_TRUE(held);
    EXPECT_EQ(d.pacing_floor_kbps, floor_kbps);
    EXPECT_GE(d.in_flight_limit_bytes, 16384U);
}

void advance_receipt(MediaCongestionSample& sample) {
    auto& t = sample.transport;
    ++t.feedback_sample_id;
    t.matched_feedback_id = t.feedback_sample_id;
    t.rate_revision = sample.rate_revision;
    t.last_feedback_host_us = sample.now_steady_ms * 1000;
    t.latest_acknowledged_sequence += 12;
    t.serviced_sequence = t.latest_acknowledged_sequence;
}

TEST(AdaptiveController, Incident135145DoesNotMultiplyOneHoleAcrossRollingFeedback) {
    MediaCongestionController controller;
    auto s = hevc_application_limited_sample(3762);
    s.encoder_target_bitrate_kbps = 3010;
    s.transport.application_limited = false;
    s.transport.delivery_rate_valid = true;
    s.rate_revision = s.source_revision = 5;
    s.transport.feedback_interval_us = 100000;
    s.transport.feedback_round_trip_us = 126061;
    // Observed per-second values. Intervening ACKs model the same hole
    // persisting in the 500 ms window, not additional packet losses.
    const unsigned rtt[] = {2, 3, 7, 7, 2, 7, 7, 6};
    const unsigned queue[] = {15, 17, 15, 25, 31, 68, 30, 26};
    for (unsigned i = 0; i < 8; ++i) {
        s.now_steady_ms = 1000 + i * 1000;
        s.rtt_ack_steady_ms = s.now_steady_ms;
        ++s.rtt_sample_id;
        s.rtt_queue_delay_ms = rtt[i];
        s.transport.queue_delay_ms = queue[i];
        s.transport.delivery_bitrate_kbps = i == 3 || i == 4 ? 577 : 3100;
        s.transport.lost_packets = i >= 3 ? 27 : 20;
        s.transport.loss_per_mille = i == 3 ? 118 : 0;
        advance_receipt(s);
        auto d = controller.update(s);
        if (i == 3) {
            for (int ack = 0; ack < 4; ++ack) {
                s.now_steady_ms += 100;
                advance_receipt(s);
                d = controller.on_feedback(s.transport, s.demand, s.now_steady_ms);
                EXPECT_EQ(d.backoff_count, 0U);
            }
            EXPECT_GT(d.ack_clock_until_us, s.now_steady_ms * 1000);
        }
        EXPECT_EQ(d.backoff_count, 0U);
        EXPECT_EQ(d.pacing_bitrate_kbps, 3762U);
    }
    s.transport.matched_feedback_id = 0;
    EXPECT_EQ(controller.update(s).ack_clock_until_us, 0U);
}

TEST(AdaptiveController, DistinctLossBurstsStillDrain) {
    MediaCongestionController controller;
    auto s = hevc_application_limited_sample(3762);
    s.transport.application_limited = false;
    s.transport.delivery_rate_valid = true;
    s.transport.delivery_bitrate_kbps = 580;
    s.transport.loss_per_mille = 118;
    s.rate_revision = 5;
    for (unsigned i = 1; i <= 3; ++i) {
        s.now_steady_ms += 120;
        ++s.transport.lost_packets;
        advance_receipt(s);
        const auto d = controller.update(s);
        EXPECT_EQ(d.backoff, i == 3);
        EXPECT_EQ(d.ack_clock_until_us, 0U);
    }
}

TEST(AdaptiveController, AlternatingLossAndSuccessfulBatchesStillDrain) {
    MediaCongestionController controller;
    auto s = hevc_application_limited_sample(3762);
    s.transport.application_limited = false;
    s.transport.delivery_rate_valid = true;
    s.transport.delivery_bitrate_kbps = 580;
    s.transport.loss_per_mille = 118;
    s.rate_revision = 5;
    for (unsigned i = 0; i < 6; ++i) {
        s.now_steady_ms += 80;
        s.rtt_ack_steady_ms = s.now_steady_ms;
        ++s.rtt_sample_id;
        s.transport.lost_packets = 1 + i / 2;
        advance_receipt(s);
        const auto d = controller.update(s);
        EXPECT_EQ(d.backoff_count, i >= 4 ? 1U : 0U);
        if (i >= 2) {
            EXPECT_EQ(d.ack_clock_until_us, 0U);
        }
    }
}

TEST(AdaptiveController, LateSnapshotCannotReopenAckClockOrRenewDeadline) {
    MediaCongestionController controller;
    auto s = hevc_application_limited_sample(3762);
    s.rate_revision = 5;
    for (int i = 0; i < 3; ++i) {
        s.now_steady_ms += 80;
        s.rtt_ack_steady_ms = s.now_steady_ms;
        ++s.rtt_sample_id;
        advance_receipt(s);
        controller.update(s);
    }
    const auto deadline = controller.update(s).ack_clock_until_us;
    ASSERT_GT(deadline, 0U);
    s.transport.feedback_round_trip_us *= 3;
    EXPECT_EQ(controller.update(s).ack_clock_until_us, deadline);
    auto newer = s;
    newer.now_steady_ms += 10;
    advance_receipt(newer);
    newer.transport.queue_delay_ms = 120;
    auto d = controller.on_feedback(newer.transport, newer.demand, newer.now_steady_ms);
    EXPECT_EQ(d.ack_clock_until_us, 0U);
    EXPECT_EQ(controller.update(s).decision_revision, d.decision_revision);
    EXPECT_EQ(controller.update(s).ack_clock_until_us, 0U);
}

TEST(AdaptiveController, NetworkDrainRestoresOnTwoFreshReceiptsWithoutTimedHold) {
    MediaCongestionController controller;
    const auto floor_kbps = resolve_media_pacing_floor_kbps(2664, 3196);
    auto s = hevc_application_limited_sample(floor_kbps);
    s.rate_revision = 5;
    s.transport.application_limited = false;
    s.transport.delivery_rate_valid = true;
    s.transport.delivery_bitrate_kbps = floor_kbps;
    s.transport.feedback_sample_id = 1;
    for (unsigned i = 0; i < 8; ++i) {
        s.now_steady_ms += 200;
        ++s.transport.feedback_sample_id;
        (void)controller.update(s);
    }
    s.transport.queue_delay_ms = 200;
    s.transport.delivery_bitrate_kbps = floor_kbps / 2;
    MediaCongestionDecision d;
    for (unsigned i = 0; i < 3 && !d.backoff; ++i) {
        s.now_steady_ms += 200;
        ++s.transport.feedback_sample_id;
        d = controller.update(s);
    }
    ASSERT_TRUE(d.backoff);
    EXPECT_EQ(d.cap_reason, "measured_congestion_drain");
    EXPECT_LT(d.pacing_bitrate_kbps, floor_kbps);
    const auto drained = d.pacing_bitrate_kbps;
    const auto drain_ms = s.now_steady_ms;

    s.transport.queue_delay_ms = 0;
    s.transport.application_limited = true;
    s.transport.delivery_rate_valid = false;
    s.transport.delivery_bitrate_kbps = 0;
    for (unsigned i = 1; i <= 3; ++i) {
        s.now_steady_ms = drain_ms + 100 * i;
        s.rtt_ack_steady_ms = s.now_steady_ms;
        ++s.rtt_sample_id;
        advance_receipt(s);
        d = controller.update(s);
        if (i < 3) {
            EXPECT_EQ(d.pacing_bitrate_kbps, drained);
            EXPECT_EQ(controller.update(s).pacing_bitrate_kbps, drained);
        }
    }
    EXPECT_EQ(d.pacing_bitrate_kbps, floor_kbps);
    EXPECT_EQ(d.cap_reason, "demand_floor_restored");
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(AdaptivePacing, ProtectedFrameSharesThePathWithoutSpendingAProbe) {
    using namespace std::chrono_literals;
    MediaCongestionController controller;
    auto sample = hevc_application_limited_sample(3000);
    sample.media_channel_open = true;
    sample.demand.target_fps = 8;
    sample.transport.feedback_sample_id = 10;
    sample.transport.feedback_fresh = false;
    sample.transport.feedback_age_ms = 800;
    sample.transport.expired_in_flight_packets = 1;
    const auto protection = controller.update(sample);
    ASSERT_EQ(protection.pacing_bitrate_kbps, 128U);
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<SentMediaTransportPacket> sent;
    std::uint64_t completed = 0;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](std::span<const std::uint8_t>) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; },
        [&](const SentMediaTransportPacket& packet) { sent.push_back(packet); },
        [&](const MediaPacerFrameEvent& event) {
            if (event.type == MediaPacerFrameEventType::kSent) {
                std::lock_guard lock(mutex);
                completed = event.frame_id;
                ready.notify_one();
            }
        }));
    pacer.update_policy(protection, 10, 0);
    for (unsigned id = 1; id <= 2; ++id) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = id;
        frame.rate_revision = frame.codec = 1;
        frame.width = 640;
        frame.height = 360;
        frame.target_fps = id == 1 ? 30 : 1;
        frame.target_bitrate_kbps = 1455;
        frame.keyframe = id == 1;
        frame.payload.resize(id == 1 ? 1024 : 8800);
        ASSERT_TRUE(pacer.submit(std::move(frame)));
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, 2s, [&] { return completed == id; }));
    }
    EXPECT_EQ(pacer.telemetry().probe_packets_sent, 0U);
    pacer.stop();
    ASSERT_EQ(sent.size(), 5U);
    EXPECT_EQ(sent[0].frame_id, 1U);
    EXPECT_EQ(sent[1].frame_id, 2U);
    for (std::size_t i = 2; i < sent.size(); ++i) {
        EXPECT_EQ(sent[i].probe_generation, 0U);
        const auto minimum_us = sent[i - 1].wire_bytes * 8000ULL / protection.low_rate_burst_kbps;
        EXPECT_GE(sent[i].send_begin_us - sent[i - 1].send_begin_us, minimum_us);
    }
    MediaTransportEstimator estimator;
    MediaTransportFeedbackBatch feedback{11, 1, {}};
    for (const auto& packet : sent) {
        ASSERT_TRUE(estimator.record_sent(packet));
        feedback.arrivals.push_back({packet.transport_sequence, packet.steady_send_us + 30000});
    }
    const auto ack_us = sent.back().steady_send_us + 65000;
    ASSERT_TRUE(estimator.apply_feedback(feedback, ack_us, 1));
    const auto estimate = estimator.snapshot(ack_us, 65);
    EXPECT_LT(estimate.matched_packet_kbps, kAdaptiveStreamBitrateFloorKbps);
    EXPECT_TRUE(estimate.delivery_rate_valid);
    EXPECT_FALSE(estimate.application_limited);
    EXPECT_FALSE(estimate.probe_rate_valid);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(AdaptiveController, SevereQueueAndAckStallReserveMediaHeadroomForControl) {
    MediaCongestionController controller;
    auto sample = hevc_application_limited_sample(3000);
    sample.media_channel_open = true;
    sample.demand.target_fps = 8;
    sample.transport.feedback_sample_id = 10;
    (void)controller.update(sample);

    sample.now_steady_ms += 800;
    sample.transport.feedback_fresh = false;
    sample.transport.feedback_age_ms = 800;
    sample.transport.expired_in_flight_packets = 12;
    const auto drain = controller.update(sample);
    EXPECT_EQ(drain.cap_reason, "protect_control_path");
    EXPECT_EQ(drain.pacing_bitrate_kbps, 128U);
    EXPECT_TRUE(drain.cut_bitrate);
    EXPECT_EQ(sample.demand.target_fps, 8U);
    EXPECT_FALSE(drain.probe);

    sample.now_steady_ms += 200;
    sample.transport.feedback_fresh = true;
    sample.transport.feedback_sample_id += 1;
    const auto without_ping = controller.on_feedback(sample.transport, sample.demand, sample.now_steady_ms);
    EXPECT_EQ(without_ping.pacing_bitrate_kbps, 128U);

    sample.demand.target_fps = 1;
    sample.transport.feedback_age_ms = 0;
    for (unsigned i = 0; i < 2; ++i) {
        sample.now_steady_ms += 1000;
        ++sample.rtt_sample_id;
        sample.rtt_ack_steady_ms = sample.now_steady_ms;
        ++sample.transport.feedback_sample_id;
        (void)controller.update(sample);
    }
    sample.now_steady_ms += 2500;
    ++sample.rtt_sample_id;
    sample.rtt_ack_steady_ms = sample.now_steady_ms;
    EXPECT_EQ(controller.update(sample).pacing_bitrate_kbps, 128U);
    advance_receipt(sample);
    EXPECT_EQ(controller.update(sample).pacing_bitrate_kbps, 128U);
    sample.now_steady_ms += 100;
    advance_receipt(sample);
    EXPECT_GT(controller.update(sample).pacing_bitrate_kbps, 128U);
}

TEST(AdaptiveController, FreshSevereControlRttReservesCapacityBeforeMediaFeedbackStalls) {
    MediaCongestionController controller;
    auto sample = hevc_application_limited_sample(2400);
    sample.media_channel_open = true;
    sample.demand.target_fps = 30;
    sample.rtt_ack_steady_ms = sample.now_steady_ms;
    (void)controller.update(sample);

    sample.now_steady_ms += 1000;
    ++sample.rtt_sample_id;
    sample.rtt_ack_steady_ms = sample.now_steady_ms;
    sample.rtt_queue_delay_ms = 355;
    const auto decision = controller.update(sample);
    EXPECT_EQ(decision.cap_reason, "protect_control_path");
    EXPECT_EQ(decision.pacing_bitrate_kbps, 128U);
    EXPECT_EQ(decision.in_flight_limit_bytes, 16U * 1024U);
    EXPECT_TRUE(decision.cut_bitrate);
    EXPECT_FALSE(decision.probe);
    EXPECT_FALSE(decision.probe);
}

TEST(AdaptiveController, ConfirmedRttPressureEscalatesLatchedLocalBackpressure) {
    MediaCongestionController controller;
    const auto floor_kbps = resolve_media_pacing_floor_kbps(2664, 3196);
    auto sample = hevc_application_limited_sample(floor_kbps);
    (void)controller.update(sample);
    sample.local_backpressure = true;
    sample.now_steady_ms += 500;
    const auto local = controller.update(sample);
    ASSERT_TRUE(local.backoff);
    ASSERT_EQ(local.cap_reason, "local_backpressure_floor_hold");
    EXPECT_EQ(local.pacing_bitrate_kbps, floor_kbps);
    sample.now_steady_ms += 500;
    EXPECT_FALSE(controller.update(sample).backoff);

    sample.rtt_queue_delay_ms = 200;
    sample.now_steady_ms += 500;
    ++sample.rtt_sample_id;
    EXPECT_FALSE(controller.update(sample).backoff);
    sample.now_steady_ms += 500;
    ++sample.rtt_sample_id;
    const auto network = controller.update(sample);
    EXPECT_TRUE(network.backoff);
    EXPECT_EQ(network.cap_reason, "measured_congestion_drain");
    EXPECT_LT(network.pacing_bitrate_kbps, floor_kbps);
    sample.now_steady_ms += 500;
    ++sample.rtt_sample_id;
    EXPECT_FALSE(controller.update(sample).backoff);
}

TEST(AdaptiveController, DemandFloorDoesNotOverrideActiveNetworkPressure) {
    MediaCongestionController controller;
    const auto floor_kbps = resolve_media_pacing_floor_kbps(2664, 3196);
    auto s = hevc_application_limited_sample(floor_kbps);
    s.transport.application_limited = false;
    s.transport.delivery_rate_valid = true;
    s.transport.delivery_bitrate_kbps = floor_kbps;
    for (unsigned i = 1; i <= 8; ++i) {
        s.now_steady_ms += 200;
        s.transport.feedback_sample_id = i;
        (void)controller.update(s);
    }
    s.transport.queue_delay_ms = 400;
    s.transport.delivery_bitrate_kbps = floor_kbps / 3;
    MediaCongestionDecision d;
    for (unsigned i = 0; i < 40; ++i) {
        s.now_steady_ms += 200;
        ++s.transport.feedback_sample_id;
        d = controller.update(s);
    }
    EXPECT_LT(d.pacing_bitrate_kbps, floor_kbps);
    EXPECT_NE(d.cap_reason, "demand_floor_restored");
}

}  // namespace
