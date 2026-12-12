#pragma once
#include "redclaw/capture/hardware_input_policy.h"

#include <cstdint>
#include "redclaw/capture/capture_recovery.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace redclaw::capture {

enum class CaptureBackendType {
	kUnknown,
	kDesktopDuplication,
	kWindowsGraphicsCapture,
	kGdiBitBlt,
};

enum class EncoderCodec {
	kH264,
	kHevc,
};

enum class EncoderRateControl {
	kCbr,
	kVbr,
};

enum class EncoderBackendType {
	kAuto,
	kNvenc,
	kQuickSync,
	kAmf,
	kSoftware,
};

enum class CaptureAdapterVendor {
	kUnknown,
	kIntel,
	kNvidia,
	kAmd,
};

enum class EncoderWorkload {
	kInteractiveDesktop,
	kFastAction,
};

struct EncoderProfileRequest {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t fps = 0;
	EncoderWorkload workload = EncoderWorkload::kInteractiveDesktop;
	EncoderCodec preferred_codec = EncoderCodec::kH264;
};

struct EncoderConfigProfile {
	EncoderCodec codec = EncoderCodec::kH264;
	EncoderWorkload workload = EncoderWorkload::kInteractiveDesktop;
	EncoderRateControl rate_control = EncoderRateControl::kCbr;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t fps = 0;
	std::uint32_t target_bitrate_kbps = 0;
	std::uint32_t max_bitrate_kbps = 0;
	std::uint32_t gop_length_frames = 0;
	std::uint32_t b_frames = 0;
	bool lookahead_enabled = false;
	bool repeat_headers = true;
	bool zero_latency_tuning = true;
};

struct EncoderBackendBridgeRequest {
	EncoderCodec codec = EncoderCodec::kH264;
	EncoderBackendType preferred_backend = EncoderBackendType::kAuto;
	EncoderBackendType excluded_hardware_backend = EncoderBackendType::kAuto;
	bool allow_hardware_fallback = true;
	// Automatic HEVC sets this false: CPU HEVC (libx265) is a diagnostic
	// option only, so a hardware failure must surface and fall back to H.264.
	bool allow_software_fallback = true;
	bool allow_hardware_frame_input = true;
	CaptureAdapterVendor capture_adapter_vendor = CaptureAdapterVendor::kUnknown;
};

struct EncoderBackendCapabilities {
	bool ffmpeg_runtime_available = false;
	bool nvenc_available = false;
	bool quicksync_available = false;
	bool amf_available = false;
	bool software_available = true;
	// Encoder names present in this FFmpeg build. A name is not proof that the
	// GPU/driver can open an HEVC session; the first real open decides.
	bool hevc_nvenc_available = false;
	bool hevc_quicksync_available = false;
	bool hevc_amf_available = false;
	bool hevc_software_available = false;
};

// HEVC budgets are this percentage of the H.264 budget for the same pixels and
// nominal cadence. Unmeasured planning value; see DECISIONS.md D10 and
// docs/testing/hevc-bitrate-measurement.md.
inline constexpr std::uint32_t kHevcBitratePercentOfH264 = 80;

[[nodiscard]] std::uint32_t scale_bitrate_for_codec(
	std::uint32_t h264_bitrate_kbps,
	EncoderCodec codec) noexcept;

struct EncoderBackendBridgePlan {
	EncoderBackendType selected_backend = EncoderBackendType::kSoftware;
	bool fallback_applied = false;
	bool allow_hardware_frame_input = true;
	std::string reason;
};

enum class EncoderExecutionFailureCategory {
	kNone,
	kLibavcodecUnavailable,
	kInvalidConfig,
	kEncoderNotFound,
	kEncoderInitFailed,
	kFrameFormatUnsupported,
	kFrameSizeMismatch,
	kOutputNotReady,
	kEncodeFailed,
	kOutputResourceLimit,
	kForcedIdrUnavailable,
    kSubmissionTrackingLimit,
};

[[nodiscard]] constexpr bool encoder_execution_requires_restart(
    EncoderExecutionFailureCategory failure,
    bool running) noexcept {
    return !running || failure == EncoderExecutionFailureCategory::kEncoderInitFailed
        || failure == EncoderExecutionFailureCategory::kForcedIdrUnavailable
        || failure == EncoderExecutionFailureCategory::kSubmissionTrackingLimit;
}

// A full submission ledger requires a fresh context with the same codec.
[[nodiscard]] constexpr bool encoder_execution_requires_codec_fallback(
    EncoderExecutionFailureCategory failure,
    bool running) noexcept {
    return failure != EncoderExecutionFailureCategory::kSubmissionTrackingLimit
        && encoder_execution_requires_restart(failure, running);
}

enum class EncoderRateControlUpdateStatus {
	kApplied,
	kUnsupported,
	kFailed,
};

struct CapturedFrameNativeHandle;
struct CapturedFrame;

struct CaptureRegion {
	std::uint32_t x = 0;
	std::uint32_t y = 0;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint64_t revision = 1;
};

struct EncoderContentRect {
	std::uint32_t x = 0;
	std::uint32_t y = 0;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
};

struct CaptureDisplayDescriptor {
	std::string id;
	std::string name;
	std::string device_path;
	std::uint32_t adapter_index = 0;
	std::uint32_t output_index = 0;
	std::int64_t adapter_luid = 0;
	std::int32_t desktop_origin_x = 0;
	std::int32_t desktop_origin_y = 0;
	std::uint32_t pixel_width = 0;
	std::uint32_t pixel_height = 0;
	std::uint32_t rotation = 0;
	bool primary = false;
};

[[nodiscard]] std::vector<CaptureDisplayDescriptor> enumerate_capture_displays(
	std::string* error_detail = nullptr);
[[nodiscard]] CaptureRegion normalize_capture_region(
	CaptureRegion requested,
	std::uint32_t source_width,
	std::uint32_t source_height);
[[nodiscard]] CaptureRegion capture_region_from_normalized_bounds(
	std::uint16_t left,
	std::uint16_t top,
	std::uint16_t right,
	std::uint16_t bottom,
	std::uint32_t source_width,
	std::uint32_t source_height,
	std::uint64_t revision);
[[nodiscard]] EncoderContentRect resolve_capture_region_content_rect(
	const CaptureRegion& region,
	std::uint32_t canvas_width,
	std::uint32_t canvas_height);

// Preserve selection intent across catalog/frame size differences and recovery.
// Pixel bounds are derived from the actual source, never cached from a catalog.
struct CaptureRegionSelection {
    std::uint16_t left = 0;
    std::uint16_t top = 0;
    std::uint16_t right = 65535;
    std::uint16_t bottom = 65535;
    std::uint64_t revision = 1;

    [[nodiscard]] CaptureRegion resolve(std::uint32_t width, std::uint32_t height) const {
        return capture_region_from_normalized_bounds(
            left, top, right, bottom, width, height, revision);
    }
};

enum class CapturedFrameNativeHandleType {
	kNone,
	kD3D11Texture2D,
};

enum class EncoderRefreshReason : std::uint8_t {
    kNone = 0,
    kRecovery = 1,
    kQualityStill = 2,
};

struct EncoderRefreshTicket {
    std::uint64_t generation = 0;
    EncoderRefreshReason reason = EncoderRefreshReason::kNone;
};

// Local metadata for the input that produced a packet. An encode call can
// return a packet from an earlier input. No texture or buffer is retained here.
struct EncoderFrameSubmission {
    EncoderRefreshTicket refresh;
    std::uint64_t capture_sequence = 0;
    std::uint64_t capture_generation = 0;
    std::uint64_t geometry_revision = 0;
    CaptureRegion source_region{};
    std::uint64_t rate_revision = 0;
    std::uint32_t target_fps = 0;
    std::uint32_t target_bitrate_kbps = 0;
};

struct EncodedFramePacket {
	EncoderCodec codec = EncoderCodec::kH264;
	bool keyframe = false;
	std::uint64_t timestamp_ms = 0;
	std::vector<std::uint8_t> payload;
	// Local sender reservation, zero for callers without a bounded output pool.
	std::size_t payload_limit_bytes = 0;
    EncoderFrameSubmission submission{};
    // For an unassociated packet, the latest recovery input still awaiting
    // output for this capture and geometry. Zero means none is known.
    std::uint64_t pending_recovery_generation = 0;
};

// Cumulative CPU wall time, not GPU execution time. Local diagnostic schema v1.
// Scale sub-stages and bridge sub-stages are exclusive; scale_us includes its sub-stages.
struct GpuInputPreparationTiming {
    std::uint64_t frames = 0, scale_calls = 0, scale_us = 0;
    std::uint64_t scale_lock_wait_us = 0, scale_setup_us = 0;
    std::uint64_t scale_input_view_us = 0, scale_state_us = 0, scale_blt_us = 0;
    std::uint64_t frame_release_us = 0, frame_pool_us = 0, frame_map_us = 0;
    std::uint64_t copy_lock_wait_us = 0, copy_submit_us = 0;
};

struct EncoderExecutionDiagnostics {
	bool initialized = false;
	bool qsv_low_delay_brc = false;
	bool qsv_low_delay_brc_verified = false;
	// True when the backend accepted an option that turns forced keyframes
	// into IDR pictures (NVENC verifies it; others are best effort).
	bool forced_idr_option_applied = false;
	std::uint32_t configured_fps = 0;
	std::uint32_t configured_time_base_num = 0;
	std::uint32_t configured_time_base_den = 0;
	std::uint32_t configured_gop_frames = 0;
	std::uint32_t configured_bitrate_kbps = 0;
	std::int64_t last_submitted_pts = 0;
	std::int64_t last_output_pts = 0;
	EncoderBackendType backend = EncoderBackendType::kSoftware;
	std::string encoder_name;
	std::string input_mode;
	std::string capture_adapter_summary;
	bool hardware_frame_input_active = false;
    bool hardware_frame_input_confirmed = false;
    CaptureFrameDelivery requested_capture_delivery = CaptureFrameDelivery::kCpu;
    std::uint64_t hardware_input_attempt_count = 0, hardware_input_fallback_count = 0;
	bool d3d11_video_processor_scaling_active = false;
	bool gpu_to_cpu_readback_active = false;
	std::string hardware_input_block_reason;
	std::uint32_t encoded_frame_count = 0;
	std::uint32_t encoded_keyframe_count = 0;
	std::uint32_t keyframe_request_count = 0;
	std::uint32_t rate_control_update_attempt_count = 0;
	std::uint32_t rate_control_update_success_count = 0;
	std::uint32_t rate_control_update_unsupported_count = 0;
	std::uint32_t rate_control_update_failure_count = 0;
	bool rate_control_hot_update_supported = false;
	std::uint32_t active_target_bitrate_kbps = 0;
	std::uint32_t active_max_bitrate_kbps = 0;
	// True only when this packet was encoded with the one-second still budget.
	// A live rate-field write that the backend ignores does not set it.
	bool still_budget_applied = false;
	std::uint32_t dropped_frame_count = 0;
	std::uint32_t backpressure_event_count = 0;
	std::uint64_t total_input_prepare_us = 0;
	std::uint64_t total_bgra_to_yuv_us = 0;
	std::uint64_t total_send_frame_us = 0;
	std::uint64_t total_receive_packet_us = 0;
	std::uint64_t total_payload_copy_us = 0;
	std::uint64_t total_encode_us = 0;
    GpuInputPreparationTiming gpu_input_timing;
	EncoderExecutionFailureCategory last_failure = EncoderExecutionFailureCategory::kNone;
	std::string last_error_detail;
};

CaptureAdapterVendor detect_captured_frame_adapter_vendor(
	const CapturedFrame& frame,
	std::string* adapter_summary = nullptr);

class EncoderExecutionSession {
public:
	EncoderExecutionSession();
	~EncoderExecutionSession();

	bool start(
		const EncoderConfigProfile& profile,
		const EncoderBackendBridgePlan& bridge_plan,
		std::string* error_detail = nullptr);

	bool encode_bgra_frame(
		const CapturedFrame& frame,
		std::uint64_t timestamp_ms,
		EncodedFramePacket* packet,
		std::string* error_detail = nullptr,
        const EncoderFrameSubmission& submission = {});

	void request_keyframe();

	// The next forced IDR is a settled-desktop reference. Its bit budget is one
	// nominal second, then the live rate is restored for later frames.
	void request_still_reference();

	EncoderRateControlUpdateStatus update_rate_control(
		std::uint32_t target_bitrate_kbps,
		std::uint32_t max_bitrate_kbps,
		std::string* error_detail = nullptr);

	void stop();
	[[nodiscard]] bool is_running() const;
	[[nodiscard]] EncoderExecutionDiagnostics diagnostics() const;

private:
	class Impl;
	std::unique_ptr<Impl> impl_;
};

bool build_low_latency_encoder_profile(
	const EncoderProfileRequest& request,
	EncoderConfigProfile* profile,
	std::string* error_detail = nullptr);

// Desktop submission cadence is independent of the nominal 30-FPS codec budget
// and clock. Bitrate is rebased on the actual encoded dimensions, not cadence.
// GOP is counted in submitted frames, not elapsed seconds at a low source FPS.
bool build_desktop_encoder_profile(
	const EncoderProfileRequest& request,
	EncoderConfigProfile* profile,
	std::string* error_detail = nullptr);

// Bitrate for one held desktop picture. This is the nominal interactive budget
// at the profile clock, independent of a reduced submission cadence.
[[nodiscard]] std::uint32_t desktop_still_bitrate_kbps(
	std::uint32_t width,
	std::uint32_t height,
	EncoderCodec codec = EncoderCodec::kH264);

// One settled-desktop IDR has to carry the whole picture. The encoder clock
// stays at the nominal cadence, so a normal frame only receives one slice of
// that per-second budget. QuickSync applies the nominal bitrate to a one-frame
// clock. Other encoders keep the clock and raise the one-frame target so the
// same number of bits lands in the IDR. The buffer is at least one nominal
// second, which bounds that frame.
struct StillReferenceEncodeBudget {
	std::int64_t bit_rate = 0;
	std::int64_t max_rate = 0;
	int buffer_size = 0;
	int framerate_num = 0;
	int framerate_den = 1;
	bool single_frame_clock = false;
};

[[nodiscard]] StillReferenceEncodeBudget make_still_reference_encode_budget(
	std::int64_t bit_rate,
	std::int64_t max_rate,
	int buffer_size,
	int framerate_num,
	int framerate_den,
	std::uint32_t configured_fps,
	bool quicksync);

// Fields copied out of an encoder context so a one-frame override can be undone
// while that context is still alive.
struct EncoderRateFields {
	std::int64_t bit_rate = 0;
	std::int64_t max_rate = 0;
	int buffer_size = 0;
	int framerate_num = 0;
	int framerate_den = 1;
};

struct EncoderRateOverride {
	EncoderRateFields saved{};
	bool active = false;
};

// Writes the saved fields back into the live context, then clears the override.
// A second call does not write. Callers free the context only after this returns.
void release_encoder_rate_override(
	EncoderRateOverride* rate_override,
	EncoderRateFields* live_fields);

// A settled refresh is either a recovery IDR, one still-budget IDR, or an
// optional quality repeat that can wait. Recovery is never turned into a P frame.
enum class SettledRefreshAction {
	kForceRecoveryKeyframe,
	kEncodeStillReference,
	// Optional quality on a backend whose one-frame clock is not verified.
	// The packet is a normal IDR, and a later recovery frame may displace it.
	kEncodeOptionalQualityIdr,
	kSkipOptionalQuality,
};

struct SettledRefreshRequest {
	bool pacer_keyframe_required = false;
	bool settled = false;
	bool optional_quality = false;
	bool sharp_still_accepted_recently = false;
	// Extra one-second budget is off until that encoder path is verified.
	// Recovery and the first settled reference stay normal IDRs either way.
	bool still_budget_enabled = false;
};

// What to do with a QuickSync one-frame clock that has not returned its packet.
// One flush is the bound. After that, or when a recovery IDR is waiting, the
// temporary clock is abandoned and the nominal encoder is restored.
enum class StillClockPoll {
	kPacketReady,
	kNeedInput,
	kFailed,
};

enum class StillClockStep {
	kReturnPacketThenRestoreNominal,
	kFlushOnce,
	kAbandonAndRestoreNominal,
};

[[nodiscard]] StillClockStep next_still_clock_step(
	StillClockPoll poll,
	int flushes_already,
	bool recovery_requested);

[[nodiscard]] SettledRefreshAction resolve_settled_refresh_action(
	const SettledRefreshRequest& request);

inline constexpr std::uint64_t kEncoderRefreshGenerationMask = 0x00ffffffffffffffULL;

[[nodiscard]] inline std::uint64_t pack_encoder_refresh_ticket(EncoderRefreshTicket ticket) noexcept {
	return (ticket.generation & kEncoderRefreshGenerationMask)
		| (static_cast<std::uint64_t>(ticket.reason) << 56);
}

[[nodiscard]] inline EncoderRefreshTicket unpack_encoder_refresh_ticket(std::uint64_t packed) noexcept {
	return EncoderRefreshTicket{
		packed & kEncoderRefreshGenerationMask,
		static_cast<EncoderRefreshReason>((packed >> 56) & 0xff),
	};
}

// Reuse a recovery ticket for an unidentified output only when the encoder
// still holds that exact submission for the current picture.
[[nodiscard]] inline EncoderRefreshTicket publish_encoder_refresh_ticket(
    EncoderRefreshTicket current,
    std::uint64_t completed_generation,
    EncoderRefreshReason requested,
    std::uint64_t pending_recovery_generation = 0) noexcept {
    if (current.reason == EncoderRefreshReason::kRecovery
        && current.generation > completed_generation
        && (requested == EncoderRefreshReason::kQualityStill
            || (requested == EncoderRefreshReason::kRecovery
                && current.generation == pending_recovery_generation))) {
        return current;
    }
    return {current.generation + 1, requested};
}

[[nodiscard]] inline bool frame_uses_still_send_deadline(bool quality_still_refresh) noexcept {
	return quality_still_refresh;
}

// The submit tag follows this encode, not a ticket that may still say quality
// after the pacer has already forced a recovery IDR.
[[nodiscard]] inline bool refresh_submission_is_optional_quality(
	SettledRefreshAction action) noexcept {
	return action == SettledRefreshAction::kEncodeStillReference
		|| action == SettledRefreshAction::kEncodeOptionalQualityIdr;
}

[[nodiscard]] inline bool recovery_needs_encode_capacity(
	bool pacer_keyframe_required,
	EncoderRefreshTicket ticket,
	std::uint64_t completed_generation) noexcept {
	return pacer_keyframe_required
		|| (ticket.reason == EncoderRefreshReason::kRecovery
			&& ticket.generation > completed_generation);
}

[[nodiscard]] inline bool optional_quality_refresh_changes_source_state(
	bool refresh_due,
	bool hold_active) noexcept {
	return refresh_due && !hold_active;
}

// Zero means no refresh needs another encode. An admitted quality frame can
// finish sending while a newer recovery request remains eligible immediately.
[[nodiscard]] inline std::uint64_t scheduled_refresh_generation(
	EncoderRefreshTicket ticket,
	std::uint64_t completed_generation,
	std::uint64_t admitted_quality_generation = 0) noexcept {
	if (ticket.reason == EncoderRefreshReason::kNone || ticket.generation <= completed_generation) {
		return 0;
	}
	if (ticket.reason == EncoderRefreshReason::kQualityStill
		&& ticket.generation == admitted_quality_generation) {
		return 0;
	}
	return ticket.generation;
}

// The presented keyframe has to be the candidate itself, in the same playback
// session and capture generation. A later keyframe does not confirm it.
[[nodiscard]] inline bool quality_candidate_was_presented(
	std::uint64_t candidate_frame_id,
	std::uint64_t presented_keyframe_id,
	std::uint64_t candidate_playback_session,
	std::uint64_t feedback_playback_session,
	std::uint64_t candidate_playback_revision,
	std::uint64_t feedback_playback_revision,
	std::uint64_t candidate_capture_generation,
	std::uint64_t feedback_capture_generation) noexcept {
	return candidate_frame_id != 0
		&& candidate_capture_generation != 0
		&& presented_keyframe_id == candidate_frame_id
		&& feedback_playback_session == candidate_playback_session
		&& feedback_playback_revision == candidate_playback_revision
		&& feedback_capture_generation == candidate_capture_generation;
}

// One record. Callers copy it under the same lock they use to replace it.
struct QualityCandidateRecord {
	std::uint64_t frame_id = 0;
	std::uint64_t playback_session = 0;
	std::uint64_t playback_revision = 0;
	std::uint64_t capture_generation = 0;
	std::uint32_t bitrate_kbps = 0;
    std::uint64_t geometry_revision = 0;
    std::uint64_t refresh_generation = 0;
};

enum class QualityCandidateUpdate {
	kNone,
	kConfirm,
	kInvalidate,
};

struct QualityCandidateDecision {
	QualityCandidateUpdate update = QualityCandidateUpdate::kNone;
	std::uint32_t held_bitrate_kbps = 0;
};

// Confirmation uses the generation stored with this frame and the Host's
// current capture generation. A feedback field from another notice cannot
// confirm a picture the Host has already left.
[[nodiscard]] inline QualityCandidateDecision decide_quality_candidate(
	const QualityCandidateRecord& candidate,
	std::uint64_t presented_keyframe_id,
	std::uint64_t feedback_playback_session,
	std::uint64_t feedback_playback_revision,
	std::uint32_t playback_feedback_version,
	std::uint64_t host_capture_generation) noexcept {
	QualityCandidateDecision decision;
	if (candidate.frame_id == 0) {
		return decision;
	}
    const bool playback_changed = playback_feedback_version == 1
        && (feedback_playback_session != candidate.playback_session
            || feedback_playback_revision != candidate.playback_revision);
	const bool capture_changed = host_capture_generation != 0
		&& host_capture_generation != candidate.capture_generation;
	if (playback_changed || capture_changed) {
		decision.update = QualityCandidateUpdate::kInvalidate;
		return decision;
	}
	if (playback_feedback_version == 1
		&& host_capture_generation != 0
		&& quality_candidate_was_presented(
			candidate.frame_id,
			presented_keyframe_id,
			candidate.playback_session,
			feedback_playback_session,
			candidate.playback_revision,
			feedback_playback_revision,
			candidate.capture_generation,
			host_capture_generation)) {
		decision.update = QualityCandidateUpdate::kConfirm;
		decision.held_bitrate_kbps = candidate.bitrate_kbps;
	}
	return decision;
}

[[nodiscard]] inline bool quality_candidate_snapshot_unchanged(
	const QualityCandidateRecord& observed,
	const QualityCandidateRecord& current) noexcept {
	return observed.frame_id == current.frame_id
		&& observed.playback_session == current.playback_session
		&& observed.playback_revision == current.playback_revision
		&& observed.capture_generation == current.capture_generation
        && observed.geometry_revision == current.geometry_revision
		&& observed.refresh_generation == current.refresh_generation
		&& observed.bitrate_kbps == current.bitrate_kbps;
}

inline void invalidate_quality_candidate_if_current(
    const QualityCandidateRecord& observed,
    QualityCandidateRecord& current) noexcept {
    if (quality_candidate_snapshot_unchanged(observed, current)) {
        current = {};
    }
}

[[nodiscard]] bool sharp_still_hold_is_active(
	std::uint64_t accepted_ms,
	std::uint64_t now_ms,
	std::uint64_t hold_ms);

// A payload the sender refuses must be followed by an IDR. A rejected still
// keeps its one-second budget so the retry is not a normal soft keyframe.
struct RejectedPayloadRearm {
	bool force_keyframe = false;
	bool still_reference = false;
};

[[nodiscard]] RejectedPayloadRearm rearm_after_rejected_payload(
	bool submitted_still_reference);

[[nodiscard]] std::uint32_t resolve_interactive_desktop_bitrate_floor_kbps(
	std::uint32_t width,
	std::uint32_t height,
	std::uint32_t fps,
	EncoderCodec codec = EncoderCodec::kH264);

bool resolve_viewport_encode_dimensions(
	std::uint32_t source_width,
	std::uint32_t source_height,
	std::uint32_t viewport_width,
	std::uint32_t viewport_height,
	std::uint32_t configured_max_width,
	std::uint32_t* encode_width,
	std::uint32_t* encode_height,
	std::string* error_detail = nullptr);

bool detect_encoder_backend_capabilities(
	EncoderBackendCapabilities* capabilities,
	std::string* error_detail = nullptr);

// Result of really opening one hardware HEVC encoder. `attempted` is false when
// the encoder is not compiled in or is disabled, in which case `available` is
// false and `detail` says why it was skipped.
struct EncoderOpenProbe {
	bool attempted = false;
	bool available = false;
	std::string detail;
};

struct HevcHardwareEncoderProbe {
	EncoderOpenProbe nvenc;
	EncoderOpenProbe quicksync;
	EncoderOpenProbe amf;

	[[nodiscard]] bool any_available() const noexcept {
		return nvenc.available || quicksync.available || amf.available;
	}
};

// Opens (and immediately closes) a small hardware HEVC encoder session for each
// backend whose FFmpeg encoder name is present in `capabilities`. The name
// check in detect_encoder_backend_capabilities proves only that FFmpeg was
// built with the encoder, not that this GPU and driver can run it. Intended to
// run once at Host startup; it does not change encoder selection.
bool probe_hevc_hardware_encoders(
	const EncoderBackendCapabilities& capabilities,
	HevcHardwareEncoderProbe* probe);

bool build_encoder_backend_bridge_plan(
	const EncoderBackendBridgeRequest& request,
	const EncoderBackendCapabilities& capabilities,
	EncoderBackendBridgePlan* plan,
	std::string* error_detail = nullptr);

// Give the Controller's first viewport request a bounded opportunity to arrive
// before opening a hardware encoder. This avoids an immediate full-size ->
// viewport-size teardown/reopen while still supporting headless Controllers.
[[nodiscard]] bool should_defer_initial_encoder_start_for_viewport(
	bool encoder_started,
	bool viewport_ready,
	std::uint64_t required_channels_ready_at_ms,
	std::uint64_t now_ms,
	std::uint64_t grace_ms) noexcept;

// Hardware encoder/driver teardown cannot be assumed reliable while a process
// remains live across the supported Windows backends. Preserve the active
// session and let the Controller scale its output; software encoders may still
// be rebuilt.
[[nodiscard]] bool should_preserve_encoder_during_live_reconfiguration(
	EncoderBackendType active_backend,
	bool encoder_started,
	bool resolution_change_requested,
	bool rate_restart_requested) noexcept;

bool start_encoder_execution_from_bridge(
	const EncoderProfileRequest& profile_request,
	const EncoderBackendBridgeRequest& bridge_request,
	EncoderExecutionSession* session,
	EncoderBackendBridgePlan* resolved_plan,
	std::string* error_detail = nullptr);

bool start_encoder_execution_from_bridge(
	const EncoderConfigProfile& profile,
	const EncoderBackendBridgeRequest& bridge_request,
	EncoderExecutionSession* session,
	EncoderBackendBridgePlan* resolved_plan,
	std::string* error_detail = nullptr);


struct CaptureAdapterIdentity {
    CaptureAdapterVendor vendor = CaptureAdapterVendor::kUnknown;
    std::string summary;
};

struct CaptureSessionConfig {
	// Local evidence only, not a runtime-profile or wire setting.
	std::string local_evidence_directory;
	std::uint32_t adapter_index = 0;
	std::uint32_t output_index = 0;
	std::string display_id;
	std::uint32_t frame_acquire_timeout_ms = 250;
	CaptureBackendType preferred_backend = CaptureBackendType::kDesktopDuplication;
	bool fallback_enabled = true;
    CaptureFrameDelivery frame_delivery = CaptureFrameDelivery::kCpu;
	std::uint32_t max_consecutive_failures_before_fallback = 5;
};

struct CaptureHealthSignals {
	std::uint32_t consecutive_failures = 0;
	CaptureBackendType backend = CaptureBackendType::kUnknown;
};

struct CaptureFallbackDecision {
	bool should_switch_backend = false;
	std::string reason;
};

CaptureFallbackDecision evaluate_capture_fallback_decision(
	const CaptureHealthSignals& signals,
	const CaptureSessionConfig& config);

struct CaptureGeometryUpdateDecision {
	bool valid = false;
	bool changed = false;
	std::uint64_t next_revision = 0;
};

CaptureGeometryUpdateDecision evaluate_capture_geometry_update(
	std::uint32_t current_width,
	std::uint32_t current_height,
	std::uint32_t next_width,
	std::uint32_t next_height,
	std::uint64_t current_revision);

struct CaptureBackendTelemetry {
	CaptureAvailability availability = CaptureAvailability::kStopped;
	CaptureFailure last_failure;
	CaptureDesktopContext failure_desktop_context;
	std::uint64_t generation = 0;
	std::uint32_t dda_rebuild_count = 0;
	CaptureBackendType active_backend = CaptureBackendType::kUnknown;
	std::uint32_t backend_switch_count = 0;
	std::uint32_t fallback_attempt_count = 0;
	std::string last_fallback_reason;
	std::uint32_t consecutive_timeouts = 0;
	std::uint32_t consecutive_failures = 0;
	std::uint32_t stale_frame_count = 0;
	double black_frame_ratio = 0.0;
	double frame_present_delta_ms = 0.0;
	std::uint32_t total_capture_attempt_count = 0;
	std::uint32_t total_timeout_count = 0;
	std::uint64_t total_accumulated_frames = 0;
	std::uint32_t last_accumulated_frames = 0;
	std::uint64_t total_capture_wait_us = 0;
    // Local DDA wait diagnostics v1: driver probes and waits outside the device.
    std::uint64_t dda_acquire_poll_count = 0, dda_external_wait_count = 0;
	std::uint64_t total_capture_copy_us = 0;
	std::uint64_t native_texture_pool_create_count = 0;
	std::uint64_t native_texture_pool_reuse_count = 0;
	std::uint64_t native_texture_pool_exhaustion_count = 0;
    // Session-lifetime pool counters; copy/allocation counters follow backend telemetry.
    std::uint64_t cpu_frame_pool_acquisitions = 0, cpu_frame_pool_exhaustion_count = 0;
    std::uint64_t cpu_frame_pool_retained_bytes = 0;
    std::uint64_t cpu_buffer_allocation_count = 0, cpu_frame_copy_count = 0;
    std::uint64_t gpu_readback_count = 0, native_frame_copy_count = 0;
	std::uint64_t frame_pool_recreate_count = 0;
	std::uint64_t total_frame_pool_recreate_us = 0;
	double last_frame_pool_recreate_ms = 0.0;
	double last_capture_wait_ms = 0.0;
	double last_capture_copy_ms = 0.0;
	std::uint32_t total_frames_observed = 0;
};

struct CaptureStabilityRunConfig {
	CaptureSessionConfig capture_config;
	std::uint32_t run_duration_seconds = 1800;
	std::uint32_t max_consecutive_timeouts = 120;
	std::uint32_t max_consecutive_failures = 5;
};

struct CaptureStabilityRunResult {
	bool ok = false;
	std::string error;
	CaptureBackendType backend = CaptureBackendType::kUnknown;
	std::uint32_t backend_switch_count = 0;
	std::uint32_t fallback_attempt_count = 0;
	std::uint32_t frames_captured = 0;
	std::uint32_t capture_attempts = 0;
	std::uint32_t timeout_count = 0;
	std::uint32_t failure_count = 0;
	std::uint32_t max_consecutive_timeouts_seen = 0;
	std::uint32_t max_consecutive_failures_seen = 0;
	std::uint32_t stale_frame_count = 0;
	double black_frame_ratio = 0.0;
	double frame_present_delta_ms = 0.0;
	double average_fps = 0.0;
	std::uint64_t run_duration_ms = 0;
};

bool run_capture_stability_probe(
	const CaptureStabilityRunConfig& config,
	CaptureStabilityRunResult* result,
	std::string* error_detail = nullptr);

struct CapturedFrame {
    // Optional process-local trace stamps; not part of the captured image or wire format.
    std::uint64_t local_capture_begin_us = 0, local_capture_end_us = 0, local_capture_ready_us = 0;
	std::uint64_t capture_generation = 0;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t row_pitch = 0;
	bool bgra = false;
	std::int32_t desktop_origin_x = 0;
	std::int32_t desktop_origin_y = 0;
	std::uint32_t desktop_width = 0;
	std::uint32_t desktop_height = 0;
	std::uint32_t desktop_rotation = 0;
	std::uint64_t desktop_geometry_revision = 0;
	CaptureRegion source_region;
	std::vector<std::uint8_t> data;
    std::shared_ptr<const CaptureAdapterIdentity> adapter_identity;
	CapturedFrameNativeHandleType native_handle_type = CapturedFrameNativeHandleType::kNone;
	std::shared_ptr<CapturedFrameNativeHandle> native_handle;
};

class CapturedFramePool;

class WindowsCaptureSession {
public:
	WindowsCaptureSession();
	~WindowsCaptureSession();

	bool start(const CaptureSessionConfig& config, std::string* error_detail = nullptr);
    // Capture thread only. Empty means bounded backpressure; no capture was attempted.
    std::shared_ptr<CapturedFrame> acquireFrame();
    bool captureFrame(CapturedFrame* frame, std::string* error_detail = nullptr,
                      bool require_cpu_pixels = false);
	void retryCapture();
    // May be called by the encoder; applied by capture at the next frame boundary.
    void configureFrameDelivery(CaptureFrameDelivery delivery);
    // Capture worker restarts at a planned generation boundary.
    bool encoderInputRestartPending() const;
    void configureEncoderInput(EncoderCodec codec, EncoderBackendType backend);
	void stop();
	bool isRunning() const;
	CaptureBackendType activeBackend() const;
	CaptureBackendTelemetry telemetry() const;

private:
	friend struct CaptureSessionTestAccess;
	class Impl;
	std::unique_ptr<Impl> impl_;
    std::unique_ptr<CapturedFramePool> frame_pool_;
};

struct DdaCapturePocResult {
	bool ok = false;
	std::string error;
	std::string output_file_path;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	bool bgra_frame = false;
};

DdaCapturePocResult run_dda_min_capture_poc(const std::string& output_file_path, std::uint32_t timeout_ms = 3000);

std::string_view module_name();
}
