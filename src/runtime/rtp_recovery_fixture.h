#pragma once

#if defined(_WIN32) && defined(_DEBUG)
#include "runtime/desktop_qa_latch.h"
#include "redclaw/diag/peer_timeline.h"
#include "redclaw/net/video_rtp.h"

#include <iostream>
#include <random>

namespace redclaw::runtime {

// Debug-only, explicitly latched on the isolated Controller. Perturb native
// datagrams before transport accounting. No sleeps on the receive thread.
class RtpRecoveryFixture {
public:
    using Inbox = redclaw::net::VideoRtpInbox;

    RtpRecoveryFixture() {
        wchar_t mode[32]{};
        const auto length = GetEnvironmentVariableW(L"REDCLAW_QA_RTP_SCENE", mode, 32);
        weak_ = length == 4 && std::wstring_view(mode) == L"weak";
        enabled_ = weak_ || (length == 6 && std::wstring_view(mode) == L"135145");
        configured_ = enabled_;
    }

    [[nodiscard]] bool configured() const { return configured_; }

    void reset() {
        held_.clear();
        armed_ = false;
    }

    bool consume(
        const DesktopQaLatch& latch,
        std::span<const std::uint8_t> packet,
        std::uint64_t now_us,
        Inbox& inbox,
        const Inbox::Sink& sink) {
        if (!enabled_ || !latch.active() || packet.size() <= 12 || packet.size() > 1200) {
            return false;
        }
        if (weak_) {
            return discard_weak_packet(packet, now_us);
        }
        if (!held_.empty()) {
            inbox.push(packet, now_us, sink);
            inbox.push(held_, now_us, sink);
            held_.clear();
            return true;
        }
        if (now_us < next_us_) {
            return false;
        }
        if (packet[0] == 0x90 && packet.size() > 76) {
            armed_ = packet[17] == 0 && (packet[18] || packet[19] >= 3);
            frame_ = 0;
            for (std::size_t index = 32; index < 40; ++index) {
                frame_ = (frame_ << 8) | packet[index];
            }
            return false;
        }
        if (!armed_ || packet[0] != 0x80) {
            return false;
        }
        armed_ = false;
        const bool reorder = (count_++ % 2) == 0;
        if (reorder) {
            held_.assign(packet.begin(), packet.end());
        }
        std::cout << "Runtime QA RTP fault=" << (reorder ? "reorder" : "loss")
                  << " frame_id=" << frame_ << " steady_us=" << now_us << '\n';
        next_us_ = now_us + 4000000;
        enabled_ = count_ < 6;
        return true;
    }

private:
    // Count actual arrivals across frame boundaries. Keep the decision and the
    // RTP sequence in the bounded numeric timeline, never log packet contents.
    bool discard_weak_packet(std::span<const std::uint8_t> packet, std::uint64_t now_us) {
        if (start_us_ == 0) {
            start_us_ = now_us;
        }
        const auto elapsed_us = now_us > start_us_ ? now_us - start_us_ : 0;
        const bool random_phase = elapsed_us < 40'000'000;
        bool discard = false;
        unsigned burst = 0;
        if (random_phase) {
            discard = random_() <= std::minstd_rand::max() / 100;
        } else {
            if (!remaining_ && count_ < 3 && elapsed_us >= 45'000'000ULL + count_ * 8'000'000ULL) {
                ++count_;
                remaining_ = 7;
            }
            if (remaining_) {
                burst = count_;
                discard = true;
                --remaining_;
            }
        }
        diag::record_peer_event(
            diag::PeerEvent::kQaRtpDecision,
            ++arrivals_,
            now_us,
            (packet[2] << 8) | packet[3],
            packet.size(),
            random_phase,
            discard,
            burst);
        return discard;
    }

    bool weak_ = false;
    std::minstd_rand random_{135145};
    std::uint64_t start_us_ = 0;
    std::uint64_t arrivals_ = 0;
    unsigned remaining_ = 0;

    bool enabled_ = false;
    bool configured_ = false;
    bool armed_ = false;
    unsigned count_ = 0;
    std::uint64_t next_us_ = 0;
    std::uint64_t frame_ = 0;
    std::vector<std::uint8_t> held_;
};

}  // namespace redclaw::runtime
#endif
