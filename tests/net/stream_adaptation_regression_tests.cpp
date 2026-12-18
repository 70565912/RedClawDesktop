// The paired workflow runs the original trial, cooldown and rollback tests
// in the pinned R32 tree. R33 shares the transport, RTT and static checks.
#include <gtest/gtest.h>
#include <iostream>
#include <limits>
#include "redclaw/net/video_frame_transport.h"
#include "../../src/runtime/stream_adaptive_control_state.h"

namespace redclaw::net {
TEST(StreamAdaptationRegression, PingDeadlineDoesNotSkipAnEarlyHeartbeatOrLockToOneFps) {
    runtime::StreamRttTelemetry rtt;
    ASSERT_EQ(rtt.begin_due_ping(1004, 30), 1U);
    rtt.clear_pending_ping();
    EXPECT_EQ(rtt.begin_due_ping(2000, 30), 0U);
    ASSERT_EQ(rtt.begin_due_ping(2004, 1), 2U);
    for (unsigned i = 1; i <= 4; ++i) {
        const auto due = 2004 + i * 1250;
        rtt.clear_pending_ping();
        EXPECT_EQ(rtt.begin_due_ping(due - 1, 1), 0U);
        ASSERT_EQ(rtt.begin_due_ping(due, 1), 2U + i);
    }
    EXPECT_EQ(rtt.begin_due_ping(8254, 1), 0U);
    EXPECT_EQ(rtt.begin_due_ping(10003, 1), 0U);
    EXPECT_EQ(rtt.ping_timeout_count, 0U);
    EXPECT_EQ(rtt.begin_due_ping(10004, 30), 7U);
    EXPECT_EQ(rtt.ping_timeout_count, 1U);
    rtt.clear_pending_ping();
    EXPECT_EQ(rtt.begin_due_ping(15000, 30), 8U);
    rtt.clear_pending_ping();
    EXPECT_EQ(rtt.begin_due_ping(15001, 30), 0U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
class DrainingMediaProbe : public testing::Test {
protected:
    void seed() {
        sample.source_revision = 3;
        sample.rate_revision = 28;
        sample.encoder_target_bitrate_kbps = 3200;
        sample.maximum_fps = 30;
        sample.demand.target_fps = 30;
        sample.mean_frame_wire_bytes = 12000;
        sample.media_channel_open = true;
        sample.cadence_probe_allowed = true;
        sample.presentation_advanced = true;
        (void)observe(1000, 4, 0);
        (void)observe(2000, 4, 0);
        sample.demand.target_fps = 2;
        // The existing 30 FPS path has a 40.96 ms allowance. The queue
        // at the previous trial's RTT relief was still far above it.
    }

    MediaCongestionDecision observe(
        std::uint64_t at_ms,
        std::uint32_t rtt_queue_ms,
        std::uint32_t media_queue_ms,
        bool fresh_match = true) {
        sample.now_steady_ms = at_ms;
        sample.rtt_fresh = true;
        sample.rtt_ack_steady_ms = at_ms;
        sample.rtt_queue_delay_ms = rtt_queue_ms;
        sample.smoothed_rtt_ms = 7 + rtt_queue_ms;
        ++sample.rtt_sample_id;
        if (fresh_match) {
            ++sample.transport.feedback_sample_id;
            sample.transport.matched_feedback_id = sample.transport.feedback_sample_id;
            sample.transport.last_feedback_host_us = at_ms * 1000;
        }
        sample.transport.feedback_fresh = true;
        sample.transport.rate_revision = sample.rate_revision;
        sample.transport.queue_delay_ms = media_queue_ms;
        return controller.update(sample);
    }

    MediaCongestionDecision finish(
        std::uint64_t at_ms,
        std::uint32_t media_queue_ms,
        std::uint64_t generation) {
        sample.demand.probe_end_sequence = 16;
        sample.transport.latest_acknowledged_sequence = 16;
        sample.transport.probe_generation = generation;
        sample.transport.probe_acknowledged_bytes = 9150;
        sample.transport.probe_delivery_bitrate_kbps = 3100;
        sample.transport.probe_rate_valid = true;
        return observe(at_ms, 3, media_queue_ms);
    }

    MediaCongestionController controller;
    MediaCongestionSample sample;
};

TEST_F(DrainingMediaProbe, CrossRevisionQueueSurgeNeedsIndependentFreshRttPressure) {
    for (unsigned scenario = 0; scenario < 8; ++scenario) {
        SCOPED_TRACE(scenario);
        controller.reset();
        sample = {};
        seed();
        sample.cadence_probe_allowed = false;
        sample.demand.target_fps = 16;
        sample.mean_frame_wire_bytes = 6985;
        sample.transport.application_limited = true;
        (void)observe(3000, 1, 30);
        ++sample.rate_revision;
        sample.demand.target_fps = 24;
        sample.transport.acknowledged_bitrate_kbps = 1170;
        if (scenario != 6) {
            sample.transport.application_limited = false;
            sample.transport.delivery_rate_valid = true;
            sample.transport.delivery_bitrate_kbps = scenario == 7 ? 3100 : 1149;
        }
        if (scenario == 1) {
            auto arrival = sample.transport;
            arrival.rate_revision = sample.rate_revision;
            arrival.matched_feedback_id = ++arrival.feedback_sample_id;
            arrival.last_feedback_host_us = 3999000;
            arrival.queue_delay_ms = 246;
            EXPECT_FALSE(controller.on_feedback(arrival, sample.demand, 3999).backoff);
        }
        if (scenario == 5) {
            --sample.rtt_sample_id;
        }
        const auto surge = observe(4000, scenario == 2 ? 1 : 135, scenario == 3 ? 30 : 246, scenario != 4);
        if (scenario < 2) {
            EXPECT_TRUE(surge.backoff);
            EXPECT_TRUE(surge.budget_cut);
            EXPECT_LT(surge.budget_target_fps, 16U);
            EXPECT_NE(surge.cap_reason, "protect_control_path");
            const auto repeated = controller.update(sample);
            EXPECT_FALSE(repeated.backoff);
            EXPECT_FALSE(repeated.budget_cut);
        } else {
            EXPECT_FALSE(surge.backoff);
            EXPECT_FALSE(surge.budget_cut);
        }
    }
}

TEST_F(DrainingMediaProbe, PreviousRevisionProofDoesNotDelayANewLowRateMeasurement) {
    seed();
    sample.demand.target_fps = 1;
    const auto first = observe(3000, 1, 2);
    ASSERT_TRUE(first.probe);
    const auto measured = finish(3600, 2, first.recovery_probe.generation);
    ASSERT_TRUE(measured.clear_probe_budget);
    ASSERT_GT(measured.budget_target_fps, 3U);
    sample.demand.target_fps = 3;
    ++sample.rate_revision;
    sample.demand.probe_end_sequence = 0;
    const auto early = observe(4500, 1, 15);
    EXPECT_FALSE(early.probe);
    EXPECT_FALSE(early.budget_probed);
    const auto reopened = observe(5500, 1, 4);
    ASSERT_TRUE(reopened.probe);
    EXPECT_FALSE(reopened.budget_probed);
    EXPECT_GT(reopened.recovery_probe.generation, first.recovery_probe.generation);
    const auto proof = finish(5900, 1, reopened.recovery_probe.generation);
    EXPECT_TRUE(proof.clear_probe_budget);
    EXPECT_GE(proof.budget_target_fps, 12U);
}

TEST_F(DrainingMediaProbe, MatchedTrainDuringOneRttPulseWaitsForAHealthyClearPath) {
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        SCOPED_TRACE(scenario);
        controller.reset();
        sample = {};
        seed();
        sample.demand.target_fps = 1;
        sample.cadence_probe_allowed = false;
        (void)observe(3000, 1, 2);
        sample.cadence_probe_allowed = true;
        const auto opening = observe(4000, 1, 62);
        ASSERT_TRUE(opening.probe);
        sample.demand.probe_end_sequence = 16;
        sample.transport.latest_acknowledged_sequence = 16;
        sample.transport.probe_generation = opening.recovery_probe.generation;
        sample.transport.probe_acknowledged_bytes = 9150;
        sample.transport.probe_delivery_bitrate_kbps = 1118;
        sample.transport.probe_rate_valid = true;
        if (scenario == 5) sample.transport.loss_per_mille = 1;
        const auto pulse = observe(4800, 88, 57);
        EXPECT_FALSE(pulse.budget_probed);
        EXPECT_EQ(pulse.pacing_bitrate_kbps, opening.recovery_probe.baseline_rate_kbps);
        sample.transport.loss_per_mille = 0;
        if (scenario == 2) ++sample.rate_revision;
        if (scenario == 3) sample.native_send_queue_blocked = true;
        const auto next = observe(5600, scenario == 1 ? 91 : 2, 54);
        EXPECT_FALSE(next.budget_probed);
        sample.native_send_queue_blocked = false;
        const auto clear = observe(scenario == 4 ? 10000 : 6400, 1, 51);
        if (scenario == 0) {
            EXPECT_TRUE(clear.clear_probe_budget);
            EXPECT_EQ(clear.recovery_probe.generation, opening.recovery_probe.generation);
            EXPECT_GT(clear.budget_target_fps, 1U);
            ++sample.rate_revision;
            sample.recovery_budget_blocked = true;
            const auto recovery = observe(7000, 1, 2);
            ASSERT_TRUE(recovery.probe);
            ASSERT_GT(recovery.recovery_probe.generation, opening.recovery_probe.generation);
            ASSERT_EQ(recovery.recovery_probe.cadence_probe_kbps, 0U);
            EXPECT_FALSE(recovery.budget_probed);
            sample.recovery_budget_blocked = false;
            const auto unmeasured = observe(7100, 1, 2);
            EXPECT_FALSE(unmeasured.budget_probed);
            EXPECT_FALSE(unmeasured.clear_probe_budget);
        } else {
            EXPECT_FALSE(clear.budget_probed);
        }
    }
}

TEST_F(DrainingMediaProbe, ProtectedSingleFramesCanReopenOnlyAMeasuredProbe) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 750;
    EXPECT_FALSE(observe(4000, 2, 94).probe);
    EXPECT_FALSE(observe(5000, 2, 77).probe);
    EXPECT_FALSE(observe(6000, 2, 77, false).probe);
    const auto start = observe(7000, 2, 74);
    ASSERT_TRUE(start.probe);
    EXPECT_FALSE(start.budget_probed);
    EXPECT_LE(start.recovery_probe.wire_budget_bytes, 64U * 1024U);
    const auto measured = finish(7500, 72, start.recovery_probe.generation);
    EXPECT_TRUE(measured.clear_probe_budget);
    EXPECT_EQ(measured.budget_target_fps, 9U);
    sample.buffered_amount = 1;
    const auto pending = observe(7700, 2, 72);
    EXPECT_FALSE(pending.clear_probe_budget);
    ASSERT_TRUE(pending.budget_probed);
    EXPECT_LE(pending.budget_target_fps, measured.budget_target_fps);
}

TEST_F(DrainingMediaProbe, ProtectedPacketSpacingCanOnlyReopenAProbe) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 276; // 2280 bytes and a 65 ms ACK.
    sample.transport.delivery_bitrate_kbps = 495;
    sample.transport.delivery_rate_valid = true;
    sample.transport.application_limited = true;
    EXPECT_FALSE(observe(4000, 1, 84).probe);
    EXPECT_FALSE(observe(5000, 1, 82).probe);
    EXPECT_FALSE(observe(6000, 1, 81).probe);
    sample.transport.application_limited = false;
    sample.transport.delivery_bitrate_kbps = 260;
    EXPECT_FALSE(observe(7000, 1, 80).probe);
    sample.transport.delivery_bitrate_kbps = 495;
    EXPECT_FALSE(observe(8000, 1, 78).probe);
    const auto decision = observe(9000, 1, 75);
    EXPECT_TRUE(decision.probe);
    EXPECT_FALSE(decision.budget_probed);
    EXPECT_EQ(decision.recovery_probe.baseline_rate_kbps, 128U);
}

TEST_F(DrainingMediaProbe, DelayedPathRetainsHeadroomForVariableFrameCosts) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 750;
    (void)observe(4000, 1, 94);
    (void)observe(5000, 1, 77);
    const auto start = observe(6000, 1, 74);
    ASSERT_TRUE(start.probe);
    sample.demand.probe_end_sequence = 16;
    sample.transport.latest_acknowledged_sequence = 16;
    sample.transport.probe_generation = start.recovery_probe.generation;
    sample.transport.probe_acknowledged_bytes = 9000;
    sample.transport.probe_delivery_bitrate_kbps = 1000;
    sample.transport.probe_rate_valid = true;
    const auto measured = observe(6500, 1, 52);
    ASSERT_TRUE(measured.clear_probe_budget);
    EXPECT_NE(measured.low_rate_burst_kbps, 0U);
    EXPECT_GT(measured.pacing_bitrate_kbps, 128U);
    EXPECT_EQ(measured.budget_target_fps, 7U);
    // A single low queue reading during a burst is not a new train.
    EXPECT_EQ(observe(6600, 1, 23).budget_target_fps, 7U);
    const auto clear = observe(6800, 1, 3);
    ASSERT_TRUE(clear.clear_probe_budget);
    EXPECT_EQ(clear.budget_target_fps, 9U);
}

TEST_F(DrainingMediaProbe, FirstDelayedProbeReservesHeadroomAcrossThePacketSpacingBoundary) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    (void)observe(4000, 1, 3);
    const auto probe = observe(5000, 1, 1);
    ASSERT_TRUE(probe.probe);
    const auto limited = finish(5500, 33, probe.recovery_probe.generation);
    ASSERT_TRUE(limited.clear_probe_budget);
    const auto full = limited.media_budget_kbps * 125 / limited.wire_bytes_per_frame;
    ASSERT_GT(full, kClearLowFpsProbeCeiling);
    EXPECT_LE(limited.budget_target_fps, full * 100 / kMediaPacingFloorHeadroomPercent + 1);
    EXPECT_LE(limited.budget_target_fps, kClearLowFpsProbeCeiling);
    const auto clear = observe(6000, 1, 3);
    EXPECT_GT(clear.budget_target_fps, kClearLowFpsProbeCeiling);
}

TEST_F(DrainingMediaProbe, PartialDeepRecoveryCanMeasureMoreThanTheFailedStep) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    (void)observe(4000, 1, 3);
    const auto first = observe(5000, 1, 1);
    ASSERT_TRUE(first.probe);
    ASSERT_TRUE(finish(5500, 1, first.recovery_probe.generation).budget_probed);
    sample.demand.target_fps = 5;
    ++sample.rate_revision;
    sample.demand.probe_end_sequence = 0;
    (void)observe(7000, 1, 1);
    (void)observe(9000, 1, 1);
    const auto second = observe(11000, 1, 1);
    ASSERT_TRUE(second.probe);
    const auto measured = finish(11500, 1, second.recovery_probe.generation);
    EXPECT_GT(measured.budget_target_fps, 12U);
    EXPECT_LE(measured.budget_target_fps, 18U);
}

TEST_F(DrainingMediaProbe, NewInteractiveRevisionCanMeasureAgainOnlyOnAnEmptyPath) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    (void)observe(4000, 1, 3);
    const auto first = observe(5000, 1, 1);
    ASSERT_TRUE(first.probe);
    ASSERT_TRUE(finish(5500, 12, first.recovery_probe.generation).budget_probed);
    sample.demand.target_fps = 10;
    ++sample.rate_revision;
    sample.demand.probe_end_sequence = 0;
    EXPECT_FALSE(observe(6800, 1, 0).probe);
    EXPECT_FALSE(observe(7300, 1, 18).probe);
    const auto next = observe(7800, 1, 1);
    ASSERT_TRUE(next.probe);
    EXPECT_FALSE(next.budget_probed);
    EXPECT_GT(next.recovery_probe.generation, first.recovery_probe.generation);
}

TEST_F(DrainingMediaProbe, PreservePacketSpacingWhenTheFirstOrdinaryTrainFailsAfterProtection) {
    seed();
    sample.pacing_floor_kbps = 1818;
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    (void)observe(4000, 1, 28);
    const auto first = observe(5000, 1, 26);
    ASSERT_TRUE(first.probe);
    ASSERT_EQ(first.recovery_probe.baseline_rate_kbps, 128U);
    sample.demand.probe_end_sequence = 16;
    sample.transport.latest_acknowledged_sequence = 16;
    sample.transport.probe_generation = first.recovery_probe.generation;
    sample.transport.probe_acknowledged_bytes = 8100;
    sample.transport.probe_delivery_bitrate_kbps = 563;
    sample.transport.probe_rate_valid = true;
    const auto cancelled = observe(6100, 172, 46);
    EXPECT_FALSE(cancelled.budget_probed);
    ASSERT_EQ(cancelled.recovery_probe.phase, MediaRecoveryProbePhase::kCancelled);
    const auto pressure = observe(7100, 100, 54);
    EXPECT_EQ(pressure.media_budget_kbps, 0U);
    EXPECT_NE(pressure.low_rate_burst_kbps, 0U);
    EXPECT_EQ(pressure.pacing_bitrate_kbps, 128U);
    sample.demand.probe_end_sequence = 0;
    (void)observe(8100, 2, 32);
    const auto next = observe(9100, 1, 17);
    ASSERT_TRUE(next.probe);
    EXPECT_GT(next.recovery_probe.generation, first.recovery_probe.generation);
    EXPECT_GT(next.recovery_probe.cadence_probe_kbps, 128U);
    EXPECT_FALSE(next.budget_probed);
    const auto measured = finish(9800, 1, next.recovery_probe.generation);
    EXPECT_TRUE(measured.clear_probe_budget);
    EXPECT_GE(measured.budget_target_fps, 12U);
}

TEST_F(DrainingMediaProbe, FailedProtectedProbeCannotRestoreDemandFloor) {
    seed();
    sample.pacing_floor_kbps = 1818;
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 750;
    (void)observe(4000, 2, 94);
    (void)observe(5000, 2, 77);
    const auto start = observe(6000, 2, 74);
    ASSERT_TRUE(start.probe);
    sample.demand.probe_end_sequence = 16;
    sample.transport.latest_acknowledged_sequence = 16;
    sample.transport.probe_generation = start.recovery_probe.generation;
    sample.transport.probe_acknowledged_bytes = 8100;
    sample.transport.probe_delivery_bitrate_kbps = 232;
    sample.transport.probe_rate_valid = true;
    const auto failed = observe(6500, 1, 72);
    EXPECT_FALSE(failed.budget_probed);
    EXPECT_EQ(failed.pacing_bitrate_kbps, 128U);
    sample.transport.matched_packet_kbps = 220;
    const auto later = observe(10000, 2, 74);
    EXPECT_EQ(later.cap_reason, "protect_control_path");
    EXPECT_EQ(later.pacing_bitrate_kbps, 128U);
}

TEST_F(DrainingMediaProbe, WeakOrUnhealthySingleFramesKeepControlProtection) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 230;
    for (unsigned i = 4; i <= 7; ++i) {
        EXPECT_EQ(observe(i * 1000, 1, 72).cap_reason, "protect_control_path");
    }
    sample.transport.matched_packet_kbps = 750;
    sample.transport.loss_per_mille = 1;
    EXPECT_FALSE(observe(8000, 1, 72).probe);
    sample.transport.loss_per_mille = 0;
    EXPECT_FALSE(observe(9000, 1, 72).probe);
    EXPECT_FALSE(observe(10000, 1, 96).probe);
    sample.buffered_amount = 1;
    EXPECT_FALSE(observe(11000, 1, 96).probe);
    sample.buffered_amount = 0;
    ++sample.rate_revision;
    EXPECT_FALSE(observe(12000, 1, 96).probe);
    EXPECT_EQ(observe(13000, 1, 200).pacing_bitrate_kbps, 128U);
}

TEST_F(DrainingMediaProbe, ProtectedQueueJitterPermitsMeasurementWithoutARelease) {
    seed();
    sample.demand.target_fps = 30;
    ASSERT_EQ(observe(3000, 826, 591).cap_reason, "protect_control_path");
    sample.demand.target_fps = 1;
    ++sample.rate_revision;
    sample.transport.matched_packet_kbps = 500;
    EXPECT_FALSE(observe(4000, 1, 58).probe);
    EXPECT_FALSE(observe(5000, 1, 58).probe);
    const auto next = observe(6000, 1, 65);
    EXPECT_TRUE(next.probe);
    EXPECT_FALSE(next.budget_probed);
    EXPECT_EQ(next.recovery_probe.baseline_rate_kbps, 128U);
}

TEST_F(DrainingMediaProbe, PlaybackHoldNeedsMatchedLosslessDeliveryBeforeMeasuring) {
    seed();
    sample.demand.target_fps = 1;
    (void)observe(4000, 1, 48);
    const auto eligible = [&](unsigned presented) {
        return runtime::can_probe_during_playback_hold(sample, 2000, 1, 1, presented);
    };
    ASSERT_TRUE(eligible(1));
    EXPECT_FALSE(eligible(0));
    sample.now_steady_ms = 3999;
    EXPECT_FALSE(eligible(1));
    sample.now_steady_ms = 4000;
    sample.transport.bounded_queue_excess_ms = 23;
    EXPECT_FALSE(eligible(1));
    sample.transport.bounded_queue_excess_ms = 0;
    sample.transport.loss_per_mille = 1;
    EXPECT_FALSE(eligible(1));
    sample.transport.loss_per_mille = 0;
    sample.buffered_amount = 1;
    EXPECT_FALSE(eligible(1));
    sample.buffered_amount = 0;
    ++sample.rate_revision;
    EXPECT_FALSE(eligible(1));
}

TEST_F(DrainingMediaProbe, FallingQueueAndNewMatchedFeedbackCanExerciseCadenceBeforeDrainCompletes) {
    seed();
    EXPECT_FALSE(observe(3000, 465, 555).probe);
    EXPECT_FALSE(observe(4000, 3, 400).probe);
    const auto armed = observe(5000, 3, 310);
    ASSERT_TRUE(armed.probe);
    EXPECT_EQ(armed.cap_reason, "draining_cadence_media_probe");
    EXPECT_LE(armed.recovery_probe.wire_budget_bytes, 32768U);
    EXPECT_LE(armed.in_flight_limit_bytes, 32768U);
    EXPECT_FALSE(armed.budget_probed);
    const auto measured = finish(5800, 260, armed.recovery_probe.generation);
    ASSERT_TRUE(measured.draining_probe_budget);
    EXPECT_TRUE(measured.budget_probed);
    EXPECT_EQ(measured.budget_target_fps, 4U);

    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample playback;
    playback.current_target_fps = 2;
    playback.maximum_target_fps = 30;
    playback.rate_revision = 28;
    playback.source_revision = 3;
    playback.revision_consistent = playback.source_active = playback.presentation_feedback_available = true;
    playback.queue_trial_allowed = measured.draining_probe_budget;
    playback.displayable_caught_up = true;
    playback.window_ms = 1000;
    playback.matched_feedback_id = 116;
    playback.media_queue_ms = 260;
    playback.transmitted_frames = playback.presented_frames = playback.decoded_frames = playback.reassembled_frames = 2;
    playback.wire_bytes_per_frame = measured.wire_bytes_per_frame;
    playback.probed_target_fps = measured.budget_target_fps;
    const auto trial = receiver.update(playback);
    ASSERT_EQ(trial.target_fps, 4U);
    EXPECT_FALSE(trial.trial_confirmed);
    playback.current_target_fps = trial.target_fps;
    ++playback.rate_revision;
    playback.network_stable = true;
    playback.queue_trial_allowed = false;
    playback.media_queue_ms = 4;
    playback.transmitted_frames = playback.presented_frames = playback.decoded_frames
        = playback.reassembled_frames = trial.target_fps;
    for (unsigned i = 0; i < 5; ++i) {
        ++playback.matched_feedback_id;
        EXPECT_EQ(receiver.update(playback).trial_confirmed, i == 4);
    }
}

TEST_F(DrainingMediaProbe, ReplayedFeedbackCannotArmAndAReboundConsumesTheEarlyProbe) {
    seed();
    EXPECT_FALSE(observe(3000, 465, 555).probe);
    EXPECT_FALSE(observe(4000, 3, 425).probe);
    EXPECT_FALSE(observe(4500, 3, 365, false).probe);
    EXPECT_FALSE(observe(4800, 3, 325, false).probe);
    const auto armed = observe(5000, 3, 310);
    ASSERT_TRUE(armed.probe);
    const auto rejected = finish(5700, 340, armed.recovery_probe.generation);
    EXPECT_EQ(rejected.recovery_probe.phase, MediaRecoveryProbePhase::kCancelled);
    EXPECT_FALSE(rejected.budget_probed);
    EXPECT_FALSE(observe(6200, 3, 260).probe);
    EXPECT_FALSE(observe(6900, 3, 180).probe);
    EXPECT_FALSE(observe(7300, 3, 120).probe);
    const auto drained = observe(8100, 3, 25);
    EXPECT_TRUE(drained.probe);
    EXPECT_EQ(drained.cap_reason, "cadence_media_probe");
}

TEST_F(DrainingMediaProbe, CutSceneProbeRemainsBoundedWhenFramesBecomeCheaper) {
    seed();
    sample.demand.target_fps = 14;
    const auto armed = observe(3000, 3, 2);
    ASSERT_TRUE(armed.probe);
    ASSERT_EQ(armed.cap_reason, "cadence_media_probe");
    // A lighter frame arrives while the train is in flight. Its cheaper cost
    // must not turn the same proof into a larger trial.
    sample.mean_frame_wire_bytes = 2000;
    const auto measured = finish(3200, 2, armed.recovery_probe.generation);
    ASSERT_TRUE(measured.budget_probed);
    EXPECT_EQ(measured.budget_target_fps, 21U);
}

TEST_F(DrainingMediaProbe, DeepCapProofIsDiscardedWhenQueueReboundsBeforeClear) {
    seed();
    sample.demand.target_fps = 1;
    EXPECT_FALSE(observe(3000, 465, 698).probe);
    EXPECT_FALSE(observe(4000, 3, 620).probe);
    const auto armed = observe(5000, 3, 585);
    ASSERT_TRUE(armed.probe);
    const auto measured = finish(5800, 384, armed.recovery_probe.generation);
    ASSERT_EQ(measured.recovery_probe.phase, MediaRecoveryProbePhase::kConfirmed);
    EXPECT_FALSE(measured.budget_probed);
    EXPECT_FALSE(observe(6400, 3, 400).clear_probe_budget);
    EXPECT_FALSE(observe(7300, 3, 2).clear_probe_budget);
}

TEST_F(DrainingMediaProbe, LossAndNativeQueuePressureStillBlockEarlyProbe) {
    seed();
    EXPECT_FALSE(observe(3000, 465, 555).probe);
    EXPECT_FALSE(observe(4000, 3, 420).probe);
    sample.transport.loss_per_mille = 10;
    EXPECT_FALSE(observe(5000, 3, 300).probe);
    sample.transport.loss_per_mille = 0;
    EXPECT_FALSE(observe(5600, 3, 280).probe);
    EXPECT_FALSE(observe(6000, 3, 260).probe);
    sample.native_send_queue_blocked = true;
    EXPECT_FALSE(observe(6600, 3, 220).probe);
    EXPECT_FALSE(observe(7100, 3, 180).probe);
}

TEST_F(DrainingMediaProbe, ExpiredUnconsumedEarlyBudgetRestoresTheOriginalCap) {
    seed();
    EXPECT_FALSE(observe(3000, 465, 555).probe);
    EXPECT_FALSE(observe(4000, 3, 348).probe);
    const auto armed = observe(5000, 3, 230);
    ASSERT_TRUE(armed.probe);
    const auto measured = finish(5800, 205, armed.recovery_probe.generation);
    ASSERT_TRUE(measured.draining_probe_budget);
    MediaCongestionDecision expired;
    for (std::uint64_t at = 6500; at <= 11500; at += 1000) {
        expired = observe(at, 3, 205);
    }
    EXPECT_FALSE(expired.draining_probe_budget);
    EXPECT_FALSE(expired.budget_probed);
    EXPECT_FALSE(expired.probe);
    EXPECT_EQ(expired.pacing_bitrate_kbps, armed.recovery_probe.baseline_rate_kbps);
}

TEST_F(DrainingMediaProbe, R4RecordedQueueWithoutMatchedPacketIdentityIsInsufficient) {
    seed();
    // R4 retained 348 ms at +3.355 s and 230 ms at +5.437 s. The
    // sanitised logs do not retain their matched-feedback watermarks.
    sample.transport.matched_feedback_id = 0;
    EXPECT_FALSE(observe(5355, 3, 348, false).probe);
    EXPECT_FALSE(observe(7437, 3, 230, false).probe);
    // Original regular probe and receiver-side playback followed later. The
    // replay does not turn either historical aggregate into a new matched ACK.
    EXPECT_FALSE(observe(15000, 3, 60, false).budget_probed);
}

TEST(StreamAdaptationRegression, R2MatchedFeedbackCutsUsingTheSameFrameCostAsRecovery) {
    // R2 Controller baseline: 212192 receive bytes/s, 352 assembled in 20.31 s.
    // At 32 KiB/s it recorded 31040 bytes/s and 16 assembled in 21.69 s.
    // Use its completed-frame cost as a proxy for the unlogged Host wire cost.
    const auto baseline_cost = static_cast<unsigned>(212192 * 20.31 / 352);
    MediaCongestionController network;
    MediaCongestionSample s;
    s.source_revision = 3;
    s.rate_revision = 28;
    s.mean_frame_wire_bytes = baseline_cost;
    s.encoder_target_bitrate_kbps = 4000;
    s.demand.target_fps = 18;
    s.maximum_fps = 30;
    s.now_steady_ms = 1000;
    s.media_channel_open = true;
    s.transport.rate_revision = 28;
    (void)network.update(s);
    s.mean_frame_wire_bytes = 0;
    s.transport.delivery_rate_valid = s.transport.feedback_fresh = true;
    s.transport.application_limited = false;
    s.transport.acknowledged_bitrate_kbps = s.transport.delivery_bitrate_kbps = 31040 * 8 / 1000;
    s.transport.queue_delay_ms = 467; // Host at 23:26:24.
    s.transport.feedback_round_trip_us = 2240730;
    s.transport.feedback_sample_id = 1;
    (void)network.on_feedback(s.transport, s.demand, 2000);
    ++s.transport.feedback_sample_id;
    (void)network.on_feedback(s.transport, s.demand, 2100);
    s.now_steady_ms = 2200;
    const auto d = network.update(s);
    ASSERT_TRUE(d.budget_cut);
    EXPECT_EQ(d.wire_bytes_per_frame, baseline_cost);
    const auto fps = select_stream_target_fps(18, false, d, {});
    EXPECT_LE(fps, 2U);
    EXPECT_EQ(fps, std::max(1U, d.media_budget_kbps * 125 / baseline_cost));
    EXPECT_FALSE(network.update(s).budget_cut);
}

TEST_F(DrainingMediaProbe, SinglePacketFramesDrainOnlyOnCorroboratedQueueGrowth) {
    for (unsigned scenario = 0; scenario < 9; ++scenario) {
        SCOPED_TRACE(scenario);
        controller.reset();
        sample = {};
        seed();
        sample.demand.target_fps = 10;
        sample.transport.application_limited = true;
        sample.transport.acknowledged_bitrate_kbps = 963;
        sample.cadence_probe_allowed = false;
        if (scenario == 6) {
            // The ACK bound disproves the first raw queue reading.
            sample.transport.bounded_queue_excess_ms = 224;
        }
        ASSERT_FALSE(observe(3000, 11, scenario == 6 ? 4 : 228).budget_cut);
        sample.transport.bounded_queue_excess_ms = 0;
        if (scenario == 4) {
            ++sample.rate_revision;
        } else if (scenario == 5) {
            sample.demand.resource_limited = true;
        } else if (scenario >= 7) {
            if (scenario == 8) {
                // An old-source ACK arrived after the last adaptation tick.
                auto& feedback = sample.transport;
                ++feedback.feedback_sample_id;
                feedback.matched_feedback_id = feedback.feedback_sample_id;
                feedback.last_feedback_host_us = 3100000;
                (void)controller.on_feedback(feedback, sample.demand, 3100);
            }
            ++sample.source_revision;
            ASSERT_FALSE(observe(3150, 11, 228, false).budget_cut);
        }
        const auto result = observe(4000, scenario == 1 ? 11 : 154,
            scenario == 2 ? 174 : 274, scenario != 3);
        if (scenario == 0) {
            EXPECT_TRUE(result.budget_cut);
            EXPECT_TRUE(result.backoff);
            EXPECT_GT(result.budget_target_fps, 1U);
            EXPECT_LT(result.budget_target_fps, 10U);
            EXPECT_FALSE(controller.update(sample).budget_cut);
        } else {
            EXPECT_FALSE(result.budget_cut);
            EXPECT_FALSE(result.backoff);
        }
    }
}

TEST_F(DrainingMediaProbe, GradualQueueGrowthSurvivesInterveningPacketCallbacks) {
    seed();
    sample.demand.target_fps = 10;
    sample.cadence_probe_allowed = false;
    auto& feedback = sample.transport;
    feedback.application_limited = true;
    feedback.acknowledged_bitrate_kbps = 963;
    ASSERT_FALSE(observe(3000, 11, 228).budget_cut);
    for (unsigned i = 1; i <= 10; ++i) {
        ++feedback.feedback_sample_id;
        feedback.matched_feedback_id = feedback.feedback_sample_id;
        feedback.queue_delay_ms = 228 + 46 * i / 10;
        const auto ack_ms = 3000 + 100 * i;
        feedback.last_feedback_host_us = ack_ms * 1000;
        EXPECT_FALSE(controller.on_feedback(feedback, sample.demand, ack_ms).backoff);
    }
    const auto result = observe(4000, 154, 274, false);
    EXPECT_TRUE(result.budget_cut);
    EXPECT_TRUE(result.backoff);
    EXPECT_FALSE(controller.update(sample).budget_cut);
}

TEST(StreamAdaptationRegression, CongestionReappliesBudgetWhenFrameCostRises) {
    MediaCongestionController network;
    MediaCongestionSample sample;
    sample.source_revision = sample.rate_revision = 1;
    sample.encoder_target_bitrate_kbps = 3010;
    sample.demand.target_fps = 23;
    sample.mean_frame_wire_bytes = 2229;
    sample.smoothed_rtt_ms = 600;
    sample.rtt_queue_delay_ms = 595;
    sample.rtt_fresh = true;
    sample.transport.feedback_fresh = true;
    sample.transport.rate_revision = sample.rate_revision;
    sample.transport.acknowledged_bitrate_kbps = 205;
    sample.transport.queue_delay_ms = 595;
    const auto observe = [&](std::uint64_t now_ms) {
        sample.now_steady_ms = sample.rtt_ack_steady_ms = now_ms;
        ++sample.rtt_sample_id;
        ++sample.transport.feedback_sample_id;
        sample.transport.matched_feedback_id = sample.transport.feedback_sample_id;
        return network.update(sample);
    };
    EXPECT_FALSE(observe(1000).budget_cut);
    const auto first = observe(2000);
    ASSERT_TRUE(first.budget_cut);
    ASSERT_EQ(first.media_budget_kbps, 205U);
    ASSERT_EQ(first.budget_target_fps, 11U);
    sample.demand.target_fps = 11;
    sample.rate_revision = sample.transport.rate_revision = 2;
    EXPECT_FALSE(observe(3000).budget_cut);

    // Feed a heavier window that puts the smoothed cost near the recorded
    // 10,769 bytes. Delivery-rate estimation remains application-limited.
    sample.mean_frame_wire_bytes = 36000;
    sample.transport.application_limited = true;
    const auto next = observe(4000);
    ASSERT_TRUE(next.budget_cut);
    EXPECT_FALSE(next.backoff);
    EXPECT_EQ(next.media_budget_kbps, first.media_budget_kbps);
    EXPECT_EQ(select_stream_target_fps(11, false, next, {}), 2U);

    sample.now_steady_ms = 5000;
    EXPECT_FALSE(network.update(sample).budget_cut); // No fresh feedback or RTT.
    sample.demand.target_fps = 2;
    sample.rtt_queue_delay_ms = 2;
    sample.transport.queue_delay_ms = 2;
    EXPECT_FALSE(observe(6000).budget_cut);
}

TEST(StreamAdaptationRegression, R2OriginalPlaybackCannotConfirmCounterfactual24Fps) {
    // R2 release at 23:26:27.961. First clear RTT had a 417 ms queue.
    // Subsequent real trial delivered 12/12 frames over 5999 ms at 2 FPS.
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.source_revision = 3;
    s.rate_revision = 28;
    s.source_active = s.revision_consistent = s.presentation_feedback_available = true;
    s.network_stable = s.displayable_caught_up = true;
    s.transmitted_frames = s.decoded_frames = s.presented_frames = s.reassembled_frames = 1;
    s.window_ms = 1001;
    s.media_queue_ms = 417;
    s.wire_bytes_per_frame = 12300;
    s.matched_feedback_id = 1;
    EXPECT_FALSE(receiver.update(s).target_changed);
    s.media_queue_ms = 274;
    ++s.matched_feedback_id;
    EXPECT_FALSE(receiver.update(s).target_changed); // RTT relief alone.
    s.probed_target_fps = 24; // Counterfactual probe; old logs have no such generation.
    ++s.matched_feedback_id;
    ASSERT_EQ(receiver.update(s).target_fps, 24U);
    s.current_target_fps = 24;
    ++s.rate_revision;
    s.media_queue_ms = 42;
    s.window_ms = 5999;
    s.transmitted_frames = s.decoded_frames = s.presented_frames = s.reassembled_frames = 12;
    for (unsigned i = 0; i < 3; ++i) {
        ++s.matched_feedback_id;
        const auto d = receiver.update(s);
        EXPECT_FALSE(d.trial_confirmed);
        if (i == 2) {
            EXPECT_EQ(d.target_fps, 1U);
            EXPECT_EQ(d.trial_rollback, FrameRateTrialRollback::kSenderUnderfilled);
        }
    }
}

TEST(StreamAdaptationRegression, MatchedRealMediaTrainExercisesRecoveryBeforeDeadline) {
    for (const bool late_ack : {false, true}) {
        SCOPED_TRACE(late_ack);
        MediaCongestionController network;
        MediaTransportEstimator estimator;
        ReceiverDecodeCapacityController receiver;
        MediaCongestionSample s;
        s.encoder_target_bitrate_kbps = s.pacing_floor_kbps = 3196;
        s.demand.target_fps = s.maximum_fps = 30;
        s.source_revision = 3;
        s.rate_revision = s.transport.rate_revision = 28;
        s.media_channel_open = s.rtt_fresh = s.transport.feedback_fresh = true;
        s.mean_frame_wire_bytes = 640; // Active desktop delta smaller than one KiB.
        s.presentation_advanced = s.cadence_probe_allowed = true;
        s.smoothed_rtt_ms = 10;
        s.now_steady_ms = s.rtt_ack_steady_ms = 1000;
        s.rtt_sample_id = s.transport.matched_feedback_id = 1;
        (void)network.update(s);
        s.demand.target_fps = 1;
        s.presentation_advanced = false;
        s.now_steady_ms = s.rtt_ack_steady_ms = 2001;
        ++s.rtt_sample_id;
        const auto armed = network.update(s);
        ASSERT_TRUE(armed.probe);
        EXPECT_LE(armed.recovery_probe.wire_budget_bytes, 65536U);
        EXPECT_FALSE(armed.budget_probed);
        MediaTransportFeedbackBatch batch{1, 28, {}};
        constexpr unsigned packet_size = 220;
        for (unsigned seq = 1; seq <= 4; ++seq) {
            SentMediaTransportPacket p{seq, 1, 2100000ULL + seq * 1000, 28, packet_size};
            p.send_begin_us = p.steady_send_us;
            p.probe_generation = armed.recovery_probe.generation;
            ASSERT_TRUE(estimator.record_sent(p));
            batch.arrivals.push_back({seq, 7750000ULL + seq * 1000});
        }
        const auto ack_ms = late_ack ? 4601ULL : 2150ULL;
        ASSERT_TRUE(estimator.apply_feedback(batch, ack_ms * 1000, 28));
        s.transport = estimator.snapshot(ack_ms * 1000, 10);
        s.demand.probe_end_sequence = 4;
        const auto ack = network.on_feedback(s.transport, s.demand, ack_ms);
        if (late_ack) {
            EXPECT_FALSE(ack.budget_probed);
            EXPECT_EQ(ack.recovery_probe.phase, MediaRecoveryProbePhase::kCancelled);
            continue;
        }
        ASSERT_TRUE(ack.budget_probed);
        ASSERT_GE(ack.budget_target_fps, 12U);
        ASSERT_LE(ack.budget_target_fps, 14U);
        ReceiverDecodeCapacitySample play;
        play.current_target_fps = 1;
        play.maximum_target_fps = 30;
        play.source_revision = 3;
        play.rate_revision = 28;
        play.presentation_feedback_available = play.network_stable = play.revision_consistent = true;
        play.source_active = play.displayable_caught_up = true;
        play.probed_target_fps = ack.budget_target_fps;
        play.wire_bytes_per_frame = ack.wire_bytes_per_frame;
        play.window_ms = 1001;
        play.transmitted_frames = play.reassembled_frames = play.decoded_frames = play.presented_frames = 1;
        ++play.matched_feedback_id;
        const auto trial = receiver.update(play);
        ASSERT_EQ(trial.target_fps, ack.budget_target_fps);
        play.current_target_fps = trial.target_fps;
        ++play.rate_revision;
        play.transmitted_frames = play.reassembled_frames = play.decoded_frames = play.presented_frames = trial.target_fps;
        for (unsigned i = 1; i <= 5; ++i) {
            ++play.matched_feedback_id;
            const auto result = receiver.update(play);
            EXPECT_EQ(result.trial_confirmed, i == 5);
            if (i == 5) {
                EXPECT_GE(result.trial_delivered_frames * 1000 / result.trial_observed_ms, 12U);
                RecordProperty("modeled_confirm_ms", static_cast<int>(ack_ms - 1000 + 6 * play.window_ms));
            }
        }
    }
}

TEST(StreamAdaptationRegression, PartialRecoveryRetriesPlaybackThroughputBeforeTheSamePeak) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = s.rate_revision = 1;
    s.current_target_fps = 1;
    s.maximum_target_fps = s.probed_target_fps = 30;
    s.wire_bytes_per_frame = 12000;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 30U);
    s.current_target_fps = 30;
    ++s.rate_revision;
    ReceiverDecodeCapacityDecision result;
    for (unsigned i = 0; i < 15; ++i) {
        result = tick(30, 17);
        EXPECT_FALSE(result.trial_confirmed);
    }
    ASSERT_EQ(result.trial_rollback, FrameRateTrialRollback::kConfirmationTimeout);
    ASSERT_EQ(result.target_fps, 1U);
    s.current_target_fps = 1;
    ++s.rate_revision;
    for (unsigned i = 0; i < 5; ++i) {
        result = tick(1, 1);
    }
    ASSERT_EQ(result.target_fps, 17U);
    s.current_target_fps = 17;
    ++s.rate_revision;
    for (unsigned i = 0; i < 5; ++i) {
        result = tick(17, 17);
    }
    EXPECT_TRUE(result.trial_confirmed);
}

void verify_measured_recovery(bool residual_queue) {
    MediaCongestionController congestion;
    MediaTransportEstimator estimator;
    ReceiverDecodeCapacityController receiver;
    MediaCongestionSample s;
    s.source_revision = s.rate_revision = 1;
    s.maximum_fps = 30;
    s.demand.target_fps = 1;
    s.mean_frame_wire_bytes = 12000;
    s.media_channel_open = s.rtt_fresh = s.cadence_probe_allowed = s.presentation_advanced = true;
    s.smoothed_rtt_ms = 10;
    s.encoder_target_bitrate_kbps = 3196;
    ReceiverDecodeCapacitySample play;
    play.revision_consistent = play.source_active = play.network_stable = true;
    play.presentation_feedback_available = play.displayable_caught_up = true;
    play.source_revision = 1;
    play.maximum_target_fps = 30;
    play.window_ms = 1000;
    const auto feed_playback = [&](unsigned frames) {
        ++play.matched_feedback_id;
        play.transmitted_frames = play.reassembled_frames = play.decoded_frames = play.presented_frames = frames;
        return receiver.update(play);
    };
    if (residual_queue) {
        // The field session confirmed 7 FPS before the 32 KiB/s cap created
        // a remembered 5 FPS ceiling, then cut the applied rate to 1 FPS.
        play.current_target_fps = 5;
        play.rate_revision = 1;
        play.probed_target_fps = 7;
        play.wire_bytes_per_frame = s.mean_frame_wire_bytes;
        ASSERT_EQ(feed_playback(5).target_fps, 7U);
        play.current_target_fps = 7;
        ++play.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_FALSE(feed_playback(7).trial_confirmed);
        }
        ASSERT_TRUE(feed_playback(7).trial_confirmed);
        play.hard_pressure = true;
        ASSERT_EQ(feed_playback(7).congestion_ceiling_fps, 5U);
        play.hard_pressure = false;
        s.rate_revision = play.rate_revision + 1;
        s.now_steady_ms = s.rtt_ack_steady_ms = 1000;
        s.demand.target_fps = 30;
        (void)congestion.update(s);
        s.demand.target_fps = 1;
    }
    std::uint64_t seq = 0;
    std::uint64_t feedback_id = 0;
    unsigned first12 = 0;
    unsigned confirmed24 = 0;
    unsigned transitions = 0;
    bool applied_since_last_tick = false;
    bool saw_deferred_train = false;
    constexpr std::uint32_t queue_ms[] = {698, 698, 670, 620, 585, 384, 280, 149, 32, 10, 2};
    for (unsigned second = 1; second <= 30; ++second) {
        const auto ms = (second + (residual_queue ? 1 : 0)) * 1000ULL;
        const auto applied = s.demand.target_fps;
        // Independent 3 Mbps path with 12000-byte frames (31.25 FPS capacity).
        const unsigned presented = std::min(applied, 3000000U / (8 * s.mean_frame_wire_bytes));
        if (presented >= 12 && first12 == 0) {
            first12 = second;
        }
        s.now_steady_ms = s.rtt_ack_steady_ms = ms;
        s.rtt_sample_id = second;
        s.rtt_queue_delay_ms = residual_queue && second <= 2 ? 200 : 2;
        s.transport.rate_revision = s.rate_revision;
        s.transport.feedback_sample_id = s.transport.matched_feedback_id = ++feedback_id;
        s.transport.last_feedback_host_us = ms * 1000;
        s.transport.queue_delay_ms = residual_queue && second < std::size(queue_ms)
            ? queue_ms[second] : 1;
        s.transport.feedback_fresh = true;
        s.demand.probe_end_sequence = 0;
        auto path = congestion.update(s);
        if (path.probe && path.recovery_probe.cadence_probe_kbps != 0) {
            MediaTransportFeedbackBatch batch{++feedback_id, s.rate_revision, {}};
            const unsigned packet = s.mean_frame_wire_bytes / 4;
            const auto send_gap = packet * 8000ULL / path.recovery_probe.cadence_probe_kbps;
            const auto arrival_gap = std::max(send_gap, packet * 8000ULL / 3000);
            for (unsigned i = 1; i <= 4; ++i) {
                SentMediaTransportPacket p{++seq, second, ms * 1000 + i * send_gap, s.rate_revision, packet};
                p.send_begin_us = p.steady_send_us;
                p.probe_generation = path.recovery_probe.generation;
                ASSERT_TRUE(estimator.record_sent(p));
                batch.arrivals.push_back({seq, 8000000 + ms * 1000 + i * arrival_gap});
            }
            const auto ack_us = ms * 1000 + 4 * arrival_gap + 10000;
            ASSERT_TRUE(estimator.apply_feedback(batch, ack_us, s.rate_revision));
            s.transport = estimator.snapshot(ack_us, 10);
            s.transport.feedback_sample_id = s.transport.matched_feedback_id = feedback_id;
            s.transport.queue_delay_ms = residual_queue && second < std::size(queue_ms)
                ? queue_ms[second] : 1;
            s.demand.probe_end_sequence = seq;
            const auto completed = congestion.on_feedback(s.transport, s.demand, ack_us / 1000);
            if (residual_queue && path.cap_reason == "draining_cadence_media_probe") {
                ASSERT_EQ(completed.recovery_probe.phase, MediaRecoveryProbePhase::kConfirmed);
                EXPECT_FALSE(completed.budget_probed);
                EXPECT_LE(path.in_flight_limit_bytes, 32768U);
                saw_deferred_train = true;
            }
            // The periodic policy consumer sees this proof on the following tick.
        }
        play.current_target_fps = applied;
        play.rate_revision = s.rate_revision;
        play.revision_consistent = !applied_since_last_tick;
        play.network_stable = path.pressure == MediaNetworkPressure::kStable;
        play.media_queue_ms = s.transport.queue_delay_ms;
        play.rtt_recovery_state = path.rtt_recovery.state;
        play.wire_bytes_per_frame = path.wire_bytes_per_frame;
        play.probed_target_fps = path.budget_probed ? path.budget_target_fps : 0;
        play.clear_probe_generation = path.clear_probe_budget ? path.recovery_probe.generation : 0;
        const auto result = feed_playback(presented);
        const auto target = select_stream_target_fps(applied, false, path, result);
        applied_since_last_tick = target != applied;
        if (applied_since_last_tick) {
            ++transitions;
            ++s.rate_revision;
            s.demand.target_fps = target;
        }
        if (result.trial_confirmed && result.trial_delivered_frames * 1000 >= 24 * result.trial_observed_ms) {
            confirmed24 = second;
            break;
        }
    }
    EXPECT_GT(first12, 0U);
    EXPECT_LE(first12, 10U);
    EXPECT_GT(confirmed24, 0U);
    EXPECT_LE(confirmed24, 30U);
    EXPECT_LE(transitions, 3U);
    EXPECT_EQ(saw_deferred_train, residual_queue);
    testing::Test::RecordProperty("modeled_present_12_s", static_cast<int>(first12));
    testing::Test::RecordProperty("modeled_confirm_24_s", static_cast<int>(confirmed24));
}

TEST(StreamAdaptationRegression, ColdRecoveryUsesMeasuredBudgetsWithinTheDeadlines) {
    verify_measured_recovery(false);
}

TEST(StreamAdaptationRegression, DeepCapRecoveryUsesNewProofAcrossTheFiveFpsCeiling) {
    verify_measured_recovery(true);
}

TEST(StreamAdaptationRegression, NewClearBudgetCanReplaceAnUnconfirmedLowerTrial) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.source_revision = s.rate_revision = 1;
    s.window_ms = 1000;
    s.source_active = s.displayable_caught_up = s.revision_consistent = true;
    s.presentation_feedback_available = s.network_stable = true;
    s.wire_bytes_per_frame = 9300;
    const auto tick = [&](std::uint32_t frames) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.decoded_frames = s.presented_frames = s.reassembled_frames = frames;
        return receiver.update(s);
    };
    s.probed_target_fps = 3;
    ASSERT_EQ(tick(1).target_fps, 3U);
    s.current_target_fps = 3;
    ++s.rate_revision;
    s.probed_target_fps = 13;
    EXPECT_EQ(tick(3).target_fps, 3U); // No clear probe receipt.
    s.clear_probe_generation = 2;
    s.revision_consistent = false;
    EXPECT_EQ(tick(3).target_fps, 3U);
    s.revision_consistent = true;
    const auto promoted = tick(3);
    ASSERT_EQ(promoted.target_fps, 13U);
    EXPECT_FALSE(promoted.trial_confirmed);
    s.current_target_fps = 13;
    ++s.rate_revision;
    s.media_queue_ms = 90;
    const auto rollback = tick(13);
    EXPECT_EQ(rollback.target_fps, 1U);
    EXPECT_EQ(rollback.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
}

TEST(StreamAdaptationRegression, LowRateTransitionWaitsOneSampleAndRetriesBelowTheFailedBudget) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.source_revision = 1;
    s.rate_revision = 8;
    s.window_ms = 1000;
    s.source_active = true;
    s.displayable_caught_up = true;
    s.revision_consistent = true;
    s.presentation_feedback_available = true;
    s.network_stable = true;
    s.wire_bytes_per_frame = 8150;
    s.media_queue_ms = 62;
    s.probed_target_fps = 12;
    s.clear_probe_generation = 1;
    const auto tick = [&](unsigned frames) {
        ++s.matched_feedback_id;
        s.transmitted_frames = frames;
        s.decoded_frames = frames;
        s.presented_frames = frames;
        s.reassembled_frames = frames;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1).target_fps, 12U);
    ++s.rate_revision;
    s.current_target_fps = 12;
    s.revision_consistent = false;
    s.media_queue_ms = 114;
    EXPECT_TRUE(tick(0).trial_active);
    s.revision_consistent = true;
    const auto pressure = tick(9);
    ASSERT_EQ(pressure.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
    ASSERT_EQ(pressure.target_fps, 1U);
    ++s.rate_revision;
    s.current_target_fps = 1;
    s.media_queue_ms = 60;
    s.clear_probe_generation = 2;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_EQ(tick(1).target_fps, 1U);
    }
    ASSERT_EQ(tick(1).target_fps, 9U);
    ++s.rate_revision;
    s.current_target_fps = 9;
    s.clear_probe_generation = 3;
    EXPECT_EQ(tick(9).target_fps, 9U);
    s.clear_probe_generation = 4;
    s.probed_target_fps = 24;
    EXPECT_EQ(tick(9).target_fps, 9U);
    s.media_queue_ms = 1;
    ASSERT_EQ(tick(9).target_fps, 24U);
    ++s.rate_revision;
    s.current_target_fps = 24;
    s.revision_consistent = false;
    s.media_queue_ms = 110;
    s.trial_blocked = true;
    EXPECT_EQ(tick(0).trial_rollback, FrameRateTrialRollback::kTransportPressure);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(StreamAdaptationRegression, RttIsConsumedOnceAndDirectPressureRemainsImmediate) {
    MediaCongestionController controller;
    MediaCongestionSample sample;
    sample.encoder_target_bitrate_kbps = 20000;
    sample.now_steady_ms = 1000;
    sample.rtt_fresh = true;
    sample.rtt_sample_id = 1;
    sample.rtt_queue_delay_ms = 220;
    auto first = controller.update(sample);
    ASSERT_FALSE(first.backoff);
    EXPECT_FALSE(first.cut_bitrate);
    for (int tick = 0; tick < 3; ++tick) {
        sample.now_steady_ms += 500;
        auto duplicate = controller.update(sample);
        EXPECT_FALSE(duplicate.backoff);
        EXPECT_EQ(duplicate.backoff_count, 0U);
    }
    ++sample.rtt_sample_id;
    auto repeated = controller.update(sample);
    EXPECT_TRUE(repeated.backoff);
    EXPECT_TRUE(repeated.cut_bitrate);
    --sample.rtt_sample_id;
    EXPECT_FALSE(controller.update(sample).backoff); // An older sample is not new evidence.
    sample.rtt_fresh = false;
    sample.local_backpressure = true;
    for (int tick = 0; tick < 3; ++tick) {
        ++sample.now_steady_ms;
        EXPECT_TRUE(controller.update(sample).cut_bitrate);
    }
}

class RttRecoveryRegression : public testing::Test {
protected:
    MediaCongestionDecision observe(
        std::uint64_t ack_ms,
        std::uint32_t queue_ms) {
        sample.encoder_target_bitrate_kbps = 3000;
        sample.media_channel_open = true;
        sample.now_steady_ms = ack_ms;
        sample.rtt_ack_steady_ms = ack_ms;
        sample.rtt_queue_delay_ms = queue_ms;
        sample.rtt_fresh = true;
        ++sample.rtt_sample_id;
        return controller.update(sample);
    }

    MediaCongestionController controller;
    MediaCongestionSample sample;
};

TEST_F(RttRecoveryRegression, ConfirmsRisingAndSustainedDelayWithHysteresis) {
    EXPECT_EQ(observe(1000, 25).rtt_recovery.state, RttRecoveryState::kWatching);
    EXPECT_EQ(observe(1900, 42).rtt_recovery.state, RttRecoveryState::kWatching);
    const auto rising = observe(3100, 57).rtt_recovery;
    EXPECT_EQ(rising.state, RttRecoveryState::kPressure);
    ASSERT_TRUE(rising.trend_ms_per_second.has_value());
    EXPECT_NEAR(*rising.trend_ms_per_second, 32.0 / 2.1, 0.01);
    EXPECT_EQ(observe(4000, 11).rtt_recovery.state, RttRecoveryState::kPressure);
    EXPECT_EQ(observe(5000, 9).rtt_recovery.state, RttRecoveryState::kClear);

    controller.reset();
    EXPECT_EQ(observe(7000, 62).rtt_recovery.state, RttRecoveryState::kWatching);
    EXPECT_EQ(observe(8000, 62).rtt_recovery.state, RttRecoveryState::kPressure);
}

TEST_F(RttRecoveryRegression, RejectsReplayedAndOutOfOrderAcksThenExpires) {
    EXPECT_EQ(observe(1000, 9).rtt_recovery.sample_count, 1U);
    EXPECT_EQ(observe(2000, 10).rtt_recovery.state, RttRecoveryState::kClear);
    EXPECT_EQ(observe(3000, 41).rtt_recovery.state, RttRecoveryState::kWatching);

    sample.now_steady_ms = 3500;
    EXPECT_EQ(controller.on_feedback(sample.transport, sample.demand, 3500)
        .rtt_recovery.sample_count, 3U);
    EXPECT_FALSE(controller.update(sample).rtt_recovery.state_changed);
    ++sample.rtt_sample_id;
    sample.rtt_ack_steady_ms = 2999;
    sample.rtt_queue_delay_ms = 2612;
    EXPECT_EQ(controller.update(sample).rtt_recovery.state, RttRecoveryState::kWatching);
    sample.rtt_ack_steady_ms = 3501;
    EXPECT_EQ(controller.update(sample).rtt_recovery.sample_count, 3U);
    sample.rtt_ack_steady_ms = 0;
    EXPECT_EQ(controller.update(sample).rtt_recovery.state, RttRecoveryState::kWatching);

    sample.now_steady_ms = 6001;
    sample.rtt_ack_steady_ms = 3000;
    const auto expired = controller.update(sample).rtt_recovery;
    EXPECT_TRUE(expired.state_changed);
    EXPECT_EQ(expired.state, RttRecoveryState::kUnverified);
    EXPECT_EQ(expired.sample_count, 0U);
    EXPECT_FALSE(expired.trend_ms_per_second.has_value());

    controller.reset();
    sample.rtt_sample_id = 0;
    EXPECT_EQ(observe(7000, 9).rtt_recovery.state, RttRecoveryState::kWatching);
    EXPECT_EQ(observe(8000, 10).rtt_recovery.state, RttRecoveryState::kClear);
}

TEST_F(RttRecoveryRegression, DelayedEvaluationUsesTheGapBetweenActualAcks) {
    EXPECT_EQ(observe(1000, 62).rtt_recovery.state, RttRecoveryState::kWatching);
    ++sample.rtt_sample_id;
    sample.rtt_ack_steady_ms = 3900;
    sample.now_steady_ms = 4100;
    const auto delayed = controller.update(sample).rtt_recovery;
    EXPECT_EQ(delayed.state, RttRecoveryState::kPressure);
    EXPECT_EQ(delayed.sample_count, 2U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, FieldFortyOneMsSampleDefersWithoutRollingBack) {
    // The field trial went 10 -> 11 FPS, then saw +41 ms after two seconds.
    // The surrounding healthy packet and playback samples are modeled.
    for (const bool legacy : {true, false}) {
        SCOPED_TRACE(legacy ? "previous single-sample gate" : "RTT trend gate");
        MediaCongestionController transport;
        ReceiverDecodeCapacityController receiver;
        MediaCongestionSample media;
        media.encoder_target_bitrate_kbps = 3000;
        media.media_channel_open = true;
        media.rtt_fresh = true;
        media.transport.feedback_fresh = true;
        media.transport.queue_delay_ms = 32;
        ReceiverDecodeCapacitySample playback;
        playback.current_target_fps = 10;
        playback.maximum_target_fps = 12;
        playback.window_ms = 1000;
        playback.source_revision = playback.rate_revision = 1;
        playback.revision_consistent = playback.source_active = true;
        playback.presentation_feedback_available = playback.displayable_caught_up = true;
        std::uint64_t trial_start = 0;
        for (std::uint64_t second = 1; second <= 23; ++second) {
            const bool spike = trial_start != 0 && second == trial_start + 2;
            media.now_steady_ms = media.rtt_ack_steady_ms = second * 1000;
            media.rtt_sample_id = media.transport.feedback_sample_id = second;
            media.rtt_queue_delay_ms = spike ? 41 : 9;
            media.demand.target_fps = playback.current_target_fps;
            const auto path = transport.update(media);
            playback.network_stable = !spike && path.pressure == MediaNetworkPressure::kStable;
            playback.trial_blocked = path.cut_bitrate || (legacy && spike);
            playback.rtt_recovery_state = legacy ? RttRecoveryState::kClear : path.rtt_recovery.state;
            playback.matched_feedback_id = second;
            playback.reassembled_frames = playback.decoded_frames =
                playback.presented_frames = playback.current_target_fps;
            playback.transmitted_frames = playback.current_target_fps;
            const auto decision = receiver.update(playback);
            if (spike) {
                EXPECT_EQ(path.rtt_recovery.state, RttRecoveryState::kWatching);
                EXPECT_EQ(decision.target_fps, legacy ? 10U : 11U);
                EXPECT_EQ(decision.trial_rollback, legacy ? FrameRateTrialRollback::kTransportPressure
                                                         : FrameRateTrialRollback::kNone);
            }
            if (decision.target_changed) {
                ++playback.rate_revision;
                playback.current_target_fps = decision.target_fps;
            }
            if (trial_start == 0 && playback.current_target_fps == 11) {
                trial_start = second;
            }
        }
        ASSERT_NE(trial_start, 0U);
        // Reaching the next trial proves the 11 FPS candidate was retained and
        // the spike did not consume a 30-second retry interval.
        EXPECT_EQ(playback.current_target_fps, legacy ? 10U : 12U);
    }
}

TEST_F(RttRecoveryRegression, SevereRttAndTransportPressureAbortWithoutWaiting) {
    for (const auto cause : {FrameRateTrialRollback::kRttPressure, FrameRateTrialRollback::kTransportPressure}) {
        controller.reset();
        ReceiverDecodeCapacityController receiver;
        ReceiverDecodeCapacitySample playback;
        playback.current_target_fps = 10;
        playback.maximum_target_fps = 11;
        playback.window_ms = 1000;
        playback.source_revision = playback.rate_revision = 1;
        playback.revision_consistent = playback.source_active = playback.network_stable = true;
        playback.presentation_feedback_available = playback.displayable_caught_up = true;
        playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = 10;
        playback.transmitted_frames = 10;
        ReceiverDecodeCapacityDecision trial;
        for (std::uint64_t second = 1; second <= 5; ++second) {
            playback.matched_feedback_id = second;
            trial = receiver.update(playback);
        }
        ASSERT_EQ(trial.target_fps, 11U);
        playback.current_target_fps = 11;
        ++playback.rate_revision;
        ++playback.matched_feedback_id;
        if (cause == FrameRateTrialRollback::kRttPressure) {
            playback.rtt_recovery_state = observe(6000, 2612).rtt_recovery.state;
            EXPECT_EQ(playback.rtt_recovery_state, RttRecoveryState::kPressure);
        } else {
            playback.trial_blocked = true;
            playback.rtt_recovery_state = RttRecoveryState::kWatching;
        }
        const auto rollback = receiver.update(playback);
        EXPECT_EQ(rollback.trial_rollback, cause);
        EXPECT_EQ(rollback.target_fps, 10U);
    }
}

TEST_F(RttRecoveryRegression, FieldOneFpsTrialSurvivesMildRttWhileMediaQueueFalls) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacityController legacy_receiver;
    ReceiverDecodeCapacitySample playback;
    playback.current_target_fps = 1;
    playback.maximum_target_fps = 30;
    playback.window_ms = 1000;
    playback.source_revision = playback.rate_revision = 1;
    playback.revision_consistent = playback.source_active = playback.network_stable = true;
    playback.presentation_feedback_available = playback.displayable_caught_up = true;
    playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = 1;
    playback.transmitted_frames = 1;
    playback.media_queue_ms = 164;
    ReceiverDecodeCapacityDecision trial;
    for (std::uint64_t second = 1; second <= 5; ++second) {
        playback.matched_feedback_id = second;
        trial = receiver.update(playback);
        EXPECT_EQ(legacy_receiver.update(playback).target_fps, trial.target_fps);
    }
    ASSERT_EQ(trial.target_fps, 2U);
    playback.current_target_fps = 2;
    ++playback.rate_revision;

    // At 15:38:10 and 15:38:15 the Host observed +4 and +49 ms of RTT.
    // Its media queue estimate fell from 164 to 93 ms with no reported loss.
    (void)observe(10631, 4);
    const auto mild = observe(15645, 49);
    ASSERT_EQ(mild.rtt_recovery.state, RttRecoveryState::kWatching);
    playback.rtt_recovery_state = mild.rtt_recovery.state;
    playback.network_stable = false;
    playback.window_ms = 5014;
    playback.media_queue_ms = 93;
    playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = 10;
    playback.transmitted_frames = 10;
    ++playback.matched_feedback_id;
    const auto observing = receiver.update(playback);
    EXPECT_EQ(observing.target_fps, 2U);
    EXPECT_EQ(observing.trial_rollback, FrameRateTrialRollback::kNone);

    playback.rtt_recovery_state = RttRecoveryState::kClear;
    playback.trial_blocked = true; // The old single-sample RTT veto.
    const auto old_gate = legacy_receiver.update(playback);
    EXPECT_EQ(old_gate.target_fps, 1U);
    EXPECT_EQ(old_gate.trial_rollback, FrameRateTrialRollback::kTransportPressure);
}

TEST(StreamAdaptationRegression, DeferredRttDoesNotExtendTrialDeadline) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample playback;
    playback.current_target_fps = 1;
    playback.maximum_target_fps = 2;
    playback.window_ms = 1000;
    playback.source_revision = playback.rate_revision = 1;
    playback.revision_consistent = playback.source_active = playback.network_stable = true;
    playback.presentation_feedback_available = playback.displayable_caught_up = true;
    playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = 1;
    playback.transmitted_frames = 1;
    ReceiverDecodeCapacityDecision trial;
    for (std::uint64_t second = 1; second <= 5; ++second) {
        playback.matched_feedback_id = second;
        trial = receiver.update(playback);
    }
    ASSERT_EQ(trial.target_fps, 2U);
    playback.current_target_fps = 2;
    ++playback.rate_revision;
    playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = 2;
    playback.transmitted_frames = 2;
    for (unsigned elapsed = 1; elapsed < 15; ++elapsed) {
        ++playback.matched_feedback_id;
        playback.rtt_recovery_state = elapsed < 3 ? RttRecoveryState::kWatching
                                                  : RttRecoveryState::kUnverified;
        const auto deferred = receiver.update(playback);
        EXPECT_EQ(deferred.target_fps, 2U);
        EXPECT_EQ(deferred.trial_rollback, FrameRateTrialRollback::kNone);
    }
    ++playback.matched_feedback_id;
    const auto expired = receiver.update(playback);
    EXPECT_EQ(expired.target_fps, 1U);
    EXPECT_EQ(expired.trial_rollback, FrameRateTrialRollback::kInsufficientEvidence);
}

TEST(StreamAdaptationRegression, BudgetTrialCarriesHealthyDeliveryAcrossMildRttWatch) {
    for (const bool healthy_watch : {true, false}) {
        SCOPED_TRACE(healthy_watch);
        ReceiverDecodeCapacityController receiver;
        ReceiverDecodeCapacitySample playback;
        playback.current_target_fps = 17;
        playback.maximum_target_fps = 30;
        playback.probed_target_fps = 25;
        playback.wire_bytes_per_frame = 2333;
        playback.window_ms = 1000;
        playback.source_revision = playback.rate_revision = 1;
        playback.revision_consistent = playback.source_active = playback.network_stable = true;
        playback.presentation_feedback_available = playback.displayable_caught_up = true;
        const auto tick = [&](unsigned frames) {
            ++playback.matched_feedback_id;
            playback.transmitted_frames = frames;
            playback.reassembled_frames = playback.decoded_frames = playback.presented_frames = frames;
            return receiver.update(playback);
        };
        ASSERT_EQ(tick(17).target_fps, 25U);
        playback.current_target_fps = 25;
        ++playback.rate_revision;
        playback.rtt_recovery_state = RttRecoveryState::kWatching;
        playback.network_stable = healthy_watch;
        for (unsigned second = 0; second < 5; ++second) {
            const auto observing = tick(25);
            EXPECT_TRUE(observing.trial_active);
            EXPECT_FALSE(observing.trial_confirmed);
        }
        playback.rtt_recovery_state = RttRecoveryState::kClear;
        playback.network_stable = true;
        const auto clear = tick(25);
        EXPECT_EQ(clear.trial_confirmed, healthy_watch);
        if (healthy_watch) {
            EXPECT_GE(clear.trial_delivered_frames, 120U);
        }
    }
}

class DeliveryTrial : public testing::Test {
protected:
    void SetUp() override {
        sample.current_target_fps = 17;
        sample.maximum_target_fps = 30;
        sample.probed_target_fps = 25;
        sample.wire_bytes_per_frame = 2333;
        sample.window_ms = 1000;
        sample.source_revision = 1;
        sample.rate_revision = 1;
        sample.revision_consistent = true;
        sample.source_active = true;
        sample.network_stable = true;
        sample.presentation_feedback_available = true;
        sample.displayable_caught_up = true;
        ASSERT_EQ(tick(17, 17).target_fps, 25U);
        sample.current_target_fps = 25;
        ++sample.rate_revision;
        sample.probed_target_fps = 0;
    }

    ReceiverDecodeCapacityDecision tick(unsigned sent, unsigned presented) {
        ++sample.matched_feedback_id;
        sample.transmitted_frames = sent;
        sample.reassembled_frames = sent;
        sample.decoded_frames = sent;
        sample.presented_frames = presented;
        return receiver.update(sample);
    }

    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample sample;
};

TEST_F(DeliveryTrial, FirstMeasuredStepConfirmsBeforeAnotherLimitedTrainCanRaiseIt) {
    for (const auto delay : {18U, 70U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.wire_bytes_per_frame = 8951;
        sample.probed_budget_kbps = delay == 18 ? 812 : 1187;
        sample.probed_target_fps = 9;
        sample.clear_probe_generation = 1;
        sample.media_queue_ms = delay;
        sample.trial_blocked = false;
        const auto first = tick(1, 1);
        ASSERT_EQ(first.target_fps, 6U);
        ASSERT_TRUE(first.trial_active);
        EXPECT_FALSE(first.trial_confirmed);

        sample.current_target_fps = 6;
        ++sample.rate_revision;
        sample.revision_consistent = false;
        sample.transmitted_frames.reset();
        ++sample.matched_feedback_id;
        EXPECT_TRUE(receiver.update(sample).trial_active);
        sample.revision_consistent = true;
        sample.probed_target_fps = 12;
        sample.probed_budget_kbps = 1100;
        sample.media_queue_ms = 12;
        ++sample.clear_probe_generation;
        for (unsigned i = 0; i < 4; ++i) {
            const auto pending = tick(6, 6);
            ASSERT_EQ(pending.target_fps, 6U);
            ASSERT_TRUE(pending.trial_active);
            EXPECT_FALSE(pending.trial_confirmed);
        }
        const auto confirmed = tick(6, 6);
        ASSERT_TRUE(confirmed.trial_confirmed);
        ASSERT_EQ(confirmed.target_fps, 6U);
        EXPECT_EQ(confirmed.trial_observed_ms, 5000U);
        EXPECT_EQ(confirmed.trial_delivered_frames, 30U);

        ++sample.clear_probe_generation;
        ASSERT_EQ(tick(6, 6).target_fps, 12U);
        sample.current_target_fps = 12;
        ++sample.rate_revision;
        sample.trial_blocked = true;
        const auto rollback = tick(12, 10);
        EXPECT_EQ(rollback.trial_rollback, FrameRateTrialRollback::kTransportPressure);
        EXPECT_EQ(rollback.target_fps, 6U);
        MediaCongestionDecision protection;
        protection.budget_cut = true;
        protection.budget_target_fps = 1;
        EXPECT_EQ(select_stream_target_fps(12, false, protection, rollback), 1U);
    }
}

TEST_F(DeliveryTrial, FirstMeasuredStepRequiresDeliveryAndHonorsRealPressure) {
    for (unsigned mode = 0; mode < 4; ++mode) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_budget_kbps = 812;
        sample.probed_target_fps = 9;
        sample.clear_probe_generation = 1;
        sample.media_queue_ms = 18;
        sample.hard_pressure = false;
        sample.trial_blocked = false;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, 6U);
        sample.current_target_fps = 6;
        ++sample.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(6, 6).trial_active);
        }
        sample.hard_pressure = mode == 0;
        sample.trial_blocked = mode == 1;
        if (mode == 2) {
            sample.rtt_recovery_state = RttRecoveryState::kPressure;
            sample.healthy_media_rtt_queue_ms = 207;
        }
        if (mode == 3) {
            sample.media_queue_ms = 190;
        }
        const auto failure = tick(6, 6);
        EXPECT_EQ(failure.target_fps, 1U);
        EXPECT_FALSE(failure.trial_confirmed);
        EXPECT_NE(failure.trial_rollback, FrameRateTrialRollback::kNone);
    }
}

TEST_F(DeliveryTrial, FirstMeasuredStepPreservesClearPathAndSmallBudgets) {
    struct Probe {
        unsigned fps;
        unsigned delay_ms;
        unsigned expected;
    };
    for (const auto [fps, delay_ms, expected] : {
             Probe{2, 23, 2}, Probe{3, 23, 3}, Probe{4, 23, 4}, Probe{5, 23, 4},
             Probe{8, 23, 6}, Probe{11, 23, 8}, Probe{16, 8, 16}}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.media_queue_ms = delay_ms;
        sample.probed_target_fps = fps;
        sample.probed_budget_kbps = 1000;
        sample.clear_probe_generation = 1;
        const auto opened = tick(1, 1);
        EXPECT_EQ(opened.target_fps, expected);
    }
}

TEST_F(DeliveryTrial, FirstMeasuredStepCannotBankAnUnpresentedRate) {
    receiver.reset();
    sample.current_target_fps = 3;
    sample.probed_target_fps = 8;
    sample.probed_budget_kbps = 777;
    sample.clear_probe_generation = 1;
    sample.media_queue_ms = 20;
    ASSERT_EQ(tick(3, 3).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    for (unsigned i = 0; i < 14; ++i) {
        const auto incomplete = tick(6, 3);
        ASSERT_TRUE(incomplete.trial_active);
        ASSERT_FALSE(incomplete.trial_confirmed);
    }
    const auto timeout = tick(6, 3);
    EXPECT_EQ(timeout.target_fps, 3U);
    EXPECT_EQ(timeout.trial_rollback, FrameRateTrialRollback::kConfirmationTimeout);
}

TEST_F(DeliveryTrial, FirstMeasuredStepCanAccelerateOnlyAfterDrainAndSustainedPlayback) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_budget_kbps = 812;
    sample.probed_target_fps = 9;
    sample.clear_probe_generation = 1;
    sample.media_queue_ms = 18;
    ASSERT_EQ(tick(1, 1).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    sample.probed_target_fps = 17;
    sample.probed_budget_kbps = 1700;
    ++sample.clear_probe_generation;
    sample.media_queue_ms = 1;
    EXPECT_EQ(tick(6, 6).target_fps, 6U);
    sample.media_queue_ms = 15;
    EXPECT_EQ(tick(6, 6).target_fps, 6U);
    sample.media_queue_ms = 1;
    const auto accelerated = tick(6, 6);
    ASSERT_EQ(accelerated.target_fps, 17U);
    EXPECT_FALSE(accelerated.trial_confirmed);
    sample.current_target_fps = 17;
    ++sample.rate_revision;
    sample.hard_pressure = true;
    EXPECT_EQ(tick(17, 15).target_fps, 1U);
}

TEST_F(DeliveryTrial, FirstMeasuredStepCanWaitForOneDisplacedSendButCannotCountIt) {
    for (const unsigned shown : {7U, 8U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.wire_bytes_per_frame = 8596;
        sample.probed_budget_kbps = 981;
        sample.probed_target_fps = 11;
        sample.clear_probe_generation = 1;
        sample.media_queue_ms = 24;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, 8U);
        sample.current_target_fps = 8;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.healthy_media_rtt_queue_ms = 62;
        sample.transmitted_frames = 7;
        sample.reassembled_frames = 8;
        sample.decoded_frames = 8;
        sample.presented_frames = shown;
        ++sample.matched_feedback_id;
        const auto step = receiver.update(sample);
        if (shown == 7) {
            EXPECT_EQ(step.trial_rollback, FrameRateTrialRollback::kRttPressure);
            continue;
        }
        ASSERT_TRUE(step.trial_active);
        ASSERT_FALSE(step.trial_confirmed);
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(8, 8).trial_active);
        }
        const auto confirmed = tick(8, 8);
        EXPECT_TRUE(confirmed.trial_confirmed);
        EXPECT_EQ(confirmed.trial_delivered_frames, 40U);
        EXPECT_EQ(confirmed.trial_observed_ms, 5000U);
    }
}

TEST_F(DeliveryTrial, FirstMeasuredStepNeedsQueueToSettleAfterADeliveredWindow) {
    for (const auto next : {51U, 84U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.media_queue_ms = 7;
        sample.probed_target_fps = 6;
        sample.probed_budget_kbps = 681;
        sample.wire_bytes_per_frame = 8951;
        ASSERT_EQ(tick(1, 1).target_fps, 6U);
        sample.current_target_fps = 6;
        ++sample.rate_revision;
        for (const auto delay : {14U, 26U, 41U, 35U, 68U}) {
            sample.media_queue_ms = delay;
            const auto pending = tick(6, delay == 41 ? 5 : 6);
            ASSERT_TRUE(pending.trial_active);
            EXPECT_FALSE(pending.trial_confirmed);
        }
        sample.media_queue_ms = next;
        const auto decision = tick(6, 6);
        if (next == 51) {
            EXPECT_TRUE(decision.trial_confirmed);
            EXPECT_EQ(decision.target_fps, 6U);
        } else {
            EXPECT_EQ(decision.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
            EXPECT_EQ(decision.target_fps, 1U);
        }
    }
}

TEST_F(DeliveryTrial, FirstMeasuredStepNeedsPacingHeadroomEvenWhenOneSampleLooksEmpty) {
    for (const auto budget : {657U, 760U}) {
        receiver.reset();
        sample.current_target_fps = 2;
        sample.probed_target_fps = 9;
        sample.probed_budget_kbps = budget;
        sample.wire_bytes_per_frame = 8408;
        sample.media_queue_ms = 7;
        EXPECT_EQ(tick(2, 2).target_fps, budget == 657 ? 6U : 9U);
    }
}

TEST_F(DeliveryTrial, ConfirmedIntermediateRateCanRetryOneSmallerStepWithSustainedDelivery) {
    receiver.reset();
    sample.current_target_fps = 6;
    sample.probed_target_fps = 9;
    sample.probed_budget_kbps = 842;
    sample.wire_bytes_per_frame = 8429;
    sample.clear_probe_generation = 3;
    ASSERT_EQ(tick(6, 6).target_fps, 9U);
    sample.current_target_fps = 9;
    ++sample.rate_revision;
    sample.media_queue_ms = 154;
    ASSERT_EQ(tick(9, 9).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    sample.media_queue_ms = 23;
    sample.probed_target_fps = 7;
    sample.probed_budget_kbps = 605;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(6, 6).target_fps, 6U);
    }
    sample.media_queue_ms = 52;
    EXPECT_EQ(tick(6, 6).target_fps, 6U);
    sample.media_queue_ms = 23;
    const auto retry = tick(6, 6);
    ASSERT_TRUE(retry.intermediate_retry);
    ASSERT_EQ(retry.target_fps, 7U);
    sample.current_target_fps = 7;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    EXPECT_EQ(tick(7, 6).target_fps, 6U);
    sample.trial_blocked = false;
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 8; ++i) {
        EXPECT_EQ(tick(6, 6).target_fps, 6U);
    }
}

TEST_F(DeliveryTrial, RepeatedLowCeilingRequiresTwoIndependentMeasurementsToAccelerate) {
    struct Case {
        bool drained;
        bool interrupt;
    };
    for (const auto [drained, interrupt] : {Case{false, false}, Case{false, true},
                                           Case{true, false}, Case{true, true}}) {
        const auto retry_kbps = drained ? 1168U : 1130U;
        receiver.reset();
        sample = {};
        sample.source_active = true;
        sample.revision_consistent = true;
        sample.presentation_feedback_available = true;
        sample.network_stable = true;
        sample.displayable_caught_up = true;
        sample.maximum_target_fps = 30;
        sample.window_ms = 1000;
        sample.source_revision = 1;
        sample.rate_revision = 1;
        sample.wire_bytes_per_frame = 8295;
        for (const unsigned fps : {4U, 3U}) {
            sample.current_target_fps = 1;
            sample.probed_target_fps = fps;
            sample.probed_budget_kbps = 504;
            ++sample.clear_probe_generation;
            ASSERT_EQ(tick(1, 1).target_fps, fps);
            sample.current_target_fps = fps;
            ++sample.rate_revision;
            sample.trial_blocked = true;
            const auto failed = tick(fps, fps);
            ASSERT_EQ(failed.target_fps, 1U);
            ASSERT_EQ(failed.congestion_ceiling_fps, fps - 1);
            sample.trial_blocked = false;
            sample.current_target_fps = 1;
            ++sample.rate_revision;
            sample.probed_target_fps = 0;
            sample.probed_budget_kbps = 0;
            for (unsigned remaining = failed.retry_remaining_ms; remaining > 1000; remaining -= 1000) {
                ASSERT_EQ(tick(1, 1).target_fps, 1U);
            }
        }
        sample.media_queue_ms = 48;
        sample.probed_target_fps = drained ? 13 : 12;
        sample.probed_budget_kbps = drained ? 1171 : 1120;
        ++sample.clear_probe_generation;
        ASSERT_EQ(tick(1, 1).target_fps, 2U);
        sample.current_target_fps = 2;
        ++sample.rate_revision;
        sample.probed_target_fps = 16;
        sample.media_queue_ms = drained ? 0 : 6;
        sample.wire_bytes_per_frame = drained ? 8780 : 8295;
        sample.probed_budget_kbps = retry_kbps;
        ASSERT_EQ(tick(2, 2).target_fps, 2U);
        ASSERT_EQ(tick(2, 2).target_fps, 2U);
        ++sample.clear_probe_generation;
        sample.probed_budget_kbps = 1100;
        ASSERT_EQ(tick(2, 2).target_fps, 2U);
        ++sample.clear_probe_generation;
        sample.probed_budget_kbps = retry_kbps;
        const auto accelerated = tick(2, 2);
        ASSERT_EQ(accelerated.target_fps, 16U);
        ASSERT_TRUE(accelerated.trial_active);
        EXPECT_FALSE(accelerated.trial_confirmed);
        sample.current_target_fps = 16;
        ++sample.rate_revision;
        if (interrupt) {
            sample.hard_pressure = true;
            EXPECT_EQ(tick(16, 14).target_fps, 1U);
        } else {
            for (unsigned i = 0; i < 4; ++i) {
                ASSERT_TRUE(tick(16, 16).trial_active);
            }
            const auto confirmed = tick(16, 16);
            EXPECT_TRUE(confirmed.trial_confirmed);
            EXPECT_EQ(confirmed.trial_delivered_frames, 80U);
        }
    }
}

TEST_F(DeliveryTrial, JustConfirmedLowRateUsesRemainingCeilingUntilCapacityChanges) {
    for (const auto measured : {8U, 16U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 4;
        sample.probed_budget_kbps = 624;
        sample.wire_bytes_per_frame = 8713;
        ++sample.clear_probe_generation;
        ASSERT_EQ(tick(1, 1).target_fps, 4U);
        sample.current_target_fps = 4;
        ++sample.rate_revision;
        sample.trial_blocked = true;
        ASSERT_EQ(tick(4, 3).congestion_ceiling_fps, 3U);
        sample.trial_blocked = false;
        sample.current_target_fps = 1;
        ++sample.rate_revision;
        sample.probed_target_fps = 2;
        ++sample.clear_probe_generation;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
        ASSERT_EQ(tick(1, 1).target_fps, 2U);
        sample.current_target_fps = 2;
        ++sample.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(2, 2).trial_active);
        }
        ASSERT_TRUE(tick(2, 2).trial_confirmed);
        ++sample.clear_probe_generation;
        sample.probed_target_fps = measured;
        sample.probed_budget_kbps = measured == 8 ? 616 : 1200;
        const auto next = tick(2, 2);
        ASSERT_TRUE(next.trial_active);
        EXPECT_EQ(next.target_fps, measured == 8 ? 3U : 16U);
    }
}

TEST_F(DeliveryTrial, MissingSendBoundaryCannotEstablishAQueueSlopeOrConfirmDelivery) {
    for (const auto initial : {4U, 1U}) {
        receiver.reset();
        sample.current_target_fps = initial;
        sample.media_queue_ms = initial == 4 ? 27 : 52;
        const auto fps = initial == 4 ? 9U : 8U;
        sample.probed_target_fps = fps;
        ASSERT_EQ(tick(initial, initial).target_fps, fps);
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.media_queue_ms = initial == 4 ? 64 : 99;
        sample.revision_consistent = false;
        sample.transmitted_frames.reset();
        sample.presented_frames = fps - 1;
        ++sample.matched_feedback_id;
        ASSERT_TRUE(receiver.update(sample).trial_active);
        sample.revision_consistent = true;
        sample.media_queue_ms = initial == 4 ? 62 : 117;
        ASSERT_TRUE(tick(fps - 1, fps - 1).trial_active);
        sample.media_queue_ms = 45;
        for (unsigned i = 0; i < 3; ++i) {
            ASSERT_TRUE(tick(fps, fps).trial_active);
        }
        const auto result = tick(fps, fps);
        EXPECT_TRUE(result.trial_confirmed);
        EXPECT_EQ(result.trial_observed_ms, 5000U);
        EXPECT_EQ(result.trial_delivered_frames, 5 * fps - 1);
    }
}

TEST_F(DeliveryTrial, MeasuredLowRateCanSurviveOneConflictingPingButNeedsNewDelivery) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 6;
    sample.media_queue_ms = 34;
    ASSERT_EQ(tick(1, 1).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    ASSERT_TRUE(tick(6, 6).trial_active);
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    sample.network_stable = false;
    sample.media_queue_ms = 45;
    sample.healthy_media_rtt_queue_ms = 135;
    ASSERT_TRUE(tick(6, 6).trial_active);
    sample.healthy_media_rtt_queue_ms = 1;
    ASSERT_TRUE(tick(6, 6).trial_active);
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    sample.network_stable = true;
    sample.healthy_media_rtt_queue_ms.reset();
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_TRUE(tick(6, 6).trial_active);
    }
    const auto result = tick(6, 6);
    EXPECT_TRUE(result.trial_confirmed);
    EXPECT_EQ(result.trial_observed_ms, 5000U);
    EXPECT_EQ(result.trial_delivered_frames, 30U);
}

TEST_F(DeliveryTrial, PlaybackHoldCanMeasureWithoutOpeningATrial) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 16;
    sample.clear_probe_generation = 2;
    sample.trial_blocked = true;
    sample.network_stable = false;
    for (unsigned i = 0; i < 3; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
    sample.trial_blocked = false;
    sample.network_stable = true;
    EXPECT_EQ(tick(1, 1).target_fps, 16U);
}

TEST_F(DeliveryTrial, ClearingPingCanDrainOneElevatedTwoFpsSampleWithoutConfirmingIt) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 2;
    sample.media_queue_ms = 28;
    ASSERT_EQ(tick(1, 1).target_fps, 2U);
    sample.current_target_fps = 2;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kWatching;
    sample.healthy_media_rtt_queue_ms = 136;
    sample.media_queue_ms = 35;
    ASSERT_TRUE(tick(2, 2).trial_active);
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    sample.network_stable = false;
    sample.healthy_media_rtt_queue_ms = 79;
    sample.media_queue_ms = 49;
    ASSERT_TRUE(tick(2, 2).trial_active);
    sample.network_stable = true;
    sample.healthy_media_rtt_queue_ms = 20;
    sample.media_queue_ms = 62;
    const auto clearing = tick(2, 2);
    ASSERT_TRUE(clearing.trial_active);
    ASSERT_FALSE(clearing.trial_confirmed);
    sample.media_queue_ms = 76;
    EXPECT_EQ(tick(2, 2).trial_rollback, FrameRateTrialRollback::kQueueGrowth);
}

TEST_F(DeliveryTrial, DeliveringRttPlateauReducesLoadOnlyWhenQueueIsSmall) {
    for (const auto delay : {9U, 47U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 9;
        sample.network_stable = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.media_queue_ms = 36;
        ASSERT_EQ(tick(1, 1).target_fps, 9U);
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.network_stable = false;
        sample.healthy_media_rtt_queue_ms = 107;
        sample.media_queue_ms = delay;
        ASSERT_TRUE(tick(9, 9).trial_active);
        sample.healthy_media_rtt_queue_ms = 113;
        const auto reduction = tick(9, 9);
        EXPECT_EQ(reduction.target_fps, delay == 9 ? 6U : 1U);
        EXPECT_FALSE(reduction.trial_confirmed);
    }
}

TEST_F(DeliveryTrial, ConflictingPingCannotMaskSustainedPressureOrMissingDelivery) {
    for (const auto delay : {135U, 200U, 251U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 4;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, 4U);
        sample.current_target_fps = 4;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.healthy_media_rtt_queue_ms = delay;
        if (delay == 135) {
            ASSERT_TRUE(tick(4, 4).trial_active);
        }
        EXPECT_EQ(tick(4, 4).trial_rollback, FrameRateTrialRollback::kRttPressure);
    }
    receiver.reset();
    sample.current_target_fps = 1;
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    ASSERT_EQ(tick(1, 1).target_fps, 4U);
    sample.current_target_fps = 4;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    sample.healthy_media_rtt_queue_ms = 135;
    EXPECT_EQ(tick(4, 3).trial_rollback, FrameRateTrialRollback::kRttPressure);
}

TEST_F(DeliveryTrial, FallingPressureReducesADeliveringTrialAndNeedsFiveNewSeconds) {
    for (const auto fps : {9U, 6U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.media_queue_ms = 29;
        sample.probed_target_fps = fps;
        ASSERT_EQ(tick(1, 1).target_fps, fps);
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.media_queue_ms = 14;
        sample.rtt_recovery_state = RttRecoveryState::kWatching;
        sample.healthy_media_rtt_queue_ms = 134;
        ASSERT_TRUE(tick(fps - 1, fps).trial_active);
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.network_stable = false;
        if (fps == 6) {
            sample.healthy_media_rtt_queue_ms = 85;
            ASSERT_EQ(tick(fps, fps).target_fps, fps);
        }
        sample.healthy_media_rtt_queue_ms = fps == 9 ? 123 : 69;
        const auto reduced = tick(fps, fps);
        ASSERT_TRUE(reduced.trial_active);
        ASSERT_TRUE(reduced.target_changed);
        EXPECT_FALSE(reduced.trial_confirmed);
        EXPECT_EQ(reduced.trial_rollback, FrameRateTrialRollback::kNone);
        const auto next = fps * 3 / 4;
        ASSERT_EQ(reduced.target_fps, next);
        sample.current_target_fps = next;
        ++sample.rate_revision;
        sample.probed_target_fps = 0;
        sample.revision_consistent = false;
        sample.network_stable = true;
        sample.healthy_media_rtt_queue_ms = 2;
        ASSERT_TRUE(tick(0, next).trial_active);
        sample.revision_consistent = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(next, next).trial_active);
        }
        const auto confirmed = tick(next, next);
        ASSERT_TRUE(confirmed.trial_confirmed);
        EXPECT_EQ(confirmed.trial_delivered_frames, 5 * next);
        EXPECT_EQ(confirmed.trial_observed_ms, 5000U);
    }
}

TEST_F(DeliveryTrial, ExpiredPressureStepBoundsTheRetryWithoutConfirmingIt) {
    for (const auto budget : {3U, 11U, 16U}) {
        SCOPED_TRACE(budget);
        receiver.reset();
        sample.current_target_fps = 1;
        sample.window_ms = 1000;
        sample.wire_bytes_per_frame = 8518;
        sample.probed_budget_kbps = 804;
        sample.probed_target_fps = 9;
        sample.media_queue_ms = 36;
        sample.clear_probe_generation = 1;
        ASSERT_EQ(tick(1, 1).target_fps, 6U);

        sample.current_target_fps = 6;
        ++sample.rate_revision;
        sample.revision_consistent = false;
        sample.media_queue_ms = 16;
        ASSERT_TRUE(tick(0, 5).trial_active);
        sample.revision_consistent = true;
        sample.window_ms = 998;
        for (unsigned i = 0; i < 5; ++i) {
            ASSERT_TRUE(tick(6, 6).trial_active);
        }
        sample.window_ms = 1000;
        sample.rtt_recovery_state = RttRecoveryState::kWatching;
        sample.healthy_media_rtt_queue_ms = 139;
        ASSERT_TRUE(tick(6, 6).trial_active);
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.network_stable = false;
        sample.healthy_media_rtt_queue_ms = 119;
        ASSERT_EQ(tick(6, 6).target_fps, 6U);
        sample.healthy_media_rtt_queue_ms = 103;
        ASSERT_EQ(tick(6, 6).target_fps, 4U);

        sample.current_target_fps = 4;
        ++sample.rate_revision;
        sample.revision_consistent = false;
        sample.media_queue_ms = 9;
        sample.healthy_media_rtt_queue_ms = 27;
        ASSERT_TRUE(tick(0, 5).trial_active);
        sample.revision_consistent = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.network_stable = true;
        sample.healthy_media_rtt_queue_ms = 1;
        sample.window_ms = 996;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(4, 4).trial_active);
        }
        sample.window_ms = 1027;
        const auto expired = tick(4, 5);
        ASSERT_EQ(expired.trial_rollback, FrameRateTrialRollback::kInsufficientEvidence);
        EXPECT_EQ(expired.trial_observed_ms, 3984U);
        EXPECT_EQ(expired.trial_delivered_frames, 16U);
        EXPECT_EQ(expired.target_fps, 1U);
        EXPECT_FALSE(expired.trial_confirmed);
        EXPECT_EQ(expired.retry_remaining_ms, 5000U);
        EXPECT_EQ(expired.congestion_ceiling_fps, 4U);

        sample.current_target_fps = 1;
        ++sample.rate_revision;
        sample.media_queue_ms = 8;
        sample.window_ms = 1000;
        sample.probed_target_fps = budget;
        sample.probed_budget_kbps = budget * 90;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
        ++sample.clear_probe_generation;
        const auto retry = tick(1, 1);
        const auto expected = budget == 11 ? 4U : budget;
        ASSERT_EQ(retry.target_fps, expected);
        ASSERT_TRUE(retry.trial_active);
        sample.current_target_fps = expected;
        ++sample.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(expected, expected).trial_active);
        }
        EXPECT_TRUE(tick(expected, expected).trial_confirmed);
    }
}

TEST_F(DeliveryTrial, PressureStepCannotHideLossRisingDelayOrASecondBadStep) {
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        SCOPED_TRACE(scenario);
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 9;
        sample.native_send_queue_empty = true;
        sample.trial_blocked = false;
        sample.network_stable = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, 9U);
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kWatching;
        sample.healthy_media_rtt_queue_ms = 134;
        ASSERT_TRUE(tick(9, 9).trial_active);
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.network_stable = false;
        sample.healthy_media_rtt_queue_ms = scenario == 0 ? 145 : 123;
        sample.trial_blocked = scenario == 1;
        sample.native_send_queue_empty = scenario != 2;
        if (scenario == 3) {
            sample.healthy_media_rtt_queue_ms.reset();
        }
        auto result = tick(9, scenario == 4 ? 8 : 9);
        if (scenario == 5) {
            ASSERT_EQ(result.target_fps, 6U);
            sample.current_target_fps = 6;
            ++sample.rate_revision;
            sample.healthy_media_rtt_queue_ms = 120;
            result = tick(6, 6);
        }
        EXPECT_EQ(result.target_fps, 1U);
        EXPECT_FALSE(result.trial_active);
        EXPECT_FALSE(result.trial_confirmed);
    }
}

TEST_F(DeliveryTrial, PressureStepWaitsOnlyOneTransitionForTheNewRate) {
    for (const unsigned delay : {74U, 91U, 92U, 201U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 9;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.network_stable = true;
        sample.reused_rtt_ack = false;
        sample.revision_consistent = true;
        ASSERT_EQ(tick(1, 1).target_fps, 9U);
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        sample.media_queue_ms = 10;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.network_stable = false;
        sample.healthy_media_rtt_queue_ms = 103;
        ASSERT_EQ(tick(9, 9).target_fps, 9U);
        sample.healthy_media_rtt_queue_ms = 91;
        ASSERT_EQ(tick(9, 9).target_fps, 6U);
        sample.current_target_fps = 6;
        ++sample.rate_revision;
        sample.media_queue_ms = 11;
        sample.revision_consistent = false;
        sample.healthy_media_rtt_queue_ms = delay;
        sample.reused_rtt_ack = delay == 91;
        if (delay <= 91) {
            ASSERT_TRUE(tick(0, 7).trial_active);
        }
        EXPECT_EQ(tick(0, 7).trial_rollback, FrameRateTrialRollback::kRttPressure);
    }
}

TEST_F(DeliveryTrial, PressureStepWaitsForOneBoundedIntervalWhenPingDrainsFasterThanMediaRises) {
    struct Transition {
        unsigned fps;
        unsigned ping_before;
        unsigned ping_at_reduction;
        unsigned queue_at_reduction;
        unsigned next_ping;
        unsigned next_queue;
        bool wait;
    };
    const Transition samples[] = {
        {6, 80, 78, 27, 11, 37, true},
        {5, 192, 124, 26, 88, 35, true},
        {5, 192, 124, 26, 95, 35, false},
        {6, 80, 78, 10, 11, 47, false},
        {6, 80, 78, 27, 80, 30, false},
    };
    for (const auto& s : samples) {
        SCOPED_TRACE(s.next_ping);
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = s.fps;
        sample.media_queue_ms = s.queue_at_reduction;
        sample.revision_consistent = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, s.fps);
        sample.current_target_fps = s.fps;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.healthy_media_rtt_queue_ms = s.ping_before;
        ASSERT_TRUE(tick(s.fps, s.fps).trial_active);
        sample.healthy_media_rtt_queue_ms = s.ping_at_reduction;
        const auto lower = s.fps * 3 / 4;
        ASSERT_EQ(tick(s.fps, s.fps).target_fps, lower);
        sample.current_target_fps = lower;
        ++sample.rate_revision;
        sample.revision_consistent = false;
        sample.healthy_media_rtt_queue_ms = s.next_ping;
        sample.media_queue_ms = s.next_queue;
        const auto mixed = tick(0, lower);
        EXPECT_FALSE(mixed.trial_confirmed);
        if (!s.wait) {
            EXPECT_EQ(mixed.target_fps, 1U);
            continue;
        }
        ASSERT_TRUE(mixed.trial_active);
        sample.revision_consistent = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.media_queue_ms = 18;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(lower, lower).trial_active);
        }
        const auto confirmed = tick(lower, lower);
        EXPECT_TRUE(confirmed.trial_confirmed);
        EXPECT_EQ(confirmed.trial_delivered_frames, lower * 5);
    }
}

TEST_F(DeliveryTrial, PressureStepKeepsAUsableLowerTrialOnlyWithinAQuarterPeriod) {
    for (const auto queue : {33U, 38U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 7;
        sample.media_queue_ms = 35;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        ASSERT_EQ(tick(1, 1).target_fps, 7U);
        sample.current_target_fps = 7;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        sample.healthy_media_rtt_queue_ms = 83;
        ASSERT_TRUE(tick(7, 7).trial_active);
        sample.healthy_media_rtt_queue_ms = 86;
        sample.media_queue_ms = queue;
        const auto result = tick(7, 7);
        EXPECT_EQ(result.target_fps, queue == 33 ? 5U : 1U);
        EXPECT_FALSE(result.trial_confirmed);
    }
}

TEST_F(DeliveryTrial, PressureStepNeverCountsAReusedAckAsDeliveryEvidence) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 9;
    ASSERT_EQ(tick(1, 1).target_fps, 9U);
    sample.current_target_fps = 9;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    sample.healthy_media_rtt_queue_ms = 103;
    sample.reused_rtt_ack = true;
    ASSERT_EQ(tick(9, 9).trial_rollback, FrameRateTrialRollback::kRttPressure);
}

TEST_F(DeliveryTrial, AdjacentRetryAtEightNeedsTwoClearTrainsAndHigherWireBudget) {
    receiver.reset();
    sample.current_target_fps = 8;
    sample.probed_target_fps = 11;
    sample.clear_probe_generation = 1;
    sample.probed_budget_kbps = 934;
    ASSERT_EQ(tick(8, 8).target_fps, 11U);
    sample.current_target_fps = 11;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    ASSERT_EQ(tick(11, 11).target_fps, 8U);
    sample.current_target_fps = 8;
    ++sample.rate_revision;
    sample.trial_blocked = false;
    ++sample.clear_probe_generation;
    sample.probed_budget_kbps = 904;
    ASSERT_EQ(tick(8, 8).target_fps, 8U);
    ASSERT_EQ(tick(8, 8).target_fps, 9U);
    sample.current_target_fps = 9;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    ASSERT_EQ(tick(9, 9).target_fps, 8U);
    sample.current_target_fps = 8;
    ++sample.rate_revision;
    sample.trial_blocked = false;
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 16;
    sample.probed_budget_kbps = 999;
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(tick(8, 8).target_fps, 8U);
    }
    ++sample.clear_probe_generation;
    sample.probed_budget_kbps = 980;
    const auto retry = tick(8, 8);
    EXPECT_TRUE(retry.intermediate_retry);
    EXPECT_EQ(retry.target_fps, 9U);
    EXPECT_FALSE(retry.trial_confirmed);
}

TEST_F(DeliveryTrial, NewInteractiveProbeNeedsFreshDeliveryAndHeadroomBeforeReplacingTenFps) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 10;
    sample.clear_probe_generation = 4;
    ASSERT_EQ(tick(1, 1).target_fps, 10U);
    sample.current_target_fps = 10;
    ++sample.rate_revision;
    sample.probed_target_fps = 17;
    EXPECT_EQ(tick(10, 10).target_fps, 10U);
    EXPECT_EQ(tick(10, 10).target_fps, 10U);
    ++sample.clear_probe_generation;
    sample.media_queue_ms = 19;
    EXPECT_EQ(tick(10, 10).target_fps, 10U);
    sample.media_queue_ms = 1;
    const auto faster = tick(10, 10);
    ASSERT_EQ(faster.target_fps, 17U);
    ASSERT_TRUE(faster.trial_active);
    sample.current_target_fps = 17;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    EXPECT_EQ(tick(17, 17).target_fps, 1U);
}

TEST_F(DeliveryTrial, BoundedFirstWatchAtTwoFpsCannotStartTheConfirmationClock) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 2;
    sample.media_queue_ms = 16;
    ASSERT_EQ(tick(1, 1).target_fps, 2U);
    ++sample.rate_revision;
    sample.current_target_fps = 2;
    sample.revision_consistent = false;
    sample.media_queue_ms = 50;
    sample.healthy_media_rtt_queue_ms = 152;
    sample.rtt_recovery_state = RttRecoveryState::kWatching;
    ASSERT_TRUE(tick(0, 2).trial_active);
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    sample.revision_consistent = true;
    sample.media_queue_ms = 18;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_TRUE(tick(2, 2).trial_active);
    }
    const auto confirmed = tick(2, 2);
    EXPECT_TRUE(confirmed.trial_confirmed);
    EXPECT_EQ(confirmed.trial_delivered_frames, 10U);
}

TEST_F(DeliveryTrial, BoundedWatchRejectsMissingFeedbackExcessDelayOrASecondTransition) {
    for (unsigned scenario = 0; scenario < 5; ++scenario) {
        SCOPED_TRACE(scenario);
        receiver.reset();
        sample.current_target_fps = 1;
        sample.revision_consistent = true;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.probed_target_fps = 5;
        sample.media_queue_ms = 16;
        ASSERT_EQ(tick(1, 1).target_fps, 5U);
        ++sample.rate_revision;
        sample.current_target_fps = 5;
        sample.revision_consistent = false;
        sample.rtt_recovery_state = RttRecoveryState::kWatching;
        sample.media_queue_ms = scenario == 0 ? 63 : 58;
        sample.healthy_media_rtt_queue_ms = scenario == 1 ? 200 : 136;
        if (scenario == 2) {
            sample.healthy_media_rtt_queue_ms.reset();
        }
        if (scenario == 3) {
            ASSERT_TRUE(tick(0, 4).trial_active);
        }
        const auto failed = tick(0, scenario == 4 ? 0 : 4);
        EXPECT_EQ(failed.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
        EXPECT_EQ(failed.target_fps, 1U);
    }
}

TEST_F(DeliveryTrial, RecoveredPathCanExerciseLessThanTheFailedStepDuringMidRateCooldown) {
    receiver.reset();
    sample.current_target_fps = 4;
    sample.probed_target_fps = 9;
    sample.clear_probe_generation = 7;
    ASSERT_EQ(tick(4, 4).target_fps, 9U);
    for (const auto budget : {15U, 16U}) {
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        sample.trial_blocked = true;
        ASSERT_EQ(tick(9, 7).target_fps, 4U);
        sample.trial_blocked = false;
        sample.current_target_fps = 4;
        ++sample.rate_revision;
        sample.probed_target_fps = budget;
        sample.media_queue_ms = 4;
        const unsigned seconds = budget == 15 ? 2 : 5;
        for (unsigned i = 1; i < seconds; ++i) {
            ASSERT_EQ(tick(4, 4).target_fps, 4U);
        }
        ASSERT_EQ(tick(4, 4).target_fps, 4U);
        ++sample.clear_probe_generation;
        const auto retry = tick(4, 4);
        ASSERT_TRUE(retry.intermediate_retry);
        ASSERT_EQ(retry.target_fps, budget == 15 ? 9U : 8U);
        EXPECT_FALSE(retry.trial_confirmed);
    }
}

TEST_F(DeliveryTrial, AShortProbeCannotReplaceTheOnlyRecoveryStepAfterPressure) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 3;
    sample.clear_probe_generation = 1;
    ASSERT_EQ(tick(1, 1).target_fps, 3U);
    sample.current_target_fps = 3;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    ASSERT_EQ(tick(3, 2).target_fps, 1U);
    sample.current_target_fps = 1;
    ++sample.rate_revision;
    sample.trial_blocked = false;
    sample.probed_target_fps = 2;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    ASSERT_EQ(tick(1, 1).target_fps, 2U);
    sample.current_target_fps = 2;
    ++sample.rate_revision;
    sample.probed_target_fps = 12;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_EQ(tick(2, 2).target_fps, 2U);
    }
    ASSERT_TRUE(tick(2, 2).trial_confirmed);
    ++sample.clear_probe_generation;
    ASSERT_EQ(tick(2, 2).target_fps, 12U);
    sample.current_target_fps = 12;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    EXPECT_EQ(tick(12, 8).target_fps, 2U);
}

TEST_F(DeliveryTrial, NewCapacityCanTestOneIntermediateRateDuringLongBackoff) {
    receiver.reset();
    sample.current_target_fps = 5;
    sample.probed_target_fps = 6;
    sample.clear_probe_generation = 7;
    ASSERT_EQ(tick(5, 5).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    EXPECT_EQ(tick(6, 6).target_fps, 5U);
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    sample.current_target_fps = 5;
    ++sample.rate_revision;
    sample.probed_target_fps = 18;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(5, 5).target_fps, 5U);
    }
    sample.clear_probe_generation = 8;
    sample.native_send_queue_empty = false;
    EXPECT_EQ(tick(5, 5).target_fps, 5U);
    sample.native_send_queue_empty = true;
    EXPECT_EQ(tick(5, 5).target_fps, 5U);
    const auto retry = tick(5, 5);
    EXPECT_TRUE(retry.intermediate_retry);
    ASSERT_TRUE(retry.trial_active);
    ASSERT_GT(retry.target_fps, 5U);
    EXPECT_LT(retry.target_fps, 9U);
    EXPECT_FALSE(retry.trial_confirmed);
    sample.current_target_fps = retry.target_fps;
    ++sample.rate_revision;
    sample.trial_blocked = true;
    EXPECT_EQ(tick(0, 0).target_fps, 5U);
    sample.current_target_fps = 5;
    ++sample.rate_revision;
    sample.trial_blocked = false;
    sample.clear_probe_generation = 9;
    sample.probed_target_fps = 12;
    for (unsigned i = 0; i < 10; ++i) {
        EXPECT_EQ(tick(5, 5).target_fps, 5U);
    }
    // A separate, much larger train on a drained path supports a new
    // candidate even after the one smaller retry has failed.
    sample.probed_target_fps = 17;
    ++sample.clear_probe_generation;
    EXPECT_EQ(tick(5, 5).target_fps, 5U);
    sample.probed_target_fps = 24;
    sample.media_queue_ms = 35;
    ++sample.clear_probe_generation;
    EXPECT_EQ(tick(5, 5).target_fps, 5U);
    sample.media_queue_ms = 0;
    const auto reopened = tick(5, 5);
    EXPECT_GT(reopened.target_fps, 6U);
    EXPECT_LE(reopened.target_fps, 24U / 2);
    EXPECT_FALSE(reopened.trial_confirmed);
}

TEST_F(DeliveryTrial, LowRatePressureRetestsBelowTheFailedStepUntilClearRecovery) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 7;
    sample.clear_probe_generation = 1;
    ASSERT_EQ(tick(1, 1).target_fps, 7U);
    sample.current_target_fps = 7;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    ASSERT_EQ(tick(7, 7).target_fps, 1U);
    sample.current_target_fps = 1;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 11;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
    EXPECT_EQ(tick(1, 1).target_fps, 5U);
    sample.current_target_fps = 5;
    ++sample.rate_revision;
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 17;
    EXPECT_EQ(tick(5, 5).target_fps, 17U);
}

TEST_F(DeliveryTrial, WatchAtDeadlineKeepsRealFractionalGainForRetryOnly) {
    receiver.reset();
    sample.current_target_fps = 5;
    sample.probed_target_fps = 6;
    sample.clear_probe_generation = 1;
    ASSERT_EQ(tick(5, 5).target_fps, 6U);
    sample.current_target_fps = 6;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kWatching;
    sample.window_ms = 1002;
    for (unsigned i = 0; i < 14; ++i) {
        ASSERT_TRUE(tick(6, 6).trial_active);
    }
    const auto expired = tick(6, 6);
    EXPECT_FALSE(expired.trial_confirmed);
    EXPECT_EQ(expired.target_fps, 5U);
    EXPECT_EQ(expired.retry_remaining_ms, 5000U);
    sample.current_target_fps = 5;
    ++sample.rate_revision;
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(tick(5, 5).target_fps, 5U);
    }
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    ++sample.clear_probe_generation;
    EXPECT_EQ(tick(5, 5).target_fps, 6U);
}

TEST_F(DeliveryTrial, FreshLowRateDeliveryCanReplaceTheInitialLossGap) {
    receiver.reset();
    sample.current_target_fps = 1;
    for (unsigned i = 0; i < 3; ++i) {
        ASSERT_EQ(tick(1, 0).target_fps, 1U);
    }
    sample.probed_target_fps = 14;
    sample.clear_probe_generation = 1;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    sample.trial_blocked = true;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    sample.trial_blocked = false;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    const auto retry = tick(1, 1);
    EXPECT_EQ(retry.target_fps, 14U);
    EXPECT_TRUE(retry.trial_active);
    EXPECT_FALSE(retry.trial_confirmed);
}

TEST_F(DeliveryTrial, MidRateRevisionSkipsOnlyOneBoundedTransitionAndNeedsFiveRealSeconds) {
    receiver.reset();
    sample.current_target_fps = 7;
    sample.media_queue_ms = 7;
    sample.probed_target_fps = 9;
    sample.clear_probe_generation = 1;
    ASSERT_EQ(tick(7, 7).target_fps, 9U);
    sample.current_target_fps = 9;
    ++sample.rate_revision;
    sample.revision_consistent = false;
    sample.media_queue_ms = 51;
    ASSERT_TRUE(tick(0, 8).trial_active);
    sample.revision_consistent = true;
    sample.media_queue_ms = 44;
    for (unsigned i = 0; i < 4; ++i) {
        ASSERT_TRUE(tick(9, 9).trial_active);
    }
    const auto confirmed = tick(9, 9);
    EXPECT_TRUE(confirmed.trial_confirmed);
    EXPECT_EQ(confirmed.trial_delivered_frames, 45U);
}

TEST_F(DeliveryTrial, EmptyPathCannotAbsorbANewFullFrameOfQueue) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 8;
    ASSERT_EQ(tick(1, 1).target_fps, 8U);
    sample.current_target_fps = 8;
    ++sample.rate_revision;
    sample.media_queue_ms = 124;
    EXPECT_EQ(tick(8, 8).trial_rollback, FrameRateTrialRollback::kQueueGrowth);
}

TEST_F(DeliveryTrial, KeepNearlyDeliveredIntermediateRateThroughAModestUpdatedBudget) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 10;
    sample.media_queue_ms = 23;
    sample.clear_probe_generation = 1;
    ASSERT_EQ(tick(1, 1).target_fps, 10U);
    sample.current_target_fps = 10;
    ++sample.rate_revision;
    sample.media_queue_ms = 74;
    ASSERT_TRUE(tick(10, 10).trial_active);
    sample.media_queue_ms = 29;
    for (unsigned i = 0; i < 2; ++i) {
        ASSERT_TRUE(tick(10, 10).trial_active);
    }
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 13;
    EXPECT_EQ(tick(10, 10).target_fps, 10U);
    EXPECT_TRUE(tick(10, 10).trial_confirmed);
    ++sample.clear_probe_generation;
    ASSERT_EQ(tick(10, 10).target_fps, 13U);
    sample.current_target_fps = 13;
    ++sample.rate_revision;
    sample.media_queue_ms = 145;
    const auto rollback = tick(13, 11);
    EXPECT_EQ(rollback.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
    EXPECT_EQ(rollback.target_fps, 10U);
}

TEST_F(DeliveryTrial, RepeatedLowRateFallbackNeedsANewProbeAndASmallerStep) {
    receiver.reset();
    sample.current_target_fps = 1;
    for (const unsigned fps : {10U, 7U}) {
        ++sample.clear_probe_generation;
        sample.probed_target_fps = fps;
        ASSERT_EQ(tick(1, 1).target_fps, fps);
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        const auto rollback = tick(fps, fps);
        EXPECT_EQ(rollback.target_fps, 1U);
        EXPECT_EQ(rollback.retry_remaining_ms, fps == 10 ? 5000U : 10000U);
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.current_target_fps = 1;
        ++sample.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            EXPECT_EQ(tick(1, 1).target_fps, 1U);
        }
    }
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 14;
    const auto retry = tick(1, 1);
    ASSERT_TRUE(retry.intermediate_retry);
    EXPECT_GT(retry.target_fps, 1U);
    EXPECT_LT(retry.target_fps, 7U);
    EXPECT_FALSE(retry.trial_confirmed);
    sample.current_target_fps = retry.target_fps;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kPressure;
    const auto failed = tick(retry.target_fps, retry.target_fps);
    ASSERT_EQ(failed.target_fps, 1U);
    ASSERT_EQ(failed.retry_remaining_ms, 20000U);
    sample.current_target_fps = 1;
    ++sample.rate_revision;
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
    sample.probed_target_fps = 16;
    ++sample.clear_probe_generation;
    sample.native_send_queue_empty = false;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    sample.native_send_queue_empty = true;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
    ++sample.clear_probe_generation;
    const auto recovered = tick(1, 1);
    ASSERT_TRUE(recovered.intermediate_retry);
    EXPECT_GT(recovered.target_fps, 1U);
    EXPECT_LT(recovered.target_fps, retry.target_fps);
    EXPECT_FALSE(recovered.trial_confirmed);
}

TEST_F(DeliveryTrial, TwoFreshTrainsCanFundASmallerStepAfterAHighPeakFailed) {
    receiver.reset();
    sample.current_target_fps = 1;
    for (unsigned fps : {10U, 7U, 6U}) {
        ++sample.clear_probe_generation;
        sample.probed_target_fps = fps == 6 ? 16 : fps;
        const auto opening = tick(1, 1);
        ASSERT_EQ(opening.target_fps, fps);
        ASSERT_EQ(opening.intermediate_retry, fps == 6);
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.rtt_recovery_state = RttRecoveryState::kPressure;
        ASSERT_EQ(tick(fps, fps).target_fps, 1U);
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        sample.current_target_fps = 1;
        ++sample.rate_revision;
        sample.probed_target_fps = 0;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
    }
    // Reusing one train must never create a second vote. Backpressure
    // invalidates both the vote and the contiguous playback interval.
    sample.probed_target_fps = 7;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 3; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    sample.native_send_queue_empty = false;
    ASSERT_EQ(tick(1, 1).target_fps, 1U);
    sample.native_send_queue_empty = true;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 5; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 9;
    const auto lower = tick(1, 1);
    ASSERT_TRUE(lower.intermediate_retry);
    ASSERT_EQ(lower.target_fps, 3U);
    sample.current_target_fps = 3;
    ++sample.rate_revision;
    sample.probed_target_fps = 17;
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(3, 3).target_fps, 3U);
    }
    ASSERT_TRUE(tick(3, 3).trial_confirmed);
    ++sample.clear_probe_generation;
    EXPECT_EQ(tick(3, 3).target_fps, 17U);
}

TEST_F(DeliveryTrial, AdjacentRetryAfterAnEarlyFailureNeedsTwoTrainsAndMoreWireBudget) {
    receiver.reset();
    sample.current_target_fps = 1;
    for (const auto fps : {9U, 6U, 2U}) {
        ++sample.clear_probe_generation;
        sample.probed_target_fps = fps == 2 ? 7 : fps;
        sample.probed_budget_kbps = 675;
        const auto opened = tick(1, 1);
        ASSERT_EQ(opened.target_fps, fps);
        ASSERT_EQ(opened.intermediate_retry, fps == 2);
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.trial_blocked = true;
        const auto failed = tick(fps, fps);
        ASSERT_EQ(failed.target_fps, 1U);
        sample.current_target_fps = 1;
        ++sample.rate_revision;
        sample.trial_blocked = false;
        if (fps == 2) {
            ASSERT_EQ(failed.retry_remaining_ms, 20000U);
            break;
        }
        sample.probed_target_fps = 0;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
    }
    ++sample.clear_probe_generation;
    sample.probed_budget_kbps = 740;
    sample.probed_target_fps = 8;
    for (unsigned i = 0; i < 6; ++i) {
        ASSERT_EQ(tick(1, 1).target_fps, 1U);
    }
    ++sample.clear_probe_generation;
    sample.probed_budget_kbps = 675;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    ++sample.clear_probe_generation;
    sample.probed_budget_kbps = 740;
    const auto retry = tick(1, 1);
    EXPECT_TRUE(retry.intermediate_retry);
    EXPECT_EQ(retry.target_fps, 2U);
    EXPECT_FALSE(retry.trial_confirmed);
}

TEST_F(DeliveryTrial, NewCapacityRangeCanReopenAnAdjacentLowRateFailureOnce) {
    receiver.reset();
    sample.current_target_fps = 1;
    // The deep-cap run failed at 5, 3 and finally 2 FPS. There is no
    // integer intermediate step from 1 to 2 during the 20-second backoff.
    const auto fail = [&](unsigned fps, unsigned cooldown) {
        sample.current_target_fps = fps;
        ++sample.rate_revision;
        sample.media_queue_ms = 188;
        sample.trial_blocked = true;
        const auto rollback = tick(fps, fps);
        EXPECT_EQ(rollback.target_fps, 1U);
        EXPECT_EQ(rollback.retry_remaining_ms, cooldown);
        sample.trial_blocked = false;
        sample.media_queue_ms = 0;
        sample.current_target_fps = 1;
        ++sample.rate_revision;
    };
    unsigned cooldown = 5000;
    for (const unsigned fps : {5U, 3U, 2U}) {
        ++sample.clear_probe_generation;
        sample.probed_target_fps = fps;
        ASSERT_EQ(tick(1, 1).target_fps, fps);
        fail(fps, cooldown);
        if (fps == 2) {
            break;
        }
        for (unsigned ms = 1000; ms < cooldown; ms += 1000) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
        cooldown *= 2;
    }
    sample.probed_target_fps = 18;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 15;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    ++sample.clear_probe_generation;
    sample.probed_target_fps = 18;
    sample.native_send_queue_empty = false;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    sample.native_send_queue_empty = true;
    sample.media_queue_ms = 17;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
    sample.media_queue_ms = 10;
    const auto retry = tick(1, 1);
    ASSERT_TRUE(retry.intermediate_retry);
    EXPECT_TRUE(retry.trial_active);
    EXPECT_FALSE(retry.trial_confirmed);
    EXPECT_EQ(retry.target_fps, 13U);
    fail(retry.target_fps, 30000U);
    ++sample.clear_probe_generation;
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
}

TEST_F(DeliveryTrial, LiftingALocalCeilingIsNotANewCapacityMeasurement) {
    receiver.reset();
    sample.maximum_target_fps = 2;
    sample.probed_target_fps = 18;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        sample.current_target_fps = 1;
        ++sample.clear_probe_generation;
        ASSERT_EQ(tick(1, 1).target_fps, 2U);
        sample.current_target_fps = 2;
        ++sample.rate_revision;
        sample.trial_blocked = true;
        ASSERT_EQ(tick(2, 2).target_fps, 1U);
        sample.trial_blocked = false;
        sample.current_target_fps = 1;
        ++sample.rate_revision;
        for (unsigned second = 0; second < 4; ++second) {
            ASSERT_EQ(tick(1, 1).target_fps, 1U);
        }
    }
    sample.maximum_target_fps = 30;
    ++sample.clear_probe_generation;
    EXPECT_EQ(tick(1, 1).target_fps, 1U);
}

TEST_F(DeliveryTrial, ControlProtectionDoesNotInheritHighTrialCooldown) {
    sample.trial_blocked = true;
    EXPECT_EQ(tick(0, 0).trial_rollback, FrameRateTrialRollback::kTransportPressure);
    sample.trial_blocked = false;
    sample.current_target_fps = 1;
    ++sample.rate_revision;
    sample.probed_target_fps = 9;
    sample.clear_probe_generation = 1;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(tick(1, 1).target_fps, 1U);
    }
    EXPECT_EQ(tick(1, 1).target_fps, 9U);
}

TEST_F(DeliveryTrial, DeliveredNineFpsCanSettleAboveTheCapturePeriodButCannotKeepGrowing) {
    for (const bool grows : {false, true}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 9;
        sample.media_queue_ms = 87;
        ASSERT_EQ(tick(1, 1).target_fps, 9U);
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        sample.media_queue_ms = 141;
        ASSERT_TRUE(tick(9, 9).trial_active);
        if (grows) {
            sample.media_queue_ms = 143;
            EXPECT_EQ(tick(9, 9).trial_rollback, FrameRateTrialRollback::kQueueGrowth);
        } else {
            sample.media_queue_ms = 128;
            for (unsigned i = 0; i < 3; ++i) {
                ASSERT_TRUE(tick(9, 9).trial_active);
            }
            const auto confirmed = tick(9, 9);
            EXPECT_TRUE(confirmed.trial_confirmed);
            EXPECT_EQ(confirmed.trial_delivered_frames, 45U);
        }
    }
}

TEST_F(DeliveryTrial, SubframeQueueAllowsOneCounterBoundaryButStillNeedsRealDelivery) {
    receiver.reset();
    sample.current_target_fps = 1;
    sample.probed_target_fps = 9;
    sample.media_queue_ms = 44;
    ASSERT_EQ(tick(1, 1).target_fps, 9U);
    sample.current_target_fps = 9;
    ++sample.rate_revision;
    sample.media_queue_ms = 83;
    ASSERT_TRUE(tick(10, 8).trial_active);
    sample.media_queue_ms = 82;
    for (unsigned i = 0; i < 3; ++i) {
        ASSERT_TRUE(tick(9, 9).trial_active);
    }
    sample.media_queue_ms = 86;
    ASSERT_TRUE(tick(9, 9).trial_active);
    // A plateau inside the allowance must not require a new minimum.
    const auto settled = tick(9, 9);
    EXPECT_TRUE(settled.trial_confirmed);
    EXPECT_EQ(settled.trial_delivered_frames, 45U);
}

TEST_F(DeliveryTrial, SubframeQueueCannotAccumulateJitterOrHideUnderDelivery) {
    for (const auto presented : {4U, 6U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 6;
        sample.media_queue_ms = 36;
        ASSERT_EQ(tick(1, 1).target_fps, 6U);
        sample.current_target_fps = 6;
        ++sample.rate_revision;
        sample.media_queue_ms = 84;
        ASSERT_TRUE(tick(6, 6).trial_active);
        sample.media_queue_ms = 88;
        auto result = tick(6, presented);
        if (presented == 6) {
            ASSERT_TRUE(result.trial_active);
            sample.media_queue_ms = 93;
            result = tick(6, 6);
        }
        EXPECT_EQ(result.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
    }
}

TEST_F(DeliveryTrial, FirstElevatedSampleCannotFinishTheTrial) {
    for (const auto next_queue : {139U, 140U, 143U}) {
        receiver.reset();
        sample.current_target_fps = 1;
        sample.probed_target_fps = 9;
        sample.media_queue_ms = 87;
        ASSERT_EQ(tick(1, 1).target_fps, 9U);
        sample.current_target_fps = 9;
        ++sample.rate_revision;
        for (unsigned i = 0; i < 4; ++i) {
            ASSERT_TRUE(tick(9, 9).trial_active);
        }
        sample.media_queue_ms = 141;
        sample.rtt_recovery_state = next_queue == 140 ? RttRecoveryState::kWatching : RttRecoveryState::kClear;
        EXPECT_TRUE(tick(9, 9).trial_active);
        sample.media_queue_ms = next_queue;
        sample.rtt_recovery_state = RttRecoveryState::kClear;
        const auto decision = tick(9, 9);
        EXPECT_EQ(decision.trial_confirmed, next_queue < 141);
        EXPECT_EQ(decision.trial_rollback == FrameRateTrialRollback::kQueueGrowth, next_queue > 141);
    }
}

TEST_F(DeliveryTrial, UnhealthyWatchBreaksTheContiguousDeliveryWindow) {
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(tick(25, 25).trial_active);
    }
    sample.rtt_recovery_state = RttRecoveryState::kWatching;
    sample.network_stable = false;
    ASSERT_TRUE(tick(25, 9).trial_active);
    sample.network_stable = true;
    ASSERT_TRUE(tick(25, 25).trial_active);
    sample.rtt_recovery_state = RttRecoveryState::kClear;
    // At second six the last five seconds contain only 109 presentations.
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(tick(25, 25).trial_active);
    }
    const auto result = tick(25, 25);
    EXPECT_TRUE(result.trial_confirmed);
    EXPECT_EQ(result.trial_observed_ms, 5000U);
    EXPECT_EQ(result.trial_delivered_frames, 125U);
}

TEST_F(DeliveryTrial, MissingSenderCountsBreakTheWindow) {
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(tick(25, 25).trial_active);
    }
    sample.transmitted_frames.reset();
    ++sample.matched_feedback_id;
    ASSERT_TRUE(receiver.update(sample).trial_active);
    ASSERT_TRUE(tick(25, 25).trial_active);
}

TEST_F(DeliveryTrial, LateDeliveryCannotConfirmOrLandAfterDeadline) {
    sample.window_ms = 1500;
    ASSERT_TRUE(tick(37, 15).trial_active);
    sample.window_ms = 1000;
    for (int i = 2; i <= 14; ++i) {
        ASSERT_TRUE(tick(25, i <= 10 ? 15 : 25).trial_active);
    }
    const auto late = tick(25, 25);
    EXPECT_FALSE(late.trial_confirmed);
    EXPECT_FALSE(late.trial_landed);
    EXPECT_EQ(late.target_fps, 17U);
    EXPECT_NE(late.trial_rollback, FrameRateTrialRollback::kNone);
}

TEST_F(DeliveryTrial, DeliveryAtExactDeadlineStillCounts) {
    for (int i = 1; i <= 14; ++i) {
        ASSERT_TRUE(tick(25, i <= 10 ? 15 : 25).trial_active);
    }
    EXPECT_TRUE(tick(25, 25).trial_confirmed);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(StreamAdaptationRegression, DisconnectedSendQueueDrainsWithoutTenFrameRateCuts) {
    MediaCongestionController controller;
    MediaCongestionSample sample;
    sample.encoder_target_bitrate_kbps = 8300;
    sample.demand.target_fps = 30;
    sample.now_steady_ms = 1000;
    sample.media_channel_open = true;
    (void)controller.update(sample);
    sample.native_send_queue_blocked = true;
    sample.transport.feedback_sample_id = 16366;
    for (auto buffered : {6572, 199186, 317180, 315690, 356758, 356758, 356758, 356758, 356758, 356758}) {
        sample.buffered_amount = buffered;
        sample.now_steady_ms += 1000;
        const auto decision = controller.update(sample);
        EXPECT_EQ(decision.pressure, MediaNetworkPressure::kSevere);
        EXPECT_EQ(decision.backoff_count, 1U);
        EXPECT_FALSE(controller.on_feedback(sample.transport, sample.demand, sample.now_steady_ms + 1).cut_bitrate);
        EXPECT_EQ(sample.demand.target_fps, 30U);
    }
    EXPECT_EQ(sample.demand.target_fps, 30U);
    sample.rtt_fresh = true;
    ++sample.rtt_sample_id;
    EXPECT_TRUE(controller.update(sample).cut_bitrate);
    EXPECT_FALSE(controller.update(sample).cut_bitrate);
    sample.transport.feedback_fresh = true;
    ++sample.transport.feedback_sample_id;
    EXPECT_FALSE(controller.on_feedback(sample.transport, sample.demand, sample.now_steady_ms + 2).cut_bitrate);
    EXPECT_TRUE(controller.update(sample).cut_bitrate);
    EXPECT_FALSE(controller.update(sample).cut_bitrate);
}

TEST(StreamAdaptationRegression, NewPeerStartsAtConfiguredCadenceWithAnExistingSlowEncoder) {
    runtime::StreamAdaptiveControlState state;
    state.rate_revision = 20;
    state.target_fps = state.applied_fps = 1;
    state.target_bitrate_kbps = state.applied_bitrate_kbps = 3010;
    state.target_max_bitrate_kbps = state.applied_max_bitrate_kbps = 3612;
    state.playback_starvation_pacing_active = true;
    state.last_playback_starvation_ms = 190022246;
    state.last_rate_control_attempt_revision = 20;
    state.reset_for_new_peer();
    EXPECT_EQ(state.target_fps, runtime::kDesktopStreamTargetFps);
    EXPECT_EQ(state.applied_fps, 1U);
    EXPECT_EQ(state.rate_revision, 21U);
    EXPECT_EQ(state.target_bitrate_kbps, 3010U);
    EXPECT_EQ(state.applied_bitrate_kbps, 3010U);
    EXPECT_EQ(state.applied_max_bitrate_kbps, 3612U);
    EXPECT_FALSE(state.playback_starvation_pacing_active);
    EXPECT_EQ(state.last_playback_starvation_ms, 0U);
    EXPECT_EQ(state.last_rate_control_attempt_revision, 0U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, PressureCapsDoNotStackOrGetOverriddenByRecovery) {
    MediaCongestionDecision congestion;
    congestion.pressure = MediaNetworkPressure::kSevere;
    congestion.cut_bitrate = congestion.backoff = true;
    ReceiverDecodeCapacityDecision capacity;
    capacity.target_changed = true;
    capacity.target_fps = 9;
    EXPECT_EQ(select_stream_target_fps(10, true, congestion, capacity), 7U);
    capacity.target_fps = 11;
    EXPECT_EQ(select_stream_target_fps(10, true, congestion, capacity), 7U);
}

TEST(StreamAdaptationRegression, MisalignedLowFpsDecodeRecoversWithinTenAndThirtySeconds) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 4;
    sample.window_ms = 1000;
    sample.revision_consistent = sample.source_active = sample.network_stable = true;
    sample.rate_revision = sample.source_revision = 1;
    const unsigned decoded[] = {0, 2, 1, 1, 1};
    unsigned two_at = 0, four_at = 0;
    for (unsigned second = 1; second <= 30; ++second) {
        sample.reassembled_frames = sample.current_target_fps;
        sample.decoded_frames = decoded[(second - 1) % 5] * sample.current_target_fps;
        sample.network_stable = second % 6 != 0; // A missed heartbeat pauses, not erases progress.
        const auto decision = controller.update(sample);
        if (decision.target_changed) {
            sample.current_target_fps = decision.target_fps;
            ++sample.rate_revision;
        }
        if (!two_at && sample.current_target_fps >= 2) two_at = second;
        if (!four_at && sample.current_target_fps >= 4) four_at = second;
    }
    EXPECT_GT(two_at, 0U);
    EXPECT_LE(two_at, 10U);
    EXPECT_GT(four_at, 0U);
    EXPECT_LE(four_at, 30U);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(StreamAdaptationRegression, CadenceFreshnessSpansOneSecondAckBoundaryButIsBounded) {
    MediaTransportEstimator estimator;
    ASSERT_TRUE(estimator.record_sent({1, 1, 1000000, 1, 1000, true}));
    ASSERT_TRUE(estimator.record_sent({2, 2, 2000000, 1, 1000, false}));
    ASSERT_TRUE(estimator.apply_feedback({1, 1, {{1, 1001000}, {2, 2001000}}}, 2010000, 1));
    EXPECT_TRUE(estimator.snapshot(3010000, 10).feedback_fresh);
    EXPECT_TRUE(estimator.snapshot(3011000, 10).feedback_fresh);
    EXPECT_FALSE(estimator.snapshot(5011000, 10).feedback_fresh);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, SupersededFramesAreNotGrowingDecodeBacklog) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 10;
    sample.maximum_target_fps = 30;
    sample.window_ms = 1000;
    sample.reassembled_frames = 10;
    sample.decoded_frames = 6;
    sample.displayable_caught_up = true;
    sample.revision_consistent = sample.source_active = sample.network_stable = true;
    for (int tick = 0; tick < 10; ++tick) {
        EXPECT_FALSE(controller.update(sample).pressure);
    }
    controller.reset();
    sample.displayable_caught_up = false;
    for (int tick = 0; tick < 10; ++tick) {
        auto decision = controller.update(sample);
        if (tick == 9) {
            EXPECT_TRUE(decision.target_changed);
            EXPECT_EQ(decision.target_fps, 6U);
        }
    }
}

TEST(StreamAdaptationRegression, FieldThreeFpsWindowWaitsForDelayedPlaybackReport) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = sample.maximum_target_fps = 3;
    sample.window_ms = 1000;
    sample.revision_consistent = sample.source_active = sample.network_stable = true;
    sample.rate_revision = sample.source_revision = 1;
    sample.presentation_feedback_available = true;

    // Dec 7, 23:19:15: the Controller reassembled and decoded all 30 frames
    // in ten seconds. Later the Host saw stalled playback counters even while
    // the Controller kept decoding. Model those observations in one window.
    sample.reassembled_frames = 3;
    for (unsigned second = 1; second <= 10; ++second) {
        SCOPED_TRACE(second);
        // Two delayed partial reports arrive exactly at the old maturity boundary.
        sample.decoded_frames = sample.presented_frames = second % 5 == 0 ? 1 : 0;
        sample.matched_feedback_id = second;
        const auto decision = controller.update(sample);
        EXPECT_FALSE(decision.pressure);
        EXPECT_FALSE(decision.target_changed);
        EXPECT_EQ(decision.target_fps, 3U);
    }
    sample.displayable_caught_up = true;
    sample.decoded_frames = sample.presented_frames = 31;
    ++sample.matched_feedback_id;
    const auto recovered = controller.update(sample);
    EXPECT_TRUE(recovered.valid);
    EXPECT_TRUE(recovered.stable);
    EXPECT_EQ(recovered.target_fps, 3U);

    controller.reset();
    sample.displayable_caught_up = false;
    sample.decoded_frames = sample.presented_frames = 0;
    for (unsigned second = 1; second < 30; ++second) {
        EXPECT_FALSE(controller.update(sample).target_changed);
    }
    const auto stalled = controller.update(sample);
    EXPECT_TRUE(stalled.pressure);
    EXPECT_TRUE(stalled.target_changed);
    EXPECT_EQ(stalled.target_fps, 2U);

    controller.reset();
    sample.decoded_frames = sample.presented_frames = 1;
    for (unsigned second = 1; second <= 10; ++second) {
        SCOPED_TRACE(second);
        ++sample.matched_feedback_id;
        const auto overloaded = controller.update(sample);
        EXPECT_EQ(overloaded.target_changed, second == 10);
        if (second == 10) {
            EXPECT_TRUE(overloaded.pressure);
            EXPECT_EQ(overloaded.target_fps, 1U);
        }
    }
}

TEST(StreamAdaptationRegression, FieldOneFpsTrialUsesCappedRetryBackoff) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 2;
    sample.window_ms = 1000;
    sample.revision_consistent = sample.source_active = sample.network_stable = true;
    sample.presentation_feedback_available = true;
    sample.rate_revision = sample.source_revision = 1;

    const auto tick = [&] {
        ++sample.matched_feedback_id;
        sample.reassembled_frames = sample.decoded_frames = sample.presented_frames = sample.current_target_fps;
        sample.transmitted_frames = sample.current_target_fps;
        const auto decision = controller.update(sample);
        if (decision.target_changed) ++sample.rate_revision;
        sample.current_target_fps = decision.target_fps;
        return decision.target_fps;
    };
    for (unsigned second = 1; second < 5; ++second) EXPECT_EQ(tick(), 1U);
    ASSERT_EQ(tick(), 2U);

    // Playback interruptions and source changes cancel without using a retry step.
    sample.playback_interrupted = true;
    ASSERT_EQ(tick(), 1U);
    sample.playback_interrupted = false;
    for (unsigned second = 1; second < 5; ++second) EXPECT_EQ(tick(), 1U);
    ASSERT_EQ(tick(), 2U);
    ++sample.source_revision;
    ASSERT_EQ(tick(), 1U);
    for (unsigned second = 1; second < 5; ++second) EXPECT_EQ(tick(), 1U);
    ASSERT_EQ(tick(), 2U);

    // The 23:19:58 and 23:21:37 trials rolled back after three seconds
    // with RTT queue samples of 89 and 136 ms and an empty send queue.
    const auto rollback = [&](std::uint32_t rtt_queue_ms) {
        EXPECT_EQ(tick(), 2U);
        EXPECT_EQ(tick(), 2U);
        sample.trial_blocked = !evaluate_stream_rtt_signal(40 + rtt_queue_ms, 40, 40, 120, 200).relief;
        sample.network_stable = false;
        EXPECT_EQ(tick(), 1U);
        sample.trial_blocked = false;
        sample.network_stable = true;
    };
    for (const unsigned cooldown : {5, 10, 20, 30, 30}) {
        SCOPED_TRACE(cooldown);
        rollback(cooldown == 5 ? 89 : 136);
        for (unsigned elapsed = 1; elapsed < cooldown; ++elapsed) EXPECT_EQ(tick(), 1U);
        ASSERT_EQ(tick(), 2U);
    }
    for (unsigned second = 0; second < 5; ++second) EXPECT_EQ(tick(), 2U);

    // A confirmed trial ends the failure streak before another congestion cut.
    sample.current_target_fps = 1;
    ++sample.rate_revision;
    for (unsigned second = 1; second < 5; ++second) EXPECT_EQ(tick(), 1U);
    ASSERT_EQ(tick(), 2U);
    rollback(89);
    for (unsigned elapsed = 1; elapsed < 5; ++elapsed) EXPECT_EQ(tick(), 1U);
    sample.native_send_queue_empty = false;
    EXPECT_EQ(tick(), 1U);
    sample.native_send_queue_empty = true;
    EXPECT_EQ(tick(), 2U);
}

TEST(StreamAdaptationRegression, LongEmptyWindowAndRevisionChangeDoNotBankRecovery) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 4;
    sample.window_ms = 1000;
    sample.revision_consistent = sample.source_active = sample.network_stable = true;
    for (int tick = 0; tick < 90; ++tick) {
        EXPECT_FALSE(controller.update(sample).target_changed);
    }
    sample.reassembled_frames = sample.decoded_frames = 1;
    for (int tick = 0; tick < 4; ++tick) {
        EXPECT_FALSE(controller.update(sample).target_changed);
    }
    ++sample.rate_revision;
    EXPECT_FALSE(controller.update(sample).target_changed);
    sample.hard_pressure = true;
    sample.network_stable = false;
    for (int tick = 0; tick < 30; ++tick) {
        EXPECT_FALSE(controller.update(sample).target_changed);
    }
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

namespace {
testing::AssertionResult acknowledge_timing_packet(
    MediaTransportEstimator& estimator,
    std::uint64_t sequence,
    std::uint64_t send_us,
    std::uint64_t receive_us,
    std::uint64_t revision = 1,
    std::uint64_t feedback_span_us = 50000) {
    SentMediaTransportPacket packet{sequence, sequence, send_us, revision, 1000, false};
    packet.send_begin_us = send_us;
    if (!estimator.record_sent(packet)) {
        return testing::AssertionFailure() << "record_sent sequence=" << sequence;
    }
    if (!estimator.apply_feedback(
            {sequence, revision, {{sequence, receive_us}}}, send_us + feedback_span_us, revision)) {
        return testing::AssertionFailure() << "apply_feedback sequence=" << sequence;
    }
    return testing::AssertionSuccess();
}
}  // namespace

TEST(MediaTransportTiming, SparseFeedbackUsesAvailableSlotAndKeepsBurstBatched) {
    MediaTransportFeedbackRecorder recorder;
    ASSERT_TRUE(recorder.record(1, 1000000, 1));
    ASSERT_TRUE(recorder.take_feedback(1100000));
    ASSERT_TRUE(recorder.record(2, 2000000, 1));
    ASSERT_TRUE(recorder.take_feedback(2000000));
    for (unsigned i = 0; i < 31; ++i) ASSERT_TRUE(recorder.record(3 + i, 2000000 + i, 1));
    EXPECT_FALSE(recorder.take_feedback(2099999));
    ASSERT_TRUE(recorder.take_feedback(2100000));
    recorder.reset();
    ASSERT_TRUE(recorder.record(1, 3000000, 2));
    EXPECT_FALSE(recorder.take_feedback(3000000));
}

TEST(MediaTransportTiming, ClockOffsetAcrossSilentIntervalAndRealQueuesStayDistinct) {
    struct Scenario { unsigned offset, forward, reverse, expected_min, expected_max; };
    for (const auto scenario : {Scenario{216, 0, 0, 0, 25}, {0, 216, 0, 214, 217},
             {216, 25, 0, 25, 50}, {216, 0, 216, 214, 217}}) {
        SCOPED_TRACE(scenario.forward);
        MediaTransportEstimator estimator;
        for (unsigned second = 1; second <= 1200; ++second) {
            const bool resumed = second > 600;
            const auto send_us = 10000000ULL + (second + (resumed ? 7200 : 0)) * 1000000ULL;
            const auto arrival = send_us + 80000000
                + (resumed ? (scenario.offset + scenario.forward) * 1000 : 0);
            const auto span = 24000 + (resumed ? (scenario.forward + scenario.reverse) * 1000 : 0);
            ASSERT_TRUE(acknowledge_timing_packet(estimator, second, send_us, arrival, 1, span));
        }
        const auto timing = estimator.timing_snapshot().value();
        EXPECT_GE(timing.queue_delay_ms, scenario.expected_min);
        EXPECT_LE(timing.queue_delay_ms, scenario.expected_max);
        EXPECT_GE(timing.raw_queue_ms, scenario.offset + scenario.forward - 2);
    }
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, WarmSenderRecoversOnlyWithNewMatchedFeedbackAndVisibleProgress) {
    enum class Path { prompt_ack, delayed_ack, real_queue, stalled_playback, stalled_prompt_ack, no_trial, ambiguous_delay };
    for (auto path : {Path::prompt_ack, Path::delayed_ack, Path::real_queue, Path::stalled_playback,
             Path::stalled_prompt_ack, Path::no_trial, Path::ambiguous_delay}) {
        SCOPED_TRACE(static_cast<int>(path));
        MediaTransportEstimator estimator;
        MediaCongestionController network;
        ReceiverDecodeCapacityController receiver;
        MediaCongestionSample send;
        send.encoder_target_bitrate_kbps = 3413;
        send.demand.target_fps = 30;
        send.media_channel_open = true;
        send.now_steady_ms = 1000;
        (void)network.update(send);
        ReceiverDecodeCapacitySample play;
        play.revision_consistent = play.source_active = true;
        play.current_target_fps = 1;
        play.presentation_feedback_available = true;
        play.maximum_target_fps = 30;
        play.window_ms = 1000;
        play.rate_revision = play.source_revision = 1;
        unsigned two_at = 0, four_at = 0, rollback_at = 0;
        for (unsigned tick = 1; tick <= 855; ++tick) {
            const bool after_gap = tick > 600;
            const auto stamp = 10000000ULL + (tick + (after_gap ? 7200 : 0)) * 1000000ULL;
            const auto offset_us = path == Path::ambiguous_delay ? 90000 : 216000;
            const auto arrival = stamp + 80000000 + (after_gap ? offset_us : 0);
            auto span = 24000U;
            if (after_gap && path != Path::prompt_ack && path != Path::stalled_prompt_ack)
                span += path == Path::real_queue ? 216000 : 100000;
            ASSERT_TRUE(acknowledge_timing_packet(estimator, tick, stamp, arrival, play.rate_revision, span));
            if (tick <= 800) continue;
            send.now_steady_ms = (stamp + span) / 1000;
            send.transport = estimator.snapshot(stamp + span, 12);
            send.demand.target_fps = play.current_target_fps;
            const auto policy = network.update(send);
            play.network_stable = policy.pressure == MediaNetworkPressure::kStable;
            play.hard_pressure = policy.backoff;
            play.matched_feedback_id = send.transport.matched_feedback_id;
            play.queue_trial_allowed = path != Path::no_trial && !play.network_stable
                && send.transport.bounded_queue_excess_ms * 1000ULL > policy.queue_allowance_us;
            play.media_queue_ms = send.transport.queue_delay_ms + send.transport.bounded_queue_excess_ms;
            play.reassembled_frames = play.decoded_frames = play.current_target_fps;
            play.transmitted_frames = play.current_target_fps;
            const bool stalled = path == Path::stalled_playback || path == Path::stalled_prompt_ack;
            play.presented_frames = stalled ? 1 : play.current_target_fps;
            const auto vote = receiver.update(play);
            const auto next = select_stream_target_fps(play.current_target_fps, false, policy, vote);
            const auto elapsed = tick - 800;
            if (next == 2 && !two_at) two_at = elapsed;
            if (next == 4 && !four_at) four_at = elapsed;
            if (next < play.current_target_fps && !rollback_at) rollback_at = elapsed;
            if (rollback_at && elapsed < rollback_at + 5) EXPECT_EQ(next, 1U);
            if (next != play.current_target_fps) ++play.rate_revision;
            play.current_target_fps = next;
        }
        if (path == Path::prompt_ack || path == Path::delayed_ack) {
            EXPECT_GT(two_at, 0U);
            EXPECT_LE(two_at, 10U);
            EXPECT_GT(four_at, 0U);
            EXPECT_LE(four_at, 30U);
        } else if (path == Path::stalled_playback || path == Path::stalled_prompt_ack) {
            EXPECT_GT(two_at, 0U);
            EXPECT_GT(rollback_at, two_at);
            EXPECT_LE(rollback_at - two_at, 15U);
            EXPECT_EQ(four_at, 0U);
        } else {
            EXPECT_EQ(two_at, 0U);
        }
    }
}

TEST(StreamAdaptationRegression, DisplayReportLagDoesNotUndoDeliveredTrial) {
    for (bool stable : {false, true}) {
        ReceiverDecodeCapacityController controller;
        ReceiverDecodeCapacitySample sample;
        sample.source_active = sample.revision_consistent = sample.playback_sample_valid = true;
        sample.presentation_feedback_available = true;
        sample.network_stable = stable;
        sample.queue_trial_allowed = !stable;
        sample.current_target_fps = 20;
        sample.maximum_target_fps = 30;
        sample.window_ms = 1000;
        for (unsigned second = 1; second <= 15; ++second) {
            sample.matched_feedback_id = second;
            sample.reassembled_frames = sample.decoded_frames = sample.presented_frames = sample.current_target_fps;
            sample.transmitted_frames = sample.current_target_fps;
            const auto vote = controller.update(sample);
            EXPECT_EQ(vote.target_fps, second < 5 ? 20U : second < 15 ? 21U : 22U);
            sample.current_target_fps = vote.target_fps;
        }
    }
}

TEST(StreamAdaptationRegression, ConfirmsFieldUpshiftWhenActualDeliveryImprovesBelowNominalTarget) {
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 21;
    sample.maximum_target_fps = 30;
    sample.window_ms = 1000;
    sample.rate_revision = sample.source_revision = 1;
    sample.source_active = sample.revision_consistent = sample.network_stable = true;
    sample.presentation_feedback_available = true;
    const auto tick = [&](unsigned sent, unsigned presented) {
        sample.transmitted_frames = sent;
        sample.reassembled_frames = sample.decoded_frames = sent;
        sample.presented_frames = presented;
        ++sample.matched_feedback_id;
        const auto decision = controller.update(sample);
        if (decision.target_changed) {
            sample.current_target_fps = decision.target_fps;
            ++sample.rate_revision;
        }
        return decision;
    };

    for (const unsigned sent : {20, 21, 20, 20, 20}) {
        (void)tick(sent, sent);
    }
    ASSERT_EQ(sample.current_target_fps, 22U);

    // Ignore the transition while Controller counters still describe the old revision.
    sample.revision_consistent = false;
    EXPECT_FALSE(tick(22, 22).trial_confirmed);
    sample.revision_consistent = true;
    for (unsigned i = 0; i < 4; ++i) {
        EXPECT_FALSE(tick(21, 21).trial_confirmed);
    }
    const auto confirmed = tick(22, 21);
    EXPECT_TRUE(confirmed.trial_confirmed);
    EXPECT_EQ(confirmed.target_fps, 22U);
    EXPECT_EQ(confirmed.trial_baseline_millifps, 20200U);
    EXPECT_EQ(confirmed.trial_observed_ms, 5000U);
    EXPECT_EQ(confirmed.trial_sent_frames, 106U);
    EXPECT_EQ(confirmed.trial_delivered_frames, 105U);
}

TEST(StreamAdaptationRegression, QuickRetryIsOnlyForTheFirstInconclusiveMidRateTrial) {
    for (const bool sender_exercises_trial : {false, true}) {
        SCOPED_TRACE(sender_exercises_trial);
        ReceiverDecodeCapacityController controller;
        ReceiverDecodeCapacitySample sample;
        sample.current_target_fps = 20;
        sample.maximum_target_fps = 30;
        sample.window_ms = 1000;
        sample.rate_revision = sample.source_revision = 1;
        sample.source_active = sample.revision_consistent = sample.network_stable = true;
        sample.presentation_feedback_available = true;
        const auto tick = [&](unsigned sent) {
            sample.transmitted_frames = sent;
            sample.reassembled_frames = sent;
            sample.decoded_frames = sample.presented_frames = 20;
            ++sample.matched_feedback_id;
            const auto decision = controller.update(sample);
            if (decision.target_changed) {
                sample.current_target_fps = decision.target_fps;
                ++sample.rate_revision;
            }
            return decision;
        };
        for (unsigned i = 0; i < 5; ++i) {
            (void)tick(20);
        }
        ASSERT_EQ(sample.current_target_fps, 21U);

        const auto expire_trial = [&] {
            const unsigned sent = sender_exercises_trial ? 21 : 20;
            for (unsigned i = 0; i < 14; ++i) {
                const auto pending = tick(sent);
                EXPECT_FALSE(pending.trial_confirmed);
                EXPECT_EQ(pending.target_fps, 21U);
            }
            return tick(sent);
        };
        const auto expired = expire_trial();
        ASSERT_EQ(expired.target_fps, 20U);
        EXPECT_EQ(expired.trial_rollback, sender_exercises_trial
                ? FrameRateTrialRollback::kConfirmationTimeout
                : FrameRateTrialRollback::kInsufficientEvidence);

        if (!sender_exercises_trial) {
            for (unsigned i = 0; i < 4; ++i) {
                EXPECT_EQ(tick(20).target_fps, 20U);
            }
            for (unsigned i = 0; i < 10 && sample.current_target_fps == 20; ++i) {
                (void)tick(20);
            }
            ASSERT_EQ(sample.current_target_fps, 21U);
            EXPECT_EQ(expire_trial().trial_rollback, FrameRateTrialRollback::kInsufficientEvidence);
        }
        for (unsigned i = 0; i < 29; ++i) {
            EXPECT_EQ(tick(20).target_fps, 20U);
        }
    }
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(MediaTransportTiming, SparseAckDuringHandoffIsMatchedOnceAfterRegistration) {
    MediaTransportEstimator estimator(1);
    ASSERT_TRUE(estimator.record_sent({1, 1, 1000, 1, 100, false}));
    const MediaTransportFeedbackBatch batch{1, 1, {{1, 10200}, {2, 11100}}};
    ASSERT_TRUE(estimator.apply_feedback(batch, 2200, 1));
    EXPECT_FALSE(estimator.apply_feedback(batch, 2250, 1));
    EXPECT_FALSE(estimator.apply_feedback({2, 1, {{2, 11150}}}, 2250, 1));
    SentMediaTransportPacket second{2, 2, 2300, 1, 100, false};
    second.send_begin_us = 2000;
    ASSERT_TRUE(estimator.record_sent(second));
    ASSERT_TRUE(estimator.record_sent({3, 3, 3000, 1, 100, false}));
    ASSERT_TRUE(estimator.apply_feedback({2, 1, {{3, 12200}}}, 3300, 1));
    const auto estimate = estimator.snapshot(3300, 1);
    EXPECT_EQ(estimate.acknowledged_packets, 3U);
    EXPECT_EQ(estimate.lost_packets, 0U);
    EXPECT_EQ(estimate.expired_in_flight_packets, 0U);
    EXPECT_EQ(estimate.in_flight_bytes, 0U);
    EXPECT_EQ(estimator.timing_snapshot()->sample_count, 3U);
}

TEST(MediaTransportTiming, EarlyFeedbackCannotAcknowledgeAFutureSendOrCrossAnEpoch) {
    MediaTransportEstimator estimator;
    ASSERT_TRUE(estimator.apply_feedback({1, 1, {{1, 9000}}}, 2000, 1));
    SentMediaTransportPacket future{1, 1, 3000, 1, 100, false};
    future.send_begin_us = 2900;
    ASSERT_TRUE(estimator.record_sent(future));
    EXPECT_EQ(estimator.snapshot(3100, 1).acknowledged_packets, 0U);
    ASSERT_TRUE(estimator.apply_feedback({2, 1, {{1, 10100}, {2, 11000}}}, 4100, 1));
    estimator.reset();
    ASSERT_TRUE(estimator.record_sent({1, 1, 1000, 1, 100, false}));
    ASSERT_TRUE(estimator.record_sent({2, 2, 1100, 1, 100, false}));
    EXPECT_FALSE(estimator.timing_snapshot());
    EXPECT_EQ(estimator.snapshot(4200, 1).acknowledged_packets, 0U);
    EXPECT_EQ(estimator.snapshot(4200, 1).in_flight_bytes, 200U);
}

TEST(MediaTransportTiming, LatestAppliedPairSurvivesRetirementWithoutMutatingEstimates) {
    MediaTransportEstimator estimator;
    EXPECT_FALSE(estimator.timing_snapshot().has_value());
    for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
        ASSERT_TRUE(estimator.record_sent({sequence, sequence + 10,
            1000000 + sequence * 10000, 4, 1000, false}));
    }
    const MediaTransportFeedbackBatch feedback{7, 4, {{1, 8000000}, {3, 8030000}}};
    ASSERT_TRUE(estimator.apply_feedback(feedback, 1100000, 4));
    const auto before = estimator.snapshot(1100000, 10);
    ASSERT_EQ(before.in_flight_bytes, 0U);
    ASSERT_EQ(before.lost_packets, 1U);
    ASSERT_EQ(before.acknowledged_packets, 2U);
    for (int read = 0; read < 3; ++read) {
        const auto sample = estimator.timing_snapshot();
        ASSERT_TRUE(sample.has_value());
        EXPECT_EQ(sample->sample_count, 2U); // The missing packet is not a pair.
        EXPECT_EQ(sample->feedback_id, 7U);
        EXPECT_EQ(sample->transport_sequence, 3U);
        EXPECT_EQ(sample->frame_id, 13U);
        EXPECT_EQ(sample->sent_rate_revision, 4U);
        EXPECT_EQ(sample->feedback_rate_revision, 4U);
        EXPECT_EQ(sample->feedback_host_us, 1100000U);
        EXPECT_EQ(sample->steady_send_us, 1030000U);
        EXPECT_EQ(sample->receiver_steady_us, 8030000U);
        EXPECT_EQ(sample->anchor_send_us, 1010000U);
        EXPECT_EQ(sample->anchor_arrival_us, 8000000U);
        EXPECT_DOUBLE_EQ(sample->relative_transit_us, 10000.0);
        EXPECT_DOUBLE_EQ(sample->smoothed_relative_transit_us, 1000.0);
        EXPECT_DOUBLE_EQ(sample->minimum_smoothed_relative_transit_us, 0.0);
        EXPECT_EQ(sample->queue_delay_ms, before.queue_delay_ms);
    }
    const auto after = estimator.snapshot(1100000, 10);
    EXPECT_EQ(after.feedback_sample_id, before.feedback_sample_id);
    EXPECT_EQ(after.queue_delay_ms, before.queue_delay_ms);
    EXPECT_EQ(after.acknowledged_bitrate_kbps, before.acknowledged_bitrate_kbps);
    EXPECT_EQ(after.acknowledged_packets, before.acknowledged_packets);
    EXPECT_EQ(after.loss_per_mille, before.loss_per_mille);
    EXPECT_FALSE(estimator.apply_feedback(feedback, 1200000, 4));
    EXPECT_FALSE(estimator.apply_feedback({8, 4, {}}, 1200000, 4));
    EXPECT_FALSE(estimator.apply_feedback({9, 4, {{4, 0}}}, 1200000, 4));
    ASSERT_TRUE(estimator.timing_snapshot().has_value());
    EXPECT_EQ(estimator.timing_snapshot()->sample_count, 2U);
    EXPECT_EQ(estimator.timing_snapshot()->feedback_id, 7U);
}

TEST(MediaTransportTiming, BatchedAckAndLateSendReturnCannotAuthorizeFalseRecovery) {
    MediaTransportEstimator estimator;
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 1, 1000000, 9000000, 1, 20000));
    // All 32 arrivals carry the same ACK timestamp. Only one batch contradicts the baseline.
    MediaTransportFeedbackBatch batch{2, 1, {}};
    for (unsigned seq = 2; seq <= 33; ++seq) {
        SentMediaTransportPacket packet{seq, 2, 2000000 + seq, 1, 1000, false};
        packet.send_begin_us = packet.steady_send_us;
        ASSERT_TRUE(estimator.record_sent(packet));
        batch.arrivals.push_back({seq, 10200000 + seq});
    }
    ASSERT_TRUE(estimator.apply_feedback(batch, 2020000, 1));
    EXPECT_EQ(estimator.snapshot(2020000, 12).bounded_queue_excess_ms, 0U);
    EXPECT_FALSE(estimator.apply_feedback(batch, 2020001, 1));
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 34, 3000000, 11200000, 1, 20000));
    EXPECT_GT(estimator.snapshot(3020000, 12).bounded_queue_excess_ms, 100U);
    ASSERT_TRUE(estimator.apply_feedback({35, 1, {{35, 12300000}}}, 4030000, 1));
    EXPECT_EQ(estimator.snapshot(4030000, 12).matched_feedback_id, 0U);
    // A delayed send return must include the 250 ms already spent in handoff.
    estimator.reset();
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 1, 1000000, 9000000, 1, 20000));
    for (unsigned seq = 2; seq <= 90; ++seq) {
        const auto post = 1000000ULL * seq;
        SentMediaTransportPacket packet{seq, seq, post, 1, 1000, false};
        packet.send_begin_us = post - 250000;
        ASSERT_TRUE(estimator.record_sent(packet));
        ASSERT_TRUE(estimator.apply_feedback({seq, 1, {{seq, post + 8200000}}}, post + 10000, 1));
    }
    EXPECT_GE(estimator.timing_snapshot()->queue_delay_ms, 198U);
    EXPECT_EQ(estimator.timing_snapshot()->handoff_to_feedback_us, 260000U);
    EXPECT_EQ(estimator.snapshot(90010000, 12).bounded_queue_excess_ms, 0U);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, TrialRollsBackOnNewGrowingQueueEvenWhenItsCalibrationVoteDisappears) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample sample;
    sample.window_ms = 1000;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 30;
    sample.rate_revision = sample.source_revision = 1;
    sample.revision_consistent = sample.source_active = sample.queue_trial_allowed = true;
    sample.presentation_feedback_available = true;
    sample.reassembled_frames = sample.decoded_frames = sample.presented_frames = 1;
    sample.transmitted_frames = 1;
    sample.media_queue_ms = 215;
    for (unsigned tick = 1; tick <= 5; ++tick) {
        sample.matched_feedback_id = tick;
        sample.current_target_fps = receiver.update(sample).target_fps;
    }
    ASSERT_EQ(sample.current_target_fps, 2U);
    ++sample.rate_revision;
    sample.queue_trial_allowed = false;
    sample.media_queue_ms += 80;
    EXPECT_FALSE(receiver.update(sample).target_changed); // Same ACK.
    ++sample.matched_feedback_id;
    EXPECT_EQ(receiver.update(sample).target_fps, 1U);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

TEST(MediaTransportTiming, AQuickAckAfterDrainPreservesTheNextForwardQueue) {
    MediaTransportEstimator estimator;
    for (unsigned tick = 1; tick <= 180; ++tick) {
        const unsigned queue_us = tick <= 10 || tick == 100 ? 0 : tick < 100 ? 250000 : 80000;
        const auto send = 1000000ULL * tick;
        ASSERT_TRUE(acknowledge_timing_packet(estimator, tick, send, send + 8000000 + queue_us, 1,
            24000 + queue_us));
        if (tick == 100) EXPECT_GE(estimator.timing_snapshot()->queue_delay_ms, 220U);
    }
    EXPECT_NEAR(estimator.timing_snapshot()->queue_delay_ms, 80U, 2);
}

TEST(MediaTransportTiming, SparseMatchedAcksClearHistoryAfterDeepCap) {
    MediaTransportEstimator estimator;
    constexpr std::uint64_t kReceiverClockOffsetUs = 8000000;
    for (unsigned tick = 1; tick <= 45; ++tick) {
        const auto send_us = tick * 1000000ULL;
        const auto queue_us = tick <= 5 ? 0 : 350000;
        ASSERT_TRUE(acknowledge_timing_packet(estimator, tick, send_us,
            send_us + kReceiverClockOffsetUs + queue_us, 1, 24000 + queue_us));
    }
    ASSERT_GE(estimator.timing_snapshot()->queue_delay_ms, 340U);

    const auto first_send_us = 46000000ULL;
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 46, first_send_us,
        first_send_us + kReceiverClockOffsetUs, 1, 22000));
    ASSERT_GE(estimator.timing_snapshot()->queue_delay_ms, 300U);

    const auto second_send_us = 47000000ULL;
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 47, second_send_us,
        second_send_us + kReceiverClockOffsetUs, 1, 24000));
    const auto second = estimator.snapshot(second_send_us + 24000, 12);
    EXPECT_EQ(second.queue_delay_ms, 25U);
    EXPECT_GT(second.bounded_queue_excess_ms, 200U);
    EXPECT_EQ(second.matched_feedback_id, 47U);
    EXPECT_EQ(second.matched_packet_kbps, 320U);

    const auto third_send_us = 48000000ULL;
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 48, third_send_us,
        third_send_us + kReceiverClockOffsetUs, 1, 21000));
    EXPECT_LE(estimator.timing_snapshot()->raw_queue_ms, 25U);
}

TEST(MediaTransportTiming, StaleFeedbackDoesNotOverwritePairAndRevisionIdentityIsExplicit) {
    MediaTransportEstimator estimator;
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 1, 1000000, 8000000, 7));
    ASSERT_TRUE(estimator.record_sent({2, 2, 1100000, 7, 1000, false}));
    ASSERT_TRUE(estimator.record_sent({3, 3, 1200000, 8, 1000, false}));
    EXPECT_FALSE(estimator.apply_feedback({2, 7, {{2, 8100000}}}, 1250000, 8));
    const auto retained = estimator.timing_snapshot();
    ASSERT_TRUE(retained.has_value());
    EXPECT_EQ(retained->sample_count, 1U);
    EXPECT_EQ(retained->feedback_id, 1U);
    ASSERT_TRUE(estimator.apply_feedback({3, 8, {{3, 8200000}}}, 1260000, 8));
    const auto current = estimator.timing_snapshot();
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(current->sample_count, 2U);
    EXPECT_EQ(current->sent_rate_revision, 8U);
    EXPECT_EQ(current->feedback_rate_revision, 8U);
    EXPECT_EQ(current->anchor_send_us, 1000000U); // Revision change is not an epoch reset.
    ASSERT_TRUE(estimator.record_sent({4, 4, 1300000, 8, 1000, false}));
    ASSERT_TRUE(estimator.apply_feedback({4, 9, {{4, 8300000}}}, 1350000, 9));
    const auto mixed = estimator.timing_snapshot();
    ASSERT_TRUE(mixed.has_value());
    EXPECT_EQ(mixed->sent_rate_revision, 8U);
    EXPECT_EQ(mixed->feedback_rate_revision, 9U);
}

TEST(MediaTransportTiming, EvictionExpiryAndResetCannotFabricateAPair) {
    MediaTransportEstimator estimator(1);
    ASSERT_TRUE(estimator.record_sent({1, 1, 1000000, 1, 1000, false}));
    ASSERT_TRUE(estimator.record_sent({2, 2, 1100000, 1, 1000, false}));
    ASSERT_TRUE(estimator.apply_feedback({1, 1, {{1, 8000000}}}, 1150000, 1));
    EXPECT_FALSE(estimator.timing_snapshot().has_value());
    ASSERT_TRUE(estimator.apply_feedback({2, 1, {{2, 8100000}}}, 1160000, 1));
    ASSERT_TRUE(estimator.timing_snapshot().has_value());
    EXPECT_EQ(estimator.timing_snapshot()->sample_count, 1U);
    EXPECT_EQ(estimator.timing_snapshot()->transport_sequence, 2U);
    estimator.reset();
    EXPECT_FALSE(estimator.timing_snapshot().has_value());
    ASSERT_TRUE(estimator.record_sent({1, 1, 2000000, 2, 1000, false}));
    EXPECT_EQ(estimator.snapshot(20000000, 10).expired_in_flight_packets, 1U);
    ASSERT_TRUE(estimator.apply_feedback({1, 2, {{1, 9000000}}}, 20000001, 2));
    EXPECT_FALSE(estimator.timing_snapshot().has_value());
    ASSERT_TRUE(acknowledge_timing_packet(estimator, 2, 21000000, 28000000, 2));
    const auto fresh = estimator.timing_snapshot();
    ASSERT_TRUE(fresh.has_value());
    EXPECT_EQ(fresh->sample_count, 1U);
    EXPECT_EQ(fresh->anchor_send_us, 21000000U);
    EXPECT_EQ(fresh->anchor_arrival_us, 28000000U);
    EXPECT_DOUBLE_EQ(fresh->relative_transit_us, 0.0);
    EXPECT_EQ(fresh->queue_delay_ms, 0U);
}

TEST(MediaTransportTiming, ConstantClockOffsetDoesNotCreateQueueInEitherDirection) {
    for (const std::uint64_t receive_base : {1000000ULL, 9000000000000ULL}) {
        SCOPED_TRACE(receive_base);
        MediaTransportEstimator estimator;
        for (std::uint64_t sequence = 1; sequence <= 300; ++sequence) {
            ASSERT_TRUE(acknowledge_timing_packet(estimator, sequence,
                4000000000000ULL + sequence * 100000,
                receive_base + sequence * 100000));
        }
        const auto sample = estimator.timing_snapshot();
        ASSERT_TRUE(sample.has_value());
        EXPECT_DOUBLE_EQ(sample->relative_transit_us, 0.0);
        EXPECT_DOUBLE_EQ(sample->smoothed_relative_transit_us, 0.0);
        EXPECT_EQ(sample->queue_delay_ms, 0U);
    }
}

TEST(MediaTransportTiming, LongSessionClockRateDoesNotCreateCongestionOrDisableRecovery) {
    // The former lifetime minimum produced 287 ms false queue at +30 ppm.
    // Virtual elapsed time, no sleep, desktop, network or peer required.
    constexpr std::uint64_t kSendBaseUs = 4000000000000ULL;
    constexpr std::uint64_t kReceiveBaseUs = 9000000000000ULL;
    constexpr std::uint64_t kDurationUs = 9600000000ULL; // 160 minutes.
    for (const std::int64_t skew_ppm : {0, 30, -30, 100, -100}) {
        SCOPED_TRACE(skew_ppm);
        MediaTransportEstimator estimator;
        std::uint64_t sequence = 0;
        for (std::uint64_t elapsed_us = 0; elapsed_us <= kDurationUs; elapsed_us += 100000) {
            const auto receiver_elapsed = static_cast<std::int64_t>(elapsed_us)
                + static_cast<std::int64_t>(elapsed_us) * skew_ppm / 1000000;
            // Match the existing receiver's millisecond clock quantization.
            const auto receive_us = (kReceiveBaseUs
                + static_cast<std::uint64_t>(receiver_elapsed)) / 1000 * 1000;
            ASSERT_TRUE(acknowledge_timing_packet(estimator, ++sequence,
                kSendBaseUs + elapsed_us, receive_us));
        }
        const auto estimate = estimator.snapshot(kSendBaseUs + kDurationUs + 50000, 10);
        const auto sample = estimator.timing_snapshot();
        ASSERT_TRUE(sample.has_value());
        EXPECT_EQ(sample->sample_count, 96001U);
        EXPECT_EQ(estimate.in_flight_bytes, 0U);
        EXPECT_EQ(estimate.loss_per_mille, 0U);
        EXPECT_TRUE(estimate.feedback_fresh);
        EXPECT_EQ(sample->queue_delay_ms, estimate.queue_delay_ms);
        EXPECT_DOUBLE_EQ(sample->relative_transit_us, static_cast<double>(skew_ppm) * 9600.0);
        EXPECT_LT(estimate.queue_delay_ms, 20U);
        EXPECT_TRUE(sample->clock_rate_ready);
        EXPECT_NEAR(sample->clock_rate_ppm, static_cast<double>(skew_ppm), 10.0);
        MediaCongestionController controller;
        MediaCongestionSample congestion;
        congestion.now_steady_ms = (kSendBaseUs + kDurationUs + 50000) / 1000;
        congestion.encoder_target_bitrate_kbps = 20000;
        congestion.rtt_fresh = true;
        congestion.rtt_sample_id = 1;
        congestion.smoothed_rtt_ms = 10;
        congestion.demand = {.pending_bytes = 512 * 1024, .target_fps = 30, .token_limited = true};
        congestion.local_backpressure = true;
        const auto lower = controller.update(congestion);
        ASSERT_TRUE(lower.backoff);
        congestion.local_backpressure = false;
        congestion.transport = estimate;
        congestion.media_channel_open = true;
        auto decision = controller.update(congestion);
        EXPECT_FALSE(decision.backoff);
        EXPECT_FALSE(decision.cut_bitrate);
        EXPECT_EQ(decision.pressure, MediaNetworkPressure::kStable);
        congestion.now_steady_ms += 2100;
        ++congestion.transport.feedback_sample_id;
        ++congestion.rtt_sample_id;
        decision = controller.update(congestion);
        EXPECT_TRUE(decision.probe);
        EXPECT_GT(decision.pacing_bitrate_kbps, lower.pacing_bitrate_kbps);
        std::cout << "clock_compensation skew_ppm=" << skew_ppm
                  << " duration_s=9600 queue_ms=" << estimate.queue_delay_ms
                  << " learned_ppm=" << sample->clock_rate_ppm << '\n';
    }
}

TEST(MediaTransportTiming, GenuineDelayStepRemainsVisibleWithEitherClockRateSign) {
    for (const std::int64_t skew_ppm : {0, 30, -30}) {
        SCOPED_TRACE(skew_ppm);
        MediaTransportEstimator estimator;
        for (std::uint64_t sequence = 1; sequence <= 300; ++sequence) {
            const std::uint64_t elapsed_us = sequence * 100000;
            const std::uint64_t delay_us = sequence >= 100 ? 250000 : 0;
            const auto receive_us = static_cast<std::uint64_t>(8000000
                + static_cast<std::int64_t>(elapsed_us + delay_us)
                + static_cast<std::int64_t>(elapsed_us) * skew_ppm / 1000000);
            ASSERT_TRUE(acknowledge_timing_packet(estimator, sequence,
                1000000 + elapsed_us, receive_us, 1, 50000 + delay_us));
        }
        const auto sample = estimator.timing_snapshot();
        ASSERT_TRUE(sample.has_value());
        EXPECT_GE(sample->queue_delay_ms, 249U);
        EXPECT_LE(sample->queue_delay_ms, 251U);
    }
}

TEST(MediaTransportTiming, LearnedClockDoesNotEraseSustainedQueueStepsOrKeepRecoveredQueue) {
    for (const std::int64_t skew_ppm : {30, -30}) {
        for (const std::uint64_t added_delay : {25000ULL, 80000ULL, 250000ULL}) {
            SCOPED_TRACE(skew_ppm);
            SCOPED_TRACE(added_delay);
            MediaTransportEstimator estimator;
            for (std::uint64_t second = 1; second <= 1200; ++second) {
                const auto elapsed = second * 1000000;
                const auto delay = second >= 300 && second < 900 ? added_delay : 0;
                const auto receiver = static_cast<std::uint64_t>(9000000000LL
                    + static_cast<std::int64_t>(elapsed + delay)
                    + static_cast<std::int64_t>(elapsed) * skew_ppm / 1000000);
                ASSERT_TRUE(acknowledge_timing_packet(estimator, second,
                    1000000 + elapsed, receiver / 1000 * 1000, second < 600 ? 1 : 2, 50000 + delay));
                if (second == 500 || second == 850) {
                    const auto sample = estimator.timing_snapshot();
                    ASSERT_TRUE(sample.has_value());
                    EXPECT_GE(sample->queue_delay_ms, added_delay / 1000 - 5);
                    EXPECT_NEAR(sample->clock_rate_ppm, static_cast<double>(skew_ppm), 15.0);
                    if (added_delay == 250000) {
                        MediaCongestionController controller;
                        MediaCongestionSample congestion;
                        congestion.encoder_target_bitrate_kbps = 20000;
                        congestion.now_steady_ms = (1050000 + elapsed + delay) / 1000;
                        congestion.demand.target_fps = 30;
                        congestion.media_channel_open = true;
                        congestion.transport = estimator.snapshot(1050000 + elapsed + delay, 10);
                        // Preserve the estimator's queue/clock data and supply
                        // an active-flow delivery fixture. One feedback edge is
                        // insufficient; two usable observations confirm pressure.
                        congestion.transport.delivery_rate_valid = true;
                        congestion.transport.application_limited = false;
                        congestion.transport.delivery_bitrate_kbps = 10000;
                        EXPECT_FALSE(controller.update(congestion).cut_bitrate);
                        congestion.now_steady_ms += 100;
                        ++congestion.transport.feedback_sample_id;
                        const auto confirmed = controller.update(congestion);
                        EXPECT_TRUE(confirmed.cut_bitrate);
                        EXPECT_EQ(confirmed.backoff_count, 1U);
                        EXPECT_FALSE(controller.update(congestion).backoff);
                    }
                }
            }
            EXPECT_LT(estimator.timing_snapshot()->queue_delay_ms, 10U);
            estimator.reset();
            ASSERT_TRUE(acknowledge_timing_packet(estimator, 1, 1000000, 9000000));
            EXPECT_FALSE(estimator.timing_snapshot()->clock_rate_ready);
            EXPECT_DOUBLE_EQ(estimator.timing_snapshot()->clock_rate_ppm, 0.0);
        }
    }
}

TEST(MediaTransportTiming, QuantizedBurstyArrivalsDoNotTrainAKeyframeBurstAsClockDrift) {
    MediaTransportEstimator estimator;
    for (std::uint64_t tick = 1; tick <= 18000; ++tick) {
        const std::uint64_t elapsed = tick * 100000;
        // Millisecond timestamp granularity and periodic 40 ms packet delay.
        const auto delay = tick % 10 == 0 ? 40000 : (tick % 3) * 1000;
        const auto arrival = (9000000000 + elapsed + elapsed * 30 / 1000000 + delay)
            / 1000 * 1000;
        ASSERT_TRUE(acknowledge_timing_packet(estimator, tick,
            1000000 + elapsed, arrival));
    }
    const auto sample = estimator.timing_snapshot();
    ASSERT_TRUE(sample.has_value());
    EXPECT_TRUE(sample->clock_rate_ready);
    EXPECT_NEAR(sample->clock_rate_ppm, 30.0, 20.0);
    EXPECT_LT(sample->queue_delay_ms, 40U);
}

TEST(MediaTransportTiming, PeriodicLogIsNumericSingleLineAndFitsRemoteSnapshotChunk) {
    constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
    MediaTransportTimingSample sample;
    sample.sample_count = sample.feedback_id = sample.transport_sequence = kMax;
    sample.frame_id = sample.sent_rate_revision = sample.feedback_rate_revision = kMax;
    sample.feedback_host_us = sample.steady_send_us = sample.receiver_steady_us = kMax;
    sample.anchor_send_us = sample.anchor_arrival_us = kMax;
    sample.relative_transit_us = -static_cast<double>(kMax);
    sample.smoothed_relative_transit_us = static_cast<double>(kMax);
    sample.minimum_smoothed_relative_transit_us = -static_cast<double>(kMax);
    sample.queue_delay_ms = 120000;
    const auto line = format_media_transport_timing_sample(sample, kMax, 4294967295U);
    EXPECT_LT(line.size() + 100U, 1024U); // Reserve GUI timestamp/PID/source prefix.
    EXPECT_EQ(line.find_first_of("\r\n"), std::string::npos);
    EXPECT_NE(line.find("role=host v=1"), std::string::npos);
    EXPECT_NE(line.find("send_us=18446744073709551615"), std::string::npos);
    EXPECT_NE(line.find("recv_us=18446744073709551615"), std::string::npos);
    EXPECT_NE(line.find("ack_host_us="), std::string::npos);
    EXPECT_NE(line.find("log_host_us="), std::string::npos);
    EXPECT_NE(line.find("queue_ms=120000 rtt_queue_latest_ms=4294967295"), std::string::npos);
    sample.relative_transit_us = -0.125;
    EXPECT_NE(format_media_transport_timing_sample(sample, 1, 0).find("relative_us=-0.125"),
        std::string::npos);
}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(StreamAdaptationRegression, R5FixedSlidingWindowConfirmsSteady25FpsWithoutOneFpsRollback) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = 1;
    s.rate_revision = 82;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.probed_target_fps = 27;
    s.wire_bytes_per_frame = 13197;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 27U);
    s.current_target_fps = 27;
    ++s.rate_revision;
    // Two transition seconds during rate switch and residual queue drain.
    EXPECT_FALSE(tick(14, 14).trial_confirmed);
    EXPECT_FALSE(tick(16, 16).trial_confirmed);
    // Five steady seconds matching R5-fixed +12.86 s playback (25 FPS) confirm
    // in the recent 5 s tail window without rolling back to 1 FPS.
    ReceiverDecodeCapacityDecision result;
    for (unsigned i = 0; i < 5; ++i) {
        result = tick(25, 25);
        EXPECT_EQ(result.trial_rollback, FrameRateTrialRollback::kNone);
    }
    EXPECT_TRUE(result.trial_confirmed);
    EXPECT_FALSE(result.trial_landed);
    EXPECT_EQ(result.target_fps, 27U);
    EXPECT_GE(result.trial_delivered_frames * 1000 / result.trial_observed_ms, 24U);
}

TEST(StreamAdaptationRegression, HealthyBudgetTrialLandsAtMeasuredThroughputWithoutOneFpsCliff) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = 1;
    s.rate_revision = 82;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.probed_target_fps = 27;
    s.wire_bytes_per_frame = 13197;
    s.media_queue_ms = 5;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 27U);
    s.current_target_fps = 27;
    ++s.rate_revision;
    // Healthy path tracks sender at 23 FPS (below 24.0 FPS full target).
    // Lands directly at 23 FPS without a 1 FPS cliff rollback or 5 s cooldown.
    ReceiverDecodeCapacityDecision result;
    for (unsigned i = 0; i < 8; ++i) {
        result = tick(23, 23);
        EXPECT_EQ(result.trial_rollback, FrameRateTrialRollback::kNone);
    }
    ASSERT_TRUE(result.trial_confirmed);
    ASSERT_TRUE(result.trial_landed);
    EXPECT_EQ(result.target_fps, 23U);

    // Immediately eligible on next tick to probe 26 FPS and confirm >= 24 FPS.
    s.current_target_fps = 23;
    ++s.rate_revision;
    s.probed_target_fps = 26;
    const auto next_trial = tick(23, 23);
    ASSERT_EQ(next_trial.target_fps, 26U);
    s.current_target_fps = 26;
    ++s.rate_revision;
    for (unsigned i = 0; i < 5; ++i) {
        result = tick(25, 25);
    }
    EXPECT_TRUE(result.trial_confirmed);
    EXPECT_FALSE(result.trial_landed);
    EXPECT_EQ(result.target_fps, 26U);
}

TEST(StreamAdaptationRegression, CongestionCeilingReducesByThreeQuartersOnQuickRecurrence) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = 1;
    s.rate_revision = 10;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.probed_target_fps = 28;
    s.wire_bytes_per_frame = 12000;
    s.media_queue_ms = 5;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 28U);
    s.current_target_fps = 28;
    ++s.rate_revision;
    // Queue grows immediately on the fast 28 FPS jump -> rolls back and caps
    // next recovery ceiling to 28 * 3 / 4 = 21 FPS.
    s.media_queue_ms = 120;
    const auto rolled = tick(28, 28);
    EXPECT_EQ(rolled.trial_rollback, FrameRateTrialRollback::kQueueGrowth);
    EXPECT_EQ(rolled.target_fps, 1U);
    EXPECT_EQ(rolled.congestion_ceiling_fps, 21U);

    // After the 5 s low-FPS cooldown with a clear queue, probing 28 FPS is
    // bounded to the 21 FPS ceiling instead of oscillating back to 28.
    s.current_target_fps = 1;
    ++s.rate_revision;
    s.media_queue_ms = 5;
    ReceiverDecodeCapacityDecision retried;
    for (unsigned i = 0; i < 5; ++i) {
        retried = tick(1, 1);
    }
    EXPECT_EQ(retried.target_fps, 21U);
}

TEST(StreamAdaptationRegression, BitrateFirstHoldsFpsFloorAboveInteractiveMinimumAndDropsToOneFpsOnSevereCap) {
    MediaCongestionDecision mild_cut;
    mild_cut.budget_cut = true;
    mild_cut.cut_bitrate = true;
    mild_cut.pressure = MediaNetworkPressure::kMild;
    mild_cut.media_budget_kbps = 1200;
    mild_cut.wire_bytes_per_frame = 12000;
    mild_cut.budget_target_fps = 12;

    // Hot rate-control supported + moderate budget cut: reduce bitrate first
    // toward 1200 kbps and keep FPS at or above kBitrateFirstMinFps (8).
    const auto mild = resolve_adaptive_stream_targets({
        .current_fps = 24,
        .current_bitrate_kbps = 4000,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .network = mild_cut,
        .capacity = {},
    });
    EXPECT_TRUE(mild.bitrate_first_active);
    EXPECT_EQ(mild.target_bitrate_kbps, 1200U);
    EXPECT_GE(mild.target_fps, kBitrateFirstMinFps);

    // Severe cap below the 400 kbps floor (e.g. 32 KiB/s ≈ 256 kbps): bitrate
    // clamps at 400 kbps and FPS floor releases all the way to 1 FPS.
    MediaCongestionDecision severe_cut;
    severe_cut.budget_cut = true;
    severe_cut.cut_bitrate = true;
    severe_cut.backoff = true;
    severe_cut.pressure = MediaNetworkPressure::kSevere;
    severe_cut.media_budget_kbps = 256;
    severe_cut.wire_bytes_per_frame = 32000;
    severe_cut.budget_target_fps = 1;
    const auto severe = resolve_adaptive_stream_targets({
        .current_fps = 12,
        .current_bitrate_kbps = 1200,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .network = severe_cut,
        .capacity = {},
    });
    EXPECT_FALSE(severe.bitrate_first_active);
    EXPECT_EQ(severe.target_bitrate_kbps, kAdaptiveStreamBitrateFloorKbps);
    EXPECT_EQ(severe.target_fps, 1U);

    // Recovery after limit removal raises bitrate alongside confirmed cadence,
    // including during an R5 draining probe while residual queue pressure is
    // still mild.
    MediaCongestionDecision recovered;
    recovered.pressure = MediaNetworkPressure::kMild;
    recovered.budget_probed = true;
    recovered.draining_probe_budget = true;
    recovered.media_budget_kbps = 3200;
    recovered.budget_target_fps = 26;
    ReceiverDecodeCapacityDecision cap_up;
    cap_up.target_changed = true;
    cap_up.target_fps = 26;
    const auto up = resolve_adaptive_stream_targets({
        .current_fps = 1,
        .current_bitrate_kbps = kAdaptiveStreamBitrateFloorKbps,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .network = recovered,
        .capacity = cap_up,
    });
    EXPECT_EQ(up.target_bitrate_kbps, 3200U);
    EXPECT_EQ(up.target_fps, 26U);

    // Pacing floor headroom (1.25x demand_floor_restored) must NOT compound
    // target_bitrate_kbps without a fresh probe or trial confirmation.
    MediaCongestionDecision steady_headroom;
    steady_headroom.pressure = MediaNetworkPressure::kStable;
    steady_headroom.pacing_bitrate_kbps = 4000;
    steady_headroom.cap_reason = "demand_floor_restored";
    steady_headroom.media_budget_kbps = 3200;
    const auto no_ratchet = resolve_adaptive_stream_targets({
        .current_fps = 26,
        .current_bitrate_kbps = 3200,
        .profile_ceiling_bitrate_kbps = 8000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .network = steady_headroom,
        .capacity = {},
    });
    EXPECT_EQ(no_ratchet.target_bitrate_kbps, 3200U);
    EXPECT_FALSE(no_ratchet.bitrate_changed);

    // Unconfirmed headroom probe ("measured_headroom_probe" / kProbing) must
    // NOT prematurely raise bitrate (D16), while a confirmed media probe
    // ("media_probe_confirmed" / kConfirmed) or sustained relief window outside
    // active trials/probes recovers bitrate toward profile_ceiling_bitrate_kbps.
    MediaCongestionDecision unconfirmed_probe;
    unconfirmed_probe.pressure = MediaNetworkPressure::kStable;
    unconfirmed_probe.pacing_bitrate_kbps = 2400;
    unconfirmed_probe.cap_reason = "measured_headroom_probe";
    unconfirmed_probe.recovery_probe.phase = MediaRecoveryProbePhase::kProbing;
    const auto not_yet_confirmed = resolve_adaptive_stream_targets({
        .current_fps = 30,
        .current_bitrate_kbps = 1200,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .relief_window = true,
        .network = unconfirmed_probe,
        .capacity = {},
    });
    EXPECT_EQ(not_yet_confirmed.target_bitrate_kbps, 1200U);
    EXPECT_FALSE(not_yet_confirmed.bitrate_changed);

    MediaCongestionDecision confirmed_probe;
    confirmed_probe.pressure = MediaNetworkPressure::kStable;
    confirmed_probe.pacing_bitrate_kbps = 2400;
    confirmed_probe.cap_reason = "media_probe_confirmed";
    confirmed_probe.recovery_probe.phase = MediaRecoveryProbePhase::kConfirmed;
    const auto probed_at_30 = resolve_adaptive_stream_targets({
        .current_fps = 30,
        .current_bitrate_kbps = 1200,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .relief_window = false,
        .network = confirmed_probe,
        .capacity = {},
    });
    EXPECT_EQ(probed_at_30.target_bitrate_kbps, 2400U);
    EXPECT_TRUE(probed_at_30.bitrate_changed);

    // An active cadence trial must suppress relief_window bitrate stepping so
    // rate_revision is not bumped mid-trial.
    MediaCongestionDecision legacy_relief;
    legacy_relief.pressure = MediaNetworkPressure::kStable;
    legacy_relief.media_budget_kbps = 0;
    ReceiverDecodeCapacityDecision active_trial;
    active_trial.trial_active = true;
    const auto suppressed_in_trial = resolve_adaptive_stream_targets({
        .current_fps = 26,
        .current_bitrate_kbps = 1200,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .relief_window = true,
        .network = legacy_relief,
        .capacity = active_trial,
    });
    EXPECT_EQ(suppressed_in_trial.target_bitrate_kbps, 1200U);
    EXPECT_FALSE(suppressed_in_trial.bitrate_changed);

    const auto relief_step = resolve_adaptive_stream_targets({
        .current_fps = 30,
        .current_bitrate_kbps = 1200,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = true,
        .encoder_pressure = false,
        .relief_window = true,
        .network = legacy_relief,
        .capacity = {},
    });
    EXPECT_GT(relief_step.target_bitrate_kbps, 1200U);
    EXPECT_LE(relief_step.target_bitrate_kbps, 4000U);
    EXPECT_TRUE(relief_step.bitrate_changed);

    // When hot rate-control is unsupported, stay on profile ceiling bitrate
    // and let cadence handle cuts without bitrate_first_active.
    const auto unsupported = resolve_adaptive_stream_targets({
        .current_fps = 24,
        .current_bitrate_kbps = 4000,
        .profile_ceiling_bitrate_kbps = 4000,
        .bitrate_floor_kbps = kAdaptiveStreamBitrateFloorKbps,
        .hot_rate_control_supported = false,
        .encoder_pressure = false,
        .network = mild_cut,
        .capacity = {},
    });
    EXPECT_FALSE(unsupported.bitrate_first_active);
    EXPECT_EQ(unsupported.target_bitrate_kbps, 4000U);
    EXPECT_EQ(unsupported.target_fps, 12U);
}

TEST(StreamAdaptationRegression, StalledTickCannotTriggerHealthyThroughputLanding) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = 1;
    s.rate_revision = 82;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.probed_target_fps = 26;
    s.wire_bytes_per_frame = 12000;
    s.media_queue_ms = 5;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 26U);
    s.current_target_fps = 26;
    ++s.rate_revision;
    for (unsigned i = 0; i < 6; ++i) {
        EXPECT_FALSE(tick(23, 23).trial_confirmed);
    }
    // Two stalled seconds (zero sent/presented) must NOT land via stale tail.
    EXPECT_FALSE(tick(0, 0).trial_confirmed);
    const auto stalled = tick(0, 0);
    EXPECT_FALSE(stalled.trial_confirmed);
    EXPECT_FALSE(stalled.trial_landed);
}

TEST(StreamAdaptationRegression, RestoreGuardRttPressureCeilingSurvivesMatureDecodeWindow) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample s;
    s.revision_consistent = s.source_active = s.network_stable = true;
    s.displayable_caught_up = s.presentation_feedback_available = true;
    s.source_revision = 1;
    s.rate_revision = 90;
    s.current_target_fps = 1;
    s.maximum_target_fps = 30;
    s.probed_target_fps = 24;
    s.wire_bytes_per_frame = 12000;
    s.media_queue_ms = 5;
    s.window_ms = 1000;
    auto tick = [&](unsigned sent, unsigned presented, RttRecoveryState rtt = RttRecoveryState::kClear) {
        ++s.matched_feedback_id;
        s.transmitted_frames = s.reassembled_frames = sent;
        s.decoded_frames = s.presented_frames = presented;
        s.rtt_recovery_state = rtt;
        return receiver.update(s);
    };
    ASSERT_EQ(tick(1, 1).target_fps, 24U);
    s.current_target_fps = 24;
    ++s.rate_revision;
    bool confirmed = false;
    for (unsigned i = 0; i < 6; ++i) {
        if (tick(24, 24).trial_confirmed) {
            confirmed = true;
            break;
        }
    }
    ASSERT_TRUE(confirmed);
    // Four healthy post-confirmation ticks build decode_window_ to 4s while
    // restore_guard_samples_ decrements from 5 -> 1.
    for (unsigned i = 0; i < 4; ++i) {
        (void)tick(24, 24, RttRecoveryState::kClear);
    }
    // On the 5th tick, decode_window_ matures (5s) AND rtt_pressure triggers:
    // the 0.75x ceiling (18 FPS) must NOT be wiped back to 0 on the same tick.
    const auto guarded = tick(24, 24, RttRecoveryState::kPressure);
    EXPECT_EQ(guarded.congestion_ceiling_fps, 18U);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS

} // namespace redclaw::net

TEST(StreamAdaptationRegression, SettledDesktopRefreshesStillQualityWithoutRaisingCadence) {
    redclaw::net::StaticStillRefreshInput refresh;
    refresh.source_static = true;
    refresh.path_clear = true;
    refresh.held_bitrate_kbps = 400;
    refresh.still_bitrate_kbps = 4267;
    refresh.source_revision = 4;
    EXPECT_TRUE(redclaw::net::static_still_refresh_due(refresh));
    refresh.requested_revision = 5;
    refresh.source_revision = 5;
    EXPECT_FALSE(redclaw::net::static_still_refresh_due(refresh));
    refresh.path_clear = false;
    refresh.source_revision = 6;
    refresh.requested_revision = 5;
    EXPECT_FALSE(redclaw::net::static_still_refresh_due(refresh));
    refresh.path_clear = true;
    refresh.held_bitrate_kbps = 4267;
    EXPECT_FALSE(redclaw::net::static_still_refresh_due(refresh));

#ifdef REDCLAW_R32_REFERENCE_TESTS
    redclaw::net::ReceiverDecodeCapacityController controller;
    redclaw::net::ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 30;
    sample.window_ms = 1000;
    sample.playback_sample_valid = true;
    sample.revision_consistent = true;
    sample.source_active = false;
    sample.rtt_recovery_state = redclaw::net::RttRecoveryState::kClear;
    sample.rate_revision = sample.source_revision = 1;
    const auto decision = controller.update(sample);
    EXPECT_FALSE(decision.target_changed);
    EXPECT_EQ(decision.target_fps, 1U);
#endif  // REDCLAW_R32_REFERENCE_TESTS

}

#ifdef REDCLAW_R32_REFERENCE_TESTS
TEST(PlaybackCapacityFeedback, PauseIntervalsAndFirstResumeIntervalCannotReduceFps) {
    using namespace redclaw::net;
    ReceiverDecodeCapacityController controller;
    ReceiverDecodeCapacitySample sample;
    sample.current_target_fps = sample.maximum_target_fps = 30;
    sample.window_ms=1000; sample.reassembled_frames=30;
    sample.revision_consistent=sample.source_active=sample.network_stable=true;
    sample.rate_revision=sample.source_revision=1;
    sample.playback_sample_valid=false;
    for (int i=0; i<300; ++i) {
        auto decision=controller.update(sample);
        EXPECT_FALSE(decision.valid); EXPECT_FALSE(decision.target_changed);
    }
    sample.playback_sample_valid=true; sample.decoded_frames=30;
    for (int i=0; i<10; ++i) EXPECT_FALSE(controller.update(sample).target_changed);
    // Legacy Host behavior is retained for old Controllers: the missing
    // validity field still assesses zero decoded frames as pressure.
    controller.reset(); sample.decoded_frames=0;
    bool reduced=false;
    for (int i=0; i<20; ++i) reduced = controller.update(sample).target_changed || reduced;
    EXPECT_TRUE(reduced);
}
#endif  // REDCLAW_R32_REFERENCE_TESTS
