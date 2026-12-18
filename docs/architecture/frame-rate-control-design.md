# M06-T01 动态带宽下的帧率决策与验证设计

2026-12-14 起 · Host 动态桌面提交节奏 · 初始反例 `6c37a77` · R26 冻结对照 `6d16a83`

<a id="sender-r33"></a>

### R33 最新画面与自然背压

[配对实测和裁决](../progress/2026-12-14--frame-rate-model.md#natural-r33) · [门禁](../../DECISIONS.md#r33-acceptance) · [Host](../../src/main.cpp) · [发送器](../../src/net/src/desktop_media_send_pacer.cpp) · [拥塞控制](../../src/net/src/media_congestion_controller.cpp)

```mermaid
flowchart LR
    C[真实采集上限 30 FPS] --> L[覆盖最新原始画面]
    L --> A{发送器空闲且出口有额度}
    A -- 否 --> W[等可写或预算时间到]
    W --> A
    A -- 是 --> E[取最新画面并独占编码发送槽]
    E --> S[分片并优先让行可靠控制]
    S --> B{令牌和在途窗口允许}
    B -- 否 --> D{超时或失效}
    D -- 否 --> S
    D -- 是 --> K[标记恢复关键帧并释放]
    K --> A
    B -- 是 --> H[提交分片]
    H -- 尚有分片 --> S
    H -- 末包返回 --> F[完成回调后释放]
    F --> A
```

1. 采集线程覆盖 `stream_latest_captured_frame`。编码线程通过 `host_stream_encode_wait` 和 `admit_encode` 等待新画面、捕获代次、源活动、连接与出口。静止时保留单次高清刷新和同帧恢复关键帧例外。
2. `run_host_stream_encode_tick` 在准入后读取最新原始帧。`reserve_encode` 在互斥锁内复查，独占空闲槽。失败或取消时释放预留。编码与发送期间后续采集覆盖原始帧。保留供帧上限和编码器启动失败保护。
3. `submit_reserved` 将唯一占用权直接移交发送线程。`Impl::run` 一经唤醒立即进入 `send_frame`，无待发 FIFO 和二次帧时钟。正在发的帧可以等待令牌、SDK 可写、控制让行和在途额度。末包提交完成不代表收端已呈现，出口债务继续存在。
4. `MediaCongestionController` 只管字节预算、拥塞退让及有界测量。`resolve_adaptive_stream_targets` 只输出码率。SRTP 逐包执行 `MediaEgressWindow` 的发包间隔和未确认字节限制。`serviced_sequence` 需要真实匹配，过期不等于交付。中断可选静帧或丢失参考帧后要求独立恢复帧。
5. [双机通信检查](../../scripts/service/rtp-study/check_communication.py)对每一帧 `K.DRAW` 反查完整接收分片、重组、解码及 Host 编码。按相同序号复核分片、代次和字节数，按请求号匹配控制回复。每个负载区间都需有实际显示和完整控制往返。
6. `packet_gaps` 按未见有效接收记录的连续发送序号分组。`verify_progress` 在每段末包提交后及解除限速后查找新编码且已显示的帧，再核对更高帧号和更晚呈现时间。运动阶段的恢复证据截止于切换静态测试板之前。未恢复或证据不全时失败。缺口数量、显示间隔和控制往返时长只记入观测。

串行发送下，下一帧的编码起点至少受前一帧末包提交、下一次采集机会和出口可用时间约束。帧大小、编码耗时、分片间隔和在途窗口都会改变实际帧率。取消待发队列可以消除前一帧造成的编码后排队，无法据此断言帧率与带宽成正比或端到端延迟达到理论下界。
