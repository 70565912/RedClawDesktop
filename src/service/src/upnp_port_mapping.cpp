#include "redclaw/service/upnp_port_mapping.h"

namespace redclaw::service {
// Compiled exclusively for the file-mailbox diagnostic configuration.
UpnpPortMappingResult attempt_upnp_udp_port_mapping(int port, std::string_view, std::string_view) {
    UpnpPortMappingResult result;
    result.attempted = true;
    result.internal_port = port;
    if (port <= 0 || port > 65535) {
        result.status = "invalid_port";
        result.detail = "ICE UDP port is outside 1..65535";
    } else {
        result.status = "unsupported";
        result.detail = "Network rendezvous support is disabled";
    }
    return result;
}
} // namespace redclaw::service
