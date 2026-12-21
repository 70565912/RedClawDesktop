#pragma once

#if defined(_WIN32) && defined(_DEBUG)
#include "runtime/desktop_qa_latch.h"
#include "redclaw/net/video_rtp.h"

#include <iostream>

namespace redclaw::runtime {

// Debug-only, explicitly latched on the isolated Controller. Perturb native
// datagrams before transport accounting. No sleeps on the receive thread.
class RtpRecoveryFixture {
public:
    using Inbox = redclaw::net::VideoRtpInbox;

    RtpRecoveryFixture() {
        wchar_t mode[32]{};
        enabled_ = GetEnvironmentVariableW(L"REDCLAW_QA_RTP_SCENE", mode, 32) == 6
            && std::wstring_view(mode) == L"135145";
    }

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
    bool enabled_ = false;
    bool armed_ = false;
    unsigned count_ = 0;
    std::uint64_t next_us_ = 0;
    std::uint64_t frame_ = 0;
    std::vector<std::uint8_t> held_;
};

}  // namespace redclaw::runtime
#endif
