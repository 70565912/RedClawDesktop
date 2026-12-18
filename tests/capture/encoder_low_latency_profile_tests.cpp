#include <iostream>
#include <string>

#include "redclaw/capture/capture_module.h"
#include "../../src/capture/src/submitted_encoder_frame.h"

namespace {

bool expect_true(bool condition, const std::string& message) {
    if (condition) {
        return true;
    }

    std::cerr << "[FAIL] " << message << '\n';
    return false;
}

bool test_low_latency_profile_rejects_invalid_dimensions() {
    redclaw::capture::EncoderProfileRequest request;
    request.width = 0;
    request.height = 1080;
    request.fps = 60;

    redclaw::capture::EncoderConfigProfile profile;
    std::string error;
    const bool ok = redclaw::capture::build_low_latency_encoder_profile(request, &profile, &error);

    return expect_true(!ok, "profile build should fail when width is zero")
        && expect_true(error.find("non-zero") != std::string::npos, "error should indicate invalid input");
}

bool test_low_latency_profile_interactive_defaults() {
    redclaw::capture::EncoderProfileRequest request;
    request.width = 1920;
    request.height = 1080;
    request.fps = 60;
    request.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;

    redclaw::capture::EncoderConfigProfile profile;
    std::string error;
    const bool ok = redclaw::capture::build_low_latency_encoder_profile(request, &profile, &error);

    return expect_true(ok, std::string("profile build should succeed: ") + error)
        && expect_true(profile.rate_control == redclaw::capture::EncoderRateControl::kCbr, "rate control should be CBR")
        && expect_true(profile.gop_length_frames == 1800, "interactive profile should use 30-second GOP")
        && expect_true(profile.b_frames == 0, "low-latency profile should disable B-frames")
        && expect_true(!profile.lookahead_enabled, "low-latency profile should disable lookahead")
        && expect_true(profile.zero_latency_tuning, "zero-latency tuning should be enabled");
}

bool test_low_latency_profile_scales_bitrate_with_viewport_pixels() {
    redclaw::capture::EncoderProfileRequest full;
    full.width = 1920;
    full.height = 1080;
    full.fps = 30;
    full.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;
    redclaw::capture::EncoderProfileRequest half = full;
    half.width = 960;
    half.height = 540;

    redclaw::capture::EncoderConfigProfile full_profile;
    redclaw::capture::EncoderConfigProfile half_profile;
    std::string error;
    const bool ok = redclaw::capture::build_low_latency_encoder_profile(full, &full_profile, &error)
        && redclaw::capture::build_low_latency_encoder_profile(half, &half_profile, &error);
    return expect_true(ok, std::string("viewport bitrate profiles should build: ") + error)
        && expect_true(half_profile.target_bitrate_kbps < full_profile.target_bitrate_kbps,
            "smaller viewport should start with a lower bitrate")
        && expect_true(half_profile.target_bitrate_kbps >= 400,
            "interactive bitrate should retain the weak-network floor");
}

bool test_viewport_encode_dimensions_fit_both_axes_and_manual_cap() {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string error;
    const bool tall_viewport_ok = redclaw::capture::resolve_viewport_encode_dimensions(
        1920, 1080, 1000, 500, 0, &width, &height, &error);
    const bool tall_viewport_fits = width == 888 && height == 500;
    const bool cap_ok = redclaw::capture::resolve_viewport_encode_dimensions(
        1920, 1080, 1600, 1000, 1280, &width, &height, &error);
    return expect_true(tall_viewport_ok && tall_viewport_fits,
            "viewport height should constrain an aspect-fit even encode target")
        && expect_true(cap_ok && width == 1280 && height == 720,
            "manual width cap should remain authoritative");
}

bool test_low_latency_profile_fast_action_has_higher_bitrate_and_shorter_gop() {
    redclaw::capture::EncoderProfileRequest interactive;
    interactive.width = 1920;
    interactive.height = 1080;
    interactive.fps = 60;
    interactive.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;

    redclaw::capture::EncoderProfileRequest fast = interactive;
    fast.workload = redclaw::capture::EncoderWorkload::kFastAction;

    redclaw::capture::EncoderConfigProfile interactive_profile;
    redclaw::capture::EncoderConfigProfile fast_profile;
    std::string error;

    const bool ok_interactive = redclaw::capture::build_low_latency_encoder_profile(interactive, &interactive_profile, &error);
    const bool ok_fast = redclaw::capture::build_low_latency_encoder_profile(fast, &fast_profile, &error);

    return expect_true(ok_interactive && ok_fast, std::string("both profile builds should succeed: ") + error)
        && expect_true(fast_profile.target_bitrate_kbps > interactive_profile.target_bitrate_kbps,
            "fast-action profile should have higher bitrate")
        && expect_true(fast_profile.gop_length_frames == 60, "fast-action profile should use 1-second GOP")
        && expect_true(fast_profile.max_bitrate_kbps > fast_profile.target_bitrate_kbps,
            "max bitrate should be above target bitrate");
}

bool test_low_latency_profile_uses_all_intra_at_one_fps() {
    redclaw::capture::EncoderProfileRequest request;
    request.width = 1334;
    request.height = 834;
    request.fps = 1;
    request.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;

    redclaw::capture::EncoderConfigProfile profile;
    std::string error;
    const bool ok = redclaw::capture::build_low_latency_encoder_profile(request, &profile, &error);
    return expect_true(ok, std::string("one-fps low-latency profile should succeed: ") + error)
        && expect_true(profile.fps == 1, "one-fps target should remain one fps")
        && expect_true(profile.gop_length_frames == 30, "one-fps desktop should retain 30-second GOP")
        && expect_true(profile.target_bitrate_kbps == 1669,
            "one-fps all-intra desktop should retain a text-quality bitrate floor")
        && expect_true(profile.b_frames == 0, "one-fps mode must not introduce B-frames")
        && expect_true(!profile.lookahead_enabled, "one-fps mode must keep lookahead disabled")
        && expect_true(profile.zero_latency_tuning, "one-fps mode must keep zero-latency tuning enabled");
}

bool test_desktop_codec_budget_is_independent_of_submission_cadence() {
    redclaw::capture::EncoderProfileRequest request;
    std::string error;
    struct Step { std::uint32_t width, height, fps, kbps; };
    // Low-cadence resize, cadence recovery, resize back and same-size reconnect.
    for (const auto [width, height, fps, kbps] : {
             Step{1184, 666, 30, 1892}, Step{1778, 1000, 5, 4267},
             Step{1778, 1000, 30, 4267}, Step{1778, 1000, 1, 4267},
             Step{1184, 666, 1, 1892}, Step{1184, 666, 5, 1892}}) {
        request.width = width;
        request.height = height;
        request.fps = fps;
        redclaw::capture::EncoderConfigProfile desktop;
        if (!expect_true(redclaw::capture::build_desktop_encoder_profile(request, &desktop, &error),
                "desktop profile should build: " + error)
            || !expect_true(desktop.fps == 30 && desktop.gop_length_frames == 900,
                "1-to-30-to-1 cadence must retain the nominal clock and frame-count GOP")
            || !expect_true(desktop.target_bitrate_kbps == kbps
                && desktop.max_bitrate_kbps == kbps + kbps / 5,
                "resize/reconnect at low cadence must retain the nominal quality budget; actual="
                    + std::to_string(desktop.target_bitrate_kbps) + " expected=" + std::to_string(kbps))
            || !expect_true(redclaw::capture::desktop_still_bitrate_kbps(
                    width, height, request.preferred_codec) == kbps,
                "a held desktop picture keeps the nominal bitrate at any submission cadence")
            || !expect_true(desktop.width == request.width && desktop.height == request.height,
                "desktop policy must preserve pixel geometry")) {
            return false;
        }
    }
    redclaw::capture::EncoderConfigProfile desktop;
    request.fps = 0;
    return expect_true(!redclaw::capture::build_desktop_encoder_profile(request, &desktop, &error),
        "nominal clock substitution must still reject invalid cadence");
}

bool test_still_reference_frame_receives_one_second_of_bits() {
    using redclaw::capture::make_still_reference_encode_budget;
    const std::int64_t nominal = 3010LL * 1000LL;
    const auto quicksync = make_still_reference_encode_budget(
        nominal, nominal + nominal / 5, 0, 30, 1, 30, true);
    const auto nvenc = make_still_reference_encode_budget(
        nominal, nominal + nominal / 5, 0, 30, 1, 30, false);
    const auto untouched = make_still_reference_encode_budget(
        0, 0, 0, 30, 1, 30, true);
    return expect_true(quicksync.single_frame_clock
            && quicksync.framerate_num == 1
            && quicksync.framerate_den == 1
            && quicksync.bit_rate == nominal
            && quicksync.buffer_size == static_cast<int>(nominal),
            "QuickSync puts the nominal one-second budget on a one-frame clock")
        && expect_true(!nvenc.single_frame_clock
            && nvenc.framerate_num == 30
            && nvenc.bit_rate == nominal * 30
            && nvenc.max_rate == nvenc.bit_rate + nvenc.bit_rate / 5
            && nvenc.buffer_size == static_cast<int>(nominal),
            "other encoders keep the 30 fps clock and raise the one-frame target")
        && expect_true(!untouched.single_frame_clock && untouched.bit_rate == 0,
            "a zero bitrate leaves the encoder rate unchanged");
}

bool test_rate_override_is_released_before_the_context_can_be_freed() {
    using redclaw::capture::EncoderRateFields;
    using redclaw::capture::EncoderRateOverride;
    using redclaw::capture::release_encoder_rate_override;
    EncoderRateFields live{90000000, 108000000, 90000000, 1, 1};
    EncoderRateOverride rate_override;
    rate_override.active = true;
    rate_override.saved = EncoderRateFields{3010000, 3612000, 3010000, 30, 1};
    release_encoder_rate_override(&rate_override, &live);
    const bool restored = live.bit_rate == 3010000
        && live.max_rate == 3612000
        && live.buffer_size == 3010000
        && live.framerate_num == 30
        && live.framerate_den == 1
        && !rate_override.active;
    live.bit_rate = 1;
    release_encoder_rate_override(&rate_override, &live);
    release_encoder_rate_override(nullptr, &live);
    return expect_true(restored && live.bit_rate == 1,
        "releasing a rate override restores the live fields once and then stops writing");
}

bool test_optional_quality_hold_does_not_swallow_a_recovery_keyframe() {
    using redclaw::capture::SettledRefreshAction;
    using redclaw::capture::resolve_settled_refresh_action;
    using redclaw::capture::sharp_still_hold_is_active;
    const auto recovery = resolve_settled_refresh_action({
        .pacer_keyframe_required = true,
        .settled = true,
        .optional_quality = true,
        .sharp_still_accepted_recently = true,
    });
    const auto first_still = resolve_settled_refresh_action({
        .pacer_keyframe_required = false,
        .settled = true,
        .optional_quality = false,
        .sharp_still_accepted_recently = true,
        .still_budget_enabled = true,
    });
    const auto repeat = resolve_settled_refresh_action({
        .pacer_keyframe_required = false,
        .settled = true,
        .optional_quality = true,
        .sharp_still_accepted_recently = true,
        .still_budget_enabled = true,
    });
    const auto unverified_backend = resolve_settled_refresh_action({
        .pacer_keyframe_required = false,
        .settled = true,
        .optional_quality = true,
        .sharp_still_accepted_recently = false,
        .still_budget_enabled = false,
    });
    const auto verified_optional = resolve_settled_refresh_action({
        .pacer_keyframe_required = false,
        .settled = true,
        .optional_quality = true,
        .sharp_still_accepted_recently = false,
        .still_budget_enabled = true,
    });
    const auto motion = resolve_settled_refresh_action({
        .pacer_keyframe_required = false,
        .settled = false,
        .optional_quality = false,
        .sharp_still_accepted_recently = false,
    });
    return expect_true(recovery == SettledRefreshAction::kForceRecoveryKeyframe,
            "a pacer recovery IDR is not deferred by a recent sharp still")
        && expect_true(first_still == SettledRefreshAction::kForceRecoveryKeyframe,
            "the first settled reference is a normal IDR, not the extra still budget")
        && expect_true(repeat == SettledRefreshAction::kSkipOptionalQuality,
            "only an optional quality repeat waits after a delivered sharp frame")
        && expect_true(unverified_backend == SettledRefreshAction::kEncodeOptionalQualityIdr
            && redclaw::capture::refresh_submission_is_optional_quality(unverified_backend)
            && !redclaw::capture::refresh_submission_is_optional_quality(recovery),
            "an unverified quality IDR stays displaceable, and a pacer recovery does not")
        && expect_true(verified_optional == SettledRefreshAction::kEncodeStillReference,
            "a verified backend may spend the one-second budget on an optional refresh")
        && expect_true(motion == SettledRefreshAction::kForceRecoveryKeyframe,
            "a moving desktop keeps the normal keyframe request")
        && expect_true(sharp_still_hold_is_active(1000, 30999, 30000)
            && !sharp_still_hold_is_active(1000, 31000, 30000)
            && !sharp_still_hold_is_active(0, 31000, 30000),
            "the quality hold lasts 30 seconds after a sharp frame is accepted");
}

bool test_still_clock_wait_is_one_flush_then_abandon() {
    using redclaw::capture::StillClockPoll;
    using redclaw::capture::StillClockStep;
    using redclaw::capture::next_still_clock_step;
    const auto ready = next_still_clock_step(StillClockPoll::kPacketReady, 0, false);
    const auto first_wait = next_still_clock_step(StillClockPoll::kNeedInput, 0, false);
    const auto after_flush = next_still_clock_step(StillClockPoll::kNeedInput, 1, false);
    const auto recovery = next_still_clock_step(StillClockPoll::kNeedInput, 0, true);
    const auto failed = next_still_clock_step(StillClockPoll::kFailed, 0, false);
    return expect_true(ready == StillClockStep::kReturnPacketThenRestoreNominal,
            "a ready still packet is returned and the nominal clock is restored")
        && expect_true(first_wait == StillClockStep::kFlushOnce,
            "the first EAGAIN flushes once instead of spinning on receive")
        && expect_true(after_flush == StillClockStep::kAbandonAndRestoreNominal,
            "a second EAGAIN abandons the temporary clock")
        && expect_true(recovery == StillClockStep::kAbandonAndRestoreNominal
            && failed == StillClockStep::kAbandonAndRestoreNominal,
            "a recovery request or a failed receive leaves the temporary clock immediately");
}

bool test_refresh_ticket_keeps_recovery_ahead_of_quality() {
    using redclaw::capture::EncoderRefreshReason;
    using redclaw::capture::publish_encoder_refresh_ticket;
    using redclaw::capture::pack_encoder_refresh_ticket;
    using redclaw::capture::unpack_encoder_refresh_ticket;
    using redclaw::capture::frame_uses_still_send_deadline;
    using redclaw::capture::optional_quality_refresh_changes_source_state;
    using redclaw::capture::scheduled_refresh_generation;
    const auto recovery = publish_encoder_refresh_ticket(
        {4, EncoderRefreshReason::kQualityStill}, 4, EncoderRefreshReason::kRecovery);
    const auto blocked = publish_encoder_refresh_ticket(
        recovery, 4, EncoderRefreshReason::kQualityStill);
    const auto after_complete = publish_encoder_refresh_ticket(
        recovery, recovery.generation, EncoderRefreshReason::kQualityStill);
    const auto packed = unpack_encoder_refresh_ticket(pack_encoder_refresh_ticket(recovery));
    return expect_true(recovery.reason == EncoderRefreshReason::kRecovery
            && recovery.generation == 5,
            "a recovery request replaces an outstanding quality repeat")
        && expect_true(blocked.generation == recovery.generation
            && blocked.reason == EncoderRefreshReason::kRecovery,
            "a quality repeat does not replace an outstanding recovery")
        && expect_true(after_complete.reason == EncoderRefreshReason::kQualityStill
            && after_complete.generation == recovery.generation + 1,
            "quality can publish again after the recovery generation completes")
        && expect_true(packed.generation == recovery.generation
            && packed.reason == recovery.reason,
            "a refresh ticket round-trips through one word")
        && expect_true(frame_uses_still_send_deadline(true)
            && !frame_uses_still_send_deadline(false),
            "only an optional quality frame takes the long still-frame send deadline")
        && expect_true(!optional_quality_refresh_changes_source_state(true, true)
            && optional_quality_refresh_changes_source_state(true, false),
            "a quality hold does not enter the pending source state")
        && expect_true(redclaw::capture::scheduled_refresh_generation(recovery, 4) == recovery.generation
            && redclaw::capture::scheduled_refresh_generation(
                {recovery.generation, redclaw::capture::EncoderRefreshReason::kQualityStill}, recovery.generation) == 0,
            "the scheduler reads the ticket and ignores an older completed generation")
        && expect_true(scheduled_refresh_generation(after_complete, recovery.generation, after_complete.generation) == 0
            && scheduled_refresh_generation(after_complete, recovery.generation) == after_complete.generation
            && scheduled_refresh_generation(recovery, 4, recovery.generation) == recovery.generation,
            "one admitted quality frame per outstanding ticket leaves recovery eligible")
        && expect_true(redclaw::capture::quality_candidate_was_presented(
                9, 9, 3, 3, 1, 1, 7, 7)
            && !redclaw::capture::quality_candidate_was_presented(9, 10, 3, 3, 1, 1, 7, 7)
            && !redclaw::capture::quality_candidate_was_presented(9, 9, 3, 3, 1, 1, 7, 8)
            && !redclaw::capture::quality_candidate_was_presented(9, 9, 3, 3, 1, 1, 0, 0),
            "only the same presented keyframe, playback generation and capture generation confirm quality")
        && expect_true(redclaw::capture::recovery_needs_encode_capacity(
                false, recovery, 4)
            && !redclaw::capture::recovery_needs_encode_capacity(
                false, {recovery.generation, redclaw::capture::EncoderRefreshReason::kQualityStill}, 4),
            "only an outstanding recovery ticket or a pacer keyframe asks for capacity first");
}

bool test_quality_candidate_record_rejects_a_stale_picture() {
    using redclaw::capture::QualityCandidateRecord;
    using redclaw::capture::QualityCandidateUpdate;
    using redclaw::capture::decide_quality_candidate;
    using redclaw::capture::invalidate_quality_candidate_if_current;
    using redclaw::capture::quality_candidate_snapshot_unchanged;
    const QualityCandidateRecord candidate{
        .frame_id = 9,
        .playback_session = 3,
        .playback_revision = 1,
        .capture_generation = 7,
        .bitrate_kbps = 3010,
    };
    const auto confirmed = decide_quality_candidate(candidate, 9, 3, 1, 1, 7);
    const auto later_keyframe = decide_quality_candidate(candidate, 10, 3, 1, 1, 7);
    const auto other_capture = decide_quality_candidate(candidate, 9, 3, 1, 1, 8);
    const auto other_playback = decide_quality_candidate(candidate, 9, 4, 1, 1, 7);
    const auto missing_feedback = decide_quality_candidate(candidate, 0, 0, 0, 0, 7);
    const auto legacy_after_capture_change = decide_quality_candidate(candidate, 0, 0, 0, 0, 8);
    const QualityCandidateRecord replaced = candidate.frame_id == 9
        ? QualityCandidateRecord{10, 3, 1, 7, 3010}
        : candidate;
    auto late_invalidation = replaced;
    invalidate_quality_candidate_if_current(candidate, late_invalidation);
    auto current_invalidation = candidate;
    invalidate_quality_candidate_if_current(candidate, current_invalidation);
    return expect_true(confirmed.update == QualityCandidateUpdate::kConfirm
            && confirmed.held_bitrate_kbps == 3010,
            "the current capture generation confirms the stored frame")
        && expect_true(later_keyframe.update == QualityCandidateUpdate::kNone,
            "a later keyframe does not confirm or clear the candidate")
        && expect_true(other_capture.update == QualityCandidateUpdate::kInvalidate
            && other_playback.update == QualityCandidateUpdate::kInvalidate,
            "a capture or playback change invalidates the held picture")
        && expect_true(missing_feedback.update == QualityCandidateUpdate::kNone,
             "feedback without a playback identity cannot confirm or invalidate a candidate")
        && expect_true(legacy_after_capture_change.update == QualityCandidateUpdate::kInvalidate,
             "the Host capture generation can still invalidate a candidate with legacy feedback")
        && expect_true(quality_candidate_snapshot_unchanged(replaced, late_invalidation),
             "a late invalidation must keep a newer candidate")
        && expect_true(current_invalidation.frame_id == 0,
             "an invalidation clears the same candidate");
}

bool test_rejected_payload_still_requests_an_idr() {
    using redclaw::capture::rearm_after_rejected_payload;
    const auto ordinary = rearm_after_rejected_payload(false);
    const auto still = rearm_after_rejected_payload(true);
    return expect_true(ordinary.force_keyframe && !ordinary.still_reference,
            "an oversized ordinary frame is followed by a normal IDR")
        && expect_true(still.force_keyframe && still.still_reference,
            "an oversized still IDR is retried with the one-second budget");
}

bool test_delayed_output_returns_its_original_refresh_ticket() {
    using namespace redclaw::capture;
    using detail::SubmittedEncoderFrame;
    using detail::latest_pending_recovery_generation;
    using detail::take_submitted_encoder_frame;
    const SubmittedEncoderFrame quality{
        .pts = 11,
        .timestamp_ms = 1000,
        .force_keyframe = true,
        .still_reference = true,
        .submission = {
            .refresh = {7, EncoderRefreshReason::kQualityStill},
            .capture_sequence = 40,
            .capture_generation = 2,
            .geometry_revision = 3,
        },
    };
    const SubmittedEncoderFrame recovery{
        .pts = 12,
        .timestamp_ms = 1100,
        .force_keyframe = true,
        .submission = {
            .refresh = {8, EncoderRefreshReason::kRecovery},
            .capture_sequence = 41,
            .capture_generation = 2,
            .geometry_revision = 4,
        },
    };
    std::deque<SubmittedEncoderFrame> pending{quality, recovery};
    const auto delayed = take_submitted_encoder_frame(pending, 11, true, 1100);
    const auto current = take_submitted_encoder_frame(pending, 12, true, 1100);
    std::deque<SubmittedEncoderFrame> unknown{quality, recovery};
    const auto unidentified = take_submitted_encoder_frame(unknown, 99, true, 1100);
    const auto no_pts = take_submitted_encoder_frame(unknown, 0, false, 1100);
    const bool preserved_both = unknown.size() == 2
        && unknown.front().pts == 11 && unknown.back().pts == 12;
    const auto known_recovery = latest_pending_recovery_generation(unknown, 2, 4);
    const auto other_geometry = latest_pending_recovery_generation(unknown, 2, 3);
    const auto still_pending = publish_encoder_refresh_ticket(
        recovery.submission.refresh, 7, EncoderRefreshReason::kRecovery, known_recovery);
    const auto needs_new = publish_encoder_refresh_ticket(
        recovery.submission.refresh, 8, EncoderRefreshReason::kRecovery, known_recovery);
    const auto no_retained_recovery = publish_encoder_refresh_ticket(
        recovery.submission.refresh, 7, EncoderRefreshReason::kRecovery, other_geometry);
    const auto later_quality = take_submitted_encoder_frame(unknown, 11, true, 1100);
    const auto later_recovery = take_submitted_encoder_frame(unknown, 12, true, 1100);
    std::deque<SubmittedEncoderFrame> one_pending{recovery};
    const auto single_no_pts = take_submitted_encoder_frame(one_pending, 0, false, 1100);
    return expect_true(delayed.timestamp_ms == 1000
            && delayed.submission.refresh.generation == 7
            && delayed.submission.refresh.reason == EncoderRefreshReason::kQualityStill
            && delayed.submission.geometry_revision == 3,
        "the delayed IDR cannot advance a newer recovery ticket or borrow its geometry")
        && expect_true(current.submission.refresh.generation == 8
            && current.submission.refresh.reason == EncoderRefreshReason::kRecovery
            && current.submission.capture_sequence == 41 && pending.empty(),
        "the actual recovery output keeps its own ticket")
        && expect_true(unidentified.submission.refresh.generation == 0
            && no_pts.submission.refresh.generation == 0 && preserved_both,
        "an unmatched or ambiguous output must preserve both pending submissions")
        && expect_true(still_pending.generation == 8 && other_geometry == 0
            && needs_new.generation == 9 && no_retained_recovery.generation == 9,
        "unidentified output reuses only the still pending recovery of the same picture")
        && expect_true(later_quality.submission.refresh.generation == 7
            && later_recovery.submission.refresh.generation == 8 && unknown.empty(),
        "both real outputs keep their original tickets after an unrelated packet")
        && expect_true(single_no_pts.submission.refresh.generation == 8 && one_pending.empty(),
        "a missing PTS can be associated when there is only one outstanding input");
}

bool test_encoder_submission_tracking_limit_has_a_distinct_failure() {
    using redclaw::capture::EncoderExecutionFailureCategory;
    using redclaw::capture::detail::encoder_submission_tracking_failure;
    using redclaw::capture::detail::kMaxPendingEncoderSubmissions;
    return expect_true(
        encoder_submission_tracking_failure(kMaxPendingEncoderSubmissions - 1)
            == EncoderExecutionFailureCategory::kNone,
        "an encoder can accept the final record below the tracking limit")
        && expect_true(
            encoder_submission_tracking_failure(kMaxPendingEncoderSubmissions)
                == EncoderExecutionFailureCategory::kSubmissionTrackingLimit,
            "reaching the ledger limit has a distinct restart reason");
}

bool test_interactive_desktop_bitrate_floor_preserves_clarity_before_cadence() {
    return expect_true(
               redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(580, 362, 1) == 400,
               "small one-fps viewports should keep the absolute bitrate floor")
        && expect_true(
            redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(1680, 1050, 1) == 2646,
            "large one-fps viewports should scale the all-intra quality floor with pixels")
        && expect_true(
            redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(1680, 1050, 30) == 4233,
            "normal cadence should retain the full per-frame interactive quality budget")
        && expect_true(
            redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(1334, 834, 28) == 2492,
            "reducing cadence should be the only way to reduce the normal inter-frame floor")
        && expect_true(
            redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(0, 1050, 2) == 400,
            "unknown dimensions should fail back to the absolute bitrate floor");
}

bool test_hevc_budget_is_lower_than_h264_for_the_same_pixels() {
    using redclaw::capture::EncoderCodec;
    redclaw::capture::EncoderProfileRequest h264;
    h264.width = 1920;
    h264.height = 1080;
    h264.fps = 30;
    h264.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;
    auto hevc = h264;
    hevc.preferred_codec = EncoderCodec::kHevc;

    redclaw::capture::EncoderConfigProfile h264_profile;
    redclaw::capture::EncoderConfigProfile hevc_profile;
    std::string error;
    const bool ok = redclaw::capture::build_desktop_encoder_profile(h264, &h264_profile, &error)
        && redclaw::capture::build_desktop_encoder_profile(hevc, &hevc_profile, &error);
    const std::uint32_t expected_hevc =
        (h264_profile.target_bitrate_kbps * redclaw::capture::kHevcBitratePercentOfH264) / 100U;

    return expect_true(ok, std::string("desktop profiles should build: ") + error)
        && expect_true(h264_profile.target_bitrate_kbps == 4976, "H.264 1080p30 budget must stay unchanged")
        && expect_true(hevc_profile.codec == EncoderCodec::kHevc, "HEVC profile should carry the codec")
        && expect_true(hevc_profile.target_bitrate_kbps == expected_hevc,
            "HEVC budget should be the documented share of H.264")
        && expect_true(hevc_profile.target_bitrate_kbps < h264_profile.target_bitrate_kbps,
            "HEVC must spend fewer bits than H.264 for the same pixels")
        && expect_true(hevc_profile.max_bitrate_kbps
                == hevc_profile.target_bitrate_kbps + hevc_profile.target_bitrate_kbps / 5,
            "HEVC keeps the 1.2x CBR ceiling")
        && expect_true(redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(
                           1680, 1050, 30, EncoderCodec::kHevc) == 3386,
            "HEVC floor should scale the H.264 floor")
        && expect_true(redclaw::capture::resolve_interactive_desktop_bitrate_floor_kbps(
                           580, 362, 1, EncoderCodec::kHevc) == 400,
            "HEVC keeps the absolute 400 kbps floor")
        && expect_true(redclaw::capture::scale_bitrate_for_codec(1000, EncoderCodec::kH264) == 1000,
            "H.264 is never scaled");
}

bool test_hevc_budget_applies_share_after_the_h264_ceiling() {
    using redclaw::capture::EncoderCodec;
    redclaw::capture::EncoderProfileRequest h264;
    // Desktop profiles budget for 30 fps; 5K30 is about 35000 kbps uncapped.
    h264.width = 5120;
    h264.height = 2880;
    h264.fps = 30;
    h264.workload = redclaw::capture::EncoderWorkload::kInteractiveDesktop;
    auto hevc = h264;
    hevc.preferred_codec = EncoderCodec::kHevc;

    redclaw::capture::EncoderConfigProfile h264_profile;
    redclaw::capture::EncoderConfigProfile hevc_profile;
    std::string error;
    const bool ok = redclaw::capture::build_desktop_encoder_profile(h264, &h264_profile, &error)
        && redclaw::capture::build_desktop_encoder_profile(hevc, &hevc_profile, &error);
    const std::uint32_t expected_hevc = (20000U * redclaw::capture::kHevcBitratePercentOfH264) / 100U;
    return expect_true(ok, std::string("5K desktop profiles should build: ") + error)
        && expect_true(h264_profile.target_bitrate_kbps == 20000, "5K H.264 should sit at the 20000 kbps ceiling")
        && expect_true(hevc_profile.target_bitrate_kbps == expected_hevc,
            "HEVC must take its share of the clamped H.264 budget, not hit the same ceiling")
        && expect_true(expected_hevc == 16000, "80% of 20000 kbps is 16000 kbps");
}

}  // namespace

int main() {
    bool ok = true;
    ok = test_low_latency_profile_rejects_invalid_dimensions() && ok;
    ok = test_low_latency_profile_interactive_defaults() && ok;
    ok = test_low_latency_profile_scales_bitrate_with_viewport_pixels() && ok;
    ok = test_viewport_encode_dimensions_fit_both_axes_and_manual_cap() && ok;
    ok = test_low_latency_profile_fast_action_has_higher_bitrate_and_shorter_gop() && ok;
    ok = test_low_latency_profile_uses_all_intra_at_one_fps() && ok;
    ok = test_interactive_desktop_bitrate_floor_preserves_clarity_before_cadence() && ok;
    ok = test_desktop_codec_budget_is_independent_of_submission_cadence() && ok;
    ok = test_still_reference_frame_receives_one_second_of_bits() && ok;
    ok = test_rate_override_is_released_before_the_context_can_be_freed() && ok;
    ok = test_optional_quality_hold_does_not_swallow_a_recovery_keyframe() && ok;
    ok = test_still_clock_wait_is_one_flush_then_abandon() && ok;
    ok = test_refresh_ticket_keeps_recovery_ahead_of_quality() && ok;
    ok = test_quality_candidate_record_rejects_a_stale_picture() && ok;
    ok = test_rejected_payload_still_requests_an_idr() && ok;
    ok = test_delayed_output_returns_its_original_refresh_ticket() && ok;
    ok = test_encoder_submission_tracking_limit_has_a_distinct_failure() && ok;
    ok = test_hevc_budget_is_lower_than_h264_for_the_same_pixels() && ok;
    ok = test_hevc_budget_applies_share_after_the_h264_ceiling() && ok;

    if (!ok) {
        return 1;
    }

    std::cout << "[PASS] redclaw_capture_encoder_low_latency_profile_tests" << '\n';
    return 0;
}
