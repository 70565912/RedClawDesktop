#pragma once

#include "redclaw/net/video_frame_transport.h"

#include <functional>
#include <map>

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

private:
    struct Part {
        std::size_t offset;
        std::size_t length;
        std::size_t nal;
        std::uint8_t flags;
        bool fragmented;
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

// One serialized inbox per native track. push() borrows in-order packets and
// copies only overtaking packets. Call expire() on the runtime tick, and reset
// on a new peer. The sink runs synchronously and must consume its span inline.
class VideoRtpInbox {
public:
    using Sink = std::function<void(std::span<const std::uint8_t>, VideoRtpReceipt)>;
    static constexpr std::uint64_t kWaitUs = 50000;
    static constexpr std::size_t kMaxPending = 32;

    void push(
        std::span<const std::uint8_t> packet,
        std::uint64_t arrival_us,
        const Sink& sink);
    void expire(std::uint64_t now_us, const Sink& sink);
    void reset();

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

    std::map<std::uint64_t, Pending> pending_;
    std::uint64_t next_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t feedback_us_ = 0;
    std::uint64_t gap_since_us_ = 0;
};

// One reader per negotiated SSRC. Consume the result before packet/scratch
// expire. A gap invalidates the dependency chain until a fresh random access unit.
class VideoRtpReader {
public:
    bool parse(
        std::span<const std::uint8_t> packet,
        VideoRtpScratch& scratch,
        EncodedVideoFragmentView& fragment);

private:
    EncodedVideoFragmentView metadata_;
    std::uint64_t expected_ = 0;
    std::uint16_t index_ = 0;
    std::uint16_t open_fu_ = 0;
};

}  // namespace redclaw::net
