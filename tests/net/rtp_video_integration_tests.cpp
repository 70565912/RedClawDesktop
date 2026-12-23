#include "support/auth_pair.h"
#include "redclaw/capture/capture_module.h"
#include "redclaw/net/video_rtp.h"
#include "redclaw/net/desktop_egress.h"
#include "redclaw/render/render_module.h"
#include <rcp2p/peer.h>
#include "redclaw/service/dht_rendezvous.h"
#include <iostream>


namespace {

TEST(VideoRtp, Incident135145ReordersWithin43MsAndOnlyReportsActualHoles) {
    std::vector<std::uint8_t> data(2500, 42);
    data[0] = data[1] = 0;
    data[2] = 1;
    data[3] = 0x41;
    EncodedVideoFrameView frame;
    frame.frame_id = 191127;
    frame.timestamp_ms = 3000;
    frame.rate_revision = 5;
    frame.width = 1680;
    frame.height = 1050;
    frame.codec = 1;
    frame.payload = data;
    VideoRtpPlan plan;
    EncodedVideoFragmentPlan layout;
    ASSERT_TRUE(plan.build(frame, 1024, layout));
    ASSERT_EQ(layout.fragment_count, 3U);
    VideoRtpInbox inbox;
    VideoRtpReader reader;
    VideoRtpScratch scratch;
    MediaTransportFeedbackRecorder feedback;
    MediaTransportEstimator estimator;
    std::vector<std::uint8_t> packet;
    unsigned decoded_fragments = 0;
    unsigned rejected = 0;
    const VideoRtpInbox::Sink receive = [&](auto bytes, VideoRtpReceipt receipt) {
        ASSERT_TRUE(feedback.record(receipt.sequence, receipt.feedback_us, receipt.rate_revision, true));
        EncodedVideoFragmentView fragment;
        if (reader.parse(bytes, scratch, fragment)) {
            EXPECT_EQ(fragment.transport_sequence, receipt.sequence);
            ++decoded_fragments;
        } else {
            ++rejected;
        }
    };
    for (unsigned i = 0; i < 10; ++i) {
        ASSERT_TRUE(estimator.record_sent({65535 + i, frame.frame_id, 1000000 + i * 5000, 5, 1024}));
    }
    const auto send = [&](unsigned offset, std::uint64_t arrival_us) {
        ASSERT_TRUE(plan.serialize(frame, offset % 3, 65535 + offset, packet));
        inbox.push(packet, arrival_us, receive);
    };
    send(0, 2000000);
    send(2, 2001000);
    send(2, 2002000);
    EXPECT_EQ(decoded_fragments, 1U);
    send(1, 2044000);
    EXPECT_EQ(decoded_fragments, 3U);
    EXPECT_EQ(rejected, 0U);

    ++frame.frame_id;
    send(3, 2050000);
    // Drop one real packet. All subsequent received P fragments must
    // retire service debt even while the parser waits for an IDR.
    send(5, 2051000);
    // The 43 ms reorder above widened the wait for this path.
    EXPECT_GT(inbox.wait_us(), 80000U);
    const auto overdue = 2051000 + inbox.wait_us();
    inbox.expire(overdue - 1, receive);
    EXPECT_EQ(rejected, 0U);
    inbox.expire(overdue, receive);
    EXPECT_EQ(rejected, 1U);
    send(4, overdue + 1000);
    ++frame.frame_id;
    send(6, overdue + 2000);
    send(7, overdue + 3000);
    send(8, overdue + 4000);
    EXPECT_EQ(rejected, 4U);
    frame.keyframe = true;
    ++frame.frame_id;
    send(9, overdue + 5000);
    EXPECT_EQ(decoded_fragments, 5U);
    const auto batch = feedback.take_feedback(2300000);
    ASSERT_TRUE(batch);
    ASSERT_EQ(batch->arrivals.size(), 9U);
    ASSERT_TRUE(estimator.apply_feedback(*batch, 1130000, 5));
    const auto result = estimator.snapshot(1130000, 10);
    EXPECT_EQ(result.acknowledged_packets, 9U);
    EXPECT_EQ(result.lost_packets, 1U);
}

TEST(VideoRtp, ReorderBufferIsBoundedAndDiscardsUntrustedAndRetiredSequences) {
    constexpr auto kLast = static_cast<unsigned>(VideoRtpInbox::kMaxPending) + 2;
    std::vector<std::uint8_t> data((kLast + 3) * 1024, 40);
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
    ASSERT_GT(layout.fragment_count, kLast + 2);
    VideoRtpInbox inbox;
    std::vector<std::uint8_t> packet;
    std::vector<std::uint64_t> sequences;
    const VideoRtpInbox::Sink sink = [&](auto, VideoRtpReceipt r) {
        sequences.push_back(r.sequence);
    };
    ASSERT_TRUE(plan.serialize(frame, 0, 1, packet));
    packet[3] ^= 1;
    inbox.push(packet, 1, sink);
    EXPECT_TRUE(sequences.empty());
    packet[3] ^= 1;
    inbox.push(packet, 2, sink);
    for (unsigned i = 2; i <= kLast; ++i) {
        ASSERT_TRUE(plan.serialize(frame, i, i + 1, packet));
        inbox.push(packet, 3 + i, sink);
    }
    // Packet 1, then everything after the hole once the buffer fills.
    ASSERT_EQ(sequences.size(), kLast);
    EXPECT_EQ(sequences[1], 3U);
    EXPECT_EQ(sequences.back(), kLast + 1);
    // A buffered packet beyond a new hole must not survive a reset.
    ASSERT_TRUE(plan.serialize(frame, kLast + 2, kLast + 3, packet));
    inbox.push(packet, 2000, sink);
    ASSERT_TRUE(inbox.has_reorder_gap());
    inbox.reset();
    inbox.expire(400000, sink);
    EXPECT_EQ(sequences.back(), kLast + 1);
    sequences.clear();
    for (auto index : {1U, 0U, 2U}) {
        ASSERT_TRUE(plan.serialize(frame, index, index + 1, packet));
        inbox.push(packet, 410000 + sequences.size(), sink);
    }
    EXPECT_EQ(sequences, (std::vector<std::uint64_t>{1, 2, 3}));
    inbox.reset();
    sequences.clear();
    ASSERT_TRUE(plan.serialize(frame, 1, 2, packet));
    inbox.push(packet, 500000, sink);
    ASSERT_TRUE(plan.serialize(frame, 2, 3, packet));
    inbox.push(packet, 530000, sink);
    // Only the continuation that waited a full interval is dropped.
    inbox.expire(500000 + inbox.wait_us(), sink);
    ASSERT_TRUE(plan.serialize(frame, 0, 1, packet));
    inbox.push(packet, 500001 + inbox.wait_us(), sink);
    EXPECT_EQ(sequences, (std::vector<std::uint64_t>{1}));
    ASSERT_TRUE(plan.serialize(frame, 1, 2, packet));
    inbox.push(packet, 500002 + inbox.wait_us(), sink);
    EXPECT_EQ(sequences, (std::vector<std::uint64_t>{1, 2, 3}));
}

TEST(VideoRtp, Incident135145ContinuationDoesNotEstablishNewRateRevision) {
    MediaTransportEstimator estimator;
    for (unsigned i = 101; i <= 105; ++i) {
        ASSERT_TRUE(estimator.record_sent({i, i == 105 ? 2ULL : 1ULL, 1000000 + i, 6, 1024}));
    }
    MediaTransportFeedbackBatch old;
    old.feedback_id = 1;
    old.observed_rate_revision = 5;
    old.arrivals = {{102, 1100100}, {103, 1100200}, {104, 1100300}};
    EXPECT_FALSE(estimator.apply_feedback(old, 1120000, 6));
    EXPECT_EQ(estimator.snapshot(1120000, 50).in_flight_bytes, 5120U);
    MediaTransportFeedbackBatch current;
    current.feedback_id = 2;
    current.observed_rate_revision = 6;
    current.arrivals = {{105, 1100400}};
    EXPECT_TRUE(estimator.apply_feedback(current, 1130000, 6));
    const auto result = estimator.snapshot(1130000, 50);
    EXPECT_EQ(result.lost_packets, 1U);
    EXPECT_EQ(result.acknowledged_packets, 4U);
    EXPECT_EQ(result.acknowledged_batch_bytes, 1024U);
    EXPECT_FALSE(result.delivery_rate_valid);
    EXPECT_EQ(result.in_flight_bytes, 0U);
}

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
TEST(VideoRtp, DirectDhtBudgetWithReflexiveCandidate) {
    using namespace redclaw::service;
    for (bool video : {false, true}) {
        AuthPair pair(true, true);
        unsigned observed = 0;
        pair.inspect_description = [&](const AuthPair::Event& event) {
            DhtSignalSnapshot snapshot;
            snapshot.role = event.offer ? "host" : "controller";
            snapshot.description_type = event.offer ? "offer" : "answer";
            snapshot.description_sdp = event.value;
            snapshot.publisher_instance_id = "be7ec4f789c35826a394dcc7da12c217";
            snapshot.generation = 2;
            snapshot.connection_request_tag = "42bd16e5fbce908a";
            if (!event.offer) snapshot.answered_description_tag = "8a53d3cb0032197b";
            snapshot.candidates_complete = true;
            auto base = estimate_dht_encrypted_blob_bytes(snapshot);
            ASSERT_TRUE(base);
            const std::string mid = video ? "v" : "0";
            const std::vector<std::string> candidates{
                mid + "\tcandidate:2 1 UDP 1694498815 203.0.113.197 52801 typ srflx raddr 10.17.2.7 rport 55000",
                mid + "\tcandidate:1 1 UDP 2122260223 10.17.2.7 55000 typ host"};
            const auto plan = plan_dht_initial_snapshot(snapshot, candidates);
            ASSERT_TRUE(plan);
            snapshot.candidate_lines = {candidates.front()};
            auto size = estimate_dht_encrypted_blob_bytes(snapshot);
            ASSERT_TRUE(size);
            std::cout << "video=" << video << " " << snapshot.description_type
                      << " sdp=" << event.value.size() << " record=" << *base
                      << " with_srflx=" << *size << " candidates=" << plan->candidate_lines.size() << '\n';
            if (!plan->candidate_lines.empty()) {
                EXPECT_EQ(plan->candidate_lines.front(), candidates.front());
            }
            EXPECT_LE(*size, kDirectDhtEncryptedBlobBudgetBytes);
            EXPECT_FALSE(plan->candidate_lines.empty());
            ++observed;
        };
        pair.start(video, video);
        ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
        EXPECT_EQ(observed, 2U);
    }
}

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
    const bool request_video = redclaw::net::desktop_video_track_enabled();
    ASSERT_TRUE(request_video);
    pair.start(request_video, request_video);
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

TEST(VideoRtp, SelectiveRetransmissionCrossesAuthenticatedSrtp) {
    AuthPair pair(true, true);
    std::mutex mutex;
    VideoRtpInbox inbox;
    std::vector<VideoRtpReceipt> receipts;
    std::vector<std::uint64_t> requested;
    unsigned arrivals = 0;
    const VideoRtpInbox::Sink sink = [&](auto, VideoRtpReceipt receipt) { receipts.push_back(receipt); };
    pair.client.onDataChannelBinaryMessage([&](auto kind, auto data) {
        if (kind != Kind::kMedia) return;
        std::lock_guard lock(mutex);
        ++arrivals;
        inbox.push(data, media_trace_now_us(), sink);
    });
    pair.start(true, true);
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
    ASSERT_TRUE(pair.host.videoTrackActive());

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
    VideoRtpRetransmitBuffer sent;
    std::vector<std::uint8_t> packet;
    for (unsigned i = 0; i < layout.fragment_count; ++i) {
        ASSERT_TRUE(plan.serialize(frame, i, i + 1, packet));
        sent.store(i + 1, packet, media_trace_now_us(), false, true);
        // Sequence 2 never reaches the wire. A drop after SRTP accepted it would
        // instead make the replay guard reject the copy.
        if (i != 1) {
            ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(Kind::kMedia, packet));
        }
    }
    const auto send_copy = [&] {
        const auto* copy = sent.find(2, media_trace_now_us());
        return copy && pair.host.sendDataChannelBinaryMessage(Kind::kMedia, copy->bytes);
    };
    // Answer inside the same poll, before the hole can expire.
    bool copied = false;
    ASSERT_TRUE(pair.wait([&] {
        std::lock_guard lock(mutex);
        requested = inbox.take_nack_candidates(media_trace_now_us());
        if (!requested.empty()) copied = send_copy();
        return !requested.empty();
    }));
    EXPECT_EQ(requested, (std::vector<std::uint64_t>{2}));
    ASSERT_TRUE(copied);
    ASSERT_TRUE(pair.wait([&] { std::lock_guard lock(mutex); return receipts.size() == 4; }));
    {
        std::lock_guard lock(mutex);
        for (unsigned i = 0; i < 4; ++i) {
            EXPECT_EQ(receipts[i].sequence, i + 1);
            EXPECT_EQ(receipts[i].repaired, i == 1);
        }
        EXPECT_EQ(arrivals, 4U);
    }
    // The sender may protect one sequence twice. The receiver must drop it.
    ASSERT_TRUE(send_copy());
    ASSERT_TRUE(plan.serialize(frame, 0, 5, packet));
    ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(Kind::kMedia, packet));
    ASSERT_TRUE(pair.wait([&] { std::lock_guard lock(mutex); return receipts.size() == 5; }));
    std::lock_guard lock(mutex);
    EXPECT_EQ(arrivals, 5U);
}

TEST(VideoRtp, AuthenticatedH264WithReliableControl) {
    round_trip(false);
}

TEST(VideoRtp, AuthenticatedHevcWithReliableControl) {
    round_trip(true);
}
#endif

}  // namespace
