#include "redclaw/service/dht_rendezvous.h"
#include "redclaw/service/upnp_port_mapping.h"
#include <rcp2p/discovery.h>
#include <stdexcept>

namespace redclaw::service {
struct LibtorrentDhtRendezvousStore::Impl {
    rcp2p_dht *handle = nullptr;
    ~Impl() { rcp2p_dht_destroy(handle); }
};
LibtorrentDhtRendezvousStore::LibtorrentDhtRendezvousStore(LibtorrentDhtRendezvousStoreOptions o)
    : impl_(std::make_unique<Impl>()) {
    std::vector<const char*> nodes;
    for (const auto& node : o.bootstrap_nodes) nodes.push_back(node.c_str());
    rcp2p_dht_options opts{sizeof(opts), nodes.data(), nodes.size(), o.listen_address.c_str(), o.listen_ipv6_address.c_str(),
        o.listen_port, o.publish_timeout_milliseconds, o.fetch_timeout_milliseconds, o.enable_ipv6};
    impl_->handle = rcp2p_dht_create(&opts, nullptr);
    if (!impl_->handle) throw std::runtime_error("dht_listener_initialization_failed");
}
LibtorrentDhtRendezvousStore::~LibtorrentDhtRendezvousStore() = default;
void LibtorrentDhtRendezvousStore::advance() { rcp2p_dht_advance(impl_->handle); }
void LibtorrentDhtRendezvousStore::pump_alerts(std::chrono::milliseconds ms) {
    rcp2p_dht_pump(impl_->handle, static_cast<int32_t>(ms.count()));
}
int LibtorrentDhtRendezvousStore::listen_port() const { return rcp2p_dht_port(impl_->handle); }
DhtPublishResult LibtorrentDhtRendezvousStore::publish(const DhtEncryptedRecord& r, std::string_view token, std::string *detail) {
    rcp2p_error error{};
    rcp2p_record record{r.topic_hex.c_str(), r.lane.c_str(), reinterpret_cast<const uint8_t*>(r.encrypted_blob.data()),
                        r.encrypted_blob.size(), r.revision, r.expires_at_unix};
    auto v = rcp2p_dht_publish(impl_->handle, &record, std::string(token).c_str(), detail ? &error : nullptr);
    if (detail) *detail = error.detail;
    DhtPublishResult result{DhtPublishState(v.state), DhtPublishFailure(v.failure)};
    result.expires_at_unix = v.expires;
    return result;
}
std::optional<DhtEncryptedRecord> LibtorrentDhtRendezvousStore::fetch(std::string_view topic, std::string_view lane,
        uint64_t after, std::string_view token, std::string *detail) {
    std::optional<DhtEncryptedRecord> result;
    rcp2p_error error{};
    rcp2p_dht_fetch(impl_->handle, std::string(topic).c_str(), std::string(lane).c_str(), after, std::string(token).c_str(),
        [](void *ctx, const rcp2p_record *r) {
            *static_cast<std::optional<DhtEncryptedRecord>*>(ctx) = DhtEncryptedRecord{r->topic, r->lane,
                std::string(reinterpret_cast<const char*>(r->blob), r->size), r->revision, r->expires};
        }, &result, detail ? &error : nullptr);
    if (detail) *detail = error.detail;
    return result;
}
LibtorrentDhtDiagnosticsSnapshot LibtorrentDhtRendezvousStore::diagnostics_snapshot() const {
    LibtorrentDhtDiagnosticsSnapshot result;
    rcp2p_dht_inspect(impl_->handle, [](void *ctx, const rcp2p_dht_status *s) {
        auto& d = *static_cast<LibtorrentDhtDiagnosticsSnapshot*>(ctx);
        d.publish_records = s->publish_records;
        d.publish_in_flight = s->publish_in_flight;
        d.publish_records_peak = s->publish_records_peak;
        d.publish_late_events = s->publish_late_events;
        d.publish_backpressure = s->publish_backpressure;
        d.listen_port = s->listen_port;
        d.listen_port_auto_selected = s->listen_port_auto_selected != 0;
        d.listen_ready = s->listen_ready != 0;
        d.listen_startup_failed = s->listen_startup_failed != 0;
        d.listen_port_probe_attempts = s->listen_port_probe_attempts;
        d.listen_port_selection_error = s->listen_port_selection_error;
        d.listen_succeeded_count = s->listen_succeeded_count;
        d.listen_failed_count = s->listen_failed_count;
        d.bootstrap_count = s->bootstrap_count;
        d.dht_error_count = s->dht_error_count;
        d.external_ip_count = s->external_ip_count;
        d.dht_log_count = s->dht_log_count;
        d.put_alert_count = s->put_alert_count;
        d.last_put_num_success = s->last_put_num_success;
        d.mutable_get_started_count = s->mutable_get_started_count;
        d.mutable_get_response_count = s->mutable_get_response_count;
        d.mutable_get_authoritative_count = s->mutable_get_authoritative_count;
        d.mutable_get_non_authoritative_count = s->mutable_get_non_authoritative_count;
        d.mutable_get_pending_poll_count = s->mutable_get_pending_poll_count;
        d.mutable_get_cache_hit_count = s->mutable_get_cache_hit_count;
        d.mutable_get_pending_count = s->mutable_get_pending_count;
        d.last_mutable_get_elapsed_ms = s->last_mutable_get_elapsed_ms;
        d.max_mutable_get_elapsed_ms = s->max_mutable_get_elapsed_ms;
        d.last_mutable_get_sequence = s->last_mutable_get_sequence;
        d.dht_nodes = s->dht_nodes;
        d.dht_node_cache = s->dht_node_cache;
        d.bootstrap_seen = s->bootstrap_seen != 0;
        d.listen_address = s->listen_address;
        d.listen_interfaces = s->listen_interfaces;
        d.last_listen_success = s->last_listen_success;
        d.last_listen_failure = s->last_listen_failure;
        d.last_dht_error = s->last_dht_error;
        d.last_external_ip = s->last_external_ip;
        for (size_t i=0; i<s->recent_dht_logs_count; ++i) d.recent_dht_logs.emplace_back(s->recent_dht_logs[i]);
        for (size_t i=0; i<s->bootstrap_nodes_count; ++i) d.bootstrap_nodes.emplace_back(s->bootstrap_nodes[i]);
    }, &result);
    return result;
}
UpnpPortMappingResult attempt_upnp_udp_port_mapping(int port, std::string_view description, std::string_view address) {
    UpnpPortMappingResult result;
    if (!rcp2p_map_udp(port, std::string(description).c_str(), std::string(address).c_str(), [](void *ctx, const rcp2p_mapping *m) {
        *static_cast<UpnpPortMappingResult*>(ctx) = {m->attempted != 0, m->mapped != 0, m->internal_port, m->external_port,
            m->internal_ip, m->external_ip, m->status, m->detail};
    }, &result)) {
        result.attempted = true;
        result.status = "sdk_mapping_failed";
    }
    return result;
}
} // namespace redclaw::service
