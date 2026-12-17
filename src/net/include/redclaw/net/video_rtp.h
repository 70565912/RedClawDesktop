#pragma once

#include "redclaw/net/video_frame_transport.h"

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
