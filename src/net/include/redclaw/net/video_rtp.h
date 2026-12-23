#pragma once

#include "redclaw/net/video_frame_transport.h"

#include <deque>
#include <functional>
#include <map>
#include <optional>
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
};

// Compare 32-bit 90 kHz RTP timestamps with modular wrap safety.
[[nodiscard]] inline bool rtp_timestamp32_equal(
    std::uint32_t wire_timestamp,
    std::uint64_t timestamp_ms) noexcept {
    return wire_timestamp == static_cast<std::uint32_t>(timestamp_ms * 90ULL);
}

// Bounded sender cache for selective retransmission. Callers store every
// accepted native RTP send and look up by 64-bit transport sequence.
class VideoRtpRetransmitBuffer {
public:
    static constexpr std::size_t kMaxPackets = 128;
    static constexpr std::uint64_t kMaxAgeUs = 500000;

    struct Entry {
        std::uint64_t sequence = 0;
        std::uint64_t sent_us = 0;
        bool parameter_set = false;
        bool keyframe_fragment = false;
        std::vector<std::uint8_t> bytes;
    };

    void store(
        std::uint64_t sequence,
        std::span<const std::uint8_t> packet,
        std::uint64_t sent_us,
        bool parameter_set,
        bool keyframe_fragment);
    [[nodiscard]] bool lookup(
        std::uint64_t sequence,
        std::vector<std::uint8_t>& out_packet) const;
    void expire(std::uint64_t now_us);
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

    // Adaptive reorder wait: clamp(max(default, 2·jitter, rtt/2), min, max).
    static constexpr std::uint64_t kMinWaitUs = 50000;
    static constexpr std::uint64_t kMaxWaitUs = 200000;
    static constexpr std::uint64_t kDefaultWaitUs = 50000;
    // Kept as an alias so older call sites and docs keep a stable name.
    static constexpr std::uint64_t kWaitUs = kDefaultWaitUs;
    static constexpr std::size_t kMaxPending = 96;
    static constexpr std::uint64_t kMaxSequenceJump = 256;
    static constexpr std::uint32_t kMalformedEscalateThreshold = 8;
    static constexpr std::size_t kMaxNackSequences = 8;
    static constexpr std::uint32_t kMaxNackRetries = 2;

    struct Diagnostics {
        std::uint64_t wait_us = kDefaultWaitUs;
        std::uint64_t observed_jitter_us = 0;
        std::uint64_t observed_rtt_us = 0;
        std::uint64_t malformed_total = 0;
        std::uint64_t malformed_streak = 0;
        std::uint64_t sequence_jump_resets = 0;
        std::uint64_t pre_anchor_drops = 0;
        std::uint64_t nack_requests = 0;
        bool require_keyframe = false;
        bool frontier_reset = false;
    };

    void push(
        std::span<const std::uint8_t> packet,
        std::uint64_t arrival_us,
        const Sink& sink);
    void expire(std::uint64_t now_us, const Sink& sink);
    void reset();

    // Feed path RTT / jitter samples so wait_us tracks WAN conditions.
    void observe_rtt_us(std::uint64_t rtt_us);
    void observe_jitter_us(std::uint64_t jitter_us);

    // Missing sequences eligible for a bounded NACK. Empty when NACK is not
    // useful yet, the gap is too large, or the retry budget is exhausted.
    [[nodiscard]] std::vector<std::uint64_t> take_nack_candidates(std::uint64_t now_us);

    [[nodiscard]] Diagnostics diagnostics() const;
    void clear_recovery_flags();
    [[nodiscard]] std::uint64_t wait_us() const { return wait_us_; }
    [[nodiscard]] std::uint64_t next_sequence() const { return next_; }
    [[nodiscard]] bool has_reorder_gap() const { return next_ != 0 && !pending_.empty(); }

private:
    struct Pending {
        std::vector<std::uint8_t> bytes;
        VideoRtpReceipt receipt;
    };

    void deliver(
        std::span<const std::uint8_t> packet,
        VideoRtpReceipt receipt,
        const Sink& sink);
    void drain(const Sink& sink);
    void note_malformed();
    void refresh_wait_us();
    [[nodiscard]] bool jump_exceeds_limit(std::uint64_t sequence) const;

    std::map<std::uint64_t, Pending> pending_;
    std::uint64_t next_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t feedback_us_ = 0;
    std::uint64_t gap_since_us_ = 0;
    std::uint64_t wait_us_ = kDefaultWaitUs;
    std::uint64_t observed_jitter_us_ = 0;
    std::uint64_t observed_rtt_us_ = 0;
    std::uint64_t last_arrival_us_ = 0;
    std::uint64_t malformed_total_ = 0;
    std::uint64_t malformed_streak_ = 0;
    std::uint64_t sequence_jump_resets_ = 0;
    std::uint64_t pre_anchor_drops_ = 0;
    std::uint64_t nack_requests_ = 0;
    std::uint64_t nack_gap_since_us_ = 0;
    std::uint32_t nack_retries_ = 0;
    bool require_keyframe_ = false;
    bool frontier_reset_ = false;
};

// Latches the negotiated media path for one authenticated session generation.
// Mixing RCVF and native RTP inside the same generation is forbidden.
class NativeRtpSessionLatch {
public:
    // Returns true when the caller must reset media ingress and force an IDR.
    bool observe(bool track_active, std::uint64_t session_generation);
    [[nodiscard]] bool latched() const { return latched_; }
    [[nodiscard]] bool native_rtp() const { return native_rtp_; }
    [[nodiscard]] std::uint64_t generation() const { return generation_; }
    void reset();

private:
    bool latched_ = false;
    bool native_rtp_ = false;
    std::uint64_t generation_ = 0;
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

// Receiver-side NACK budget before falling back to a full IDR request.
struct VideoRtpNackBudget {
    static constexpr std::uint32_t kMaxRetries = VideoRtpInbox::kMaxNackRetries;
    static constexpr std::uint64_t kMinGapUs = 10000;
    static constexpr std::uint64_t kMaxWaitUs = VideoRtpInbox::kMaxWaitUs;

    std::uint32_t retries = 0;
    std::uint64_t first_gap_us = 0;
    std::uint64_t last_nack_us = 0;
    bool exhausted = false;

    void reset();
    // Returns true when an IDR fallback should fire for this unrecovered gap.
    [[nodiscard]] bool should_fallback_to_idr(std::uint64_t now_us, std::uint64_t wait_us) const;
    void on_nack_sent(std::uint64_t now_us);
    void on_gap_cleared();
};

}  // namespace redclaw::net
