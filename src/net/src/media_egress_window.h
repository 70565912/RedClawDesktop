#pragma once

#include "media_transport_limits.h"
#include "redclaw/net/desktop_egress.h"

#include <array>

namespace redclaw::net::transport_detail {

// Owned by the pacer, serialized by its mutex. A local send or a timer
// expiry cannot prove that the bottleneck has served any previous bytes.
class MediaEgressWindow final {
public:
    void configure(
        std::uint32_t rate_kbps,
        std::uint32_t rtt_ms,
        std::size_t native_limit) {
        if (rtt_ms && (!base_rtt_ms_ || rtt_ms < base_rtt_ms_)) {
            base_rtt_ms_ = rtt_ms;
        }
        // One receiver report period plus propagation. Never grow the window
        // by feeding a standing queue's RTT back into its own allowance.
        const auto horizon_ms = 100ULL + base_rtt_ms_;
        const auto bytes = rate_kbps * horizon_ms / 8 + kProtectedMediaPacketBytes;
        limit_ = std::min<std::size_t>(native_limit, static_cast<std::size_t>(bytes));
        expiry_us_ = resolve_transport_in_flight_expiry_us(rtt_ms);
    }

    // An exact later arrival advances the service frontier. Skipped packets
    // are not counted as delivered frames or as successful rate probes.
    void observe(std::uint64_t matched_sequence) {
        if (!count_ || matched_sequence > submitted_[(head_ + count_ - 1) % kSlots].sequence) {
            return;
        }
        while (count_ && submitted_[head_].sequence <= matched_sequence) {
            outstanding_ -= submitted_[head_].bytes;
            head_ = (head_ + 1) % kSlots;
            --count_;
            retrying_ = false;
        }
    }

    [[nodiscard]] std::size_t limit() const { return limit_; }
    [[nodiscard]] std::size_t outstanding() const { return outstanding_; }

    // When all feedback is lost, permit one real fragment per native loss
    // timeout. Only its ACK (or a later one) can reopen the ordinary window.
    [[nodiscard]] std::uint64_t retry_at_us(std::size_t bytes) const {
        if (!count_ || (!retrying_ && count_ < kSlots && outstanding_ + bytes <= limit_)) {
            return 0;
        }
        return last_send_us_ + expiry_us_;
    }

    [[nodiscard]] std::uint64_t spacing_delay_us(
        std::uint64_t now_us,
        std::uint32_t rate_kbps) const {
        if (!rate_kbps || !last_bytes_) {
            return 0;
        }
        const auto due = last_send_us_ + (last_bytes_ * 8000ULL + rate_kbps - 1) / rate_kbps;
        return due > now_us ? due - now_us : 0;
    }

    void submitted(
        std::uint64_t sequence,
        std::size_t bytes,
        std::uint64_t send_us) {
        const bool retry = retry_at_us(bytes) != 0;
        outstanding_ += bytes;
        if (retry) {
            // Coalesce unconfirmed debt, without freeing any credit. This
            // also bounds memory during an arbitrarily long feedback outage.
            count_ = 0;
            retrying_ = true;
        }
        submitted_[(head_ + count_) % kSlots] = {sequence, retry ? outstanding_ : bytes};
        ++count_;
        last_bytes_ = bytes;
        last_send_us_ = send_us;
    }

private:
    struct Submission {
        std::uint64_t sequence;
        std::size_t bytes;
    };
    // One native maximum window of full-sized submissions. Also bound
    // very short tails by slot count, without allocating on each handoff.
    static constexpr std::size_t kSlots = kMaximumPacerWindowBytes / kProtectedMediaPacketBytes;
    std::array<Submission, kSlots> submitted_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    bool retrying_ = false;
    std::size_t outstanding_ = 0;
    std::size_t limit_ = kProtectedMediaPacketBytes;
    std::size_t last_bytes_ = 0;
    std::uint64_t last_send_us_ = 0;
    std::uint64_t expiry_us_ = 0;
    std::uint32_t base_rtt_ms_ = 0;
};

}  // namespace redclaw::net::transport_detail
