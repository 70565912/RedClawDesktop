#pragma once

#include "redclaw/net/video_frame_transport.h"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <vector>

namespace redclaw::net {

// Plan one Annex B access unit without copying its encoded bytes. Serialize
// against the same view on the pacer thread, one bounded SRTP input at a time.
class VideoRtpPlan {
public:
    bool build(
        const EncodedVideoFrameView& frame,
        std::size_t packet_budget,
        EncodedVideoFragmentPlan& plan);
    std::size_t wire_bytes(std::size_t index) const;
    bool serialize(
        const EncodedVideoFrameView& frame,
        std::size_t index,
        std::uint64_t sequence,
        std::vector<std::uint8_t>& packet) const;

    // True when the fragment carries an H.264/HEVC parameter set NAL.
    [[nodiscard]] bool parameter_set_fragment(std::size_t index) const;

private:
    struct Part {
        std::size_t offset;
        std::size_t length;
        std::size_t nal;
        std::uint8_t flags;
        bool fragmented;
        bool parameter_set;
    };
    std::vector<Part> parts_;
    std::uint32_t normalized_bytes_ = 0;
    std::uint8_t codec_ = 0;
};

using VideoRtpScratch = std::array<std::uint8_t, 1204>;

// Authenticated transport evidence is independent of NAL/reference validity.
// Arrival is the original timestamp. Feedback must be monotone in sequence order.
struct VideoRtpReceipt {
    std::uint64_t sequence = 0;
    std::uint64_t rate_revision = 0;
    std::uint64_t arrival_us = 0;
    std::uint64_t feedback_us = 0;
    // The network lost the original and a requested copy filled the hole. Leave
    // it out of transport feedback: the loss still counts once, and the repair
    // delay is not reported as queueing on the path.
    bool repaired = false;
};

// Compare 32-bit 90 kHz RTP timestamps with modular wrap safety.
[[nodiscard]] inline bool rtp_timestamp32_equal(
    std::uint32_t wire_timestamp,
    std::uint64_t timestamp_ms) noexcept {
    return wire_timestamp == static_cast<std::uint32_t>(timestamp_ms * 90ULL);
}

// Bounded sender cache for selective retransmission. Store packets in ascending
// transport sequence order. Not synchronized; the pacer guards it.
class VideoRtpRetransmitBuffer {
public:
    // About 200 ms of full packets at 24 Mbps, at most 600 KiB.
    static constexpr std::size_t kMaxPackets = 512;
    static constexpr std::uint64_t kMaxAgeUs = 500000;

    struct Entry {
        std::uint64_t sequence = 0;
        std::uint64_t sent_us = 0;
        // Parameter sets and keyframe fragments are repaired first.
        std::uint8_t priority = 0;
        std::vector<std::uint8_t> bytes;
    };

    void store(
        std::uint64_t sequence,
        std::span<const std::uint8_t> packet,
        std::uint64_t sent_us,
        bool parameter_set,
        bool keyframe);
    // Borrowed until the next store() or reset(). Null when absent or too old.
    [[nodiscard]] const Entry* find(std::uint64_t sequence, std::uint64_t now_us) const;
    void reset();
    [[nodiscard]] std::size_t size() const { return entries_.size(); }

private:
    std::deque<Entry> entries_;
};

// Cache the last complete SPS/PPS (and HEVC VPS) observed on the receive path.
// A later keyframe that lost its parameter-set fragments can recover without IDR
// when the cached sets still match the stream.
class VideoParameterSetCache {
public:
    void observe_annex_b(std::uint8_t codec, std::span<const std::uint8_t> access_unit);
    // Returns true when out was extended with cached parameter sets.
    bool prepend_if_missing(
        std::uint8_t codec,
        bool keyframe,
        std::vector<std::uint8_t>& access_unit) const;
    void reset();
    [[nodiscard]] bool has_sets(std::uint8_t codec) const;

private:
    std::vector<std::uint8_t> h264_;
    std::vector<std::uint8_t> hevc_;
};

// One serialized inbox per native track. push() borrows in-order packets and
// copies only overtaking packets. Call expire() on the runtime tick, and reset
// on a new peer. The sink runs synchronously and must consume its span inline.
class VideoRtpInbox {
public:
    using Sink = std::function<void(std::span<const std::uint8_t>, VideoRtpReceipt)>;

    // Reorder wait: clamp(max(2 * observed reorder delay, rtt / 2), min, max).
    static constexpr std::uint64_t kMinWaitUs = 50000;
    static constexpr std::uint64_t kMaxWaitUs = 200000;
    static constexpr std::size_t kMaxPending = 128;
    static constexpr std::uint64_t kMaxSequenceJump = 256;
    static constexpr std::uint32_t kMalformedEscalateThreshold = 8;
    static constexpr std::size_t kMaxNackSequences = 8;
    static constexpr std::uint32_t kMaxNackRetries = 2;
    // Let ordinary reordering settle before asking for a copy.
    static constexpr std::uint64_t kNackDelayUs = 10000;

    enum class Recovery { kNone, kMalformedStreak, kSequenceJump };

    struct Diagnostics {
        std::uint64_t wait_us = kMinWaitUs;
        std::uint64_t reorder_delay_us = 0;
        std::uint64_t malformed_total = 0;
        std::uint64_t sequence_jumps = 0;
        std::uint64_t pre_anchor_drops = 0;
        std::uint64_t nack_requests = 0;
        std::uint64_t repaired_packets = 0;
    };

    void push(
        std::span<const std::uint8_t> packet,
        std::uint64_t arrival_us,
        const Sink& sink);
    void expire(std::uint64_t now_us, const Sink& sink);
    void reset();

    void observe_rtt_us(std::uint64_t rtt_us);

    // Missing sequences to request now, ascending. Empty when the holes are too
    // large, the retry budget is spent, or a copy could not arrive before the
    // maximum wait. A requested hole stays open until its response is due. After
    // that expire() advances past it and the reader reports the broken chain.
    [[nodiscard]] std::vector<std::uint64_t> take_nack_candidates(std::uint64_t now_us);

    // Returns and clears the pending reason to require a fresh keyframe.
    [[nodiscard]] Recovery take_recovery();

    [[nodiscard]] Diagnostics diagnostics() const;
    [[nodiscard]] std::uint64_t wait_us() const;
    [[nodiscard]] std::uint64_t next_sequence() const { return next_; }
    [[nodiscard]] bool has_reorder_gap() const { return next_ != 0 && !pending_.empty(); }

private:
    struct Pending {
        std::vector<std::uint8_t> bytes;
        VideoRtpReceipt receipt;
    };
    struct Request {
        std::uint32_t attempts = 0;
        std::uint64_t response_due_us = 0;
    };
    struct SkippedHole {
        std::uint64_t first = 0;
        std::uint64_t end = 0;
        std::uint64_t since_us = 0;
    };

    void deliver(
        std::span<const std::uint8_t> packet,
        VideoRtpReceipt receipt,
        const Sink& sink);
    void drain(const Sink& sink);
    void skip_hole(std::uint64_t to, const Sink& sink);
    void restart_frontier(const Sink& sink);
    void refresh_gap();
    void note_malformed();
    void note_reorder_delay(std::uint64_t delay_us);
    [[nodiscard]] std::uint64_t hole_deadline_us() const;
    [[nodiscard]] bool jump_exceeds_limit(std::uint64_t sequence) const;

    std::map<std::uint64_t, Pending> pending_;
    std::map<std::uint64_t, Request> requests_;
    SkippedHole skipped_;
    std::uint64_t next_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t feedback_us_ = 0;
    std::uint64_t gap_since_us_ = 0;
    std::uint64_t reorder_delay_us_ = 0;
    std::uint64_t rtt_us_ = 0;
    std::uint32_t malformed_streak_ = 0;
    std::uint64_t malformed_total_ = 0;
    std::uint64_t sequence_jumps_ = 0;
    std::uint64_t pre_anchor_drops_ = 0;
    std::uint64_t nack_requests_ = 0;
    std::uint64_t repaired_packets_ = 0;
    Recovery recovery_ = Recovery::kNone;
};

// Latches the negotiated media path for one authenticated session, so RCVF and
// native RTP never mix inside it. resolve() may race between the encode and
// receive threads; the first ready caller wins. Call reset() only after the old
// peer has drained its callbacks.
class NativeRtpSessionLatch {
public:
    // Before ready the track query is not stable. Return it without latching.
    bool resolve(bool ready, bool track_active);
    [[nodiscard]] bool latched() const { return path_.load() != Path::kUnknown; }
    [[nodiscard]] bool native_rtp() const { return path_.load() == Path::kNativeRtp; }
    void reset() { path_.store(Path::kUnknown); }

private:
    enum class Path : std::uint8_t { kUnknown, kDataChannel, kNativeRtp };
    std::atomic<Path> path_{Path::kUnknown};
};

// One reader per negotiated SSRC. Consume the result before packet/scratch
// expire. A gap invalidates the dependency chain until a fresh random access unit.
class VideoRtpReader {
public:
    bool parse(
        std::span<const std::uint8_t> packet,
        VideoRtpScratch& scratch,
        EncodedVideoFragmentView& fragment);

    VideoParameterSetCache& parameter_sets() { return parameter_sets_; }
    const VideoParameterSetCache& parameter_sets() const { return parameter_sets_; }
    void reset();

private:
    EncodedVideoFragmentView metadata_;
    std::uint64_t expected_ = 0;
    std::uint16_t index_ = 0;
    std::uint16_t open_fu_ = 0;
    VideoParameterSetCache parameter_sets_;
};

}  // namespace redclaw::net
