#include "redclaw/net/net_module.h"
#include "redclaw/net/desktop_egress.h"
#include <rcp2p/peer.h>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace redclaw::net {

bool desktop_video_track_enabled() {
#if defined(RCP2P_VIDEO_TRACK_V1)
    constexpr bool supported = true;
#else
    // A forced request on an older SDK still reports video_track_sdk_unavailable.
    constexpr bool supported = false;
#endif
    static const bool enabled = desktop_flag_enabled("REDCLAW_RTP_VIDEO", supported);
    return enabled;
}

namespace {
template<class Fn>
auto call(std::string *detail, Fn&& fn) {
    rcp2p_error e;
    auto result = fn(detail ? &e : nullptr);
    if (detail) *detail = e.detail;
    return result;
}
template<class Fn>
void subscribe(rcp2p_peer *peer, int type, Fn&& fn) {
    auto *context = new Fn(std::move(fn));
    auto invoke = [](void *ctx, const rcp2p_peer_event *event) noexcept {
        try { (*static_cast<Fn*>(ctx))(*event); } catch (...) {}
    };
    if (!rcp2p_peer_subscribe(peer, type, invoke, context, [](void *ctx) { delete static_cast<Fn*>(ctx); }))
        throw std::runtime_error("sdk_callback_registration_failed");
}
}

class IceConnectivityWrapper::Impl {
public:
    explicit Impl(PeerAuthentication mode) : peer(rcp2p_peer_create(mode == PeerAuthentication::kExternal)) {
        if (!peer) throw std::runtime_error("sdk_peer_create_failed");
    }
    ~Impl() { rcp2p_peer_destroy(peer); }
    rcp2p_peer *peer;
};
IceConnectivityWrapper::IceConnectivityWrapper(PeerAuthentication mode) : impl_(std::make_shared<Impl>(mode)) {}
IceConnectivityWrapper::~IceConnectivityWrapper() = default;
bool IceConnectivityWrapper::requireConnectionAuthentication(security::ConnectionCredential credential) {
    const bool ok = rcp2p_peer_auth(impl_->peer, credential.host, credential.secret.c_str()) != 0;
    security::erase_secret(credential.secret);
    return ok;
}
security::ConnectionAuthState IceConnectivityWrapper::authenticationState(std::string *detail) {
    return security::ConnectionAuthState(call(detail, [&](auto e){ return rcp2p_peer_auth_state(impl_->peer, e); }));
}
bool IceConnectivityWrapper::videoTrackActive() const {
#if defined(RCP2P_VIDEO_TRACK_V1)
    return rcp2p_peer_video_active_v1(impl_->peer) != 0;
#else
    return false;
#endif
}
bool IceConnectivityWrapper::startGathering(const IceGatheringConfig& c, std::string *detail) {
#if defined(RCP2P_VIDEO_TRACK_V1)
    rcp2p_peer_enable_video_v1(impl_->peer, c.video_track);
#else
    if (c.video_track) {
        if (detail) *detail = "video_track_sdk_unavailable";
        return false;
    }
#endif
    std::vector<const char*> servers;
    for (const auto& server : c.ice_servers) servers.push_back(server.c_str());
    std::vector<int32_t> channels;
    for (auto k : c.data_channels) channels.push_back(int32_t(k));
    rcp2p_peer_config cfg{};
    cfg.struct_size = sizeof(cfg);
    cfg.servers = servers.data();
    cfg.server_count = servers.size();
    cfg.bind_address = c.bind_address.c_str();
    if (c.udp_port_mapping) {
        const auto& m = *c.udp_port_mapping;
        cfg.internal_address = m.internal_address.c_str();
        cfg.internal_port = m.internal_port;
        cfg.external_address = m.external_address.c_str();
        cfg.external_port = m.external_port;
    }
    cfg.port_begin = c.port_range_begin;
    cfg.port_end = c.port_range_end;
    cfg.initial_check_ms = c.initial_check_window_ms;
    cfg.enable_tcp = c.enable_ice_tcp;
    cfg.offer = c.initiate_offer;
    cfg.channels = channels.data();
    cfg.channel_count = channels.size();
    return call(detail, [&](auto e){ return rcp2p_peer_start(impl_->peer, &cfg, e); }) != 0;
}
bool IceConnectivityWrapper::reserveFixedUdpPort(uint16_t port, const std::string& address, std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_reserve(impl_->peer, port, address.c_str(), e); }) != 0;
}
bool IceConnectivityWrapper::emitLocalDescription(std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_emit_description(impl_->peer, e); }) != 0;
}
bool IceConnectivityWrapper::sendDataChannelMessage(DataChannelKind k, const std::string& message, std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_send(impl_->peer, int(k), 0, reinterpret_cast<const uint8_t*>(message.data()), message.size(), nullptr, e); }) != 0;
}
bool IceConnectivityWrapper::ensureDataChannel(DataChannelKind k, std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_channel_open(impl_->peer, int(k), e); }) != 0;
}
bool IceConnectivityWrapper::closeDataChannel(DataChannelKind k, std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_channel_close(impl_->peer, int(k), e); }) != 0;
}
bool IceConnectivityWrapper::setDataChannelBufferedAmountLowThreshold(DataChannelKind k, size_t threshold, std::string *detail) {
    return call(detail, [&](auto e){ return rcp2p_peer_threshold(impl_->peer, int(k), threshold, e); }) != 0;
}
RemoteCandidateApplyOutcome IceConnectivityWrapper::tryApplyRemoteCandidate(const std::string& sdp, const std::string& mid, std::string *detail) {
    return RemoteCandidateApplyOutcome(call(detail, [&](auto e){ return rcp2p_peer_candidate(impl_->peer, sdp.c_str(), mid.c_str(), e); }));
}
bool IceConnectivityWrapper::applyRemoteCandidate(const std::string& sdp, const std::string& mid, std::string *detail) {
    return tryApplyRemoteCandidate(sdp, mid, detail) == RemoteCandidateApplyOutcome::kApplied;
}
bool IceConnectivityWrapper::applyRemoteDescription(const std::string& sdp, bool offer, std::string *detail, bool answer) {
    return call(detail, [&](auto e){ return rcp2p_peer_description(impl_->peer, sdp.c_str(), offer, answer, e); }) != 0;
}
void IceConnectivityWrapper::onConnectionStateChanged(ConnectionStateChangedCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_STATE, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_STATE, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(IceConnectionState(e.kind)); });
}
void IceConnectivityWrapper::onGatheringStateChanged(GatheringStateChangedCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_GATHERING, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_GATHERING, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(IceGatheringState(e.kind)); });
}
void IceConnectivityWrapper::onLocalCandidate(LocalCandidateCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_CANDIDATE, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_CANDIDATE, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(e.text, e.mid); });
}
void IceConnectivityWrapper::onLocalDescription(LocalDescriptionCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_DESCRIPTION, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_DESCRIPTION, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(e.text, e.kind != 0); });
}
void IceConnectivityWrapper::onDataChannelOpen(DataChannelOpenCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_OPEN, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_OPEN, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(DataChannelKind(e.kind)); });
}
void IceConnectivityWrapper::onDataChannelClosed(DataChannelClosedCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_CLOSED, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_CLOSED, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(DataChannelKind(e.kind)); });
}
void IceConnectivityWrapper::onDataChannelMessage(DataChannelMessageCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_TEXT, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_TEXT, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(DataChannelKind(e.kind), std::string(reinterpret_cast<const char*>(e.bytes), e.size)); });
}
void IceConnectivityWrapper::onDataChannelBinaryMessage(DataChannelBinaryMessageCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_BINARY, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_BINARY, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(DataChannelKind(e.kind), std::span<const uint8_t>(e.bytes, e.size)); });
}
void IceConnectivityWrapper::onDataChannelWritable(DataChannelWritableCallback fn) {
    if (!fn) {
        rcp2p_peer_subscribe(impl_->peer, RCP2P_PEER_WRITABLE, nullptr, nullptr, nullptr);
        return;
    }
    subscribe(impl_->peer, RCP2P_PEER_WRITABLE, [fn=std::move(fn)](const rcp2p_peer_event& e) { fn(DataChannelKind(e.kind)); });
}
bool IceConnectivityWrapper::sendDataChannelBinaryMessage(DataChannelKind k, std::span<const uint8_t> bytes, std::string *detail, DataChannelSendOutcome *outcome) {
    rcp2p_send_info result{};
    bool ok = call(detail, [&](auto e){ return rcp2p_peer_send(impl_->peer, int(k), 1, bytes.data(), bytes.size(), &result, e); }) != 0;
    if (outcome) *outcome = {DataChannelSendDisposition(result.queued), result.buffered};
    return ok;
}
bool IceConnectivityWrapper::getDataChannelTransportStats(DataChannelKind k, DataChannelTransportStats *stats, std::string *detail) const {
    rcp2p_channel_stats s{};
    bool ok = call(detail, [&](auto e){ return rcp2p_peer_channel_stats(impl_->peer, int(k), stats ? &s : nullptr, e); }) != 0;
    if (stats) *stats = {s.available != 0, s.open != 0, s.blocked != 0, s.buffered, s.available_bytes, s.max_message, s.low_threshold};
    return ok;
}
std::function<bool(std::span<const uint8_t>)> IceConnectivityWrapper::bindDataChannelBinarySender(DataChannelKind k) {
    auto sender = std::shared_ptr<rcp2p_sender>(rcp2p_peer_bind_sender(impl_->peer, int(k)), rcp2p_sender_destroy);
    if (!sender) return {};
    return [sender=std::move(sender)](std::span<const uint8_t> bytes) { return rcp2p_sender_send(sender.get(), bytes.data(), bytes.size()) != 0; };
}
IceConnectionState IceConnectivityWrapper::connection_state() const { return IceConnectionState(rcp2p_peer_state(impl_->peer)); }
void IceConnectivityWrapper::close() { rcp2p_peer_close(impl_->peer); }
bool IceConnectivityWrapper::retireAndDrain() { return rcp2p_peer_retire(impl_->peer) != 0; }
bool IceConnectivityWrapper::shutdown() { return rcp2p_peer_shutdown(impl_->peer) != 0; }
TransportDiagnostics IceConnectivityWrapper::diagnostics() const {
    TransportDiagnostics result;
    rcp2p_diag_counts counts{};
    rcp2p_peer_diagnostics(impl_->peer, &counts, [](void *ctx, int group, const rcp2p_diag_event *v) {
        auto& out = *static_cast<TransportDiagnostics*>(ctx);
        TransportDiagnosticEvent e{v->sequence, v->steady_ms, v->peer_generation, v->channel_generation,
            TransportDiagnosticLayer(v->layer), std::nullopt, v->native_state, v->failure != 0, v->reason,
            v->pair_id, v->local_type, v->remote_type, v->occurrences};
        if (v->channel >= 0) e.channel = DataChannelKind(v->channel);
        if (group == 0) out.first_failure = std::move(e);
        else if (group == 1) out.recent_events.push_back(std::move(e));
        else out.candidate_events.push_back(std::move(e));
    }, &result);
    result.event_sequence = counts.sequence;
    result.ignored_stale_callbacks = counts.stale;
    result.callback_failures = counts.failures;
    result.ice_check_generation = counts.generation;
    std::copy_n(counts.totals, result.ice_check_totals.size(), result.ice_check_totals.begin());
    return result;
}
std::string_view module_name() { return "net"; }

DataChannelDeliveryPolicy data_channel_delivery_policy(DataChannelKind kind) {
    if (kind == DataChannelKind::kMedia) {
        return DataChannelDeliveryPolicy{
            .reliable = false,
            .ordered = true,
            .max_retransmits = 0,
        };
    }
    if (kind == DataChannelKind::kNavigation) {
        return DataChannelDeliveryPolicy{
            .reliable = false,
            .ordered = false,
            .max_retransmits = 0,
        };
    }
    if (kind == DataChannelKind::kAudio) {
        return DataChannelDeliveryPolicy{
            .reliable = false,
            .ordered = false,
            .max_retransmits = 0,
        };
    }
    return DataChannelDeliveryPolicy{};
}


std::string_view ice_check_kind_name(IceCheckKind kind) {
    static constexpr std::array<std::string_view, kIceCheckKindCount> names = {
        "request_tx", "response_tx", "request_rx", "response_rx", "validation_failed",
        "transaction_unmatched", "check_timeout", "nomination_tx", "nomination_rx",
        "send_failed", "credentials_missing", "socket_rx", "socket_rx_peer", "socket_rx_server",
        "socket_rx_unknown", "socket_io_failed", "non_stun_preselection", "stun_parse_failed",
        "state_ignored", "remote_address_unmatched", "stun_server_response", "peer_stun_parsed",
        "local_candidate_socket_match", "local_candidate_socket_mismatch",
        "send_target_match", "send_target_mismatch", "socket_ready", "udp_ignored_connreset",
        "udp_ignored_netreset", "udp_ignored_connrefused", "udp_error_observation_ready"};
    const auto index = static_cast<std::size_t>(kind);
    return index < names.size() ? names[index] : "unknown";
}

std::string choose_preferred_stun_server(
    const std::vector<std::string>& ordered_stun_server_uris,
    std::span<const StunServerProbeResult> probe_results) {
    if (ordered_stun_server_uris.empty()) {
        return {};
    }

    const auto primary_response = std::find_if(
        probe_results.begin(),
        probe_results.end(),
        [&ordered_stun_server_uris](const StunServerProbeResult& probe) {
            return probe.responded && probe.server_uri == ordered_stun_server_uris.front();
        });
    if (primary_response != probe_results.end()) {
        return ordered_stun_server_uris.front();
    }

    const StunServerProbeResult* best = nullptr;
    std::size_t best_order = ordered_stun_server_uris.size();
    for (const auto& probe : probe_results) {
        if (!probe.responded) {
            continue;
        }
        const auto ordered = std::find(
            ordered_stun_server_uris.begin(),
            ordered_stun_server_uris.end(),
            probe.server_uri);
        if (ordered == ordered_stun_server_uris.end()) {
            continue;
        }
        const std::size_t order = static_cast<std::size_t>(ordered - ordered_stun_server_uris.begin());
        if (best == nullptr
            || probe.response_time_ms < best->response_time_ms
            || (probe.response_time_ms == best->response_time_ms && order < best_order)) {
            best = &probe;
            best_order = order;
        }
    }
    return best != nullptr ? best->server_uri : ordered_stun_server_uris.front();
}
} // namespace redclaw::net
