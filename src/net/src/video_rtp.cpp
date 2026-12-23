#include "redclaw/net/video_rtp.h"

#include <algorithm>
#include <cstring>

namespace redclaw::net {
namespace {

constexpr std::uint32_t kSsrc = 0x52435631;
constexpr std::size_t kMaxAccessUnit = 16 * 1024 * 1024;
constexpr std::size_t kFirstHeader = 76;
constexpr std::size_t kMaxPacket = 1200;

using Bytes = std::span<const std::uint8_t>;

void put(std::vector<std::uint8_t>& out, std::uint64_t value, unsigned length) {
    while (length) {
        --length;
        out.push_back(static_cast<std::uint8_t>(value >> (length * 8)));
    }
}

template<class T = std::uint32_t>
T get(Bytes in, std::size_t offset, unsigned length) {
    T value = 0;
    for (unsigned i = 0; i < length; ++i) {
        value = static_cast<T>((value << 8) | in[offset + i]);
    }
    return value;
}

std::size_t prefix(Bytes data, std::size_t start) {
    for (auto i = start; i + 2 < data.size(); ++i) {
        if (!data[i] && !data[i + 1] && data[i + 2] == 1) return i;
    }
    return data.size();
}

unsigned nal_type(std::uint8_t header, bool hevc) {
    return hevc ? (header >> 1) & 63 : header & 31;
}

bool valid_nal(unsigned type, bool hevc) {
    return hevc ? type < 48 : type > 0 && type < 24;
}

bool valid_rect(std::uint32_t size, std::uint32_t pos, std::uint32_t span) {
    return size && size <= 65535 && pos < size && span && span <= size - pos;
}

bool is_parameter_set(unsigned type, bool hevc) {
    if (hevc) {
        return type == 32 || type == 33 || type == 34;
    }
    return type == 7 || type == 8;
}

void append_start_code(std::vector<std::uint8_t>& out) {
    out.push_back(0);
    out.push_back(0);
    out.push_back(0);
    out.push_back(1);
}

bool access_unit_has_parameter_set(std::uint8_t codec, Bytes data) {
    const bool hevc = codec == 2;
    auto pos = prefix(data, 0);
    while (pos < data.size()) {
        const auto nal = pos + 3;
        pos = prefix(data, nal);
        if (nal >= data.size()) break;
        if (is_parameter_set(nal_type(data[nal], hevc), hevc)) {
            return true;
        }
    }
    return false;
}

void extract_parameter_sets(
    std::uint8_t codec,
    Bytes data,
    std::vector<std::uint8_t>& out) {
    out.clear();
    const bool hevc = codec == 2;
    auto pos = prefix(data, 0);
    while (pos < data.size()) {
        const auto nal = pos + 3;
        pos = prefix(data, nal);
        auto end = pos;
        while (end > nal && !data[end - 1]) --end;
        if (end <= nal) continue;
        if (!is_parameter_set(nal_type(data[nal], hevc), hevc)) continue;
        append_start_code(out);
        out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(nal),
            data.begin() + static_cast<std::ptrdiff_t>(end));
    }
}

}  // namespace

bool VideoRtpPlan::build(
    const EncodedVideoFrameView& frame,
    std::size_t packet_budget,
    EncodedVideoFragmentPlan& plan) {
    parts_.clear();
    normalized_bytes_ = 0;
    plan = {};
    codec_ = frame.codec;
    const auto data = frame.payload;
    const auto limit = std::min(kMaxPacket, packet_budget);
    if ((codec_ != 1 && codec_ != 2) || data.empty() || data.size() > kMaxAccessUnit
        || !frame.rate_revision || !frame.capture_region_revision || limit < kFirstHeader + 4
        || !valid_rect(frame.width, frame.content_rect_x,
            frame.content_rect_width ? frame.content_rect_width : frame.width)
        || !valid_rect(frame.height, frame.content_rect_y,
            frame.content_rect_height ? frame.content_rect_height : frame.height)) return false;

    const bool hevc = codec_ == 2;
    auto pos = prefix(data, 0);
    if (pos == data.size() || std::any_of(data.begin(), data.begin() + pos, [](auto b) { return b != 0; })) {
        return false;
    }
    // RFC 6184 non-interleaved mode and RFC 7798 without DONL. Preserve
    // parameter sets, SEI and every slice, normalizing Annex B start codes.
    while (pos < data.size()) {
        const auto nal = pos + 3;
        pos = prefix(data, nal);
        auto end = pos;
        while (end > nal && !data[end - 1]) --end;
        if (end <= nal + codec_ || (data[nal] & 128) || !valid_nal(nal_type(data[nal], hevc), hevc)
            || (hevc && !(data[nal + 1] & 7))) return false;
        const bool parameter_set = is_parameter_set(nal_type(data[nal], hevc), hevc);
        normalized_bytes_ += static_cast<std::uint32_t>(4 + end - nal);
        if (normalized_bytes_ > kMaxAccessUnit) return false;
        const bool split = end - nal > limit - (parts_.empty() ? kFirstHeader : 12);
        auto offset = nal + (split ? codec_ : 0);
        while (offset < end) {
            if (parts_.size() >= 65535) return false;
            const auto header = (parts_.empty() ? kFirstHeader : 12) + (split ? codec_ + 1 : 0);
            const auto length = std::min(limit - header, end - offset);
            const auto flags = (offset == nal + codec_ ? 128 : 0) | (offset + length == end ? 64 : 0);
            parts_.push_back({offset, length, nal, static_cast<std::uint8_t>(flags), split, parameter_set});
            plan.wire_bytes += header + length;
            offset += length;
        }
    }
    plan.fragment_count = static_cast<std::uint16_t>(parts_.size());
    return !parts_.empty();
}

std::size_t VideoRtpPlan::wire_bytes(std::size_t index) const {
    if (index >= parts_.size()) return 0;
    const auto& part = parts_[index];
    return (index ? 12 : kFirstHeader) + part.length + (part.fragmented ? codec_ + 1 : 0);
}

bool VideoRtpPlan::parameter_set_fragment(std::size_t index) const {
    return index < parts_.size() && parts_[index].parameter_set;
}

bool VideoRtpPlan::serialize(
    const EncodedVideoFrameView& frame,
    std::size_t index,
    std::uint64_t sequence,
    std::vector<std::uint8_t>& packet) const {
    if (index >= parts_.size() || !sequence || codec_ != frame.codec) return false;
    const auto& part = parts_[index];
    if (part.offset + part.length > frame.payload.size()) return false;
    const bool hevc = codec_ == 2;
    packet.clear();
    packet.reserve(wire_bytes(index));
    packet.push_back(index ? 0x80 : 0x90);
    packet.push_back(static_cast<std::uint8_t>((hevc ? 98 : 96) | (index + 1 == parts_.size() ? 128 : 0)));
    put(packet, sequence, 2);
    put(packet, frame.timestamp_ms * 90, 4);
    put(packet, kSsrc, 4);
    if (!index) {
        // The negotiated RTP extension carries desktop metadata only once
        // per access unit. Keep the full transport sequence for feedback.
        put(packet, 0x5243, 2);
        put(packet, 15, 2);
        packet.push_back(1);
        packet.push_back(frame.keyframe ? 1 : 0);
        put(packet, parts_.size(), 2);
        put(packet, normalized_bytes_, 4);
        put(packet, sequence, 8);
        put(packet, frame.frame_id, 8);
        put(packet, frame.rate_revision, 8);
        put(packet, frame.capture_region_revision, 8);
        put(packet, frame.timestamp_ms, 8);
        put(packet, frame.width, 2);
        put(packet, frame.height, 2);
        put(packet, frame.content_rect_x, 2);
        put(packet, frame.content_rect_y, 2);
        put(packet, frame.content_rect_width ? frame.content_rect_width : frame.width, 2);
        put(packet, frame.content_rect_height ? frame.content_rect_height : frame.height, 2);
    }
    if (part.fragmented) {
        const auto first = frame.payload[part.nal];
        packet.push_back(static_cast<std::uint8_t>(hevc ? (first & 0x81) | 98 : (first & 0xe0) | 28));
        if (hevc) packet.push_back(frame.payload[part.nal + 1]);
        packet.push_back(static_cast<std::uint8_t>(part.flags | nal_type(first, hevc)));
    }
    const auto body = frame.payload.subspan(part.offset, part.length);
    packet.insert(packet.end(), body.begin(), body.end());
    return true;
}

void VideoRtpRetransmitBuffer::store(
    std::uint64_t sequence,
    Bytes packet,
    std::uint64_t sent_us,
    bool parameter_set,
    bool keyframe_fragment) {
    if (!sequence || packet.empty() || packet.size() > kMaxPacket || !sent_us) {
        return;
    }
    expire(sent_us);
    for (auto& entry : entries_) {
        if (entry.sequence == sequence) {
            entry.sent_us = sent_us;
            entry.parameter_set = parameter_set;
            entry.keyframe_fragment = keyframe_fragment;
            entry.bytes.assign(packet.begin(), packet.end());
            return;
        }
    }
    while (entries_.size() >= kMaxPackets) {
        entries_.pop_front();
    }
    entries_.push_back({
        .sequence = sequence,
        .sent_us = sent_us,
        .parameter_set = parameter_set,
        .keyframe_fragment = keyframe_fragment,
        .bytes = {packet.begin(), packet.end()},
    });
}

bool VideoRtpRetransmitBuffer::lookup(
    std::uint64_t sequence,
    std::vector<std::uint8_t>& out_packet) const {
    for (const auto& entry : entries_) {
        if (entry.sequence != sequence) continue;
        out_packet = entry.bytes;
        return true;
    }
    return false;
}

void VideoRtpRetransmitBuffer::expire(std::uint64_t now_us) {
    while (!entries_.empty()) {
        const auto& front = entries_.front();
        if (now_us >= front.sent_us && now_us - front.sent_us <= kMaxAgeUs) {
            break;
        }
        entries_.pop_front();
    }
}

void VideoRtpRetransmitBuffer::reset() {
    entries_.clear();
}

void VideoParameterSetCache::observe_annex_b(std::uint8_t codec, Bytes access_unit) {
    if (codec != 1 && codec != 2) return;
    std::vector<std::uint8_t> sets;
    extract_parameter_sets(codec, access_unit, sets);
    if (sets.empty()) return;
    if (codec == 1) {
        h264_ = std::move(sets);
    } else {
        hevc_ = std::move(sets);
    }
}

bool VideoParameterSetCache::prepend_if_missing(
    std::uint8_t codec,
    bool keyframe,
    std::vector<std::uint8_t>& access_unit) const {
    if (!keyframe || (codec != 1 && codec != 2)) return false;
    const auto& cached = codec == 1 ? h264_ : hevc_;
    if (cached.empty() || access_unit_has_parameter_set(codec, access_unit)) {
        return false;
    }
    std::vector<std::uint8_t> merged;
    merged.reserve(cached.size() + access_unit.size());
    merged.insert(merged.end(), cached.begin(), cached.end());
    merged.insert(merged.end(), access_unit.begin(), access_unit.end());
    access_unit = std::move(merged);
    return true;
}

void VideoParameterSetCache::reset() {
    h264_.clear();
    hevc_.clear();
}

bool VideoParameterSetCache::has_sets(std::uint8_t codec) const {
    return codec == 1 ? !h264_.empty() : codec == 2 && !hevc_.empty();
}

void VideoRtpInbox::reset() {
    pending_.clear();
    next_ = 0;
    revision_ = 0;
    feedback_us_ = 0;
    gap_since_us_ = 0;
    last_arrival_us_ = 0;
    malformed_streak_ = 0;
    nack_gap_since_us_ = 0;
    nack_retries_ = 0;
    // Keep adaptive observations and cumulative counters across a soft reset
    // of the frontier; a full peer change clears them through Diagnostics use.
}

void VideoRtpInbox::clear_recovery_flags() {
    require_keyframe_ = false;
    frontier_reset_ = false;
}

VideoRtpInbox::Diagnostics VideoRtpInbox::diagnostics() const {
    return {
        .wait_us = wait_us_,
        .observed_jitter_us = observed_jitter_us_,
        .observed_rtt_us = observed_rtt_us_,
        .malformed_total = malformed_total_,
        .malformed_streak = malformed_streak_,
        .sequence_jump_resets = sequence_jump_resets_,
        .pre_anchor_drops = pre_anchor_drops_,
        .nack_requests = nack_requests_,
        .require_keyframe = require_keyframe_,
        .frontier_reset = frontier_reset_,
    };
}

void VideoRtpInbox::refresh_wait_us() {
    const auto from_jitter = observed_jitter_us_ * 2;
    const auto from_rtt = observed_rtt_us_ / 2;
    auto wait = std::max({kDefaultWaitUs, from_jitter, from_rtt});
    wait = std::clamp(wait, kMinWaitUs, kMaxWaitUs);
    wait_us_ = wait;
}

void VideoRtpInbox::observe_rtt_us(std::uint64_t rtt_us) {
    if (!rtt_us) return;
    observed_rtt_us_ = rtt_us;
    refresh_wait_us();
}

void VideoRtpInbox::observe_jitter_us(std::uint64_t jitter_us) {
    observed_jitter_us_ = jitter_us;
    refresh_wait_us();
}

void VideoRtpInbox::note_malformed() {
    ++malformed_total_;
    ++malformed_streak_;
    if (malformed_streak_ >= kMalformedEscalateThreshold) {
        require_keyframe_ = true;
    }
}

bool VideoRtpInbox::jump_exceeds_limit(std::uint64_t sequence) const {
    if (!next_ || sequence <= next_) return false;
    return sequence - next_ > kMaxSequenceJump;
}

void VideoRtpInbox::deliver(
    Bytes packet,
    VideoRtpReceipt receipt,
    const Sink& sink) {
    next_ = receipt.sequence + 1;
    if (receipt.rate_revision) {
        revision_ = receipt.rate_revision;
    }
    // Continuations carry only a 16-bit sequence. A lost first fragment
    // cannot establish a *new* revision. Keep the last observed one instead.
    receipt.rate_revision = revision_;
    feedback_us_ = std::max(feedback_us_, receipt.arrival_us);
    receipt.feedback_us = feedback_us_;
    sink(packet, receipt);
    if (pending_.empty()) {
        nack_gap_since_us_ = 0;
        nack_retries_ = 0;
    }
}

void VideoRtpInbox::drain(const Sink& sink) {
    while (!pending_.empty() && pending_.begin()->first == next_) {
        auto node = pending_.extract(pending_.begin());
        deliver(node.mapped().bytes, node.mapped().receipt, sink);
    }
    gap_since_us_ = 0;
    for (const auto& entry : pending_) {
        const auto arrival = entry.second.receipt.arrival_us;
        if (!gap_since_us_ || arrival < gap_since_us_) {
            gap_since_us_ = arrival;
        }
    }
    if (pending_.empty()) {
        nack_gap_since_us_ = 0;
        nack_retries_ = 0;
    }
}

void VideoRtpInbox::expire(std::uint64_t now_us, const Sink& sink) {
    if (!next_ && gap_since_us_ && now_us >= gap_since_us_ && now_us - gap_since_us_ >= wait_us_) {
        // Pre-anchor: drop only stale unattributable continuations. Keep any
        // packet that arrived inside the current wait window so a late first
        // fragment can still rematerialize the access unit.
        for (auto it = pending_.begin(); it != pending_.end();) {
            const auto arrival = it->second.receipt.arrival_us;
            if (now_us >= arrival && now_us - arrival >= wait_us_) {
                it = pending_.erase(it);
                ++pre_anchor_drops_;
            } else {
                ++it;
            }
        }
        gap_since_us_ = 0;
        for (const auto& entry : pending_) {
            const auto arrival = entry.second.receipt.arrival_us;
            if (!gap_since_us_ || arrival < gap_since_us_) {
                gap_since_us_ = arrival;
            }
        }
        return;
    }
    while (gap_since_us_ && now_us >= gap_since_us_ && now_us - gap_since_us_ >= wait_us_) {
        // Retry budget exhausted or wait elapsed: declare the hole lost and
        // advance. Isolated holes must not vote congestion; that stays with
        // matched feedback on the control path.
        next_ = pending_.begin()->first;
        nack_retries_ = kMaxNackRetries;
        drain(sink);
    }
}

std::vector<std::uint64_t> VideoRtpInbox::take_nack_candidates(std::uint64_t now_us) {
    std::vector<std::uint64_t> missing;
    if (!next_ || pending_.empty() || nack_retries_ >= kMaxNackRetries) {
        return missing;
    }
    const auto first = pending_.begin()->first;
    if (first <= next_) {
        return missing;
    }
    const auto gap = first - next_;
    if (gap > kMaxNackSequences) {
        // Too large for selective recovery; leave the hole for IDR fallback.
        return missing;
    }
    if (!nack_gap_since_us_) {
        nack_gap_since_us_ = gap_since_us_ ? gap_since_us_ : now_us;
    }
    const auto nack_delay = std::min<std::uint64_t>(wait_us_ / 4, 15000);
    if (now_us < nack_gap_since_us_ || now_us - nack_gap_since_us_ < nack_delay) {
        return missing;
    }
    missing.reserve(static_cast<std::size_t>(gap));
    for (std::uint64_t sequence = next_; sequence < first; ++sequence) {
        missing.push_back(sequence);
    }
    ++nack_retries_;
    ++nack_requests_;
    nack_gap_since_us_ = now_us;
    return missing;
}

void VideoRtpInbox::push(
    Bytes packet,
    std::uint64_t arrival_us,
    const Sink& sink) {
    if (!arrival_us || packet.size() <= 12 || packet.size() > kMaxPacket
        || get(packet, 8, 4) != kSsrc || (packet[0] != 0x90 && packet[0] != 0x80)
        || ((packet[1] & 127) != 96 && (packet[1] & 127) != 98)) {
        note_malformed();
        return;
    }
    // Inline expire under the receive lock so gap timeouts never depend on a
    // contended try_lock tick (M1).
    expire(arrival_us, sink);
    if (last_arrival_us_ && arrival_us > last_arrival_us_) {
        const auto delta = arrival_us - last_arrival_us_;
        // Light EWMA of inter-arrival variation as a jitter proxy.
        const auto sample = delta > observed_jitter_us_
            ? delta - observed_jitter_us_
            : observed_jitter_us_ - delta;
        observed_jitter_us_ = observed_jitter_us_
            ? (observed_jitter_us_ * 7 + sample) / 8
            : sample;
        refresh_wait_us();
    }
    last_arrival_us_ = arrival_us;
    const auto low = get<std::uint16_t>(packet, 2, 2);
    VideoRtpReceipt receipt;
    receipt.arrival_us = arrival_us;
    if (packet[0] == 0x90) {
        if (packet.size() <= kFirstHeader || get(packet, 12, 4) != 0x5243000f || packet[16] != 1) {
            note_malformed();
            return;
        }
        receipt.sequence = get<std::uint64_t>(packet, 24, 8);
        receipt.rate_revision = get<std::uint64_t>(packet, 40, 8);
        if (!receipt.sequence || !receipt.rate_revision || (receipt.sequence & 0xffff) != low) {
            note_malformed();
            return;
        }
        if (jump_exceeds_limit(receipt.sequence)) {
            ++sequence_jump_resets_;
            frontier_reset_ = true;
            require_keyframe_ = true;
            pending_.clear();
            next_ = 0;
            revision_ = 0;
            feedback_us_ = 0;
            gap_since_us_ = 0;
            nack_gap_since_us_ = 0;
            nack_retries_ = 0;
            return;
        }
        if (!next_ && !pending_.empty()) {
            // Before the first anchor only a low sequence is known. Reuse
            // those nodes only for continuations of this exact access unit.
            auto unanchored = std::move(pending_);
            pending_.clear();
            gap_since_us_ = 0;
            while (!unanchored.empty()) {
                auto node = unanchored.extract(unanchored.begin());
                const auto offset = static_cast<std::uint16_t>(node.key() - low);
                const auto& bytes = node.mapped().bytes;
                if (!offset || offset >= get(packet, 18, 2) || receipt.sequence >= UINT64_MAX - offset
                    || get(bytes, 4, 4) != get(packet, 4, 4) || (bytes[1] & 127) != (packet[1] & 127)) {
                    ++pre_anchor_drops_;
                    continue;
                }
                node.key() = receipt.sequence + offset;
                node.mapped().receipt.sequence = node.key();
                pending_.insert(std::move(node));
            }
        }
    } else if (!next_) {
        if (pending_.size() < kMaxPending && !pending_.contains(low)) {
            pending_.emplace(low, Pending{{packet.begin(), packet.end()}, receipt});
            if (!gap_since_us_) {
                gap_since_us_ = arrival_us;
            }
        }
        malformed_streak_ = 0;
        return;
    } else {
        // Ignore duplicates from behind the frontier, including at wrap.
        const auto distance = static_cast<std::uint16_t>(low - static_cast<std::uint16_t>(next_));
        if (distance >= 0x8000) {
            malformed_streak_ = 0;
            return;
        }
        receipt.sequence = next_ + distance;
        if (jump_exceeds_limit(receipt.sequence)) {
            ++sequence_jump_resets_;
            frontier_reset_ = true;
            require_keyframe_ = true;
            pending_.clear();
            next_ = 0;
            revision_ = 0;
            feedback_us_ = 0;
            gap_since_us_ = 0;
            nack_gap_since_us_ = 0;
            nack_retries_ = 0;
            return;
        }
    }
    if (receipt.sequence < next_ || receipt.sequence == UINT64_MAX) {
        malformed_streak_ = 0;
        return;
    }
    malformed_streak_ = 0;
    if (next_ && receipt.sequence != next_) {
        if (pending_.contains(receipt.sequence)) {
            return;
        }
        if (pending_.size() >= kMaxPending) {
            next_ = std::min(receipt.sequence, pending_.begin()->first);
            drain(sink);
        }
        if (receipt.sequence != next_) {
            pending_.emplace(receipt.sequence, Pending{{packet.begin(), packet.end()}, receipt});
            if (!gap_since_us_) {
                gap_since_us_ = arrival_us;
            }
            return;
        }
    }
    deliver(packet, receipt, sink);
    if (!pending_.empty()) {
        drain(sink);
    }
}

bool NativeRtpSessionLatch::observe(bool track_active, std::uint64_t session_generation) {
    if (!latched_ || generation_ != session_generation) {
        const bool path_changed = latched_ && native_rtp_ != track_active;
        latched_ = true;
        native_rtp_ = track_active;
        generation_ = session_generation;
        return path_changed;
    }
    return false;
}

void NativeRtpSessionLatch::reset() {
    latched_ = false;
    native_rtp_ = false;
    generation_ = 0;
}

void VideoRtpNackBudget::reset() {
    retries = 0;
    first_gap_us = 0;
    last_nack_us = 0;
    exhausted = false;
}

bool VideoRtpNackBudget::should_fallback_to_idr(std::uint64_t now_us, std::uint64_t wait_us) const {
    if (exhausted || retries >= kMaxRetries) return true;
    if (!first_gap_us || now_us < first_gap_us) return false;
    const auto deadline = std::min(kMaxWaitUs, std::max(wait_us, kMinGapUs));
    return now_us - first_gap_us >= deadline;
}

void VideoRtpNackBudget::on_nack_sent(std::uint64_t now_us) {
    if (!first_gap_us) first_gap_us = now_us;
    last_nack_us = now_us;
    ++retries;
    if (retries >= kMaxRetries) exhausted = true;
}

void VideoRtpNackBudget::on_gap_cleared() {
    reset();
}

void VideoRtpReader::reset() {
    metadata_ = {};
    expected_ = 0;
    index_ = 0;
    open_fu_ = 0;
    parameter_sets_.reset();
}

bool VideoRtpReader::parse(
    Bytes packet,
    VideoRtpScratch& scratch,
    EncodedVideoFragmentView& fragment) {
    if (packet.size() <= 12 || packet.size() > kMaxPacket || get(packet, 8, 4) != kSsrc
        || (packet[0] != 0x90 && packet[0] != 0x80)) return false;
    const auto pt = packet[1] & 127;
    if (pt != 96 && pt != 98) return false;
    const bool hevc = pt == 98;
    const bool first = packet[0] == 0x90;
    const bool marker = (packet[1] & 128) != 0;
    if (first) {
        if (packet.size() <= kFirstHeader || get(packet, 12, 4) != 0x5243000f
            || packet[16] != 1 || packet[17] > 1) return false;
        EncodedVideoFragmentView m;
        m.codec = hevc ? 2 : 1;
        m.keyframe = packet[17] != 0;
        m.fragment_count = get<std::uint16_t>(packet, 18, 2);
        m.total_payload_bytes = get(packet, 20, 4);
        m.transport_sequence = get<std::uint64_t>(packet, 24, 8);
        m.frame_id = get<std::uint64_t>(packet, 32, 8);
        m.rate_revision = get<std::uint64_t>(packet, 40, 8);
        m.capture_region_revision = get<std::uint64_t>(packet, 48, 8);
        m.timestamp_ms = get<std::uint64_t>(packet, 56, 8);
        m.width = get(packet, 64, 2);
        m.height = get(packet, 66, 2);
        m.content_rect_x = get(packet, 68, 2);
        m.content_rect_y = get(packet, 70, 2);
        m.content_rect_width = get(packet, 72, 2);
        m.content_rect_height = get(packet, 74, 2);
        if (!m.fragment_count || !m.total_payload_bytes || m.total_payload_bytes > kMaxAccessUnit
            || m.total_payload_bytes > m.fragment_count * kMaxPacket
            || !m.transport_sequence || !m.rate_revision || !m.capture_region_revision
            || !valid_rect(m.width, m.content_rect_x, m.content_rect_width)
            || !valid_rect(m.height, m.content_rect_y, m.content_rect_height)
            || (expected_ && m.transport_sequence != expected_ && !m.keyframe)) return false;
        metadata_ = m;
        expected_ = m.transport_sequence;
        index_ = 0;
        open_fu_ = 0;
    }
    if (index_ >= metadata_.fragment_count || metadata_.codec != (hevc ? 2 : 1)
        || get(packet, 2, 2) != (expected_ & 0xffff)
        || !rtp_timestamp32_equal(get(packet, 4, 4), metadata_.timestamp_ms)
        || marker != (index_ + 1 == metadata_.fragment_count)) return false;

    auto body = packet.subspan(first ? kFirstHeader : 12);
    const auto n = metadata_.codec;
    if (body.size() <= n || (body[0] & 128) || (hevc && !(body[1] & 7))) return false;
    const auto type = nal_type(body[0], hevc);
    std::size_t written = 0;
    const auto start_code = [&] {
        scratch[0] = scratch[1] = scratch[2] = 0;
        scratch[3] = 1;
        written = 4;
    };
    if (type == (hevc ? 49U : 28U)) {
        const auto flags = body[n];
        const bool start = (flags & 128) != 0;
        const bool end = (flags & 64) != 0;
        const auto original = flags & 63;
        if (!valid_nal(original, hevc) || (start && end) || (marker && !end)
            || body.size() <= static_cast<std::size_t>(n + 1)) return false;
        const auto h = static_cast<std::uint8_t>(hevc ? (body[0] & 0x81) | (original << 1)
                                                    : (body[0] & 0xe0) | original);
        const auto identity = static_cast<std::uint16_t>((h << 8) | (hevc ? body[1] : 0));
        if (start) {
            if (open_fu_) return false;
            start_code();
            scratch[written++] = h;
            if (hevc) scratch[written++] = body[1];
            open_fu_ = identity;
        } else if (!open_fu_ || open_fu_ != identity) {
            return false;
        }
        if (end) open_fu_ = 0;
        body = body.subspan(n + 1);
    } else {
        if (open_fu_ || !valid_nal(type, hevc)) return false;
        start_code();
    }
    fragment = metadata_;
    fragment.fragment_index = index_++;
    fragment.transport_sequence = expected_++;
    if (written) {
        std::memcpy(scratch.data() + written, body.data(), body.size());
        fragment.payload = {scratch.data(), written + body.size()};
    } else {
        fragment.payload = body;
    }
    return true;
}

}  // namespace redclaw::net
