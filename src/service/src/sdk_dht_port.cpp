#include "dht_listen_port_selection.h"
#include <rcp2p/discovery.h>
namespace redclaw::service::detail {
DhtListenPortSelection select_dht_listen_port_bounded(int requested_port, const DhtPortProbe& probe) {
    if (requested_port < 0 || requested_port > 65535 || !probe)
        return {.error_detail = "DHT listen port/probe is invalid"};
    const unsigned limit = requested_port == 0 ? kDhtPortProbeLimit : 1;
    DhtListenPortSelection result;
    for (unsigned attempt = 1; attempt <= limit; ++attempt) {
        result = probe(requested_port);
        result.probe_attempts = attempt;
        if (result.error_detail.empty() && result.selected_port > 0 && result.selected_port <= 65535
            && (requested_port == 0 || result.selected_port == requested_port)) {
            result.os_assigned = requested_port == 0;
            return result;
        }
    }
    result.selected_port = 0;
    result.os_assigned = false;
    if (result.error_detail.empty()) result.error_detail = "DHT joint TCP/UDP port preflight failed";
    return result;
}
DhtListenPortSelection select_dht_listen_port(int port, std::string_view v4, std::string_view v6, bool enable_ipv6) {
    rcp2p_error error{};
    uint32_t attempts = 0;
    const int selected = rcp2p_dht_select_port(port, std::string(v4).c_str(), std::string(v6).c_str(), enable_ipv6, &attempts, &error);
    return {selected, port == 0 && selected > 0, error.detail, attempts};
}
} // namespace redclaw::service::detail
