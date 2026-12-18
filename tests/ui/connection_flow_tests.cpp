#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QComboBox>
#include <QCheckBox>
#include <QFormLayout>
#include <QFrame>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSize>
#include <QToolButton>
#include <QTimer>
#include <QWheelEvent>
#include <QWidget>

#include "redclaw/input/input_module.h"
#include "ui/connection_entry_page.h"
#include "ui/connection_password_panel.h"
#include <QSettings>
#include <QTemporaryDir>
#include "ui/connection_flow_model.h"
#include "ui/connection_progress_page.h"
#include "ui/host_exit_confirmation.h"
#include "ui/playback_control_hint_overlay.h"
#include "ui/playback_window_lifecycle.h"
#include "ui/unified_session_workspace.h"
#include "ui/connection_overlay.h"
#include <QMainWindow>
#include <QVBoxLayout>
#include "ui/remote_input_capture.h"
#include "ui/playback/controller_input_intent.h"
#include "ui/stun_server_policy.h"
#include "runtime/input_control_boundary.h"

namespace redclaw::ui {
// Exercise queue scheduling without installing hooks or touching the desktop.
class ControllerRemoteInputCaptureTestPeer {
public:
  static void start(ControllerRemoteInputCapture& capture) {
    capture.active_ = true;
    capture.desktop_geometry_revision_ = 1;
  }
  static void enqueue(ControllerRemoteInputCapture& capture,
                      redclaw::protocol::RemoteInputEventTypeV1 type, std::uint16_t scan) {
    redclaw::protocol::RemoteInputEventV1 event;
    event.type = type; event.scan_code = scan;
    capture.enqueue_critical(event);
  }
  static void flush(ControllerRemoteInputCapture& capture) { capture.flush_batch(); }
  static void synchronize(ControllerRemoteInputCapture& capture) { capture.send_state_sync(); }
  static void fullscreen(ControllerRemoteInputCapture& capture) {
    capture.suppressed_fullscreen_enter_ = true; capture.request_fullscreen_toggle();
  }
  static void key(ControllerRemoteInputCapture& capture, bool down,
                  std::uint16_t scan, std::uint16_t vk, bool extended) {
    capture.enqueue_keyboard_event(down, scan, vk, extended);
  }
};
}  // namespace redclaw::ui

namespace {

TEST(ControllerRemoteInputCapture, UnifiedCloseCancellationKeepsGrantAndConnectionPanelEventsStayLocal) {
  using namespace redclaw::ui;
  using Peer = ControllerRemoteInputCaptureTestPeer;
  using Type = redclaw::protocol::StreamControlMessageTypeV1;
  QMainWindow window; window.setAttribute(Qt::WA_QuitOnClose, false);
  auto* home = new QWidget;
  UnifiedSessionWorkspace session(&window, home, nullptr);
  auto* canvas = new QWidget(session.desktop_page()); session.desktop_page()->layout()->addWidget(canvas);
  ControllerRemoteInputCapture capture(canvas); capture.set_close_pauses_capture(false);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback([&](const auto& message, QString*) { sent.push_back(message); return true; });
  session.connection_overlay()->set_local_interaction_callback([&] { capture.set_local_suspension(LocalInputSuspensionReason::kLocalUiFocus, true); });
  ConnectionFlowSnapshot flow; flow.role = ConnectionFlowRole::kController; flow.view = ConnectionFlowView::kConnecting;
  flow.status = ConnectionFlowStatus::kComplete;   session.update_connection(flow);
  window.resize(1000, 700); window.show(); QApplication::processEvents();
  session.connection_overlay()->set_state(ConnectionOverlayState::kExpanded);
  QApplication::processEvents();
  Peer::start(capture); Peer::key(capture, true, 0x1d, 0x11, false);
  session.set_confirm_disconnect([] { return false; });
  EXPECT_FALSE(window.close()); EXPECT_TRUE(capture.active());
  auto* panel = session.connection_overlay()->panel();
  auto* target = panel->findChild<QLabel*>("connectionRuntimeDetails");
  ASSERT_NE(target, nullptr);
  const QPointF local(8, 8); const QPointF global(target->mapToGlobal(QPoint(8, 8)));
  QMouseEvent click(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(target, &click);
  QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier); QApplication::sendEvent(target, &key);
  Peer::flush(capture);
  EXPECT_TRUE(capture.active()); EXPECT_EQ(capture.queued_critical_event_count(), 0U);
  ASSERT_FALSE(sent.empty());
  for (const auto& message : sent) {
    EXPECT_EQ(message.type, Type::kInputStateSync);
    EXPECT_TRUE(message.pressed_scan_codes.empty()); EXPECT_EQ(message.pressed_mouse_buttons, 0U);
  }
  EXPECT_TRUE(capture.local_suspension_reason().contains("local_ui_focus"));
  capture.shutdown();
}

TEST(ControllerRemoteInputCapture, FullscreenReleasesModifiersAndQueuesLocalActionWithoutEndingControl) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  using Type = redclaw::protocol::StreamControlMessageTypeV1;
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback([&](const auto& message, QString*) { sent.push_back(message); return true; });
  Peer::start(capture);
  Peer::key(capture, true, 0x1d, 0x11, false); Peer::key(capture, true, 0x38, 0x12, false);
  unsigned toggles = 0; capture.set_fullscreen_toggle_callback([&] { ++toggles; });
  Peer::fullscreen(capture);
  EXPECT_EQ(toggles, 0U); EXPECT_TRUE(capture.control_enabled());
  ASSERT_EQ(sent.size(), 1U); EXPECT_EQ(sent.front().type, Type::kInputStateSync);
  EXPECT_TRUE(sent.front().pressed_scan_codes.empty());
  QApplication::processEvents(); EXPECT_EQ(toggles, 1U);
#ifdef _WIN32
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kGeometryTransaction, true);
  KBDLLHOOKSTRUCT key{}; key.vkCode = VK_RETURN; key.scanCode = 0x1c;
  EXPECT_EQ(capture.handle_low_level_keyboard(WM_KEYDOWN, reinterpret_cast<std::uintptr_t>(&key)), 1);
  EXPECT_EQ(capture.handle_low_level_keyboard(WM_KEYUP, reinterpret_cast<std::uintptr_t>(&key)), 1);
  EXPECT_EQ(toggles, 1U);
#endif
  for (const auto& message : sent) EXPECT_NE(message.type, Type::kInputReleaseAll);
  capture.pause(false, "fullscreen fixture complete");
}

TEST(ControllerRemoteInputCapture, NavigationWaitsForConfirmationAndPresentationInEitherOrder) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  using Type = redclaw::protocol::StreamControlMessageTypeV1;
  for (const bool frame_first : {false, true}) {
    SCOPED_TRACE(frame_first);
    redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
    std::vector<redclaw::protocol::StreamControlMessageV1> sent;
    capture.set_send_message_callback([&](const auto& message, QString*) {
      sent.push_back(message); return true;
    });
    Peer::start(capture);
    Peer::key(capture, true, 0x36, 0xA1, false);
    Peer::flush(capture);
    capture.begin_capture_region_change(2);
    EXPECT_TRUE(capture.control_enabled());
    EXPECT_FALSE(capture.input_forwarding());
    ASSERT_EQ(sent.size(), 2U);
    EXPECT_EQ(sent.back().type, Type::kInputStateSync);
    EXPECT_TRUE(sent.back().pressed_scan_codes.empty());
    EXPECT_EQ(sent.back().desktop_geometry_revision, 1U);
    EXPECT_EQ(capture.queued_critical_event_count(), 0U);
    capture.present_capture_region(1); // The frozen old frame cannot resume input.
    if (frame_first) capture.present_capture_region(2);
    else capture.confirm_capture_region_change(2, 2);
    EXPECT_FALSE(capture.input_forwarding());
    if (frame_first) capture.confirm_capture_region_change(2, 2);
    else capture.present_capture_region(2);
    EXPECT_TRUE(capture.control_enabled());
    EXPECT_TRUE(capture.input_forwarding());
    EXPECT_EQ(capture.desktop_geometry_revision(), 2U);
    Peer::synchronize(capture);
    EXPECT_EQ(sent.back().desktop_geometry_revision, 2U);
    EXPECT_TRUE(sent.back().pressed_scan_codes.empty());
    EXPECT_EQ(std::count_if(sent.begin(), sent.end(), [](const auto& message) {
      return message.type == Type::kInputReleaseAll;
    }), 0);
    capture.pause(false, "navigation fixture complete");
  }
}

TEST(ControllerRemoteInputCapture, HostAssignedGeometryCannotBeConfusedWithRequestIdentity) {
  for (const bool frame_first : {false, true}) {
    SCOPED_TRACE(frame_first);
    redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
    capture.set_send_message_callback([](const auto&, QString*) { return true; });
    redclaw::ui::ControllerRemoteInputCaptureTestPeer::start(capture);
    capture.present_capture_region(900);
    capture.begin_capture_region_change(2);
    capture.confirm_capture_region_change(1, 901); // Older request, newer geometry.
    EXPECT_FALSE(capture.input_forwarding());
    if (frame_first) capture.present_capture_region(901);
    else capture.confirm_capture_region_change(2, 901);
    EXPECT_FALSE(capture.input_forwarding()); // Old revision 900 is greater than request ID 2.
    if (frame_first) capture.confirm_capture_region_change(2, 901);
    else capture.present_capture_region(901);
    EXPECT_TRUE(capture.input_forwarding());
    EXPECT_EQ(capture.desktop_geometry_revision(), 901U);
    capture.begin_capture_region_change(3);
    capture.confirm_capture_region_change(2, 902);
    capture.reject_capture_region_change(2);
    EXPECT_FALSE(capture.input_forwarding());
    capture.reject_capture_region_change(3);
    EXPECT_TRUE(capture.input_forwarding());
    capture.pause(false, "fixture complete");
  }
}

TEST(ControllerRemoteInputCapture, RapidNavigationRetainsIndependentWindowAndFocusSuspensions) {
  using Reason = redclaw::ui::LocalInputSuspensionReason;
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  capture.set_send_message_callback([](const auto&, QString*) { return true; });
  redclaw::ui::ControllerRemoteInputCaptureTestPeer::start(capture);
  capture.begin_capture_region_change(2);
  capture.begin_capture_region_change(3);
  capture.confirm_capture_region_change(2, 2);
  capture.present_capture_region(2);
  capture.reject_capture_region_change(2);
  EXPECT_TRUE(capture.control_enabled());
  EXPECT_FALSE(capture.input_forwarding());
  capture.set_local_suspension(Reason::kGeometryTransaction, true);
  capture.set_local_suspension(Reason::kLocalUiFocus, true);
  capture.set_local_suspension(Reason::kGeometryTransaction, false);
  EXPECT_TRUE(capture.local_suspension_reason().contains("capture_region_change"));
  capture.confirm_capture_region_change(3, 3);
  capture.present_capture_region(3);
  EXPECT_EQ(capture.local_suspension_reason(), "local_ui_focus");
  EXPECT_FALSE(capture.input_forwarding());
  capture.set_local_suspension(Reason::kLocalUiFocus, false);
  EXPECT_TRUE(capture.input_forwarding());
  capture.pause(false, "navigation fixture complete");
}

TEST(ControllerRemoteInputCapture, NavigationRejectAndLateCompletionPreserveOriginalControlState) {
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  capture.set_send_message_callback([](const auto&, QString*) { return true; });
  capture.begin_capture_region_change(2);
  capture.confirm_capture_region_change(2, 2);
  capture.present_capture_region(2);
  EXPECT_FALSE(capture.control_enabled()); // View-only stays view-only.
  redclaw::ui::ControllerRemoteInputCaptureTestPeer::start(capture);
  capture.begin_capture_region_change(3);
  capture.reject_capture_region_change(3);
  EXPECT_TRUE(capture.control_enabled());
  EXPECT_TRUE(capture.input_forwarding());
  capture.begin_capture_region_change(4);
  capture.pause(true, "explicit stop during navigation");
  capture.present_capture_region(4);
  capture.confirm_capture_region_change(4, 4);
  EXPECT_FALSE(capture.control_enabled());
  EXPECT_FALSE(capture.input_forwarding());
}

TEST(ControllerInputIntent, NetworkPauseRetainsStartUntilTheHostAcknowledgesRecovery) {
    using redclaw::protocol::RemoteInputControlStateV1;
    using redclaw::protocol::RemoteInputStatusReasonV1;
    using redclaw::ui::ControllerInputActivation;
    constexpr std::string_view token = "input-resume-v1:8";
    redclaw::ui::ControllerInputIntent intent;
    EXPECT_FALSE(intent.observe_peer_epoch("host-first"));
    EXPECT_EQ(intent.confirm_active({}), ControllerInputActivation::kNone);
    intent.request();
    ASSERT_EQ(intent.confirm_active({}), ControllerInputActivation::kUserRequest);
    intent.suspend_for_transport();
    EXPECT_TRUE(intent.requested());
    EXPECT_TRUE(intent.recovering());
    EXPECT_FALSE(intent.can_request_recovery());
    EXPECT_EQ(intent.confirm_active({}), ControllerInputActivation::kNone);
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kLeaseExpired, true, token);
    EXPECT_TRUE(intent.can_request_recovery());
    EXPECT_FALSE(intent.request_pending());
    EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kNone);
    intent.note_recovery_request_sent();
    EXPECT_TRUE(intent.request_pending());
    // The worker may have dropped the Start. Only an exact Host echo can
    // activate the capture again, even if earlier Active reports arrive.
    EXPECT_EQ(intent.confirm_active({}), ControllerInputActivation::kNone);
    EXPECT_EQ(intent.confirm_active("input-resume-v1:7"), ControllerInputActivation::kNone);
    EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kRecovery);
    EXPECT_TRUE(intent.requested());
    EXPECT_FALSE(intent.recovering());
}

TEST(ControllerInputIntent, StopRevocationAndNewSessionRejectLateActiveStatus) {
    using redclaw::protocol::RemoteInputControlStateV1;
    using redclaw::protocol::RemoteInputStatusReasonV1;
    using redclaw::ui::ControllerInputActivation;
    constexpr std::string_view token = "input-resume-v1:8";
    redclaw::ui::ControllerInputIntent intent;
    EXPECT_FALSE(intent.observe_peer_epoch("host-first"));
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kQueueOverflow, true, token);
    EXPECT_FALSE(intent.requested());
    for (const auto reason : {RemoteInputStatusReasonV1::kLocalPause,
                             RemoteInputStatusReasonV1::kDisconnected,
                             RemoteInputStatusReasonV1::kNoVideo,
                             RemoteInputStatusReasonV1::kInjectionFailed}) {
        intent.request();
        ASSERT_EQ(intent.confirm_active({}), ControllerInputActivation::kUserRequest);
        intent.observe_pause(
            RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kQueueOverflow, true, token);
        ASSERT_TRUE(intent.recovering());
        intent.note_recovery_request_sent();
        intent.observe_pause(RemoteInputControlStateV1::kPaused, reason, true, {});
        EXPECT_FALSE(intent.requested());
        EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kNone);
    }
    intent.request();
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kLeaseExpired, true, token);
    intent.note_recovery_request_sent();
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kLeaseExpired, false, token);
    EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kNone);
    intent.request();
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kLeaseExpired, true, token);
    intent.note_recovery_request_sent();
    EXPECT_TRUE(intent.observe_peer_epoch("host-replacement"));
    EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kNone);
    intent.request();
    EXPECT_EQ(intent.confirm_active(token), ControllerInputActivation::kNone);
    EXPECT_EQ(intent.confirm_active({}), ControllerInputActivation::kUserRequest);
}

TEST(ControllerInputIntent, LegacyPeerKeepsManualStartAndNeverRetriesWithoutAToken) {
    using redclaw::protocol::RemoteInputControlStateV1;
    using redclaw::protocol::RemoteInputStatusReasonV1;
    using redclaw::ui::ControllerInputActivation;
    redclaw::ui::ControllerInputIntent intent;
    EXPECT_FALSE(intent.observe_peer_epoch("legacy-host"));
    intent.request();
    ASSERT_EQ(intent.confirm_active({}), ControllerInputActivation::kUserRequest);
    intent.observe_pause(
        RemoteInputControlStateV1::kPaused, RemoteInputStatusReasonV1::kLeaseExpired, true, {});
    EXPECT_FALSE(intent.can_request_recovery());
    EXPECT_FALSE(intent.requested());
    intent.request();
    EXPECT_EQ(intent.confirm_active({}), ControllerInputActivation::kUserRequest);
}

TEST(RemoteInputControlBoundary, RecoveryTokenSurvivesTheExistingWireFormatAndFencesLaterStop) {
    using namespace redclaw::input;
    using namespace redclaw::protocol;
    InputPolicyGate gate;
    InMemoryInputInjectorBackend backend;
    RemoteInputSession session(gate, backend);
    session.set_authorized(true);
    ASSERT_TRUE(session.request_active(1000));
    ASSERT_TRUE(session.expire_lease(4000));
    const auto token = redclaw::runtime::remote_input_recovery_token(session);
    ASSERT_FALSE(token.empty());

    StreamControlMessageV1 request;
    request.type = StreamControlMessageTypeV1::kInputControlRequest;
    request.session_epoch = "controller-session";
    request.message_id = 1;
    request.sent_at_ms = 4001;
    request.input_requested_active = true;
    request.request_id = token;
    const auto read_request = parse_stream_control_message_v1(serialize_stream_control_message_v1(request));
    ASSERT_TRUE(read_request.ok) << read_request.error;
    EXPECT_EQ(read_request.value.request_id, token);

    StreamControlMessageV1 status;
    status.type = StreamControlMessageTypeV1::kInputControlStatus;
    status.session_epoch = "host-session";
    status.message_id = 1;
    status.sent_at_ms = 4002;
    status.input_supported = status.input_authorized = true;
    status.input_state = RemoteInputControlStateV1::kActive;
    status.request_id = token;
    const auto read_status = parse_stream_control_message_v1(serialize_stream_control_message_v1(status));
    ASSERT_TRUE(read_status.ok) << read_status.error;
    EXPECT_EQ(read_status.value.request_id, token);
    session.pause(RemoteInputPauseReason::kLocalPause);
    EXPECT_TRUE(redclaw::runtime::remote_input_recovery_token(session).empty());
    request.request_id.clear();
    const auto legacy_request = parse_stream_control_message_v1(serialize_stream_control_message_v1(request));
    ASSERT_TRUE(legacy_request.ok);
    EXPECT_TRUE(legacy_request.value.input_requested_active);
}

TEST(RemoteInputControlBoundary, NavigationKeepsStopAndDiscardsObsoleteInput) {
  using Type = redclaw::protocol::StreamControlMessageTypeV1;
  std::deque<redclaw::protocol::StreamControlMessageV1> messages;
  for (const auto type : {Type::kInputBatch, Type::kInputReleaseAll,
                         Type::kInputStateSync, Type::kInputControlRequest,
                         Type::kInputControlRequest}) {
    auto& message = messages.emplace_back();
    message.type = type;
    message.input_requested_active = messages.size() == 5;
  }
  redclaw::runtime::discard_obsolete_remote_input(messages);
  ASSERT_EQ(messages.size(), 2U);
  EXPECT_EQ(messages[0].type, Type::kInputReleaseAll);
  EXPECT_EQ(messages[1].type, Type::kInputControlRequest);
  EXPECT_FALSE(messages[1].input_requested_active);
}

TEST(RemoteInputControlBoundary, NavigationWaitKeepsOnlyEmptyLeaseSyncAndStops) {
  using Type = redclaw::protocol::StreamControlMessageTypeV1;
  std::deque<redclaw::protocol::StreamControlMessageV1> messages(5);
  messages[0].type = Type::kInputBatch;
  messages[1].type = Type::kInputStateSync;
  messages[2].type = Type::kInputStateSync;
  messages[2].pressed_scan_codes = {0x36};
  messages[3].type = Type::kInputStateSync;
  messages[3].pressed_mouse_buttons = 1;
  messages[4].type = Type::kInputReleaseAll;
  redclaw::runtime::discard_obsolete_remote_input(messages, true);
  ASSERT_EQ(messages.size(), 2U);
  EXPECT_EQ(messages[0].type, Type::kInputStateSync);
  EXPECT_TRUE(messages[0].pressed_scan_codes.empty());
  EXPECT_EQ(messages[0].pressed_mouse_buttons, 0U);
  EXPECT_EQ(messages[1].type, Type::kInputReleaseAll);
}

TEST(ControllerRemoteInputOrdering, ShiftFlagsStayConsistentAcrossBatchesRepeatsAndSnapshots) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  using MessageType = redclaw::protocol::StreamControlMessageTypeV1;
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback([&](const auto& message, QString*) {
    sent.push_back(message); return true;
  });
  Peer::start(capture);
  Peer::key(capture, true, 0x2A, 0xA0, false);
  Peer::key(capture, true, 0x36, 0xA1, true);
  Peer::key(capture, true, 0x1D, 0xA3, true);
  Peer::synchronize(capture);
  ASSERT_EQ(sent.size(), 2U);
  ASSERT_EQ(sent[0].type, MessageType::kInputBatch);
  ASSERT_EQ(sent[0].input_events.size(), 3U);
  EXPECT_FALSE(sent[0].input_events[0].extended);
  EXPECT_FALSE(sent[0].input_events[1].extended);
  EXPECT_TRUE(sent[0].input_events[2].extended);
  EXPECT_EQ(sent[1].pressed_scan_codes, (std::vector<std::uint16_t>{0x2A, 0x36, 0x801D}));
  Peer::key(capture, true, 0x36, 0xA1, false);
  Peer::key(capture, false, 0x2A, 0xA0, true);
  Peer::synchronize(capture);
  ASSERT_EQ(sent.size(), 4U);
  ASSERT_EQ(sent[2].input_events.size(), 2U);
  EXPECT_TRUE(sent[2].input_events[0].repeat);
  EXPECT_FALSE(sent[2].input_events[0].extended);
  EXPECT_FALSE(sent[2].input_events[1].extended);
  EXPECT_EQ(sent[3].pressed_scan_codes, (std::vector<std::uint16_t>{0x36, 0x801D}));
  Peer::key(capture, false, 0x36, 0xA1, true);
  Peer::key(capture, false, 0x1D, 0xA3, true);
  Peer::synchronize(capture);
  ASSERT_EQ(sent.size(), 6U);
  EXPECT_TRUE(sent[5].pressed_scan_codes.empty());
}

TEST(ControllerRemoteInputOrdering, ReleasedModifierSnapshotCannotOvertakeQueuedChord) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  using RemoteType = redclaw::protocol::RemoteInputEventTypeV1;
  using Type = redclaw::input::InputEventType;
  using MessageType = redclaw::protocol::StreamControlMessageTypeV1;
  // Shift+/, Ctrl+C and Ctrl+V, with the periodic sync due before the flush.
  for (const auto [modifier, key] : {std::pair{0x2a, 0x35}, {0x1d, 0x2e}, {0x1d, 0x2f}}) {
    redclaw::input::InputPolicyGate gate;
    redclaw::input::InMemoryInputInjectorBackend backend;
    redclaw::input::RemoteInputSession host(gate, backend);
    host.set_authorized(true);
    ASSERT_TRUE(host.request_active(1000));
    redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
    capture.set_send_message_callback([&](const auto& message, QString*) {
      if (message.type == MessageType::kInputBatch) {
        std::vector<redclaw::input::InputEvent> events;
        for (const auto& remote : message.input_events) {
          redclaw::input::InputEvent event;
          event.type = remote.type == RemoteType::kKeyDown ? Type::kKeyDown : Type::kKeyUp;
          event.scan_code = remote.scan_code;
          events.push_back(event);
        }
        return host.enqueue_batch(message.input_sequence, std::move(events), 1100) && host.drain(1100);
      }
      return host.synchronize_state(message.input_sequence, message.pressed_scan_codes,
                                    message.pressed_mouse_buttons, 1100);
    });
    Peer::start(capture);
    Peer::enqueue(capture, RemoteType::kKeyDown, static_cast<std::uint16_t>(modifier));
    Peer::flush(capture);
    Peer::enqueue(capture, RemoteType::kKeyDown, static_cast<std::uint16_t>(key));
    Peer::enqueue(capture, RemoteType::kKeyUp, static_cast<std::uint16_t>(key));
    Peer::enqueue(capture, RemoteType::kKeyUp, static_cast<std::uint16_t>(modifier));
    Peer::synchronize(capture); // Physical keys are now all up.
    Peer::flush(capture);
    const auto& injected = backend.injected_events();
    ASSERT_EQ(injected.size(), 4U);
    EXPECT_EQ(injected[0].scan_code, modifier);
    EXPECT_EQ(injected[1].scan_code, key);
    EXPECT_EQ(injected[1].type, Type::kKeyDown);
    EXPECT_EQ(injected[2].scan_code, key);
    EXPECT_EQ(injected[3].scan_code, modifier);
    EXPECT_EQ(injected[3].type, Type::kKeyUp);
  }
}

TEST(ControllerRemoteInputOrdering, SnapshotDrainsAllBatchesAndStopsOnSendFailure) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  using Type = redclaw::protocol::RemoteInputEventTypeV1;
  using MessageType = redclaw::protocol::StreamControlMessageTypeV1;
  for (const bool fail : {false, true}) {
    redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
    std::size_t events = 0, snapshots = 0;
    capture.set_send_message_callback([&](const auto& message, QString*) {
      if (message.type == MessageType::kInputBatch) {
        events += message.input_events.size();
        return !fail;
      }
      if (message.type == MessageType::kInputStateSync) {
        ++snapshots;
        EXPECT_EQ(events, 120U);
      }
      return true;
    });
    Peer::start(capture);
    for (int i = 0; i < 60; ++i) {
      Peer::enqueue(capture, Type::kKeyDown, 0x2e);
      Peer::enqueue(capture, Type::kKeyUp, 0x2e);
    }
    Peer::synchronize(capture);
    EXPECT_EQ(snapshots, fail ? 0U : 1U);
    EXPECT_EQ(capture.active(), !fail);
    EXPECT_EQ(capture.queued_critical_event_count(), 0U);
  }
}

TEST(ClipboardShortcutState, RemoteCopyKeepsRemotePasteUntilLocalClipboardChanges) {
  redclaw::ui::ClipboardShortcutState state;
  EXPECT_TRUE(state.should_transfer_local_clipboard(12));
  state.remote_copy(12);
  EXPECT_FALSE(state.should_transfer_local_clipboard(12));
  EXPECT_FALSE(state.should_transfer_local_clipboard(12)); // Multiple remote pastes.
  EXPECT_TRUE(state.should_transfer_local_clipboard(13)); // New local copy wins.
  state.remote_copy(13);
  EXPECT_FALSE(state.should_transfer_local_clipboard(13));
  state.reset();
  EXPECT_TRUE(state.should_transfer_local_clipboard(13));
}

using redclaw::ui::ConnectionFlowEvent;
using redclaw::ui::ConnectionFlowModel;
using redclaw::ui::ConnectionFlowRole;
using redclaw::ui::ConnectionFlowStatus;
using redclaw::ui::ConnectionFlowView;
using redclaw::ui::ConnectionStageState;

TEST(HostExitConfirmation, ClosingConnectedHostDefaultsToCancelAndKeepsWindowOpen) {
  QWidget window;
  redclaw::ui::HostExitConfirmation confirmation(window, [] { return true; });
  window.show();
  QTimer::singleShot(0, &window, [&]() {
    auto* prompt = window.findChild<QMessageBox*>();
    ASSERT_NE(prompt, nullptr);
    EXPECT_EQ(prompt->defaultButton(), prompt->button(QMessageBox::Cancel));
    EXPECT_EQ(prompt->escapeButton(), prompt->button(QMessageBox::Cancel));
    prompt->button(QMessageBox::Cancel)->click();
  });

  EXPECT_FALSE(window.close());
  EXPECT_TRUE(window.isVisible());
}

TEST(HostExitConfirmation, SessionExitOnlyStopsAfterExplicitConfirmation) {
  QWidget window;
  redclaw::ui::HostExitConfirmation confirmation(window, [] { return true; });
  int stop_count = 0;
  for (const bool accept : {false, true}) {
    QTimer::singleShot(0, &window, [&]() {
      auto* prompt = window.findChild<QMessageBox*>();
      ASSERT_NE(prompt, nullptr);
      EXPECT_EQ(stop_count, 0);
      for (auto* button : prompt->buttons()) {
        if (prompt->buttonRole(button) ==
            (accept ? QMessageBox::AcceptRole : QMessageBox::RejectRole)) {
          button->click();
          return;
        }
      }
      ADD_FAILURE() << "Expected exit or cancel button";
      prompt->reject();
    });
    if (confirmation.confirm_exit()) {
      ++stop_count;
    }
    EXPECT_EQ(stop_count, accept ? 1 : 0);
  }
}

TEST(HostExitConfirmation, EscapeOrDismissalCancelsExit) {
  QWidget window;
  redclaw::ui::HostExitConfirmation confirmation(window, [] { return true; });
  for (const bool escape : {false, true}) {
    QTimer::singleShot(0, &window, [&]() {
      auto* prompt = window.findChild<QMessageBox*>();
      ASSERT_NE(prompt, nullptr);
      if (escape) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(prompt, &key);
      } else {
        prompt->close();
      }
    });
    EXPECT_FALSE(confirmation.confirm_exit());
  }
}

TEST(HostExitConfirmation, ExplicitConfirmationAllowsMainWindowClose) {
  QWidget window;
  redclaw::ui::HostExitConfirmation confirmation(window, [] { return true; });
  window.show();
  QTimer::singleShot(0, &window, [&]() {
    auto* prompt = window.findChild<QMessageBox*>();
    ASSERT_NE(prompt, nullptr);
    for (auto* button : prompt->buttons()) {
      if (prompt->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return;
      }
    }
    ADD_FAILURE() << "Expected exit button";
    prompt->reject();
  });

  EXPECT_TRUE(window.close());
  EXPECT_FALSE(window.isVisible());
}

TEST(HostExitConfirmation, NoConnectedHostNeedsNoPromptAndStateIsCheckedAtExit) {
  QWidget window;
  bool connected_host = true;
  redclaw::ui::HostExitConfirmation confirmation(window, [&] { return connected_host; });
  window.show();
  connected_host = false;

  EXPECT_TRUE(confirmation.confirm_exit());
  EXPECT_TRUE(window.close());
  EXPECT_EQ(window.findChild<QMessageBox*>(), nullptr);
}

TEST(HostExitConfirmation, ReentrantExitIsRejectedWhilePromptIsOpen) {
  QWidget window;
  redclaw::ui::HostExitConfirmation confirmation(window, [] { return true; });
  window.show();
  QTimer::singleShot(0, &window, [&]() {
    auto* prompt = window.findChild<QMessageBox*>();
    ASSERT_NE(prompt, nullptr);
    EXPECT_FALSE(confirmation.confirm_exit());
    QCloseEvent nested_close;
    QApplication::sendEvent(&window, &nested_close);
    EXPECT_FALSE(nested_close.isAccepted());
    EXPECT_EQ(window.findChildren<QMessageBox*>().size(), 1);
    prompt->reject();
  });

  EXPECT_FALSE(window.close());
  EXPECT_TRUE(window.isVisible());
}

TEST(PlaybackWindowLifecycle, ClosingPlaybackRestoresClosedMainWindowWithoutQuittingGui) {
  QWidget main_window;
  QWidget playback_window(nullptr, Qt::Window);
  redclaw::ui::PlaybackWindowLifecycle lifecycle(&playback_window, &main_window);
  int last_window_closed_total = 0;
  const auto last_window_connection = QObject::connect(
      qApp,
      &QGuiApplication::lastWindowClosed,
      [&last_window_closed_total]() { ++last_window_closed_total; });

  main_window.show();
  playback_window.show();
  QApplication::processEvents();
  EXPECT_EQ(playback_window.parentWidget(), nullptr);
  main_window.showMinimized();
  QApplication::processEvents();
  EXPECT_TRUE(playback_window.isVisible());
  EXPECT_FALSE(playback_window.isMinimized());
  main_window.showNormal();
  QApplication::processEvents();

  ASSERT_TRUE(main_window.close());
  ASSERT_FALSE(main_window.isVisible());
  ASSERT_TRUE(playback_window.isVisible());

  ASSERT_TRUE(playback_window.close());
  QApplication::processEvents();

  EXPECT_FALSE(playback_window.isVisible());
  EXPECT_TRUE(main_window.isVisible());
  EXPECT_EQ(last_window_closed_total, 0);
  QObject::disconnect(last_window_connection);
}

TEST(ConnectionFlowModel, AdvancesControllerThroughFourUserStages) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kController);
  EXPECT_EQ(model.snapshot().view, ConnectionFlowView::kConnecting);
  EXPECT_EQ(model.snapshot().stage_count, 4);
  EXPECT_EQ(model.snapshot().current_stage, 0);
  EXPECT_EQ(model.snapshot().stages[0], ConnectionStageState::kCurrent);

  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  EXPECT_EQ(model.snapshot().current_stage, 1);
  model.apply(ConnectionFlowEvent::kLocalDescriptionPublished);
  EXPECT_EQ(model.snapshot().current_stage, 2);
  model.apply(ConnectionFlowEvent::kIceConnected);
  EXPECT_EQ(model.snapshot().current_stage, 3);
  model.apply(ConnectionFlowEvent::kChannelOpened);
  EXPECT_EQ(model.snapshot().current_stage, 3);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);

  model.observe_transport(true, true);
  model.apply(ConnectionFlowEvent::kFirstFrameReady);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
  for (const auto state : model.snapshot().stages) {
    EXPECT_EQ(state, ConnectionStageState::kComplete);
  }
}

TEST(ConnectionFlowModel, AdvancesHostAndRequiresRealStreamCompletion) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kHost);
  EXPECT_EQ(model.snapshot().view, ConnectionFlowView::kWaiting);

  model.apply(ConnectionFlowEvent::kLocalDescriptionPublished);
  EXPECT_EQ(model.snapshot().current_stage, 1);
  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  EXPECT_EQ(model.snapshot().current_stage, 2);
  model.apply(ConnectionFlowEvent::kIceConnected);
  EXPECT_EQ(model.snapshot().current_stage, 3);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);

  model.observe_transport(true, true);
  model.apply(ConnectionFlowEvent::kFirstFrameReady);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
}

TEST(ConnectionFlowModel, DuplicateAndOutOfOrderEventsNeverRegressProgress) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kController);
  model.apply(ConnectionFlowEvent::kLocalDescriptionPublished);
  EXPECT_EQ(model.snapshot().current_stage, 2);
  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  EXPECT_EQ(model.snapshot().current_stage, 2);
}

TEST(ConnectionFlowModel, DisconnectedHostRejectsOldCumulativeFramesAcrossRetry) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kHost);
  model.observe_transport(true, true);
  model.observe_host_frames(73414, 35868, 35866);
  ASSERT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);

  model.observe_transport(false, false);
  ASSERT_EQ(model.snapshot().status, ConnectionFlowStatus::kDisconnected);
  for (int tick = 0; tick < 100; ++tick) {
    model.observe_transport(false, false);
    model.observe_host_frames(73414, 35868, 35866);
    model.apply(ConnectionFlowEvent::kFirstFrameReady);  // Late cached GUI frame.
    EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kDisconnected);
    EXPECT_EQ(model.snapshot().attempt, 1);
  }
  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  model.observe_host_frames(73414, 35868, 35866);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);
  model.observe_transport(true, true);
  model.observe_host_frames(73414, 35868, 35866);
  EXPECT_NE(model.snapshot().status, ConnectionFlowStatus::kComplete);
  // A static retained capture is valid, but encode AND send must be new.
  model.observe_host_frames(73414, 35869, 35866);
  EXPECT_NE(model.snapshot().status, ConnectionFlowStatus::kComplete);
  model.observe_host_frames(73414, 35869, 35867);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
}

TEST(ConnectionFlowModel, RuntimeCounterResetAndInitialClosedStateAreSafe) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kHost);
  model.observe_transport(false, false);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);
  model.observe_transport(true, true);
  model.observe_host_frames(10, 8, 7);
  model.observe_transport(false, true);
  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  model.observe_host_frames(0, 0, 0);
  model.observe_transport(true, true);
  model.observe_host_frames(1, 1, 1);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
  model.begin_stopping();
  model.observe_transport(false, false);
  model.observe_transport(true, true);
  model.observe_host_frames(2, 2, 2);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kStopping);
  model.reset();
  model.observe_transport(true, true);
  model.apply(ConnectionFlowEvent::kFirstFrameReady);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kIdle);
}

TEST(ConnectionProgressPage, TransportLossClearsSuccessForBothRolesWithoutManualRetry) {
  for (const auto role : {ConnectionFlowRole::kHost, ConnectionFlowRole::kController}) {
    ConnectionFlowModel model;
    redclaw::ui::ConnectionProgressPage page(role);
    model.start(role);
    model.apply(ConnectionFlowEvent::kFirstFrameReady);
    EXPECT_NE(model.snapshot().status, ConnectionFlowStatus::kComplete);
    model.observe_transport(true, true);
    model.apply(ConnectionFlowEvent::kFirstFrameReady);
    ASSERT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
    // Required media channel can disappear before the next aggregate ICE poll.
    model.observe_transport(true, false);
    page.set_snapshot(model.snapshot());
    EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kDisconnected);
    EXPECT_TRUE(page.phase_text().contains(role == ConnectionFlowRole::kHost
        ? "waiting for a Controller" : "reconnecting automatically"));
    EXPECT_TRUE(page.retry_button()->isHidden());
    EXPECT_EQ(page.exit_button()->text(), "Exit");
    model.observe_transport(true, true);
    EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);
    model.apply(ConnectionFlowEvent::kFirstFrameReady);
    EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
  }
}

TEST(ConnectionFlowModel, RetryFailureAndExitHaveStableActions) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kController);
  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  model.apply(ConnectionFlowEvent::kFatalFailure, "ICE path failed");
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kFailed);
  EXPECT_EQ(model.snapshot().stages[1], ConnectionStageState::kFailed);
  EXPECT_TRUE(model.snapshot().can_retry);
  EXPECT_TRUE(model.snapshot().can_exit);

  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRunning);
  EXPECT_EQ(model.snapshot().attempt, 2);
  EXPECT_EQ(model.snapshot().current_stage, 0);
  EXPECT_EQ(model.snapshot().stages[0], ConnectionStageState::kCurrent);

  model.begin_stopping();
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kStopping);
  EXPECT_FALSE(model.snapshot().can_exit);
  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kStopping);
  EXPECT_EQ(model.snapshot().attempt, 2);
  model.apply(ConnectionFlowEvent::kRetryWaiting);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kStopping);
  model.apply(ConnectionFlowEvent::kExitCompleted);
  EXPECT_EQ(model.snapshot().view, ConnectionFlowView::kPreConnection);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kIdle);
  model.apply(ConnectionFlowEvent::kRetryWaiting);
  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kIdle);
}

TEST(ConnectionFlowModel, UnexpectedExitAfterSuccessFailsTheLiveStage) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kHost);
  model.observe_transport(true, true);
  model.apply(ConnectionFlowEvent::kFirstFrameReady);
  ASSERT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);

  model.apply(ConnectionFlowEvent::kFatalFailure, "Runtime exited unexpectedly");
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kFailed);
  EXPECT_EQ(model.snapshot().stages[3], ConnectionStageState::kFailed);
  EXPECT_TRUE(model.snapshot().can_retry);
  EXPECT_TRUE(model.snapshot().can_exit);
}

TEST(ConnectionFlowModel, FatalFailureStaysOnEveryStageForBothRoles) {
  for (const auto role : {ConnectionFlowRole::kController, ConnectionFlowRole::kHost}) {
    for (int failed_stage = 0; failed_stage < 4; ++failed_stage) {
      ConnectionFlowModel model;
      model.start(role);
      if (failed_stage >= 1) {
        model.apply(role == ConnectionFlowRole::kHost
            ? ConnectionFlowEvent::kLocalDescriptionPublished
            : ConnectionFlowEvent::kRemoteDescriptionApplied);
      }
      if (failed_stage >= 2) {
        model.apply(role == ConnectionFlowRole::kHost
            ? ConnectionFlowEvent::kRemoteDescriptionApplied
            : ConnectionFlowEvent::kLocalDescriptionPublished);
      }
      if (failed_stage >= 3) {
        model.apply(ConnectionFlowEvent::kIceConnected);
      }

      model.apply(ConnectionFlowEvent::kFatalFailure, "stage failure");
      EXPECT_EQ(model.snapshot().current_stage, failed_stage);
      EXPECT_EQ(model.snapshot().stages[failed_stage], ConnectionStageState::kFailed);
      EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kFailed);
      EXPECT_TRUE(model.snapshot().can_retry);
      EXPECT_TRUE(model.snapshot().can_exit);
    }
  }
}

TEST(ConnectionFlowLineAdapter, SeparatesAutomaticRepairFromFatalFailure) {
  const auto retry = redclaw::ui::classify_connection_flow_line(
      u"Runtime rebuilding signaling session role=controller attempt=2",
      ConnectionFlowRole::kController);
  ASSERT_TRUE(retry.matched);
  EXPECT_EQ(retry.event, ConnectionFlowEvent::kAutomaticRetry);

  const auto continuing = redclaw::ui::classify_connection_flow_line(
      u"Runtime ICE state failed; DHT retry remains active role=controller",
      ConnectionFlowRole::kController);
  EXPECT_TRUE(continuing.matched);
  EXPECT_EQ(continuing.event, ConnectionFlowEvent::kRetryWaiting);

  const auto incomplete = redclaw::ui::classify_connection_flow_line(
      u"Runtime ICE state failed before DHT signaling completed; continuing role=controller",
      ConnectionFlowRole::kController);
  EXPECT_TRUE(incomplete.matched);
  EXPECT_EQ(incomplete.event, ConnectionFlowEvent::kRetryWaiting);

  const auto failed = redclaw::ui::classify_connection_flow_line(
      u"Runtime ICE state failed role=controller",
      ConnectionFlowRole::kController);
  ASSERT_TRUE(failed.matched);
  EXPECT_EQ(failed.event, ConnectionFlowEvent::kFatalFailure);
}

TEST(ConnectionFlowLineAdapter, PortBindFailureTellsTheUserToChangePort) {
  const auto reserved = redclaw::ui::classify_ice_udp_port_bind_failure(
      u"Runtime ICE UDP port reserved role=controller ice_udp_port=55000");
  EXPECT_FALSE(reserved.matched);

  const auto failed = redclaw::ui::classify_ice_udp_port_bind_failure(
      u"Runtime ICE UDP port reservation failed role=controller ice_udp_port=55000 error=ICE UDP port 55000 is unavailable: exclusive UDP bind failed (native_error=10013)");
  ASSERT_TRUE(failed.matched);
  EXPECT_EQ(failed.port, 55000);
  EXPECT_EQ(
      redclaw::ui::ice_udp_port_bind_failure_prompt(failed.port),
      "ICE UDP port 55000 could not be bound. Open More settings, choose a different port, and try again.");

  const auto missing_port = redclaw::ui::classify_ice_udp_port_bind_failure(
      u"Runtime ICE UDP port reservation failed role=host error=unavailable");
  ASSERT_TRUE(missing_port.matched);
  EXPECT_EQ(missing_port.port, 0);
  EXPECT_EQ(
      redclaw::ui::ice_udp_port_bind_failure_prompt(missing_port.port),
      "The ICE UDP port could not be bound. Open More settings, choose a different port, and try again.");
}

TEST(ConnectionEntryPage, MakesReadOnlyAndEditableCodesVisiblyDistinct) {
  redclaw::ui::ConnectionEntryPage page;
  page.set_local_code("AB12CD34");
  ASSERT_NE(page.local_code_display(), nullptr);
  ASSERT_NE(page.peer_code_input(), nullptr);
  EXPECT_EQ(page.local_code_display()->focusPolicy(), Qt::NoFocus);
  EXPECT_FALSE(page.local_code_display()->inherits("QLineEdit"));
  EXPECT_TRUE(page.peer_code_input()->isEnabled());
  EXPECT_TRUE(page.peer_code_input()->focusPolicy() != Qt::NoFocus);
  EXPECT_FALSE(page.wait_button()->isEnabled());
  EXPECT_EQ(page.findChild<QLabel*>("readOnlyBadge"), nullptr);
  const auto* local_card = page.findChild<QFrame*>("localCodeCard");
  ASSERT_NE(local_card, nullptr);
  EXPECT_EQ(local_card->height(), page.peer_code_input()->height());

  page.set_peer_code("ab12 cd34");
  EXPECT_EQ(page.peer_code(), "AB12CD34");
  EXPECT_FALSE(page.connect_button()->isEnabled());
  page.findChild<QLineEdit*>("peerConnectionPassword")->setText("fixture password");
  EXPECT_TRUE(page.connect_button()->isEnabled());
  const auto* helper = page.findChild<QLabel*>("fieldHelper");
  ASSERT_NE(helper, nullptr);
  EXPECT_TRUE(helper->isHidden());
}

TEST(ConnectionEntryPage, PasswordSettingsSingleInputRememberAndForget) {
  QTemporaryDir directory;
  QSettings settings(directory.filePath("passwords.ini"), QSettings::IniFormat);
  redclaw::ui::ConnectionEntryPage page;
  page.password_panel()->set_settings(&settings);
  page.set_local_code("AB12CD34"); page.set_peer_code("EF56GH78");
  auto* local = page.findChild<QLineEdit*>("localConnectionPassword");
  EXPECT_EQ(page.findChild<QLineEdit*>("confirmConnectionPassword"), nullptr);
  auto* peer = page.findChild<QLineEdit*>("peerConnectionPassword");
  ASSERT_EQ(local->echoMode(), QLineEdit::Password);
  ASSERT_EQ(peer->echoMode(), QLineEdit::Password);

  page.findChild<QPushButton*>("saveConnectionPassword")->click();
  EXPECT_FALSE(page.wait_button()->isEnabled());
  local->setText(" exact Password ");
  page.findChild<QToolButton*>("localConnectionPasswordVisibility")->click();
  page.findChild<QPushButton*>("saveConnectionPassword")->click();
  EXPECT_FALSE(page.wait_button()->isEnabled());
  QEventLoop save_loop;
  QTimer heartbeat; int ticks = 0;
  QObject::connect(&heartbeat, &QTimer::timeout, [&] {
    ++ticks;
    if (page.password_panel()->host_ready()) save_loop.quit();
  });
  heartbeat.start(5);
  QTimer::singleShot(10000, &save_loop, &QEventLoop::quit);
  save_loop.exec();
  EXPECT_GT(ticks, 1);
  EXPECT_TRUE(page.wait_button()->isEnabled());
  EXPECT_TRUE(local->text().isEmpty());
  EXPECT_EQ(local->echoMode(), QLineEdit::Password);
  EXPECT_TRUE(local->placeholderText().contains("Set;"));
  local->setText("unsaved");
  EXPECT_FALSE(page.wait_button()->isEnabled());
  local->clear();
  EXPECT_TRUE(page.wait_button()->isEnabled());
  EXPECT_FALSE(settings.value("connectionAuth/v1/host").toString().contains("Password"));
  peer->setText(" exact Password ");
  redclaw::security::ConnectionCredential credential; QString error;
  ASSERT_TRUE(page.password_panel()->prepare(false, &credential, &error));
  EXPECT_EQ(credential.secret, " exact Password ");
  EXPECT_FALSE(settings.contains("connectionAuth/v1/peers/EF56GH78"));
  page.password_panel()->accepted();
  EXPECT_TRUE(settings.contains("connectionAuth/v1/peers/EF56GH78"));
  page.set_actions_enabled(false);
  EXPECT_FALSE(local->isEnabled()); EXPECT_FALSE(peer->isEnabled());
  page.set_actions_enabled(true);
  page.set_peer_code("ZZ11YY22"); EXPECT_TRUE(peer->text().isEmpty());
  page.set_peer_code("EF56GH78"); EXPECT_EQ(peer->text(), " exact Password ");
  page.findChild<QToolButton*>("peerConnectionPasswordVisibility")->click();
  EXPECT_EQ(peer->displayText(), " exact Password ");
  page.findChild<QPushButton*>("forgetConnectionPassword")->click();
  EXPECT_EQ(peer->echoMode(), QLineEdit::Password);
  EXPECT_TRUE(peer->text().isEmpty());
  EXPECT_FALSE(settings.contains("connectionAuth/v1/peers/EF56GH78"));
  redclaw::ui::ConnectionEntryPage restored;
  restored.password_panel()->set_settings(&settings); restored.set_local_code("AB12CD34");
  EXPECT_TRUE(restored.wait_button()->isEnabled());
  settings.setValue("connectionAuth/v1/host", "corrupted");
  restored.password_panel()->set_settings(&settings);
  EXPECT_FALSE(restored.wait_button()->isEnabled());
}

TEST(ConnectionEntryPage, PasswordVisibilityAndCompactLayout) {
  redclaw::ui::ConnectionEntryPage page;
  page.set_local_code("AB12CD34"); page.set_peer_code("EF56GH78");
  auto* local = page.findChild<QLineEdit*>("localConnectionPassword");
  auto* peer = page.findChild<QLineEdit*>("peerConnectionPassword");
  auto* local_toggle = page.findChild<QToolButton*>("localConnectionPasswordVisibility");
  auto* peer_toggle = page.findChild<QToolButton*>("peerConnectionPasswordVisibility");
  local->setText("Demo pass"); peer->setText("Peer demo");
  page.show(); QApplication::processEvents();
  EXPECT_EQ(local->displayText(), "*********");
  local->setCursorPosition(3); local_toggle->click();
  EXPECT_EQ(local->echoMode(), QLineEdit::Normal);
  EXPECT_EQ(local->text(), "Demo pass"); EXPECT_EQ(local->cursorPosition(), 3);
  EXPECT_EQ(peer->echoMode(), QLineEdit::Password);
  local->setSelection(7, -4); local_toggle->click();
  EXPECT_EQ(local->selectedText(), "o pa"); EXPECT_EQ(local->cursorPosition(), 3);
  peer_toggle->click(); page.set_peer_code("ZZ11YY22");
  EXPECT_EQ(peer->echoMode(), QLineEdit::Password);
  peer->setText("Peer demo"); peer_toggle->click();
  redclaw::security::ConnectionCredential credential; QString error;
  ASSERT_TRUE(page.password_panel()->prepare(false, &credential, &error));
  EXPECT_EQ(peer->echoMode(), QLineEdit::Password);
  local_toggle->click(); page.set_actions_enabled(false);
  EXPECT_EQ(local->echoMode(), QLineEdit::Password);
  EXPECT_FALSE(local_toggle->isEnabled()); EXPECT_FALSE(peer_toggle->isEnabled());
  page.set_actions_enabled(true);
  EXPECT_FALSE(page.network_settings_widget()->isVisible());
  EXPECT_EQ(local->nextInFocusChain(), local_toggle);
  const std::vector<QWidget*> focus_order = {local, local_toggle,
      page.findChild<QPushButton*>("saveConnectionPassword"), page.wait_button(),
      page.peer_code_input(), peer, peer_toggle,
      page.findChild<QPushButton*>("forgetConnectionPassword"), page.connect_button(),
      page.network_settings_toggle()};
  for (size_t i = 1; i < focus_order.size(); ++i) {
    auto* next = focus_order[i - 1]->nextInFocusChain();
    while (next != focus_order[i - 1] && !(next->focusPolicy() & Qt::TabFocus)) next = next->nextInFocusChain();
    EXPECT_EQ(next, focus_order[i]) << focus_order[i - 1]->objectName().toStdString()
                                  << " -> " << next->objectName().toStdString();
  }
  for (const auto size : {QSize(800, 600), QSize(900, 680)}) {
    page.resize(size); QApplication::processEvents();
    EXPECT_LE(page.minimumSizeHint().width(), size.width());
    EXPECT_LE(page.minimumSizeHint().height(), size.height());
    EXPECT_EQ(local->height(), page.peer_code_input()->height());
    EXPECT_EQ(peer->height(), page.peer_code_input()->height());
    EXPECT_LT(local->mapTo(&page, QPoint()).x(), peer->mapTo(&page, QPoint()).x());
    EXPECT_EQ(local->mapTo(&page, QPoint()).y(), peer->mapTo(&page, QPoint()).y());
    for (auto* field : {local, peer, page.peer_code_input()}) {
      EXPECT_LE(field->mapTo(&page, QPoint(field->width(), 0)).x(), page.width());
    }
    const auto evidence = qEnvironmentVariable("REDCLAW_UI_SCREENSHOT_DIR");
    if (!evidence.isEmpty()) {
      ASSERT_TRUE(page.grab().save(evidence + QString("/connection-%1x%2-%3.png")
          .arg(size.width()).arg(size.height()).arg(qEnvironmentVariable("QT_SCALE_FACTOR", "1"))));
    }
  }
}

TEST(ConnectionEntryPage, PasswordStorageWriteFailureKeepsWaitDisabled) {
  QTemporaryDir directory;
  QSettings settings(directory.path(), QSettings::IniFormat); // A directory is not a writable settings file.
  redclaw::ui::ConnectionEntryPage page;
  page.password_panel()->set_settings(&settings); page.set_local_code("AB12CD34");
  page.findChild<QLineEdit*>("localConnectionPassword")->setText("password");

  page.findChild<QPushButton*>("saveConnectionPassword")->click();
  QEventLoop loop; QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&] { if (page.findChild<QLineEdit*>("localConnectionPassword")->isEnabled()) loop.quit(); });
  timer.start(5); QTimer::singleShot(10000, &loop, &QEventLoop::quit); loop.exec();
  EXPECT_FALSE(page.password_panel()->host_ready());
  EXPECT_FALSE(page.wait_button()->isEnabled());
  EXPECT_TRUE(page.findChild<QLabel*>("statusBanner")->text().contains("Could not"));
}

TEST(ConnectionEntryPage, InvalidPeerCodeCannotStartConnection) {
  redclaw::ui::ConnectionEntryPage page;
  page.set_peer_code("ABC");
  EXPECT_FALSE(page.connect_button()->isEnabled());
  page.set_peer_code("ABC!2345");
  EXPECT_FALSE(page.connect_button()->isEnabled());
  const auto* helper = page.findChild<QLabel*>("fieldHelper");
  ASSERT_NE(helper, nullptr);
  EXPECT_EQ(helper->text(), "Use only letters A-Z and numbers 0-9.");
  EXPECT_FALSE(helper->isHidden());
}

TEST(ConnectionEntryPage, KeepsCollapsedSettingsDirectlyBelowConnectionCard) {
  redclaw::ui::ConnectionEntryPage page;
  page.resize(800, 600);
  page.show();
  QApplication::processEvents();

  ASSERT_NE(page.network_settings_toggle(), nullptr);
  ASSERT_NE(page.network_settings_widget(), nullptr);
  EXPECT_EQ(page.sizePolicy().verticalPolicy(), QSizePolicy::Fixed);
  EXPECT_GE(page.network_settings_layout()->contentsMargins().bottom(), 18);
  EXPECT_FALSE(page.network_settings_toggle()->isChecked());
  EXPECT_TRUE(page.network_settings_widget()->isHidden());
  const int settings_gap =
      page.network_settings_toggle()->geometry().top() - page.primary_card()->geometry().bottom();
  EXPECT_GE(settings_gap, 0);
  EXPECT_LE(settings_gap, 16);

  const int collapsed_height = page.sizeHint().height();
  page.network_settings_toggle()->setChecked(true);
  QApplication::processEvents();
  EXPECT_FALSE(page.network_settings_widget()->isHidden());
  EXPECT_GT(page.sizeHint().height(), collapsed_height);
}

TEST(ConnectionEntryPage, NetworkExitWheelDoesNotChangeSelection) {
  redclaw::ui::PageScrollComboBox combo;
  combo.addItems({"Automatic", "Ethernet", "Wi-Fi"});
  combo.setCurrentIndex(1);
  QWheelEvent wheel(
      QPointF(8.0, 8.0),
      QPointF(8.0, 8.0),
      QPoint(),
      QPoint(0, 120),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);

  QApplication::sendEvent(&combo, &wheel);
  EXPECT_EQ(combo.currentIndex(), 1);
  EXPECT_FALSE(wheel.isAccepted());
}

TEST(ControllerRemoteInputCapture, ComputesLetterboxedContentRectangle) {
  QWidget canvas;
  canvas.resize(800, 600);
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  capture.set_remote_frame_size(QSize(1920, 1080));

  EXPECT_EQ(capture.content_rect(), QRect(0, 75, 800, 450));
  std::uint16_t x = 0;
  std::uint16_t y = 0;
  EXPECT_FALSE(capture.map_content_position(QPointF(400, 20), &x, &y));
  EXPECT_FALSE(capture.map_content_position(QPointF(400, 560), &x, &y));
  EXPECT_TRUE(capture.map_content_position(QPointF(0, 75), &x, &y));
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 0);
  EXPECT_TRUE(capture.map_content_position(QPointF(799, 524), &x, &y));
  EXPECT_EQ(x, 65535);
  EXPECT_EQ(y, 65535);
  EXPECT_FALSE(capture.keyboard_target_is_active());
  capture.set_remote_frame_size(QSize());
  EXPECT_TRUE(capture.content_rect().isEmpty());
}

TEST(ControllerRemoteInputCapture, RestoresSameFrameGeometryAfterReconnectReset) {
  QWidget canvas;
  canvas.resize(800, 600);
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  const QSize remote_frame_size(1920, 1080);

  capture.set_remote_frame_size(remote_frame_size);
  ASSERT_FALSE(capture.content_rect().isEmpty());

  capture.set_remote_frame_size(QSize());
  ASSERT_TRUE(capture.content_rect().isEmpty());

  capture.set_remote_frame_size(remote_frame_size);
  EXPECT_EQ(capture.remote_frame_size(), remote_frame_size);
  EXPECT_EQ(capture.content_rect(), QRect(0, 75, 800, 450));
}

TEST(ControllerRemoteInputCapture, SuppressesOnlyRedClawInjectedMouseLoopback) {
  constexpr auto marker = redclaw::input::kRedClawInputExtraInfo;
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseMove, marker));
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseButtonPress, marker));
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseButtonDblClick, marker));
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseButtonRelease, marker));
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::Wheel, marker));

  EXPECT_FALSE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseMove, marker ^ 1U));
  EXPECT_FALSE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::KeyPress, marker));
}

TEST(ControllerRemoteInputCapture, CombinesLocalSuspensionReasonsWithoutEndingIntent) {
  QWidget canvas;
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  int forwarding_changes = 0;
  capture.set_forwarding_changed_callback([&forwarding_changes]() { ++forwarding_changes; });

  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kWindowInactive,
      true);
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kGeometryTransaction,
      true);
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kLocalUiFocus,
      true);
  EXPECT_EQ(
      capture.local_suspension_reason(),
      "window_inactive,geometry_transaction,local_ui_focus");
  EXPECT_FALSE(capture.input_forwarding());
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kWindowInactive,
      false);
  EXPECT_EQ(capture.local_suspension_reason(), "geometry_transaction,local_ui_focus");
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kGeometryTransaction,
      false);
  EXPECT_EQ(capture.local_suspension_reason(), "local_ui_focus");
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kLocalUiFocus,
      false);
  EXPECT_TRUE(capture.local_suspension_reason().isEmpty());
  EXPECT_EQ(forwarding_changes, 6);
  EXPECT_FALSE(capture.control_enabled());
}

TEST(ControllerRemoteInputCapture, LocalPanelFocusOwnsKeyboardUntilCanvasClick) {
  QWidget playback_window;
  QWidget canvas(&playback_window);
  QPlainTextEdit local_editor(&playback_window);
  canvas.setGeometry(0, 0, 600, 500);
  local_editor.setGeometry(600, 0, 240, 500);
  playback_window.resize(840, 500);
  playback_window.show();
  canvas.show();
  local_editor.show();
  QApplication::processEvents();

  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  QMouseEvent local_press(
      QEvent::MouseButtonPress, QPointF(20, 20), QPointF(20, 20),
      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&local_editor, &local_press);
  EXPECT_TRUE(capture.local_suspension_reason().contains("local_ui_focus"));
  EXPECT_FALSE(capture.keyboard_target_is_active());

  QMouseEvent canvas_press(
      QEvent::MouseButtonPress, QPointF(100, 100), QPointF(100, 100),
      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&canvas, &canvas_press);
  EXPECT_FALSE(capture.local_suspension_reason().contains("local_ui_focus"));
}

TEST(ControllerRemoteInputCapture, DisabledCanvasClickIsConsumedAndCounted) {
  QWidget playback_window;
  QWidget canvas(&playback_window);
  playback_window.resize(800, 600);
  canvas.setGeometry(0, 0, 800, 600);
  playback_window.show();
  canvas.show();
  QApplication::processEvents();
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  int hints = 0;
  int sent = 0;
  capture.set_blocked_click_callback([&hints]() { ++hints; });
  capture.set_send_message_callback(
      [&sent](const redclaw::protocol::StreamControlMessageV1&, QString*) {
        ++sent;
        return true;
      });
  QMouseEvent press(
      QEvent::MouseButtonPress,
      QPointF(400, 300),
      QPointF(400, 300),
      Qt::LeftButton,
      Qt::LeftButton,
      Qt::NoModifier);

  EXPECT_TRUE(QApplication::sendEvent(&canvas, &press));
  EXPECT_EQ(hints, 1);
  EXPECT_EQ(capture.blocked_control_click_hint_count(), 1U);
  EXPECT_EQ(sent, 0);
}

TEST(PlaybackControlHintOverlay, IsMouseTransparentAndReusesOneTimedSurface) {
  QWidget playback_window;
  QWidget canvas(&playback_window);
  playback_window.resize(800, 600);
  canvas.setGeometry(0, 0, 800, 520);
  playback_window.show();
  canvas.show();
  QApplication::processEvents();

  redclaw::ui::PlaybackControlHintOverlay overlay(&canvas);
  overlay.show_hint(QString::fromUtf8("未开始控制，请点击 Start Control"), 2000);
  EXPECT_TRUE(overlay.testAttribute(Qt::WA_TransparentForMouseEvents));
  EXPECT_EQ(overlay.focusPolicy(), Qt::NoFocus);
  EXPECT_TRUE(overlay.isVisible());
  EXPECT_EQ(overlay.message(), QString::fromUtf8("未开始控制，请点击 Start Control"));
  overlay.show_hint(QString::fromUtf8("当前为仅观看模式"), 2000);
  EXPECT_TRUE(overlay.isVisible());
  EXPECT_EQ(overlay.message(), QString::fromUtf8("当前为仅观看模式"));
  overlay.hide_control_hint();
  EXPECT_FALSE(overlay.isVisible());
}

TEST(PlaybackControlHintOverlay, FrozenFrameHintCancelsPreviousTimeout) {
  QWidget canvas;
  canvas.resize(800, 520);
  canvas.show();
  redclaw::ui::PlaybackControlHintOverlay overlay(&canvas);
  overlay.show_hint("Control is paused", 1);
  overlay.show_hint("Disconnected. Last frame retained.", 0);
  QEventLoop wait;
  QTimer::singleShot(30, &wait, &QEventLoop::quit);
  wait.exec();
  EXPECT_TRUE(overlay.isVisible());
  EXPECT_EQ(overlay.message(), "Disconnected. Last frame retained.");
  overlay.show_hint("Click Start Control", 1);
  EXPECT_EQ(overlay.message(), "Disconnected. Last frame retained.");
  overlay.hide_persistent_hint();
  EXPECT_FALSE(overlay.isVisible());
  overlay.show_hint("Control not started", 2000);
  overlay.hide_persistent_hint();
  EXPECT_TRUE(overlay.isVisible());
}

#if defined(_WIN32)
TEST(ControllerRemoteInputCapture, ClipboardCallbackWithholdsPasteAndRepeatUntilKeyUp) {
  QWidget window;
  QWidget canvas(&window);
  window.resize(640, 480); canvas.setGeometry(0, 0, 640, 480);
  window.show(); canvas.show(); QApplication::processEvents();
  const auto hwnd = reinterpret_cast<HWND>(window.winId());
  SetForegroundWindow(hwnd); QApplication::processEvents();
  if (GetForegroundWindow() != hwnd) GTEST_SKIP() << "Foreground ownership unavailable for the input callback fixture.";
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas, &window);
  capture.set_remote_frame_size({640, 480}); capture.set_desktop_geometry_revision(1);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback([&](const auto& message, QString*) { sent.push_back(message); return true; });
  unsigned pastes = 0;
  capture.set_clipboard_paste_callback([&](std::uint32_t) {
    ++pastes; capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, true);
  });
  QString error; ASSERT_TRUE(capture.activate(&error)) << error.toStdString();
  ASSERT_TRUE(capture.clipboard_paste_context_valid());
  const auto key = [&](UINT message, DWORD vk, DWORD scan) {
    KBDLLHOOKSTRUCT event{}; event.vkCode = vk; event.scanCode = scan;
    return capture.handle_low_level_keyboard(message, reinterpret_cast<std::uintptr_t>(&event));
  };
  EXPECT_EQ(key(WM_KEYDOWN, VK_LCONTROL, 0x1d), 1);
  EXPECT_EQ(key(WM_KEYDOWN, 'V', 0x2f), 1); EXPECT_EQ(pastes, 1U);
  EXPECT_TRUE(capture.control_enabled()); EXPECT_FALSE(capture.input_forwarding());
  EXPECT_TRUE(capture.clipboard_paste_context_valid());
  EXPECT_EQ(key(WM_KEYDOWN, 'V', 0x2f), 1); EXPECT_EQ(pastes, 1U);
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, false);
  EXPECT_EQ(key(WM_KEYDOWN, 'V', 0x2f), 1); EXPECT_EQ(pastes, 1U);
  EXPECT_EQ(key(WM_KEYUP, 'V', 0x2f), 1);
  EXPECT_EQ(key(WM_KEYUP, VK_LCONTROL, 0x1d), 1);
  EXPECT_EQ(key(WM_KEYDOWN, VK_LSHIFT, 0x2a), 1);
  EXPECT_EQ(key(WM_KEYDOWN, VK_INSERT, 0x52), 1); EXPECT_EQ(pastes, 2U);
  EXPECT_EQ(key(WM_KEYDOWN, VK_INSERT, 0x52), 1); EXPECT_EQ(pastes, 2U);
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, false);
  EXPECT_EQ(key(WM_KEYUP, VK_INSERT, 0x52), 1);
  for (const auto& message : sent) {
    EXPECT_NE(message.type, redclaw::protocol::StreamControlMessageTypeV1::kInputReleaseAll);
    for (const auto& event : message.input_events) {
      EXPECT_NE(event.virtual_key, 'V'); EXPECT_NE(event.virtual_key, VK_INSERT);
    }
  }
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kLocalUiFocus, true);
  EXPECT_FALSE(capture.clipboard_paste_context_valid());
  EXPECT_EQ(key(WM_KEYDOWN, 'V', 0x2f), 0); EXPECT_EQ(pastes, 2U);
  capture.pause(false, "clipboard callback fixture complete");
  // Calls the native callback directly; does not inject keys or publish clipboard data.
}
TEST(ControllerRemoteInputCapture, LocalSuspensionSendsEmptySyncWithoutEndingControl) {
  QWidget playback_window;
  QWidget canvas(&playback_window);
  canvas.resize(800, 600);
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  capture.set_remote_frame_size(QSize(1920, 1080));
  capture.set_desktop_geometry_revision(7);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback(
      [&sent](const redclaw::protocol::StreamControlMessageV1& message, QString*) {
        sent.push_back(message);
        return true;
      });

  QString error;
  ASSERT_TRUE(capture.activate(&error)) << error.toStdString();
  EXPECT_TRUE(capture.control_enabled());
  EXPECT_FALSE(capture.input_forwarding());
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kGeometryTransaction,
      true);
  ASSERT_FALSE(sent.empty());
  EXPECT_EQ(
      sent.back().type,
      redclaw::protocol::StreamControlMessageTypeV1::kInputStateSync);
  EXPECT_TRUE(sent.back().pressed_scan_codes.empty());
  EXPECT_EQ(sent.back().pressed_mouse_buttons, 0U);
  EXPECT_EQ(sent.back().desktop_geometry_revision, 7U);
  EXPECT_TRUE(capture.control_enabled());
  const std::size_t release_count = sent.size();
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kLocalUiFocus,
      true);
  capture.set_local_suspension(
      redclaw::ui::LocalInputSuspensionReason::kLocalUiFocus,
      true);
  EXPECT_EQ(sent.size(), release_count);
  capture.pause(false, "test complete");
}
TEST(ControllerRemoteInputCapture, NewControlGrantRetainsAnExistingTransferPause) {
  QWidget canvas;
  redclaw::ui::ControllerRemoteInputCapture capture(&canvas);
  capture.set_remote_frame_size({640, 480}); capture.set_desktop_geometry_revision(1);
  capture.set_send_message_callback([](const auto&, QString*) { return true; });
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, true);
  capture.begin_capture_region_change(2);
  QString error; ASSERT_TRUE(capture.activate(&error)) << error.toStdString();
  EXPECT_TRUE(capture.control_enabled()); EXPECT_FALSE(capture.input_forwarding());
  EXPECT_TRUE(capture.local_suspension_reason().contains("workspace_transfer_busy"));
  EXPECT_TRUE(capture.local_suspension_reason().contains("capture_region_change"));
  capture.confirm_capture_region_change(2, 2);
  capture.present_capture_region(2);
  EXPECT_FALSE(capture.local_suspension_reason().contains("capture_region_change"));
  EXPECT_TRUE(capture.local_suspension_reason().contains("workspace_transfer_busy"));
  capture.pause(false, "transfer grant fixture complete");
}

TEST(ControllerRemoteInputCapture, LongTransferDoesNotConsumeUnacknowledgedSyncCapacity) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  std::vector<redclaw::protocol::StreamControlMessageV1> sent;
  capture.set_send_message_callback([&](const auto& message, QString*) {
    sent.push_back(message); return true;
  });
  Peer::start(capture);
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, true);
  // Exercise 150 seconds of periodic sync callbacks without waiting or a peer.
  // Old Hosts intentionally do not ACK input while the transfer gate is held.
  for (int i = 0; i < 300; ++i)
    Peer::synchronize(capture);
  ASSERT_TRUE(capture.control_enabled());
  EXPECT_FALSE(capture.input_forwarding());
  ASSERT_EQ(sent.size(), 1U);
  EXPECT_EQ(sent.front().type, redclaw::protocol::StreamControlMessageTypeV1::kInputStateSync);
  EXPECT_TRUE(sent.front().pressed_scan_codes.empty());
  EXPECT_EQ(sent.front().pressed_mouse_buttons, 0U);
  capture.set_local_suspension(redclaw::ui::LocalInputSuspensionReason::kWorkspaceTransfer, false);
  const auto before = sent.size();
  Peer::synchronize(capture);
  EXPECT_TRUE(capture.control_enabled()); EXPECT_EQ(sent.size(), before + 1);
  capture.pause(false, "transfer duration fixture complete");
}

TEST(ControllerRemoteInputCapture, AcknowledgmentLimitStillStopsInputWithItsActualCause) {
  using Peer = redclaw::ui::ControllerRemoteInputCaptureTestPeer;
  redclaw::ui::ControllerRemoteInputCapture capture(nullptr);
  QString reason;
  std::vector<std::string> sources;
  capture.set_paused_callback([&](const QString& value, const auto& event) {
    reason = value;
    sources.emplace_back(event.source);
    EXPECT_EQ(event.last_ack_age_ms, -1);
    EXPECT_GE(event.last_sync_sent_age_ms, 0);
  });
  capture.set_send_message_callback([](const auto&, QString*) { return true; });
  Peer::start(capture);
  for (int i = 0; i <= 256; ++i) Peer::synchronize(capture);
  EXPECT_FALSE(capture.control_enabled());
  EXPECT_TRUE(reason.contains("acknowledgments stalled"));
  capture.pause(false, "late host status", "host_input_status");
  EXPECT_EQ(sources, (std::vector<std::string>{"ack_window_full"}));
}

TEST(ControllerRemoteInputCapture, ReadsLoopbackMarkerFromWindowsMessageQueue) {
  constexpr auto marker = redclaw::input::kRedClawInputExtraInfo;
  const LPARAM previous = SetMessageExtraInfo(static_cast<LPARAM>(marker));
  const auto observed = static_cast<std::uintptr_t>(GetMessageExtraInfo());
  (void)SetMessageExtraInfo(previous);

  EXPECT_EQ(observed, marker);
  EXPECT_TRUE(redclaw::ui::ControllerRemoteInputCapture::should_suppress_mouse_loopback(
      QEvent::MouseMove, observed));
}
#endif

TEST(StunServerPolicy, AutomaticUsesBoundedIndependentProviderPool) {
  const QStringList servers = redclaw::ui::resolve_ice_server_selection(
      redclaw::ui::default_stun_server_preset_id());
  EXPECT_EQ(servers.size(), 3);
  EXPECT_EQ(servers[0], "stun:stun.douyucdn.cn:18000");
  EXPECT_EQ(servers[1], "stun:stun.l.google.com:19302");
  EXPECT_EQ(servers[2], "stun:stun.cloudflare.com:3478");
}

TEST(StunServerPolicy, StrongDomesticCandidatesAreAvailableAsSingleProviders) {
  const auto& presets = redclaw::ui::stun_server_presets();
  const auto expect_single_provider = [&presets](const QString& id, const QString& uri) {
    const auto provider = std::find_if(presets.begin(), presets.end(), [&id](const auto& preset) {
      return preset.id == id;
    });
    ASSERT_NE(provider, presets.end());
    EXPECT_EQ(provider->server_uris, QStringList({uri}));
  };
  expect_single_provider("douyu", "stun:stun.douyucdn.cn:18000");
  expect_single_provider("hitv", "stun:stun.hitv.com:3478");
  expect_single_provider("bilibili", "stun:stun.chat.bilibili.com:3478");
  expect_single_provider("miwifi", "stun:stun.miwifi.com:3478");

  const auto tencent = std::find_if(presets.begin(), presets.end(), [](const auto& preset) {
    return preset.id == "tencent";
  });
  EXPECT_EQ(tencent, presets.end());

  for (const auto& preset : presets) {
    for (const QString& uri : preset.server_uris) {
      EXPECT_NE(uri, "stun:stun.qq.com:3478");
      EXPECT_FALSE(uri.contains("aliyun", Qt::CaseInsensitive));
    }
  }
}

TEST(StunServerPolicy, CustomEntriesAreTrimmedDeduplicatedAndPreserveTurn) {
  const QStringList servers = redclaw::ui::resolve_ice_server_selection(
      u"google",
      {
          " stun:stun.l.google.com:19302 ",
          "# local comment",
          "turn:user:password@relay.example.com:3478",
      });
  ASSERT_EQ(servers.size(), 2);
  EXPECT_EQ(servers[0], "stun:stun.l.google.com:19302");
  EXPECT_EQ(servers[1], "turn:user:password@relay.example.com:3478");
  EXPECT_EQ(redclaw::ui::match_stun_server_preset(servers),
            redclaw::ui::custom_stun_server_preset_id());
}

TEST(ConnectionEntryPage, FitsSupportedWindowSizesAndKeepsInputFocusExplicit) {
  redclaw::ui::ConnectionEntryPage page;
  page.set_local_code("AB12CD34");
  page.set_peer_code("EF56GH78");

  for (const QSize size : {QSize(900, 680), QSize(800, 600)}) {
    page.resize(size);
    page.show();
    QApplication::processEvents();
    EXPECT_LE(page.minimumSizeHint().width(), size.width());
    EXPECT_LE(page.minimumSizeHint().height(), size.height());
  }

  page.peer_code_input()->setFocus(Qt::TabFocusReason);
  QApplication::processEvents();
  EXPECT_TRUE(page.peer_code_input()->hasFocus());
  EXPECT_EQ(page.local_code_display()->focusPolicy(), Qt::NoFocus);

  page.set_actions_enabled(false);
  EXPECT_FALSE(page.peer_code_input()->isEnabled());
  EXPECT_FALSE(page.wait_button()->isEnabled());
  EXPECT_FALSE(page.connect_button()->isEnabled());
  EXPECT_FALSE(page.allow_remote_control_checkbox()->isEnabled());
  EXPECT_FALSE(page.allow_remote_agent_checkbox()->isEnabled());
  EXPECT_FALSE(page.allow_controller_agent_checkbox()->isEnabled());
}

TEST(ConnectionEntryPage, RemoteControlAuthorizationDefaultsFailClosed) {
  redclaw::ui::ConnectionEntryPage page;
  EXPECT_FALSE(page.allow_remote_control_checkbox()->isChecked());
  page.allow_remote_control_checkbox()->setChecked(true);
  EXPECT_TRUE(page.allow_remote_control_checkbox()->isChecked());
}

TEST(ConnectionEntryPage, RemoteAgentAuthorizationDefaultsFailClosed) {
  redclaw::ui::ConnectionEntryPage page;
  EXPECT_FALSE(page.allow_remote_agent_checkbox()->isChecked());
  page.allow_remote_agent_checkbox()->setChecked(true);
  EXPECT_TRUE(page.allow_remote_agent_checkbox()->isChecked());
  EXPECT_FALSE(page.allow_controller_agent_checkbox()->isChecked());
  page.allow_controller_agent_checkbox()->setChecked(true);
  page.allow_remote_agent_checkbox()->setChecked(false);
  EXPECT_TRUE(page.allow_controller_agent_checkbox()->isChecked());
}

TEST(ConnectionProgressPage, ShowsFourExplicitStatesAndActionCallbacks) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kController);
  model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
  model.apply(ConnectionFlowEvent::kFatalFailure, "No waiting device found");

  redclaw::ui::ConnectionProgressPage page(ConnectionFlowRole::kController);
  page.set_connection_code("AB12CD34");
  page.set_snapshot(model.snapshot());
  EXPECT_EQ(page.stage_count(), 4);
  EXPECT_EQ(page.findChildren<QLabel*>("connectionStageArrow").size(), 3);
  EXPECT_EQ(page.stage_state(0), ConnectionStageState::kComplete);
  EXPECT_EQ(page.stage_state(1), ConnectionStageState::kFailed);
  EXPECT_TRUE(page.phase_text().contains("Stage 2 of 4"));
  EXPECT_FALSE(page.retry_button()->isHidden());

  int retries = 0;
  int exits = 0;
  page.set_on_retry([&retries]() { ++retries; });
  page.set_on_exit([&exits]() { ++exits; });
  page.retry_button()->click();
  page.exit_button()->click();
  EXPECT_EQ(retries, 1);
  EXPECT_EQ(exits, 1);
}

TEST(ConnectionEntryPage, RepeatedStatusDoesNotInvalidateTheCurrentStyle) {
  redclaw::ui::ConnectionEntryPage page;
  page.resize(640, 700); page.show(); QCoreApplication::processEvents();
  page.set_status("Connected", "good");
  auto* label = page.findChild<QLabel*>("statusBanner");
  ASSERT_NE(label, nullptr);
  class StyleCounter final : public QObject {
  public:
    int changes = 0;
    bool eventFilter(QObject*, QEvent* event) override {
      if (event->type() == QEvent::StyleChange) ++changes;
      return false;
    }
  } counter;
  label->installEventFilter(&counter);
  for (int i = 0; i < 4; ++i) page.set_status("Connected", "good");
  EXPECT_EQ(counter.changes, 0);
  page.set_status("Reconnecting", "warn");
  EXPECT_GT(counter.changes, 0);
  EXPECT_EQ(label->text(), "Reconnecting");
}

TEST(ConnectionProgressPage, RepeatedSnapshotDoesNotRepolishStageSubtrees) {
  redclaw::ui::ConnectionProgressPage page(ConnectionFlowRole::kController);
  page.resize(820, 620); page.show(); QCoreApplication::processEvents();
  redclaw::ui::ConnectionFlowSnapshot snapshot;
  snapshot.status = ConnectionFlowStatus::kComplete;
  snapshot.stages.fill(ConnectionStageState::kComplete);
  page.set_snapshot(snapshot);
  class StyleCounter final : public QObject {
  public:
    int changes = 0;
    bool eventFilter(QObject*, QEvent* event) override {
      if (event->type() == QEvent::StyleChange) ++changes;
      return false;
    }
  } counter;
  for (auto* child : page.findChildren<QWidget*>()) child->installEventFilter(&counter);
  for (int i = 0; i < 4; ++i) page.set_snapshot(snapshot);
  EXPECT_EQ(counter.changes, 0);
  snapshot.stages[3] = ConnectionStageState::kFailed;
  page.set_snapshot(snapshot);
  EXPECT_GT(counter.changes, 0);
  EXPECT_EQ(page.stage_state(3), ConnectionStageState::kFailed);
}

TEST(ConnectionProgressPage, InitialNetworkFailureKeepsAutomaticRetryWithoutManualAction) {
  ConnectionFlowModel model;
  model.start(ConnectionFlowRole::kController);
  redclaw::ui::ConnectionProgressPage page(ConnectionFlowRole::kController);
  for (int attempt = 1; attempt <= 30; ++attempt) {
    model.apply(ConnectionFlowEvent::kRemoteDescriptionApplied);
    const auto waiting = redclaw::ui::classify_connection_flow_line(
        u"Runtime ICE state failed; DHT retry remains active role=controller",
        ConnectionFlowRole::kController);
    ASSERT_TRUE(waiting.matched);
    model.apply(waiting.event);
    model.apply(waiting.event);  // A repeated observation is not another attempt.
    page.set_snapshot(model.snapshot());
    EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kRetryWaiting);
    EXPECT_EQ(model.snapshot().attempt, attempt);
    EXPECT_TRUE(page.phase_text().contains("retrying automatically"));
    EXPECT_TRUE(page.retry_button()->isHidden());
    EXPECT_FALSE(page.retry_button()->isEnabled());
    EXPECT_TRUE(page.exit_button()->isEnabled());
    const auto retry = redclaw::ui::classify_connection_flow_line(
        u"Runtime rebuilding signaling session role=controller attempt=next",
        ConnectionFlowRole::kController);
    ASSERT_TRUE(retry.matched);
    model.apply(retry.event);
  }
  model.observe_transport(true, true);
  model.apply(ConnectionFlowEvent::kFirstFrameReady);
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kComplete);
  EXPECT_FALSE(model.snapshot().can_retry);

  model.begin_stopping();
  model.apply(ConnectionFlowEvent::kRetryWaiting);
  model.apply(ConnectionFlowEvent::kAutomaticRetry);
  page.set_snapshot(model.snapshot());
  EXPECT_EQ(model.snapshot().status, ConnectionFlowStatus::kStopping);
  EXPECT_TRUE(page.retry_button()->isHidden());
}

TEST(ConnectionProgressPage, BothRolesFitMinimumSupportedWindow) {
  ConnectionFlowModel controller_model;
  controller_model.start(ConnectionFlowRole::kController);
  ConnectionFlowModel host_model;
  host_model.start(ConnectionFlowRole::kHost);

  redclaw::ui::ConnectionProgressPage controller(ConnectionFlowRole::kController);
  redclaw::ui::ConnectionProgressPage host(ConnectionFlowRole::kHost);
  for (auto* page : {&controller, &host}) {
    page->set_connection_code("AB12CD34");
    page->set_snapshot(page == &controller ? controller_model.snapshot() : host_model.snapshot());
    page->resize(800, 600);
    page->show();
    QApplication::processEvents();
    EXPECT_EQ(page->stage_count(), 4);
    EXPECT_EQ(page->findChildren<QLabel*>("connectionStageArrow").size(), 3);
    EXPECT_LE(page->minimumSizeHint().width(), 800);
    EXPECT_LE(page->minimumSizeHint().height(), 600);
  }
}

}  // namespace


#include "window_stall_dump.h"
class TimedTestApplication final : public QApplication {
public:
  using QApplication::QApplication;
  qint64 paint_us = 0;
  qint64 paint_count = 0;
  WindowStallDump stall_dump;
  static qint64 thread_cpu_us() {
#ifdef _WIN32
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) {
      return static_cast<qint64>(((static_cast<std::uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime)
          + ((static_cast<std::uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime)) / 10;
    }
#endif
    return 0;
  }
  bool notify(QObject* receiver, QEvent* event) override {
    if (!qEnvironmentVariableIsSet("REDCLAW_UI_EVENT_PROBE"))
      return QApplication::notify(receiver, event);
    const int type = static_cast<int>(event->type());
    const QByteArray name = receiver->metaObject()->className();
    const auto paint_before = paint_us;
    const auto count_before = paint_count;
    const auto cpu_before = thread_cpu_us();
    QElapsedTimer elapsed;
    elapsed.start();
    if (type == QEvent::UpdateRequest) stall_dump.begin();
    const bool result = QApplication::notify(receiver, event);
    if (type == QEvent::UpdateRequest) stall_dump.end();
    if (type == 12) { paint_us += elapsed.nsecsElapsed() / 1000; ++paint_count; }
    if (elapsed.elapsed() > 100)
      std::fprintf(stderr, "UI event type=%d class=%s duration_ms=%lld cpu_ms=%lld paint_ms=%lld paint_count=%lld\n",
          type, name.constData(), elapsed.elapsed(), (thread_cpu_us() - cpu_before) / 1000,
          (paint_us - paint_before) / 1000, paint_count - count_before);
    return result;
  }
};

int run_runtime_stdio_fixture(const char* mode);
#if defined(_WIN32) && defined(_DEBUG)
int run_private_startup_fixture(int argc, char** argv);
#endif
int main(int argc, char** argv) {
#if defined(_WIN32) && defined(_DEBUG)
  if (argc == 3 && std::string_view(argv[1]) == "--private-startup-fixture") return run_private_startup_fixture(argc, argv);
#endif
  if (argc == 3 && std::string_view(argv[1]) == "--stdio-fixture") return run_runtime_stdio_fixture(argv[2]);
  TimedTestApplication application(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
