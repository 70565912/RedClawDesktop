#include "playback_backends.h"
#include "playback_visibility.h"
#include "ui/desktop_workspace_theme.h"
#include <QPainter>
#include <QPaintEvent>
namespace redclaw::ui {
namespace {
class QtPlaybackWidget final : public QWidget, public PlaybackCanvas {
 public:
  explicit QtPlaybackWidget(QWidget* parent = nullptr) : QWidget(parent) {
    desktop_theme::apply_canvas_palette(this);
    setMinimumSize(320, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAutoFillBackground(false);
  }

  void set_playback_state_callback(std::function<void(bool, const QString&)> callback) override {
    if (!visibility_) visibility_ = new PlaybackVisibility(this);
    visibility_->set_callback(std::move(callback));
  }

  [[nodiscard]] QString backend_name() const override { return "qt"; }

  void clear_frame() override {
    cancel_pending_draw();
    current_image_ = QImage();
    update();
  }

    QImage navigation_preview() override {
        return current_image_.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

  PresentOutcome present_frame(const DirectFrameData& frame, QString* error_detail) override {
    if (frame.width == 0 || frame.height == 0 || frame.pixels.empty()) {
      if (error_detail != nullptr) {
        *error_detail = "Qt renderer: empty frame data";
      }
      return PresentOutcome::kFailed;
    }
    const QImage full_image(
        frame.pixels.data(),
        static_cast<int>(frame.width),
        static_cast<int>(frame.height),
        static_cast<int>(frame.row_pitch),
        QImage::Format_RGB32);
    const int content_width = static_cast<int>(frame.content_rect_width == 0
        ? frame.width : frame.content_rect_width);
    const int content_height = static_cast<int>(frame.content_rect_height == 0
        ? frame.height : frame.content_rect_height);
    current_image_ = full_image.copy(
        static_cast<int>(frame.content_rect_x),
        static_cast<int>(frame.content_rect_y),
        content_width,
        content_height);
    cancel_pending_draw();
    if (current_image_.isNull()) return PresentOutcome::kFailed;
    update();
    return PresentOutcome::kDeferred;
  }

  PresentOutcome present_image(const QImage& image, QString* error_detail) override {
    if (image.isNull()) {
      if (error_detail != nullptr) {
        *error_detail = "Qt renderer: null image";
      }
      return PresentOutcome::kFailed;
    }
    cancel_pending_draw();
    current_image_ = image;
    update();
    return PresentOutcome::kDeferred;
  }

 protected:
  void paintEvent(QPaintEvent* event) override {
    QPainter p(this);
    p.fillRect(rect(), QColor(desktop_theme::kCanvas));
    if (!current_image_.isNull()) {
      const QSize img_size = current_image_.size().scaled(
          size(), Qt::KeepAspectRatio);
      const QRect dst(
          (width()  - img_size.width())  / 2,
          (height() - img_size.height()) / 2,
          img_size.width(), img_size.height());
      if (p.isActive() && event->region().intersects(dst)) {
        p.drawImage(dst, current_image_);
        if (p.end()) finish_draw();
      }
    } else desktop_theme::paint_waiting_desktop(p, rect());
  }

 private:
  PlaybackVisibility* visibility_ = nullptr;
  QImage current_image_;
};
}  // namespace
PlaybackWidgetResult create_qt_playback_renderer(QWidget* parent) {
    auto* widget = new QtPlaybackWidget(parent);
    return {widget, widget};
}
}  // namespace redclaw::ui
