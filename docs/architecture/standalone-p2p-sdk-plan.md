# 独立 P2P SDK 拆分与实施方案

设计提案 · 2026-12-03。已确定内部使用 C++20，对外发布纯 C 接口。下文用 `RedClawP2P` 作为暂定包名，首个交付平台建议为 Windows x64。文中 API、目录、目标名和协议扩展均为拟议设计。

## 1. 交付边界

一个服务程序在自建主机上用稳定的服务 ID 监听，多个客户端用同一服务 ID 和各自的连接实例接入。服务器收到的是已认证的独立会话，可以对 A 回应、对 B 推送、单独断开 C。在线发现使用公共 DHT，数据优先经 ICE 直连，可配置 STUN 和使用方自备的 TURN。部署者可以只在服务端设置手工 UDP 映射或 UPnP；上游 CGNAT、UDP 封锁、DHT 不可达仍会影响结果。跨网实测应记录实际选择的 direct 或 relay 路径。[现有产品网络约定](../../SPEC.md)

SDK 和桌面项目各有自己的仓库、版本、构建、测试与发布。SDK 在一台只检出 SDK 的机器上即可构建；使用方在只安装 SDK 发行包的机器上即可编译。RedClawDesktop 是 SDK 的生产使用方，负责验证真实桌面工作负载。SDK 仓库自己的无 GUI 服务示例负责证明一般开发者能够独立接入。

| 当前实现位置 | 移到 SDK | 继续由 RedClawDesktop 维护 |
|---|---|---|
| [net](../../src/net/CMakeLists.txt) | 单对端 ICE、DataChannel 收发与背压、候选诊断、地址映射 | 视频分片与重组、帧反馈、桌面拥塞控制、发送节奏、缩略图 |
| [service](../../src/service/CMakeLists.txt) 和 [main.cpp](../../src/main.cpp) | DHT 在线后端、连接协商和发布重试、UPnP；把主循环中属于单次建连和重连的状态一起提取 | Windows 服务和 IPC、helper、GUI 进程监管、桌面会话编排 |
| [连接认证](../../src/security/include/redclaw/security/connection_auth.h) | 凭据派生与校验、绑定 DTLS 的双向证明、认证前屏蔽业务消息 | 密码输入、DPAPI 持久化、GUI 至 worker 的凭据管道，以及输入、终端和 Agent 的授权 |
| [线上协议](../../src/protocol/schema/redclaw_wire.proto) | 发现、建连、认证必需的线格式和版本协商；保留旧字段号、类型和编码 | 桌面媒体、输入、音频、文件和 Agent 消息。应用注册原有通道标签、文本或二进制格式、可靠性和排序策略 |

现有 `IceConnectivityWrapper` 已提供消息、可写通知、发送统计和关闭屏障。当前运行时各持有一个 wrapper 和一个协商器，DHT 记录按主题和角色寻址。拆库必须同时迁出这段编排和处理并发请求的入口，单独导出收发函数还无法提供服务端监听能力。[传输接口](../../src/net/include/redclaw/net/net_module.h) · [DHT 记录实现](../../src/service/src/dht_rendezvous.cpp)

## 2. 单服务端、多客户端的公共 C API

服务端长期持有一个 `server`，每次认证成功获得一个 `session`。一个 `client` 代表一次拨号及其事件来源。发消息始终指定会话和通道。建议在服务端提供**一个可阻塞的事件入口**，事件携带所属会话，这样应用无需为每个在线客户端创建等待线程。C#、Python 和 C++ 封装均可用同一入口接入各自的事件循环。

以下是拟议头文件的核心签名。公开选项和事件视图的必需字段列在下表；`RCP2P_API` 与 `RCP2P_CALL` 由 SDK 头文件统一定义导出规则和调用约定。

```c
#include <stddef.h>
#include <stdint.h>

typedef int32_t rcp2p_result_t;
typedef struct rcp2p_server rcp2p_server_t;
typedef struct rcp2p_client rcp2p_client_t;
typedef struct rcp2p_session rcp2p_session_t;
typedef struct rcp2p_event rcp2p_event_t;
typedef struct rcp2p_server_options rcp2p_server_options_t;
typedef struct rcp2p_client_options rcp2p_client_options_t;
typedef struct rcp2p_transport_stats rcp2p_transport_stats_t;
typedef struct rcp2p_event_view {
    uint32_t struct_size;
    uint32_t kind;
    int32_t reason;
    rcp2p_session_t *session;
    uint32_t channel_id;
    uint32_t message_type;
    const uint8_t *data;
    size_t size;
} rcp2p_event_view_t;

RCP2P_API uint32_t RCP2P_CALL rcp2p_abi_version(void);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_server_listen(
    const rcp2p_server_options_t *options, rcp2p_server_t **out);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_client_connect(
    const rcp2p_client_options_t *options, rcp2p_client_t **out);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_server_wait_event(
    rcp2p_server_t *server, uint32_t timeout_ms, rcp2p_event_t **out);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_client_wait_event(
    rcp2p_client_t *client, uint32_t timeout_ms, rcp2p_event_t **out);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_event_read(
    const rcp2p_event_t *event, rcp2p_event_view_t *out);
RCP2P_API void RCP2P_CALL rcp2p_event_release(rcp2p_event_t *event);

RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_session_send(
    rcp2p_session_t *session, uint32_t channel_id, uint32_t message_type,
    const void *data, size_t size);
RCP2P_API rcp2p_result_t RCP2P_CALL rcp2p_session_get_stats(
    rcp2p_session_t *session, uint32_t channel_id, rcp2p_transport_stats_t *out);
RCP2P_API void RCP2P_CALL rcp2p_session_retain(rcp2p_session_t *session);
RCP2P_API void RCP2P_CALL rcp2p_session_close(rcp2p_session_t *session);
RCP2P_API void RCP2P_CALL rcp2p_session_release(rcp2p_session_t *session);
RCP2P_API void RCP2P_CALL rcp2p_server_close(rcp2p_server_t *server);
RCP2P_API void RCP2P_CALL rcp2p_server_release(rcp2p_server_t *server);
RCP2P_API void RCP2P_CALL rcp2p_client_close(rcp2p_client_t *client);
RCP2P_API void RCP2P_CALL rcp2p_client_release(rcp2p_client_t *client);
```

| 对象或操作 | 首版契约 |
|---|---|
| Server 配置 | 服务 ID 和持久服务身份、Host 密码校验材料、通道表、在线会话上限、待认证上限、握手期限、每会话及全局字节上限。网络选项含网卡、ICE 端口范围、手工公布地址和内外端口、UPnP、STUN/TURN。发布头文件须配套默认值初始化、服务身份生成及从密码生成校验材料的入口。 |
| Client 配置 | 服务 ID、发现所需配对材料、认证凭据、通道能力表、连接期限和网络选项。连接密码首版证明持有服务凭据；需要区分不同业务用户时，应用在已认证会话内完成用户登录和授权。 |
| 监听与连接 | `listen/connect` 返回成功表示本地已接收请求。服务端等 `LISTENING` 表示在线发布就绪，认证完成才发 `ACCEPTED(session)`；客户端对应 `CONNECTED(session)`。连接失败发终态 `CONNECT_FAILED(reason)`。认证拒绝、版本不兼容、超时、容量满和网络不可达有独立错误码。 |
| 事件与寻址 | 事件视图含 `struct_size, kind, reason, session, channel_id, message_type, data, size`。连接后提供 `MESSAGE`、`WRITABLE`、`CLOSED`。同一会话先交付连接事件，再交付业务数据，正常消费路径最后恰有一个关闭事件。不同会话间无需全局时序。通道按版本化标签和交付策略协商，应用使用自己的本地通道 ID；普通服务默认一个可靠有序的二进制通道。 |
| 发送与接收 | `send` 成功表示本地已接收该条完整消息，返回后可复用输入缓冲区。达到高水位返回 `WOULD_BLOCK`，本次消息未入队；该会话、该通道收到 `WRITABLE` 后可重试。要求对端执行确认的业务自带应答。事件持有接收缓冲区，读取视图借用数据，直到 `event_release`；SDK 应复用底层缓冲区，实测记录拷贝次数。传输统计提供队列字节数、收发计数和可用的路径/RTT 信息，供桌面发送节奏和诊断使用。 |
| 所有权与线程 | 事件借出会话句柄；异步保存时先 `session_retain`，用后 `session_release`。每个 server/client 指定一个事件消费者，会话可从其他线程发送或关闭。SDK 复制调用结束后仍需使用的配置。调用方须在所有并发调用退出后释放最后一个端点引用。 |
| 停止与重连 | `session_close(A)` 幂等且只关闭 A。端点 `close` 取消监听或拨号、终止其会话并唤醒等待者，允许排空关闭事件后得到 `END`。超时等待返回 `TIMEOUT`，与终止分开。重连产生新会话句柄，旧句柄发送返回 `CLOSED`，积压消息和权限不会迁移到新会话。 |

**服务端如何使用。** 依次收到 `ACCEPTED(A)`、`ACCEPTED(B)` 时，应用按需保留两个句柄。随后收到 `MESSAGE(B, request)`，就调用 `session_send(B, channel, binary, reply, size)`。主动推送给 A 时使用 A 的句柄。A 掉线只清除 A 的业务状态，服务器继续监听，B 可以继续收发。向多个会话发送同一消息时，应用分别处理各会话的背压。

**公平性与资源上限。** SDK 内按会话设置有界收发队列，轮流从有数据的会话交付事件，给连接和关闭通知保留容量。短时慢读可触发背压；可靠通道耗尽接收预算且底层无法继续背压时，以明确的资源错误终止该会话。由应用长期持有的事件缓冲也计入预算。无效认证受服务级和尝试级预算约束，单个错误凭据不能重置其他已连接会话。

**ABI 演进。** 头文件可由 C 编译器独立包含，C++ 使用 `extern "C"`。导出固定宽度的状态及类型值，结构体带 `struct_size`，新增可选字段放尾部并给缺省值。异常在 C 边界转换为错误码；SDK 分配的对象通过 SDK 释放。SDK 包版本、C ABI 主版本和网络协议版本分别管理。每个兼容 ABI 发行版测试旧二进制使用方加载新版 DLL。

## 3. 并发发现与 UDP 端口

一个稳定服务 ID、一次拨号的随机 `request_id`、在线会话的 `session_id` 分开使用。Host 管理服务身份、DHT 节点和总预算，每个待接入请求独立持有协商状态、截止时间、ICE、认证和队列。重试同一请求应幂等，重连使用新请求和新会话。旧的 DHT 应答和发送回调按请求及代次过滤。

**并发发现原型。** 建议优先验证有限个 DHT 接入槽。Host 独占写入带签名、有效期、协议版本和接入槽参数的服务记录；通用服务 ID 绑定发布者公钥，Host 重启复用同一持久身份。Client 验证记录后选择一个槽，只投递短期接入请求和独立回信地址。Host 对同一槽代次最多采纳一个请求，把确认写入该请求的回信地址，并轮换该槽。获确认的双方将 offer、answer、候选和重试迁到本请求独有、双方各自写入的记录。这样一个已在线客户端不会长期占用接入槽，业务数据也不会写入公共 DHT。

同槽上的可变记录存在覆盖风险。Client 只有收到绑定自己请求的 Host 确认才算获准；在期限内未收到确认时，随机退避、换槽重投。Host 跨槽按 `request_id` 去重，绑定有效期、代次和服务身份，持有发现码本身不授予业务访问权。客户端只信任经认证的 Host 响应。原型须验证强制撞槽、旧记录回放、重复投递和 Host 重启。记录尺寸、签名与写权限、DHT 读写预算、公共网络传播时延均需用真实后端验证；在两端都无法观察有效答复时返回发现超时。此算法是待验证的设计，不能据此承诺连接速率或并发容量。[现有 DHT 后端设计](serverless-dht-rendezvous-and-local-helper-design.md) · [BEP 44 可变记录语义](https://www.bittorrent.org/beps/bep_0044.html)

**端口建议。** 首版通用服务使用有界 UDP 端口池，每个活跃或握手中的会话租用一个本地 ICE 端口。Host 可预先手工转发端口段，或由 UPnP 申请并维护实际映射；独立配置 DHT 监听端口。ICE 公布实际外部地址与端口，端口耗尽返回容量错误，关闭后等待旧 ICE 退出再归还端口。映射归 Host 管理，处理网卡或公网地址变化、租约续期和停止时清理自身创建的映射。若部署硬性要求只映射一个公网 UDP 端口，另做同端口分流原型，通过双客户端、NAT 重绑定及互相断开测试后再开放该模式。现有 Windows 实现会预留固定 UDP 端口。[当前端口实现](../../src/net/src/net_module.cpp)

**桌面互通。** RedClawDesktop 选择已有机器码、DHT 角色记录和认证握手的兼容配置，初期最多接纳一个桌面 Controller。通用多客户端配置使用独立的发现命名空间和显式能力，双方只启用共同能力。不把旧版 Desktop 引向它无法发现的通用服务记录。两种线上格式复用同一传输及认证实现，并给不兼容的协议返回可诊断结果。[连接认证](connection-password-v1.md) · [协商协议](reliable-fast-connection-negotiation-v2.md)

## 4. 两个仓库与链接方式

```text
RedClawP2P/                         独立仓库与发行周期
  CMakeLists.txt                    C/C++ 工程；实现目标使用 C++20
  include/rcp2p/rcp2p.h             唯一必需的公共 C 头文件
  src/api/                          C 入口、句柄与错误转换
  src/session/                      监听器、会话所有权、事件和背压
  src/discovery/                    DHT、接入路由、协商与重试
  src/transport/                    ICE、DataChannel、STUN/TURN、端口映射
  src/auth/                         认证和握手
  src/wire/                         连接协议、版本和兼容测试向量
  cmake/                            安装、导出目标、包配置与版本文件
  vcpkg.json + vcpkg-overlays/      网络依赖及项目所需补丁
  examples/echo_server/             纯 C 服务端
  examples/echo_client/             纯 C 客户端
  tests/                            ABI、双语言、协议、并发、故障与网络集成
  docs/                             API 生命周期、网络部署和兼容政策

RedClawDesktop/                     应用和下游集成验收
  cmake/                            SDK 包版本、制品校验、定位
  src/runtime/p2p/                  桌面会话适配、原通道配置与事件分派
  src/net/                          保留桌面专用媒体传输策略
  src/protocol/                     保留桌面业务消息
  src/{ui,capture,render,input,...}/ 原有产品模块
  tests/                            桌面适配和产品回归
  scripts/{service,release}/        随包部署 DLL，验证最终便携包
```

**SDK 发包。** 建议先发 Windows x64 开发包，提供 `include/rcp2p/rcp2p.h`、导入库 `.lib`、带 ABI 主版本的 `redclaw_p2p-1.dll`、配套运行时依赖、许可证与 SHA-256 清单。CMake 同包导出 `RedClawP2P::p2p` 和按 Debug/Release 区分的 imported location/import library。SDK 私下链接 libdatachannel、libjuice、libtorrent、miniupnpc、OpenSSL 和实际用到的序列化组件。接入应用只需公共头和 SDK 导入库。[现有依赖补丁](../../vcpkg-configuration.json) · [CMake 可安装包](https://cmake.org/cmake/help/latest/manual/cmake-packages.7.html)

SDK 端以 `add_library(p2p SHARED ...)` 定义目标，公共 include 路径分别设置构建树和安装树。用 `install(TARGETS p2p EXPORT RedClawP2PTargets ...)` 安装 DLL 和导入库，再以 `install(EXPORT RedClawP2PTargets NAMESPACE RedClawP2P:: ...)` 导出目标。将公共头、加载该 targets 文件的 `RedClawP2PConfig.cmake`、包版本文件一同安装。Debug 和 Release 制品使用配置专属目录或后缀，确保安装到同一前缀也不会互相覆盖。

**RedClaw 链接。** Desktop 在版本清单锁定 SDK 包版本和摘要，构建前解析到本地安装前缀。正式构建和本地双仓联调都从安装前缀 `find_package`；本地开发者可将 SDK 安装到临时目录并通过 `RedClawP2P_DIR` 指向该目录中的包配置。下面展示切换后拟采用的依赖关系。

```cmake
find_package(RedClawP2P ${REDCLAW_P2P_VERSION} EXACT CONFIG REQUIRED)
add_library(redclaw_p2p_adapter STATIC runtime/p2p/desktop_p2p_adapter.cpp)
target_link_libraries(redclaw_p2p_adapter PRIVATE RedClawP2P::p2p)
target_link_libraries(redclaw_desktop PRIVATE redclaw_p2p_adapter)
```

1. 从 [桌面 CMake 入口](../../src/CMakeLists.txt) 清点 `redclaw_desktop`、`redclaw_debug_bridge`、测试及其他实际调用者。依次改用适配层或公共 C 头。桌面适配层把连接阶段、失败原因、统计和通道事件转成现有 UI/runtime 契约，映射启动参数、旧凭据和重连行为；盘点文件、HTTP 等现有诊断入口并回归仍受支持的调用者。保有桌面专用功能的 `redclaw_net`、`redclaw_service` 等目标仍可链接，逐一移出已提取的源文件、私有头和第三方链接项。
2. 连接协议的 Protobuf 字段和桌面协议字段按所有权拆开。移交历史线格式时保留测试向量，保证每个进程加载的同名消息描述符只注册一次。桌面专用 protobuf、Qt、FFmpeg、编解码等依赖继续由 Desktop 管理。核对双方共同使用的动态依赖版本和配置，防止同名 DLL 被后复制的文件覆盖。
3. SDK 包按配置列出其部署文件。在桌面构建输出目录放入对应 DLL 及传递运行时依赖，再沿用 `build.ps1 → publish.ps1` 进入 `release/<Configuration>/`。现有发布脚本复制构建输出，单纯让链接器找到 `.lib` 不足以交付可运行程序。便携包验收在没有 SDK 开发目录、没有额外 PATH 的环境中解压并完成一次连接。[发布入口](../../publish.ps1) · [发布脚本](../../scripts/service/publish-desktop.ps1)
4. 通过导入表、构建依赖图、源文件清单及独立消费者构建检查边界。确认桌面进程只有一份网络实现后，移除已移交的源码和网络专用 vcpkg overlays；其余使用者仍依赖的库保留。以后修复网络问题在 SDK 出版，桌面通过更新版本和摘要消费。回滚采用前一套匹配的桌面包与 SDK 制品。

## 5. 实施顺序与验收

当前一对一实现的 SDK 版本和 Windows 开发包摘要由 [CMake 锁文件](../../cmake/RedClawP2P.lock.cmake)记录。桌面适配分别位于 [WebRTC 通道](../../src/net/src/sdk_peer.cpp)和 [DHT 与端口映射](../../src/service/src/sdk_discovery.cpp)。交叉版本回归可用 [双端互操作脚本](../../scripts/service/test-sdk-desktop-interop.ps1)传入前一版和候选版的可运行程序。实机结果见 [PROGRESS.md](../../PROGRESS.md)。

| 阶段 | 工作与依赖 | 完成证据 |
|---|---|---|
| ① 固化现有行为 | 保存受支持旧版 Host、Controller 和已有认证、DHT、ICE 测试向量。记录原生分辨率、同一网络下连接耗时、实收 FPS、发送队列和 CPU 基线 | 有可重复的一对一连接、错误密码和重连样例；区分本地 smoke、真实桌面和异地数据 |
| ② 独立包先打通一对一 | 提取传输、发现、认证和编排。先实现兼容配置与公共 C 入口，构建安装包 | 全新 C 工程只消费安装包，echo 两端经 DHT 跨网双向收发；C# 或 Python 可加载同一 DLL，验证超时、二进制零字节、关闭和释放 |
| ③ 桌面切换到 SDK | 桌面适配层替换旧调用，移交测试和网络补丁，完成 DLL 随包发布 | 新 Host × 各受支持旧 Controller、各受支持旧 Host × 新 Controller、新新组合均验证认证、重连和共同能力。双机 GUI 有真实采集、编解码和画面呈现；错误密码不交付业务数据，输入仍受单独授权；按阶段①口径比较延迟、帧率和队列 |
| ④ 通用多客户端模式 | 接入槽、独立会话、端口池、资源限额和公平交付。协议原型可与阶段③并行，使用独立命名空间 | 两个异网客户端同时拨同一服务，各发带不同标识的请求，只收到自己的应答；强制撞槽、A 慢读或重连、A 错误认证、服务满员均不打断 B。记录上限随端口、内存和上行带宽的变化 |
| ⑤ 独立发行与升级 | 固定 C ABI、配置兼容政策和两仓版本关系；验证手工映射、UPnP 外端口变化、受限网络及自备 TURN | 同一 DLL 完成 C# 服务端与两个 Python 客户端的交叉测试；旧 ABI 消费者加载新版库，逐端滚动升级再重连。桌面便携包可独立运行且可回滚；记录实测 direct/relay 和未覆盖的拓扑 |

桌面项目继续使用 [既有构建与验收门禁](../../DECISIONS.md)。实施时以 `build.ps1` 构建和发布，运行受影响的聚焦测试。产品级证据从真实桌面 GUI 取得，`--stream-require-capture` 验证 Host 真实帧进入链路；SDK 的 echo 数据只证明通用通信。首个可交付成果是**一个可安装的 SDK 包，加上两个只靠它即可跨网通信的纯 C 程序**。
