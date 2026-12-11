#pragma once

#include "redclaw/capture/capture_module.h"

#include <deque>

namespace redclaw::capture::detail {

struct SubmittedEncoderFrame {
    std::int64_t pts = 0;
    std::uint64_t timestamp_ms = 0;
    bool force_keyframe = false;
    bool still_reference = false;
    EncoderFrameSubmission submission{};
};

// Low-delay encoders normally have very few outstanding inputs. Bound the
// ledger if a backend repeatedly returns packets it cannot identify.
inline constexpr std::size_t kMaxPendingEncoderSubmissions = 128;

[[nodiscard]] constexpr EncoderExecutionFailureCategory encoder_submission_tracking_failure(
    std::size_t pending_count) noexcept {
    return pending_count >= kMaxPendingEncoderSubmissions
        ? EncoderExecutionFailureCategory::kSubmissionTrackingLimit
        : EncoderExecutionFailureCategory::kNone;
}

// The codec can skip an input. An explicit output PTS identifies the exact
// submission even if the call that retrieves it has already queued a new one.
inline SubmittedEncoderFrame take_submitted_encoder_frame(
    std::deque<SubmittedEncoderFrame>& pending,
    std::int64_t packet_pts,
    bool has_packet_pts,
    std::uint64_t fallback_timestamp_ms) {
    if (has_packet_pts) {
        bool force_keyframe = false;
        for (auto frame = pending.begin(); frame != pending.end(); ++frame) {
            force_keyframe |= frame->force_keyframe;
            if (frame->pts == packet_pts) {
                auto matched = *frame;
                // Keep the existing check for a missing forced HEVC IDR.
                matched.force_keyframe = force_keyframe;
                pending.erase(pending.begin(), ++frame);
                return matched;
            }
        }
    } else if (pending.size() == 1) {
        const auto only = pending.front();
        pending.pop_front();
        return only;
    }

    // An unrelated PTS or an ambiguous missing PTS cannot retire any input.
    return {packet_pts, fallback_timestamp_ms};
}

inline std::uint64_t latest_pending_recovery_generation(
    const std::deque<SubmittedEncoderFrame>& pending,
    std::uint64_t capture_generation,
    std::uint64_t geometry_revision) {
    for (auto frame = pending.rbegin(); frame != pending.rend(); ++frame) {
        const auto& submission = frame->submission;
        if (frame->force_keyframe && submission.refresh.reason == EncoderRefreshReason::kRecovery
            && submission.capture_generation == capture_generation
            && submission.geometry_revision == geometry_revision) {
            return submission.refresh.generation;
        }
    }
    return 0;
}

}  // namespace redclaw::capture::detail
