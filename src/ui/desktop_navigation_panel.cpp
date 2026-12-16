#include "ui/desktop_navigation_panel.h"
#include "redclaw/protocol/capture_region_control.h"

#include <QButtonGroup>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QToolButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

namespace redclaw::ui {
namespace {

constexpr qreal kHandleRadius = 10.0;
constexpr qreal kVerticalHandleMargin = 12.0;

QString ready_navigation_text(std::size_t count) {
  return count == 1 ? QString::fromUtf8("1 个显示器 · 拖动预览调整范围")
      : QString::fromUtf8("%1 个显示器 · 点击上方切换").arg(count);
}

QIcon display_icon(const redclaw::protocol::DesktopDisplayV1& display) {
  QPixmap image(32, 24); image.fill(Qt::transparent);
  QPainter painter(&image); painter.setRenderHint(QPainter::Antialiasing);
  const bool portrait = display.pixel_height > display.pixel_width;
  const QRect screen = portrait ? QRect(10, 1, 12, 18) : QRect(2, 3, 28, 16);
  painter.setPen(QPen(QColor(125, 211, 252), 2)); painter.setBrush(QColor(19, 43, 66));
  painter.drawRoundedRect(screen, 3, 3);
  painter.setPen(QPen(QColor(125, 211, 252), 2));
  painter.drawLine(16, screen.bottom() + 1, 16, 22); painter.drawLine(11, 23, 21, 23);
  return QIcon(image);
}

struct DisplayMemory {
  QRectF region{0.0, 0.0, 1.0, 1.0};
  QRectF confirmed_region{0.0, 0.0, 1.0, 1.0};
  QImage thumbnail;
  std::uint64_t thumbnail_revision = 0;
};

QRectF clamp_region(QRectF region, qreal min_width, qreal min_height) {
  region = region.normalized();
  region.setWidth(std::clamp(region.width(), min_width, 1.0));
  region.setHeight(std::clamp(region.height(), min_height, 1.0));
  region.moveLeft(std::clamp(region.left(), 0.0, 1.0 - region.width()));
  region.moveTop(std::clamp(region.top(), 0.0, 1.0 - region.height()));
  return region;
}

}  // namespace

class NavigationSelectionWidget final : public QWidget {
 public:
  explicit NavigationSelectionWidget(DesktopNavigationPanel* panel)
      : QWidget(panel), panel_(panel) {
    setMinimumHeight(150);
    setObjectName("desktopNavigationSelection");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
  }

  void set_display(QString id, QSize source_size) {
    display_id_ = std::move(id);
    source_size_ = source_size;
    if (!memories_.contains(display_id_)) {
      memories_.insert(display_id_, DisplayMemory{});
    }
    update();
  }

  void set_thumbnail(const QString& id, const QImage& image, std::uint64_t revision) {
    auto& memory = memories_[id];
    if (revision <= memory.thumbnail_revision || image.isNull()) {
      return;
    }
    memory.thumbnail = image.copy();
    memory.thumbnail_revision = revision;
    if (id == display_id_) {
      update();
    }
  }

    void set_local_thumbnail(QImage image) {
        memories_[display_id_].thumbnail = std::move(image);
        update();
    }

#ifndef NDEBUG
    void select_test_region() {
        memories_[display_id_].region = QRectF(.25, .25, .50, .50);
    }
#endif

  void reset_session() {
    if (dragging_) releaseMouse();
    dragging_ = false;
    drag_mode_ = DragMode::kNone;
    for (auto& memory : memories_) {
      memory.thumbnail = {};
      memory.thumbnail_revision = 0;
      memory.region = memory.confirmed_region;
    }
    update();
  }

  [[nodiscard]] QRectF region() const {
    return memories_.value(display_id_).region;
  }

  [[nodiscard]] QJsonObject thumbnail_snapshot() const {
    const auto memory = memories_.value(display_id_);
    return {{"thumbnail_revision", qint64(memory.thumbnail_revision)},
            {"thumbnail_width", memory.thumbnail.width()},
            {"thumbnail_height", memory.thumbnail.height()}};
  }

  void set_confirmed_region(const QRectF& region) {
    auto& memory = memories_[display_id_];
    memory.region = region;
    memory.confirmed_region = region;
    update();
  }

  void rollback() {
    auto& memory = memories_[display_id_];
    memory.region = memory.confirmed_region;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(4, 10, 25));
    const auto memory = memories_.value(display_id_);
    if (memory.thumbnail.isNull()) {
      painter.setPen(QColor(148, 163, 184));
      painter.drawText(rect(), Qt::AlignCenter, QString::fromUtf8("正在等待桌面预览…"));
      return;
    }
    const QRectF content = content_rect(memory.thumbnail.size());
    painter.drawImage(content, memory.thumbnail);
    painter.setPen(QPen(QColor(56, 189, 248), 2.0));
    painter.setBrush(QColor(14, 165, 233, 38));
    const QRectF selection = normalized_to_widget(memory.region, content);
    painter.drawRect(selection);
    painter.setBrush(QColor(224, 242, 254));
    for (const QPointF& point : handle_points(selection)) {
      painter.drawRect(QRectF(point.x() - 3, point.y() - 3, 6, 6));
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || display_id_.isEmpty()) {
      return;
    }
    const auto memory = memories_.value(display_id_);
    if (memory.thumbnail.isNull()) {
      return;
    }
    setFocus(Qt::MouseFocusReason);
    drag_content_rect_ = content_rect(memory.thumbnail.size());
    if (!drag_content_rect_.contains(event->position())) {
      return;
    }
    drag_start_ = widget_to_normalized(event->position(), drag_content_rect_);
    drag_region_ = memory.region;
    drag_mode_ = hit_test(event->position(), normalized_to_widget(drag_region_, drag_content_rect_));
    dragging_ = drag_mode_ != DragMode::kNone;
    if (dragging_) {
      grabMouse();
    }
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if (!dragging_) {
      return;
    }
    const QPointF current = widget_to_normalized(event->position(), drag_content_rect_);
    const QPointF delta = current - drag_start_;
    QRectF next = drag_region_;
    if (drag_mode_ == DragMode::kMove) {
      next.moveTopLeft(drag_region_.topLeft() + delta);
    } else {
      if (has_left(drag_mode_)) next.setLeft(drag_region_.left() + delta.x());
      if (has_right(drag_mode_)) next.setRight(drag_region_.right() + delta.x());
      if (has_top(drag_mode_)) next.setTop(drag_region_.top() + delta.y());
      if (has_bottom(drag_mode_)) next.setBottom(drag_region_.bottom() + delta.y());
    }
    const qreal min_width = source_size_.width() > 0
        ? std::min(1.0, 64.0 / source_size_.width()) : 1.0;
    const qreal min_height = source_size_.height() > 0
        ? std::min(1.0, 64.0 / source_size_.height()) : 1.0;
    memories_[display_id_].region = clamp_region(next, min_width, min_height);
    update();
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || !dragging_) {
      return;
    }
    dragging_ = false;
    drag_mode_ = DragMode::kNone;
    releaseMouse();
    panel_->commit_current_selection();
  }

 private:
  enum class DragMode {
    kNone, kMove, kLeft, kRight, kTop, kBottom,
    kTopLeft, kTopRight, kBottomLeft, kBottomRight,
  };

  [[nodiscard]] QRectF content_rect(const QSize& image_size) const {
    if (image_size.isEmpty()) return {};
    QRectF bounds(rect());
    bounds.adjust(0.0, kVerticalHandleMargin, 0.0, -kVerticalHandleMargin);
    if (bounds.isEmpty()) return {};
    QSizeF scaled = image_size;
    scaled.scale(bounds.size(), Qt::KeepAspectRatio);
    return QRectF(
        bounds.left() + (bounds.width() - scaled.width()) / 2.0,
        bounds.top() + (bounds.height() - scaled.height()) / 2.0,
        scaled.width(), scaled.height());
  }

  static QRectF normalized_to_widget(const QRectF& region, const QRectF& content) {
    return QRectF(
        content.left() + region.left() * content.width(),
        content.top() + region.top() * content.height(),
        region.width() * content.width(),
        region.height() * content.height());
  }

  static QPointF widget_to_normalized(const QPointF& point, const QRectF& content) {
    return QPointF(
        std::clamp((point.x() - content.left()) / content.width(), 0.0, 1.0),
        std::clamp((point.y() - content.top()) / content.height(), 0.0, 1.0));
  }

  static std::array<QPointF, 8> handle_points(const QRectF& rect) {
    return {rect.topLeft(), QPointF(rect.center().x(), rect.top()), rect.topRight(),
            QPointF(rect.right(), rect.center().y()), rect.bottomRight(),
            QPointF(rect.center().x(), rect.bottom()), rect.bottomLeft(),
            QPointF(rect.left(), rect.center().y())};
  }

  static DragMode hit_test(const QPointF& point, const QRectF& rect) {
    const auto points = handle_points(rect);
    const std::array<DragMode, 8> modes = {
        DragMode::kTopLeft, DragMode::kTop, DragMode::kTopRight,
        DragMode::kRight, DragMode::kBottomRight, DragMode::kBottom,
        DragMode::kBottomLeft, DragMode::kLeft};
    for (std::size_t index = 0; index < points.size(); ++index) {
      if (QLineF(point, points[index]).length() <= kHandleRadius) {
        return modes[index];
      }
    }
    return rect.contains(point) ? DragMode::kMove : DragMode::kNone;
  }

  static bool has_left(DragMode mode) {
    return mode == DragMode::kLeft || mode == DragMode::kTopLeft
        || mode == DragMode::kBottomLeft;
  }
  static bool has_right(DragMode mode) {
    return mode == DragMode::kRight || mode == DragMode::kTopRight
        || mode == DragMode::kBottomRight;
  }
  static bool has_top(DragMode mode) {
    return mode == DragMode::kTop || mode == DragMode::kTopLeft
        || mode == DragMode::kTopRight;
  }
  static bool has_bottom(DragMode mode) {
    return mode == DragMode::kBottom || mode == DragMode::kBottomLeft
        || mode == DragMode::kBottomRight;
  }

  DesktopNavigationPanel* panel_ = nullptr;
  QHash<QString, DisplayMemory> memories_;
  QString display_id_;
  QSize source_size_;
  bool dragging_ = false;
  DragMode drag_mode_ = DragMode::kNone;
  QPointF drag_start_;
  QRectF drag_region_;
  QRectF drag_content_rect_;
};

DesktopNavigationPanel::DesktopNavigationPanel(QWidget* parent)
    : QWidget(parent) {
  setObjectName("desktopNavigationPanel");
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);
  display_buttons_ = new QButtonGroup(this);
  display_buttons_->setExclusive(true);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setFixedHeight(48);
  display_picker_ = new QWidget(scroll);
  display_picker_->setObjectName("desktopDisplayPicker");
  display_layout_ = new QHBoxLayout(display_picker_);
  display_layout_->setContentsMargins(0, 0, 0, 0); display_layout_->setSpacing(6);
  display_layout_->setAlignment(Qt::AlignTop);
  scroll->setWidget(display_picker_);
  resolution_label_ = new QLabel(QString::fromUtf8("等待对端显示器信息"), this);
  resolution_label_->setStyleSheet("color: #94a3b8;");
  status_label_ = new QLabel(QString::fromUtf8("等待连接"), this);
  status_label_->setObjectName("desktopNavigationStatus");
  status_label_->setStyleSheet("color: #94a3b8;");
  selection_widget_ = new NavigationSelectionWidget(this);
  layout->addWidget(scroll);
  layout->addWidget(resolution_label_);
  layout->addWidget(selection_widget_, 1);
  layout->addWidget(status_label_);
  selection_widget_->setToolTip(QString::fromUtf8("拖动预览中的边框可调整显示范围"));
  connect(display_buttons_, &QButtonGroup::idClicked,
          this, [this](int index) {
            const bool already_applied = confirmed_by_host_ && selected_display_id() == confirmed_display_id_;
            if (index == selected_display_index_ && (pending_region_revision_ != 0 || already_applied)) return;
            select_display(index, true);
          });
  update_display_buttons();
}

void DesktopNavigationPanel::set_region_request_callback(
    RegionRequestCallback callback) {
  request_callback_ = std::move(callback);
}

void DesktopNavigationPanel::set_display_catalog(
    const std::vector<redclaw::protocol::DesktopDisplayV1>& displays,
    std::uint64_t catalog_revision, std::uint32_t command_version) {
  if (catalog_revision == 0 || catalog_revision < catalog_revision_ || displays.empty()) {
    return;
  }
  const QString prior = selected_display_id();
  catalog_revision_ = catalog_revision;
  command_version_ = (std::min)(command_version, redclaw::protocol::kCaptureRegionCommandVersion);
  displays_ = displays;
  for (auto* button : display_buttons_->buttons()) {
    display_buttons_->removeButton(button); delete button;
  }
  int selected = 0;
  for (std::size_t index = 0; index < displays_.size(); ++index) {
    const auto& display = displays_[index];
    const QString id = QString::fromStdString(display.display_id);
    auto* button = new QToolButton(display_picker_);
    button->setObjectName(QString("desktopDisplay%1").arg(index));
    button->setCheckable(true); button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setIcon(display_icon(display)); button->setIconSize(QSize(24, 18));
    button->setFixedHeight(32);
    const QString name = QString::fromUtf8("显示器 %1%2").arg(index + 1).arg(display.primary ? QString::fromUtf8(" · 主屏") : QString{});
    const QString resolution = QString::fromUtf8("%1 × %2").arg(display.pixel_width).arg(display.pixel_height);
    button->setText(name);
    button->setAccessibleName(name + ' ' + resolution);
    button->setToolTip(name + QString::fromUtf8("\n%1 · %2").arg(resolution,
        display.pixel_height > display.pixel_width ? QString::fromUtf8("纵向") : QString::fromUtf8("横向")));
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    button->setStyleSheet(R"(
      QToolButton { background: #0b1728; color: #cbd5e1; border: 1px solid #334155; border-radius: 8px; padding: 6px; }
      QToolButton:hover { background: #142c43; border-color: #7dd3fc; }
      QToolButton:checked { background: #14354c; border: 2px solid #38bdf8; padding: 5px; color: #f0f9ff; }
      QToolButton:focus { border-color: #f8fafc; }
      QToolButton:disabled { color: #64748b; border-color: #243244; background: #0f172a; }
    )");
    display_buttons_->addButton(button, static_cast<int>(index));
    display_layout_->addWidget(button);
    if (id == prior || (prior.isEmpty() && display.primary)) {
      selected = static_cast<int>(index);
    }
  }
  select_display(selected, false);
  if (confirmed_display_id_.isEmpty()
      || std::none_of(displays_.begin(), displays_.end(), [this](const auto& display) {
           return QString::fromStdString(display.display_id) == confirmed_display_id_;
         })) {
    confirmed_display_id_ = selected_display_id();
    confirmed_by_host_ = false;
  }
  update_display_buttons();
  status_label_->setText(transport_available_ ? ready_navigation_text(displays_.size()) : QString::fromUtf8("等待导航通道"));
}

void DesktopNavigationPanel::observe_preview_source(
    const redclaw::protocol::StreamControlMessageV1& catalog) {
    if (catalog.display_catalog_revision != catalog_revision_ || pending_region_revision_
        || catalog.capture_region_revision < preview_region_) {
        return;
    }
    preview_supported_ = catalog.navigation_preview_version == 1;
    if (!preview_supported_) {
        return;
    }
    const auto id = QString::fromStdString(catalog.display_id);
    const auto found = std::find_if(displays_.begin(), displays_.end(), [&](const auto& display) {
        return QString::fromStdString(display.display_id) == id;
    });
    if (found == displays_.end() || !catalog.capture_region_revision
        || catalog.region_left >= catalog.region_right || catalog.region_top >= catalog.region_bottom) {
        full_display_ = false;
        return;
    }
    select_display(static_cast<int>(found - displays_.begin()), false);
    confirmed_display_id_ = id;
    confirmed_by_host_ = true;
    preview_region_ = catalog.capture_region_revision;
    full_display_ = !catalog.region_left && !catalog.region_top
        && catalog.region_right == 65535 && catalog.region_bottom == 65535;
    selection_widget_->set_confirmed_region(QRectF(
        catalog.region_left / 65535., catalog.region_top / 65535.,
        (catalog.region_right - catalog.region_left) / 65535.,
        (catalog.region_bottom - catalog.region_top) / 65535.));
    sampled_id_ = 0;
    observe_capture_region_revision(preview_region_);
}

void DesktopNavigationPanel::presented(std::uint64_t frame_id, std::uint64_t region_revision) {
    presented_id_ = frame_id;
    presented_region_ = region_revision;
}

bool DesktopNavigationPanel::overview_visible() const {
    return transport_available_ && isVisible() && !window()->isMinimized();
}

bool DesktopNavigationPanel::local_preview_due(qint64 now_ms) const {
    return preview_supported_ && full_display_ && overview_visible()
        && confirmed_display_id_ == selected_display_id() && !pending_region_revision_
        && preview_region_ && presented_region_ == preview_region_
        && presented_id_ && sampled_id_ != presented_id_
        && (!sampled_id_ || now_ms - sampled_at_ms_ >= 1000);
}

void DesktopNavigationPanel::publish_local_preview(QImage image, qint64 now_ms) {
    if (image.isNull() || !local_preview_due(now_ms)) {
        return;
    }
    sampled_id_ = presented_id_;
    sampled_at_ms_ = now_ms;
    selection_widget_->set_local_thumbnail(std::move(image));
}

#ifndef NDEBUG
void DesktopNavigationPanel::request_test_region() {
    selection_widget_->select_test_region();
    commit_current_selection();
}
#endif

void DesktopNavigationPanel::set_thumbnail(
    const std::string& display_id,
    const QImage& thumbnail,
    std::uint64_t thumbnail_revision) {
    if (preview_supported_ && (full_display_ || !overview_visible()
        || QString::fromStdString(display_id) != confirmed_display_id_)) {
        return;
    }
  selection_widget_->set_thumbnail(
      QString::fromStdString(display_id), thumbnail, thumbnail_revision);
}

void DesktopNavigationPanel::observe_capture_region_revision(std::uint64_t revision) {
  if (command_version_ != 0 || revision == 0) return;
  next_region_revision_ = (std::max)(next_region_revision_, revision + 1);
}

void DesktopNavigationPanel::apply_region_applied(
    const redclaw::protocol::StreamControlMessageV1& message) {
  // The Host can retain a newer region when this Controller reconnects.
  // Observe its revision even when the acknowledgement concerns another display.
  observe_capture_region_revision(message.capture_region_revision);
  if (pending_region_revision_ == 0
      || redclaw::protocol::capture_region_request_token(message) != pending_region_revision_
      || QString::fromStdString(message.display_id) != selected_display_id()) {
    return;
  }
  const QRectF confirmed(
      static_cast<qreal>(message.region_left) / 65535.0,
      static_cast<qreal>(message.region_top) / 65535.0,
      static_cast<qreal>(message.region_right - message.region_left) / 65535.0,
      static_cast<qreal>(message.region_bottom - message.region_top) / 65535.0);
    preview_region_ = message.capture_region_revision;
    full_display_ = !message.region_left && !message.region_top
        && message.region_right == 65535 && message.region_bottom == 65535;
    sampled_id_ = 0;
  selection_widget_->set_confirmed_region(confirmed);
  confirmed_display_id_ = QString::fromStdString(message.display_id);
  confirmed_by_host_ = true;
  pending_region_revision_ = 0;
  status_label_->setText(QString::fromUtf8("显示范围已更新"));
}

void DesktopNavigationPanel::apply_region_rejected(
    const redclaw::protocol::StreamControlMessageV1& message) {
  if (pending_region_revision_ == 0
      || redclaw::protocol::capture_region_request_token(message) != pending_region_revision_) return;
  selection_widget_->rollback();
  pending_region_revision_ = 0;
  restore_confirmed_display();
  status_label_->setText(QString::fromUtf8("切换未完成，已恢复原显示器"));
}

void DesktopNavigationPanel::set_transport_available(bool available) {
  if (!available) {
    // Revisions belong to the Host session and restart after a Host replacement.
    catalog_revision_ = 0;
    command_version_ = 0;
    pending_region_revision_ = 0;
    next_region_revision_ = 2;
    confirmed_by_host_ = false;
    preview_supported_ = false;
    full_display_ = false;
    preview_region_ = 0;
    presented_region_ = 0;
    sampled_id_ = 0;
    presented_id_ = 0;
    selection_widget_->reset_session();
  }
  transport_available_ = available;
  update_display_buttons();
  status_label_->setText(available ? ready_navigation_text(displays_.size()) : QString::fromUtf8("等待导航通道"));
}

void DesktopNavigationPanel::set_workspace_blocked(bool blocked) {
  workspace_blocked_ = blocked;
  update_display_buttons();
}

QString DesktopNavigationPanel::selected_display_id() const {
  const auto* display = current_display();
  return display ? QString::fromStdString(display->display_id) : QString{};
}

QString DesktopNavigationPanel::confirmed_display_id() const {
  return confirmed_display_id_;
}

QRectF DesktopNavigationPanel::selected_normalized_region() const {
  return selection_widget_->region();
}

std::uint64_t DesktopNavigationPanel::pending_region_revision() const {
  return pending_region_revision_;
}

QJsonObject DesktopNavigationPanel::diagnostic_snapshot() const {
  auto snapshot = selection_widget_->thumbnail_snapshot();
  snapshot.insert("version", 1);
    snapshot.insert("local_preview_frame", qint64(sampled_id_));
    snapshot.insert("preview_capability", preview_supported_);
    snapshot.insert("full_display", full_display_);
  snapshot.insert("display_id", selected_display_id());
  snapshot.insert("catalog_revision", qint64(catalog_revision_));
  snapshot.insert("capture_region_command_version", int(command_version_));
  snapshot.insert("transport_available", transport_available_);
  snapshot.insert("confirmed_display_id", confirmed_display_id_);
  snapshot.insert("host_confirmation_known", confirmed_by_host_);
  snapshot.insert("display_count", int(displays_.size()));
  snapshot.insert("workspace_blocked", workspace_blocked_);
  snapshot.insert("next_region_revision", qint64(next_region_revision_));
  snapshot.insert("pending_region_revision", qint64(pending_region_revision_));
  snapshot.insert("status", status_label_->text());
  return snapshot;
}

void DesktopNavigationPanel::select_display(int index, bool submit) {
  if (index < 0 || index >= static_cast<int>(displays_.size())) return;
  selected_display_index_ = index;
  display_buttons_->button(index)->setChecked(true);
  const auto& display = displays_[static_cast<std::size_t>(index)];
  selection_widget_->set_display(
      QString::fromStdString(display.display_id),
      QSize(static_cast<int>(display.pixel_width), static_cast<int>(display.pixel_height)));
  update_display_text();
  if (submit) commit_current_selection();
}

void DesktopNavigationPanel::commit_current_selection() {
  if (!transport_available_ || workspace_blocked_ || !request_callback_ || current_display() == nullptr) {
    return;
  }
  const QRectF region = selection_widget_->region();
  const auto to_bound = [](qreal value) {
    return static_cast<std::uint16_t>(
        std::clamp(std::llround(value * 65535.0), 0LL, 65535LL));
  };
  const std::uint64_t revision = next_region_revision_++;
  pending_region_revision_ = revision;
  status_label_->setText(QString::fromUtf8("正在切换…"));
  if (request_callback_(
      selected_display_id().toStdString(),
      to_bound(region.left()),
      to_bound(region.top()),
      to_bound(region.right()),
      to_bound(region.bottom()),
      revision)) {
    return;
  }
  selection_widget_->rollback();
  pending_region_revision_ = 0;
  restore_confirmed_display();
  status_label_->setText(QString::fromUtf8("切换请求未发送，已恢复原显示器"));
}

void DesktopNavigationPanel::restore_confirmed_display() {
  for (std::size_t index = 0; index < displays_.size(); ++index) {
    if (QString::fromStdString(displays_[index].display_id) == confirmed_display_id_) {
      select_display(static_cast<int>(index), false); return;
    }
  }
}

void DesktopNavigationPanel::update_display_buttons() {
  const bool enabled = transport_available_ && !workspace_blocked_ && !displays_.empty();
  display_picker_->setEnabled(enabled);
  selection_widget_->setEnabled(enabled);
}

void DesktopNavigationPanel::update_display_text() {
  const auto* display = current_display();
  if (display == nullptr) {
    resolution_label_->setText(QString::fromUtf8("等待对端显示器信息"));
    return;
  }
  resolution_label_->setText(QString::fromUtf8("显示器 %1 · %2 × %3 · %4")
      .arg(selected_display_index_ + 1).arg(display->pixel_width).arg(display->pixel_height)
      .arg(display->pixel_height > display->pixel_width ? QString::fromUtf8("纵向") : QString::fromUtf8("横向")));
}

const redclaw::protocol::DesktopDisplayV1* DesktopNavigationPanel::current_display() const {
  const int index = selected_display_index_;
  if (index < 0 || index >= static_cast<int>(displays_.size())) return nullptr;
  return &displays_[static_cast<std::size_t>(index)];
}

}  // namespace redclaw::ui
