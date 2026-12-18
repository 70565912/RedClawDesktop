#pragma once

#include "redclaw/protocol/stream_control_protocol.h"
#include "runtime/input_control_boundary.h"

namespace redclaw::ui {

enum class ControllerInputActivation {
    kNone,
    kUserRequest,
    kAlreadyActive,
    kRecovery,
};

// Tracks the user's request within one authenticated desktop session. A
// retained request alone never authorizes local input capture or forwarding.
class ControllerInputIntent {
public:
    void request() {
        state_ = State::kStarting;
    }

    void cancel() {
        state_ = State::kOff;
        recovery_token_.clear();
    }

    // A replacement peer epoch always requires a new explicit request.
    [[nodiscard]] bool observe_peer_epoch(std::string_view epoch) {
        if (epoch == peer_epoch_) {
            return false;
        }
        const bool replaced = !peer_epoch_.empty();
        cancel();
        peer_epoch_ = epoch;
        return replaced;
    }

    void suspend_for_transport() {
        if (state_ == State::kStarting || state_ == State::kActive) {
            state_ = State::kAwaitingHostPause;
        }
    }

    void note_recovery_request_sent() {
        if (state_ == State::kRecovering) {
            state_ = State::kRecoveryRequested;
        }
    }

    void observe_pause(
        redclaw::protocol::RemoteInputControlStateV1 state,
        redclaw::protocol::RemoteInputStatusReasonV1 reason,
        bool authorized,
        std::string_view token) {
        using InputState = redclaw::protocol::RemoteInputControlStateV1;
        using Reason = redclaw::protocol::RemoteInputStatusReasonV1;
        if (!requested() || !authorized || state != InputState::kPaused
            || (reason != Reason::kLeaseExpired && reason != Reason::kQueueOverflow)
            || !token.starts_with(redclaw::runtime::kInputRecoveryRequestPrefix)) {
            cancel();
        } else if (token != recovery_token_) {
            recovery_token_ = token;
            state_ = State::kRecovering;
        }
    }

    // Call only for a fresh delivery from the current Host's control channel.
    [[nodiscard]] ControllerInputActivation confirm_active(std::string_view token) {
        switch (state_) {
        case State::kStarting:
            if (!token.empty()) {
                return ControllerInputActivation::kNone;
            }
            state_ = State::kActive;
            return ControllerInputActivation::kUserRequest;
        case State::kActive:
            return ControllerInputActivation::kAlreadyActive;
        case State::kRecoveryRequested:
            if (token != recovery_token_) {
                return ControllerInputActivation::kNone;
            }
            state_ = State::kActive;
            recovery_token_.clear();
            return ControllerInputActivation::kRecovery;
        case State::kOff:
        case State::kAwaitingHostPause:
        case State::kRecovering:
            return ControllerInputActivation::kNone;
        }
        return ControllerInputActivation::kNone;
    }

    [[nodiscard]] bool requested() const {
        return state_ != State::kOff;
    }

    [[nodiscard]] bool recovering() const {
        return state_ == State::kAwaitingHostPause || can_request_recovery();
    }

    [[nodiscard]] bool can_request_recovery() const {
        return state_ == State::kRecovering || state_ == State::kRecoveryRequested;
    }

    [[nodiscard]] bool request_pending() const {
        return state_ == State::kStarting || state_ == State::kRecoveryRequested;
    }

    // Borrowed values for a Start retry. Copy into the outgoing message
    // before observing another Host status or changing the intent.
    [[nodiscard]] std::string_view recovery_token() const { return recovery_token_; }
    [[nodiscard]] std::string_view peer_epoch() const { return peer_epoch_; }

private:
    enum class State {
        kOff,
        kStarting,
        kActive,
        kAwaitingHostPause,
        kRecovering,
        kRecoveryRequested,
    };

    State state_ = State::kOff;
    std::string peer_epoch_;
    std::string recovery_token_;
};

}  // namespace redclaw::ui
