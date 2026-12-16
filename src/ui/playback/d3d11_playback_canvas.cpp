#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "playback_backends.h"
#include "redclaw/render/d3d11_video_device.h"
#include "redclaw/render/playback_flow_control.h"
#include "ui/gui_latency_probe.h"
#include "ui/desktop_workspace_theme.h"
#include <QDateTime>
#include <QLayout>
#include <QPaintEngine>
#include <QRegion>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QPointer>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <vector>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <Windows.h>
#include <dwmapi.h>
namespace redclaw::ui {
PresentOutcome classify_dxgi_present_result(std::int32_t result) {
  if (result == DXGI_ERROR_WAS_STILL_DRAWING || (SUCCEEDED(result) && result != S_OK))
    return PresentOutcome::kBusyDrop;
  return FAILED(result) ? PresentOutcome::kFailed : PresentOutcome::kPresented;
}
namespace {
using Microsoft::WRL::ComPtr;

// GUID_CONSOLE_DISPLAY_STATE; a local copy avoids INITGUID/uuid.lib.
constexpr GUID kConsoleDisplayStateGuid =
    {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

bool is_cloaked(HWND hwnd) {
  DWORD cloaked = 0;
  return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))
      && cloaked != 0;
}

QRect client_rect_on_screen(HWND hwnd) {
  RECT client{};
  if (!GetClientRect(hwnd, &client)) return {};
  POINT origin{client.left, client.top};
  if (!ClientToScreen(hwnd, &origin)) return {};
  return {origin.x, origin.y, client.right - client.left, client.bottom - client.top};
}

bool fully_covered_by_windows_above(HWND root, const QRect& bounds) {
  // Flip-model Present does not report occlusion. Subtract the rectangles of
  // opaque top-level windows above the playback window in desktop Z order.
  // Bound traversal in case windows are reordered during the scan.
  QRegion uncovered(bounds);
  auto above = root;
  for (int i = 0; i < 256; ++i) {
    above = GetWindow(above, GW_HWNDPREV);
    if (!above || above == root) break;
    if (!IsWindowVisible(above) || IsIconic(above)) continue;
    const auto style = GetWindowLongPtrW(above, GWL_EXSTYLE);
    if (style & WS_EX_LAYERED) {
      // A layered window can be click-through and still paint opaque pixels.
      BYTE alpha = 0;
      DWORD flags = 0;
      if (!GetLayeredWindowAttributes(above, nullptr, &alpha, &flags)
          || !(flags & LWA_ALPHA) || (flags & LWA_COLORKEY) || alpha != 255) continue;
    } else if (style & WS_EX_TRANSPARENT) continue;
    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(above, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))
        && !GetWindowRect(above, &frame)) continue;
    const QRect covered(frame.left, frame.top, frame.right - frame.left, frame.bottom - frame.top);
    if (!bounds.intersects(covered) || is_cloaked(above)) continue;
    uncovered -= covered;
    if (uncovered.isEmpty()) return true;
  }
  return false;
}

bool is_playback_window_occluded(HWND hwnd, PlaybackPresenter presenter) {
  const auto root = GetAncestor(hwnd, GA_ROOT);
  if (!root) return false;
  if (is_cloaked(root)) return true;
  auto bounds = client_rect_on_screen(hwnd);
  if (bounds.isEmpty()) return false;
  for (auto parent = hwnd; parent != root;) {
    parent = GetAncestor(parent, GA_PARENT);
    if (!parent) return false;
    const auto parent_bounds = client_rect_on_screen(parent);
    // During native creation the parent may not have a client area yet.
    if (parent_bounds.isEmpty()) return false;
    bounds &= parent_bounds;
  }
  return playback_bounds_occluded(bounds, presenter, [root](const QRect& clipped) {
    return fully_covered_by_windows_above(root, clipped);
  });
}

std::uint64_t steady_now_ms() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}
using D3DCompileProc = HRESULT(WINAPI*)(
    LPCVOID,
    SIZE_T,
    LPCSTR,
    const D3D_SHADER_MACRO*,
    ID3DInclude*,
    LPCSTR,
    LPCSTR,
    UINT,
    UINT,
    ID3DBlob**,
    ID3DBlob**);

D3DCompileProc load_d3d_compile() {
  static HMODULE compiler_module = []() {
    HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
    if (module == nullptr) {
      module = LoadLibraryW(L"d3dcompiler_46.dll");
    }
    return module;
  }();
  if (compiler_module == nullptr) {
    return nullptr;
  }
  return reinterpret_cast<D3DCompileProc>(GetProcAddress(compiler_module, "D3DCompile"));
}

class D3D11PlaybackWidget final : public QWidget, public PlaybackCanvas {
 public:
  D3D11PlaybackWidget(QWidget* parent, PlaybackPresenter presenter) : QWidget(parent), presenter_(presenter) {
    desktop_theme::apply_canvas_palette(this);
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAutoFillBackground(false);
    setMinimumSize(320, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* visibility_timer = new QTimer(this);
    visibility_timer->setInterval(250);
    connect(visibility_timer, &QTimer::timeout, this, [this] {
      synchronize_visibility("visibility_timer");
      if (presentation_gate_.needs_occlusion_probe())
        (void)presentation_allowed();
      if (redraw_pending_ && !presentation_gate_.paused())
        redraw_pending_ = !redraw_last_picture();
    });
    visibility_timer->start();
  }
  ~D3D11PlaybackWidget() override {
    unregister_display_power_notification();
  }

  QPaintEngine* paintEngine() const override {
    return nullptr;
  }

  [[nodiscard]] QString backend_name() const override { return "d3d11"; }
  QJsonObject diagnostic_snapshot() const override {
    D3D11_TEXTURE2D_DESC description{};
    if (video_input_texture_) video_input_texture_->GetDesc(&description);
    DXGI_SWAP_CHAIN_DESC output{};
    const bool has_output = swap_chain_ && SUCCEEDED(swap_chain_->GetDesc(&output));
    return {{"backend", "d3d11"}, {"last_presented_surface", bool(retained_surface_.d3d11_surface)},
      {"retained_surface_frame_id", qint64(retained_surface_.frame_id)},
      {"surface_redraws", qint64(surface_redraws_)},
      {"cpu_redraws", qint64(cpu_redraws_)},
      {"swap_chain_ready", has_output},
      {"output_window_matches_canvas", has_output && output.OutputWindow == reinterpret_cast<HWND>(internalWinId())},
      {"widget_x", x()}, {"widget_y", y()}, {"widget_width", width()}, {"widget_height", height()},
      {"widget_minimum_height", minimumHeight()}, {"widget_maximum_height", maximumHeight()},
      {"widget_vertical_policy", int(sizePolicy().verticalPolicy())},
      {"parent_width", parentWidget() ? parentWidget()->width() : 0},
      {"parent_height", parentWidget() ? parentWidget()->height() : 0},
      {"parent_layout_height", parentWidget() && parentWidget()->layout() ? parentWidget()->layout()->geometry().height() : 0},
      {"parent_layout_items", parentWidget() && parentWidget()->layout() ? parentWidget()->layout()->count() : 0},
      {"encoded_visible_width", int(video_source_width_)}, {"encoded_visible_height", int(video_source_height_)},
      {"texture_width", int(description.Width)}, {"texture_height", int(description.Height)},
      {"texture_format", int(description.Format)}, {"texture_array_size", int(description.ArraySize)},
      {"output_buffer_width", swap_chain_phys_size_.width()}, {"output_buffer_height", swap_chain_phys_size_.height()},
      {"geometry_transaction_active", geometry_transaction_active_}, {"resize_count", qint64(swap_chain_resize_count_)},
      {"presenter_adapter", QString::fromStdString(adapter_description_)},
      {"presentation_state", QString::fromLatin1(presentation_gate_.state_name().data(),
          static_cast<int>(presentation_gate_.state_name().size()))},
      {"presentation_skipped", qint64(presentation_gate_.skipped())},
      {"slow_d3d_calls", qint64(slow_calls_.slow_calls())},
      {"slow_d3d_call_max_us", qint64(slow_calls_.max_elapsed_us())}};
  }

  void set_diagnostic_log(std::function<void(const QString&)> sink) override {
    diagnostic_log_ = std::move(sink);
    if (diagnostic_log_ && !adapter_description_.empty()) log_adapter_choice();
  }

  void set_playback_state_callback(std::function<void(bool, const QString&)> callback) override {
    playback_state_changed_ = std::move(callback);
    last_notified_state_.clear();
    synchronize_visibility("initial");
  }

  // Called at session start. The device outlives sessions, so re-check the
  // adapter of the window's current monitor and rebuild after a move.
  bool d3d11_presentation_adapter(std::uint64_t* luid, QString* error_detail) override {
    if (luid != nullptr) *luid = 0;
    const auto selected = redclaw::render::select_gpu_adapter_for_monitor(
        MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTONEAREST));
    if (device_) {
      const std::uint64_t current = redclaw::render::d3d11_device_adapter_luid(device_.Get());
      if (selected.adapter && redclaw::render::presenter_adapter_changed(current, selected.adapter->luid)) {
        log_diagnostic(QString("D3D11 presenter adapter changed since the last session old_luid=0x%1:%2 new=%3; "
                               "recreating the presenter device")
            .arg(static_cast<quint32>(current >> 32U), 8, 16, QLatin1Char('0'))
            .arg(static_cast<quint32>(current & 0xffffffffU), 8, 16, QLatin1Char('0'))
            .arg(QString::fromStdString(redclaw::render::describe_gpu_adapter(*selected.adapter))));
        release_device();
      }
    }
    if (!ensure_device(error_detail)) return false;
    const auto verified_luid = redclaw::render::monitor_owned_presenter_luid(
        selected.adapter ? &*selected.adapter : nullptr,
        redclaw::render::d3d11_device_adapter_luid(device_.Get()));
    if (verified_luid == 0) {
      if (error_detail != nullptr) *error_detail = "Playback monitor adapter could not be verified.";
      return false;
    }
    if (luid != nullptr) *luid = verified_luid;
    return true;
  }

  void clear_frame() override {
    cpu_frame_ = pending_cpu_frame_ = {};
    redraw_pending_ = false;
    video_input_texture_.Reset();
    video_input_views_.clear();
    retained_surface_ = {};
    if (context_ && render_target_ && swap_chain_) {
      context_->ClearRenderTargetView(render_target_.Get(), desktop_theme::kCanvasClear.data());
      (void)present_swap_chain(0, nullptr, true);
    }
    update();
  }

  void set_geometry_transaction_active(bool active) override {
    geometry_transaction_active_ = active;
  }

  void commit_geometry(std::uint64_t transaction_id) override {
    Q_UNUSED(transaction_id);
    geometry_transaction_active_ = false;
    const QSize phys = current_phys_size();
    if (phys != last_phys_size_) {
      last_phys_size_ = phys;
      (void)sync_swap_chain_size();
    }
  }

  [[nodiscard]] std::uint64_t swap_chain_resize_count() const override {
    return swap_chain_resize_count_;
  }

  ID3D11Device* d3d11_presentation_device(QString* error_detail) override {
    if (!ensure_device(error_detail)) {
      return nullptr;
    }
    if ((FAILED(device_.As(&video_device_)) || !video_device_)
        || (FAILED(context_.As(&video_context_)) || !video_context_)) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 video processing interfaces are unavailable.";
      }
      return nullptr;
    }
    return device_.Get();
  }

    QImage navigation_preview() override {
        if (!frame_has_presented_ || !context_ || !device_) {
            return {};
        }
        const bool native = retained_surface_.d3d11_surface != nullptr;
        if (!native && !cpu_frame_.srv) {
            return {};
        }
        const auto& picture = retained_surface_;
        const int w = native ? (picture.content_rect_width ? picture.content_rect_width : picture.width)
                             : cpu_frame_.width;
        const int h = native ? (picture.content_rect_height ? picture.content_rect_height : picture.height)
                             : cpu_frame_.height;
        const QSize size = QSize(w, h).scaled(320, 320, Qt::KeepAspectRatio);
        if (size.isEmpty()) {
            return {};
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(size.width());
        desc.Height = static_cast<UINT>(size.height());
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> overview_texture;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &overview_texture))) {
            return {};
        }
        if (native) {
            if (present_d3d11_surface(picture, nullptr, false, overview_texture.Get(), size)
                != PresentOutcome::kPresented) {
                return {};
            }
        } else {
            ComPtr<ID3D11RenderTargetView> target;
            if (FAILED(device_->CreateRenderTargetView(overview_texture.Get(), nullptr, &target))) {
                return {};
            }
            draw_texture(cpu_frame_, target.Get(), size);
            context_->OMSetRenderTargets(0, nullptr, nullptr);
        }
        // Read back only the bounded image. Never retain a second decode
        // lease or sample a swap-chain buffer after Present.
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &staging))) {
            return {};
        }
        context_->CopyResource(staging.Get(), overview_texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            return {};
        }
        QImage preview = QImage(static_cast<const uchar*>(mapped.pData),
            size.width(), size.height(), mapped.RowPitch, QImage::Format_RGB32).copy();
        context_->Unmap(staging.Get(), 0);
        return preview;
    }

  PresentOutcome present_frame(const DirectFrameData& frame, QString* error_detail) override {
    if (!presentation_allowed()) {
      if (error_detail != nullptr) error_detail->clear();
      return PresentOutcome::kBusyDrop;
    }
    GuiLatencyScope phase(frame_has_presented_ ? GuiStage::kPresentSteady : GuiStage::kPresentInitialize);
    GuiLatencyScope preparation(GuiStage::kPresentPrepare);
    if (frame.d3d11_surface != nullptr) {
      if (!ensure_device(error_detail) || !ensure_swap_chain(error_detail)) {
        return PresentOutcome::kFailed;
      }
      if (!sync_swap_chain_size(error_detail)) {
        return PresentOutcome::kFailed;
      }
      preparation.finish();
      const auto outcome = present_d3d11_surface(frame, error_detail);
      if (outcome == PresentOutcome::kPresented) {
        // Hold one lease until another picture is actually presented. Redraw
        // uses the original pixels without keeping a pending decoder output
        // or copying an extra full frame on the steady-state path.
        retained_surface_.d3d11_surface = frame.d3d11_surface;
        retained_surface_.frame_id = frame.frame_id;
        retained_surface_.width = frame.width;
        retained_surface_.height = frame.height;
        retained_surface_.content_rect_x = frame.content_rect_x;
        retained_surface_.content_rect_y = frame.content_rect_y;
        retained_surface_.content_rect_width = frame.content_rect_width;
        retained_surface_.content_rect_height = frame.content_rect_height;
        frame_has_presented_ = true;
        redraw_pending_ = false;
      }
      return outcome;
    }

    if (frame.width == 0 || frame.height == 0 || frame.row_pitch < frame.width * 4U || frame.pixels.empty()) {
      if (error_detail != nullptr) {
        *error_detail = "Direct frame is empty.";
      }
      return PresentOutcome::kFailed;
    }
    if (!ensure_device(error_detail) || !ensure_swap_chain(error_detail) || !ensure_shaders(error_detail)) {
      return PresentOutcome::kFailed;
    }
    if (!sync_swap_chain_size(error_detail)) {
      return PresentOutcome::kFailed;
    }
    const quint32 content_x = frame.content_rect_x;
    const quint32 content_y = frame.content_rect_y;
    const quint32 content_width = frame.content_rect_width == 0
        ? frame.width : frame.content_rect_width;
    const quint32 content_height = frame.content_rect_height == 0
        ? frame.height : frame.content_rect_height;
    if (content_x + content_width > frame.width
        || content_y + content_height > frame.height
        || !ensure_frame_texture(pending_cpu_frame_, content_width, content_height, error_detail)) {
      return PresentOutcome::kFailed;
    }

    D3DCallTimer update_timer(this, "UpdateSubresource");
    context_->UpdateSubresource(
        pending_cpu_frame_.texture.Get(),
        0,
        nullptr,
        frame.pixels.data()
            + static_cast<std::size_t>(content_y) * frame.row_pitch
            + static_cast<std::size_t>(content_x) * 4U,
        frame.row_pitch,
        0);
    update_timer.finish();
    preparation.finish();
    // A rejected Present must not replace the CPU picture used on resume.
    const auto outcome = render(pending_cpu_frame_, error_detail);
    if (outcome == PresentOutcome::kPresented) {
      std::swap(cpu_frame_, pending_cpu_frame_);
      retained_surface_ = {};
      frame_has_presented_ = true;
      redraw_pending_ = false;
    }
    return outcome;
  }

  PresentOutcome present_image(const QImage& image, QString* error_detail) override {
    if (!presentation_allowed()) return PresentOutcome::kBusyDrop;
    if (image.isNull()) {
      if (error_detail != nullptr) {
        *error_detail = "Playback image is empty.";
      }
      return PresentOutcome::kFailed;
    }

    const QImage bgra = image.convertToFormat(QImage::Format_RGB32);
    DirectFrameData frame;
    frame.width = static_cast<quint32>(bgra.width());
    frame.height = static_cast<quint32>(bgra.height());
    frame.row_pitch = static_cast<quint32>(bgra.bytesPerLine());
    frame.timestamp_ms = static_cast<quint64>(QDateTime::currentMSecsSinceEpoch());
    frame.pixels.assign(
        bgra.constBits(),
        bgra.constBits() + static_cast<std::size_t>(bgra.sizeInBytes()));
    return present_frame(frame, error_detail);
  }

 protected:
  bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override {
    const auto* native = static_cast<MSG*>(message);
    if (native->message == WM_POWERBROADCAST && native->wParam == PBT_POWERSETTINGCHANGE && native->lParam != 0) {
      const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(native->lParam);
      if (IsEqualGUID(setting->PowerSetting, kConsoleDisplayStateGuid) && setting->DataLength >= sizeof(DWORD)) {
        DWORD state = 0;
        std::memcpy(&state, setting->Data, sizeof(state));
        const bool on = state != 0;  // 0 off, 1 on, 2 dimmed
        if (on != presentation_gate_.display_on()) {
          presentation_gate_.set_display_on(on);
          log_diagnostic(QString("D3D11 presenter display power state=%1; presentation %2 and decode follow visibility")
              .arg(QString::fromLatin1(on ? "on" : "off"), QString::fromLatin1(on ? "resumed" : "paused")));
          synchronize_visibility("display_on");
        }
      }
    }
    if (native->message == WM_ERASEBKGND && !cpu_frame_.texture && !retained_surface_.d3d11_surface) {
      fill_native_background(reinterpret_cast<HDC>(native->wParam));
      *result = 1;
      return true;
    }
    return QWidget::nativeEvent(type, message, result);
  }
  bool event(QEvent* event) override {
    if (event->type() == QEvent::WinIdChange && swap_chain_) {
      // Qt can recreate the native window without replacing this widget.
      // A swap chain keeps its original HWND even when Present returns S_OK.
      // Keep the decoder device, but retire every resource tied to that output.
      release_output_resources();
      swap_chain3_.Reset();
      swap_chain_.Reset();
      swap_chain_phys_size_ = {};
      context_->Flush();
    }
    if (event->type() == QEvent::WinIdChange) {
      redraw_pending_ = cpu_frame_.texture || retained_surface_.d3d11_surface;
      // A new HWND also needs a fresh frame on a static desktop. Publish a
      // fenced recovery transition even when visibility itself did not change.
      if (playback_state_changed_) {
        playback_state_changed_(true, "native_window");
        last_notified_state_.clear();
      }
      unregister_display_power_notification();
      register_display_power_notification();
    }
    const bool result = QWidget::event(event);
    if (event->type() == QEvent::Hide || event->type() == QEvent::Show || event->type() == QEvent::WinIdChange)
      synchronize_visibility("window_event");
    return result;
  }

  void resizeEvent(QResizeEvent*) override {
    synchronize_visibility("resize");
    if (presentation_gate_.paused()) return;
    // Only rebuild the swap chain when the physical pixel size actually changed.
    // Qt may deliver resize events with the same logical size (e.g. from layout
    // re-passes triggered by sibling widget text changes), which would cause
    // ResizeBuffers to briefly invalidate the DXGI surface and produce flicker.
    const QSize phys = current_phys_size();
    if (!geometry_transaction_active_ && phys != last_phys_size_) {
      last_phys_size_ = phys;
      sync_swap_chain_size();
    }
    if (retained_surface_.d3d11_surface) redraw_pending_ = true;
    else if (cpu_frame_.texture) (void)render(cpu_frame_, nullptr, true);
  }

  void paintEvent(QPaintEvent*) override {
    if (!presentation_allowed()) return;
    if (cpu_frame_.texture && !retained_surface_.d3d11_surface) (void)render(cpu_frame_, nullptr, true);
    else if (!cpu_frame_.texture && !retained_surface_.d3d11_surface) paint_waiting_desktop();
  }

  void showEvent(QShowEvent* event) override {
    QWidget::showEvent(event);
    register_display_power_notification();
    // Qt can clear a native child's implicit hidden state in showChildren()
    // without invalidating its parent's cached empty layout item. Recalculate
    // that layout before sizing the swap chain or publishing the viewport.
    updateGeometry();
    if (parentWidget() && parentWidget()->layout()) {
      parentWidget()->layout()->activate();
    }
    synchronize_visibility("shown");
    if (presentation_gate_.paused()) return;
    const QSize phys = current_phys_size();
    if (!geometry_transaction_active_ && phys != last_phys_size_) {
      last_phys_size_ = phys;
      sync_swap_chain_size();
    }
    if (retained_surface_.d3d11_surface) redraw_pending_ = true;
    else if (cpu_frame_.texture) (void)render(cpu_frame_, nullptr, true);
    synchronize_visibility("shown");
  }

 private:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::WindowStateChange || event->type() == QEvent::Show
        || event->type() == QEvent::Hide) synchronize_visibility("window_state");
    return QWidget::eventFilter(watched, event);
  }

  void synchronize_visibility(const char* trigger, bool check_coverage = true) {
    if (window() != watched_window_) {
      if (watched_window_) watched_window_->removeEventFilter(this);
      watched_window_ = window();
      if (watched_window_) watched_window_->installEventFilter(this);
    }
    // QWidget can remain logically visible between native destroy()/create().
    // Keep decode and the occlusion probe paused until an HWND exists again.
    const auto hwnd = reinterpret_cast<HWND>(internalWinId());
    const bool hidden = !hwnd || !isVisible() || (window() && window()->isMinimized());
    presentation_gate_.set_hidden(hidden);
    if (check_coverage && !hidden && presentation_gate_.display_on())
      presentation_gate_.set_window_occluded(is_playback_window_occluded(hwnd, presenter_));
    notify_if_presentation_resumed(trigger);
  }

  void notify_if_presentation_resumed(const char* trigger) {
    const auto state = QString::fromLatin1(presentation_gate_.state_name().data());
    if (state == last_notified_state_) return;
    last_notified_state_ = state;
    // Redraw after the native event has unwound. In particular WinIdChange
    // can run during Qt's native child teardown.
    if (presentation_gate_.take_resume()) redraw_pending_ = true;
    if (playback_state_changed_) playback_state_changed_(presentation_gate_.paused(),
        presentation_gate_.paused() ? state : QString::fromLatin1(trigger));
  }

  // Times one D3D/DXGI call on the GUI thread; anything above 50 ms is logged
  // with the call name (rate limited) so stalls can be attributed.
  class D3DCallTimer {
   public:
    D3DCallTimer(D3D11PlaybackWidget* owner, const char* call)
        : owner_(owner), call_(call), started_(std::chrono::steady_clock::now()) {}
    ~D3DCallTimer() { finish(); }
    D3DCallTimer(const D3DCallTimer&) = delete;
    D3DCallTimer& operator=(const D3DCallTimer&) = delete;
    void finish() {
      if (owner_ == nullptr) return;
      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - started_).count();
      owner_->observe_d3d_call(call_, static_cast<std::uint64_t>(elapsed));
      owner_ = nullptr;
    }
   private:
    D3D11PlaybackWidget* owner_;
    const char* call_;
    std::chrono::steady_clock::time_point started_;
  };

  void observe_d3d_call(const char* call, std::uint64_t elapsed_us) {
    const auto report = slow_calls_.observe(call, elapsed_us, steady_now_ms());
    if (!report) return;
    log_diagnostic(QString("D3D11 presenter slow call call=%1 elapsed_ms=%2 threshold_ms=%3 suppressed_since_last=%4 presentation_state=%5")
        .arg(QString::fromLatin1(report->call.data(), static_cast<int>(report->call.size())))
        .arg(static_cast<double>(report->elapsed_us) / 1000.0, 0, 'f', 1)
        .arg(slow_calls_.threshold_us() / 1000)
        .arg(report->suppressed)
        .arg(QString::fromLatin1(presentation_gate_.state_name().data(),
            static_cast<int>(presentation_gate_.state_name().size()))));
  }

  void log_diagnostic(const QString& line) {
    if (diagnostic_log_) diagnostic_log_(line);
  }

  void log_adapter_choice() {
    log_diagnostic(QString("D3D11 presenter adapter %1 reason=%2")
        .arg(QString::fromStdString(adapter_description_), QString::fromStdString(adapter_reason_)));
  }

  void register_display_power_notification() {
    if (display_power_notification_ != nullptr) return;
    // WinIdChange also arrives after Qt has cleared the HWND during destroy().
    // winId() would recreate the native child inside its parent's teardown.
    const auto hwnd = reinterpret_cast<HWND>(internalWinId());
    if (hwnd == nullptr) return;
    display_power_notification_ = RegisterPowerSettingNotification(
        hwnd, &kConsoleDisplayStateGuid, DEVICE_NOTIFY_WINDOW_HANDLE);
  }

  void unregister_display_power_notification() {
    if (display_power_notification_ == nullptr) return;
    UnregisterPowerSettingNotification(display_power_notification_);
    display_power_notification_ = nullptr;
  }

  // Hidden, minimized or display-off windows skip every D3D call. Occluded
  // swap chains are probed with DXGI_PRESENT_TEST at a low rate.
  bool presentation_allowed() {
    synchronize_visibility("visible", false);
    const auto now = steady_now_ms();
    switch (presentation_gate_.decide(now)) {
    case redclaw::render::PresentationGate::Decision::kPresent:
      return true;
    case redclaw::render::PresentationGate::Decision::kSkip:
      return false;
    case redclaw::render::PresentationGate::Decision::kTestOcclusion:
      break;
    }
    if (!swap_chain_) {
      QString error;
      if (!ensure_device(&error) || !ensure_swap_chain(&error) || !sync_swap_chain_size(&error)) return false;
    }
    D3DCallTimer timer(this, "Present(TEST)");
    const HRESULT hr = swap_chain_->Present(0, DXGI_PRESENT_TEST);
    timer.finish();
    if (hr != S_OK && hr != DXGI_STATUS_OCCLUDED) {
      log_diagnostic(QString("D3D11 occlusion probe failed: 0x%1; rebuilding output").arg(quint32(hr), 8, 16, QLatin1Char('0')));
      release_device();
      return false;
    }
    const bool occluded = hr == DXGI_STATUS_OCCLUDED;
    presentation_gate_.on_present_result(occluded, now);
    notify_if_presentation_resumed("occlusion_probe");
    return !occluded;
  }

  void fill_native_background(HDC dc) {
    RECT area{}; GetClientRect(reinterpret_cast<HWND>(winId()), &area);
    const auto brush = CreateSolidBrush(RGB(qRed(desktop_theme::kCanvas), qGreen(desktop_theme::kCanvas), qBlue(desktop_theme::kCanvas)));
    FillRect(dc, &area, brush); DeleteObject(brush);
  }
  void paint_waiting_desktop() {
    // WA_PaintOnScreen bypasses Qt's raster fill before the first swap chain.
    // Paint this static empty state only; video frames keep their existing path.
    const auto hwnd = reinterpret_cast<HWND>(winId());
    const auto dc = GetDC(hwnd); if (!dc) return;
    fill_native_background(dc);
    RECT area{}; GetClientRect(hwnd, &area);
    const auto scale = devicePixelRatioF();
    const int center = area.right > qRound(800 * scale) ? area.right / 3 : area.right / 2;
    const int middle = area.bottom / 2;
    const int half = qRound(250 * scale);
    SetBkMode(dc, TRANSPARENT);
    const auto heading = CreateFontW(-qRound(19 * scale), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    const auto previous = SelectObject(dc, heading);
    SetTextColor(dc, RGB(228, 235, 243));
    RECT title{center - half, middle - qRound(18 * scale), center + half, middle + qRound(18 * scale)};
    DrawTextW(dc, L"正在连接远程桌面", -1, &title, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    const auto body = CreateFontW(-qRound(14 * scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    SelectObject(dc, body); SetTextColor(dc, RGB(154, 170, 189));
    RECT subtitle{center - half, middle + qRound(24 * scale), center + half, middle + qRound(52 * scale)};
    DrawTextW(dc, L"安全连接建立后，画面将在这里显示", -1, &subtitle, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, previous); DeleteObject(heading); DeleteObject(body); ReleaseDC(hwnd, dc);
  }
  struct Vertex {
    float x;
    float y;
    float u;
    float v;
  };

  bool ensure_device(QString* error_detail) {
    if (device_) {
      return true;
    }
    // Present from the adapter that drives this window's monitor. On Optimus
    // laptops the output-less dGPU may be the default adapter; rendering
    // there would add a cross-adapter copy on every present.
    const auto selected = redclaw::render::select_gpu_adapter_for_monitor(
        MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTONEAREST));
    adapter_reason_ = std::string(selected.reason);
    std::string create_error;
    D3DCallTimer timer(this, "D3D11CreateDevice");
    device_.Attach(redclaw::render::create_d3d11_video_device(
        selected.adapter ? selected.adapter->luid : 0, &create_error,
        qEnvironmentVariableIsSet("REDCLAW_D3D11_DEBUG")));
    timer.finish();
    if (!device_) {
      if (error_detail != nullptr) {
        *error_detail = QString::fromStdString(create_error);
      }
      return false;
    }
    device_->GetImmediateContext(&context_);
    adapter_description_ = selected.adapter ? redclaw::render::describe_gpu_adapter(*selected.adapter)
                                            : std::string("system_default");
    log_adapter_choice();
    return true;
  }

  bool ensure_swap_chain(QString* error_detail) {
    if (swap_chain_) {
      if (render_target_ || create_render_target(error_detail)) {
        return true;
      }
      release_output_resources();
      swap_chain3_.Reset();
      swap_chain_.Reset();
    }
    ComPtr<IDXGIDevice> dxgi_device;
    if (FAILED(device_.As(&dxgi_device)) || !dxgi_device) {
      if (error_detail != nullptr) {
        *error_detail = "Failed to query IDXGIDevice.";
      }
      return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi_device->GetAdapter(&adapter)) || !adapter) {
      if (error_detail != nullptr) {
        *error_detail = "Failed to query DXGI adapter.";
      }
      return false;
    }

    // Prefer DXGI 1.2 flip-model swap chain (Windows 8+).
    // DXGI_SWAP_EFFECT_FLIP_DISCARD ensures DWM always composites the last
    // presented frame, eliminating checkerboard artifacts from undefined
    // back-buffer content between frames.
    ComPtr<IDXGIFactory2> factory2;
    if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2),
                                     reinterpret_cast<void**>(factory2.GetAddressOf())))
        && factory2) {
      DXGI_SWAP_CHAIN_DESC1 desc1{};
      desc1.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc1.SampleDesc.Count = 1;
      desc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      desc1.BufferCount = 2;
      desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
      desc1.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
      desc1.Scaling = DXGI_SCALING_STRETCH;

      ComPtr<IDXGISwapChain1> swap_chain1;
      D3DCallTimer timer(this, "CreateSwapChainForHwnd");
      const HRESULT flip_hr = factory2->CreateSwapChainForHwnd(
          device_.Get(),
          reinterpret_cast<HWND>(winId()),
          &desc1, nullptr, nullptr,
          &swap_chain1);
      if (SUCCEEDED(flip_hr) && swap_chain1) {
        swap_chain1.As(&swap_chain_);
      }
    }

    if (!swap_chain_) {
      // Fallback: legacy blt-model swap chain (Windows 7 or IDXGIFactory2 unavailable).
      ComPtr<IDXGIFactory> factory;
      if (FAILED(adapter->GetParent(__uuidof(IDXGIFactory),
                                    reinterpret_cast<void**>(factory.GetAddressOf())))
          || !factory) {
        if (error_detail != nullptr) {
          *error_detail = "Failed to query DXGI factory.";
        }
        return false;
      }

      DXGI_SWAP_CHAIN_DESC desc{};
      desc.BufferCount = 2;
      desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      desc.OutputWindow = reinterpret_cast<HWND>(winId());
      desc.SampleDesc.Count = 1;
      desc.Windowed = TRUE;
      desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

      D3DCallTimer timer(this, "CreateSwapChain");
      const HRESULT hr = factory->CreateSwapChain(device_.Get(), &desc, &swap_chain_);
      timer.finish();
      if (FAILED(hr) || !swap_chain_) {
        if (error_detail != nullptr) {
          *error_detail = QString("CreateSwapChain failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
        }
        return false;
      }
    }

    return create_render_target(error_detail);
  }

  bool create_render_target(QString* error_detail) {
    render_target_.Reset();
    ComPtr<ID3D11Texture2D> back_buffer;
    D3DCallTimer buffer_timer(this, "GetBuffer");
    const HRESULT buffer_hr = swap_chain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(back_buffer.GetAddressOf()));
    buffer_timer.finish();
    if (FAILED(buffer_hr) || !back_buffer) {
      if (error_detail != nullptr) {
        *error_detail = QString("GetBuffer failed: 0x%1").arg(static_cast<qulonglong>(buffer_hr), 0, 16);
      }
      return false;
    }
    D3DCallTimer target_timer(this, "CreateRenderTargetView");
    const HRESULT target_hr = device_->CreateRenderTargetView(back_buffer.Get(), nullptr, &render_target_);
    target_timer.finish();
    if (FAILED(target_hr) || !render_target_) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateRenderTargetView failed: 0x%1").arg(static_cast<qulonglong>(target_hr), 0, 16);
      }
      return false;
    }
    D3D11_TEXTURE2D_DESC description{};
    back_buffer->GetDesc(&description);
    swap_chain_phys_size_ = QSize(static_cast<int>(description.Width), static_cast<int>(description.Height));
    return true;
  }

  bool ensure_shaders(QString* error_detail) {
    if (vertex_shader_ && pixel_shader_ && input_layout_ && sampler_ && vertex_buffer_) {
      return true;
    }

    constexpr char kVertexShader[] =
        "struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; };"
        "struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };"
        "PSIn main(VSIn input) { PSIn output; output.pos = float4(input.pos, 0.0, 1.0); output.uv = input.uv; return output; }";
    constexpr char kPixelShader[] =
        "Texture2D frameTex : register(t0);"
        "SamplerState frameSampler : register(s0);"
        "float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET { return frameTex.Sample(frameSampler, uv); }";

    ComPtr<ID3DBlob> vs_blob;
    ComPtr<ID3DBlob> ps_blob;
    if (!compile_shader(kVertexShader, "vs_4_0", vs_blob.GetAddressOf(), error_detail)
        || !compile_shader(kPixelShader, "ps_4_0", ps_blob.GetAddressOf(), error_detail)) {
      return false;
    }

    HRESULT hr = device_->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &vertex_shader_);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateVertexShader failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }
    hr = device_->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &pixel_shader_);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreatePixelShader failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    constexpr D3D11_INPUT_ELEMENT_DESC kLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, sizeof(float) * 2, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    hr = device_->CreateInputLayout(
        kLayout,
        static_cast<UINT>(sizeof(kLayout) / sizeof(kLayout[0])),
        vs_blob->GetBufferPointer(),
        vs_blob->GetBufferSize(),
        &input_layout_);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateInputLayout failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    D3D11_SAMPLER_DESC sampler_desc{};
    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = device_->CreateSamplerState(&sampler_desc, &sampler_);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateSamplerState failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    D3D11_BUFFER_DESC buffer_desc{};
    buffer_desc.Usage = D3D11_USAGE_DYNAMIC;
    buffer_desc.ByteWidth = sizeof(Vertex) * 6;
    buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    buffer_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device_->CreateBuffer(&buffer_desc, nullptr, &vertex_buffer_);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateBuffer failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    return true;
  }

  bool compile_shader(const char* source, const char* profile, ID3DBlob** blob, QString* error_detail) {
    D3DCompileProc d3d_compile = load_d3d_compile();
    if (d3d_compile == nullptr) {
      if (error_detail != nullptr) {
        *error_detail = "D3DCompile is unavailable; d3dcompiler_47.dll was not found.";
      }
      return false;
    }

    ComPtr<ID3DBlob> errors;
    const HRESULT hr = d3d_compile(
        source,
        std::strlen(source),
        nullptr,
        nullptr,
        nullptr,
        "main",
        profile,
        0,
        0,
        blob,
        &errors);
    if (FAILED(hr)) {
      if (error_detail != nullptr) {
        const QString compile_error = errors
            ? QString::fromLocal8Bit(static_cast<const char*>(errors->GetBufferPointer()), static_cast<int>(errors->GetBufferSize()))
            : QString();
        *error_detail = QString("D3DCompile failed: 0x%1 %2").arg(static_cast<qulonglong>(hr), 0, 16).arg(compile_error);
      }
      return false;
    }
    return true;
  }

  bool ensure_video_processor(quint32 width, quint32 height, QString* error_detail) {
    // Geometry transactions defer ResizeBuffers. Until commit, new frames must
    // target the existing buffer; the QWidget may already have its next size.
    const QSize output_size = swap_chain_phys_size_;
    if (width == 0 || height == 0 || output_size.width() <= 0 || output_size.height() <= 0) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 video processor received invalid dimensions.";
      }
      return false;
    }
    if (video_processor_ && video_source_width_ == width && video_source_height_ == height
        && video_output_size_ == output_size) {
      return true;
    }

    video_processor_.Reset();
    video_processor_enumerator_.Reset();
    video_output_views_.clear();
    video_input_views_.clear();
    video_input_texture_.Reset();
    clear_shared_input_views();

    if (!video_device_ && (FAILED(device_.As(&video_device_)) || !video_device_)) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 video device is unavailable.";
      }
      return false;
    }
    if (!video_context_ && (FAILED(context_.As(&video_context_)) || !video_context_)) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 video context is unavailable.";
      }
      return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content_desc{};
    content_desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content_desc.InputFrameRate.Numerator = 30;
    content_desc.InputFrameRate.Denominator = 1;
    content_desc.InputWidth = width;
    content_desc.InputHeight = height;
    content_desc.OutputFrameRate.Numerator = 30;
    content_desc.OutputFrameRate.Denominator = 1;
    content_desc.OutputWidth = static_cast<UINT>(output_size.width());
    content_desc.OutputHeight = static_cast<UINT>(output_size.height());
    content_desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    D3DCallTimer enumerator_timer(this, "CreateVideoProcessorEnumerator");
    HRESULT hr = video_device_->CreateVideoProcessorEnumerator(
        &content_desc, &video_processor_enumerator_);
    enumerator_timer.finish();
    if (FAILED(hr) || !video_processor_enumerator_) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateVideoProcessorEnumerator failed: 0x%1")
                            .arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }
    D3DCallTimer processor_timer(this, "CreateVideoProcessor");
    hr = video_device_->CreateVideoProcessor(video_processor_enumerator_.Get(), 0, &video_processor_);
    processor_timer.finish();
    if (FAILED(hr) || !video_processor_) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateVideoProcessor failed: 0x%1")
                            .arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    D3D11_VIDEO_COLOR background{};
    background.RGBA = {desktop_theme::kCanvasClear[0], desktop_theme::kCanvasClear[1], desktop_theme::kCanvasClear[2], 1.0F};
    video_context_->VideoProcessorSetOutputBackgroundColor(video_processor_.Get(), FALSE, &background);
    video_context_->VideoProcessorSetStreamFrameFormat(
        video_processor_.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    video_context_->VideoProcessorSetStreamAutoProcessingMode(video_processor_.Get(), 0, FALSE);

    video_source_width_ = width;
    video_source_height_ = height;
    video_output_size_ = output_size;
    return true;
  }

  ID3D11VideoProcessorOutputView* video_output_view(QString* error_detail) {
    UINT buffer_index = 0;
    UINT buffer_count = 1;
    if (!swap_chain3_) {
      swap_chain_.As(&swap_chain3_);
    }
    DXGI_SWAP_CHAIN_DESC swap_desc{};
    D3DCallTimer index_timer(this, "GetDesc/GetCurrentBackBufferIndex");
    if (swap_chain3_ && SUCCEEDED(swap_chain_->GetDesc(&swap_desc))
        && (swap_desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD
            || swap_desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL)) {
      buffer_index = swap_chain3_->GetCurrentBackBufferIndex();
      buffer_count = (std::max)(1U, swap_desc.BufferCount);
    }
    index_timer.finish();
    if (video_output_views_.size() != buffer_count) {
      video_output_views_.clear();
      video_output_views_.resize(buffer_count);
    }
    if (buffer_index >= video_output_views_.size()) {
      if (error_detail != nullptr) {
        *error_detail = "Current DXGI back-buffer index is out of range.";
      }
      return nullptr;
    }

    auto& output_view = video_output_views_[buffer_index];
    if (output_view) {
      return output_view.Get();
    }
    ComPtr<ID3D11Texture2D> back_buffer;
    D3DCallTimer buffer_timer(this, "GetBuffer(video output)");
    HRESULT hr = swap_chain_->GetBuffer(
        buffer_index,
        __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(back_buffer.GetAddressOf()));
    buffer_timer.finish();
    if (FAILED(hr) || !back_buffer) {
      if (error_detail != nullptr) {
        *error_detail = QString("GetBuffer for video output failed: 0x%1")
                            .arg(static_cast<qulonglong>(hr), 0, 16);
      }
      release_output_resources();
      swap_chain3_.Reset();
      swap_chain_.Reset();
      return nullptr;
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC output_desc{};
    output_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    output_desc.Texture2D.MipSlice = 0;
    D3DCallTimer view_timer(this, "CreateVideoProcessorOutputView");
    hr = video_device_->CreateVideoProcessorOutputView(
        back_buffer.Get(), video_processor_enumerator_.Get(), &output_desc, &output_view);
    view_timer.finish();
    if (FAILED(hr) || !output_view) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateVideoProcessorOutputView failed: 0x%1")
                            .arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return nullptr;
    }
    return output_view.Get();
  }

  ID3D11VideoProcessorInputView* video_input_view(
      const redclaw::render::D3D11DecodedSurface& surface,
      QString* error_detail) {
    if (video_input_texture_.Get() != surface.texture) {
      video_input_views_.clear();
      video_input_texture_ = surface.texture;
      D3D11_TEXTURE2D_DESC texture_desc{};
      surface.texture->GetDesc(&texture_desc);
      video_input_views_.resize(texture_desc.ArraySize);
    }
    if (surface.array_slice >= video_input_views_.size()) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 decoded surface array slice is out of range.";
      }
      return nullptr;
    }

    auto& input_view = video_input_views_[surface.array_slice];
    if (!input_view) {
      D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input_desc{};
      input_desc.FourCC = 0;
      input_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
      input_desc.Texture2D.MipSlice = 0;
      input_desc.Texture2D.ArraySlice = surface.array_slice;
      D3DCallTimer view_timer(this, "CreateVideoProcessorInputView");
      const HRESULT hr = video_device_->CreateVideoProcessorInputView(
          surface.texture, video_processor_enumerator_.Get(), &input_desc, &input_view);
      view_timer.finish();
      if (FAILED(hr) || !input_view) {
        if (error_detail != nullptr) {
          *error_detail = QString("CreateVideoProcessorInputView failed: 0x%1")
                              .arg(static_cast<qulonglong>(hr), 0, 16);
        }
        return nullptr;
      }
    }
    return input_view.Get();
  }

  struct SharedInputSlot {
    void* handle = nullptr;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<ID3D11VideoProcessorInputView> view;
  };

  void clear_shared_input_views() {
    for (auto& slot : shared_input_slots_) slot.view.Reset();
  }

  // Opens (once per bridge generation and slot) the decode device's shared
  // texture on this device.
  SharedInputSlot* shared_input_slot(const redclaw::render::D3D11DecodedSurface& surface, QString* error_detail) {
    if (surface.shared_slot >= shared_input_slots_.size()) {
      if (error_detail != nullptr) *error_detail = "D3D11 shared surface slot is out of range.";
      return nullptr;
    }
    if (surface.shared_generation != shared_input_generation_) {
      shared_input_slots_ = {};
      shared_input_generation_ = surface.shared_generation;
    }
    auto& slot = shared_input_slots_[surface.shared_slot];
    if (slot.handle != surface.shared_handle || !slot.texture) {
      slot = {};
      D3DCallTimer open_timer(this, "OpenSharedResource");
      HRESULT hr = device_->OpenSharedResource(static_cast<HANDLE>(surface.shared_handle), __uuidof(ID3D11Texture2D),
          reinterpret_cast<void**>(slot.texture.GetAddressOf()));
      open_timer.finish();
      if (SUCCEEDED(hr)) hr = slot.texture.As(&slot.mutex);
      if (FAILED(hr) || !slot.texture || !slot.mutex) {
        slot = {};
        if (error_detail != nullptr) {
          *error_detail = QString("OpenSharedResource for decoded surface failed: 0x%1")
                              .arg(quint32(hr), 8, 16, QLatin1Char('0'));
        }
        return nullptr;
      }
      slot.handle = surface.shared_handle;
    }
    if (!slot.view) {
      D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input_desc{};
      input_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
      D3DCallTimer view_timer(this, "CreateVideoProcessorInputView(shared)");
      const HRESULT hr = video_device_->CreateVideoProcessorInputView(
          slot.texture.Get(), video_processor_enumerator_.Get(), &input_desc, &slot.view);
      view_timer.finish();
      if (FAILED(hr) || !slot.view) {
        if (error_detail != nullptr) {
          *error_detail = QString("CreateVideoProcessorInputView(shared) failed: 0x%1")
                              .arg(quint32(hr), 8, 16, QLatin1Char('0'));
        }
        return nullptr;
      }
    }
    return &slot;
  }

  bool redraw_last_picture() {
    if (!retained_surface_.d3d11_surface && !cpu_frame_.texture) return true;
    if (!ensure_swap_chain(nullptr) || !sync_swap_chain_size()) return false;
    if (retained_surface_.d3d11_surface) {
      if (present_d3d11_surface(retained_surface_, nullptr, true) != PresentOutcome::kPresented) return false;
      ++surface_redraws_;
    } else {
      if (render(cpu_frame_, nullptr, true) != PresentOutcome::kPresented) return false;
      ++cpu_redraws_;
    }
    return true;
  }

  PresentOutcome present_d3d11_surface(
      const DirectFrameData& frame,
      QString* error_detail,
      bool redraw = false,
      ID3D11Texture2D* overview = nullptr,
      QSize overview_size = {}) {
    GuiLatencyScope preparation(GuiStage::kPresentPrepare);
    const auto& surface = frame.d3d11_surface;
    const bool shared = surface && surface->shared_handle != nullptr;
    if (!surface || (!shared && (surface->device != device_.Get() || surface->texture == nullptr))) {
      if (error_detail != nullptr) {
        *error_detail = "D3D11 decoded surface belongs to a different or invalid device.";
      }
      return PresentOutcome::kFailed;
    }
    if (!ensure_video_processor(frame.width, frame.height, error_detail)) {
      return PresentOutcome::kFailed;
    }
    ComPtr<ID3D11VideoProcessorOutputView> preview_view;
    if (overview) {
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC desc{};
        desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(video_device_->CreateVideoProcessorOutputView(
                overview, video_processor_enumerator_.Get(), &desc, &preview_view))) {
            return PresentOutcome::kFailed;
        }
    }
    auto* output_view = overview ? preview_view.Get() : video_output_view(error_detail);
    if (output_view == nullptr) {
      return PresentOutcome::kFailed;
    }
    SharedInputSlot* shared_slot = shared ? shared_input_slot(*surface, error_detail) : nullptr;
    if (shared && shared_slot == nullptr) {
      return PresentOutcome::kFailed;
    }
    ID3D11Texture2D* input_texture = shared ? shared_slot->texture.Get() : surface->texture;
    ID3D11VideoProcessorInputView* input_view =
        shared ? shared_slot->view.Get() : video_input_view(*surface, error_detail);
    if (input_view == nullptr) {
      return PresentOutcome::kFailed;
    }

    const LONG source_x = static_cast<LONG>(frame.content_rect_x);
    const LONG source_y = static_cast<LONG>(frame.content_rect_y);
    const LONG source_width = static_cast<LONG>(frame.content_rect_width == 0
        ? frame.width : frame.content_rect_width);
    const LONG source_height = static_cast<LONG>(frame.content_rect_height == 0
        ? frame.height : frame.content_rect_height);
    const RECT source_rect{
        source_x, source_y, source_x + source_width, source_y + source_height};
    const QSize target_size = overview ? overview_size : video_output_size_;
    const int output_width = std::max(1, target_size.width());
    const int output_height = std::max(1, target_size.height());

    const double scale = std::min(
        static_cast<double>(output_width) / source_width,
        static_cast<double>(output_height) / source_height);
    const LONG destination_width = static_cast<LONG>(source_width * scale);
    const LONG destination_height = static_cast<LONG>(source_height * scale);
    const LONG destination_x = (output_width - destination_width) / 2;
    const LONG destination_y = (output_height - destination_height) / 2;
    const RECT destination_rect{
        destination_x,
        destination_y,
        destination_x + destination_width,
        destination_y + destination_height};
    const RECT output_rect{0, 0, output_width, output_height};

    D3DCallTimer rect_timer(this, "VideoProcessorSetRects");
    video_context_->VideoProcessorSetOutputTargetRect(video_processor_.Get(), TRUE, &output_rect);
    video_context_->VideoProcessorSetStreamSourceRect(video_processor_.Get(), 0, TRUE, &source_rect);
    video_context_->VideoProcessorSetStreamDestRect(video_processor_.Get(), 0, TRUE, &destination_rect);
    rect_timer.finish();

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view;
    if (shared) {
      // The decode thread holds a slot only while queuing its copy; never
      // wait for it on the GUI thread.
      D3DCallTimer acquire_timer(this, "IDXGIKeyedMutex::AcquireSync");
      const HRESULT acquire_hr = shared_slot->mutex->AcquireSync(0, 0);
      acquire_timer.finish();
      if (acquire_hr == static_cast<HRESULT>(WAIT_TIMEOUT)) {
        if (error_detail != nullptr) error_detail->clear();
        return PresentOutcome::kBusyDrop;
      }
      if (acquire_hr != S_OK) {
        if (error_detail != nullptr) {
          *error_detail = QString("IDXGIKeyedMutex::AcquireSync(present) failed: 0x%1")
                              .arg(quint32(acquire_hr), 8, 16, QLatin1Char('0'));
        }
        return PresentOutcome::kFailed;
      }
    }
    preparation.finish();
    GuiLatencyScope blit_timing(GuiStage::kVideoBlt);
    D3DCallTimer blit_timer(this, "VideoProcessorBlt");
    const HRESULT blit_hr = video_context_->VideoProcessorBlt(
        video_processor_.Get(), output_view, 0, 1, &stream);
    blit_timer.finish();
    blit_timing.finish();
    if (shared) (void)shared_slot->mutex->ReleaseSync(0);
    if (FAILED(blit_hr)) {
      D3D11_TEXTURE2D_DESC input_desc{};
      input_texture->GetDesc(&input_desc);
      UINT input_support = 0, output_support = 0;
      const HRESULT input_check = video_processor_enumerator_->CheckVideoProcessorFormat(input_desc.Format, &input_support);
      const HRESULT output_check = video_processor_enumerator_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &output_support);
      QString detail = QString("VideoProcessorBlt failed: 0x%1 visible=%2x%3 texture=%4x%5 format=%6 array=%7 slice=%8 bind=%9 mips=%10 samples=%11 source=(%12,%13,%14,%15) output=%16x%17 dest=(%18,%19,%20,%21) input_check=%22/%23 output_check=%24/%25")
          .arg(quint32(blit_hr), 8, 16, QLatin1Char('0')).arg(frame.width).arg(frame.height)
          .arg(input_desc.Width).arg(input_desc.Height).arg(input_desc.Format).arg(input_desc.ArraySize)
          .arg(surface->array_slice).arg(input_desc.BindFlags).arg(input_desc.MipLevels).arg(input_desc.SampleDesc.Count)
          .arg(source_rect.left).arg(source_rect.top).arg(source_rect.right).arg(source_rect.bottom)
          .arg(output_width).arg(output_height).arg(destination_rect.left).arg(destination_rect.top)
          .arg(destination_rect.right).arg(destination_rect.bottom).arg(quint32(input_check)).arg(input_support)
          .arg(quint32(output_check)).arg(output_support);
      ComPtr<ID3D11InfoQueue> messages;
      if (SUCCEEDED(device_.As(&messages))) {
        const auto count = messages->GetNumStoredMessagesAllowedByRetrievalFilter();
        for (UINT64 i = count > 16 ? count - 16 : 0; i < count; ++i) {
          SIZE_T bytes = 0;
          if (FAILED(messages->GetMessage(i, nullptr, &bytes)) || bytes > 8192) continue;
          std::vector<unsigned char> storage(bytes);
          auto* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
          if (SUCCEEDED(messages->GetMessage(i, message, &bytes)))
            detail += QString("\nD3D11 id=%1 %2").arg(message->ID).arg(QString::fromLatin1(message->pDescription).left(512));
        }
      }
      if (auto* probe = gui_latency_probe()) {
        probe->present_failure(detail);
        probe->record(GuiStage::kPresentFailure, 0);
      }
      if (error_detail != nullptr) {
        *error_detail = detail;
      }
      return PresentOutcome::kFailed;
    }

    if (overview) {
        return PresentOutcome::kPresented;
    }
    return present_swap_chain(redraw ? 0 : DXGI_PRESENT_DO_NOT_WAIT, error_detail, redraw);
  }

  PresentOutcome present_swap_chain(UINT flags, QString* error_detail, bool redraw) {
    GuiLatencyScope present_timing(GuiStage::kPresent);
    D3DCallTimer present_timer(this, "Present");
    const HRESULT present_hr = swap_chain_->Present(0, flags);
    present_timer.finish();
    const bool occluded = present_hr == DXGI_STATUS_OCCLUDED;
    if (occluded != presentation_gate_.occluded()) {
      log_diagnostic(QString("D3D11 presenter swap chain %1; presentation %2 and decode follow visibility")
          .arg(QString::fromLatin1(occluded ? "occluded" : "visible"),
               QString::fromLatin1(occluded ? "throttled" : "resumed")));
    }
    if (present_hr == S_OK || present_hr == DXGI_STATUS_OCCLUDED) {
      presentation_gate_.on_present_result(occluded, steady_now_ms());
      notify_if_presentation_resumed("present");
    }
    const auto outcome = classify_dxgi_present_result(present_hr);
    if (outcome == PresentOutcome::kBusyDrop) {
      if (error_detail != nullptr) {
        error_detail->clear();
      }
      return PresentOutcome::kBusyDrop;
    }
    if (outcome == PresentOutcome::kFailed) {
      const auto detail = QString("Present failed: 0x%1").arg(quint32(present_hr), 8, 16, QLatin1Char('0'));
      if (auto* probe = gui_latency_probe()) {
        probe->present_failure(detail);
        probe->record(GuiStage::kPresentFailure, 0);
      }
      if (error_detail != nullptr) {
        *error_detail = detail;
      }
      return PresentOutcome::kFailed;
    }
    if (redraw) if (auto* probe = gui_latency_probe()) probe->record(GuiStage::kRedraw, 0);
    return PresentOutcome::kPresented;
  }

  struct CpuPicture {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    quint32 width = 0;
    quint32 height = 0;
  };

  bool ensure_frame_texture(CpuPicture& frame, quint32 width, quint32 height, QString* error_detail) {
    if (frame.srv && frame.width == width && frame.height == height) {
      return true;
    }

    frame = {};
    D3D11_TEXTURE2D_DESC texture_desc{};
    texture_desc.Width = width;
    texture_desc.Height = height;
    texture_desc.MipLevels = 1;
    texture_desc.ArraySize = 1;
    texture_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    texture_desc.SampleDesc.Count = 1;
    texture_desc.Usage = D3D11_USAGE_DEFAULT;
    texture_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&texture_desc, nullptr, &frame.texture);
    if (FAILED(hr) || !frame.texture) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateTexture2D failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }
    hr = device_->CreateShaderResourceView(frame.texture.Get(), nullptr, &frame.srv);
    if (FAILED(hr) || !frame.srv) {
      if (error_detail != nullptr) {
        *error_detail = QString("CreateShaderResourceView failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
      }
      return false;
    }

    frame.width = width;
    frame.height = height;
    return true;
  }

  QSize current_phys_size() const {
    return QSize(qRound(width() * devicePixelRatioF()),
                 qRound(height() * devicePixelRatioF()));
  }

  // Drops every resource created on device_ so ensure_device() starts over.
  void release_device() {
    if (context_) release_output_resources();
    swap_chain3_.Reset();
    swap_chain_.Reset();
    swap_chain_phys_size_ = {};
    vertex_shader_.Reset();
    pixel_shader_.Reset();
    input_layout_.Reset();
    sampler_.Reset();
    vertex_buffer_.Reset();
    cpu_frame_ = pending_cpu_frame_ = {};
    redraw_pending_ = false;
    shared_input_slots_ = {};
    shared_input_generation_ = 0;
    video_context_.Reset();
    video_device_.Reset();
    if (context_) {
      context_->ClearState();
      context_->Flush();
    }
    context_.Reset();
    device_.Reset();
    retained_surface_ = {};
    frame_has_presented_ = false;
    video_source_width_ = 0;
    video_source_height_ = 0;
    adapter_description_.clear();
  }

  void release_output_resources() {
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    render_target_.Reset();
    video_processor_.Reset();
    video_processor_enumerator_.Reset();
    video_output_views_.clear();
    video_input_views_.clear();
    video_input_texture_.Reset();
    clear_shared_input_views();
    video_output_size_ = {};
  }

  bool sync_swap_chain_size(QString* error_detail = nullptr) {
    if (geometry_transaction_active_ || !swap_chain_ || !context_) {
      return swap_chain_ && render_target_;
    }

    const QSize phys = current_phys_size();
    if (phys.width() <= 0 || phys.height() <= 0 || phys == swap_chain_phys_size_) {
      return render_target_ || create_render_target(error_detail);
    }

    release_output_resources();

    D3DCallTimer resize_timer(this, "ResizeBuffers");
    const HRESULT resize_hr = swap_chain_->ResizeBuffers(
        0,
        static_cast<UINT>(phys.width()),
        static_cast<UINT>(phys.height()),
        DXGI_FORMAT_UNKNOWN,
        0);
    resize_timer.finish();
    // ResizeBuffers can fail while an outstanding back-buffer reference exists.
    // Restore the old buffer's target so subsequent CPU frames remain usable.
    if (create_render_target(error_detail)) {
      if (SUCCEEDED(resize_hr)) {
        ++swap_chain_resize_count_;
      }
      return true;
    }
    swap_chain3_.Reset();
    swap_chain_.Reset();
    return ensure_swap_chain(error_detail);
  }

  void update_vertices(const CpuPicture& frame, const QSize& size) {
    if (!vertex_buffer_ || frame.width == 0 || frame.height == 0 || width() <= 0 || height() <= 0) {
      return;
    }

    const int phys_w = size.width();
    const int phys_h = size.height();
    const float widget_aspect = static_cast<float>(phys_w) / static_cast<float>(phys_h);
    const float frame_aspect  = static_cast<float>(frame.width) / static_cast<float>(frame.height);
    float x = 1.0F;
    float y = 1.0F;
    if (frame_aspect > widget_aspect) {
      y = widget_aspect / frame_aspect;
    } else {
      x = frame_aspect / widget_aspect;
    }

    const Vertex vertices[] = {
        {-x, -y, 0.0F, 1.0F},
        {-x,  y, 0.0F, 0.0F},
        { x, -y, 1.0F, 1.0F},
        { x, -y, 1.0F, 1.0F},
        {-x,  y, 0.0F, 0.0F},
        { x,  y, 1.0F, 0.0F},
    };

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(vertex_buffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
      std::memcpy(mapped.pData, vertices, sizeof(vertices));
      context_->Unmap(vertex_buffer_.Get(), 0);
    }
  }

  void draw_texture(const CpuPicture& frame, ID3D11RenderTargetView* target, const QSize& size) {
    update_vertices(frame, size);
    context_->ClearRenderTargetView(target, desktop_theme::kCanvasClear.data());

    const int phys_w = size.width();
    const int phys_h = size.height();
    D3D11_VIEWPORT viewport{};
    viewport.Width    = static_cast<FLOAT>(std::max(1, phys_w));
    viewport.Height   = static_cast<FLOAT>(std::max(1, phys_h));
    viewport.MinDepth = 0.0F;
    viewport.MaxDepth = 1.0F;
    context_->RSSetViewports(1, &viewport);
    context_->OMSetRenderTargets(1, &target, nullptr);

    constexpr UINT stride = sizeof(Vertex);
    constexpr UINT offset = 0;
    context_->IASetInputLayout(input_layout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetVertexBuffers(0, 1, vertex_buffer_.GetAddressOf(), &stride, &offset);
    context_->VSSetShader(vertex_shader_.Get(), nullptr, 0);
    context_->PSSetShader(pixel_shader_.Get(), nullptr, 0);
    context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    context_->PSSetShaderResources(0, 1, frame.srv.GetAddressOf());
    D3DCallTimer draw_timer(this, "Draw");
    context_->Draw(6, 0);
    draw_timer.finish();

    ID3D11ShaderResourceView* null_srv = nullptr;
    context_->PSSetShaderResources(0, 1, &null_srv);
  }

  PresentOutcome render(const CpuPicture& frame, QString* error_detail, bool redraw = false) {
    if (!presentation_allowed()) return PresentOutcome::kBusyDrop;
    GuiLatencyScope preparation(GuiStage::kPresentPrepare);
    if (!context_ || !swap_chain_ || !render_target_ || !frame.srv) {
      if (error_detail) *error_detail = "CPU-transfer presentation resources are unavailable";
      return PresentOutcome::kFailed;
    }

    draw_texture(frame, render_target_.Get(),
        QSize(qRound(width() * devicePixelRatioF()), qRound(height() * devicePixelRatioF())));
    // Present(0, …): no vsync wait – frame delivery rate drives the refresh.
    preparation.finish();
    return present_swap_chain(0, error_detail, redraw);
  }

  bool frame_has_presented_ = false;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<IDXGISwapChain> swap_chain_;
  ComPtr<IDXGISwapChain3> swap_chain3_;
  ComPtr<ID3D11RenderTargetView> render_target_;
  ComPtr<ID3D11VertexShader> vertex_shader_;
  ComPtr<ID3D11PixelShader> pixel_shader_;
  ComPtr<ID3D11InputLayout> input_layout_;
  ComPtr<ID3D11SamplerState> sampler_;
  ComPtr<ID3D11Buffer> vertex_buffer_;
  CpuPicture cpu_frame_;
  CpuPicture pending_cpu_frame_;
  ComPtr<ID3D11VideoDevice> video_device_;
  ComPtr<ID3D11VideoContext> video_context_;
  ComPtr<ID3D11VideoProcessorEnumerator> video_processor_enumerator_;
  ComPtr<ID3D11VideoProcessor> video_processor_;
  std::vector<ComPtr<ID3D11VideoProcessorOutputView>> video_output_views_;
  ComPtr<ID3D11Texture2D> video_input_texture_;
  std::vector<ComPtr<ID3D11VideoProcessorInputView>> video_input_views_;
  quint32 video_source_width_ = 0;
  quint32 video_source_height_ = 0;
  QSize video_output_size_;
  DirectFrameData retained_surface_;
  std::uint64_t surface_redraws_ = 0;
  std::uint64_t cpu_redraws_ = 0;
  bool redraw_pending_ = false;
  bool geometry_transaction_active_ = false;
  std::uint64_t swap_chain_resize_count_ = 0;
  QSize last_phys_size_;
  QSize swap_chain_phys_size_;
  std::array<SharedInputSlot, redclaw::render::D3D11SharedSurfaceBridge::kSlotCount> shared_input_slots_;
  std::uint64_t shared_input_generation_ = 0;
  const PlaybackPresenter presenter_;
  redclaw::render::PresentationGate presentation_gate_;
  redclaw::render::SlowCallReporter slow_calls_;
  std::function<void(const QString&)> diagnostic_log_;
  std::function<void(bool, const QString&)> playback_state_changed_;
  QString last_notified_state_;
  QPointer<QWidget> watched_window_;
  std::string adapter_description_;
  std::string adapter_reason_;
  HPOWERNOTIFY display_power_notification_ = nullptr;
};

// Quick probe: create a D3D11 hardware device and immediately release it.
[[nodiscard]] static bool probe_d3d11_available() {
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL level{};
  const HRESULT hr = D3D11CreateDevice(
      nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
      nullptr, 0, D3D11_SDK_VERSION, &device, &level, &ctx);
  if (device != nullptr) { device->Release(); }
  if (ctx    != nullptr) { ctx->Release();    }
  return SUCCEEDED(hr);
}
}  // namespace
PlaybackWidgetResult try_create_d3d11_playback_renderer(QWidget* parent, PlaybackPresenter presenter) {
    if (!probe_d3d11_available()) return {};
    auto* widget = new D3D11PlaybackWidget(parent, presenter);
    return {widget, widget};
}
}  // namespace redclaw::ui
#endif
