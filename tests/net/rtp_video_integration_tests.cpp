#include "support/auth_pair.h"
#include "redclaw/capture/capture_module.h"
#include "redclaw/net/video_rtp.h"
#include "redclaw/render/render_module.h"
#include <rcp2p/peer.h>

namespace {

TEST(VideoRtp, MissingSequenceCannotDecodeAcrossGapAndNewIdrRecovers) {
    std::vector<std::uint8_t> data(3300, 42);
    data[0] = data[1] = 0;
    data[2] = 1;
    data[3] = 0x65;
    EncodedVideoFrameView frame;
    frame.frame_id = frame.rate_revision = frame.timestamp_ms = 1;
    frame.width = frame.height = 128;
    frame.keyframe = true;
    frame.codec = 1;
    frame.payload = data;
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_EQ(layout.fragment_count, 4);
    VideoRtpReader reader;
    VideoRtpScratch scratch;
    EncodedVideoFragmentView result;
    std::vector<std::uint8_t> packet;
    ASSERT_TRUE(plan.serialize(frame, 0, 65535, packet));
    ASSERT_TRUE(reader.parse(packet, scratch, result));
    ASSERT_TRUE(plan.serialize(frame, 2, 65537, packet));
    EXPECT_FALSE(reader.parse(packet, scratch, result));
    frame.keyframe = false;
    ASSERT_TRUE(plan.serialize(frame, 0, 65539, packet));
    EXPECT_FALSE(reader.parse(packet, scratch, result));
    frame.keyframe = true;
    for (unsigned i = 0; i < layout.fragment_count; ++i) {
        ASSERT_TRUE(plan.serialize(frame, i, 131071 + i, packet));
        EXPECT_TRUE(reader.parse(packet, scratch, result));
    }
    packet.resize(8);
    EXPECT_FALSE(reader.parse(packet, scratch, result));
}

#if defined(RCP2P_VIDEO_TRACK_V1)
TEST(VideoRtp, BothMixedCapabilityDirectionsKeepSctp) {
    for (bool host_video : {false, true}) {
        AuthPair pair(true, true);
        pair.start(host_video, !host_video);
        ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
        EXPECT_FALSE(pair.host.videoTrackActive());
        EXPECT_FALSE(pair.client.videoTrackActive());
        const std::array<std::uint8_t, 1> message{42};
        ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(Kind::kMedia, message));
        ASSERT_TRUE(pair.wait([&] { return pair.client_received == 1; }));
    }
}

void round_trip(bool hevc) {
    using namespace redclaw::capture;
    using namespace redclaw::render;
    const auto codec = hevc ? EncoderCodec::kHevc : EncoderCodec::kH264;
    const auto decoded_codec = hevc ? EncodedVideoCodec::kHevc : EncodedVideoCodec::kH264;
    EncoderConfigProfile profile;
    EncoderExecutionSession encoder;
    std::string error;
    ASSERT_TRUE(build_low_latency_encoder_profile(
        {.width = 320, .height = 180, .fps = 30, .preferred_codec = codec}, &profile, &error)) << error;
    ASSERT_EQ(profile.codec, codec);
    ASSERT_TRUE(encoder.start(profile, {.selected_backend = EncoderBackendType::kSoftware}, &error)) << error;
    CapturedFrame capture;
    capture.width = 320;
    capture.height = 180;
    capture.row_pitch = 1280;
    capture.bgra = true;
    capture.data.resize(1280 * 180);
    for (std::size_t i = 0; i < capture.data.size(); ++i) {
        capture.data[i] = static_cast<std::uint8_t>(i * 17 + i / 1280);
    }
    FfmpegVideoFrameDecoder decoder;
    decoder.force_software_decode();
    std::mutex mutex;
    std::deque<std::vector<std::uint8_t>> packets;
    std::atomic<bool> echoed{false};
    AuthPair pair(true, true);
    pair.client.onDataChannelBinaryMessage([&](auto kind, auto data) {
        if (kind == Kind::kControl) {
            pair.client.sendDataChannelBinaryMessage(kind, data);
        } else if (kind == Kind::kMedia) {
            std::lock_guard lock(mutex);
            packets.emplace_back(data.begin(), data.end());
        }
    });
    pair.host.onDataChannelBinaryMessage([&](auto kind, auto data) {
        if (kind == Kind::kControl && data.size() == 1 && data[0] == 37) echoed = true;
    });
    pair.start(true, true);
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
    ASSERT_TRUE(pair.host.videoTrackActive());
    ASSERT_TRUE(pair.client.videoTrackActive());
    VideoRtpReader reader;
    EncodedVideoFrameReassembler reassembly;
    std::uint64_t sequence = 0;
    for (std::uint64_t id = 1; id <= 3; ++id) {
        capture.data[id * 256] ^= 127;
        EncodedFramePacket encoded;
        ASSERT_TRUE(encoder.encode_bgra_frame(capture, id * 33, &encoded, &error)) << error;
        EncodedVideoFrameView view;
        view.frame_id = id;
        view.rate_revision = 3;
        view.capture_region_revision = 7;
        view.codec = hevc ? 2 : 1;
        view.width = capture.width;
        view.height = capture.height;
        view.keyframe = encoded.keyframe;
        view.timestamp_ms = encoded.timestamp_ms;
        view.payload = encoded.payload;
        VideoRtpPlan plan;
        EncodedVideoFragmentPlan layout;
        ASSERT_TRUE(plan.build(view, 1024, layout));
        if (id == 1) ASSERT_GT(layout.fragment_count, 2);
        std::vector<std::uint8_t> packet;
        std::size_t total = 0;
        echoed = false;
        for (unsigned i = 0; i < layout.fragment_count; ++i) {
            ASSERT_TRUE(plan.serialize(view, i, ++sequence, packet));
            EXPECT_EQ(packet.size(), plan.wire_bytes(i));
            total += packet.size();
            ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(Kind::kMedia, packet, &error)) << error;
            if (!i) {
                const std::array<std::uint8_t, 1> ping{37};
                ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(Kind::kControl, ping));
            }
        }
        EXPECT_EQ(total, layout.wire_bytes);
        ASSERT_TRUE(pair.wait([&] {
            std::lock_guard lock(mutex);
            return echoed && packets.size() == layout.fragment_count;
        })) << "control=" << echoed.load() << " packets=" << packets.size() << "/" << layout.fragment_count;
        std::lock_guard lock(mutex);
        EncodedVideoReassemblyResult result;
        for (const auto& received : packets) {
            VideoRtpScratch scratch;
            EncodedVideoFragmentView fragment;
            ASSERT_TRUE(reader.parse(received, scratch, fragment));
            result = reassembly.push(fragment, id * 33);
        }
        packets.clear();
        ASSERT_EQ(result.status, EncodedVideoReassemblyStatus::kComplete);
        const auto& frame = result.frame;
        EXPECT_EQ(frame.frame_id, id);
        EXPECT_EQ(frame.capture_region_revision, 7);
        EXPECT_EQ(frame.rate_revision, 3);
        DecodedVideoFrame pixels;
        bool ready = false;
        ASSERT_TRUE(decoder.decode_frame_view(decoded_codec, frame.width, frame.height, frame.timestamp_ms,
            frame.keyframe, frame.payload.data(), frame.payload.size(), &ready, &pixels, &error)) << error;
        ASSERT_TRUE(ready);
        EXPECT_EQ(pixels.width, capture.width);
        EXPECT_EQ(pixels.height, capture.height);
    }
}

TEST(VideoRtp, AuthenticatedH264WithReliableControl) {
    round_trip(false);
}

TEST(VideoRtp, AuthenticatedHevcWithReliableControl) {
    round_trip(true);
}
#endif

}  // namespace
