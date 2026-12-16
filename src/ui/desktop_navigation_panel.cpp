#include "ui/desktop_navigation_panel.h"
#include "redclaw/protocol/capture_region_control.h"

#include <QButtonGroup>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace redclaw::ui {
namespace {

QString ready_navigation_text(std::size_t count) {
  return count == 1 ? QString::fromUtf8("1 个显示器 · 完整桌面")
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
  QImage thumbnail;
  std::uint64_t thumbnail_revision = 0;
};

}  // namespace

class NavigationPreviewWidget final : public QWidget {
public:
    explicit NavigationPreviewWidget(QWidget* parent)
        : QWidget(parent) {
        setMinimumHeight(150);
        setObjectName("desktopNavigationSelection");
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void set_display(QString id) {
        display_id_ = std::move(id);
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

    void reset_session() {
        memories_.clear();
        update();
    }

  [[nodiscard]] QJsonObject thumbnail_snapshot() const {
    const auto memory = memories_.value(display_id_);
    return {{"thumbnail_revision", qint64(memory.thumbnail_revision)},
            {"thumbnail_width", memory.thumbnail.width()},
            {"thumbnail_height", memory.thumbnail.height()}};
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
    const QSize scaled = memory.thumbnail.size().scaled(size(), Qt::KeepAspectRatio);
    QRect content(QPoint(), scaled);
    content.moveCenter(rect().center());
    painter.drawImage(content, memory.thumbnail);
  }

private:
    QHash<QString, DisplayMemory> memories_;
    QString display_id_;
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
  preview_widget_ = new NavigationPreviewWidget(this);
  layout->addWidget(scroll);
  layout->addWidget(resolution_label_);
  layout->addWidget(preview_widget_, 1);
  layout->addWidget(status_label_);
  preview_widget_->setToolTip(QString::fromUtf8("当前显示器的完整桌面预览"));
  connect(display_buttons_, &QButtonGroup::idClicked,
          this, [this](int index) {
            const bool already_applied = confirmed_by_host_ && selected_display_id() == confirmed_display_id_
                && (!preview_supported_ || full_display_);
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
    full_display_ = redclaw::protocol::is_full_display(catalog);
    if (!full_display_) {
        // A previous Host may retain a partial view on reconnect. Only an
        // explicit display choice may extend that view to the entire desktop.
        status_label_->setText(QString::fromUtf8("对端仍在显示局部画面，点击显示器可切换到完整桌面"));
    }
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
    preview_widget_->set_local_thumbnail(std::move(image));
}

void DesktopNavigationPanel::set_thumbnail(
    const std::string& display_id,
    const QImage& thumbnail,
    std::uint64_t thumbnail_revision) {
    if (preview_supported_) {
        return;
    }
  preview_widget_->set_thumbnail(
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
    preview_region_ = message.capture_region_revision;
    full_display_ = redclaw::protocol::is_full_display(message);
    sampled_id_ = 0;
  confirmed_display_id_ = QString::fromStdString(message.display_id);
  confirmed_by_host_ = true;
  pending_region_revision_ = 0;
  status_label_->setText(QString::fromUtf8("显示器已切换"));
}

void DesktopNavigationPanel::apply_region_rejected(
    const redclaw::protocol::StreamControlMessageV1& message) {
  if (pending_region_revision_ == 0
      || redclaw::protocol::capture_region_request_token(message) != pending_region_revision_) return;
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
    preview_widget_->reset_session();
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

std::uint64_t DesktopNavigationPanel::pending_region_revision() const {
  return pending_region_revision_;
}

QJsonObject DesktopNavigationPanel::diagnostic_snapshot() const {
  auto snapshot = preview_widget_->thumbnail_snapshot();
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
  preview_widget_->set_display(QString::fromStdString(display.display_id));
  update_display_text();
  if (submit) commit_current_selection();
}

void DesktopNavigationPanel::commit_current_selection() {
  if (!transport_available_ || workspace_blocked_ || !request_callback_ || current_display() == nullptr) {
    return;
  }
  const std::uint64_t revision = next_region_revision_++;
  pending_region_revision_ = revision;
  status_label_->setText(QString::fromUtf8("正在切换…"));
  if (request_callback_(
      selected_display_id().toStdString(),
      0,
      0,
      65535,
      65535,
      revision)) {
    return;
  }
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
  preview_widget_->setEnabled(enabled);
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
