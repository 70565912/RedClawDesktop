#include "redclaw/capture/capture_module.h"
#include "redclaw/protocol/hevc_access_unit.h"

#include <chrono>
#include "redclaw/capture/capture_cursor.h"
#include "capture_cursor_d3d11.h"
#include "capture_d3d11.h"
#include "dda_frame_wait.h"
#include "capture_backend.h"
#include "redclaw/capture/captured_frame_pool.h"
#include "capture_failure_evidence.h"
#include "submitted_encoder_frame.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <roapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/base.h>
#include "redclaw/diag/pointer_geometry_diagnostics.h"
#endif

#if __has_include(<libavcodec/avcodec.h>) && __has_include(<libavutil/buffer.h>) && __has_include(<libavutil/error.h>) && __has_include(<libavutil/frame.h>) && __has_include(<libavutil/hwcontext.h>) && __has_include(<libavutil/opt.h>)
#define REDCLAW_CAPTURE_HAS_LIBAVCODEC 1
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
}
#else
#define REDCLAW_CAPTURE_HAS_LIBAVCODEC 0
#endif

#if defined(_WIN32) && REDCLAW_CAPTURE_HAS_LIBAVCODEC && __has_include(<libavutil/hwcontext_d3d11va.h>)
#define REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT 1
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#else
#define REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT 0
#endif

#if REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT && __has_include(<libavutil/hwcontext_qsv.h>) && __has_include(<mfxvideo.h>)
#define REDCLAW_CAPTURE_HAS_QSV_HWCONTEXT 1
extern "C" {
#include <libavutil/hwcontext_qsv.h>
}
#else
#define REDCLAW_CAPTURE_HAS_QSV_HWCONTEXT 0
#endif

#if __has_include(<libswscale/swscale.h>)
#define REDCLAW_CAPTURE_HAS_LIBSWSCALE 1
extern "C" {
#include <libswscale/swscale.h>
}
#else
#define REDCLAW_CAPTURE_HAS_LIBSWSCALE 0
#endif

namespace redclaw::capture {

#ifdef _WIN32
using Microsoft::WRL::ComPtr;

#else
struct CapturedFrameNativeHandle {};
#endif

namespace {

void prepare_capture_cpu_buffer(CapturedFrame& frame, CaptureFrameStageTelemetry* stage) {
    const auto bytes = static_cast<std::size_t>(frame.row_pitch) * frame.height;
    if (frame.data.size() != bytes) {
        const auto previous_capacity = frame.data.capacity();
        if (previous_capacity != bytes) {
            std::vector<std::uint8_t>(bytes).swap(frame.data);
            if (stage) stage->cpu_buffer_allocated = bytes != 0;
        } else {
            frame.data.resize(bytes);
        }
    }
}

void assign_error(std::string value, std::string* error_detail) {
    if (error_detail != nullptr) {
        *error_detail = std::move(value);
    }
}

std::uint32_t clamp_u32(std::uint32_t value, std::uint32_t min_value, std::uint32_t max_value) {
    return std::max(min_value, std::min(value, max_value));
}

bool is_hardware_encoder_backend(EncoderBackendType backend) {
    return backend == EncoderBackendType::kNvenc
        || backend == EncoderBackendType::kQuickSync
        || backend == EncoderBackendType::kAmf;
}

bool captured_frame_has_cpu_bgra_pixels(const CapturedFrame& frame) {
    if (!frame.bgra || frame.width == 0 || frame.height == 0) {
        return false;
    }

    const std::size_t min_row_bytes = static_cast<std::size_t>(frame.width) * 4U;
    if (frame.row_pitch < min_row_bytes) {
        return false;
    }

    const std::size_t min_frame_bytes = static_cast<std::size_t>(frame.row_pitch)
        * static_cast<std::size_t>(frame.height);
    return frame.data.size() >= min_frame_bytes;
}

std::string describe_capture_adapter_vendor(CaptureAdapterVendor vendor) {
    switch (vendor) {
    case CaptureAdapterVendor::kIntel:
        return "Intel";
    case CaptureAdapterVendor::kNvidia:
        return "NVIDIA";
    case CaptureAdapterVendor::kAmd:
        return "AMD";
    case CaptureAdapterVendor::kUnknown:
        return "unknown";
    }
    return "unknown";
}

#ifdef _WIN32
std::string describe_encoder_backend(EncoderBackendType backend);

constexpr std::uint32_t kDxgiVendorIdIntel = 0x8086U;
constexpr std::uint32_t kDxgiVendorIdNvidia = 0x10DEU;
constexpr std::uint32_t kDxgiVendorIdAmd = 0x1002U;
constexpr std::size_t kDdaNativeTexturePoolSize = 4;
// Capture, latest pending and encoding may each retain a distinct frame.
constexpr std::size_t kWgcNativeTexturePoolSize = 3;
constexpr std::int32_t kWgcFramePoolSize = 2;
constexpr std::uint32_t kMaxWgcFramePoolRecreatesPerCapture = 4;

struct DxgiAdapterIdentity {
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    LUID luid{};
    std::string description;
};

std::string wide_to_utf8(const wchar_t* value) {
    if (value == nullptr || *value == L'\0') {
        return {};
    }

    const int length = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) {
        return {};
    }

    std::vector<char> buffer(static_cast<std::size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value, -1, buffer.data(), length, nullptr, nullptr) <= 0) {
        return {};
    }

    return std::string(buffer.data());
}

std::string format_hex_u32(std::uint32_t value) {
    std::ostringstream stream;
    stream << "0x" << std::hex << std::uppercase << value;
    return stream.str();
}

std::string format_luid(const LUID& luid) {
    std::ostringstream stream;
    stream << "0x"
           << std::hex
           << std::uppercase
           << static_cast<std::uint32_t>(luid.HighPart)
           << ":"
           << static_cast<std::uint32_t>(luid.LowPart);
    return stream.str();
}

CaptureAdapterVendor classify_dxgi_vendor(std::uint32_t vendor_id) {
    switch (vendor_id) {
    case kDxgiVendorIdIntel:
        return CaptureAdapterVendor::kIntel;
    case kDxgiVendorIdNvidia:
        return CaptureAdapterVendor::kNvidia;
    case kDxgiVendorIdAmd:
        return CaptureAdapterVendor::kAmd;
    default:
        return CaptureAdapterVendor::kUnknown;
    }
}

std::string describe_dxgi_vendor(std::uint32_t vendor_id) {
    return describe_capture_adapter_vendor(classify_dxgi_vendor(vendor_id));
}

std::optional<std::uint32_t> expected_dxgi_vendor_for_backend(EncoderBackendType backend) {
    switch (backend) {
    case EncoderBackendType::kNvenc:
        return kDxgiVendorIdNvidia;
    case EncoderBackendType::kQuickSync:
        return kDxgiVendorIdIntel;
    case EncoderBackendType::kAmf:
        return kDxgiVendorIdAmd;
    case EncoderBackendType::kAuto:
    case EncoderBackendType::kSoftware:
        return std::nullopt;
    }

    return std::nullopt;
}

bool query_d3d11_device_adapter_identity(
    ID3D11Device* device,
    DxgiAdapterIdentity* identity,
    std::string* error_detail) {
    if (device == nullptr || identity == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "D3D11 device adapter query requires non-null inputs";
        }
        return false;
    }

    ComPtr<IDXGIDevice> dxgi_device;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) || dxgi_device == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "failed to query IDXGIDevice from D3D11 device";
        }
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi_device->GetAdapter(&adapter)) || adapter == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "failed to query DXGI adapter from D3D11 device";
        }
        return false;
    }

    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc))) {
        if (error_detail != nullptr) {
            *error_detail = "failed to read DXGI adapter description";
        }
        return false;
    }

    identity->vendor_id = desc.VendorId;
    identity->device_id = desc.DeviceId;
    identity->luid = desc.AdapterLuid;
    identity->description = wide_to_utf8(desc.Description);
    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
}

std::string format_dxgi_adapter_identity(const DxgiAdapterIdentity& identity) {
    std::ostringstream stream;
    stream << "description=" << (identity.description.empty() ? std::string("unknown") : identity.description)
           << ",vendor=" << describe_dxgi_vendor(identity.vendor_id)
           << "(" << format_hex_u32(identity.vendor_id) << ")"
           << ",device=" << format_hex_u32(identity.device_id)
           << ",luid=" << format_luid(identity.luid);
    return stream.str();
}

std::shared_ptr<const CaptureAdapterIdentity> capture_adapter_identity(ID3D11Device* device) {
    DxgiAdapterIdentity identity;
    std::string error;
    if (!query_d3d11_device_adapter_identity(device, &identity, &error)) return {};
    return std::make_shared<const CaptureAdapterIdentity>(CaptureAdapterIdentity{
        classify_dxgi_vendor(identity.vendor_id), format_dxgi_adapter_identity(identity)});
}


bool is_native_frame_backend_vendor_compatible(
    const CapturedFrame& frame,
    EncoderBackendType backend,
    std::string* adapter_summary,
    std::string* block_reason) {
    auto* native = unwrap_d3d11_native_handle(frame);
    if (native == nullptr || native->d3d11_device == nullptr) {
        return true;
    }

    DxgiAdapterIdentity identity;
    std::string adapter_error;
    if (!query_d3d11_device_adapter_identity(native->d3d11_device.Get(), &identity, &adapter_error)) {
        if (adapter_summary != nullptr) {
            *adapter_summary = adapter_error;
        }
        return true;
    }

    if (adapter_summary != nullptr) {
        *adapter_summary = format_dxgi_adapter_identity(identity);
    }

    const auto expected_vendor = expected_dxgi_vendor_for_backend(backend);
    if (!expected_vendor.has_value() || identity.vendor_id == 0 || identity.vendor_id == expected_vendor.value()) {
        return true;
    }

    if (block_reason != nullptr) {
        *block_reason = "skipping D3D11 hardware-frame input for "
            + describe_encoder_backend(backend)
            + " because capture adapter "
            + format_dxgi_adapter_identity(identity)
            + " does not match expected vendor "
            + describe_dxgi_vendor(expected_vendor.value())
            + " (" + format_hex_u32(expected_vendor.value()) + ")";
    }
    return false;
}

#else
CapturedFrameNativeHandle* unwrap_d3d11_native_handle(const CapturedFrame&) {
    return nullptr;
}
#endif

bool validate_encoder_request(const EncoderProfileRequest& request, std::string* error_detail) {
    if (request.width == 0 || request.height == 0 || request.fps == 0) {
        if (error_detail != nullptr) {
            *error_detail = "encoder profile request requires non-zero width/height/fps";
        }
        return false;
    }

    if (request.fps > 240) {
        if (error_detail != nullptr) {
            *error_detail = "fps out of supported range (max 240)";
        }
        return false;
    }

    return true;
}

std::optional<std::string> read_env_value(const char* key) {
#ifdef _WIN32
    char* buffer = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&buffer, &length, key) != 0 || buffer == nullptr) {
        return std::nullopt;
    }

    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string(value);
#endif
}

bool is_env_truthy(const char* key) {
    const auto value = read_env_value(key);
    if (!value.has_value()) {
        return false;
    }

    return value.value() == "1"
        || value.value() == "true"
        || value.value() == "TRUE"
        || value.value() == "on"
        || value.value() == "ON";
}

bool is_env_falsy(const char* key) {
    const auto value = read_env_value(key);
    if (!value.has_value()) {
        return false;
    }

    return value.value() == "0"
        || value.value() == "false"
        || value.value() == "FALSE"
        || value.value() == "off"
        || value.value() == "OFF";
}

bool is_backend_usable(EncoderBackendType backend, const EncoderBackendCapabilities& capabilities) {
    if (backend == EncoderBackendType::kNvenc) {
        return capabilities.ffmpeg_runtime_available && capabilities.nvenc_available;
    }
    if (backend == EncoderBackendType::kQuickSync) {
        return capabilities.ffmpeg_runtime_available && capabilities.quicksync_available;
    }
    if (backend == EncoderBackendType::kAmf) {
        return capabilities.ffmpeg_runtime_available && capabilities.amf_available;
    }
    if (backend == EncoderBackendType::kSoftware) {
        return capabilities.software_available;
    }
    return false;
}

bool is_backend_usable_for_codec(
    EncoderBackendType backend,
    EncoderCodec codec,
    const EncoderBackendCapabilities& capabilities) {
    if (!is_backend_usable(backend, capabilities)) {
        return false;
    }
    if (codec != EncoderCodec::kHevc) {
        return true;
    }
    switch (backend) {
    case EncoderBackendType::kNvenc: return capabilities.hevc_nvenc_available;
    case EncoderBackendType::kQuickSync: return capabilities.hevc_quicksync_available;
    case EncoderBackendType::kAmf: return capabilities.hevc_amf_available;
    case EncoderBackendType::kSoftware: return capabilities.hevc_software_available;
    case EncoderBackendType::kAuto: break;
    }
    return false;
}

bool is_hardware_backend(EncoderBackendType backend) {
    return backend == EncoderBackendType::kNvenc
        || backend == EncoderBackendType::kQuickSync
        || backend == EncoderBackendType::kAmf;
}

std::optional<EncoderBackendType> preferred_backend_for_capture_adapter_vendor(
    CaptureAdapterVendor capture_adapter_vendor) {
    switch (capture_adapter_vendor) {
    case CaptureAdapterVendor::kIntel:
        return EncoderBackendType::kQuickSync;
    case CaptureAdapterVendor::kNvidia:
        return EncoderBackendType::kNvenc;
    case CaptureAdapterVendor::kAmd:
        return EncoderBackendType::kAmf;
    case CaptureAdapterVendor::kUnknown:
        return std::nullopt;
    }

    return std::nullopt;
}

std::vector<EncoderBackendType> resolve_hardware_backend_priority_order(
    CaptureAdapterVendor capture_adapter_vendor) {
    std::vector<EncoderBackendType> ordered_backends;
    ordered_backends.reserve(3);

    const auto preferred_backend = preferred_backend_for_capture_adapter_vendor(capture_adapter_vendor);
    if (preferred_backend.has_value()) {
        ordered_backends.push_back(preferred_backend.value());
    }

    for (const EncoderBackendType backend : {
             EncoderBackendType::kNvenc,
             EncoderBackendType::kQuickSync,
             EncoderBackendType::kAmf,
         }) {
        if (preferred_backend.has_value() && preferred_backend.value() == backend) {
            continue;
        }

        ordered_backends.push_back(backend);
    }

    return ordered_backends;
}

std::string describe_encoder_backend(EncoderBackendType backend) {
    switch (backend) {
    case EncoderBackendType::kAuto:
        return "auto";
    case EncoderBackendType::kNvenc:
        return "NVENC";
    case EncoderBackendType::kQuickSync:
        return "QuickSync";
    case EncoderBackendType::kAmf:
        return "AMF";
    case EncoderBackendType::kSoftware:
        return "software";
    }

    return "unknown";
}

void disable_backend_capability(EncoderBackendType backend, EncoderBackendCapabilities* capabilities) {
    if (capabilities == nullptr) {
        return;
    }

    switch (backend) {
    case EncoderBackendType::kNvenc:
        capabilities->nvenc_available = false;
        break;
    case EncoderBackendType::kQuickSync:
        capabilities->quicksync_available = false;
        break;
    case EncoderBackendType::kAmf:
        capabilities->amf_available = false;
        break;
    case EncoderBackendType::kAuto:
    case EncoderBackendType::kSoftware:
        break;
    }
}

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC

std::string ffmpeg_error_to_string(int error_code) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_make_error_string(buffer, AV_ERROR_MAX_STRING_SIZE, error_code);
    return std::string(buffer);
}

std::size_t find_annex_b_start_code(
    const std::uint8_t* data,
    std::size_t size,
    std::size_t offset,
    std::size_t* prefix_size) {
    if (data == nullptr || offset >= size) {
        return size;
    }

    for (std::size_t index = offset; index + 3 < size; ++index) {
        if (data[index] != 0 || data[index + 1] != 0) {
            continue;
        }
        if (data[index + 2] == 1) {
            if (prefix_size != nullptr) {
                *prefix_size = 3;
            }
            return index;
        }
        if (index + 4 < size && data[index + 2] == 0 && data[index + 3] == 1) {
            if (prefix_size != nullptr) {
                *prefix_size = 4;
            }
            return index;
        }
    }

    return size;
}

bool payload_contains_h264_keyframe(const std::uint8_t* data, std::size_t size) {
    std::size_t offset = 0;
    while (offset < size) {
        std::size_t prefix_size = 0;
        const std::size_t start = find_annex_b_start_code(data, size, offset, &prefix_size);
        if (start == size) {
            break;
        }

        const std::size_t nal_index = start + prefix_size;
        if (nal_index >= size) {
            break;
        }

        const std::uint8_t nal_type = data[nal_index] & 0x1FU;
        if (nal_type == 5U) {
            return true;
        }

        offset = nal_index + 1;
    }

    return false;
}

bool packet_contains_keyframe(EncoderCodec codec, const AVPacket* packet) {
    if (packet == nullptr || packet->data == nullptr || packet->size <= 0) {
        return false;
    }
    const auto payload_size = static_cast<std::size_t>(packet->size);
    if (codec == EncoderCodec::kHevc) {
        return protocol::hevc_annex_b_contains_idr({packet->data, payload_size});
    }
    return (packet->flags & AV_PKT_FLAG_KEY) != 0
        || payload_contains_h264_keyframe(packet->data, payload_size);
}

bool configure_forced_idr(void* options, std::string_view encoder_name) {
    const char* option = nullptr;
    if (encoder_name == "h264_nvenc" || encoder_name == "hevc_nvenc" || encoder_name == "libx265") {
        option = "forced-idr";
    } else if (encoder_name == "hevc_qsv") {
        option = "forced_idr";
    }
    // FFmpeg 7.1 AMF HEVC does not turn our picture-type request into a
    // forced IDR. Leave it out until the backend can honor recovery.
    std::int64_t applied = 0;
    return options != nullptr && option != nullptr
        && av_opt_set_int(options, option, 1, 0) >= 0
        && av_opt_get_int(options, option, 0, &applied) >= 0 && applied == 1
        // x265 can emit CRA for an I picture if open GOP is enabled.
        && (encoder_name != "libx265" || av_opt_set(options, "x265-params", "open-gop=0", 0) >= 0);
}

AVCodecID resolve_ffmpeg_codec_id(EncoderCodec codec) {
    if (codec == EncoderCodec::kHevc) {
        return AV_CODEC_ID_HEVC;
    }
    return AV_CODEC_ID_H264;
}

std::vector<std::string> resolve_encoder_candidates(EncoderCodec codec, EncoderBackendType backend) {
    if (codec == EncoderCodec::kHevc) {
        if (backend == EncoderBackendType::kNvenc) {
            return {"hevc_nvenc"};
        }
        if (backend == EncoderBackendType::kQuickSync) {
            return {"hevc_qsv"};
        }
        if (backend == EncoderBackendType::kAmf) {
            return {"hevc_amf"};
        }
        return {"libx265"};
    }

    if (backend == EncoderBackendType::kNvenc) {
        return {"h264_nvenc"};
    }
    if (backend == EncoderBackendType::kQuickSync) {
        return {"h264_qsv"};
    }
    if (backend == EncoderBackendType::kAmf) {
        return {"h264_amf"};
    }
    return {"libx264", "libopenh264"};
}

bool has_any_encoder_named(const std::vector<std::string>& encoder_names) {
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    for (const std::string& encoder_name : encoder_names) {
        if (avcodec_find_encoder_by_name(encoder_name.c_str()) != nullptr) {
            return true;
        }
    }
#else
    (void)encoder_names;
#endif
    return false;
}

bool encoder_supports_pixel_format(const AVCodec* codec, AVPixelFormat pixel_format) {
    if (codec == nullptr) {
        return false;
    }

#if LIBAVCODEC_VERSION_MAJOR >= 62
    // Use the public query API on FFmpeg 8+; newer releases remove pix_fmts.
    const void* configurations = nullptr;
    if (avcodec_get_supported_config(
            nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configurations, nullptr) < 0) {
        return false;
    }
    const auto* pixel_formats = static_cast<const AVPixelFormat*>(configurations);
#else
    const AVPixelFormat* pixel_formats = codec->pix_fmts;
#endif
    if (pixel_formats == nullptr) {
        // Preserve the existing fallback when the codec does not enumerate formats.
        return false;
    }

    for (const AVPixelFormat* supported_format = pixel_formats;
         *supported_format != AV_PIX_FMT_NONE;
         ++supported_format) {
        if (*supported_format == pixel_format) {
            return true;
        }
    }

    return false;
}

AVPixelFormat resolve_encoder_cpu_pixel_format(
    const AVCodec* codec,
    EncoderBackendType backend) {
    // Match the QSV HEVC video-processor output during probe and initial open.
    // Some Intel drivers reject BGRA even when FFmpeg lists it for hevc_qsv.
    if (backend == EncoderBackendType::kQuickSync && codec != nullptr
        && codec->id == AV_CODEC_ID_HEVC && encoder_supports_pixel_format(codec, AV_PIX_FMT_NV12)) {
        return AV_PIX_FMT_NV12;
    }
    if (encoder_supports_pixel_format(codec, AV_PIX_FMT_BGRA)) {
        return AV_PIX_FMT_BGRA;
    }
    if (is_hardware_encoder_backend(backend)
        && encoder_supports_pixel_format(codec, AV_PIX_FMT_NV12)) {
        return AV_PIX_FMT_NV12;
    }
    if (encoder_supports_pixel_format(codec, AV_PIX_FMT_YUV420P)) {
        return AV_PIX_FMT_YUV420P;
    }
    if (encoder_supports_pixel_format(codec, AV_PIX_FMT_NV12)) {
        return AV_PIX_FMT_NV12;
    }
    return AV_PIX_FMT_YUV420P;
}

std::string describe_encoder_cpu_input_mode(AVPixelFormat format, bool scaled) {
    std::string mode;
    if (format == AV_PIX_FMT_BGRA || format == AV_PIX_FMT_BGR0) {
        mode = "bgra-direct";
    } else if (format == AV_PIX_FMT_NV12) {
        mode = "nv12-convert";
    } else {
        mode = "yuv420p-convert";
    }
    if (!scaled) {
        return mode;
    }
    return format == AV_PIX_FMT_BGRA || format == AV_PIX_FMT_BGR0
        ? "bgra-scale-direct"
        : "scale-" + mode;
}

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
std::string hw_device_type_to_string(AVHWDeviceType device_type) {
    const char* name = av_hwdevice_get_type_name(device_type);
    if (name == nullptr) {
        return "unknown";
    }

    return std::string(name);
}

const AVCodecHWConfig* find_encoder_hw_config(
    const AVCodec* codec,
    AVHWDeviceType device_type) {
    if (codec == nullptr) {
        return nullptr;
    }

    for (int index = 0;; ++index) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
        if (config == nullptr) {
            break;
        }

        if ((config->methods & (AV_CODEC_HW_CONFIG_METHOD_HW_FRAMES_CTX | AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) != 0
            && config->device_type == device_type) {
            return config;
        }
    }

    return nullptr;
}

struct EncoderHardwareInputPlan {
    AVHWDeviceType device_type = AV_HWDEVICE_TYPE_NONE;
    AVPixelFormat pixel_format = AV_PIX_FMT_NONE;
    std::string input_mode;
};

std::vector<AVHWDeviceType> resolve_encoder_hw_device_priority_order(EncoderBackendType backend) {
    switch (backend) {
    case EncoderBackendType::kNvenc:
        return {AV_HWDEVICE_TYPE_D3D11VA};
    case EncoderBackendType::kQuickSync:
        return {AV_HWDEVICE_TYPE_QSV, AV_HWDEVICE_TYPE_D3D11VA};
    case EncoderBackendType::kAmf:
        {
            std::vector<AVHWDeviceType> device_types;
            const AVHWDeviceType amf_device_type = av_hwdevice_find_type_by_name("amf");
            if (amf_device_type != AV_HWDEVICE_TYPE_NONE) {
                device_types.push_back(amf_device_type);
            }
            device_types.push_back(AV_HWDEVICE_TYPE_D3D11VA);
            return device_types;
        }
    default:
        return {};
    }
}

std::optional<EncoderHardwareInputPlan> resolve_encoder_hardware_input_plan(
    const AVCodec* codec,
    EncoderBackendType backend) {
    if (codec == nullptr || !is_hardware_encoder_backend(backend)) {
        return std::nullopt;
    }

    for (const AVHWDeviceType device_type : resolve_encoder_hw_device_priority_order(backend)) {
        if (const AVCodecHWConfig* config = find_encoder_hw_config(codec, device_type)) {
            EncoderHardwareInputPlan plan;
            plan.device_type = config->device_type;
            plan.pixel_format = config->pix_fmt;
            plan.input_mode = hw_device_type_to_string(plan.device_type) + "-hwframe";
            return plan;
        }

#if REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT && defined(_WIN32)
        if (device_type == AV_HWDEVICE_TYPE_D3D11VA && encoder_supports_pixel_format(codec, AV_PIX_FMT_D3D11)) {
            EncoderHardwareInputPlan plan;
            plan.device_type = AV_HWDEVICE_TYPE_D3D11VA;
            plan.pixel_format = AV_PIX_FMT_D3D11;
            plan.input_mode = "d3d11va-hwframe";
            return plan;
        }
#endif
    }

    return std::nullopt;
}
#endif

std::uint8_t clamp_to_u8(int value) {
    if (value < 0) {
        return 0;
    }
    if (value > 255) {
        return 255;
    }
    return static_cast<std::uint8_t>(value);
}

bool convert_bgra_to_encoder_frame(
    const CapturedFrame& frame,
    AVFrame* output_frame,
#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
    SwsContext** sws_context,
#endif
    std::string* error_detail) {
    if (output_frame == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "encoder output frame must be non-null";
        }
        return false;
    }

    const CaptureRegion source_region = normalize_capture_region(
        frame.source_region,
        frame.width,
        frame.height);
    const std::uint32_t source_width = source_region.width;
    const std::uint32_t source_height = source_region.height;
    const std::uint32_t output_width = static_cast<std::uint32_t>(output_frame->width);
    const std::uint32_t output_height = static_cast<std::uint32_t>(output_frame->height);
    const AVPixelFormat output_format = static_cast<AVPixelFormat>(output_frame->format);
    const EncoderContentRect content = resolve_capture_region_content_rect(
        source_region,
        output_width,
        output_height);
    const bool same_dimensions = source_width == output_width
        && source_height == output_height
        && content.x == 0 && content.y == 0;

    if (output_width == 0 || output_height == 0
        || source_width == 0 || source_height == 0
        || content.width == 0 || content.height == 0) {
        if (error_detail != nullptr) {
            *error_detail = "encoder output frame dimensions must be non-zero";
        }
        return false;
    }

    if (output_format == AV_PIX_FMT_BGRA || output_format == AV_PIX_FMT_BGR0) {
        for (std::uint32_t y = 0; y < output_height; ++y) {
            std::memset(
                output_frame->data[0] + static_cast<std::size_t>(y) * output_frame->linesize[0],
                0,
                static_cast<std::size_t>(output_width) * 4U);
        }
    } else if (output_format == AV_PIX_FMT_YUV420P) {
        for (std::uint32_t y = 0; y < output_height; ++y) {
            std::memset(output_frame->data[0] + static_cast<std::size_t>(y) * output_frame->linesize[0], 16, output_width);
        }
        for (std::uint32_t y = 0; y < output_height / 2U; ++y) {
            std::memset(output_frame->data[1] + static_cast<std::size_t>(y) * output_frame->linesize[1], 128, output_width / 2U);
            std::memset(output_frame->data[2] + static_cast<std::size_t>(y) * output_frame->linesize[2], 128, output_width / 2U);
        }
    } else if (output_format == AV_PIX_FMT_NV12) {
        for (std::uint32_t y = 0; y < output_height; ++y) {
            std::memset(output_frame->data[0] + static_cast<std::size_t>(y) * output_frame->linesize[0], 16, output_width);
        }
        for (std::uint32_t y = 0; y < output_height / 2U; ++y) {
            std::memset(output_frame->data[1] + static_cast<std::size_t>(y) * output_frame->linesize[1], 128, output_width);
        }
    }

    if ((output_format == AV_PIX_FMT_BGRA || output_format == AV_PIX_FMT_BGR0) && same_dimensions) {
        for (std::uint32_t y = 0; y < source_height; ++y) {
            const auto* src_row = frame.data.data()
                + static_cast<std::size_t>(source_region.y + y) * frame.row_pitch
                + static_cast<std::size_t>(source_region.x) * 4U;
            auto* dst_row = output_frame->data[0] + static_cast<std::size_t>(y) * output_frame->linesize[0];
            std::memcpy(dst_row, src_row, static_cast<std::size_t>(source_width) * 4);
        }

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
    if (sws_context == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "sws_context storage must be non-null";
        }
        return false;
    }

    *sws_context = sws_getCachedContext(
        *sws_context,
        static_cast<int>(source_width),
        static_cast<int>(source_height),
        AV_PIX_FMT_BGRA,
        static_cast<int>(content.width),
        static_cast<int>(content.height),
        output_format,
        SWS_FAST_BILINEAR,
        nullptr,
        nullptr,
        nullptr);
    if (*sws_context == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "sws_getCachedContext returned null";
        }
        return false;
    }

    std::uint8_t* src_data[4] = {
        const_cast<std::uint8_t*>(frame.data.data()
            + static_cast<std::size_t>(source_region.y) * frame.row_pitch
            + static_cast<std::size_t>(source_region.x) * 4U),
        nullptr,
        nullptr,
        nullptr};
    int src_linesize[4] = {static_cast<int>(frame.row_pitch), 0, 0, 0};

    std::uint8_t* destination_data[4] = {
        output_frame->data[0], output_frame->data[1], output_frame->data[2], output_frame->data[3]};
    if (output_format == AV_PIX_FMT_BGRA || output_format == AV_PIX_FMT_BGR0) {
        destination_data[0] += static_cast<std::size_t>(content.y) * output_frame->linesize[0]
            + static_cast<std::size_t>(content.x) * 4U;
    } else if (output_format == AV_PIX_FMT_YUV420P) {
        destination_data[0] += static_cast<std::size_t>(content.y) * output_frame->linesize[0] + content.x;
        destination_data[1] += static_cast<std::size_t>(content.y / 2U) * output_frame->linesize[1] + content.x / 2U;
        destination_data[2] += static_cast<std::size_t>(content.y / 2U) * output_frame->linesize[2] + content.x / 2U;
    } else if (output_format == AV_PIX_FMT_NV12) {
        destination_data[0] += static_cast<std::size_t>(content.y) * output_frame->linesize[0] + content.x;
        destination_data[1] += static_cast<std::size_t>(content.y / 2U) * output_frame->linesize[1] + content.x;
    }

    const int scaled_rows = sws_scale(
        *sws_context,
        src_data,
        src_linesize,
        0,
        static_cast<int>(source_height),
        destination_data,
        output_frame->linesize);
    if (scaled_rows != static_cast<int>(content.height)) {
        if (error_detail != nullptr) {
            *error_detail = "sws_scale did not convert the full frame";
        }
        return false;
    }

    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
#else
    if (!same_dimensions) {
        if (error_detail != nullptr) {
            *error_detail = "input frame scaling requires libswscale";
        }
        return false;
    }
    if (output_format != AV_PIX_FMT_YUV420P) {
        if (error_detail != nullptr) {
            *error_detail = "encoder output pixel format requires libswscale";
        }
        return false;
    }

    for (std::uint32_t y = 0; y < source_height; ++y) {
        const auto* src_row = frame.data.data() + static_cast<std::size_t>(y) * frame.row_pitch;
        auto* y_row = output_frame->data[0] + static_cast<std::size_t>(y) * output_frame->linesize[0];

        for (std::uint32_t x = 0; x < source_width; ++x) {
            const std::size_t src_index = static_cast<std::size_t>(x) * 4;
            const int b = src_row[src_index + 0];
            const int g = src_row[src_index + 1];
            const int r = src_row[src_index + 2];

            const int y_value = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
            y_row[x] = clamp_to_u8(y_value);
        }
    }

    for (std::uint32_t y = 0; y < source_height; y += 2) {
        const auto* src_row0 = frame.data.data() + static_cast<std::size_t>(y) * frame.row_pitch;
        const auto* src_row1 =
            frame.data.data() + static_cast<std::size_t>(std::min(y + 1, source_height - 1)) * frame.row_pitch;

        auto* u_row = output_frame->data[1] + static_cast<std::size_t>(y / 2) * output_frame->linesize[1];
        auto* v_row = output_frame->data[2] + static_cast<std::size_t>(y / 2) * output_frame->linesize[2];

        for (std::uint32_t x = 0; x < source_width; x += 2) {
            int r_sum = 0;
            int g_sum = 0;
            int b_sum = 0;

            for (std::uint32_t dy = 0; dy < 2; ++dy) {
                const auto* src_row = (dy == 0) ? src_row0 : src_row1;
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    const std::uint32_t sample_x = std::min(x + dx, source_width - 1);
                    const std::size_t src_index = static_cast<std::size_t>(sample_x) * 4;
                    b_sum += src_row[src_index + 0];
                    g_sum += src_row[src_index + 1];
                    r_sum += src_row[src_index + 2];
                }
            }

            const int r = r_sum / 4;
            const int g = g_sum / 4;
            const int b = b_sum / 4;

            const int u_value = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
            const int v_value = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;

            u_row[x / 2] = clamp_to_u8(u_value);
            v_row[x / 2] = clamp_to_u8(v_value);
        }
    }

    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
#endif
}

#endif

}  // namespace

CaptureRegion normalize_capture_region(
    CaptureRegion requested,
    std::uint32_t source_width,
    std::uint32_t source_height) {
    CaptureRegion normalized;
    normalized.revision = requested.revision == 0 ? 1 : requested.revision;
    if (source_width < 64 || source_height < 64) {
        return normalized;
    }
    if (requested.width == 0 || requested.height == 0) {
        requested = CaptureRegion{
            .x = 0,
            .y = 0,
            .width = source_width,
            .height = source_height,
            .revision = normalized.revision,
        };
    }
    normalized.x = (std::min)(requested.x, source_width - 64U) & ~1U;
    normalized.y = (std::min)(requested.y, source_height - 64U) & ~1U;
    const std::uint32_t available_width = source_width - normalized.x;
    const std::uint32_t available_height = source_height - normalized.y;
    normalized.width = std::clamp(requested.width, 64U, available_width) & ~1U;
    normalized.height = std::clamp(requested.height, 64U, available_height) & ~1U;
    normalized.width = (std::max)(64U, normalized.width);
    normalized.height = (std::max)(64U, normalized.height);
    return normalized;
}

CaptureRegion capture_region_from_normalized_bounds(
    std::uint16_t left,
    std::uint16_t top,
    std::uint16_t right,
    std::uint16_t bottom,
    std::uint32_t source_width,
    std::uint32_t source_height,
    std::uint64_t revision) {
    if (left >= right || top >= bottom) {
        return {};
    }
    const auto scale_floor = [](std::uint16_t value, std::uint32_t extent) {
        return static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(value) * extent / 65535ULL);
    };
    const auto scale_ceil = [](std::uint16_t value, std::uint32_t extent) {
        return static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(value) * extent + 65534ULL) / 65535ULL);
    };
    const std::uint32_t x = scale_floor(left, source_width);
    const std::uint32_t y = scale_floor(top, source_height);
    const std::uint32_t right_px = (std::min)(source_width, scale_ceil(right, source_width));
    const std::uint32_t bottom_px = (std::min)(source_height, scale_ceil(bottom, source_height));
    return normalize_capture_region(
        CaptureRegion{
            .x = x,
            .y = y,
            .width = right_px > x ? right_px - x : 0,
            .height = bottom_px > y ? bottom_px - y : 0,
            .revision = revision,
        },
        source_width,
        source_height);
}

EncoderContentRect resolve_capture_region_content_rect(
    const CaptureRegion& region,
    std::uint32_t canvas_width,
    std::uint32_t canvas_height) {
    EncoderContentRect rect;
    if (region.width == 0 || region.height == 0
        || canvas_width < 2 || canvas_height < 2) {
        return rect;
    }
    const double scale = (std::min)(
        static_cast<double>(canvas_width) / region.width,
        static_cast<double>(canvas_height) / region.height);
    rect.width = (std::max)(2U,
        static_cast<std::uint32_t>(static_cast<double>(region.width) * scale) & ~1U);
    rect.height = (std::max)(2U,
        static_cast<std::uint32_t>(static_cast<double>(region.height) * scale) & ~1U);
    rect.width = (std::min)(rect.width, canvas_width & ~1U);
    rect.height = (std::min)(rect.height, canvas_height & ~1U);
    rect.x = ((canvas_width - rect.width) / 2U) & ~1U;
    rect.y = ((canvas_height - rect.height) / 2U) & ~1U;
    return rect;
}

std::vector<CaptureDisplayDescriptor> enumerate_capture_displays(
    std::string* error_detail) {
    std::vector<CaptureDisplayDescriptor> displays;
#ifdef _WIN32
    ComPtr<IDXGIFactory1> factory;
    const HRESULT factory_hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(factory_hr) || factory == nullptr) {
        assign_error("CreateDXGIFactory1 failed while enumerating displays", error_detail);
        return displays;
    }
    for (std::uint32_t adapter_index = 0;; ++adapter_index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapter_index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (adapter == nullptr) {
            continue;
        }
        DXGI_ADAPTER_DESC1 adapter_desc{};
        adapter->GetDesc1(&adapter_desc);
        const std::int64_t luid =
            (static_cast<std::int64_t>(adapter_desc.AdapterLuid.HighPart) << 32)
            | adapter_desc.AdapterLuid.LowPart;
        for (std::uint32_t output_index = 0;; ++output_index) {
            ComPtr<IDXGIOutput> output;
            const HRESULT output_hr = adapter->EnumOutputs(output_index, &output);
            if (output_hr == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(output_hr) || output == nullptr) {
                continue;
            }
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) {
                continue;
            }
            const auto width = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
            const auto height = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
            if (width < 64 || height < 64) {
                continue;
            }
            CaptureDisplayDescriptor display;
            display.adapter_index = adapter_index;
            display.output_index = output_index;
            display.adapter_luid = luid;
            display.device_path = wide_to_utf8(desc.DeviceName);
            display.name = display.device_path.empty()
                ? "Display " + std::to_string(displays.size() + 1)
                : display.device_path;
            std::ostringstream id;
            id << std::hex << static_cast<std::uint64_t>(luid) << '-'
               << output_index;
            display.id = id.str();
            display.desktop_origin_x = desc.DesktopCoordinates.left;
            display.desktop_origin_y = desc.DesktopCoordinates.top;
            display.pixel_width = static_cast<std::uint32_t>(width);
            display.pixel_height = static_cast<std::uint32_t>(height);
            display.rotation = desc.Rotation == DXGI_MODE_ROTATION_ROTATE90 ? 90U
                : desc.Rotation == DXGI_MODE_ROTATION_ROTATE180 ? 180U
                : desc.Rotation == DXGI_MODE_ROTATION_ROTATE270 ? 270U
                : 0U;
            display.primary = desc.DesktopCoordinates.left == 0
                && desc.DesktopCoordinates.top == 0;
            displays.push_back(std::move(display));
        }
    }
#else
    (void)error_detail;
#endif
    if (displays.empty()) {
        assign_error("no attached desktop displays were found", error_detail);
    } else if (error_detail != nullptr) {
        error_detail->clear();
    }
    return displays;
}

std::uint32_t scale_bitrate_for_codec(
    std::uint32_t h264_bitrate_kbps,
    EncoderCodec codec) noexcept {
    if (codec != EncoderCodec::kHevc) {
        return h264_bitrate_kbps;
    }
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(h264_bitrate_kbps) * kHevcBitratePercentOfH264) / 100ULL);
}

std::uint32_t resolve_interactive_desktop_bitrate_floor_kbps(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t fps,
    EncoderCodec codec) {
    constexpr std::uint32_t kInteractiveBitrateFloorKbps = 400;
    constexpr std::uint32_t kInteractiveBitrateCeilingKbps = 20000;
    if (width == 0 || height == 0 || fps == 0) {
        return kInteractiveBitrateFloorKbps;
    }

    // Preserve the initial interactive-desktop quality budget for every frame
    // that Host still elects to send. Network adaptation must lower cadence
    // before it can lower this bitrate. One-FPS pacing requests IDR for every
    // selected latest frame, so it receives a higher independently-decodable
    // frame budget.
    const std::uint64_t pixels =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
    const std::uint64_t quality_floor_kbps = fps == 1
        ? (((pixels * 3ULL + 1ULL) / 2ULL) + 999ULL) / 1000ULL
        : (pixels * static_cast<std::uint64_t>(fps) * 8ULL) / 100000ULL;
    const std::uint32_t h264_floor_kbps = clamp_u32(
        static_cast<std::uint32_t>(std::min<std::uint64_t>(
            quality_floor_kbps,
            std::numeric_limits<std::uint32_t>::max())),
        kInteractiveBitrateFloorKbps,
        kInteractiveBitrateCeilingKbps);
    return clamp_u32(
        scale_bitrate_for_codec(h264_floor_kbps, codec),
        kInteractiveBitrateFloorKbps,
        kInteractiveBitrateCeilingKbps);
}

bool build_low_latency_encoder_profile(
    const EncoderProfileRequest& request,
    EncoderConfigProfile* profile,
    std::string* error_detail) {
    if (profile == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "profile output must be non-null";
        }
        return false;
    }

    if (!validate_encoder_request(request, error_detail)) {
        return false;
    }

    const std::uint64_t pixels_per_second =
        static_cast<std::uint64_t>(request.width) * static_cast<std::uint64_t>(request.height) * request.fps;

    std::uint32_t target_bitrate_kbps = 0;
    if (request.workload == EncoderWorkload::kFastAction) {
        target_bitrate_kbps = static_cast<std::uint32_t>(pixels_per_second / 180ULL);
        target_bitrate_kbps = scale_bitrate_for_codec(
            clamp_u32(target_bitrate_kbps, 6000, 35000), request.preferred_codec);
    } else {
        // Interactive desktop starts at approximately 0.08 bits per pixel for
        // H.264, clamped to the H.264 range; HEVC spends
        // kHevcBitratePercentOfH264 of the clamped value, so it stays below
        // H.264 even where H.264 hits the 20000 kbps ceiling.
        const std::uint32_t h264_target_kbps = clamp_u32(
            static_cast<std::uint32_t>(std::min<std::uint64_t>(
                (pixels_per_second * 8ULL) / 100000ULL,
                std::numeric_limits<std::uint32_t>::max())),
            resolve_interactive_desktop_bitrate_floor_kbps(
                request.width,
                request.height,
                request.fps,
                EncoderCodec::kH264),
            20000);
        target_bitrate_kbps = clamp_u32(
            scale_bitrate_for_codec(h264_target_kbps, request.preferred_codec),
            resolve_interactive_desktop_bitrate_floor_kbps(
                request.width,
                request.height,
                request.fps,
                request.preferred_codec),
            20000);
    }

    profile->codec = request.preferred_codec;
    profile->workload = request.workload;
    profile->rate_control = EncoderRateControl::kCbr;
    profile->width = request.width;
    profile->height = request.height;
    profile->fps = request.fps;
    profile->target_bitrate_kbps = target_bitrate_kbps;
    profile->max_bitrate_kbps = target_bitrate_kbps + (target_bitrate_kbps / 5);
    profile->gop_length_frames = std::max(2U,
        (request.workload == EncoderWorkload::kFastAction) ? request.fps : request.fps * 30);
    profile->b_frames = 0;
    profile->lookahead_enabled = false;
    profile->repeat_headers = true;
    profile->zero_latency_tuning = true;

    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
}

bool build_desktop_encoder_profile(
    const EncoderProfileRequest& request,
    EncoderConfigProfile* profile,
    std::string* error_detail) {
    if (!validate_encoder_request(request, error_detail)) {
        return false;
    }
    auto desktop_request = request;
    desktop_request.workload = EncoderWorkload::kInteractiveDesktop;
    // Hardware sessions may not support safe live rate changes. A resize at
    // low submission cadence must not lock their codec budget below the rate
    // needed when motion resumes. Size budget, clock and GOP from the same
    // nominal cadence; actual submission and network pacing stay independent.
    desktop_request.fps = 30;
    return build_low_latency_encoder_profile(desktop_request, profile, error_detail);
}

std::uint32_t desktop_still_bitrate_kbps(
    std::uint32_t width,
    std::uint32_t height,
    EncoderCodec codec) {
    EncoderProfileRequest request;
    request.width = width;
    request.height = height;
    request.fps = 30;
    request.workload = EncoderWorkload::kInteractiveDesktop;
    request.preferred_codec = codec;
    EncoderConfigProfile profile;
    if (!build_desktop_encoder_profile(request, &profile, nullptr)) {
        return 0;
    }
    return profile.target_bitrate_kbps;
}

StillReferenceEncodeBudget make_still_reference_encode_budget(
    std::int64_t bit_rate,
    std::int64_t max_rate,
    int buffer_size,
    int framerate_num,
    int framerate_den,
    std::uint32_t configured_fps,
    bool quicksync) {
    StillReferenceEncodeBudget budget;
    budget.bit_rate = bit_rate;
    budget.max_rate = max_rate;
    budget.buffer_size = buffer_size;
    budget.framerate_num = framerate_num > 0
        ? framerate_num
        : static_cast<int>(std::max(configured_fps, 1U));
    budget.framerate_den = framerate_den > 0 ? framerate_den : 1;
    if (bit_rate <= 0) {
        return budget;
    }

    const std::uint32_t fps = std::max(configured_fps, 1U);
    const std::int64_t one_second_bits = bit_rate;
    if (quicksync) {
        // A live QuickSync reset does not spend the second on one CBR frame.
        // The still path reopens the encoder at 1 FPS so Init sees that clock.
        // This budget remains for encoders that do honor a live rate change.
        budget.single_frame_clock = true;
        budget.framerate_num = 1;
        budget.framerate_den = 1;
    } else {
        const std::int64_t inflated = bit_rate * static_cast<std::int64_t>(fps);
        budget.bit_rate = inflated;
        budget.max_rate = inflated + (inflated / 5);
    }
    if (one_second_bits <= static_cast<std::int64_t>(std::numeric_limits<int>::max())
        && budget.buffer_size < static_cast<int>(one_second_bits)) {
        budget.buffer_size = static_cast<int>(one_second_bits);
    }
    return budget;
}

void release_encoder_rate_override(
    EncoderRateOverride* rate_override,
    EncoderRateFields* live_fields) {
    if (rate_override == nullptr) {
        return;
    }
    if (rate_override->active && live_fields != nullptr) {
        *live_fields = rate_override->saved;
    }
    rate_override->active = false;
}

SettledRefreshAction resolve_settled_refresh_action(const SettledRefreshRequest& request) {
    // Recovery, motion, and the first settled reference are ordinary IDRs.
    // Only an optional quality repeat may take the extra still budget, and
    // only on a backend whose one-frame clock has been verified.
    if (request.pacer_keyframe_required || !request.settled || !request.optional_quality) {
        return SettledRefreshAction::kForceRecoveryKeyframe;
    }
    if (request.sharp_still_accepted_recently) {
        return SettledRefreshAction::kSkipOptionalQuality;
    }
    if (!request.still_budget_enabled) {
        return SettledRefreshAction::kEncodeOptionalQualityIdr;
    }
    return SettledRefreshAction::kEncodeStillReference;
}

StillClockStep next_still_clock_step(
    StillClockPoll poll,
    int flushes_already,
    bool recovery_requested) {
    if (recovery_requested || poll == StillClockPoll::kFailed) {
        return StillClockStep::kAbandonAndRestoreNominal;
    }
    if (poll == StillClockPoll::kPacketReady) {
        return StillClockStep::kReturnPacketThenRestoreNominal;
    }
    if (flushes_already > 0) {
        return StillClockStep::kAbandonAndRestoreNominal;
    }
    return StillClockStep::kFlushOnce;
}

bool sharp_still_hold_is_active(
    std::uint64_t accepted_ms,
    std::uint64_t now_ms,
    std::uint64_t hold_ms) {
    return accepted_ms != 0
        && hold_ms != 0
        && now_ms >= accepted_ms
        && now_ms - accepted_ms < hold_ms;
}

RejectedPayloadRearm rearm_after_rejected_payload(bool submitted_still_reference) {
    return RejectedPayloadRearm{
        .force_keyframe = true,
        .still_reference = submitted_still_reference,
    };
}

bool resolve_viewport_encode_dimensions(
    std::uint32_t source_width,
    std::uint32_t source_height,
    std::uint32_t viewport_width,
    std::uint32_t viewport_height,
    std::uint32_t configured_max_width,
    std::uint32_t* encode_width,
    std::uint32_t* encode_height,
    std::string* error_detail) {
    if (encode_width == nullptr || encode_height == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "encode dimension outputs must be non-null";
        }
        return false;
    }
    if (source_width < 2 || source_height < 2
        || viewport_width < 2 || viewport_height < 2) {
        if (error_detail != nullptr) {
            *error_detail = "source and viewport dimensions must be at least 2 pixels";
        }
        return false;
    }

    double scale = (std::min)(
        1.0,
        (std::min)(
            static_cast<double>(viewport_width) / source_width,
            static_cast<double>(viewport_height) / source_height));
    if (configured_max_width > 0) {
        scale = (std::min)(
            scale,
            static_cast<double>(configured_max_width) / source_width);
    }
    auto even_floor = [](double value) {
        const auto integral = static_cast<std::uint32_t>(value);
        return (std::max)(2U, integral - (integral % 2U));
    };
    *encode_width = even_floor(static_cast<double>(source_width) * scale);
    *encode_height = even_floor(static_cast<double>(source_height) * scale);
    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
}

bool detect_encoder_backend_capabilities(
    EncoderBackendCapabilities* capabilities,
    std::string* error_detail) {
    if (capabilities == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "capabilities output must be non-null";
        }
        return false;
    }

    *capabilities = EncoderBackendCapabilities{};

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    capabilities->ffmpeg_runtime_available = true;
#endif

#if defined(_WIN32) && REDCLAW_CAPTURE_HAS_LIBAVCODEC
    // Use the avcodec already loaded with this process. Loading an older
    // soname such as avcodec-60.dll binds it to the current libx265.dll and
    // Windows shows a missing x265_api entry-point dialog.
    HMODULE linked_avcodec = nullptr;
    if (GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(reinterpret_cast<const void*>(&avcodec_version)),
            &linked_avcodec)
        && linked_avcodec != nullptr) {
        capabilities->ffmpeg_runtime_available = true;
    }
#endif

    if (is_env_truthy("REDCLAW_DISABLE_FFMPEG") || is_env_falsy("REDCLAW_ENABLE_FFMPEG")) {
        capabilities->ffmpeg_runtime_available = false;
    }

    if (capabilities->ffmpeg_runtime_available) {
        capabilities->nvenc_available = has_any_encoder_named({"h264_nvenc", "hevc_nvenc"});
        capabilities->quicksync_available = has_any_encoder_named({"h264_qsv", "hevc_qsv"});
        capabilities->amf_available = has_any_encoder_named({"h264_amf", "hevc_amf"});
        capabilities->software_available = has_any_encoder_named({"libx264", "libopenh264", "libx265"});
        capabilities->hevc_nvenc_available = has_any_encoder_named({"hevc_nvenc"});
        capabilities->hevc_quicksync_available = has_any_encoder_named({"hevc_qsv"});
        capabilities->hevc_amf_available = has_any_encoder_named({"hevc_amf"});
        capabilities->hevc_software_available = has_any_encoder_named({"libx265"});
    }

    if (is_env_truthy("REDCLAW_DISABLE_NVENC") || is_env_falsy("REDCLAW_ENABLE_NVENC")) {
        capabilities->nvenc_available = false;
    }
    if (is_env_truthy("REDCLAW_DISABLE_QSV") || is_env_falsy("REDCLAW_ENABLE_QSV")) {
        capabilities->quicksync_available = false;
    }
    if (is_env_truthy("REDCLAW_DISABLE_AMF") || is_env_falsy("REDCLAW_ENABLE_AMF")) {
        capabilities->amf_available = false;
    }
    if (is_env_truthy("REDCLAW_DISABLE_SOFTWARE_ENCODER")) {
        capabilities->software_available = false;
    }
    capabilities->hevc_nvenc_available = capabilities->hevc_nvenc_available && capabilities->nvenc_available;
    capabilities->hevc_quicksync_available =
        capabilities->hevc_quicksync_available && capabilities->quicksync_available;
    capabilities->hevc_amf_available = capabilities->hevc_amf_available && capabilities->amf_available;
    capabilities->hevc_software_available =
        capabilities->hevc_software_available && capabilities->software_available;

    if (error_detail != nullptr) {
        error_detail->clear();
    }
    return true;
}

namespace {

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
EncoderOpenProbe probe_open_hevc_encoder(
    const char* encoder_name,
    EncoderBackendType backend,
    bool compiled_in) {
    EncoderOpenProbe result;
    if (!compiled_in) {
        result.detail = "not_in_ffmpeg_build_or_disabled";
        return result;
    }
    result.attempted = true;
    const AVCodec* codec = avcodec_find_encoder_by_name(encoder_name);
    if (codec == nullptr) {
        result.detail = "encoder_not_found";
        return result;
    }
    AVCodecContext* context = avcodec_alloc_context3(codec);
    if (context == nullptr) {
        result.detail = "avcodec_alloc_context3_failed";
        return result;
    }
    context->width = 640;
    context->height = 360;
    context->time_base = AVRational{1, 30};
    context->framerate = AVRational{30, 1};
    context->gop_size = 60;
    context->max_b_frames = 0;
    context->bit_rate = 2000LL * 1000LL;
    context->thread_count = 1;
    context->flags |= AV_CODEC_FLAG_LOW_DELAY;
    context->pix_fmt = resolve_encoder_cpu_pixel_format(codec, backend);
    if (!configure_forced_idr(context->priv_data, encoder_name)) {
        result.detail = "forced_idr_unavailable";
        avcodec_free_context(&context);
        return result;
    }
    const int open_result = avcodec_open2(context, codec, nullptr);
    if (open_result < 0) {
        result.detail = ffmpeg_error_to_string(open_result);
    } else {
        result.available = true;
        result.detail = "ok";
    }
    avcodec_free_context(&context);
    return result;
}
#endif

}  // namespace

bool probe_hevc_hardware_encoders(
    const EncoderBackendCapabilities& capabilities,
    HevcHardwareEncoderProbe* probe) {
    if (probe == nullptr) {
        return false;
    }
    *probe = HevcHardwareEncoderProbe{};
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    probe->nvenc = probe_open_hevc_encoder(
        "hevc_nvenc", EncoderBackendType::kNvenc, capabilities.hevc_nvenc_available);
    probe->quicksync = probe_open_hevc_encoder(
        "hevc_qsv", EncoderBackendType::kQuickSync, capabilities.hevc_quicksync_available);
    probe->amf = probe_open_hevc_encoder(
        "hevc_amf", EncoderBackendType::kAmf, capabilities.hevc_amf_available);
#else
    (void)capabilities;
    probe->nvenc.detail = probe->quicksync.detail = probe->amf.detail = "libavcodec_unavailable";
#endif
    return true;
}

CaptureAdapterVendor detect_captured_frame_adapter_vendor(
    const CapturedFrame& frame,
    std::string* adapter_summary) {
    if (adapter_summary) {
        *adapter_summary = frame.adapter_identity ? frame.adapter_identity->summary : std::string{};
    }
    return frame.adapter_identity ? frame.adapter_identity->vendor : CaptureAdapterVendor::kUnknown;
}

bool build_encoder_backend_bridge_plan(
    const EncoderBackendBridgeRequest& request,
    const EncoderBackendCapabilities& capabilities,
    EncoderBackendBridgePlan* plan,
    std::string* error_detail) {
    if (plan == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "plan output must be non-null";
        }
        return false;
    }

    *plan = EncoderBackendBridgePlan{};
    plan->allow_hardware_frame_input = request.allow_hardware_frame_input;

    auto finalize_backend = [&](EncoderBackendType backend, std::string reason, bool fallback_applied) -> bool {
        plan->selected_backend = backend;
        plan->fallback_applied = fallback_applied;
        plan->reason = std::move(reason);
        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    };

    auto find_available_hardware_backend = [&](std::optional<EncoderBackendType> exclude) -> std::optional<EncoderBackendType> {
        for (const EncoderBackendType backend : resolve_hardware_backend_priority_order(request.capture_adapter_vendor)) {
            if ((exclude.has_value() && exclude.value() == backend)
                || request.excluded_hardware_backend == backend) {
                continue;
            }

            if (is_backend_usable_for_codec(backend, request.codec, capabilities)) {
                return backend;
            }
        }

        return std::nullopt;
    };

    auto finalize_software = [&](std::string reason, bool fallback_applied) -> bool {
        if (!request.allow_software_fallback) {
            if (error_detail != nullptr) {
                *error_detail = "software encoder fallback is disabled for this codec request";
            }
            return false;
        }
        if (!is_backend_usable_for_codec(EncoderBackendType::kSoftware, request.codec, capabilities)) {
            if (error_detail != nullptr) {
                *error_detail = "software encoder backend is unavailable";
            }
            return false;
        }

        return finalize_backend(EncoderBackendType::kSoftware, std::move(reason), fallback_applied);
    };

    if (request.preferred_backend == EncoderBackendType::kAuto) {
        const auto preferred_hardware = find_available_hardware_backend(std::nullopt);
        if (preferred_hardware.has_value()) {
            std::string reason = "auto-selected " + describe_encoder_backend(preferred_hardware.value()) + " backend";
            if (request.capture_adapter_vendor != CaptureAdapterVendor::kUnknown) {
                reason += " using " + describe_capture_adapter_vendor(request.capture_adapter_vendor)
                    + " capture adapter priority";
            }
            if (request.excluded_hardware_backend != EncoderBackendType::kAuto) {
                reason += "; excluded " + describe_encoder_backend(request.excluded_hardware_backend)
                    + " for this live reconfiguration";
            }
            return finalize_backend(
                preferred_hardware.value(),
                std::move(reason),
                false);
        }
        std::string reason =
            "auto mode fell back to software backend because no usable hardware backend is available";
        if (request.excluded_hardware_backend != EncoderBackendType::kAuto) {
            reason += "; excluded " + describe_encoder_backend(request.excluded_hardware_backend)
                + " for this live reconfiguration";
        }
        return finalize_software(std::move(reason), true);
    }

    if (request.preferred_backend == EncoderBackendType::kSoftware) {
        if (!is_backend_usable_for_codec(EncoderBackendType::kSoftware, request.codec, capabilities)) {
            if (error_detail != nullptr) {
                *error_detail = "software encoder backend is unavailable";
            }
            return false;
        }

        return finalize_backend(EncoderBackendType::kSoftware, "preferred backend is available", false);
    }

    if (is_backend_usable_for_codec(request.preferred_backend, request.codec, capabilities)) {
        return finalize_backend(request.preferred_backend, "preferred backend is available", false);
    }

    if (!request.allow_hardware_fallback) {
        if (error_detail != nullptr) {
            *error_detail = "preferred hardware backend is unavailable and fallback is disabled";
        }
        return false;
    }

    const auto alternate_hardware = find_available_hardware_backend(request.preferred_backend);
    if (alternate_hardware.has_value()) {
        return finalize_backend(
            alternate_hardware.value(),
            "preferred " + describe_encoder_backend(request.preferred_backend)
                + " backend is unavailable; fallback to "
                + describe_encoder_backend(alternate_hardware.value()) + " backend",
            true);
    }

    return finalize_software(
        "preferred hardware backend is unavailable; fallback to software backend",
        true);
}

bool should_defer_initial_encoder_start_for_viewport(
    bool encoder_started,
    bool viewport_ready,
    std::uint64_t required_channels_ready_at_ms,
    std::uint64_t now_ms,
    std::uint64_t grace_ms) noexcept {
    return !encoder_started
        && !viewport_ready
        && required_channels_ready_at_ms != 0
        && now_ms >= required_channels_ready_at_ms
        && now_ms - required_channels_ready_at_ms < grace_ms;
}

bool should_preserve_encoder_during_live_reconfiguration(
    EncoderBackendType active_backend,
    bool encoder_started,
    bool resolution_change_requested,
    bool rate_restart_requested) noexcept {
    (void)resolution_change_requested;
    return encoder_started
        && is_hardware_backend(active_backend)
        && rate_restart_requested;
}

class EncoderExecutionSession::Impl {
public:
    ~Impl() { stop(); }

    bool start(
        const EncoderConfigProfile& profile,
        const EncoderBackendBridgePlan& bridge_plan,
        std::string* error_detail,
        int still_buffer_bits = 0) {
        const auto previous_fps = profile_.fps;
        const auto blocked_reason = hardware_input_policy_.blocked()
            ? diagnostics_.hardware_input_block_reason : std::string{};
        stop();
        still_buffer_bits_ = still_buffer_bits;

        diagnostics_ = EncoderExecutionDiagnostics{};
        diagnostics_.hardware_input_block_reason = blocked_reason;
        diagnostics_.backend = bridge_plan.selected_backend;
        selected_backend_ = bridge_plan.selected_backend;
        hardware_frame_input_allowed_ = bridge_plan.allow_hardware_frame_input;


        if (profile.width == 0 || profile.height == 0 || profile.fps == 0) {
            return fail(
                EncoderExecutionFailureCategory::kInvalidConfig,
                "encoder execution profile requires non-zero width/height/fps",
                error_detail);
        }
        if (profile.b_frames != 0 || profile.lookahead_enabled || !profile.zero_latency_tuning) {
            return fail(
                EncoderExecutionFailureCategory::kInvalidConfig,
                "desktop encoder requires zero B-frames, disabled lookahead, and zero-latency tuning",
                error_detail);
        }

        profile_ = profile;
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        // A codec rebuild (resize/reconnect/fallback) keeps this session's PTS
        // origin. Rescale the next tick if a non-desktop caller changes units.
        if (next_pts_ != 0 && previous_fps != 0 && previous_fps != profile.fps) {
            next_pts_ = static_cast<std::uint64_t>(av_rescale_rnd(
                static_cast<std::int64_t>(next_pts_), profile.fps, previous_fps, AV_ROUND_UP));
        }
        const auto encoder_candidates = resolve_encoder_candidates(profile.codec, bridge_plan.selected_backend);

        for (const std::string& encoder_name : encoder_candidates) {
            codec_ = avcodec_find_encoder_by_name(encoder_name.c_str());
            if (codec_ != nullptr) {
                selected_encoder_name_ = encoder_name;
                break;
            }
        }

        if (codec_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderNotFound,
                "no libavcodec encoder found for selected bridge backend",
                error_detail);
        }
        hardware_input_plan_ = resolve_encoder_hardware_input_plan(codec_, selected_backend_);
        hardware_input_policy_.configure(hardware_frame_input_allowed_ && hardware_input_plan_.has_value());
        const bool opened = open_runtime_context(false, nullptr, error_detail);
        if (opened && !hardware_frame_input_allowed_) {
            diagnostics_.hardware_input_block_reason =
                "D3D11 hardware-frame input disabled by runtime stability policy";
        }
        return opened;
#else
        (void)previous_fps;
        (void)bridge_plan;
        return fail(
            EncoderExecutionFailureCategory::kLibavcodecUnavailable,
            "libavcodec headers are unavailable at build time; encoder execution path is disabled",
            error_detail);
#endif
    }

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    bool encode_software_still(
        const CapturedFrame& frame,
        std::uint64_t timestamp_ms,
        EncodedFramePacket* packet,
        const EncoderFrameSubmission& submission) {
        const auto nominal_kbps = desktop_still_bitrate_kbps(profile_.width, profile_.height, profile_.codec);
        const auto budget_bits = static_cast<int>(nominal_kbps * 1000);
        const auto ordinary_limit = packet->payload_limit_bytes;
        const auto still_limit = static_cast<std::size_t>(budget_bits / 8);
        if (still_limit == 0 || frame.data.empty()) {
            return false;
        }

        auto profile = profile_;
        profile.target_bitrate_kbps = nominal_kbps * profile.fps;
        profile.max_bitrate_kbps = profile.target_bitrate_kbps;
        EncoderBackendBridgePlan bridge{};
        bridge.selected_backend = EncoderBackendType::kSoftware;
        bridge.allow_hardware_frame_input = false;
        Impl still;
        std::string error;
        packet->payload_limit_bytes = ordinary_limit == 0
            ? still_limit : std::min(ordinary_limit, still_limit);
        const bool encoded = still.start(profile, bridge, &error, budget_bits)
            && still.encode_bgra_frame(frame, timestamp_ms, packet, &error, submission)
            && packet->keyframe;
        packet->payload_limit_bytes = ordinary_limit;
        if (!encoded) {
            packet->payload.clear();
            packet->submission = {};
            return false;
        }

        // The decoder has a reference from the isolated encoder. An ordinary
        // recovery IDR must re-establish the live encoder's prediction chain.
        request_keyframe();
        diagnostics_.still_budget_applied = true;
        ++diagnostics_.encoded_frame_count;
        ++diagnostics_.encoded_keyframe_count;
        return true;
    }

    enum class ReceivePacketResult {
        kPacketReady,
        kNeedInput,
        kFailed,
    };

    ReceivePacketResult pull_open_still_clock(
        EncodedFramePacket* packet,
        std::uint64_t timestamp_ms,
        std::string* error_detail,
        bool recovery_requested) {
        if (recovery_requested || context_ == nullptr) {
            return ReceivePacketResult::kFailed;
        }
        const auto as_poll = [](ReceivePacketResult result) {
            if (result == ReceivePacketResult::kPacketReady) {
                return StillClockPoll::kPacketReady;
            }
            if (result == ReceivePacketResult::kNeedInput) {
                return StillClockPoll::kNeedInput;
            }
            return StillClockPoll::kFailed;
        };
        ReceivePacketResult result = try_receive_encoded_packet(packet, timestamp_ms, error_detail);
        if (next_still_clock_step(as_poll(result), 0, false) != StillClockStep::kFlushOnce) {
            return result;
        }
        const int flush_result = avcodec_send_frame(context_, nullptr);
        if (flush_result == AVERROR(EAGAIN) || (flush_result < 0 && flush_result != AVERROR_EOF)) {
            return ReceivePacketResult::kNeedInput;
        }
        return try_receive_encoded_packet(packet, timestamp_ms, error_detail);
    }

    bool leave_still_clock(std::string* error_detail, EncodedFramePacket* salvage) {
        std::string restore_error;
        const bool restored = reopen_quicksync_clock(false, &restore_error, salvage);
        still_reference_requested_.store(false);
        if (!restored && context_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                restore_error.empty()
                    ? "QuickSync nominal clock restore failed"
                    : restore_error,
                error_detail);
        }
        keyframe_requested_.store(true);
        return true;
    }
#endif

    bool encode_bgra_frame(
        const CapturedFrame& frame,
        std::uint64_t timestamp_ms,
        EncodedFramePacket* packet,
        std::string* error_detail,
        const EncoderFrameSubmission& submission) {
        if (packet == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kInvalidConfig,
                "encoded packet output must be non-null",
                error_detail);
        }

        packet->payload.clear();
        packet->submission = {};
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        if (!is_running()) {
            return fail(
                EncoderExecutionFailureCategory::kInvalidConfig,
                "encoder execution session is not running",
                error_detail);
        }
        const auto tracking_failure = detail::encoder_submission_tracking_failure(submitted_frames_.size());
        if (tracking_failure != EncoderExecutionFailureCategory::kNone) {
            // Retiring one entry would make later output ambiguous. Retire
            // the codec instance so the normal recovery path starts a new IDR.
            stop_runtime_context_only();
            return fail(tracking_failure, "encoder submission tracking limit exceeded", error_detail);
        }
        diagnostics_.still_budget_applied = false;
        if (selected_encoder_name_ == "libx264" && still_reference_requested_.exchange(false)) {
            if (encode_software_still(frame, timestamp_ms, packet, submission)) {
                return true;
            }
            request_keyframe();
        }
        if (quicksync_one_frame_clock_) {
            // A recovery IDR waiting on the flags must not sit behind another
            // receive of the temporary clock. One receive and one flush are
            // the whole wait; then the nominal encoder is restored.
            const bool recovery_requested = keyframe_requested_.load()
                && !still_reference_requested_.load();
            const ReceivePacketResult pending_result = pull_open_still_clock(
                packet, timestamp_ms, error_detail, recovery_requested);
            if (!leave_still_clock(error_detail, recovery_requested ? nullptr : packet)) {
                return false;
            }
            if ((pending_result == ReceivePacketResult::kPacketReady || !packet->payload.empty())
                && !recovery_requested) {
                diagnostics_.still_budget_applied = packet->keyframe;
                return true;
            }
        }

        if (!frame.bgra) {
            ++diagnostics_.dropped_frame_count;
            return fail(
                EncoderExecutionFailureCategory::kFrameFormatUnsupported,
                "encoder execution only accepts BGRA frames",
                error_detail);
        }

        const bool capture_generation_changed = hardware_input_policy_.observe_generation(frame.capture_generation);
        if (capture_generation_changed) {
            // Recovery may initially deliver CPU pixels (or select GDI). Retire
            // the old GPU context without marking this new device as failed.
            if (hardware_frame_input_active_ && !unwrap_d3d11_native_handle(frame)) {
                if (!open_runtime_context(false, nullptr, error_detail)) return false;
            }
            request_keyframe();
        }
        const auto encode_start = std::chrono::steady_clock::now();
        const auto input_prepare_start = encode_start;
        const CaptureRegion source_region = normalize_capture_region(
            frame.source_region,
            frame.width,
            frame.height);
        const bool source_cropped = source_region.x != 0 || source_region.y != 0
            || source_region.width != frame.width || source_region.height != frame.height;
        const bool input_scaled = source_region.width != profile_.width
            || source_region.height != profile_.height;
        const bool has_cpu_pixels = captured_frame_has_cpu_bgra_pixels(frame);
        const bool has_native_texture = unwrap_d3d11_native_handle(frame) != nullptr;
#ifdef _WIN32
        if (!hardware_frame_input_active_
            && !hardware_input_policy_.blocked()
            && has_native_texture
            && hardware_input_plan_.has_value()) {
            std::string capture_adapter_summary;
            std::string hardware_input_block_reason;
            if (!is_native_frame_backend_vendor_compatible(
                    frame,
                    selected_backend_,
                    &capture_adapter_summary,
                    &hardware_input_block_reason)) {
                hardware_input_policy_.fail_generation();
                diagnostics_.hardware_input_block_reason = hardware_input_block_reason;
            }
            if (!capture_adapter_summary.empty()) {
                diagnostics_.capture_adapter_summary = capture_adapter_summary;
            }
        }
#endif
        CapturedFrame gpu_scaled_frame;
        bool gpu_scaled = false;
        std::string gpu_scale_error;
#ifdef _WIN32
        const auto gpu_format = selected_backend_ == EncoderBackendType::kQuickSync
            ? DXGI_FORMAT_NV12
            : encoder_supports_pixel_format(codec_, AV_PIX_FMT_BGRA) ? DXGI_FORMAT_B8G8R8A8_UNORM
            : encoder_supports_pixel_format(codec_, AV_PIX_FMT_NV12) ? DXGI_FORMAT_NV12 : DXGI_FORMAT_UNKNOWN;
        const bool format_conversion = gpu_format != DXGI_FORMAT_B8G8R8A8_UNORM;
        if ((input_scaled || source_cropped || format_conversion)
            && has_native_texture
            && !hardware_input_policy_.blocked()
            && hardware_input_plan_.has_value()) {
            gpu_scaled = d3d11_scaler_.scale(
                frame,
                profile_.width,
                profile_.height,
                gpu_format,
                &gpu_scaled_frame,
                &gpu_scale_error,
                &diagnostics_.gpu_input_timing);
            if (!gpu_scaled) {
                if (hardware_frame_input_active_) {
                    (void)reopen_cpu_fallback_after_hardware_failure(gpu_scale_error, error_detail);
                } else {
                    hardware_input_policy_.fail_generation();
                    diagnostics_.hardware_input_block_reason = "GPU input conversion unavailable: " + gpu_scale_error;
                    request_keyframe();
                    fail(EncoderExecutionFailureCategory::kOutputNotReady,
                        "GPU conversion failed; waiting for the next CPU capture", error_detail);
                }
                return false;
            }
        }
#endif
        const CapturedFrame& hardware_candidate = gpu_scaled ? gpu_scaled_frame : frame;
        const bool hardware_candidate_scaled =
            hardware_candidate.width != profile_.width
            || hardware_candidate.height != profile_.height
            || (source_cropped && !gpu_scaled);

        if ((!hardware_frame_input_active_ || hardware_input_device_changed(hardware_candidate))
            && !hardware_input_policy_.blocked()
            && !hardware_candidate_scaled
            && unwrap_d3d11_native_handle(hardware_candidate) != nullptr
            && hardware_input_plan_.has_value()) {
            diagnostics_.hardware_input_block_reason.clear();
            const std::uint64_t saved_pts = next_pts_;
            std::string hardware_error;
            hardware_input_policy_.begin_attempt();
            if (open_runtime_context(true, &hardware_candidate, &hardware_error)) {
                next_pts_ = saved_pts;
                request_keyframe();
            } else {
                const std::string reopen_error = hardware_error;
                if (!open_runtime_context(false, nullptr, &hardware_error)) {
                    ++diagnostics_.dropped_frame_count;
                    diagnostics_.total_encode_us += static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - encode_start)
                            .count());
                    return fail(
                        EncoderExecutionFailureCategory::kEncoderInitFailed,
                        "failed to activate D3D11 hardware-frame input and CPU fallback reopen also failed: "
                            + reopen_error + "; " + hardware_error,
                        error_detail);
                }
                next_pts_ = saved_pts;
                hardware_input_policy_.fail_generation();
                diagnostics_.hardware_input_block_reason =
                    "D3D11 video-processor output could not activate hardware-frame encoding; "
                    "CPU swscale/readback fallback: " + reopen_error;
                request_keyframe();
                return fail(EncoderExecutionFailureCategory::kOutputNotReady,
                    "GPU activation failed; waiting for the next CPU capture: " + reopen_error, error_detail);
            }
        }

        if (hardware_frame_input_active_ && (input_scaled || source_cropped) && !gpu_scaled) {
            (void)reopen_cpu_fallback_after_hardware_failure(
                    gpu_scale_error.empty()
                        ? "D3D11 video processor scaling became unavailable"
                        : gpu_scale_error,
                    error_detail);
            return false;
        }

        diagnostics_.d3d11_video_processor_scaling_active =
            hardware_frame_input_active_ && gpu_scaled;
        diagnostics_.gpu_to_cpu_readback_active =
            !hardware_frame_input_active_
            && input_scaled
            && has_cpu_pixels
            && unwrap_d3d11_native_handle(frame) != nullptr;

        std::string convert_error;
        bool prepared_frame = false;
        if (hardware_frame_input_active_) {
            prepared_frame = prepare_hardware_input_frame(hardware_candidate, &convert_error);
            diagnostics_.input_mode = gpu_scaled
                ? (hardware_frame_mapping_required_
                    ? "d3d11-video-processor-scale-map"
                    : "d3d11-video-processor-scale-direct")
                : (hardware_frame_mapping_required_
                    ? "hwframe-map"
                    : "d3d11-hwframe-direct");
        } else {
            if (!has_cpu_pixels) {
                ++diagnostics_.dropped_frame_count;
                diagnostics_.total_encode_us += static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - encode_start)
                        .count());
                return fail(
                    EncoderExecutionFailureCategory::kInvalidConfig,
                    "input BGRA frame buffer is unavailable for CPU encode path",
                    error_detail);
            }

            const int writable_result = av_frame_make_writable(frame_);
            if (writable_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "av_frame_make_writable failed: " + ffmpeg_error_to_string(writable_result),
                    error_detail);
            }

            diagnostics_.input_mode = describe_encoder_cpu_input_mode(
                static_cast<AVPixelFormat>(frame_->format),
                input_scaled || source_cropped);
            prepared_frame = convert_bgra_to_encoder_frame(
                frame,
                frame_,
#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
                &sws_context_,
#endif
                &convert_error);
        }
        diagnostics_.total_input_prepare_us += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - input_prepare_start)
                .count());
        if (!hardware_frame_input_active_) {
            diagnostics_.total_bgra_to_yuv_us += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - input_prepare_start)
                    .count());
        }

        if (!prepared_frame) {
            diagnostics_.total_encode_us += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - encode_start)
                    .count());
            const std::string failure_detail = convert_error.empty() ? "input frame preparation failed" : convert_error;
            if (hardware_frame_input_active_) {
                if (reopen_cpu_fallback_after_hardware_failure(failure_detail, error_detail)) {
                    return false;
                }
                ++diagnostics_.dropped_frame_count;
                return false;
            }
            ++diagnostics_.dropped_frame_count;
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                failure_detail,
                error_detail);
        }
        bool force_keyframe = keyframe_requested_.exchange(false);
        bool still_reference = force_keyframe && still_reference_requested_.exchange(false);
        bool opened_still_clock = false;
        const bool quicksync_encoder = selected_encoder_name_ == "h264_qsv"
            || selected_encoder_name_ == "hevc_qsv"
            || selected_encoder_name_ == "av1_qsv";
        if (still_reference && quicksync_encoder && !hardware_frame_input_active_) {
            // Recovery IDRs are not marked still_reference, so this reopen is
            // only the optional settled picture. A failed open rebuilds 30 FPS
            // inside the session and leaves this frame as a normal keyframe.
            std::string reopen_error;
            opened_still_clock = reopen_quicksync_clock(true, &reopen_error);
            if (!opened_still_clock) {
                // The nominal session is back, or there is no session. Do not
                // write the one-frame budget onto the restored 30 FPS context.
                still_reference = false;
                if (context_ == nullptr) {
                    return fail(
                        EncoderExecutionFailureCategory::kEncoderInitFailed,
                        reopen_error.empty()
                            ? "QuickSync still-clock open failed"
                            : reopen_error,
                        error_detail);
                }
            }
        }
        frame_->pict_type = force_keyframe ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#if defined(AV_FRAME_FLAG_KEY)
        if (force_keyframe) {
            frame_->flags |= AV_FRAME_FLAG_KEY;
        } else {
            frame_->flags &= ~AV_FRAME_FLAG_KEY;
        }
#endif
        const auto submission_time = std::chrono::steady_clock::now();
        if (next_pts_ == 0) {
            pts_origin_ = submission_time;
        }
        const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
            submission_time - pts_origin_).count();
        frame_->pts = std::max(static_cast<std::int64_t>(next_pts_),
            av_rescale_q(elapsed_us, AVRational{1, 1000000}, context_->time_base));
        next_pts_ = static_cast<std::uint64_t>(frame_->pts + 1);
        diagnostics_.last_submitted_pts = frame_->pts;

        auto restore_nominal_clock = [&]() {
            if (!opened_still_clock || !quicksync_one_frame_clock_) {
                return;
            }
            // Never return to the caller while the one-frame clock is still
            // open. A packet that was not copied out is abandoned here, and
            // the next frame is a normal IDR.
            if (!leave_still_clock(nullptr, nullptr) && context_ != nullptr) {
                avcodec_free_context(&context_);
            }
        };
        struct ClockRestore {
            decltype(restore_nominal_clock)* function = nullptr;

            ~ClockRestore() {
                if (function != nullptr) {
                    (*function)();
                }
            }
        } clock_restore{&restore_nominal_clock};

        auto release_rate_on_exit = [&]() {
            bool still_output_pending = false;
            for (const auto& submitted : submitted_frames_) {
                if (submitted.still_reference) {
                    still_output_pending = true;
                    break;
                }
            }
            // The 1 FPS context is still the one that must encode this packet.
            // Restoring the nominal fields now would undo that budget; the next
            // reopen releases them before the context is freed.
            if (quicksync_one_frame_clock_ && still_output_pending) {
                return;
            }
            release_rate_override();
        };
        struct RateOverrideScope {
            decltype(release_rate_on_exit)* function = nullptr;

            ~RateOverrideScope() {
                if (function != nullptr) {
                    (*function)();
                }
            }
        } rate_override_scope{&release_rate_on_exit};
        if (still_reference && context_ != nullptr && context_->bit_rate > 0) {
            const bool quicksync = selected_encoder_name_ == "h264_qsv"
                || selected_encoder_name_ == "hevc_qsv"
                || selected_encoder_name_ == "av1_qsv";
            const auto budget = make_still_reference_encode_budget(
                context_->bit_rate,
                context_->rc_max_rate,
                context_->rc_buffer_size,
                context_->framerate.num,
                context_->framerate.den,
                profile_.fps,
                quicksync);
            rate_override_.saved = EncoderRateFields{
                context_->bit_rate,
                context_->rc_max_rate,
                context_->rc_buffer_size,
                context_->framerate.num,
                context_->framerate.den,
            };
            rate_override_.active = true;
            context_->bit_rate = budget.bit_rate;
            context_->rc_max_rate = budget.max_rate;
            context_->rc_buffer_size = budget.buffer_size;
            context_->framerate = AVRational{budget.framerate_num, budget.framerate_den};
        }

        const auto send_start = std::chrono::steady_clock::now();
        const int send_result = avcodec_send_frame(context_, frame_);
        diagnostics_.total_send_frame_us += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - send_start)
                .count());
        if (send_result == AVERROR(EAGAIN)) {
            const ReceivePacketResult blocked_receive_result = try_receive_encoded_packet(
                packet,
                timestamp_ms,
                error_detail);
            diagnostics_.total_encode_us += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - encode_start)
                    .count());
            if (blocked_receive_result == ReceivePacketResult::kPacketReady) {
                const auto retry_send_start = std::chrono::steady_clock::now();
                const int retry_send_result = avcodec_send_frame(context_, frame_);
                diagnostics_.total_send_frame_us += static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - retry_send_start)
                        .count());
                if (retry_send_result >= 0) {
                    submitted_frames_.push_back({
                        frame_->pts, timestamp_ms, force_keyframe, still_reference, submission});
                } else {
                    rearm_unsent_keyframe(force_keyframe, still_reference);
                    ++diagnostics_.dropped_frame_count;
                    if (hardware_frame_input_active_) {
                        const std::string failure_detail = "avcodec_send_frame retry failed: "
                            + ffmpeg_error_to_string(retry_send_result);
                        std::string fallback_error;
                        reopen_cpu_fallback_after_hardware_failure(failure_detail, &fallback_error);
                    }
                }
                if (hardware_frame_input_active_) {
                    av_frame_unref(frame_);
                }
                return true;
            }
            rearm_unsent_keyframe(force_keyframe, still_reference);
            if (blocked_receive_result == ReceivePacketResult::kNeedInput) {
                if (hardware_frame_input_active_) {
                    av_frame_unref(frame_);
                }
                return fail(
                    EncoderExecutionFailureCategory::kOutputNotReady,
                    "avcodec_send_frame input not accepted before output drain (EAGAIN)",
                    error_detail);
            }
            if (hardware_frame_input_active_) {
                av_frame_unref(frame_);
            }
            return false;
        }
        if (send_result < 0) {
            rearm_unsent_keyframe(force_keyframe, still_reference);
            diagnostics_.total_encode_us += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - encode_start)
                    .count());
            const std::string failure_detail = "avcodec_send_frame failed: " + ffmpeg_error_to_string(send_result);
            if (hardware_frame_input_active_) {
                av_frame_unref(frame_);
                if (reopen_cpu_fallback_after_hardware_failure(failure_detail, error_detail)) {
                    return false;
                }
                ++diagnostics_.dropped_frame_count;
                return false;
            }
            ++diagnostics_.dropped_frame_count;
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                failure_detail,
                error_detail);
        }
        submitted_frames_.push_back({
            frame_->pts, timestamp_ms, force_keyframe, still_reference, submission});
        if (hardware_frame_input_active_) {
            av_frame_unref(frame_);
        }

        ReceivePacketResult receive_result = try_receive_encoded_packet(
            packet,
            timestamp_ms,
            error_detail);
        if (opened_still_clock && receive_result == ReceivePacketResult::kNeedInput) {
            const auto step = next_still_clock_step(StillClockPoll::kNeedInput, 0, false);
            if (step == StillClockStep::kFlushOnce && context_ != nullptr) {
                const int flush_result = avcodec_send_frame(context_, nullptr);
                if (flush_result >= 0 || flush_result == AVERROR_EOF) {
                    receive_result = try_receive_encoded_packet(packet, timestamp_ms, error_detail);
                }
            }
        }
        diagnostics_.total_encode_us += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - encode_start)
                .count());
        if (opened_still_clock) {
            if (!leave_still_clock(error_detail, packet)) {
                return false;
            }
            opened_still_clock = false;
            if (!packet->payload.empty()) {
                diagnostics_.still_budget_applied = packet->keyframe;
                return true;
            }
            rearm_unsent_keyframe(true, false);
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "QuickSync still clock ended without a packet",
                error_detail);
        }
        if (receive_result == ReceivePacketResult::kPacketReady) {
            return true;
        }
        if (receive_result == ReceivePacketResult::kNeedInput) {
            return false;
        }
        return false;
#else
        (void)frame;
        (void)timestamp_ms;
        (void)submission;
        return fail(
            EncoderExecutionFailureCategory::kLibavcodecUnavailable,
            "libavcodec headers are unavailable at build time; encode path is disabled",
            error_detail);
#endif
    }

    void stop() {
#ifdef _WIN32
        d3d11_scaler_.reset();
#endif
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        release_rate_override();
        quicksync_one_frame_clock_ = false;
        if (packet_ != nullptr) {
            av_packet_free(&packet_);
            packet_ = nullptr;
        }
        if (source_hw_frame_ != nullptr) {
            av_frame_free(&source_hw_frame_);
            source_hw_frame_ = nullptr;
        }
        if (frame_ != nullptr) {
            av_frame_free(&frame_);
            frame_ = nullptr;
        }
        if (context_ != nullptr) {
            avcodec_free_context(&context_);
            context_ = nullptr;
        }
        if (encoder_hw_frames_context_ != nullptr) {
            av_buffer_unref(&encoder_hw_frames_context_);
            encoder_hw_frames_context_ = nullptr;
        }
        if (encoder_hw_device_context_ != nullptr) {
            av_buffer_unref(&encoder_hw_device_context_);
            encoder_hw_device_context_ = nullptr;
        }
        if (base_d3d11_frames_context_ != nullptr) {
            av_buffer_unref(&base_d3d11_frames_context_);
            base_d3d11_frames_context_ = nullptr;
        }
        if (base_d3d11_device_context_ != nullptr) {
            av_buffer_unref(&base_d3d11_device_context_);
            base_d3d11_device_context_ = nullptr;
        }
#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
        if (sws_context_ != nullptr) {
            sws_freeContext(sws_context_);
            sws_context_ = nullptr;
        }
#endif
        codec_ = nullptr;
#endif
        selected_encoder_name_.clear();
        diagnostics_.encoder_name.clear();
        diagnostics_.input_mode.clear();
        diagnostics_.capture_adapter_summary.clear();
        diagnostics_.hardware_frame_input_active = false;
        diagnostics_.hardware_input_block_reason.clear();
        direct_bgra_input_ = false;
        hardware_frame_input_active_ = false;
        hardware_frame_input_allowed_ = true;
        hardware_input_policy_.invalidate_context();
        hardware_frame_mapping_required_ = false;
        hardware_input_plan_.reset();
        selected_backend_ = EncoderBackendType::kSoftware;
        // The timestamp timeline belongs to the session object, not the codec
        // context. Stopping/reopening must not restart a live desktop at PTS 0.
        keyframe_requested_.store(false);
        still_reference_requested_.store(false);
        diagnostics_.initialized = false;
    }

    [[nodiscard]] bool is_running() const {
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        return context_ != nullptr && frame_ != nullptr && packet_ != nullptr;
#else
        return false;
#endif
    }

    [[nodiscard]] EncoderExecutionDiagnostics diagnostics() const {
        EncoderExecutionDiagnostics snapshot = diagnostics_;
        snapshot.keyframe_request_count = keyframe_request_count_.load();
        snapshot.hardware_frame_input_confirmed = hardware_input_policy_.confirmed();
        snapshot.requested_capture_delivery = is_running()
            ? hardware_input_policy_.delivery() : CaptureFrameDelivery::kCpu;
        snapshot.hardware_input_attempt_count = hardware_input_policy_.attempts();
        snapshot.hardware_input_fallback_count = hardware_input_policy_.fallbacks();
        return snapshot;
    }

    void request_keyframe() {
        still_reference_requested_.store(false);
        refresh_reason_.store(static_cast<std::uint8_t>(EncoderRefreshReason::kRecovery));
        keyframe_requested_.store(true);
        ++keyframe_request_count_;
    }

    [[nodiscard]] std::uint64_t pending_recovery_generation(
        const EncoderFrameSubmission& submission) const {
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        return detail::latest_pending_recovery_generation(
            submitted_frames_, submission.capture_generation, submission.geometry_revision);
#else
        (void)submission;
        return 0;
#endif
    }

    void request_still_reference() {
        refresh_reason_.store(static_cast<std::uint8_t>(EncoderRefreshReason::kQualityStill));
        still_reference_requested_.store(true);
        keyframe_requested_.store(true);
        ++keyframe_request_count_;
    }

    void rearm_unsent_keyframe(bool force_keyframe, bool still_reference) {
        if (!force_keyframe) {
            return;
        }
        const auto reason = static_cast<EncoderRefreshReason>(refresh_reason_.load());
        const bool keep_still = still_reference
            && reason == EncoderRefreshReason::kQualityStill;
        still_reference_requested_.store(keep_still);
        if (!keep_still) {
            refresh_reason_.store(static_cast<std::uint8_t>(EncoderRefreshReason::kRecovery));
        }
        keyframe_requested_.store(true);
    }

    EncoderRateControlUpdateStatus update_rate_control(
        std::uint32_t target_bitrate_kbps,
        std::uint32_t max_bitrate_kbps,
        std::string* error_detail) {
        ++diagnostics_.rate_control_update_attempt_count;
        if (target_bitrate_kbps == 0 || max_bitrate_kbps < target_bitrate_kbps) {
            ++diagnostics_.rate_control_update_failure_count;
            if (error_detail != nullptr) {
                *error_detail = "rate-control update requires a non-zero target and max >= target";
            }
            return EncoderRateControlUpdateStatus::kFailed;
        }
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        if (!is_running() || codec_ == nullptr) {
            ++diagnostics_.rate_control_update_failure_count;
            if (error_detail != nullptr) {
                *error_detail = "rate-control update requires a running encoder";
            }
            return EncoderRateControlUpdateStatus::kFailed;
        }
        if (!diagnostics_.rate_control_hot_update_supported
            || (codec_->capabilities & AV_CODEC_CAP_PARAM_CHANGE) == 0) {
            ++diagnostics_.rate_control_update_unsupported_count;
            diagnostics_.rate_control_hot_update_supported = false;
            if (error_detail != nullptr) {
                *error_detail = "active FFmpeg encoder does not support runtime rate-control updates";
            }
            return EncoderRateControlUpdateStatus::kUnsupported;
        }

        const std::int64_t previous_bitrate = context_->bit_rate;
        const std::int64_t previous_max_rate = context_->rc_max_rate;
        const std::int64_t target_bitrate =
            static_cast<std::int64_t>(target_bitrate_kbps) * 1000LL;
        const std::int64_t max_bitrate =
            static_cast<std::int64_t>(max_bitrate_kbps) * 1000LL;
        const int target_result = av_opt_set_int(context_, "b", target_bitrate, 0);
        const int max_result = av_opt_set_int(context_, "maxrate", max_bitrate, 0);
        if (target_result < 0 || max_result < 0) {
            (void)av_opt_set_int(context_, "b", previous_bitrate, 0);
            (void)av_opt_set_int(context_, "maxrate", previous_max_rate, 0);
            context_->bit_rate = previous_bitrate;
            context_->rc_max_rate = previous_max_rate;
            diagnostics_.rate_control_hot_update_supported = false;
            ++diagnostics_.rate_control_update_failure_count;
            if (error_detail != nullptr) {
                *error_detail = "FFmpeg rate-control option update failed target="
                    + ffmpeg_error_to_string(target_result)
                    + " max=" + ffmpeg_error_to_string(max_result);
            }
            return EncoderRateControlUpdateStatus::kFailed;
        }

        context_->bit_rate = target_bitrate;
        context_->rc_max_rate = max_bitrate;
        profile_.target_bitrate_kbps = target_bitrate_kbps;
        profile_.max_bitrate_kbps = max_bitrate_kbps;
        diagnostics_.active_target_bitrate_kbps = target_bitrate_kbps;
        diagnostics_.active_max_bitrate_kbps = max_bitrate_kbps;
        ++diagnostics_.rate_control_update_success_count;
        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return EncoderRateControlUpdateStatus::kApplied;
#else
        ++diagnostics_.rate_control_update_unsupported_count;
        diagnostics_.rate_control_hot_update_supported = false;
        if (error_detail != nullptr) {
            *error_detail = "libavcodec is unavailable";
        }
        return EncoderRateControlUpdateStatus::kUnsupported;
#endif
    }

private:
    bool fail(EncoderExecutionFailureCategory category, std::string detail, std::string* error_detail) {
        diagnostics_.last_failure = category;
        diagnostics_.last_error_detail = detail;
        if (error_detail != nullptr) {
            *error_detail = diagnostics_.last_error_detail;
        }
        return false;
    }

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    ReceivePacketResult try_receive_encoded_packet(
        EncodedFramePacket* packet,
        std::uint64_t fallback_timestamp_ms,
        std::string* error_detail) {
        const auto receive_start = std::chrono::steady_clock::now();
        const int receive_result = avcodec_receive_packet(context_, packet_);
        diagnostics_.total_receive_packet_us += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - receive_start)
                .count());

        if (receive_result == AVERROR(EAGAIN)) {
            ++diagnostics_.backpressure_event_count;
            fail(
                EncoderExecutionFailureCategory::kOutputNotReady,
                "avcodec_receive_packet output not ready (EAGAIN)",
                error_detail);
            return ReceivePacketResult::kNeedInput;
        }

        if (receive_result == AVERROR_EOF) {
            const std::string failure_detail = "avcodec_receive_packet reached EOF";
            if (hardware_frame_input_active_) {
                if (!reopen_cpu_fallback_after_hardware_failure(failure_detail, error_detail)) {
                    ++diagnostics_.dropped_frame_count;
                }
                return ReceivePacketResult::kFailed;
            }
            ++diagnostics_.dropped_frame_count;
            fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                failure_detail,
                error_detail);
            return ReceivePacketResult::kFailed;
        }

        if (receive_result < 0) {
            const std::string failure_detail = "avcodec_receive_packet failed: "
                + ffmpeg_error_to_string(receive_result);
            if (hardware_frame_input_active_) {
                if (!reopen_cpu_fallback_after_hardware_failure(failure_detail, error_detail)) {
                    ++diagnostics_.dropped_frame_count;
                }
                return ReceivePacketResult::kFailed;
            }
            ++diagnostics_.dropped_frame_count;
            fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                failure_detail,
                error_detail);
            return ReceivePacketResult::kFailed;
        }

        return copy_received_packet(packet, fallback_timestamp_ms, error_detail);
    }

    ReceivePacketResult copy_received_packet(
        EncodedFramePacket* packet,
        std::uint64_t fallback_timestamp_ms,
        std::string* error_detail) {
        // FFmpeg can return a packet with side data and no coded video.
        // Retain the input record until its video output can be associated.
        if (packet_->data == nullptr || packet_->size <= 0) {
            av_packet_unref(packet_);
            fail(EncoderExecutionFailureCategory::kOutputNotReady,
                "avcodec_receive_packet returned no coded video data", error_detail);
            return ReceivePacketResult::kNeedInput;
        }
        const auto submitted = detail::take_submitted_encoder_frame(
            submitted_frames_, packet_->pts, packet_->pts != AV_NOPTS_VALUE, fallback_timestamp_ms);
        const bool keyframe = packet_contains_keyframe(profile_.codec, packet_);
        if (profile_.codec == EncoderCodec::kHevc && submitted.force_keyframe && !keyframe) {
            av_packet_unref(packet_);
            ++diagnostics_.dropped_frame_count;
            fail(EncoderExecutionFailureCategory::kForcedIdrUnavailable,
                "HEVC encoder did not emit an Annex B IDR for a forced refresh", error_detail);
            return ReceivePacketResult::kFailed;
        }
        if (packet->payload_limit_bytes != 0
            && static_cast<std::size_t>(packet_->size) > packet->payload_limit_bytes) {
            av_packet_unref(packet_);
            ++diagnostics_.dropped_frame_count;
            // The rejected picture was never sent. The next frame has to be an
            // IDR even when this one was an ordinary P frame. A rejected still
            // keeps the one-second budget for that retry.
            const auto rearm = rearm_after_rejected_payload(submitted.still_reference);
            rearm_unsent_keyframe(rearm.force_keyframe, rearm.still_reference);
            fail(EncoderExecutionFailureCategory::kOutputResourceLimit,
                "encoded payload exceeds reserved sender memory (resource limited)", error_detail);
            return ReceivePacketResult::kFailed;
        }
        if (packet->payload_limit_bytes != 0
            && static_cast<std::size_t>(packet_->size) > packet->payload.capacity()) {
            // Free before growth: vector's geometric reallocation could exceed
            // the reserved single-frame bound, even with a legal output size.
            std::vector<std::uint8_t>().swap(packet->payload);
            packet->payload.reserve(static_cast<std::size_t>(packet_->size));
        }
        packet->codec = profile_.codec;
        packet->keyframe = keyframe;
        packet->timestamp_ms = submitted.timestamp_ms;
        packet->submission = submitted.submission;
        diagnostics_.last_output_pts = packet_->pts;
        const auto payload_copy_start = std::chrono::steady_clock::now();
        packet->payload.assign(packet_->data, packet_->data + packet_->size);
        diagnostics_.total_payload_copy_us += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - payload_copy_start)
                .count());

        av_packet_unref(packet_);

        ++diagnostics_.encoded_frame_count;
        if (packet->keyframe) {
            ++diagnostics_.encoded_keyframe_count;
        }
        diagnostics_.last_failure = EncoderExecutionFailureCategory::kNone;
        diagnostics_.last_error_detail.clear();
        if (hardware_frame_input_active_) {
            hardware_input_policy_.confirm_output();
            diagnostics_.hardware_input_block_reason.clear();
        }
        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return ReceivePacketResult::kPacketReady;
    }

    bool reopen_cpu_fallback_after_hardware_failure(
        const std::string& failure_detail,
        std::string* error_detail) {
        if (!hardware_frame_input_active_) {
            return fail(EncoderExecutionFailureCategory::kEncodeFailed, failure_detail, error_detail);
        }

        const std::uint64_t saved_pts = next_pts_;
        hardware_input_policy_.fail_generation();
        std::string fallback_error;
        if (!open_runtime_context(false, nullptr, &fallback_error)) {
            next_pts_ = saved_pts;
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "hardware-frame input failed and CPU fallback reopen failed: "
                    + failure_detail + "; " + fallback_error,
                error_detail);
        }

        next_pts_ = saved_pts;
        diagnostics_.hardware_input_block_reason = "hardware-frame input disabled after encode failure: " + failure_detail;
        request_keyframe();
        fail(EncoderExecutionFailureCategory::kOutputNotReady,
            "GPU input failed; waiting for the next CPU capture: " + failure_detail, error_detail);
        return true;
    }

    bool open_runtime_context(
        bool prefer_hardware_frame_input,
        const CapturedFrame* native_frame,
        std::string* error_detail) {
        hardware_input_policy_.invalidate_context();
        if (codec_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "encoder codec is unavailable",
                error_detail);
        }

        if (prefer_hardware_frame_input && native_frame == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kInvalidConfig,
                "native-frame encoder initialization requires a captured frame",
                error_detail);
        }

        stop_runtime_context_only();

        context_ = avcodec_alloc_context3(codec_);
        if (context_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "avcodec_alloc_context3 returned null",
                error_detail);
        }

        context_->width = static_cast<int>(profile_.width);
        context_->height = static_cast<int>(profile_.height);
        context_->time_base = AVRational{1, static_cast<int>(profile_.fps)};
        context_->framerate = AVRational{static_cast<int>(profile_.fps), 1};
        context_->gop_size = static_cast<int>(profile_.gop_length_frames);
        context_->max_b_frames = static_cast<int>(profile_.b_frames);
        context_->bit_rate = static_cast<std::int64_t>(profile_.target_bitrate_kbps) * 1000LL;
        context_->rc_max_rate = static_cast<std::int64_t>(profile_.max_bitrate_kbps) * 1000LL;
        if (still_buffer_bits_ > 0) {
            context_->rc_buffer_size = still_buffer_bits_;
            context_->rc_initial_buffer_occupancy = still_buffer_bits_;
        }
        context_->thread_count = 1;
        context_->flags |= AV_CODEC_FLAG_LOW_DELAY;

        direct_bgra_input_ = false;
        hardware_frame_input_active_ = false;
        hardware_frame_mapping_required_ = false;

        if (prefer_hardware_frame_input) {
            if (!initialize_hardware_frame_bridge(*native_frame, error_detail)) {
                stop_runtime_context_only();
                return false;
            }

            context_->pix_fmt = hardware_input_plan_.value().pixel_format;
            context_->hw_frames_ctx = av_buffer_ref(encoder_hw_frames_context_);
            if (context_->hw_frames_ctx == nullptr) {
                stop_runtime_context_only();
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "av_buffer_ref returned null for encoder hw_frames_ctx",
                    error_detail);
            }
            if (encoder_hw_device_context_ != nullptr) {
                context_->hw_device_ctx = av_buffer_ref(encoder_hw_device_context_);
                if (context_->hw_device_ctx == nullptr) {
                    stop_runtime_context_only();
                    return fail(
                        EncoderExecutionFailureCategory::kEncoderInitFailed,
                        "av_buffer_ref returned null for encoder hw_device_ctx",
                        error_detail);
                }
            }
        } else {
            context_->pix_fmt = resolve_encoder_cpu_pixel_format(codec_, selected_backend_);
            direct_bgra_input_ = context_->pix_fmt == AV_PIX_FMT_BGRA
                || context_->pix_fmt == AV_PIX_FMT_BGR0;
        }

        const bool supports_x26x_tuning = selected_encoder_name_ == "libx264" || selected_encoder_name_ == "libx265";
        if (profile_.zero_latency_tuning && supports_x26x_tuning && context_->priv_data != nullptr) {
            av_opt_set(context_->priv_data, "tune", "zerolatency", 0);
            av_opt_set(context_->priv_data, "preset", "ultrafast", 0);
            av_opt_set(context_->priv_data, "rc-lookahead", "0", 0);
        }
        const bool supports_nvenc_tuning = selected_encoder_name_ == "h264_nvenc" || selected_encoder_name_ == "hevc_nvenc";
        if (supports_nvenc_tuning || profile_.codec == EncoderCodec::kHevc) {
            if (!configure_forced_idr(context_->priv_data, selected_encoder_name_)) {
                stop_runtime_context_only();
                return fail(EncoderExecutionFailureCategory::kEncoderInitFailed,
                    selected_encoder_name_ + " forced IDR option could not be applied", error_detail);
            }
            diagnostics_.forced_idr_option_applied = true;
        }
        if (profile_.zero_latency_tuning && supports_nvenc_tuning && context_->priv_data != nullptr) {
            av_opt_set(context_->priv_data, "preset", "p1", 0);
            av_opt_set(context_->priv_data, "tune", "ull", 0);
            av_opt_set(context_->priv_data, "zerolatency", "1", 0);
            av_opt_set(context_->priv_data, "delay", "0", 0);
            av_opt_set(context_->priv_data, "rc-lookahead", "0", 0);
            av_opt_set(context_->priv_data, "rc", "cbr", 0);
        }
        const bool supports_qsv_tuning = selected_encoder_name_ == "h264_qsv" || selected_encoder_name_ == "hevc_qsv";
        if (profile_.zero_latency_tuning && supports_qsv_tuning && context_->priv_data != nullptr) {
            av_opt_set(context_->priv_data, "async_depth", "1", 0);
            av_opt_set(context_->priv_data, "look_ahead", "0", 0);
            // A zero buffer makes QuickSync CBR clamp every IDR to one 30 fps
            // slice. The settled picture is that IDR, so give the buffer one
            // nominal second and cap an I frame at the same amount. P frames
            // stay on the per-frame CBR target.
            if (context_->bit_rate > 0
                && context_->bit_rate <= static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
                const int one_second_bits = static_cast<int>(context_->bit_rate);
                context_->rc_buffer_size = one_second_bits;
                context_->rc_initial_buffer_occupancy = one_second_bits / 8;
                const int i_frame_bytes = one_second_bits / 8;
                av_opt_set_int(context_->priv_data, "max_frame_size_i", i_frame_bytes, 0);
            }
            const auto low_delay_brc = profile_.workload == EncoderWorkload::kInteractiveDesktop ? 0 : 1;
            if (av_opt_set_int(context_->priv_data, "low_delay_brc", low_delay_brc, 0) < 0) {
                stop_runtime_context_only();
                return fail(EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "QSV low_delay_brc option could not be applied", error_detail);
            }
            if (profile_.codec == EncoderCodec::kH264) {
                diagnostics_.forced_idr_option_applied =
                    av_opt_set(context_->priv_data, "forced_idr", "1", 0) >= 0;
            }
        }
        const bool supports_amf_tuning = selected_encoder_name_ == "h264_amf" || selected_encoder_name_ == "hevc_amf";
        if (profile_.zero_latency_tuning && supports_amf_tuning && context_->priv_data != nullptr) {
            av_opt_set(context_->priv_data, "usage", "ultralowlatency", 0);
            av_opt_set(context_->priv_data, "preanalysis", "false", 0);
        }
        if (profile_.repeat_headers && context_->priv_data != nullptr) {
            av_opt_set(context_->priv_data, "repeat_headers", "1", 0);
            av_opt_set(context_->priv_data, "repeat-headers", "1", 0);
            av_opt_set(context_->priv_data, "annexb", "1", 0);
        }

        const int open_result = avcodec_open2(context_, codec_, nullptr);
        if (open_result < 0) {
            const std::string error = "avcodec_open2 failed backend="
                + describe_encoder_backend(selected_backend_)
                + " encoder="
                + (selected_encoder_name_.empty() ? std::string("n/a") : selected_encoder_name_)
                + ": "
                + ffmpeg_error_to_string(open_result);
            stop_runtime_context_only();
            return fail(EncoderExecutionFailureCategory::kEncoderInitFailed, error, error_detail);
        }
        diagnostics_.configured_fps = profile_.fps;
        diagnostics_.configured_time_base_num = static_cast<std::uint32_t>(context_->time_base.num);
        diagnostics_.configured_time_base_den = static_cast<std::uint32_t>(context_->time_base.den);
        diagnostics_.configured_gop_frames = static_cast<std::uint32_t>(context_->gop_size);
        diagnostics_.configured_bitrate_kbps = static_cast<std::uint32_t>(context_->bit_rate / 1000);
        if (supports_qsv_tuning) {
            std::int64_t value = -1;
            diagnostics_.qsv_low_delay_brc_verified =
                av_opt_get_int(context_->priv_data, "low_delay_brc", 0, &value) >= 0;
            diagnostics_.qsv_low_delay_brc = value == 1;
        }
        if (context_->max_b_frames != 0) {
            stop_runtime_context_only();
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "encoder backend did not honor the zero B-frame requirement",
                error_detail);
        }
        diagnostics_.rate_control_hot_update_supported =
            (codec_->capabilities & AV_CODEC_CAP_PARAM_CHANGE) != 0;
        diagnostics_.active_target_bitrate_kbps = profile_.target_bitrate_kbps;
        diagnostics_.active_max_bitrate_kbps = profile_.max_bitrate_kbps;

        frame_ = av_frame_alloc();
        if (frame_ == nullptr) {
            stop_runtime_context_only();
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "av_frame_alloc returned null",
                error_detail);
        }

        frame_->format = context_->pix_fmt;
        frame_->width = context_->width;
        frame_->height = context_->height;

        if (prefer_hardware_frame_input && hardware_frame_mapping_required_) {
            source_hw_frame_ = av_frame_alloc();
            if (source_hw_frame_ == nullptr) {
                stop_runtime_context_only();
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "av_frame_alloc returned null for source hardware frame",
                    error_detail);
            }
        } else if (!prefer_hardware_frame_input) {
            const int frame_buffer_result = av_frame_get_buffer(frame_, 32);
            if (frame_buffer_result < 0) {
                stop_runtime_context_only();
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "av_frame_get_buffer failed: " + ffmpeg_error_to_string(frame_buffer_result),
                    error_detail);
            }
        }

        packet_ = av_packet_alloc();
        if (packet_ == nullptr) {
            stop_runtime_context_only();
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "av_packet_alloc returned null",
                error_detail);
        }

        diagnostics_.encoder_name = selected_encoder_name_;
        diagnostics_.input_mode = prefer_hardware_frame_input
            ? (hardware_frame_mapping_required_
                ? hardware_input_plan_.value().input_mode + "-map"
                : hardware_input_plan_.value().input_mode + "-direct")
            : describe_encoder_cpu_input_mode(context_->pix_fmt, false);
        diagnostics_.hardware_frame_input_active = prefer_hardware_frame_input;
        if (prefer_hardware_frame_input) {
            diagnostics_.hardware_input_block_reason.clear();
        }
        diagnostics_.initialized = true;
        diagnostics_.last_failure = EncoderExecutionFailureCategory::kNone;
        diagnostics_.last_error_detail.clear();
        hardware_frame_input_active_ = prefer_hardware_frame_input;
        keyframe_requested_.store(true);

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    void release_rate_override() {
#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
        if (!rate_override_.active || context_ == nullptr) {
            rate_override_.active = false;
            return;
        }
        EncoderRateFields live{
            context_->bit_rate,
            context_->rc_max_rate,
            context_->rc_buffer_size,
            context_->framerate.num,
            context_->framerate.den,
        };
        release_encoder_rate_override(&rate_override_, &live);
        context_->bit_rate = live.bit_rate;
        context_->rc_max_rate = live.max_rate;
        context_->rc_buffer_size = live.buffer_size;
        context_->framerate = AVRational{live.framerate_num, live.framerate_den};
#else
        rate_override_.active = false;
#endif
    }

    void stop_runtime_context_only() {
        release_rate_override();
        // Close drops a packet still inside the encoder. Reopen passes salvage
        // and must return the last keyframe. The one-frame clock stays off
        // until that reopen path is the one a settled frame actually uses.
        drain_encoder_before_close();
        submitted_frames_.clear();
        if (packet_ != nullptr) {
            av_packet_free(&packet_);
            packet_ = nullptr;
        }
        if (source_hw_frame_ != nullptr) {
            av_frame_free(&source_hw_frame_);
            source_hw_frame_ = nullptr;
        }
        if (frame_ != nullptr) {
            av_frame_free(&frame_);
            frame_ = nullptr;
        }
        if (context_ != nullptr) {
            avcodec_free_context(&context_);
            context_ = nullptr;
        }
        if (encoder_hw_frames_context_ != nullptr) {
            av_buffer_unref(&encoder_hw_frames_context_);
            encoder_hw_frames_context_ = nullptr;
        }
        if (encoder_hw_device_context_ != nullptr) {
            av_buffer_unref(&encoder_hw_device_context_);
            encoder_hw_device_context_ = nullptr;
        }
        if (base_d3d11_frames_context_ != nullptr) {
            av_buffer_unref(&base_d3d11_frames_context_);
            base_d3d11_frames_context_ = nullptr;
        }
        if (base_d3d11_device_context_ != nullptr) {
            av_buffer_unref(&base_d3d11_device_context_);
            base_d3d11_device_context_ = nullptr;
        }
#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
        if (sws_context_ != nullptr) {
            sws_freeContext(sws_context_);
            sws_context_ = nullptr;
        }
#endif
        direct_bgra_input_ = false;
        hardware_frame_input_active_ = false;
        hardware_frame_mapping_required_ = false;
    }

    bool reopen_quicksync_clock(
        bool one_frame_clock,
        std::string* error_detail,
        EncodedFramePacket* salvage = nullptr) {
        // Undo a one-frame rate write before this context is drained or freed.
        release_rate_override();
        if (hardware_frame_input_active_ || context_ == nullptr || codec_ == nullptr
            || frame_ == nullptr || packet_ == nullptr || profile_.fps == 0) {
            return false;
        }
        const bool quicksync = selected_encoder_name_ == "h264_qsv"
            || selected_encoder_name_ == "hevc_qsv"
            || selected_encoder_name_ == "av1_qsv";
        if (!quicksync) {
            return false;
        }

        // Init reads the frame rate. Reset on this driver keeps the 30 FPS
        // CBR slice, so the settled picture has to be opened at 1 FPS.
        // A packet still inside the encoder is copied out before it is freed.
        drain_encoder_before_close(salvage);
        submitted_frames_.clear();
        const auto pixel_format = static_cast<AVPixelFormat>(frame_->format);
        avcodec_free_context(&context_);

        const auto open_cleared_clock = [&](bool open_one_frame, std::string* open_error) -> bool {
            context_ = avcodec_alloc_context3(codec_);
            if (context_ == nullptr) {
                quicksync_one_frame_clock_ = false;
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "avcodec_alloc_context3 returned null during QuickSync clock reopen",
                    open_error);
            }
            context_->width = static_cast<int>(profile_.width);
            context_->height = static_cast<int>(profile_.height);
            context_->time_base = AVRational{1, static_cast<int>(profile_.fps)};
            context_->framerate = open_one_frame
                ? AVRational{1, 1}
                : AVRational{static_cast<int>(profile_.fps), 1};
            context_->gop_size = static_cast<int>(profile_.gop_length_frames);
            context_->max_b_frames = 0;
            context_->bit_rate = static_cast<std::int64_t>(profile_.target_bitrate_kbps) * 1000LL;
            context_->rc_max_rate = static_cast<std::int64_t>(profile_.max_bitrate_kbps) * 1000LL;
            context_->pix_fmt = pixel_format;
            context_->thread_count = 1;
            context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
            if (context_->priv_data != nullptr) {
                av_opt_set(context_->priv_data, "async_depth", "1", 0);
                av_opt_set(context_->priv_data, "look_ahead", "0", 0);
                if (context_->bit_rate > 0
                    && context_->bit_rate <= static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
                    const int one_second_bits = static_cast<int>(context_->bit_rate);
                    context_->rc_buffer_size = one_second_bits;
                    context_->rc_initial_buffer_occupancy = open_one_frame
                        ? one_second_bits
                        : one_second_bits / 8;
                    av_opt_set_int(context_->priv_data, "max_frame_size_i", one_second_bits / 8, 0);
                }
                const auto low_delay_brc = profile_.workload == EncoderWorkload::kInteractiveDesktop ? 0 : 1;
                if (av_opt_set_int(context_->priv_data, "low_delay_brc", low_delay_brc, 0) < 0) {
                    avcodec_free_context(&context_);
                    quicksync_one_frame_clock_ = false;
                    return fail(
                        EncoderExecutionFailureCategory::kEncoderInitFailed,
                        "QSV low_delay_brc option could not be applied during clock reopen",
                        open_error);
                }
                if (profile_.codec == EncoderCodec::kH264) {
                    av_opt_set(context_->priv_data, "forced_idr", "1", 0);
                }
                if (profile_.repeat_headers) {
                    av_opt_set(context_->priv_data, "repeat_headers", "1", 0);
                    av_opt_set(context_->priv_data, "repeat-headers", "1", 0);
                    av_opt_set(context_->priv_data, "annexb", "1", 0);
                }
            }
            if (profile_.codec == EncoderCodec::kHevc
                && !configure_forced_idr(context_->priv_data, selected_encoder_name_)) {
                avcodec_free_context(&context_);
                quicksync_one_frame_clock_ = false;
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    selected_encoder_name_ + " forced IDR option could not be applied during clock reopen",
                    open_error);
            }
            const int open_result = avcodec_open2(context_, codec_, nullptr);
            if (open_result < 0) {
                const std::string error = "QuickSync clock reopen failed: " + ffmpeg_error_to_string(open_result);
                avcodec_free_context(&context_);
                quicksync_one_frame_clock_ = false;
                return fail(EncoderExecutionFailureCategory::kEncoderInitFailed, error, open_error);
            }
            if (context_->max_b_frames != 0) {
                avcodec_free_context(&context_);
                quicksync_one_frame_clock_ = false;
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "QuickSync clock reopen did not honor the zero B-frame requirement",
                    open_error);
            }
            quicksync_one_frame_clock_ = open_one_frame;
            if (!open_one_frame) {
                keyframe_requested_.store(true);
            }
            if (open_error != nullptr) {
                open_error->clear();
            }
            return true;
        };

        if (open_cleared_clock(one_frame_clock, error_detail)) {
            return true;
        }
        // A failed 1 FPS open must not be reported as "HEVC cannot open".
        // Rebuild the nominal session and let this one frame fail closed.
        if (one_frame_clock && context_ == nullptr
            && open_cleared_clock(false, error_detail)) {
            diagnostics_.last_failure = EncoderExecutionFailureCategory::kNone;
            diagnostics_.last_error_detail.clear();
            return false;
        }
        return false;
    }

    void drain_encoder_before_close(EncodedFramePacket* salvage = nullptr) {
        if (context_ == nullptr || packet_ == nullptr) {
            return;
        }

        const int send_result = avcodec_send_frame(context_, nullptr);
        if (send_result < 0 && send_result != AVERROR_EOF && send_result != AVERROR(EAGAIN)) {
            return;
        }

        for (int drain_count = 0; drain_count < 128; ++drain_count) {
            const int receive_result = avcodec_receive_packet(context_, packet_);
            if (receive_result < 0) {
                break;
            }
            if (salvage != nullptr && packet_->data != nullptr && packet_->size > 0
                && packet_contains_keyframe(profile_.codec, packet_)) {
                // Return the latest valid IDR through the same size check and
                // PTS association used by ordinary output.
                (void)copy_received_packet(salvage, 0, nullptr);
                continue;
            }
            av_packet_unref(packet_);
        }
    }

    bool hardware_input_device_changed(const CapturedFrame& frame) const {
#if defined(_WIN32) && REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT
        const auto* native = unwrap_d3d11_native_handle(frame);
        if (!hardware_frame_input_active_ || native == nullptr
            || base_d3d11_device_context_ == nullptr) {
            return false;
        }
        const auto* device_context = reinterpret_cast<const AVHWDeviceContext*>(
            base_d3d11_device_context_->data);
        const auto* d3d11_context = static_cast<const AVD3D11VADeviceContext*>(
            device_context->hwctx);
        // A recovered capture backend owns a new device, even on the same adapter.
        // Reopen the encoder and its frame pool before submitting that texture.
        return d3d11_context->device != native->d3d11_device.Get();
#else
        (void)frame;
        return false;
#endif
    }

    bool initialize_hardware_frame_bridge(const CapturedFrame& frame, std::string* error_detail) {
#if !defined(_WIN32) || !REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT
        (void)frame;
        return fail(
            EncoderExecutionFailureCategory::kEncoderInitFailed,
            "D3D11 hardware-frame bridge is unavailable in this build",
            error_detail);
#else
        if (!hardware_input_plan_.has_value()) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "selected encoder does not expose a hardware-frame input plan",
                error_detail);
        }

        auto* native = unwrap_d3d11_native_handle(frame);
        if (native == nullptr || native->d3d11_device == nullptr || native->d3d11_texture == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "captured frame does not carry a D3D11 texture handle",
                error_detail);
        }

        if (frame.width != profile_.width || frame.height != profile_.height) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "D3D11 hardware-frame input requires native capture dimensions",
                error_detail);
        }

        base_d3d11_device_context_ = create_d3d11_device_context_from_existing_device(
            native->owner,
            error_detail);
        if (base_d3d11_device_context_ == nullptr) {
            return false;
        }

        const bool qsv = hardware_input_plan_->device_type == AV_HWDEVICE_TYPE_QSV;
#if !REDCLAW_CAPTURE_HAS_QSV_HWCONTEXT
        if (qsv) {
            return fail(EncoderExecutionFailureCategory::kEncoderInitFailed,
                "QSV surface metadata support is unavailable in this build", error_detail);
        }
#endif
        // QSV allocates 16-aligned surfaces; the codec and crop stay at the
        // visible dimensions (for example 1584x990 inside a 1584x992 surface).
        base_d3d11_frames_context_ = create_d3d11_frames_context(
            base_d3d11_device_context_,
            profile_.width,
            profile_.height,
            AV_PIX_FMT_D3D11,
            native->d3d11_format == DXGI_FORMAT_NV12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_BGRA,
            qsv,
            error_detail);
        if (base_d3d11_frames_context_ == nullptr) {
            return false;
        }

        if (hardware_input_plan_.value().device_type == AV_HWDEVICE_TYPE_D3D11VA
            && hardware_input_plan_.value().pixel_format == AV_PIX_FMT_D3D11) {
            encoder_hw_device_context_ = av_buffer_ref(base_d3d11_device_context_);
            encoder_hw_frames_context_ = av_buffer_ref(base_d3d11_frames_context_);
            hardware_frame_mapping_required_ = false;
        } else {
            const int derive_device_result = av_hwdevice_ctx_create_derived(
                &encoder_hw_device_context_,
                hardware_input_plan_.value().device_type,
                base_d3d11_device_context_,
                0);
            if (derive_device_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "av_hwdevice_ctx_create_derived failed for "
                        + hw_device_type_to_string(hardware_input_plan_.value().device_type)
                        + ": "
                        + ffmpeg_error_to_string(derive_device_result),
                    error_detail);
            }

            const int derive_frames_result = av_hwframe_ctx_create_derived(
                &encoder_hw_frames_context_,
                hardware_input_plan_.value().pixel_format,
                encoder_hw_device_context_,
                base_d3d11_frames_context_,
                0);
            if (derive_frames_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncoderInitFailed,
                    "av_hwframe_ctx_create_derived failed for "
                        + hw_device_type_to_string(hardware_input_plan_.value().device_type)
                        + ": "
                        + ffmpeg_error_to_string(derive_frames_result),
                    error_detail);
            }

#if REDCLAW_CAPTURE_HAS_QSV_HWCONTEXT
            if (qsv) {
                const auto* frames = reinterpret_cast<AVHWFramesContext*>(encoder_hw_frames_context_->data);
                auto* qsv_frames = static_cast<AVQSVFramesContext*>(frames->hwctx);
                for (int i = 0; i < qsv_frames->nb_surfaces; ++i) {
                    auto& info = qsv_frames->surfaces[i].Info;
                    info.CropW = static_cast<mfxU16>(profile_.width);
                    info.CropH = static_cast<mfxU16>(profile_.height);
                    info.FrameRateExtN = profile_.fps;
                    info.FrameRateExtD = 1;
                }
            }
#endif

            hardware_frame_mapping_required_ = true;
        }

        if (encoder_hw_device_context_ == nullptr || encoder_hw_frames_context_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncoderInitFailed,
                "hardware frame bridge initialization returned null contexts",
                error_detail);
        }

        return true;
#endif
    }

    bool prepare_hardware_input_frame(const CapturedFrame& frame, std::string* error_detail) {
#if !defined(_WIN32) || !REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT
        (void)frame;
        return fail(
            EncoderExecutionFailureCategory::kEncodeFailed,
            "D3D11 hardware-frame input is unavailable in this build",
            error_detail);
#else
        if (!hardware_frame_input_active_ || frame_ == nullptr || encoder_hw_frames_context_ == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "hardware-frame encoder input is not initialized",
                error_detail);
        }

        ++diagnostics_.gpu_input_timing.frames;
        D3D11TimingCheckpoint bridge_clock;
        if (hardware_frame_mapping_required_) {
            if (source_hw_frame_ == nullptr || base_d3d11_frames_context_ == nullptr) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "source D3D11 frame context is unavailable",
                    error_detail);
            }

            av_frame_unref(source_hw_frame_);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_release_us);
            const int source_buffer_result = av_hwframe_get_buffer(base_d3d11_frames_context_, source_hw_frame_, 0);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_pool_us);
            if (source_buffer_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "av_hwframe_get_buffer failed for D3D11 source frame: "
                        + ffmpeg_error_to_string(source_buffer_result),
                    error_detail);
            }

            if (!copy_d3d11_native_texture_to_frame(frame, source_hw_frame_, error_detail)) {
                return false;
            }
            bridge_clock.record(nullptr);
            av_frame_unref(frame_);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_release_us);
            frame_->format = hardware_input_plan_->pixel_format;
            frame_->hw_frames_ctx = av_buffer_ref(encoder_hw_frames_context_);
            if (frame_->hw_frames_ctx == nullptr) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "av_buffer_ref failed for mapped encoder hardware frame",
                    error_detail);
            }

            // A derived context maps this exact pool surface, retaining its
            // lease. FFmpeg rejects HW->HW transfer into a derived context.
            const int map_result = av_hwframe_map(frame_, source_hw_frame_, AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_map_us);
            if (map_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "av_hwframe_map failed for encoder hardware frame: " + ffmpeg_error_to_string(map_result),
                    error_detail);
            }
            av_frame_unref(source_hw_frame_);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_release_us);
        } else {
            av_frame_unref(frame_);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_release_us);
            const int encoder_buffer_result = av_hwframe_get_buffer(encoder_hw_frames_context_, frame_, 0);
            bridge_clock.record(&diagnostics_.gpu_input_timing.frame_pool_us);
            if (encoder_buffer_result < 0) {
                return fail(
                    EncoderExecutionFailureCategory::kEncodeFailed,
                    "av_hwframe_get_buffer failed for D3D11 encoder frame: "
                        + ffmpeg_error_to_string(encoder_buffer_result),
                    error_detail);
            }

            if (!copy_d3d11_native_texture_to_frame(frame, frame_, error_detail)) {
                return false;
            }
        }

        frame_->width = context_->width;
        frame_->height = context_->height;
        frame_->format = context_->pix_fmt;
        return true;
#endif
    }

#if defined(_WIN32) && REDCLAW_CAPTURE_HAS_D3D11_HWCONTEXT
    AVBufferRef* create_d3d11_device_context_from_existing_device(
        const std::shared_ptr<D3D11CaptureDevice>& owner,
        std::string* error_detail) {
        ID3D11Device* device = owner ? owner->device.Get() : nullptr;
        if (device == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "D3D11 hardware-frame bridge requires a non-null device";
            }
            return nullptr;
        }

        AVBufferRef* device_context = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (device_context == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "av_hwdevice_ctx_alloc returned null for D3D11VA";
            }
            return nullptr;
        }

        auto* hw_device_context = reinterpret_cast<AVHWDeviceContext*>(device_context->data);
        auto* d3d11_hw_context = reinterpret_cast<AVD3D11VADeviceContext*>(hw_device_context->hwctx);
        hw_device_context->user_opaque = new std::shared_ptr<D3D11CaptureDevice>(owner);
        hw_device_context->free = [](AVHWDeviceContext* context) {
            delete static_cast<std::shared_ptr<D3D11CaptureDevice>*>(context->user_opaque);
        };
        d3d11_hw_context->lock_ctx = owner.get();
        d3d11_hw_context->lock = [](void* value) { static_cast<D3D11CaptureDevice*>(value)->mutex.lock(); };
        d3d11_hw_context->unlock = [](void* value) { static_cast<D3D11CaptureDevice*>(value)->mutex.unlock(); };
        device->AddRef();
        d3d11_hw_context->device = device;

        ComPtr<ID3D11DeviceContext> immediate_context;
        device->GetImmediateContext(&immediate_context);
        if (immediate_context == nullptr) {
            av_buffer_unref(&device_context);
            if (error_detail != nullptr) {
                *error_detail = "failed to query D3D11 immediate context";
            }
            return nullptr;
        }

        immediate_context.Get()->AddRef();
        d3d11_hw_context->device_context = immediate_context.Get();
        const int init_result = av_hwdevice_ctx_init(device_context);
        if (init_result < 0) {
            av_buffer_unref(&device_context);
            if (error_detail != nullptr) {
                *error_detail = "av_hwdevice_ctx_init failed for D3D11VA: "
                    + ffmpeg_error_to_string(init_result);
            }
            return nullptr;
        }

        return device_context;
    }

    AVBufferRef* create_d3d11_frames_context(
        AVBufferRef* device_context,
        std::uint32_t width,
        std::uint32_t height,
        AVPixelFormat hardware_pixel_format,
        AVPixelFormat software_pixel_format,
        bool qsv,
        std::string* error_detail) {
        if (device_context == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "hardware frames context requires a non-null device context";
            }
            return nullptr;
        }

        AVBufferRef* frames_context = av_hwframe_ctx_alloc(device_context);
        if (frames_context == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "av_hwframe_ctx_alloc returned null";
            }
            return nullptr;
        }

        const auto desc = describe_d3d11_encoder_pool(width, height,
            software_pixel_format == AV_PIX_FMT_NV12 ? DXGI_FORMAT_NV12 : DXGI_FORMAT_B8G8R8A8_UNORM, qsv);
        auto* hw_frames_context = reinterpret_cast<AVHWFramesContext*>(frames_context->data);
        hw_frames_context->format = hardware_pixel_format;
        hw_frames_context->sw_format = software_pixel_format;
        hw_frames_context->width = static_cast<int>(desc.Width);
        hw_frames_context->height = static_cast<int>(desc.Height);
        hw_frames_context->initial_pool_size = static_cast<int>(desc.ArraySize);
        auto* d3d11_frames = static_cast<AVD3D11VAFramesContext*>(hw_frames_context->hwctx);
        // One NV12 texture per surface. A decoder-target array records a slice
        // index, but this Intel driver encodes slice 0 of that array, so the
        // filled slice is never the one that gets encoded. Render-target
        // allocation makes FFmpeg create ArraySize=1 textures and map each QSV
        // surface by texture pointer.
        d3d11_frames->BindFlags = qsv ? D3D11_BIND_RENDER_TARGET : desc.BindFlags;

        const int init_result = av_hwframe_ctx_init(frames_context);
        if (init_result < 0) {
            av_buffer_unref(&frames_context);
            if (error_detail != nullptr) {
                *error_detail = "av_hwframe_ctx_init failed for D3D11 frames: "
                    + ffmpeg_error_to_string(init_result);
            }
            return nullptr;
        }

        return frames_context;
    }

    bool copy_d3d11_native_texture_to_frame(
        const CapturedFrame& frame,
        AVFrame* destination_frame,
        std::string* error_detail) {
        auto* native = unwrap_d3d11_native_handle(frame);
        if (native == nullptr || native->d3d11_device == nullptr || native->d3d11_texture == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "captured frame does not provide a D3D11 texture",
                error_detail);
        }

        if (destination_frame == nullptr || destination_frame->data[0] == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "destination hardware frame does not contain a D3D11 texture",
                error_detail);
        }

        auto* destination_texture = reinterpret_cast<ID3D11Texture2D*>(destination_frame->data[0]);
        ComPtr<ID3D11Device> destination_device;
        destination_texture->GetDevice(&destination_device);
        if (destination_device.Get() != native->d3d11_device.Get()) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "source and destination D3D11 textures belong to different devices",
                error_detail);
        }
        const std::uint32_t destination_subresource = destination_frame->data[1] == nullptr
            ? 0U
            : static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(destination_frame->data[1]));

        D3D11_TEXTURE2D_DESC source_desc{};
        native->d3d11_texture->GetDesc(&source_desc);
        D3D11_TEXTURE2D_DESC destination_desc{};
        destination_texture->GetDesc(&destination_desc);
        if (source_desc.Format != destination_desc.Format
            || frame.width > source_desc.Width || frame.height > source_desc.Height
            || frame.width > destination_desc.Width || frame.height > destination_desc.Height) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "source and destination D3D11 texture dimensions differ",
                error_detail);
        }

        ComPtr<ID3D11DeviceContext> immediate_context;
        native->d3d11_device->GetImmediateContext(&immediate_context);
        if (immediate_context == nullptr) {
            return fail(
                EncoderExecutionFailureCategory::kEncodeFailed,
                "failed to query D3D11 immediate context for texture upload",
                error_detail);
        }

        D3D11TimingCheckpoint copy_clock;
        std::lock_guard context_lock(native->owner->mutex);
        copy_clock.record(&diagnostics_.gpu_input_timing.copy_lock_wait_us);
        const D3D11_BOX visible{0, 0, 0, frame.width, frame.height, 1};
        immediate_context->CopySubresourceRegion(
            destination_texture,
            destination_subresource,
            0,
            0,
            0,
            native->d3d11_texture.Get(),
            native->d3d11_subresource_index,
            &visible);
        copy_clock.record(&diagnostics_.gpu_input_timing.copy_submit_us);

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }
#endif
#endif

    EncoderConfigProfile profile_{};
    int still_buffer_bits_ = 0;
    EncoderExecutionDiagnostics diagnostics_{};
    std::string selected_encoder_name_;
    EncoderBackendType selected_backend_ = EncoderBackendType::kSoftware;
    bool direct_bgra_input_ = false;
    bool hardware_frame_input_active_ = false;
    bool hardware_frame_input_allowed_ = true;
    HardwareInputPolicy hardware_input_policy_;
    bool hardware_frame_mapping_required_ = false;
#ifdef _WIN32
    D3D11VideoProcessorScaler d3d11_scaler_;
#endif
    std::uint64_t next_pts_ = 0;
    std::chrono::steady_clock::time_point pts_origin_{};
    std::atomic_bool keyframe_requested_{false};
    std::atomic_bool still_reference_requested_{false};
    std::atomic<std::uint8_t> refresh_reason_{
        static_cast<std::uint8_t>(EncoderRefreshReason::kNone)};
    bool quicksync_one_frame_clock_ = false;
    EncoderRateOverride rate_override_{};
    std::atomic<std::uint32_t> keyframe_request_count_{0};

#if REDCLAW_CAPTURE_HAS_LIBAVCODEC
    std::deque<detail::SubmittedEncoderFrame> submitted_frames_;
    const AVCodec* codec_ = nullptr;
    AVCodecContext* context_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVFrame* source_hw_frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    std::optional<EncoderHardwareInputPlan> hardware_input_plan_;
    AVBufferRef* base_d3d11_device_context_ = nullptr;
    AVBufferRef* base_d3d11_frames_context_ = nullptr;
    AVBufferRef* encoder_hw_device_context_ = nullptr;
    AVBufferRef* encoder_hw_frames_context_ = nullptr;
#if REDCLAW_CAPTURE_HAS_LIBSWSCALE
    SwsContext* sws_context_ = nullptr;
#endif
#endif
};

EncoderExecutionSession::EncoderExecutionSession()
    : impl_(std::make_unique<Impl>()) {}

EncoderExecutionSession::~EncoderExecutionSession() = default;

bool EncoderExecutionSession::start(
    const EncoderConfigProfile& profile,
    const EncoderBackendBridgePlan& bridge_plan,
    std::string* error_detail) {
    return impl_->start(profile, bridge_plan, error_detail);
}

bool EncoderExecutionSession::encode_bgra_frame(
    const CapturedFrame& frame,
    std::uint64_t timestamp_ms,
    EncodedFramePacket* packet,
    std::string* error_detail,
    const EncoderFrameSubmission& submission) {
    const bool ready = impl_->encode_bgra_frame(frame, timestamp_ms, packet, error_detail, submission);
    if (packet != nullptr) {
        packet->pending_recovery_generation = ready && packet->submission.capture_generation == 0
            ? impl_->pending_recovery_generation(submission)
            : 0;
    }
    return ready;
}

void EncoderExecutionSession::request_keyframe() {
    impl_->request_keyframe();
}

void EncoderExecutionSession::request_still_reference() {
    impl_->request_still_reference();
}

EncoderRateControlUpdateStatus EncoderExecutionSession::update_rate_control(
    std::uint32_t target_bitrate_kbps,
    std::uint32_t max_bitrate_kbps,
    std::string* error_detail) {
    return impl_->update_rate_control(
        target_bitrate_kbps,
        max_bitrate_kbps,
        error_detail);
}

void EncoderExecutionSession::stop() {
    impl_->stop();
}

bool EncoderExecutionSession::is_running() const {
    return impl_->is_running();
}

EncoderExecutionDiagnostics EncoderExecutionSession::diagnostics() const {
    return impl_->diagnostics();
}

bool start_encoder_execution_from_bridge(
    const EncoderProfileRequest& profile_request,
    const EncoderBackendBridgeRequest& bridge_request,
    EncoderExecutionSession* session,
    EncoderBackendBridgePlan* resolved_plan,
    std::string* error_detail) {
    if (session == nullptr || resolved_plan == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "encoder execution bridge start requires non-null session and resolved_plan";
        }
        return false;
    }

    EncoderConfigProfile profile;
    if (!build_low_latency_encoder_profile(profile_request, &profile, error_detail)) {
        return false;
    }

    return start_encoder_execution_from_bridge(
        profile,
        bridge_request,
        session,
        resolved_plan,
        error_detail);
}

bool start_encoder_execution_from_bridge(
    const EncoderConfigProfile& profile,
    const EncoderBackendBridgeRequest& bridge_request,
    EncoderExecutionSession* session,
    EncoderBackendBridgePlan* resolved_plan,
    std::string* error_detail) {
    if (session == nullptr || resolved_plan == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "encoder execution bridge start requires non-null session and resolved_plan";
        }
        return false;
    }

    EncoderBackendCapabilities capabilities;
    if (!detect_encoder_backend_capabilities(&capabilities, error_detail)) {
        return false;
    }

    EncoderBackendCapabilities remaining_capabilities = capabilities;
    std::string combined_error;
    std::size_t attempt_count = 0;

    while (true) {
        EncoderBackendBridgePlan attempt_plan;
        std::string plan_error;
        if (!build_encoder_backend_bridge_plan(bridge_request, remaining_capabilities, &attempt_plan, &plan_error)) {
            if (error_detail != nullptr) {
                if (combined_error.empty()) {
                    *error_detail = plan_error;
                } else if (plan_error.empty()) {
                    *error_detail = combined_error;
                } else {
                    *error_detail = combined_error + "; " + plan_error;
                }
            }
            return false;
        }

        std::string start_error;
        if (session->start(profile, attempt_plan, &start_error)) {
            *resolved_plan = attempt_plan;
            if (attempt_count > 0) {
                resolved_plan->fallback_applied = true;
                resolved_plan->reason += " after runtime start fallback: " + combined_error;
            }
            if (error_detail != nullptr) {
                error_detail->clear();
            }
            return true;
        }

        if (!combined_error.empty()) {
            combined_error += "; ";
        }
        combined_error += describe_encoder_backend(attempt_plan.selected_backend) + " encoder start failed";
        if (!start_error.empty()) {
            combined_error += ": " + start_error;
        }

        if (!is_hardware_backend(attempt_plan.selected_backend)
            || (!bridge_request.allow_hardware_fallback && bridge_request.preferred_backend != EncoderBackendType::kAuto)) {
            if (error_detail != nullptr) {
                *error_detail = combined_error;
            }
            return false;
        }

        disable_backend_capability(attempt_plan.selected_backend, &remaining_capabilities);
        ++attempt_count;
    }
}

CaptureFallbackDecision evaluate_capture_fallback_decision(
    const CaptureHealthSignals& signals,
    const CaptureSessionConfig& config) {
    CaptureFallbackDecision decision;

    if (!config.fallback_enabled) {
        return decision;
    }

    if (signals.backend != CaptureBackendType::kDesktopDuplication) {
        return decision;
    }

    if (signals.consecutive_failures >= config.max_consecutive_failures_before_fallback) {
        decision.should_switch_backend = true;
        decision.reason = "consecutive capture failure threshold exceeded";
        return decision;
    }

    return decision;
}

CaptureGeometryUpdateDecision evaluate_capture_geometry_update(
    std::uint32_t current_width,
    std::uint32_t current_height,
    std::uint32_t next_width,
    std::uint32_t next_height,
    std::uint64_t current_revision) {
    CaptureGeometryUpdateDecision decision;
    decision.next_revision = current_revision;
    if (next_width == 0 || next_height == 0) {
        return decision;
    }

    decision.valid = true;
    decision.changed = current_width != next_width || current_height != next_height;
    if (!decision.changed) {
        return decision;
    }

    if (current_revision == 0) {
        decision.next_revision = 1;
    } else if (current_revision < std::numeric_limits<std::uint64_t>::max()) {
        decision.next_revision = current_revision + 1;
    }
    return decision;
}

bool run_capture_stability_probe(
    const CaptureStabilityRunConfig& config,
    CaptureStabilityRunResult* result,
    std::string* error_detail) {
    if (result == nullptr) {
        if (error_detail != nullptr) {
            *error_detail = "result output must be non-null";
        }
        return false;
    }

    *result = CaptureStabilityRunResult{};

    if (config.run_duration_seconds == 0) {
        result->error = "run_duration_seconds must be greater than zero";
        if (error_detail != nullptr) {
            *error_detail = result->error;
        }
        return false;
    }

    WindowsCaptureSession session;
    std::string start_error;
    if (!session.start(config.capture_config, &start_error)) {
        result->error = start_error;
        if (error_detail != nullptr) {
            *error_detail = start_error;
        }
        return false;
    }

    result->backend = session.activeBackend();

    const auto begin = std::chrono::steady_clock::now();
    const auto deadline = begin + std::chrono::seconds(config.run_duration_seconds);

    std::uint32_t consecutive_timeouts = 0;
    std::uint32_t consecutive_failures = 0;

    while (std::chrono::steady_clock::now() < deadline) {
        ++result->capture_attempts;

        CapturedFrame frame;
        std::string capture_error;
        if (session.captureFrame(&frame, &capture_error)) {
            ++result->frames_captured;
            consecutive_timeouts = 0;
            consecutive_failures = 0;
            continue;
        }

        if (capture_error == "timeout waiting for desktop frame") {
            ++result->timeout_count;
            ++consecutive_timeouts;
            if (consecutive_timeouts > result->max_consecutive_timeouts_seen) {
                result->max_consecutive_timeouts_seen = consecutive_timeouts;
            }

            if (consecutive_timeouts > config.max_consecutive_timeouts) {
                result->error = "exceeded max consecutive capture timeouts";
                break;
            }
            continue;
        }

        ++result->failure_count;
        ++consecutive_failures;
        if (consecutive_failures > result->max_consecutive_failures_seen) {
            result->max_consecutive_failures_seen = consecutive_failures;
        }

        if (consecutive_failures > config.max_consecutive_failures) {
            result->error = "exceeded max consecutive capture failures: " + capture_error;
            break;
        }
    }

    const auto end = std::chrono::steady_clock::now();
    result->run_duration_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(end - begin).count());

    if (result->run_duration_ms > 0) {
        result->average_fps =
            static_cast<double>(result->frames_captured) * 1000.0 / static_cast<double>(result->run_duration_ms);
    }

    const auto telemetry = session.telemetry();
    result->backend = telemetry.active_backend;
    result->backend_switch_count = telemetry.backend_switch_count;
    result->fallback_attempt_count = telemetry.fallback_attempt_count;
    result->stale_frame_count = telemetry.stale_frame_count;
    result->black_frame_ratio = telemetry.black_frame_ratio;
    result->frame_present_delta_ms = telemetry.frame_present_delta_ms;

    session.stop();

    if (result->frames_captured == 0 && result->error.empty()) {
        result->error = "stability run finished without captured frames";
    }

    result->ok = result->error.empty();

    if (error_detail != nullptr) {
        *error_detail = result->error;
    }

    return result->ok;
}

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

void log_capture_pointer_geometry(
    std::string_view event,
    std::string_view backend,
    std::string_view display_id,
    int output_index,
    std::int32_t origin_x,
    std::int32_t origin_y,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t rotation,
    std::uint64_t revision,
    const DXGI_OUTPUT_DESC* output_desc) {
    redclaw::diag::PointerGeometryRecord record;
    record.event = event;
    record.backend = backend;
    record.display_id = display_id;
    record.output_index = output_index;
    record.origin_x = origin_x;
    record.origin_y = origin_y;
    record.width = width;
    record.height = height;
    record.rotation = rotation;
    record.revision = revision;
    if (output_desc != nullptr) {
        record.getdesc_valid = true;
        record.getdesc_left = output_desc->DesktopCoordinates.left;
        record.getdesc_top = output_desc->DesktopCoordinates.top;
        record.getdesc_right = output_desc->DesktopCoordinates.right;
        record.getdesc_bottom = output_desc->DesktopCoordinates.bottom;
    }
    redclaw::diag::fill_thread_dpi_snapshot(&record);
    redclaw::diag::emit_pointer_diagnostic_line(
        redclaw::diag::format_pointer_geometry_line(record));
}

class DdaCaptureBackend final : public ICaptureBackend {
public:
    bool start(const CaptureSessionConfig& config, std::string* error_detail) override {
        stop();

        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
        constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        };

        ComPtr<IDXGIFactory1> factory;
        const HRESULT factory_hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        ComPtr<IDXGIAdapter1> selected_adapter;
        const HRESULT adapter_enum_hr = SUCCEEDED(factory_hr)
            ? factory->EnumAdapters1(config.adapter_index, &selected_adapter)
            : factory_hr;
        if (FAILED(adapter_enum_hr) || selected_adapter == nullptr) {
            record_failure(CaptureFailureStage::kEnumerateOutput, adapter_enum_hr);
            if (error_detail != nullptr) {
                *error_detail = "failed to enumerate DXGI adapter index="
                    + std::to_string(config.adapter_index);
            }
            return false;
        }
        ComPtr<IDXGIAdapter> adapter;
        selected_adapter.As(&adapter);

        const HRESULT create_hr = D3D11CreateDevice(
            adapter.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            0,
            kFeatureLevels,
            ARRAYSIZE(kFeatureLevels),
            D3D11_SDK_VERSION,
            &device,
            &feature_level,
            &context);
        if (FAILED(create_hr)) {
            record_failure(CaptureFailureStage::kCreateDevice, create_hr);
            if (error_detail != nullptr) {
                *error_detail = "D3D11CreateDevice failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(create_hr));
            }
            return false;
        }

        DXGI_ADAPTER_DESC adapter_desc{};
        const HRESULT adapter_desc_hr = adapter->GetDesc(&adapter_desc);
        const std::string adapter_summary = SUCCEEDED(adapter_desc_hr)
            ? wide_to_utf8(adapter_desc.Description)
            : "unknown-adapter";

        ComPtr<IDXGIOutput> output;
        const HRESULT output_hr = adapter->EnumOutputs(config.output_index, &output);
        if (FAILED(output_hr) || output == nullptr) {
            record_failure(CaptureFailureStage::kEnumerateOutput, output_hr);
            if (error_detail != nullptr) {
                *error_detail = "failed to enumerate DXGI output index="
                    + std::to_string(config.output_index)
                    + " adapter=\"" + adapter_summary + "\" hr="
                    + format_hex_u32(static_cast<std::uint32_t>(output_hr));
            }
            return false;
        }

        DXGI_OUTPUT_DESC output_desc{};
        const HRESULT output_desc_hr = output->GetDesc(&output_desc);
        const std::string output_summary = SUCCEEDED(output_desc_hr)
            ? wide_to_utf8(output_desc.DeviceName)
            : "unknown-output";

        ComPtr<IDXGIOutput1> output1;
        const HRESULT output1_hr = output.As(&output1);
        if (FAILED(output1_hr) || output1 == nullptr) {
            record_failure(CaptureFailureStage::kEnumerateOutput, output1_hr);
            if (error_detail != nullptr) {
                *error_detail = "failed to query IDXGIOutput1 output=\""
                    + output_summary + "\" hr="
                    + format_hex_u32(static_cast<std::uint32_t>(output1_hr));
            }
            return false;
        }

        ComPtr<IDXGIOutputDuplication> duplication;
        const HRESULT dup_hr = output1->DuplicateOutput(device.Get(), &duplication);
        if (FAILED(dup_hr) || duplication == nullptr) {
            record_failure(CaptureFailureStage::kDuplicateOutput, dup_hr);
            if (error_detail != nullptr) {
                *error_detail = "DuplicateOutput failed adapter=\"" + adapter_summary
                    + "\" output=\"" + output_summary + "\" hr="
                    + format_hex_u32(static_cast<std::uint32_t>(dup_hr));
            }
            return false;
        }

        device_owner_ = D3D11CaptureDevice::create(device.Get());
        if (!device_owner_) {
            assign_error("D3D11 shared context protection unavailable", error_detail);
            return false;
        }
        device_ = std::move(device);
        context_ = std::move(context);
        duplication_ = std::move(duplication);
        if (SUCCEEDED(output_desc_hr)) {
            desktop_origin_x_ = output_desc.DesktopCoordinates.left;
            desktop_origin_y_ = output_desc.DesktopCoordinates.top;
            desktop_width_ = static_cast<std::uint32_t>(
                output_desc.DesktopCoordinates.right - output_desc.DesktopCoordinates.left);
            desktop_height_ = static_cast<std::uint32_t>(
                output_desc.DesktopCoordinates.bottom - output_desc.DesktopCoordinates.top);
            switch (output_desc.Rotation) {
            case DXGI_MODE_ROTATION_ROTATE90: desktop_rotation_ = 90; break;
            case DXGI_MODE_ROTATION_ROTATE180: desktop_rotation_ = 180; break;
            case DXGI_MODE_ROTATION_ROTATE270: desktop_rotation_ = 270; break;
            default: desktop_rotation_ = 0; break;
            }
            desktop_geometry_revision_ = 1;
        }
        pointer_diag_display_id_ = config.display_id;
        pointer_diag_output_index_ = config.output_index;
        log_capture_pointer_geometry(
            "capture_getdesc",
            "dda",
            pointer_diag_display_id_,
            static_cast<int>(pointer_diag_output_index_),
            desktop_origin_x_,
            desktop_origin_y_,
            desktop_width_,
            desktop_height_,
            desktop_rotation_,
            desktop_geometry_revision_,
            SUCCEEDED(output_desc_hr) ? &output_desc : nullptr);
        frame_acquire_timeout_ms_ = config.frame_acquire_timeout_ms;
        frame_delivery_ = config.frame_delivery;
        adapter_identity_ = capture_adapter_identity(device_.Get());
        return true;
    }

    bool capture_frame(
        CapturedFrame* frame,
        CaptureFrameStageTelemetry* stage_telemetry,
        std::string* error_detail) override {
        if (stage_telemetry != nullptr) {
            *stage_telemetry = CaptureFrameStageTelemetry{};
        }
        if (frame == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "frame pointer must be non-null";
            }
            return false;
        }

        if (!is_running()) {
            if (error_detail != nullptr) {
                *error_detail = "capture backend is not running";
            }
            return false;
        }

        DXGI_OUTDUPL_FRAME_INFO frame_info{};
        ComPtr<IDXGIResource> desktop_resource;
        const auto acquire_start = std::chrono::steady_clock::now();
        const auto acquisition = wait_for_dda_frame(frame_acquire_timeout_ms_,
            [&](std::uint32_t timeout_ms) {
                return duplication_->AcquireNextFrame(timeout_ms, &frame_info, &desktop_resource);
            },
            [] { return std::chrono::steady_clock::now(); },
            [](auto deadline) { std::this_thread::sleep_until(deadline); });
        const HRESULT acquire_hr = acquisition.status;
        const auto wait_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - acquire_start)
                .count());
        if (stage_telemetry != nullptr) {
            stage_telemetry->wait_us = wait_us;
            stage_telemetry->dda_acquire_polls = acquisition.polls;
            stage_telemetry->dda_external_waits = acquisition.waits;
            stage_telemetry->accumulated_frames = frame_info.AccumulatedFrames;
        }

        if (acquire_hr == DXGI_ERROR_WAIT_TIMEOUT) {
            record_failure(CaptureFailureStage::kAcquireFrame, acquire_hr);
            if (stage_telemetry != nullptr) {
                stage_telemetry->timeout = true;
            }
            if (error_detail != nullptr) {
                *error_detail = "timeout waiting for desktop frame";
            }
            return false;
        }
        if (FAILED(acquire_hr) || desktop_resource == nullptr) {
            record_failure(CaptureFailureStage::kAcquireFrame,
                FAILED(acquire_hr) ? acquire_hr : E_UNEXPECTED);
            if (error_detail != nullptr) {
                *error_detail = "AcquireNextFrame failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(acquire_hr));
            }
            return false;
        }

        const auto copy_start = std::chrono::steady_clock::now();
        std::lock_guard context_lock(device_owner_->mutex);
        auto store_copy_us = [&]() {
            if (stage_telemetry != nullptr) {
                stage_telemetry->copy_us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - copy_start)
                        .count());
            }
        };

        if (frame_info.LastMouseUpdateTime.QuadPart != 0) {
            cursor_placement_.x = frame_info.PointerPosition.Position.x;
            cursor_placement_.y = frame_info.PointerPosition.Position.y;
            cursor_placement_.visible = frame_info.PointerPosition.Visible != FALSE;
            cursor_placement_.rotation = desktop_rotation_;
        }
        if (frame_info.PointerShapeBufferSize != 0) {
            pointer_shape_buffer_.resize(frame_info.PointerShapeBufferSize);
            DXGI_OUTDUPL_POINTER_SHAPE_INFO shape_info{};
            UINT needed = 0;
            const HRESULT pointer_hr = duplication_->GetFramePointerShape(
                static_cast<UINT>(pointer_shape_buffer_.size()), pointer_shape_buffer_.data(), &needed, &shape_info);
            if (FAILED(pointer_hr) || !cursor_shape_.update(static_cast<CaptureCursorKind>(shape_info.Type),
                    shape_info.Width, shape_info.Height, shape_info.Pitch, pointer_shape_buffer_)) {
                record_failure(CaptureFailureStage::kCursor, FAILED(pointer_hr) ? pointer_hr : E_INVALIDARG);
                duplication_->ReleaseFrame();
                assign_error("DDA pointer shape unavailable", error_detail);
                return false;
            }
        }

        ComPtr<ID3D11Texture2D> frame_texture;
        const HRESULT texture_hr = desktop_resource.As(&frame_texture);
        if (FAILED(texture_hr) || frame_texture == nullptr) {
            record_failure(CaptureFailureStage::kAcquireFrame, FAILED(texture_hr) ? texture_hr : E_UNEXPECTED);
            duplication_->ReleaseFrame();
            store_copy_us();
            if (error_detail != nullptr) {
                *error_detail = "failed to query frame texture";
            }
            return false;
        }

        D3D11_TEXTURE2D_DESC desc{};
        frame_texture->GetDesc(&desc);

        if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
            duplication_->ReleaseFrame();
            store_copy_us();
            if (error_detail != nullptr) {
                *error_detail = "captured frame is not BGRA (DXGI_FORMAT_B8G8R8A8_UNORM)";
            }
            return false;
        }

        frame->width = desc.Width;
        frame->height = desc.Height;
        frame->bgra = true;
        frame->adapter_identity = adapter_identity_;
        frame->row_pitch = desc.Width * 4;
        frame->desktop_origin_x = desktop_origin_x_;
        frame->desktop_origin_y = desktop_origin_y_;
        frame->desktop_width = desktop_width_ == 0 ? desc.Width : desktop_width_;
        frame->desktop_height = desktop_height_ == 0 ? desc.Height : desktop_height_;
        frame->desktop_rotation = desktop_rotation_;
        frame->desktop_geometry_revision = desktop_geometry_revision_ == 0 ? 1 : desktop_geometry_revision_;
        frame->native_handle_type = CapturedFrameNativeHandleType::kNone;
        frame->native_handle.reset();

        bool native_frame_ready = false;
        if (frame_delivery_ != CaptureFrameDelivery::kCpu) {
            D3D11_TEXTURE2D_DESC native_desc = desc;
            // A video-processor input view does not accept a texture whose only
            // bind flag is D3D11_BIND_SHADER_RESOURCE.  BindFlags == 0 is
            // explicitly supported and the texture is only used as a
            // CopyResource destination before VideoProcessorBlt/encoder copy.
            native_desc.BindFlags = 0;
            native_desc.CPUAccessFlags = 0;
            native_desc.Usage = D3D11_USAGE_DEFAULT;
            native_desc.MiscFlags = 0;

            auto native_handle = acquire_native_frame_handle(native_desc, stage_telemetry);
            if (native_handle != nullptr) {
                context_->CopyResource(native_handle->d3d11_texture.Get(), frame_texture.Get());
                if (stage_telemetry) stage_telemetry->native_frame_copied = true;
                const HRESULT cursor_hr = cursor_gpu_.composite(device_.Get(), context_.Get(),
                    native_handle->d3d11_texture.Get(), cursor_shape_, cursor_placement_);
                if (FAILED(cursor_hr)) {
                    record_failure(CaptureFailureStage::kCursor, cursor_hr);
                    duplication_->ReleaseFrame();
                    assign_error("DDA GPU cursor composition failed hr="
                        + format_hex_u32(static_cast<std::uint32_t>(cursor_hr)), error_detail);
                    return false;
                }
                frame->native_handle_type = CapturedFrameNativeHandleType::kD3D11Texture2D;
                frame->native_handle = std::move(native_handle);
                native_frame_ready = true;
            }
        }

        if (frame_delivery_ == CaptureFrameDelivery::kGpu && native_frame_ready) {
            frame->row_pitch = 0;
            frame->data.clear();
            duplication_->ReleaseFrame();
            store_copy_us();
            if (error_detail != nullptr) {
                error_detail->clear();
            }
            return true;
        }

        auto reset_staging_texture = [&]() {
            staging_texture_.Reset();
            staging_texture_width_ = 0;
            staging_texture_height_ = 0;
            staging_texture_format_ = DXGI_FORMAT_UNKNOWN;
        };

        auto ensure_staging_texture = [&]() -> bool {
            if (staging_texture_ != nullptr
                && staging_texture_width_ == desc.Width
                && staging_texture_height_ == desc.Height
                && staging_texture_format_ == desc.Format) {
                return true;
            }

            D3D11_TEXTURE2D_DESC staging_desc = desc;
            staging_desc.BindFlags = 0;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.MiscFlags = 0;

            ComPtr<ID3D11Texture2D> staging_texture;
            const HRESULT staging_hr = device_->CreateTexture2D(&staging_desc, nullptr, &staging_texture);
            if (FAILED(staging_hr) || staging_texture == nullptr) {
                record_failure(CaptureFailureStage::kReadback, FAILED(staging_hr) ? staging_hr : E_UNEXPECTED);
                return false;
            }

            staging_texture_ = std::move(staging_texture);
            staging_texture_width_ = desc.Width;
            staging_texture_height_ = desc.Height;
            staging_texture_format_ = desc.Format;
            return true;
        };

        auto map_staging_texture = [&](D3D11_MAPPED_SUBRESOURCE* mapped) -> bool {
            if (mapped == nullptr || staging_texture_ == nullptr) {
                return false;
            }

            context_->CopyResource(staging_texture_.Get(), frame_texture.Get());
            if (stage_telemetry) stage_telemetry->gpu_readback = true;
            const HRESULT map_hr = context_->Map(staging_texture_.Get(), 0, D3D11_MAP_READ, 0, mapped);
            if (FAILED(map_hr)) { record_failure(CaptureFailureStage::kReadback, map_hr); }
            return SUCCEEDED(map_hr) && mapped->pData != nullptr;
        };

        if (!ensure_staging_texture()) {
            duplication_->ReleaseFrame();
            store_copy_us();
            if (error_detail != nullptr) {
                *error_detail = "failed to create staging texture";
            }
            return false;
        }

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (!map_staging_texture(&mapped)) {
            reset_staging_texture();
            duplication_->ReleaseFrame();
            store_copy_us();
            if (error_detail != nullptr) {
                *error_detail = "failed to map staging texture";
            }
            return false;
        }

        {
            prepare_capture_cpu_buffer(*frame, stage_telemetry);
            if (stage_telemetry) stage_telemetry->cpu_frame_copied = true;

            const auto* src = static_cast<const std::uint8_t*>(mapped.pData);
            for (std::uint32_t y = 0; y < frame->height; ++y) {
                const auto* src_row = src + static_cast<std::size_t>(y) * mapped.RowPitch;
                auto* dst_row = frame->data.data() + static_cast<std::size_t>(y) * frame->row_pitch;
                std::memcpy(dst_row, src_row, frame->row_pitch);
            }
        }

        context_->Unmap(staging_texture_.Get(), 0);
        composite_capture_cursor(cursor_shape_, cursor_placement_, frame->data,
            frame->width, frame->height, frame->row_pitch);
        duplication_->ReleaseFrame();
        store_copy_us();

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    void configure_frame_delivery(CaptureFrameDelivery delivery) override {
        frame_delivery_ = delivery;
    }

    void stop() override {
        staging_texture_.Reset();
        cursor_gpu_.reset();
        cursor_shape_ = {};
        cursor_placement_ = {};
        pointer_shape_buffer_.clear();
        native_frame_pool_.clear();
        duplication_.Reset();
        context_.Reset();
        device_.Reset();
        device_owner_.reset();
        staging_texture_width_ = 0;
        staging_texture_height_ = 0;
        staging_texture_format_ = DXGI_FORMAT_UNKNOWN;
        native_texture_width_ = 0;
        native_texture_height_ = 0;
        native_texture_format_ = DXGI_FORMAT_UNKNOWN;
        desktop_origin_x_ = 0;
        desktop_origin_y_ = 0;
        desktop_width_ = 0;
        desktop_height_ = 0;
        desktop_rotation_ = 0;
        desktop_geometry_revision_ = 0;
    }

    bool is_running() const override {
        return duplication_ != nullptr && context_ != nullptr && device_ != nullptr;
    }

    CaptureBackendType backend_type() const override {
        return CaptureBackendType::kDesktopDuplication;
    }

private:
    std::shared_ptr<CapturedFrameNativeHandle> acquire_native_frame_handle(
        const D3D11_TEXTURE2D_DESC& desc,
        CaptureFrameStageTelemetry* stage_telemetry) {
        if (native_texture_width_ != desc.Width
            || native_texture_height_ != desc.Height
            || native_texture_format_ != desc.Format) {
            native_frame_pool_.clear();
            native_texture_width_ = desc.Width;
            native_texture_height_ = desc.Height;
            native_texture_format_ = desc.Format;
        }

        for (const auto& handle : native_frame_pool_) {
            if (handle.use_count() == 1) {
                if (stage_telemetry != nullptr) {
                    stage_telemetry->native_texture_pool_reused = true;
                }
                return handle;
            }
        }

        if (native_frame_pool_.size() >= kDdaNativeTexturePoolSize) {
            if (stage_telemetry != nullptr) {
                stage_telemetry->native_texture_pool_exhausted = true;
            }
            return nullptr;
        }

        ComPtr<ID3D11Texture2D> native_texture;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &native_texture)) || native_texture == nullptr) {
            return nullptr;
        }

        auto handle = make_d3d11_native_handle(
            device_owner_, native_texture.Get(), desc.Format, 0);
        native_frame_pool_.push_back(handle);
        if (stage_telemetry != nullptr) {
            stage_telemetry->native_texture_pool_created = true;
        }
        return handle;
    }

    std::shared_ptr<D3D11CaptureDevice> device_owner_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    CaptureCursorShape cursor_shape_;
    CaptureCursorPlacement cursor_placement_;
    CaptureCursorD3D11 cursor_gpu_;
    std::vector<std::uint8_t> pointer_shape_buffer_;
    ComPtr<ID3D11Texture2D> staging_texture_;
    std::vector<std::shared_ptr<CapturedFrameNativeHandle>> native_frame_pool_;
    std::uint32_t frame_acquire_timeout_ms_ = 250;
    std::uint32_t staging_texture_width_ = 0;
    std::uint32_t staging_texture_height_ = 0;
    DXGI_FORMAT staging_texture_format_ = DXGI_FORMAT_UNKNOWN;
    std::uint32_t native_texture_width_ = 0;
    std::uint32_t native_texture_height_ = 0;
    DXGI_FORMAT native_texture_format_ = DXGI_FORMAT_UNKNOWN;
    std::int32_t desktop_origin_x_ = 0;
    std::int32_t desktop_origin_y_ = 0;
    std::uint32_t desktop_width_ = 0;
    std::uint32_t desktop_height_ = 0;
    std::uint32_t desktop_rotation_ = 0;
    std::uint64_t desktop_geometry_revision_ = 0;
    std::string pointer_diag_display_id_;
    std::uint32_t pointer_diag_output_index_ = 0;
    CaptureFrameDelivery frame_delivery_ = CaptureFrameDelivery::kCpu;
    std::shared_ptr<const CaptureAdapterIdentity> adapter_identity_;
};

class WgcThreadApartment final {
public:
    WgcThreadApartment() {
        result_ = RoInitialize(RO_INIT_MULTITHREADED);
        owns_initialization_ = SUCCEEDED(result_);
    }

    ~WgcThreadApartment() {
        if (owns_initialization_) {
            winrt::clear_factory_cache();
            RoUninitialize();
        }
    }

    bool usable() const {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }

    HRESULT result() const { return result_; }

private:
    HRESULT result_ = E_FAIL;
    bool owns_initialization_ = false;
};

WgcThreadApartment& current_wgc_thread_apartment() {
    thread_local WgcThreadApartment apartment;
    return apartment;
}

class WgcCaptureBackend final : public ICaptureBackend {
    struct CallbackLease {
        std::mutex mutex;
        WgcCaptureBackend* owner = nullptr;
    };
    std::shared_ptr<CallbackLease> callback_lease_;
    const bool prefer_qsv_device_;
public:
    explicit WgcCaptureBackend(bool prefer_qsv_device) : prefer_qsv_device_(prefer_qsv_device) {}
    ~WgcCaptureBackend() override { stop(); }
    bool start(const CaptureSessionConfig& config, std::string* error_detail) override {
        stop();

        const auto& apartment = current_wgc_thread_apartment();
        if (!apartment.usable()) {
            record_failure(CaptureFailureStage::kStartBackend, apartment.result());
            if (error_detail != nullptr) {
                *error_detail = "RoInitialize failed for Windows Graphics Capture hr="
                    + format_hex_u32(static_cast<std::uint32_t>(apartment.result()));
            }
            return false;
        }

        winrt::hresult_error capture_session_factory_error{E_FAIL};
        const auto capture_session_factory = winrt::try_get_activation_factory<
            winrt::Windows::Graphics::Capture::GraphicsCaptureSession,
            winrt::Windows::Graphics::Capture::IGraphicsCaptureSessionStatics>(
            capture_session_factory_error);
        if (capture_session_factory == nullptr) {
            record_failure(CaptureFailureStage::kStartBackend, static_cast<std::uint32_t>(capture_session_factory_error.code()));
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture support query failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(capture_session_factory_error.code()));
            }
            return false;
        }
        bool capture_supported = false;
        using CaptureSessionStaticsAbi = winrt::impl::abi_t<
            winrt::Windows::Graphics::Capture::IGraphicsCaptureSessionStatics>;
        auto* capture_session_factory_abi = reinterpret_cast<CaptureSessionStaticsAbi*>(
            winrt::get_abi(capture_session_factory));
        const HRESULT capture_supported_hr = capture_session_factory_abi->IsSupported(&capture_supported);
        if (FAILED(capture_supported_hr) || !capture_supported) {
            record_failure(CaptureFailureStage::kStartBackend, FAILED(capture_supported_hr) ? capture_supported_hr : E_NOTIMPL);
            if (error_detail != nullptr) {
                *error_detail = FAILED(capture_supported_hr)
                    ? "Windows Graphics Capture support query failed hr="
                        + format_hex_u32(static_cast<std::uint32_t>(capture_supported_hr))
                    : "Windows Graphics Capture is not supported";
            }
            return false;
        }

        CaptureFailureStage start_stage = CaptureFailureStage::kEnumerateOutput;
        try {
            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> context;
            D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
            constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
                D3D_FEATURE_LEVEL_11_1,
                D3D_FEATURE_LEVEL_11_0,
                D3D_FEATURE_LEVEL_10_1,
                D3D_FEATURE_LEVEL_10_0,
            };
            ComPtr<IDXGIFactory1> factory;
            winrt::check_hresult(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
            ComPtr<IDXGIAdapter1> selected_adapter;
            winrt::check_hresult(factory->EnumAdapters1(
                config.adapter_index, &selected_adapter));
            ComPtr<IDXGIAdapter> adapter;
            winrt::check_hresult(selected_adapter.As(&adapter));
            // Keep adapter for EnumOutputs: the frame-pool device and the
            // monitor owner need not be the same on a hybrid laptop.
            ComPtr<IDXGIAdapter1> frame_adapter = selected_adapter;
            if (prefer_qsv_device_) {
                DXGI_ADAPTER_DESC1 desc{};
                winrt::check_hresult(selected_adapter->GetDesc1(&desc));
                if (desc.VendorId != kDxgiVendorIdIntel) {
                    for (UINT i = 0; ; ++i) {
                        ComPtr<IDXGIAdapter1> candidate;
                        winrt::check_hresult(factory->EnumAdapters1(i, &candidate));
                        winrt::check_hresult(candidate->GetDesc1(&desc));
                        if (desc.VendorId == kDxgiVendorIdIntel && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                            frame_adapter = std::move(candidate);
                            break;
                        }
                    }
                }
            }
            start_stage = CaptureFailureStage::kCreateDevice;
            winrt::check_hresult(D3D11CreateDevice(
                frame_adapter.Get(),
                D3D_DRIVER_TYPE_UNKNOWN,
                nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                kFeatureLevels,
                ARRAYSIZE(kFeatureLevels),
                D3D11_SDK_VERSION,
                &device,
                &feature_level,
                &context));
            device_owner_ = D3D11CaptureDevice::create(device.Get());
            if (!device_owner_) throw winrt::hresult_error(E_NOINTERFACE, L"D3D11 context protection unavailable");
            ComPtr<IDXGIDevice> dxgi_device;
            winrt::check_hresult(device.As(&dxgi_device));

            start_stage = CaptureFailureStage::kEnumerateOutput;
            ComPtr<IDXGIOutput> output;
            winrt::check_hresult(adapter->EnumOutputs(config.output_index, &output));

            DXGI_OUTPUT_DESC output_desc{};
            winrt::check_hresult(output->GetDesc(&output_desc));
            if (output_desc.Monitor == nullptr || !output_desc.AttachedToDesktop) {
                throw winrt::hresult_error(E_INVALIDARG, L"DXGI output is not attached to the desktop");
            }

            start_stage = CaptureFailureStage::kStartBackend;
            const auto item_factory = winrt::get_activation_factory<
                winrt::Windows::Graphics::Capture::GraphicsCaptureItem,
                IGraphicsCaptureItemInterop>();
            winrt::Windows::Graphics::Capture::GraphicsCaptureItem capture_item{nullptr};
            winrt::check_hresult(item_factory->CreateForMonitor(
                output_desc.Monitor,
                winrt::guid_of<winrt::Windows::Graphics::Capture::GraphicsCaptureItem>(),
                winrt::put_abi(capture_item)));

            winrt::com_ptr<IInspectable> inspectable_device;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(
                dxgi_device.Get(), inspectable_device.put()));
            auto direct3d_device = inspectable_device.as<
                winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();

            const auto item_size = capture_item.Size();
            if (item_size.Width <= 0 || item_size.Height <= 0) {
                throw winrt::hresult_error(E_INVALIDARG, L"capture item has invalid dimensions");
            }

            const auto frame_pool_factory = winrt::get_activation_factory<
                winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool,
                winrt::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2>();
            auto frame_pool = frame_pool_factory.CreateFreeThreaded(
                direct3d_device,
                winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                kWgcFramePoolSize,
                item_size);
            auto capture_session = frame_pool.CreateCaptureSession(capture_item);
            // WGC owns cursor composition. Do not overlay another pointer.
            if (auto cursor_session = capture_session.try_as<
                    winrt::Windows::Graphics::Capture::IGraphicsCaptureSession2>()) {
                start_stage = CaptureFailureStage::kCursor;
                cursor_session.IsCursorCaptureEnabled(true);
            }
            start_stage = CaptureFailureStage::kStartBackend;

            device_ = std::move(device);
            context_ = std::move(context);
            direct3d_device_ = std::move(direct3d_device);
            output_ = std::move(output);
            capture_item_ = std::move(capture_item);
            frame_pool_ = std::move(frame_pool);
            capture_session_ = std::move(capture_session);
            frame_acquire_timeout_ms_ = config.frame_acquire_timeout_ms;
            frame_delivery_ = config.frame_delivery;
            adapter_identity_ = capture_adapter_identity(device_.Get());
            stopping_ = false;
            recreating_frame_pool_ = false;
            callback_hresult_ = S_OK;
            frame_pool_width_ = static_cast<std::uint32_t>(item_size.Width);
            frame_pool_height_ = static_cast<std::uint32_t>(item_size.Height);

            desktop_origin_x_ = output_desc.DesktopCoordinates.left;
            desktop_origin_y_ = output_desc.DesktopCoordinates.top;
            desktop_width_ = static_cast<std::uint32_t>(item_size.Width);
            desktop_height_ = static_cast<std::uint32_t>(item_size.Height);
            switch (output_desc.Rotation) {
            case DXGI_MODE_ROTATION_ROTATE90: desktop_rotation_ = 90; break;
            case DXGI_MODE_ROTATION_ROTATE180: desktop_rotation_ = 180; break;
            case DXGI_MODE_ROTATION_ROTATE270: desktop_rotation_ = 270; break;
            default: desktop_rotation_ = 0; break;
            }
            desktop_geometry_revision_ = 1;
            pointer_diag_display_id_ = config.display_id;
            pointer_diag_output_index_ = config.output_index;
            log_capture_pointer_geometry(
                "capture_getdesc",
                "wgc",
                pointer_diag_display_id_,
                static_cast<int>(pointer_diag_output_index_),
                desktop_origin_x_,
                desktop_origin_y_,
                desktop_width_,
                desktop_height_,
                desktop_rotation_,
                desktop_geometry_revision_,
                &output_desc);

            callback_lease_ = std::make_shared<CallbackLease>();
            callback_lease_->owner = this;
            frame_arrived_token_ = frame_pool_.FrameArrived(
                [lease = callback_lease_](
                    const winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool& sender,
                    const winrt::Windows::Foundation::IInspectable&) noexcept {
                    std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->on_frame_arrived(sender);
                });
            capture_session_.StartCapture();
        } catch (const winrt::hresult_error& exception) {
            const HRESULT start_hr = exception.code();
            record_failure(start_stage, start_hr);
            const std::string message = wide_to_utf8(exception.message().c_str());
            stop();
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture start failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(start_hr))
                    + (message.empty() ? std::string{} : " detail=\"" + message + "\"");
            }
            return false;
        }

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    bool capture_frame(
        CapturedFrame* frame,
        CaptureFrameStageTelemetry* stage_telemetry,
        std::string* error_detail) override {
        if (stage_telemetry != nullptr) {
            *stage_telemetry = CaptureFrameStageTelemetry{};
        }
        if (frame == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "frame pointer must be non-null";
            }
            return false;
        }
        if (!is_running()) {
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture backend not running";
            }
            return false;
        }

        winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame captured_frame{nullptr};
        std::uint32_t content_width = 0;
        std::uint32_t content_height = 0;
        std::uint32_t recreate_attempts = 0;
        const auto acquire_start = std::chrono::steady_clock::now();
        auto acquire_deadline = acquire_start + std::chrono::milliseconds(frame_acquire_timeout_ms_);
        while (true) {
            std::uint32_t accumulated_frames = 0;
            {
                std::unique_lock lock(frame_mutex_);
                if (!frame_ready_.wait_until(
                        lock,
                        acquire_deadline,
                        [this]() {
                            return stopping_ || pending_frame_ != nullptr || FAILED(callback_hresult_);
                        })) {
                    if (stage_telemetry != nullptr) {
                        stage_telemetry->timeout = true;
                        stage_telemetry->wait_us = static_cast<std::uint64_t>(
                            std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now() - acquire_start)
                                .count());
                    }
                    if (error_detail != nullptr) {
                        *error_detail = "timeout waiting for desktop frame";
                    }
                    return false;
                }

                if (FAILED(callback_hresult_)) {
                    const HRESULT callback_hr = callback_hresult_;
                    record_failure(CaptureFailureStage::kAcquireFrame, callback_hr);
                    callback_hresult_ = S_OK;
                    if (error_detail != nullptr) {
                        *error_detail = "Windows Graphics Capture frame callback failed hr="
                            + format_hex_u32(static_cast<std::uint32_t>(callback_hr));
                    }
                    return false;
                }
                if (stopping_ || pending_frame_ == nullptr) {
                    if (error_detail != nullptr) {
                        *error_detail = "Windows Graphics Capture stopped while waiting for a frame";
                    }
                    return false;
                }

                captured_frame = std::move(pending_frame_);
                pending_frame_ = nullptr;
                accumulated_frames = pending_frame_count_;
                pending_frame_count_ = 0;
            }

            if (stage_telemetry != nullptr) {
                stage_telemetry->accumulated_frames += accumulated_frames;
            }

            winrt::Windows::Graphics::SizeInt32 content_size{};
            try {
                content_size = captured_frame.ContentSize();
            } catch (const winrt::hresult_error& exception) {
                record_failure(CaptureFailureStage::kAcquireFrame, static_cast<std::uint32_t>(exception.code()));
                captured_frame.Close();
                captured_frame = nullptr;
                if (error_detail != nullptr) {
                    *error_detail = "Windows Graphics Capture content-size query failed hr="
                        + format_hex_u32(static_cast<std::uint32_t>(exception.code()));
                }
                return false;
            }

            content_width = content_size.Width > 0
                ? static_cast<std::uint32_t>(content_size.Width)
                : 0;
            content_height = content_size.Height > 0
                ? static_cast<std::uint32_t>(content_size.Height)
                : 0;
            const auto geometry_update = evaluate_capture_geometry_update(
                frame_pool_width_,
                frame_pool_height_,
                content_width,
                content_height,
                desktop_geometry_revision_);
            if (!geometry_update.valid) {
                captured_frame.Close();
                captured_frame = nullptr;
                if (error_detail != nullptr) {
                    *error_detail = "Windows Graphics Capture reported invalid content dimensions";
                }
                return false;
            }
            if (!geometry_update.changed) {
                break;
            }

            captured_frame.Close();
            captured_frame = nullptr;
            if (recreate_attempts >= kMaxWgcFramePoolRecreatesPerCapture) {
                if (error_detail != nullptr) {
                    *error_detail = "Windows Graphics Capture dimensions did not stabilize";
                }
                return false;
            }

            const auto recreate_start = std::chrono::steady_clock::now();
            if (!recreate_frame_pool(
                    content_width,
                    content_height,
                    geometry_update.next_revision,
                    error_detail)) {
                return false;
            }
            const auto recreate_us = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - recreate_start)
                    .count());
            if (stage_telemetry != nullptr) {
                ++stage_telemetry->frame_pool_recreate_count;
                stage_telemetry->frame_pool_recreate_us += recreate_us;
            }
            ++recreate_attempts;
            acquire_deadline = std::chrono::steady_clock::now()
                + std::chrono::milliseconds(frame_acquire_timeout_ms_);
        }

        if (stage_telemetry != nullptr) {
            stage_telemetry->wait_us = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - acquire_start)
                    .count());
        }

        const auto copy_start = std::chrono::steady_clock::now();
        std::lock_guard context_lock(device_owner_->mutex);
        auto close_frame = [&]() noexcept {
            if (captured_frame != nullptr) {
                try {
                    captured_frame.Close();
                } catch (...) {
                }
                captured_frame = nullptr;
            }
        };
        auto store_copy_us = [&]() {
            if (stage_telemetry != nullptr) {
                stage_telemetry->copy_us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - copy_start)
                        .count());
            }
        };

        try {
            const auto surface = captured_frame.Surface();
            const auto surface_access = surface.as<
                ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            ComPtr<ID3D11Texture2D> frame_texture;
            winrt::check_hresult(surface_access->GetInterface(IID_PPV_ARGS(&frame_texture)));

            D3D11_TEXTURE2D_DESC desc{};
            frame_texture->GetDesc(&desc);
            if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
                throw winrt::hresult_error(E_INVALIDARG, L"captured frame is not BGRA");
            }

            if (content_width > desc.Width || content_height > desc.Height) {
                throw winrt::hresult_error(E_BOUNDS, L"capture content exceeds its backing texture");
            }

            frame->width = content_width;
            frame->height = content_height;
            frame->bgra = true;
            frame->adapter_identity = adapter_identity_;
            frame->row_pitch = content_width * 4;
            frame->desktop_origin_x = desktop_origin_x_;
            frame->desktop_origin_y = desktop_origin_y_;
            frame->desktop_width = desktop_width_ == 0 ? content_width : desktop_width_;
            frame->desktop_height = desktop_height_ == 0 ? content_height : desktop_height_;
            frame->desktop_rotation = desktop_rotation_;
            frame->desktop_geometry_revision = desktop_geometry_revision_;
            frame->native_handle_type = CapturedFrameNativeHandleType::kNone;
            frame->native_handle.reset();

            bool native_frame_ready = false;
            if (frame_delivery_ != CaptureFrameDelivery::kCpu) {
                D3D11_TEXTURE2D_DESC native_desc = desc;
                native_desc.BindFlags = 0;
                native_desc.CPUAccessFlags = 0;
                native_desc.Usage = D3D11_USAGE_DEFAULT;
                native_desc.MiscFlags = 0;
                auto native_handle = acquire_native_frame_handle(native_desc, stage_telemetry);
                if (native_handle != nullptr) {
                    context_->CopyResource(native_handle->d3d11_texture.Get(), frame_texture.Get());
                    if (stage_telemetry) stage_telemetry->native_frame_copied = true;
                    frame->native_handle_type = CapturedFrameNativeHandleType::kD3D11Texture2D;
                    frame->native_handle = std::move(native_handle);
                    native_frame_ready = true;
                }
            }

            if (frame_delivery_ == CaptureFrameDelivery::kGpu && native_frame_ready) {
                frame->row_pitch = 0;
                frame->data.clear();
                close_frame();
                store_copy_us();
                if (error_detail != nullptr) {
                    error_detail->clear();
                }
                return true;
            }

            if (!ensure_staging_texture(desc)) {
                throw winrt::hresult_error(static_cast<HRESULT>(failure().hresult),
                    L"failed to create WGC staging texture");
            }

            context_->CopyResource(staging_texture_.Get(), frame_texture.Get());
            if (stage_telemetry) stage_telemetry->gpu_readback = true;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT map_hr = context_->Map(staging_texture_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            if (FAILED(map_hr) || mapped.pData == nullptr) {
                reset_staging_texture();
                throw winrt::hresult_error(map_hr, L"failed to map WGC staging texture");
            }

            prepare_capture_cpu_buffer(*frame, stage_telemetry);
            if (stage_telemetry) stage_telemetry->cpu_frame_copied = true;
            const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
            for (std::uint32_t y = 0; y < frame->height; ++y) {
                std::memcpy(
                    frame->data.data() + static_cast<std::size_t>(y) * frame->row_pitch,
                    source + static_cast<std::size_t>(y) * mapped.RowPitch,
                    frame->row_pitch);
            }
            context_->Unmap(staging_texture_.Get(), 0);
        } catch (const winrt::hresult_error& exception) {
            record_failure(CaptureFailureStage::kReadback, static_cast<std::uint32_t>(exception.code()));
            close_frame();
            store_copy_us();
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture frame copy failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(exception.code()));
            }
            return false;
        }

        close_frame();
        store_copy_us();
        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    void configure_frame_delivery(CaptureFrameDelivery delivery) override {
        frame_delivery_ = delivery;
    }

    void stop() override {
        if (auto lease = std::move(callback_lease_)) {
            std::lock_guard lock(lease->mutex);
            lease->owner = nullptr;
        }
        {
            std::lock_guard lock(frame_mutex_);
            stopping_ = true;
        }
        frame_ready_.notify_all();

        try {
            if (capture_session_ != nullptr) {
                capture_session_.Close();
            }
        } catch (...) {
        }

        if (frame_pool_ != nullptr && frame_arrived_token_.value != 0) {
            try {
                frame_pool_.FrameArrived(frame_arrived_token_);
            } catch (...) {
            }
        }
        frame_arrived_token_ = {};

        winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame pending_frame_to_close{nullptr};
        {
            std::lock_guard lock(frame_mutex_);
            pending_frame_to_close = std::move(pending_frame_);
            pending_frame_count_ = 0;
            callback_hresult_ = S_OK;
            recreating_frame_pool_ = false;
        }
        if (pending_frame_to_close != nullptr) {
            try {
                pending_frame_to_close.Close();
            } catch (...) {
            }
            pending_frame_to_close = nullptr;
        }

        {
            std::lock_guard pool_lock(frame_pool_operation_mutex_);
            try {
                if (frame_pool_ != nullptr) {
                    frame_pool_.Close();
                }
            } catch (...) {
            }

            capture_session_ = nullptr;
            frame_pool_ = nullptr;
            capture_item_ = nullptr;
            direct3d_device_ = nullptr;
            output_.Reset();
            reset_staging_texture();
            native_frame_pool_.clear();
            context_.Reset();
            device_.Reset();
            device_owner_.reset();
        }
        frame_pool_width_ = 0;
        frame_pool_height_ = 0;
        native_texture_width_ = 0;
        native_texture_height_ = 0;
        native_texture_format_ = DXGI_FORMAT_UNKNOWN;
        desktop_origin_x_ = 0;
        desktop_origin_y_ = 0;
        desktop_width_ = 0;
        desktop_height_ = 0;
        desktop_rotation_ = 0;
        desktop_geometry_revision_ = 0;
    }

    bool is_running() const override {
        return device_ != nullptr
            && context_ != nullptr
            && frame_pool_ != nullptr
            && capture_session_ != nullptr;
    }
    CaptureBackendType backend_type() const override { return CaptureBackendType::kWindowsGraphicsCapture; }

private:
    bool recreate_frame_pool(
        std::uint32_t width,
        std::uint32_t height,
        std::uint64_t geometry_revision,
        std::string* error_detail) {
        if (width == 0 || height == 0
            || width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
            || height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture cannot recreate an invalid frame-pool size";
            }
            return false;
        }

        winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame pending_frame_to_close{nullptr};
        {
            std::lock_guard lock(frame_mutex_);
            if (stopping_) {
                if (error_detail != nullptr) {
                    *error_detail = "Windows Graphics Capture stopped before frame-pool recreation";
                }
                return false;
            }
            recreating_frame_pool_ = true;
            pending_frame_to_close = std::move(pending_frame_);
            pending_frame_count_ = 0;
            callback_hresult_ = S_OK;
        }
        if (pending_frame_to_close != nullptr) {
            try {
                pending_frame_to_close.Close();
            } catch (...) {
            }
            pending_frame_to_close = nullptr;
        }

        try {
            std::lock_guard pool_lock(frame_pool_operation_mutex_);
            if (frame_pool_ == nullptr || direct3d_device_ == nullptr) {
                throw winrt::hresult_error(RO_E_CLOSED, L"WGC frame pool is closed");
            }

            frame_pool_.Recreate(
                direct3d_device_,
                winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                kWgcFramePoolSize,
                winrt::Windows::Graphics::SizeInt32{
                    static_cast<std::int32_t>(width),
                    static_cast<std::int32_t>(height)});
            reset_staging_texture();
            native_frame_pool_.clear();
            native_texture_width_ = 0;
            native_texture_height_ = 0;
            native_texture_format_ = DXGI_FORMAT_UNKNOWN;

            DXGI_OUTPUT_DESC output_desc{};
            const bool getdesc_ok = output_ != nullptr && SUCCEEDED(output_->GetDesc(&output_desc));
            if (getdesc_ok) {
                desktop_origin_x_ = output_desc.DesktopCoordinates.left;
                desktop_origin_y_ = output_desc.DesktopCoordinates.top;
                switch (output_desc.Rotation) {
                case DXGI_MODE_ROTATION_ROTATE90: desktop_rotation_ = 90; break;
                case DXGI_MODE_ROTATION_ROTATE180: desktop_rotation_ = 180; break;
                case DXGI_MODE_ROTATION_ROTATE270: desktop_rotation_ = 270; break;
                default: desktop_rotation_ = 0; break;
                }
            }
            desktop_width_ = width;
            desktop_height_ = height;
            desktop_geometry_revision_ = geometry_revision;
            log_capture_pointer_geometry(
                "capture_rebuild",
                "wgc",
                pointer_diag_display_id_,
                static_cast<int>(pointer_diag_output_index_),
                desktop_origin_x_,
                desktop_origin_y_,
                desktop_width_,
                desktop_height_,
                desktop_rotation_,
                desktop_geometry_revision_,
                getdesc_ok ? &output_desc : nullptr);
            frame_pool_width_ = width;
            frame_pool_height_ = height;

            {
                std::lock_guard lock(frame_mutex_);
                recreating_frame_pool_ = false;
            }
        } catch (const winrt::hresult_error& exception) {
            {
                std::lock_guard lock(frame_mutex_);
                recreating_frame_pool_ = false;
            }
            frame_ready_.notify_all();
            if (error_detail != nullptr) {
                *error_detail = "Windows Graphics Capture frame-pool recreation failed hr="
                    + format_hex_u32(static_cast<std::uint32_t>(exception.code()));
            }
            return false;
        }

        frame_ready_.notify_all();
        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    void on_frame_arrived(
        const winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool& sender) noexcept {
        try {
            std::lock_guard pool_lock(frame_pool_operation_mutex_);
            auto newest_frame = sender.TryGetNextFrame();
            if (newest_frame == nullptr) {
                return;
            }

            std::uint32_t accumulated_frames = 1;
            while (accumulated_frames < static_cast<std::uint32_t>(kWgcFramePoolSize)) {
                auto next_frame = sender.TryGetNextFrame();
                if (next_frame == nullptr) {
                    break;
                }
                newest_frame.Close();
                newest_frame = std::move(next_frame);
                ++accumulated_frames;
            }

            {
                std::lock_guard lock(frame_mutex_);
                if (stopping_ || recreating_frame_pool_) {
                    newest_frame.Close();
                    return;
                }
                if (pending_frame_ != nullptr) {
                    pending_frame_.Close();
                }
                pending_frame_ = std::move(newest_frame);
                pending_frame_count_ += accumulated_frames;
            }
            frame_ready_.notify_one();
        } catch (const winrt::hresult_error& exception) {
            {
                std::lock_guard lock(frame_mutex_);
                if (!stopping_ && !recreating_frame_pool_) {
                    callback_hresult_ = exception.code();
                }
            }
            frame_ready_.notify_all();
        } catch (...) {
            {
                std::lock_guard lock(frame_mutex_);
                if (!stopping_ && !recreating_frame_pool_) {
                    callback_hresult_ = E_FAIL;
                }
            }
            frame_ready_.notify_all();
        }
    }

    std::shared_ptr<CapturedFrameNativeHandle> acquire_native_frame_handle(
        const D3D11_TEXTURE2D_DESC& desc,
        CaptureFrameStageTelemetry* stage_telemetry) {
        if (native_texture_width_ != desc.Width
            || native_texture_height_ != desc.Height
            || native_texture_format_ != desc.Format) {
            native_frame_pool_.clear();
            native_texture_width_ = desc.Width;
            native_texture_height_ = desc.Height;
            native_texture_format_ = desc.Format;
        }

        for (const auto& handle : native_frame_pool_) {
            if (handle.use_count() == 1) {
                if (stage_telemetry != nullptr) {
                    stage_telemetry->native_texture_pool_reused = true;
                }
                return handle;
            }
        }
        if (native_frame_pool_.size() >= kWgcNativeTexturePoolSize) {
            if (stage_telemetry != nullptr) {
                stage_telemetry->native_texture_pool_exhausted = true;
            }
            return nullptr;
        }

        ComPtr<ID3D11Texture2D> native_texture;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &native_texture)) || native_texture == nullptr) {
            return nullptr;
        }
        auto handle = make_d3d11_native_handle(
            device_owner_, native_texture.Get(), desc.Format, 0);
        native_frame_pool_.push_back(handle);
        if (stage_telemetry != nullptr) {
            stage_telemetry->native_texture_pool_created = true;
        }
        return handle;
    }

    bool ensure_staging_texture(const D3D11_TEXTURE2D_DESC& desc) {
        if (staging_texture_ != nullptr
            && staging_texture_width_ == desc.Width
            && staging_texture_height_ == desc.Height
            && staging_texture_format_ == desc.Format) {
            return true;
        }

        reset_staging_texture();
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.MiscFlags = 0;
        const HRESULT staging_hr = device_->CreateTexture2D(&staging_desc, nullptr, &staging_texture_);
        if (FAILED(staging_hr) || staging_texture_ == nullptr) {
            record_failure(CaptureFailureStage::kReadback, FAILED(staging_hr) ? staging_hr : E_UNEXPECTED);
            return false;
        }
        staging_texture_width_ = desc.Width;
        staging_texture_height_ = desc.Height;
        staging_texture_format_ = desc.Format;
        return true;
    }

    void reset_staging_texture() {
        staging_texture_.Reset();
        staging_texture_width_ = 0;
        staging_texture_height_ = 0;
        staging_texture_format_ = DXGI_FORMAT_UNKNOWN;
    }

    std::shared_ptr<D3D11CaptureDevice> device_owner_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutput> output_;
    ComPtr<ID3D11Texture2D> staging_texture_;
    std::vector<std::shared_ptr<CapturedFrameNativeHandle>> native_frame_pool_;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice direct3d_device_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem capture_item_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool frame_pool_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession capture_session_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame pending_frame_{nullptr};
    winrt::event_token frame_arrived_token_{};
    mutable std::mutex frame_mutex_;
    std::mutex frame_pool_operation_mutex_;
    std::condition_variable frame_ready_;
    std::uint32_t pending_frame_count_ = 0;
    std::uint32_t frame_acquire_timeout_ms_ = 250;
    std::uint32_t frame_pool_width_ = 0;
    std::uint32_t frame_pool_height_ = 0;
    std::uint32_t staging_texture_width_ = 0;
    std::uint32_t staging_texture_height_ = 0;
    DXGI_FORMAT staging_texture_format_ = DXGI_FORMAT_UNKNOWN;
    std::uint32_t native_texture_width_ = 0;
    std::uint32_t native_texture_height_ = 0;
    DXGI_FORMAT native_texture_format_ = DXGI_FORMAT_UNKNOWN;
    std::int32_t desktop_origin_x_ = 0;
    std::int32_t desktop_origin_y_ = 0;
    std::uint32_t desktop_width_ = 0;
    std::uint32_t desktop_height_ = 0;
    std::uint32_t desktop_rotation_ = 0;
    std::uint64_t desktop_geometry_revision_ = 0;
    HRESULT callback_hresult_ = S_OK;
    bool stopping_ = true;
    bool recreating_frame_pool_ = false;
    std::string pointer_diag_display_id_;
    std::uint32_t pointer_diag_output_index_ = 0;
    CaptureFrameDelivery frame_delivery_ = CaptureFrameDelivery::kCpu;
    std::shared_ptr<const CaptureAdapterIdentity> adapter_identity_;
};

class GdiCaptureBackend final : public ICaptureBackend {
public:
    bool start(const CaptureSessionConfig& config, std::string* error_detail) override {
        stop();

        std::string display_error;
        const auto displays = enumerate_capture_displays(&display_error);
        const auto selected = std::find_if(
            displays.begin(),
            displays.end(),
            [&](const CaptureDisplayDescriptor& display) {
                return !config.display_id.empty()
                    ? display.id == config.display_id
                    : (display.adapter_index == config.adapter_index
                        && display.output_index == config.output_index);
            });
        if (selected == displays.end()) {
            if (error_detail != nullptr) {
                *error_detail = "selected display is unavailable for GDI capture: " + display_error;
            }
            return false;
        }
        origin_x_ = selected->desktop_origin_x;
        origin_y_ = selected->desktop_origin_y;
        width_ = static_cast<int>(selected->pixel_width);
        height_ = static_cast<int>(selected->pixel_height);
        if (width_ <= 0 || height_ <= 0) {
            if (error_detail != nullptr) {
                *error_detail = "GDI virtual screen dimensions are invalid";
            }
            return false;
        }

        screen_dc_ = GetDC(nullptr);
        if (screen_dc_ == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "GetDC(nullptr) failed for GDI capture";
            }
            return false;
        }

        memory_dc_ = CreateCompatibleDC(screen_dc_);
        if (memory_dc_ == nullptr) {
            stop();
            if (error_detail != nullptr) {
                *error_detail = "CreateCompatibleDC failed for GDI capture";
            }
            return false;
        }

        bitmap_ = CreateCompatibleBitmap(screen_dc_, width_, height_);
        if (bitmap_ == nullptr) {
            stop();
            if (error_detail != nullptr) {
                *error_detail = "CreateCompatibleBitmap failed for GDI capture";
            }
            return false;
        }

        old_bitmap_ = SelectObject(memory_dc_, bitmap_);
        if (old_bitmap_ == nullptr) {
            stop();
            if (error_detail != nullptr) {
                *error_detail = "SelectObject failed for GDI capture";
            }
            return false;
        }

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    bool capture_frame(
        CapturedFrame* frame,
        CaptureFrameStageTelemetry* stage_telemetry,
        std::string* error_detail) override {
        if (stage_telemetry != nullptr) {
            *stage_telemetry = CaptureFrameStageTelemetry{};
        }
        if (frame == nullptr) {
            if (error_detail != nullptr) {
                *error_detail = "frame pointer must be non-null";
            }
            return false;
        }

        if (!is_running()) {
            if (error_detail != nullptr) {
                *error_detail = "GDI capture backend is not running";
            }
            return false;
        }

        const auto copy_start = std::chrono::steady_clock::now();
        auto store_copy_us = [&]() {
            if (stage_telemetry != nullptr) {
                stage_telemetry->copy_us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - copy_start)
                        .count());
            }
        };

        DWORD captureblt_error = ERROR_SUCCESS;
        DWORD srccopy_error = ERROR_SUCCESS;
        bool copied = bit_blt_from_screen(
            origin_x_,
            origin_y_,
            width_,
            height_,
            SRCCOPY | CAPTUREBLT,
            &captureblt_error);
        if (!copied) {
            copied = bit_blt_from_screen(origin_x_, origin_y_, width_, height_, SRCCOPY, &srccopy_error);
        }

        if (!copied) {
            record_failure(CaptureFailureStage::kAcquireFrame,
                static_cast<std::uint32_t>(HRESULT_FROM_WIN32(srccopy_error ? srccopy_error : ERROR_GEN_FAILURE)));
            if (error_detail != nullptr) {
                *error_detail = "BitBlt failed for GDI capture (captureblt_error="
                    + std::to_string(captureblt_error)
                    + ", srccopy_error=" + std::to_string(srccopy_error)
                    + ", source_origin=" + std::to_string(origin_x_) + "," + std::to_string(origin_y_)
                    + ", source_size=" + std::to_string(width_) + "x" + std::to_string(height_) + ")";
            }
                    store_copy_us();
            return false;
        }

        BITMAPINFO bitmap_info{};
        CURSORINFO cursor_info{sizeof(CURSORINFO)};
        if (!GetCursorInfo(&cursor_info)) {
            record_failure(CaptureFailureStage::kCursor, static_cast<std::uint32_t>(HRESULT_FROM_WIN32(GetLastError())));
            assign_error("GetCursorInfo failed for GDI capture", error_detail);
            store_copy_us(); return false;
        }
        if (cursor_info.flags & CURSOR_SHOWING) {
            if (cursor_info.hCursor != last_cursor_) {
                ICONINFO icon{};
                if (GetIconInfo(cursor_info.hCursor, &icon)) {
                    cursor_hotspot_x_ = static_cast<int>(icon.xHotspot);
                    cursor_hotspot_y_ = static_cast<int>(icon.yHotspot);
                    last_cursor_ = cursor_info.hCursor;
                    if (icon.hbmColor) { DeleteObject(icon.hbmColor); }
                    if (icon.hbmMask) { DeleteObject(icon.hbmMask); }
                } else {
                    record_failure(CaptureFailureStage::kCursor, static_cast<std::uint32_t>(HRESULT_FROM_WIN32(GetLastError())));
                    assign_error("GetIconInfo failed for GDI capture", error_detail);
                    store_copy_us(); return false;
                }
            }
            if (last_cursor_ == cursor_info.hCursor) {
                if (!DrawIconEx(memory_dc_, cursor_info.ptScreenPos.x - origin_x_ - cursor_hotspot_x_,
                    cursor_info.ptScreenPos.y - origin_y_ - cursor_hotspot_y_,
                    cursor_info.hCursor, 0, 0, 0, nullptr, DI_NORMAL)) {
                    record_failure(CaptureFailureStage::kCursor, static_cast<std::uint32_t>(HRESULT_FROM_WIN32(GetLastError())));
                    assign_error("DrawIconEx failed for GDI capture", error_detail);
                    store_copy_us(); return false;
                }
            }
        }
        bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap_info.bmiHeader.biWidth = width_;
        bitmap_info.bmiHeader.biHeight = -height_;
        bitmap_info.bmiHeader.biPlanes = 1;
        bitmap_info.bmiHeader.biBitCount = 32;
        bitmap_info.bmiHeader.biCompression = BI_RGB;

        frame->width = static_cast<std::uint32_t>(width_);
        frame->height = static_cast<std::uint32_t>(height_);
        frame->row_pitch = frame->width * 4;
        frame->bgra = true;
        frame->adapter_identity.reset();
        frame->native_handle.reset();
        frame->native_handle_type = CapturedFrameNativeHandleType::kNone;
        frame->desktop_origin_x = origin_x_;
        frame->desktop_origin_y = origin_y_;
        frame->desktop_width = frame->width;
        frame->desktop_height = frame->height;
        frame->desktop_rotation = 0;
        frame->desktop_geometry_revision = 1;
        prepare_capture_cpu_buffer(*frame, stage_telemetry);
        if (stage_telemetry) stage_telemetry->cpu_frame_copied = true;

        const int scan_lines = GetDIBits(
            memory_dc_,
            bitmap_,
            0,
            frame->height,
            frame->data.data(),
            &bitmap_info,
            DIB_RGB_COLORS);
        if (scan_lines == 0 || static_cast<std::uint32_t>(scan_lines) != frame->height) {
            if (error_detail != nullptr) {
                *error_detail = "GetDIBits failed for GDI capture";
            }
            store_copy_us();
            return false;
        }

        store_copy_us();

        if (error_detail != nullptr) {
            error_detail->clear();
        }
        return true;
    }

    void stop() override {
        if (memory_dc_ != nullptr && old_bitmap_ != nullptr) {
            SelectObject(memory_dc_, old_bitmap_);
        }
        old_bitmap_ = nullptr;

        if (bitmap_ != nullptr) {
            DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }
        if (memory_dc_ != nullptr) {
            DeleteDC(memory_dc_);
            memory_dc_ = nullptr;
        }
        if (screen_dc_ != nullptr) {
            ReleaseDC(nullptr, screen_dc_);
            screen_dc_ = nullptr;
        }
        origin_x_ = 0;
        origin_y_ = 0;
        width_ = 0;
        height_ = 0;
    }

    bool is_running() const override {
        return screen_dc_ != nullptr && memory_dc_ != nullptr && bitmap_ != nullptr;
    }

    CaptureBackendType backend_type() const override { return CaptureBackendType::kGdiBitBlt; }

private:
    bool bit_blt_from_screen(
        int source_x,
        int source_y,
        int width,
        int height,
        DWORD raster_op,
        DWORD* last_error) {
        SetLastError(ERROR_SUCCESS);
        const BOOL copied = BitBlt(memory_dc_, 0, 0, width, height, screen_dc_, source_x, source_y, raster_op);
        if (last_error != nullptr) {
            *last_error = copied == 0 ? GetLastError() : ERROR_SUCCESS;
        }
        return copied != 0;
    }

    HDC screen_dc_ = nullptr;
    HCURSOR last_cursor_ = nullptr;
    int cursor_hotspot_x_ = 0;
    int cursor_hotspot_y_ = 0;
    HDC memory_dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    int origin_x_ = 0;
    int origin_y_ = 0;
    int width_ = 0;
    int height_ = 0;
};

std::uint64_t hash_frame_sample(const CapturedFrame& frame) {
    constexpr std::uint64_t kFnvOffset = 1469598103934665603ULL;
    constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

    std::uint64_t hash = kFnvOffset;
    if (frame.data.empty()) {
        return hash;
    }

    const std::size_t sample_count = std::min<std::size_t>(frame.data.size(), 1024);
    const std::size_t stride = std::max<std::size_t>(frame.data.size() / sample_count, 1);
    std::size_t sampled = 0;
    for (std::size_t index = 0; index < frame.data.size() && sampled < sample_count; index += stride, ++sampled) {
        hash ^= static_cast<std::uint64_t>(frame.data[index]);
        hash *= kFnvPrime;
    }
    return hash;
}

bool is_black_frame(const CapturedFrame& frame) {
    if (frame.data.empty()) {
        return true;
    }

    const std::size_t sample_count = std::min<std::size_t>(frame.data.size(), 4096);
    const std::size_t stride = std::max<std::size_t>(frame.data.size() / sample_count, 1);
    std::size_t sampled = 0;
    for (std::size_t index = 0; index < frame.data.size() && sampled < sample_count; index += stride, ++sampled) {
        if (frame.data[index] != 0) {
            return false;
        }
    }
    return true;
}

bool write_bgra_bmp(
    const std::string& output_file_path,
    const std::uint8_t* data,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t row_pitch,
    std::string* error) {
    if (data == nullptr || width == 0 || height == 0) {
        if (error != nullptr) {
            *error = "invalid frame buffer";
        }
        return false;
    }

    BITMAPFILEHEADER file_header{};
    BITMAPINFOHEADER info_header{};

    info_header.biSize = sizeof(BITMAPINFOHEADER);
    info_header.biWidth = static_cast<LONG>(width);
    info_header.biHeight = -static_cast<LONG>(height);
    info_header.biPlanes = 1;
    info_header.biBitCount = 32;
    info_header.biCompression = BI_RGB;
    info_header.biSizeImage = width * height * 4;

    file_header.bfType = 0x4D42;
    file_header.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    file_header.bfSize = file_header.bfOffBits + info_header.biSizeImage;

    std::ofstream out(output_file_path, std::ios::binary);
    if (!out.is_open()) {
        if (error != nullptr) {
            *error = "failed to open output file";
        }
        return false;
    }

    out.write(reinterpret_cast<const char*>(&file_header), sizeof(file_header));
    out.write(reinterpret_cast<const char*>(&info_header), sizeof(info_header));

    for (std::uint32_t y = 0; y < height; ++y) {
        const auto* row = data + static_cast<std::size_t>(y) * row_pitch;
        out.write(reinterpret_cast<const char*>(row), static_cast<std::streamsize>(width * 4));
    }

    if (!out.good()) {
        if (error != nullptr) {
            *error = "failed while writing output file";
        }
        return false;
    }

    return true;
}

}  // namespace

class WindowsCaptureSession::Impl {
public:
    CaptureSessionTestHooks test_hooks;
    CaptureDesktopContext probe_desktop() const {
        return test_hooks.desktop ? test_hooks.desktop() : probe_capture_desktop();
    }
    std::chrono::steady_clock::time_point clock_now() const {
        return test_hooks.clock ? test_hooks.clock() : std::chrono::steady_clock::now();
    }
    bool start(const CaptureSessionConfig& config, std::string* error_detail) {
        stop();
        config_ = config;
        qsv_selected_ = qsv_requested_.load();
        frame_delivery_.store(config.frame_delivery);
        telemetry_.generation = ++generation_counter_;
        failure_evidence_.configure(config.local_evidence_directory);
        desktop_context_ = probe_desktop();
        last_desktop_probe_ = clock_now();
        return start_chain(config_.preferred_backend, error_detail);
    }

    void retry_capture() { retry_requested_.store(true); }

    bool capture_frame(CapturedFrame* frame, std::string* error_detail, bool require_cpu_pixels) {
        if (frame == nullptr) {
            assign_error("frame pointer must be non-null", error_detail);
            return false;
        }
        const auto now = clock_now();
        const bool retry = retry_requested_.exchange(false);
        if (retry || now - last_desktop_probe_ >= std::chrono::milliseconds(500)) {
            const auto context = probe_desktop();
            const bool changed = context != desktop_context_;
            desktop_context_ = context;
            last_desktop_probe_ = now;
            if (context.access != CaptureDesktopAccess::kOrdinary) {
                pause({CaptureFailureStage::kDesktopAccess, CaptureFailureKind::kAccessDenied,
                    static_cast<std::uint32_t>(E_ACCESSDENIED)});
            } else if (telemetry_.availability == CaptureAvailability::kPaused && (changed || retry)) {
                telemetry_.generation = ++generation_counter_;
                recovery_.reset();
                std::string restart_error;
                (void)start_chain(config_.preferred_backend, &restart_error);
            }
        }
        if (telemetry_.availability == CaptureAvailability::kPaused) {
            assign_error("capture paused; waiting for desktop/display change or retry", error_detail);
            return false;
        }
        if (!backend_) {
            assign_error("capture session not started", error_detail);
            return false;
        }

        std::string backend_error;
        CaptureFrameStageTelemetry stage;
        ++telemetry_.total_capture_attempt_count;
        backend_->clear_failure();
        auto delivery = frame_delivery_.load();
        if (require_cpu_pixels && delivery == CaptureFrameDelivery::kGpu) {
            delivery = CaptureFrameDelivery::kCpuAndGpu;
        }
        backend_->configure_frame_delivery(delivery);
        if (!backend_->capture_frame(frame, &stage, &backend_error)) {
            update_stage_telemetry(stage);
            if (stage.timeout) {
                ++telemetry_.total_timeout_count;
                ++telemetry_.consecutive_timeouts;
                // A timeout does not prove a failed backend recovered.
                assign_error("timeout waiting for desktop frame", error_detail);
                return false;
            }
            telemetry_.consecutive_timeouts = 0;
            ++telemetry_.consecutive_failures;
            CaptureFailure failure = backend_->failure();
            if (failure.kind == CaptureFailureKind::kNone) {
                failure = make_capture_failure(CaptureFailureStage::kAcquireFrame, static_cast<std::uint32_t>(E_FAIL));
            }
            desktop_context_ = probe_desktop();
            last_desktop_probe_ = now;
            telemetry_.last_failure = failure;
            telemetry_.failure_desktop_context = desktop_context_;
            failure_evidence_.record(failure, desktop_context_, active_backend_, config_);
            if (telemetry_.availability == CaptureAvailability::kRunning) {
                telemetry_.generation = ++generation_counter_;
            }
            telemetry_.availability = CaptureAvailability::kRecovering;
            const auto action = recovery_.failure(failure, desktop_context_.access,
                active_backend_ == CaptureBackendType::kDesktopDuplication,
                telemetry_.consecutive_failures, config_.max_consecutive_failures_before_fallback);
            if (action == CaptureRecoveryAction::kPause) {
                pause(failure);
            } else if (action != CaptureRecoveryAction::kWait) {
                const auto failed_backend = active_backend_;
                release_backend();
                telemetry_.generation = ++generation_counter_;
                bool rebuilt = false;
                if (action == CaptureRecoveryAction::kRebuildDda) {
                    ++telemetry_.dda_rebuild_count;
                    rebuilt = try_start(CaptureBackendType::kDesktopDuplication);
                }
                if (!rebuilt) {
                    if (config_.fallback_enabled && failed_backend != CaptureBackendType::kGdiBitBlt) {
                        ++telemetry_.fallback_attempt_count;
                        std::string fallback_error;
                        const auto next = active_qsv_wgc_ ? CaptureBackendType::kDesktopDuplication
                            : failed_backend == CaptureBackendType::kDesktopDuplication
                            ? CaptureBackendType::kWindowsGraphicsCapture : CaptureBackendType::kGdiBitBlt;
                        (void)start_chain(next, &fallback_error, false);
                    } else {
                        pause(telemetry_.last_failure);
                    }
                }
                set_last_fallback_reason(backend_error);
            }
            assign_error(backend_error, error_detail);
            return false;
        }

        update_stage_telemetry(stage);
        telemetry_.consecutive_timeouts = 0;
        telemetry_.consecutive_failures = 0;
        telemetry_.availability = CaptureAvailability::kRunning;
        frame->capture_generation = telemetry_.generation;
        recovery_.frame_captured();
        update_success_telemetry(*frame);
        assign_error({}, error_detail);
        return true;
    }
    bool encoder_input_restart_pending() const { return qsv_requested_.load() != qsv_selected_; }
    void configure_encoder_input(EncoderCodec codec, EncoderBackendType backend) {
        qsv_requested_.store(codec == EncoderCodec::kHevc && backend == EncoderBackendType::kQuickSync);
    }
    void configure_frame_delivery(CaptureFrameDelivery delivery) {
        frame_delivery_.store(delivery);
    }

    void stop() {
        if (backend_ != nullptr) {
            backend_->stop();
            backend_.reset();
        }
        recovery_.reset();
        retry_requested_.store(false);
        desktop_context_ = {};
        last_desktop_probe_ = {};
        config_ = CaptureSessionConfig{};
        active_backend_ = CaptureBackendType::kUnknown;
        telemetry_ = CaptureBackendTelemetry{};
        black_frame_count_ = 0;
        last_frame_hash_ = 0;
        has_last_frame_hash_ = false;
        last_frame_timestamp_valid_ = false;
    }

    bool is_running() const {
        return backend_ != nullptr && backend_->is_running();
    }

    CaptureBackendType active_backend() const {
        return active_backend_;
    }

    CaptureBackendTelemetry telemetry() const {
        return telemetry_;
    }

private:
    void update_stage_telemetry(const CaptureFrameStageTelemetry& stage_telemetry) {
        telemetry_.cpu_buffer_allocation_count += stage_telemetry.cpu_buffer_allocated;
        telemetry_.cpu_frame_copy_count += stage_telemetry.cpu_frame_copied;
        telemetry_.gpu_readback_count += stage_telemetry.gpu_readback;
        telemetry_.native_frame_copy_count += stage_telemetry.native_frame_copied;
        telemetry_.total_capture_wait_us += stage_telemetry.wait_us;
        telemetry_.dda_acquire_poll_count += stage_telemetry.dda_acquire_polls;
        telemetry_.dda_external_wait_count += stage_telemetry.dda_external_waits;
        telemetry_.total_capture_copy_us += stage_telemetry.copy_us;
        telemetry_.last_capture_wait_ms = static_cast<double>(stage_telemetry.wait_us) / 1000.0;
        telemetry_.last_capture_copy_ms = static_cast<double>(stage_telemetry.copy_us) / 1000.0;
        telemetry_.total_accumulated_frames += stage_telemetry.accumulated_frames;
        telemetry_.last_accumulated_frames = stage_telemetry.accumulated_frames;
        if (stage_telemetry.native_texture_pool_created) {
            ++telemetry_.native_texture_pool_create_count;
        }
        if (stage_telemetry.native_texture_pool_reused) {
            ++telemetry_.native_texture_pool_reuse_count;
        }
        if (stage_telemetry.native_texture_pool_exhausted) {
            ++telemetry_.native_texture_pool_exhaustion_count;
        }
        telemetry_.frame_pool_recreate_count += stage_telemetry.frame_pool_recreate_count;
        telemetry_.total_frame_pool_recreate_us += stage_telemetry.frame_pool_recreate_us;
        if (stage_telemetry.frame_pool_recreate_count > 0) {
            telemetry_.last_frame_pool_recreate_ms =
                static_cast<double>(stage_telemetry.frame_pool_recreate_us) / 1000.0;
        }
    }

    void release_backend() {
        if (backend_) { backend_->stop(); backend_.reset(); }
        has_last_frame_hash_ = false;
        last_frame_timestamp_valid_ = false;
    }

    void pause(CaptureFailure failure) {
        release_backend();
        if (telemetry_.availability == CaptureAvailability::kRunning) {
            telemetry_.generation = ++generation_counter_;
        }
        telemetry_.availability = CaptureAvailability::kPaused;
        telemetry_.last_failure = failure;
        telemetry_.failure_desktop_context = desktop_context_;
        failure_evidence_.record(failure, desktop_context_, active_backend_, config_);
    }

    bool try_start(CaptureBackendType type, bool prefer_qsv_device = false) {
        // Recheck immediately before every candidate, including fallback.
        desktop_context_ = probe_desktop();
        if (desktop_context_.access != CaptureDesktopAccess::kOrdinary) {
            pause({CaptureFailureStage::kDesktopAccess, CaptureFailureKind::kAccessDenied,
                static_cast<std::uint32_t>(E_ACCESSDENIED)});
            return false;
        }
        std::unique_ptr<ICaptureBackend> candidate;
        if (test_hooks.backend) { candidate = test_hooks.backend(type); }
        else switch (type) {
        case CaptureBackendType::kDesktopDuplication: candidate = std::make_unique<DdaCaptureBackend>(); break;
        case CaptureBackendType::kWindowsGraphicsCapture: candidate = std::make_unique<WgcCaptureBackend>(prefer_qsv_device); break;
        case CaptureBackendType::kGdiBitBlt: candidate = std::make_unique<GdiCaptureBackend>(); break;
        default: return false;
        }
        std::string error;
        if (!candidate->start(config_, &error)) {
            telemetry_.last_failure = candidate->failure();
            if (telemetry_.last_failure.kind == CaptureFailureKind::kNone) {
                telemetry_.last_failure = make_capture_failure(CaptureFailureStage::kStartBackend, static_cast<std::uint32_t>(E_FAIL));
            }
            telemetry_.failure_desktop_context = desktop_context_;
            failure_evidence_.record(telemetry_.last_failure, desktop_context_, type, config_);
            set_last_fallback_reason(error);
            return false;
        }
        if (active_backend_ != CaptureBackendType::kUnknown && active_backend_ != type) {
            ++telemetry_.backend_switch_count;
        }
        active_qsv_wgc_ = prefer_qsv_device;
        backend_ = std::move(candidate);
        active_backend_ = type;
        telemetry_.active_backend = type;
        telemetry_.availability = CaptureAvailability::kRecovering;
        telemetry_.consecutive_failures = 0;
        return true;
    }

    bool start_chain(CaptureBackendType first, std::string* error_detail, bool try_encoder_preference = true) {
        telemetry_.availability = CaptureAvailability::kRecovering;
        if (try_encoder_preference && qsv_selected_ && first == config_.preferred_backend) {
            if (try_start(CaptureBackendType::kWindowsGraphicsCapture, true)) {
                assign_error({}, error_detail);
                return true;
            }
            if (telemetry_.availability == CaptureAvailability::kPaused || !config_.fallback_enabled) {
                if (telemetry_.availability != CaptureAvailability::kPaused) pause(telemetry_.last_failure);
                assign_error(telemetry_.last_fallback_reason, error_detail);
                return false;
            }
            ++telemetry_.fallback_attempt_count;
        }
        if (first == CaptureBackendType::kUnknown) { first = CaptureBackendType::kDesktopDuplication; }
        const CaptureBackendType order[] = {CaptureBackendType::kDesktopDuplication,
            CaptureBackendType::kWindowsGraphicsCapture, CaptureBackendType::kGdiBitBlt};
        bool eligible = false;
        for (const auto type : order) {
            eligible = eligible || type == first;
            if (!eligible) { continue; }
            if (try_start(type)) { assign_error({}, error_detail); return true; }
            if (!config_.fallback_enabled || telemetry_.availability == CaptureAvailability::kPaused) { break; }
            ++telemetry_.fallback_attempt_count;
        }
        pause(telemetry_.last_failure);
        assign_error(telemetry_.last_fallback_reason.empty()
            ? "capture unavailable on current desktop" : telemetry_.last_fallback_reason, error_detail);
        return false;
    }
    void set_last_fallback_reason(std::string reason) {
        constexpr std::size_t kMaxFallbackReasonLength = 512;
        for (char& value : reason) {
            if (value == '\r' || value == '\n' || value == '\t') {
                value = ' ';
            }
        }
        if (reason.size() > kMaxFallbackReasonLength) {
            reason.resize(kMaxFallbackReasonLength);
        }
        telemetry_.last_fallback_reason = std::move(reason);
    }

    void update_success_telemetry(const CapturedFrame& frame) {
        ++telemetry_.total_frames_observed;

        if (!captured_frame_has_cpu_bgra_pixels(frame)) {
            telemetry_.black_frame_ratio = 0.0;
            telemetry_.stale_frame_count = 0;
            has_last_frame_hash_ = false;

            const auto now = std::chrono::steady_clock::now();
            if (last_frame_timestamp_valid_) {
                telemetry_.frame_present_delta_ms = static_cast<double>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - last_frame_timestamp_).count());
            }
            last_frame_timestamp_ = now;
            last_frame_timestamp_valid_ = true;
            return;
        }

        if (is_black_frame(frame)) {
            ++black_frame_count_;
        }
        telemetry_.black_frame_ratio = static_cast<double>(black_frame_count_)
            / static_cast<double>(std::max<std::uint32_t>(telemetry_.total_frames_observed, 1));

        const std::uint64_t hash = hash_frame_sample(frame);
        if (has_last_frame_hash_ && hash == last_frame_hash_) {
            ++telemetry_.stale_frame_count;
        } else {
            telemetry_.stale_frame_count = 0;
        }
        last_frame_hash_ = hash;
        has_last_frame_hash_ = true;

        const auto now = std::chrono::steady_clock::now();
        if (last_frame_timestamp_valid_) {
            telemetry_.frame_present_delta_ms = static_cast<double>(
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last_frame_timestamp_).count());
        }
        last_frame_timestamp_ = now;
        last_frame_timestamp_valid_ = true;
    }

    std::uint64_t generation_counter_ = 0;
    CaptureFailureEvidence failure_evidence_;
    CaptureRecoveryPolicy recovery_;
    CaptureDesktopContext desktop_context_;
    std::chrono::steady_clock::time_point last_desktop_probe_{};
    std::atomic<bool> retry_requested_{false};
    std::unique_ptr<ICaptureBackend> backend_;
    CaptureSessionConfig config_;
    CaptureBackendType active_backend_ = CaptureBackendType::kUnknown;
    CaptureBackendTelemetry telemetry_;
    std::atomic<bool> qsv_requested_{false};
    bool active_qsv_wgc_ = false;
    bool qsv_selected_ = false; // Capture thread only.
    std::atomic<CaptureFrameDelivery> frame_delivery_{CaptureFrameDelivery::kCpu};
    std::uint32_t black_frame_count_ = 0;
    std::uint64_t last_frame_hash_ = 0;
    bool has_last_frame_hash_ = false;
    std::chrono::steady_clock::time_point last_frame_timestamp_{};
    bool last_frame_timestamp_valid_ = false;
};

WindowsCaptureSession::WindowsCaptureSession()
    : impl_(std::make_unique<Impl>()), frame_pool_(std::make_unique<CapturedFramePool>()) {}

void CaptureSessionTestAccess::install(WindowsCaptureSession& session, CaptureSessionTestHooks hooks) {
    session.stop();
    session.impl_->test_hooks = std::move(hooks);
}

WindowsCaptureSession::~WindowsCaptureSession() = default;

bool WindowsCaptureSession::start(const CaptureSessionConfig& config, std::string* error_detail) {
    return impl_->start(config, error_detail);
}

std::shared_ptr<CapturedFrame> WindowsCaptureSession::acquireFrame() {
    return frame_pool_->acquire();
}

bool WindowsCaptureSession::captureFrame(CapturedFrame* frame, std::string* error_detail,
                                        bool require_cpu_pixels) {
    return impl_->capture_frame(frame, error_detail, require_cpu_pixels);
}

void WindowsCaptureSession::retryCapture() { impl_->retry_capture(); }

bool WindowsCaptureSession::encoderInputRestartPending() const { return impl_->encoder_input_restart_pending(); }

void WindowsCaptureSession::configureEncoderInput(EncoderCodec codec, EncoderBackendType backend) {
    impl_->configure_encoder_input(codec, backend);
}

void WindowsCaptureSession::configureFrameDelivery(CaptureFrameDelivery delivery) {
    impl_->configure_frame_delivery(delivery);
}

void WindowsCaptureSession::stop() {
    impl_->stop();
    frame_pool_->release_unused();
}

bool WindowsCaptureSession::isRunning() const {
    return impl_->is_running();
}

CaptureBackendType WindowsCaptureSession::activeBackend() const {
    return impl_->active_backend();
}

CaptureBackendTelemetry WindowsCaptureSession::telemetry() const {
    auto result = impl_->telemetry();
    const auto pool = frame_pool_->stats();
    result.cpu_frame_pool_acquisitions = pool.acquisitions;
    result.cpu_frame_pool_exhaustion_count = pool.exhausted;
    result.cpu_frame_pool_retained_bytes = pool.retained_cpu_bytes;
    return result;
}

DdaCapturePocResult run_dda_min_capture_poc(const std::string& output_file_path, std::uint32_t timeout_ms) {
    DdaCapturePocResult result;
    result.output_file_path = output_file_path;

    if (output_file_path.empty()) {
        result.error = "output_file_path must be non-empty";
        return result;
    }

    WindowsCaptureSession session;
    CaptureSessionConfig config;
    config.output_index = 0;
    config.frame_acquire_timeout_ms = 250;
    config.fallback_enabled = false;

    if (!session.start(config, &result.error)) {
        return result;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    while (std::chrono::steady_clock::now() < deadline) {
        CapturedFrame frame;
        std::string capture_error;
        if (!session.captureFrame(&frame, &capture_error)) {
            if (capture_error == "timeout waiting for desktop frame") {
                continue;
            }
            result.error = capture_error;
            return result;
        }

        result.width = frame.width;
        result.height = frame.height;
        result.bgra_frame = frame.bgra;

        if (!frame.bgra) {
            result.error = "captured frame is not BGRA (DXGI_FORMAT_B8G8R8A8_UNORM)";
            continue;
        }

        std::string write_error;
        const bool write_ok = write_bgra_bmp(
            output_file_path,
            frame.data.data(),
            frame.width,
            frame.height,
            frame.row_pitch,
            &write_error);

        if (!write_ok) {
            result.error = std::string("failed to write BGRA frame: ") + write_error;
            return result;
        }

        result.ok = true;
        return result;
    }

    result.error = "timeout waiting for desktop frame";
    return result;
}

#else

class WindowsCaptureSession::Impl {
public:
    bool start(const CaptureSessionConfig&, std::string* error_detail) {
        if (error_detail != nullptr) {
            *error_detail = "Windows capture session is only supported on Windows";
        }
        return false;
    }

    bool capture_frame(
        CapturedFrame*,
        std::string* error_detail, bool) {
        if (error_detail != nullptr) {
            *error_detail = "Windows capture session is only supported on Windows";
        }
        return false;
    }

    void stop() {}
    void retry_capture() {}
    bool encoder_input_restart_pending() const { return false; }
    void configure_encoder_input(EncoderCodec, EncoderBackendType) {}
    void configure_frame_delivery(CaptureFrameDelivery) {}
    bool is_running() const { return false; }
    CaptureBackendType active_backend() const { return CaptureBackendType::kUnknown; }
    CaptureBackendTelemetry telemetry() const { return CaptureBackendTelemetry{}; }
};

WindowsCaptureSession::WindowsCaptureSession()
    : impl_(std::make_unique<Impl>()), frame_pool_(std::make_unique<CapturedFramePool>()) {}

WindowsCaptureSession::~WindowsCaptureSession() = default;

bool WindowsCaptureSession::start(const CaptureSessionConfig& config, std::string* error_detail) {
    return impl_->start(config, error_detail);
}

std::shared_ptr<CapturedFrame> WindowsCaptureSession::acquireFrame() {
    return frame_pool_->acquire();
}

bool WindowsCaptureSession::captureFrame(CapturedFrame* frame, std::string* error_detail,
                                        bool require_cpu_pixels) {
    return impl_->capture_frame(frame, error_detail, require_cpu_pixels);
}

void WindowsCaptureSession::retryCapture() { impl_->retry_capture(); }

bool WindowsCaptureSession::encoderInputRestartPending() const { return impl_->encoder_input_restart_pending(); }

void WindowsCaptureSession::configureEncoderInput(EncoderCodec codec, EncoderBackendType backend) {
    impl_->configure_encoder_input(codec, backend);
}

void WindowsCaptureSession::configureFrameDelivery(CaptureFrameDelivery delivery) {
    impl_->configure_frame_delivery(delivery);
}

void WindowsCaptureSession::stop() {
    impl_->stop();
    frame_pool_->release_unused();
}

bool WindowsCaptureSession::isRunning() const {
    return impl_->is_running();
}

CaptureBackendType WindowsCaptureSession::activeBackend() const {
    return impl_->active_backend();
}

CaptureBackendTelemetry WindowsCaptureSession::telemetry() const {
    auto result = impl_->telemetry();
    const auto pool = frame_pool_->stats();
    result.cpu_frame_pool_acquisitions = pool.acquisitions;
    result.cpu_frame_pool_exhaustion_count = pool.exhausted;
    result.cpu_frame_pool_retained_bytes = pool.retained_cpu_bytes;
    return result;
}

DdaCapturePocResult run_dda_min_capture_poc(const std::string& output_file_path, std::uint32_t) {
    DdaCapturePocResult result;
    result.output_file_path = output_file_path;
    result.error = "DDA capture PoC is only supported on Windows";
    return result;
}

#endif

std::string_view module_name() {
    return "capture";
}
}
