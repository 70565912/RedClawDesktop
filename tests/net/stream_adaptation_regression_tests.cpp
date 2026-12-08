#include <gtest/gtest.h>
#include <iostream>
#include <limits>
#include "redclaw/net/video_frame_transport.h"
#include "../../src/runtime/stream_adaptive_control_state.h"

namespace redclaw::net {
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
    EXPECT_FALSE(first.reduce_fps);
    for (int tick = 0; tick < 3; ++tick) {
        sample.now_steady_ms += 500;
        auto duplicate = controller.update(sample);
        EXPECT_FALSE(duplicate.backoff);
        EXPECT_EQ(duplicate.backoff_count, 0U);
    }
    ++sample.rtt_sample_id;
    auto repeated = controller.update(sample);
    EXPECT_TRUE(repeated.backoff);
    EXPECT_TRUE(repeated.reduce_fps);
    --sample.rtt_sample_id;
    EXPECT_FALSE(controller.update(sample).backoff); // An older sample is not new evidence.
    sample.rtt_fresh = false;
    sample.local_backpressure = true;
    for (int tick = 0; tick < 3; ++tick) {
        ++sample.now_steady_ms;
        EXPECT_TRUE(controller.update(sample).reduce_fps);
    }
}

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
        EXPECT_FALSE(controller.on_feedback(sample.transport, sample.demand, sample.now_steady_ms + 1).reduce_fps);
        sample.demand.target_fps = select_stream_target_fps(sample.demand.target_fps, false, decision, {});
    }
    EXPECT_EQ(sample.demand.target_fps, 27U);
    sample.rtt_fresh = true;
    ++sample.rtt_sample_id;
    EXPECT_TRUE(controller.update(sample).reduce_fps);
    EXPECT_FALSE(controller.update(sample).reduce_fps);
    sample.transport.feedback_fresh = true;
    ++sample.transport.feedback_sample_id;
    EXPECT_FALSE(controller.on_feedback(sample.transport, sample.demand, sample.now_steady_ms + 2).reduce_fps);
    EXPECT_TRUE(controller.update(sample).reduce_fps);
    EXPECT_FALSE(controller.update(sample).reduce_fps);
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

TEST(StreamAdaptationRegression, PressureCapsDoNotStackOrGetOverriddenByRecovery) {
    MediaCongestionDecision congestion;
    congestion.pressure = MediaNetworkPressure::kSevere;
    congestion.reduce_fps = congestion.backoff = true;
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

TEST(StreamAdaptationRegression, CadenceFreshnessSpansOneSecondAckBoundaryButIsBounded) {
    MediaTransportEstimator estimator;
    ASSERT_TRUE(estimator.record_sent({1, 1, 1000000, 1, 1000, true}));
    ASSERT_TRUE(estimator.record_sent({2, 2, 2000000, 1, 1000, false}));
    ASSERT_TRUE(estimator.apply_feedback({1, 1, {{1, 1001000}, {2, 2001000}}}, 2010000, 1));
    EXPECT_TRUE(estimator.snapshot(3010000, 10).feedback_fresh);
    EXPECT_TRUE(estimator.snapshot(3011000, 10).feedback_fresh);
    EXPECT_FALSE(estimator.snapshot(5011000, 10).feedback_fresh);
}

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
            const auto vote = controller.update(sample);
            EXPECT_EQ(vote.target_fps, second < 5 ? 20U : second < 15 ? 21U : 22U);
            sample.current_target_fps = vote.target_fps;
        }
    }
}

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
    EXPECT_EQ(estimator.snapshot(90010000, 12).bounded_queue_excess_ms, 0U);
}

TEST(StreamAdaptationRegression, TrialRollsBackOnNewGrowingQueueEvenWhenItsCalibrationVoteDisappears) {
    ReceiverDecodeCapacityController receiver;
    ReceiverDecodeCapacitySample sample;
    sample.window_ms = 1000;
    sample.current_target_fps = 1;
    sample.maximum_target_fps = 30;
    sample.rate_revision = sample.source_revision = 1;
    sample.revision_consistent = sample.source_active = sample.queue_trial_allowed = true;
    sample.reassembled_frames = sample.decoded_frames = sample.presented_frames = 1;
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
        EXPECT_FALSE(decision.reduce_fps);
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
                        EXPECT_FALSE(controller.update(congestion).reduce_fps);
                        congestion.now_steady_ms += 100;
                        ++congestion.transport.feedback_sample_id;
                        const auto confirmed = controller.update(congestion);
                        EXPECT_TRUE(confirmed.reduce_fps);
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
} // namespace redclaw::net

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
