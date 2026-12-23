#include "redclaw/net/desktop_egress.h"
#include "redclaw/net/video_rtp.h"

#include <gtest/gtest.h>

#include <vector>

namespace {

using redclaw::net::EncodedVideoFragmentPlan;
using redclaw::net::EncodedVideoFrameView;
using redclaw::net::NativeRtpSessionLatch;
using redclaw::net::VideoParameterSetCache;
using redclaw::net::VideoRtpInbox;
using redclaw::net::VideoRtpNackBudget;
using redclaw::net::VideoRtpPlan;
using redclaw::net::VideoRtpReader;
using redclaw::net::VideoRtpReceipt;
using redclaw::net::VideoRtpRetransmitBuffer;
using redclaw::net::VideoRtpScratch;
using redclaw::net::rtp_timestamp32_equal;

EncodedVideoFrameView make_frame(std::vector<std::uint8_t>& data, bool keyframe = true) {
    data.assign(4800, 40);
    data[0] = data[1] = 0;
    data[2] = 1;
    data[3] = keyframe ? 0x65 : 0x41;
    EncodedVideoFrameView frame;
    frame.frame_id = frame.rate_revision = frame.timestamp_ms = 1;
    frame.capture_region_revision = 1;
    frame.width = frame.height = 128;
    frame.keyframe = keyframe;
    frame.codec = 1;
    frame.payload = data;
    return frame;
}

TEST(VideoRtpAudit, AdaptiveReorderWaitTracksJitterAndRtt) {
    VideoRtpInbox inbox;
    EXPECT_EQ(inbox.wait_us(), VideoRtpInbox::kDefaultWaitUs);
    inbox.observe_jitter_us(80000);
    EXPECT_EQ(inbox.wait_us(), 160000U);
    inbox.observe_rtt_us(500000);
    EXPECT_EQ(inbox.wait_us(), VideoRtpInbox::kMaxWaitUs);
    inbox.observe_jitter_us(1000);
    inbox.observe_rtt_us(20000);
    EXPECT_EQ(inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
}

TEST(VideoRtpAudit, PendingCapacityRaisedAboveLegacyThirtyTwo) {
    EXPECT_GT(VideoRtpInbox::kMaxPending, 32U);
    EXPECT_LE(VideoRtpInbox::kMaxPending, 128U);
}

TEST(VideoRtpAudit, BoundedNackThenIdrFallback) {
    std::vector<std::uint8_t> data;
    auto frame = make_frame(data);
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_GE(layout.fragment_count, 3U);

    VideoRtpInbox inbox;
    VideoRtpRetransmitBuffer rtx;
    std::vector<std::uint8_t> packet;
    std::vector<std::uint64_t> delivered;
    const VideoRtpInbox::Sink sink = [&](auto, VideoRtpReceipt r) {
        delivered.push_back(r.sequence);
    };

    ASSERT_TRUE(plan.serialize(frame, 0, 10, packet));
    rtx.store(10, packet, 1000, plan.parameter_set_fragment(0), true);
    inbox.push(packet, 1000, sink);
    ASSERT_TRUE(plan.serialize(frame, 2, 12, packet));
    rtx.store(12, packet, 1100, plan.parameter_set_fragment(2), true);
    inbox.push(packet, 1100, sink);
    EXPECT_EQ(delivered.size(), 1U);

    auto missing = inbox.take_nack_candidates(30000);
    ASSERT_EQ(missing, (std::vector<std::uint64_t>{11}));
    std::vector<std::uint8_t> recovered;
    ASSERT_TRUE(rtx.lookup(11, recovered) == false);
    ASSERT_TRUE(plan.serialize(frame, 1, 11, packet));
    rtx.store(11, packet, 1200, false, true);
    ASSERT_TRUE(rtx.lookup(11, recovered));
    inbox.push(recovered, 32000, sink);
    EXPECT_EQ(delivered, (std::vector<std::uint64_t>{10, 11, 12}));

    VideoRtpNackBudget budget;
    budget.on_nack_sent(1000);
    budget.on_nack_sent(2000);
    EXPECT_TRUE(budget.exhausted);
    EXPECT_TRUE(budget.should_fallback_to_idr(3000, VideoRtpInbox::kDefaultWaitUs));
}

TEST(VideoRtpAudit, NativeRtpLatchForbidsMixingInsideGeneration) {
    NativeRtpSessionLatch latch;
    EXPECT_FALSE(latch.observe(true, 1));
    EXPECT_TRUE(latch.latched());
    EXPECT_TRUE(latch.native_rtp());
    EXPECT_FALSE(latch.observe(false, 1));
    EXPECT_TRUE(latch.native_rtp());
    EXPECT_TRUE(latch.observe(false, 2));
    EXPECT_FALSE(latch.native_rtp());
    EXPECT_EQ(latch.generation(), 2U);
}

TEST(VideoRtpAudit, ExpireRunsInlineOnPushWithoutTryLockStarvation) {
    std::vector<std::uint8_t> data;
    auto frame = make_frame(data);
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    VideoRtpInbox inbox;
    std::vector<std::uint64_t> delivered;
    const VideoRtpInbox::Sink sink = [&](auto, VideoRtpReceipt r) {
        delivered.push_back(r.sequence);
    };
    std::vector<std::uint8_t> packet;
    ASSERT_TRUE(plan.serialize(frame, 0, 1, packet));
    inbox.push(packet, 1000, sink);
    ASSERT_TRUE(plan.serialize(frame, 2, 3, packet));
    inbox.push(packet, 2000, sink);
    EXPECT_EQ(delivered, (std::vector<std::uint64_t>{1}));
    // push() expires inline, so a later arrival advances past the stale hole
    // without depending on a separate try_lock tick.
    ASSERT_TRUE(plan.serialize(frame, 0, 4, packet));
    frame.frame_id = 2;
    frame.timestamp_ms = 2;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_TRUE(plan.serialize(frame, 0, 4, packet));
    inbox.push(packet, 2000 + VideoRtpInbox::kDefaultWaitUs + 1, sink);
    ASSERT_GE(delivered.size(), 2U);
    EXPECT_EQ(delivered[1], 3U);
}

TEST(VideoRtpAudit, MalformedPacketsEscalateToKeyframe) {
    VideoRtpInbox inbox;
    const VideoRtpInbox::Sink sink = [](auto, VideoRtpReceipt) {};
    std::vector<std::uint8_t> junk(32, 0);
    for (std::uint32_t i = 0; i < VideoRtpInbox::kMalformedEscalateThreshold; ++i) {
        inbox.push(junk, 1000 + i, sink);
    }
    const auto diag = inbox.diagnostics();
    EXPECT_GE(diag.malformed_total, VideoRtpInbox::kMalformedEscalateThreshold);
    EXPECT_TRUE(diag.require_keyframe);
}

TEST(VideoRtpAudit, PreAnchorExpireKeepsFreshContinuations) {
    std::vector<std::uint8_t> data;
    auto frame = make_frame(data);
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_GE(layout.fragment_count, 2U);
    VideoRtpInbox inbox;
    std::vector<std::uint64_t> delivered;
    const VideoRtpInbox::Sink sink = [&](auto, VideoRtpReceipt r) {
        delivered.push_back(r.sequence);
    };
    std::vector<std::uint8_t> packet;
    ASSERT_TRUE(plan.serialize(frame, 1, 2, packet));
    inbox.push(packet, 100000, sink);
    inbox.expire(100000 + VideoRtpInbox::kDefaultWaitUs / 2, sink);
    ASSERT_TRUE(plan.serialize(frame, 0, 1, packet));
    inbox.push(packet, 100000 + VideoRtpInbox::kDefaultWaitUs / 2 + 1000, sink);
    EXPECT_EQ(delivered, (std::vector<std::uint64_t>{1, 2}));
}

TEST(VideoRtpAudit, SequenceJumpResetsFrontierAndRequestsKeyframe) {
    std::vector<std::uint8_t> data;
    auto frame = make_frame(data);
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    VideoRtpInbox inbox;
    const VideoRtpInbox::Sink sink = [](auto, VideoRtpReceipt) {};
    std::vector<std::uint8_t> packet;
    ASSERT_TRUE(plan.serialize(frame, 0, 1, packet));
    inbox.push(packet, 1000, sink);
    ASSERT_EQ(inbox.next_sequence(), 2U);
    // Distance must be strictly greater than kMaxSequenceJump relative to next_.
    const auto jump = inbox.next_sequence() + VideoRtpInbox::kMaxSequenceJump + 1;
    ASSERT_TRUE(plan.serialize(frame, 0, jump, packet));
    inbox.push(packet, 2000, sink);
    const auto diag = inbox.diagnostics();
    EXPECT_TRUE(diag.require_keyframe);
    EXPECT_TRUE(diag.frontier_reset);
    EXPECT_EQ(diag.sequence_jump_resets, 1U);
    EXPECT_EQ(inbox.next_sequence(), 0U);
}

TEST(VideoRtpAudit, ParameterSetCachePrependsMissingSetsOnKeyframe) {
    VideoParameterSetCache cache;
    const std::uint8_t sps_pps[] = {
        0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e,
        0, 0, 0, 1, 0x68, 0xce, 0x06, 0xe2,
    };
    cache.observe_annex_b(1, sps_pps);
    ASSERT_TRUE(cache.has_sets(1));
    std::vector<std::uint8_t> idr = {0, 0, 0, 1, 0x65, 0x88, 0x84, 0x00};
    EXPECT_TRUE(cache.prepend_if_missing(1, true, idr));
    EXPECT_GE(idr.size(), sizeof(sps_pps) + 4);
    EXPECT_EQ(idr[4], 0x67);
    EXPECT_FALSE(cache.prepend_if_missing(1, true, idr));
}

TEST(VideoRtpAudit, TimestampWrapComparisonIsModular) {
    // timestamp_ms * 90 truncated to 32 bits; 2^32 ms wraps the wire clock to 0.
    const std::uint64_t wrap_ms = 1ULL << 32;
    const std::uint64_t near_wrap_ms = wrap_ms - 1;
    const std::uint32_t near_wire = static_cast<std::uint32_t>(near_wrap_ms * 90ULL);
    EXPECT_TRUE(rtp_timestamp32_equal(near_wire, near_wrap_ms));
    EXPECT_TRUE(rtp_timestamp32_equal(0, wrap_ms));
    EXPECT_FALSE(rtp_timestamp32_equal(1, near_wrap_ms));

    std::vector<std::uint8_t> data(800, 40);
    data[0] = data[1] = 0;
    data[2] = 1;
    data[3] = 0x65;
    EncodedVideoFrameView frame;
    frame.frame_id = frame.rate_revision = 1;
    frame.capture_region_revision = 1;
    frame.width = frame.height = 64;
    frame.keyframe = true;
    frame.codec = 1;
    frame.timestamp_ms = near_wrap_ms;
    frame.payload = data;
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_GE(layout.fragment_count, 1U);
    VideoRtpReader reader;
    VideoRtpScratch scratch;
    redclaw::net::EncodedVideoFragmentView fragment;
    std::vector<std::uint8_t> packet;
    for (unsigned i = 0; i < layout.fragment_count; ++i) {
        ASSERT_TRUE(plan.serialize(frame, i, 100 + i, packet));
        ASSERT_TRUE(reader.parse(packet, scratch, fragment)) << i;
    }
}

TEST(VideoRtpAudit, RetransmitBufferBoundsAgeAndCount) {
    VideoRtpRetransmitBuffer buffer;
    std::vector<std::uint8_t> packet(64, 9);
    for (std::uint64_t i = 1; i <= VideoRtpRetransmitBuffer::kMaxPackets + 4; ++i) {
        buffer.store(i, packet, i * 1000, i % 2 == 0, false);
    }
    EXPECT_EQ(buffer.size(), VideoRtpRetransmitBuffer::kMaxPackets);
    std::vector<std::uint8_t> out;
    EXPECT_FALSE(buffer.lookup(1, out));
    EXPECT_TRUE(buffer.lookup(VideoRtpRetransmitBuffer::kMaxPackets + 4, out));
    buffer.expire(VideoRtpRetransmitBuffer::kMaxAgeUs + 1000000);
    EXPECT_EQ(buffer.size(), 0U);
}

TEST(VideoRtpAudit, InputLeaseKeepsReservedBudgetUnderSoftCongestion) {
    using redclaw::net::should_pause_remote_input_for_control_congestion;
    constexpr std::size_t soft = 64 * 1024;
    constexpr std::size_t hard = 256 * 1024;
    EXPECT_FALSE(should_pause_remote_input_for_control_congestion(true, soft, soft, hard));
    EXPECT_TRUE(should_pause_remote_input_for_control_congestion(false, soft, soft, hard));
    EXPECT_TRUE(should_pause_remote_input_for_control_congestion(true, hard, soft, hard));
    EXPECT_FALSE(should_pause_remote_input_for_control_congestion(true, soft - 1, soft, hard));
}

TEST(VideoRtpAudit, ParameterSetFragmentsAreMarkedInPlan) {
    std::vector<std::uint8_t> data = {
        0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e, 0xaa, 0xbb,
        0, 0, 0, 1, 0x68, 0xce, 0x06, 0xe2,
        0, 0, 0, 1, 0x65, 0x88, 0x84, 0x00, 0x11, 0x22, 0x33, 0x44,
    };
    EncodedVideoFrameView frame;
    frame.frame_id = frame.rate_revision = frame.timestamp_ms = 1;
    frame.capture_region_revision = 1;
    frame.width = frame.height = 64;
    frame.keyframe = true;
    frame.codec = 1;
    frame.payload = data;
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_GE(layout.fragment_count, 3U);
    EXPECT_TRUE(plan.parameter_set_fragment(0));
    EXPECT_TRUE(plan.parameter_set_fragment(1));
    EXPECT_FALSE(plan.parameter_set_fragment(2));
}

}  // namespace
