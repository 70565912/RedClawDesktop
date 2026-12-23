#include "redclaw/net/desktop_egress.h"
#include "redclaw/net/video_rtp.h"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace {

using namespace redclaw::net;
using namespace std::chrono_literals;
using Sequences = std::vector<std::uint64_t>;

std::vector<std::uint8_t> annex_b(std::size_t bytes, bool keyframe) {
    std::vector<std::uint8_t> data(bytes, 40);
    data[0] = data[1] = 0;
    data[2] = 1;
    data[3] = keyframe ? 0x65 : 0x41;
    return data;
}

// One access unit whose fragment i carries sequence first + i.
class Frame {
public:
    explicit Frame(std::uint64_t first, std::size_t bytes = 5000, bool keyframe = true, std::uint64_t id = 1)
        : first_(first), data_(annex_b(bytes, keyframe)) {
        view_.frame_id = view_.timestamp_ms = id;
        view_.rate_revision = view_.capture_region_revision = 1;
        view_.width = view_.height = 128;
        view_.keyframe = keyframe;
        view_.codec = 1;
        view_.payload = data_;
        EXPECT_TRUE(plan_.build(view_, 1024, layout_));
    }
    std::vector<std::uint8_t> packet(std::uint64_t sequence) const {
        std::vector<std::uint8_t> out;
        EXPECT_TRUE(plan_.serialize(view_, sequence - first_, sequence, out));
        return out;
    }
    std::uint64_t end() const { return first_ + layout_.fragment_count; }

private:
    std::uint64_t first_;
    std::vector<std::uint8_t> data_;
    EncodedVideoFrameView view_;
    VideoRtpPlan plan_;
    EncodedVideoFragmentPlan layout_;
};

struct Receiver {
    VideoRtpInbox inbox;
    std::vector<VideoRtpReceipt> receipts;
    VideoRtpInbox::Sink sink = [this](auto, VideoRtpReceipt receipt) { receipts.push_back(receipt); };

    void push(const Frame& frame, std::uint64_t sequence, std::uint64_t now_us) {
        inbox.push(frame.packet(sequence), now_us, sink);
    }
    Sequences sequences() const {
        Sequences out;
        for (const auto& receipt : receipts) out.push_back(receipt.sequence);
        return out;
    }
};

TEST(VideoRtpAudit, WaitFollowsObservedReorderingNotIdleTime) {
    Receiver rx;
    const Frame frame(1, 20000);
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
    rx.push(frame, 1, 1000);
    // A static desktop pauses for seconds. That says nothing about the path.
    rx.push(frame, 2, 5'000'000);
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
    // Sequence 3 arrives 70 ms after 4, too late for the first wait.
    rx.push(frame, 4, 5'001'000);
    rx.push(frame, 5, 5'060'000);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 2, 4, 5}));
    rx.push(frame, 3, 5'071'000);
    EXPECT_EQ(rx.inbox.wait_us(), 140000U);
    // The same delay now fits.
    rx.push(frame, 7, 5'080'000);
    rx.push(frame, 8, 5'140'000);
    rx.push(frame, 6, 5'150'000);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 2, 4, 5, 6, 7, 8}));
}

TEST(VideoRtpAudit, WaitIsClampedAndDecaysOnInOrderFrames) {
    Receiver rx;
    rx.inbox.observe_rtt_us(300000);
    EXPECT_EQ(rx.inbox.wait_us(), 150000U);
    rx.inbox.observe_rtt_us(2'000'000);
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMaxWaitUs);
    rx.inbox.observe_rtt_us(20000);
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
    const Frame frame(1);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    rx.push(frame, 2, 47000);
    EXPECT_EQ(rx.inbox.wait_us(), 90000U);
    rx.push(frame, 4, 48000);
    rx.push(frame, 5, 49000);
    std::uint64_t sequence = frame.end();
    for (unsigned i = 0; i < 100; ++i, ++sequence) {
        rx.push(Frame(sequence, 500, true, i + 2), sequence, 50000 + i * 33000);
    }
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
}

TEST(VideoRtpAudit, LargeBurstBehindOneHoleStaysBuffered) {
    Receiver rx;
    const Frame frame(1, 110000);
    rx.push(frame, 1, 1000);
    for (std::uint64_t sequence = 3; sequence <= 100; ++sequence) rx.push(frame, sequence, 1000 + sequence);
    EXPECT_EQ(rx.receipts.size(), 1U);
    rx.push(frame, 2, 9000);
    EXPECT_EQ(rx.receipts.size(), 100U);
}

TEST(VideoRtpAudit, RepairFillsHoleAndStillCountsOneLoss) {
    Receiver rx;
    const Frame frame(1, 9000);
    MediaTransportFeedbackRecorder feedback;
    MediaTransportEstimator estimator;
    for (std::uint64_t s = 1; s <= 5; ++s) {
        ASSERT_TRUE(estimator.record_sent({s, 1, 1'000'000 + s * 1000, 1, 1024}));
    }
    rx.push(frame, 1, 2'001'000);
    rx.push(frame, 3, 2'003'000);
    EXPECT_TRUE(rx.inbox.take_nack_candidates(2'012'999).empty());
    EXPECT_EQ(rx.inbox.take_nack_candidates(2'013'000), (Sequences{2}));
    EXPECT_TRUE(rx.inbox.take_nack_candidates(2'014'000).empty());
    rx.push(frame, 4, 2'004'000);
    rx.push(frame, 2, 2'045'000);
    rx.push(frame, 5, 2'046'000);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 2, 3, 4, 5}));
    EXPECT_EQ(rx.inbox.diagnostics().repaired_packets, 1U);
    // A repair is not a sample of ordinary reordering.
    EXPECT_EQ(rx.inbox.wait_us(), VideoRtpInbox::kMinWaitUs);
    for (const auto& r : rx.receipts) {
        EXPECT_EQ(r.repaired, r.sequence == 2);
        if (!r.repaired) {
            // Held packets keep their own arrival, not the repair time.
            EXPECT_EQ(r.feedback_us, r.arrival_us);
            ASSERT_TRUE(feedback.record(r.sequence, r.feedback_us, r.rate_revision, true));
        }
    }
    const auto batch = feedback.take_feedback(2'200'000);
    ASSERT_TRUE(batch);
    ASSERT_TRUE(estimator.apply_feedback(*batch, 1'060'000, 1));
    const auto result = estimator.snapshot(1'060'000, 40);
    EXPECT_EQ(result.acknowledged_packets, 4U);
    EXPECT_EQ(result.lost_packets, 1U);
    EXPECT_EQ(result.in_flight_bytes, 0U);
}

TEST(VideoRtpAudit, RequestedHoleWaitsForResponseThenFallsBack) {
    Receiver rx;
    rx.inbox.observe_rtt_us(80000);
    const Frame frame(1, 9000);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    ASSERT_EQ(rx.inbox.take_nack_candidates(12000), (Sequences{2}));
    // The plain wait ends at 52 ms, before one round trip can complete.
    rx.inbox.expire(121999, rx.sink);
    EXPECT_EQ(rx.receipts.size(), 1U);
    // A second round trip would exceed 200 ms, so do not ask again.
    EXPECT_TRUE(rx.inbox.take_nack_candidates(122000).empty());
    rx.inbox.expire(122000, rx.sink);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 3}));

    // The reader then reports the broken chain, which requests a keyframe.
    VideoRtpReader reader;
    VideoRtpScratch scratch;
    EncodedVideoFragmentView fragment;
    EXPECT_TRUE(reader.parse(frame.packet(1), scratch, fragment));
    EXPECT_FALSE(reader.parse(frame.packet(3), scratch, fragment));
}

TEST(VideoRtpAudit, NackBudgetIsBounded) {
    Receiver rx;
    rx.inbox.observe_rtt_us(20000);
    const Frame frame(1, 60000);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    unsigned requests = 0;
    for (std::uint64_t now = 2000; now < 202000; now += 1000) {
        requests += static_cast<unsigned>(rx.inbox.take_nack_candidates(now).size());
    }
    EXPECT_EQ(requests, VideoRtpInbox::kMaxNackRetries);
    rx.inbox.expire(202000, rx.sink);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 3}));

    // Separate small holes share one bounded message. A burst is not requested.
    rx.push(frame, 5, 300000);
    rx.push(frame, 7, 300000);
    EXPECT_EQ(rx.inbox.take_nack_candidates(310000), (Sequences{4, 6}));
    rx.push(frame, 4, 330000);
    rx.push(frame, 6, 330000);
    rx.push(frame, 8 + VideoRtpInbox::kMaxNackSequences + 1, 340000);
    EXPECT_TRUE(rx.inbox.take_nack_candidates(360000).empty());
}

TEST(VideoRtpAudit, UnreachableRoundTripIsNotRequested) {
    Receiver rx;
    rx.inbox.observe_rtt_us(250000);
    const Frame frame(1);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    EXPECT_TRUE(rx.inbox.take_nack_candidates(50000).empty());
}

TEST(VideoRtpAudit, LatchHoldsOnePathPerSession) {
    NativeRtpSessionLatch latch;
    // Not authenticated yet: the query is not stable.
    EXPECT_FALSE(latch.resolve(false, false));
    EXPECT_FALSE(latch.latched());
    EXPECT_TRUE(latch.resolve(true, true));
    EXPECT_TRUE(latch.resolve(true, false));
    latch.reset();
    EXPECT_FALSE(latch.latched());
    EXPECT_FALSE(latch.resolve(true, false));
    EXPECT_FALSE(latch.resolve(true, true));
}

TEST(VideoRtpAudit, ArrivalSettlesOverdueHoleWithoutTick) {
    Receiver rx;
    const Frame frame(1);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    rx.push(frame, 4, 2000 + VideoRtpInbox::kMinWaitUs);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 3, 4}));
}

TEST(VideoRtpAudit, MalformedStreakEscalatesOncePerThreshold) {
    Receiver rx;
    const Frame frame(1);
    const std::vector<std::uint8_t> junk(32, 0);
    const auto flood = [&](unsigned count) {
        for (unsigned i = 0; i < count; ++i) rx.inbox.push(junk, 1000 + i, rx.sink);
    };
    flood(VideoRtpInbox::kMalformedEscalateThreshold - 1);
    rx.push(frame, 1, 2000);
    flood(VideoRtpInbox::kMalformedEscalateThreshold - 1);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kNone);
    flood(1);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kMalformedStreak);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kNone);
    flood(VideoRtpInbox::kMalformedEscalateThreshold);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kMalformedStreak);
}

TEST(VideoRtpAudit, PreAnchorExpiryKeepsFreshContinuations) {
    Receiver rx;
    const Frame frame(1);
    rx.push(frame, 2, 100000);
    rx.push(frame, 3, 140000);
    rx.inbox.expire(150000, rx.sink);
    EXPECT_EQ(rx.inbox.diagnostics().pre_anchor_drops, 1U);
    rx.push(frame, 1, 160000);
    rx.push(frame, 2, 161000);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 2, 3}));
}

TEST(VideoRtpAudit, SequenceJumpReanchorsAndAccountsForBufferedArrivals) {
    Receiver rx;
    const Frame frame(1);
    rx.push(frame, 1, 1000);
    rx.push(frame, 3, 2000);
    const auto at_limit = 2 + VideoRtpInbox::kMaxSequenceJump;
    rx.push(Frame(at_limit, 3000, false, 2), at_limit, 3000);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kNone);
    const auto jump = at_limit + 1;
    rx.push(Frame(jump, 3000, false, 3), jump, 4000);
    EXPECT_EQ(rx.inbox.take_recovery(), VideoRtpInbox::Recovery::kSequenceJump);
    EXPECT_EQ(rx.inbox.diagnostics().sequence_jumps, 1U);
    EXPECT_EQ(rx.sequences(), (Sequences{1, 3, at_limit, jump}));
    EXPECT_EQ(rx.inbox.next_sequence(), jump + 1);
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
    const std::vector<std::uint8_t> packet(64, 9);
    const auto last = VideoRtpRetransmitBuffer::kMaxPackets + 4;
    for (std::uint64_t i = 1; i <= last; ++i) buffer.store(i, packet, i, i == 9, i == 10);
    EXPECT_EQ(buffer.size(), VideoRtpRetransmitBuffer::kMaxPackets);
    EXPECT_EQ(buffer.find(4, last), nullptr);
    ASSERT_NE(buffer.find(5, last), nullptr);
    EXPECT_EQ(buffer.find(5, last)->bytes, packet);
    EXPECT_GT(buffer.find(9, last)->priority, buffer.find(10, last)->priority);
    EXPECT_GT(buffer.find(10, last)->priority, buffer.find(11, last)->priority);
    EXPECT_NE(buffer.find(last, last + VideoRtpRetransmitBuffer::kMaxAgeUs), nullptr);
    EXPECT_EQ(buffer.find(last, last + VideoRtpRetransmitBuffer::kMaxAgeUs + 1), nullptr);
}

class PacerHarness {
public:
    explicit PacerHarness(bool enabled = true, std::uint32_t kbps = 50000, std::size_t in_flight = 0) {
        EXPECT_TRUE(pacer.start(
            [this](std::span<const std::uint8_t> packet) {
                std::lock_guard lock(mutex);
                wire.push_back(static_cast<std::uint64_t>((packet[2] << 8) | packet[3]));
                changed.notify_all();
                return MediaPacerSendResult{.accepted = true};
            },
            [this] {
                std::lock_guard lock(mutex);
                return MediaPacerTransportState{.open = writable};
            },
            [](const SentMediaTransportPacket&) {},
            [](const MediaPacerFrameEvent&) {}));
        pacer.set_retransmission_enabled(enabled);
        pacer.update_budget(kbps, 20, in_flight);
    }
    ~PacerHarness() { pacer.stop(); }
    void send(std::vector<std::uint8_t> payload) {
        PacedEncodedVideoFrame frame;
        frame.frame_id = ++frame_id;
        frame.native_rtp = true;
        frame.rate_revision = frame.capture_region_revision = 1;
        frame.codec = 1;
        frame.keyframe = true;
        frame.width = frame.height = 128;
        frame.target_fps = 30;
        frame.target_bitrate_kbps = 20000;
        frame.payload = std::move(payload);
        std::string error;
        ASSERT_TRUE(pacer.submit(std::move(frame), &error)) << error;
    }
    bool wait_wire(std::size_t count) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 2s, [&] { return wire.size() >= count; });
    }
    void set_writable(bool value) {
        { std::lock_guard lock(mutex); writable = value; }
        pacer.notify_writable();
    }
    Sequences sent() { std::lock_guard lock(mutex); return wire; }

    std::mutex mutex;
    std::condition_variable changed;
    Sequences wire;
    bool writable = true;
    std::uint64_t frame_id = 0;
    DesktopMediaSendPacer pacer;
};

TEST(VideoRtpAudit, PacerRepairsWhileIdleWithoutNewSequenceOrFlightDebt) {
    PacerHarness h;
    h.send(annex_b(3000, true));
    ASSERT_TRUE(h.wait_wire(3));
    while (h.pacer.telemetry().active_depth) std::this_thread::sleep_for(1ms);
    const auto before = h.pacer.telemetry();
    const Sequences request{2, 2, 9000};
    h.pacer.request_retransmission(request);
    ASSERT_TRUE(h.wait_wire(4));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(h.sent(), (Sequences{1, 2, 3, 2}));
    const auto after = h.pacer.telemetry();
    EXPECT_EQ(after.retransmitted_packets, 1U);
    EXPECT_EQ(after.retransmit_drops, 1U);
    EXPECT_EQ(after.packets_sent, before.packets_sent);
    EXPECT_EQ(after.in_flight_bytes, before.in_flight_bytes);
}

TEST(VideoRtpAudit, PacerRepairsParameterSetsFirstAndYieldsToControl) {
    PacerHarness h;
    auto data = std::vector<std::uint8_t>{0, 0, 0, 1, 0x67, 0x42, 0, 0x1e, 0xaa, 0, 0, 0, 1, 0x68, 0xce, 6, 0xe2};
    const auto idr = annex_b(3000, true);
    data.insert(data.end(), idr.begin(), idr.end());
    h.send(std::move(data));
    ASSERT_TRUE(h.wait_wire(5));
    h.set_writable(false);
    const Sequences request{4, 2};
    h.pacer.request_retransmission(request);
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(h.sent().size(), 5U);
    h.set_writable(true);
    ASSERT_TRUE(h.wait_wire(7));
    EXPECT_EQ(h.sent(), (Sequences{1, 2, 3, 4, 5, 2, 4}));
}

TEST(VideoRtpAudit, PacerRepairIsNotBlockedByTheDebtItRepairs) {
    PacerHarness h;
    h.send(annex_b(3000, true));
    ASSERT_TRUE(h.wait_wire(3));
    while (h.pacer.telemetry().active_depth) std::this_thread::sleep_for(1ms);
    // Feedback stopped at the hole, so the next frame cannot start.
    h.pacer.update_budget(50000, 20, 64 * 1024 * 1024);
    h.send(annex_b(3000, true));
    std::this_thread::sleep_for(20ms);
    ASSERT_EQ(h.sent().size(), 3U);
    const Sequences request{2};
    h.pacer.request_retransmission(request);
    ASSERT_TRUE(h.wait_wire(4));
    EXPECT_EQ(h.sent().back(), 2U);
}

TEST(VideoRtpAudit, PacerRepairStaysWithinItsShareOfTheRate) {
    PacerHarness h;
    h.send(annex_b(20000, true));
    ASSERT_TRUE(h.wait_wire(15));
    while (h.pacer.telemetry().active_depth) std::this_thread::sleep_for(1ms);
    h.pacer.update_budget(100, 20, 0);
    const auto before = h.sent().size();
    for (std::uint64_t first = 1; first <= 11; first += 5) {
        Sequences request;
        for (std::uint64_t i = 0; i < 5; ++i) request.push_back(first + i);
        h.pacer.request_retransmission(request);
    }
    std::this_thread::sleep_for(50ms);
    EXPECT_GT(h.sent().size(), before);
    EXPECT_LE(h.sent().size() - before, 9U);
    EXPECT_GT(h.pacer.telemetry().retransmit_drops, 0U);
}

TEST(VideoRtpAudit, PacerResetForgetsOldSequencesAndLegacyPeersGetNoCopies) {
    PacerHarness h;
    h.send(annex_b(3000, true));
    ASSERT_TRUE(h.wait_wire(3));
    h.pacer.reset(true);
    const Sequences request{2};
    h.pacer.request_retransmission(request);
    PacerHarness legacy(false);
    legacy.send(annex_b(3000, true));
    ASSERT_TRUE(legacy.wait_wire(3));
    legacy.pacer.request_retransmission(request);
    std::this_thread::sleep_for(30ms);
    EXPECT_EQ(h.sent().size(), 3U);
    EXPECT_EQ(legacy.sent().size(), 3U);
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
