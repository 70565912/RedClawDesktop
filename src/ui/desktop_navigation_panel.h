#pragma once

#include "redclaw/protocol/stream_control_protocol.h"

#include <QImage>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QResizeEvent;

namespace redclaw::ui {

class NavigationSelectionWidget;

class DesktopNavigationPanel final : public QWidget {
 public:
  using RegionRequestCallback = std::function<bool(
      const std::string& display_id,
      std::uint16_t left,
      std::uint16_t top,
      std::uint16_t right,
      std::uint16_t bottom,
      std::uint64_t revision)>;

  explicit DesktopNavigationPanel(QWidget* parent = nullptr);

  void set_region_request_callback(RegionRequestCallback callback);
  void set_display_catalog(
      const std::vector<redclaw::protocol::DesktopDisplayV1>& displays,
      std::uint64_t catalog_revision,
      std::uint32_t command_version = 0);
  [[nodiscard]] std::uint32_t capture_region_command_version() const { return command_version_; }
  void set_thumbnail(
      const std::string& display_id,
      const QImage& thumbnail,
      std::uint64_t thumbnail_revision);
    // GUI thread only. Sample the last successfully drawn picture only
    // when the Host has confirmed full coverage of this exact display.
    void observe_preview_source(const redclaw::protocol::StreamControlMessageV1& catalog);
    void presented(std::uint64_t frame_id, std::uint64_t region_revision);
    [[nodiscard]] bool local_preview_due(qint64 now_ms) const;
    void publish_local_preview(QImage preview, qint64 now_ms);
    [[nodiscard]] bool negotiated_preview() const { return preview_supported_; }
    [[nodiscard]] bool overview_visible() const;
#ifndef NDEBUG
    void request_test_region();
#endif
  void observe_capture_region_revision(std::uint64_t revision);
  void apply_region_applied(
      const redclaw::protocol::StreamControlMessageV1& message);
  void apply_region_rejected(
      const redclaw::protocol::StreamControlMessageV1& message);
  void set_transport_available(bool available);
  void set_workspace_blocked(bool blocked);

  [[nodiscard]] QString selected_display_id() const;
  [[nodiscard]] QString confirmed_display_id() const;
  [[nodiscard]] QRectF selected_normalized_region() const;
  [[nodiscard]] std::uint64_t pending_region_revision() const;
  [[nodiscard]] QJsonObject diagnostic_snapshot() const;

 private:
  friend class NavigationSelectionWidget;

  void select_display(int index, bool submit);
  void commit_current_selection();
  void update_display_text();
  void update_display_buttons();
  void restore_confirmed_display();
  [[nodiscard]] const redclaw::protocol::DesktopDisplayV1* current_display() const;

  QButtonGroup* display_buttons_ = nullptr;
  QHBoxLayout* display_layout_ = nullptr;
  QWidget* display_picker_ = nullptr;
  int selected_display_index_ = -1;
  QLabel* resolution_label_ = nullptr;
  QLabel* status_label_ = nullptr;
  NavigationSelectionWidget* selection_widget_ = nullptr;
  std::vector<redclaw::protocol::DesktopDisplayV1> displays_;
  std::uint64_t catalog_revision_ = 0;
  std::uint32_t command_version_ = 0;
  std::uint64_t next_region_revision_ = 2;
  std::uint64_t pending_region_revision_ = 0;
  QString confirmed_display_id_;
  bool confirmed_by_host_ = false;
  bool transport_available_ = false;
  bool workspace_blocked_ = false;
    bool preview_supported_ = false;
    bool full_display_ = false;
    std::uint64_t preview_region_ = 0;
    std::uint64_t presented_region_ = 0;
    std::uint64_t presented_id_ = 0;
    std::uint64_t sampled_id_ = 0;
    qint64 sampled_at_ms_ = 0;
  RegionRequestCallback request_callback_;
};


}  // namespace redclaw::ui
