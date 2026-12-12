#include <winsock2.h>
#include <windows.h>
#include <fwpmu.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <iostream>

namespace {

constexpr UINT16 kFixturePort = 55000;
constexpr GUID kFixtureSublayer = {0x1e1bd8c3, 0xaab1, 0x4333,
    {0x8d, 0x77, 0x72, 0xf5, 0xf5, 0xba, 0xc1, 0x0f}};

struct DropCounts {
    std::array<std::atomic<UINT64>, 2> filters{};
    std::atomic<unsigned> drops{};
};

void CALLBACK count_drop(void* context, const FWPM_NET_EVENT1* event) {
    if (event->type != FWPM_NET_EVENT_TYPE_CLASSIFY_DROP || !event->classifyDrop) {
        return;
    }
    auto& counts = *static_cast<DropCounts*>(context);
    for (const auto& filter : counts.filters) {
        if (event->classifyDrop->filterId == filter.load(std::memory_order_relaxed)) {
            counts.drops.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}

struct FilteringSession {
    HANDLE engine = nullptr;
    HANDLE event_engine = nullptr;
    HANDLE subscription = nullptr;
    FWP_VALUE0* old_collection = nullptr;

    ~FilteringSession() {
        if (subscription) {
            FwpmNetEventUnsubscribe0(event_engine, subscription);
        }
        if (old_collection) {
            if (old_collection->uint32 == 0) {
                FwpmEngineSetOption0(event_engine, FWPM_ENGINE_COLLECT_NET_EVENTS, old_collection);
            }
            FwpmFreeMemory0(reinterpret_cast<void**>(&old_collection));
        }
        if (event_engine) {
            FwpmEngineClose0(event_engine);
        }
        if (engine) {
            FwpmEngineClose0(engine);
        }
    }
};

bool checked(DWORD error, const char* operation) {
    if (error == ERROR_SUCCESS) {
        return true;
    }
    std::cerr << operation << " error=" << error << '\n';
    return false;
}

auto unix_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool is_hosted_fixture() {
    wchar_t actions[8]{};
    wchar_t environment[32]{};
    GetEnvironmentVariableW(L"GITHUB_ACTIONS", actions, 8);
    GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT", environment, 32);
    return std::wcscmp(actions, L"true") == 0
        && std::wcscmp(environment, L"github-hosted") == 0;
}

} // namespace

int main() {
    if (!is_hosted_fixture()) {
        return 2;
    }
    DropCounts counts;
    FilteringSession session;
    FWPM_SESSION0 dynamic_session{};
    dynamic_session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    if (!checked(FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr,
            &dynamic_session, &session.engine), "engine_open")) {
        return 1;
    }
    if (!checked(FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr,
            nullptr, &session.event_engine), "event_engine_open")
        || !checked(FwpmEngineGetOption0(session.event_engine, FWPM_ENGINE_COLLECT_NET_EVENTS,
            &session.old_collection), "get_collection")) {
        return 1;
    }
    FWP_VALUE0 collection{};
    collection.type = FWP_UINT32;
    collection.uint32 = 1;
    FWPM_NET_EVENT_SUBSCRIPTION0 subscription{};
    if ((session.old_collection->uint32 == 0
            && !checked(FwpmEngineSetOption0(session.event_engine, FWPM_ENGINE_COLLECT_NET_EVENTS,
                &collection), "set_collection"))
        || !checked(FwpmNetEventSubscribe0(session.event_engine, &subscription,
            count_drop, &counts, &session.subscription), "subscribe")) {
        return 1;
    }

    wchar_t label[] = L"RedClaw isolated test UDP burst";
    FWPM_SUBLAYER0 sublayer{};
    sublayer.subLayerKey = kFixtureSublayer;
    sublayer.displayData.name = label;
    sublayer.weight = 0xfffe;
    if (!checked(FwpmSubLayerAdd0(session.engine, &sublayer, nullptr), "add_sublayer")) {
        return 1;
    }

    std::array<FWPM_FILTER_CONDITION0, 2> conditions{};
    conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    conditions[0].matchType = FWP_MATCH_EQUAL;
    conditions[0].conditionValue.type = FWP_UINT8;
    conditions[0].conditionValue.uint8 = IPPROTO_UDP;
    conditions[1].fieldKey = FWPM_CONDITION_IP_LOCAL_PORT;
    conditions[1].matchType = FWP_MATCH_EQUAL;
    conditions[1].conditionValue.type = FWP_UINT16;
    conditions[1].conditionValue.uint16 = kFixturePort;
    const std::array<GUID, 2> layers{FWPM_LAYER_INBOUND_TRANSPORT_V4, FWPM_LAYER_INBOUND_TRANSPORT_V6};
    for (std::size_t index = 0; index < layers.size(); ++index) {
        FWPM_FILTER0 filter{};
        filter.layerKey = layers[index];
        filter.subLayerKey = kFixtureSublayer;
        filter.displayData.name = label;
        filter.action.type = FWP_ACTION_BLOCK;
        filter.numFilterConditions = static_cast<UINT32>(conditions.size());
        filter.filterCondition = conditions.data();
        UINT64 id = 0;
        if (!checked(FwpmFilterAdd0(session.engine, &filter, nullptr, &id), "add_filter")) {
            return 1;
        }
        counts.filters[index].store(id, std::memory_order_relaxed);
    }
    const auto active = unix_ms();
    Sleep(750);
    for (const auto& filter : counts.filters) {
        if (!checked(FwpmFilterDeleteById0(session.engine, filter.load()), "delete_filter")) {
            return 1;
        }
    }
    const auto released = unix_ms();
    Sleep(1000);
    std::cout << "{\"active_ms\":" << active << ",\"released_ms\":" << released
              << ",\"dropped_packets\":" << counts.drops.load() << "}\n";
    return 0;
}
