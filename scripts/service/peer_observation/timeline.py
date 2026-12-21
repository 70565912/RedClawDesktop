"""Read-only v1 two-Runner timeline decoder. All timestamps are monotonic microseconds."""
from bisect import bisect_left
from collections import Counter, defaultdict
from enum import IntEnum
from math import ceil, floor
from struct import Struct
from typing import NamedTuple


class Kind(IntEnum):
    PING, PING_SENT, PING_RX, PONG_SENT, PONG_RX, ACCEPT = range(1, 7)
    SEND, RX, ASSEMBLY, BEGIN, END, DRAW = range(7, 13)
    MEMBER, FEEDBACK, ACK, ENCODE, NAV, NAV_RX, CONTROL = range(13, 20)
    LOCAL_OVERVIEW, REGION, VISIBILITY, RTP_DECISION = range(20, 24)


class Event(NamedTuple):
    t: int
    a: int
    b: int
    c: int
    d: int
    e: int


ROW = Struct("<8Q")
HOST = {Kind.PING, Kind.PING_SENT, Kind.PONG_RX, Kind.ACCEPT, Kind.SEND, Kind.ACK,
        Kind.ENCODE, Kind.NAV, Kind.CONTROL}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def unpack(data, receipt):
    meta = receipt["timeline"]
    require(meta["version"] == 1 and meta["capacity"] == 524288 and meta["overflow"] == 0,
            "unknown or overflowed timeline")
    count, *reserved = ROW.unpack_from(data)
    require(not any(reserved) and 0 < count == meta["attempted"] <= meta["capacity"]
            and len(data) == (count + 1) * ROW.size, "empty, truncated or inconsistent timeline")
    events = defaultdict(dict)
    for tag, stamp, identity, *values in ROW.iter_unpack(memoryview(data)[ROW.size:]):
        kind = Kind(tag)
        require((kind in HOST) == (receipt["role"] == "host"), "wrong peer")
        require(stamp and identity and identity not in events[kind], f"ambiguous {kind.name} {identity}")
        events[kind][identity] = Event(stamp, *values)
    return events


class Clock:
    """Bound H(C)-C. Propagate every causal inequality in both directions, with slope <= ppm."""
    def __init__(self, constraints, ppm=200):
        self.rate = ppm / 1e6
        self.x, self.low, self.high = [], [], []
        for c, h, forward in sorted(constraints):
            if not self.x or self.x[-1] != c:
                self.x.append(c)
                self.low.append(float("-inf"))
                self.high.append(float("inf"))
            # Sender timestamp precedes transport handoff. Allow 2 us for tick quantization.
            if forward:
                self.low[-1] = max(self.low[-1], h - c - 2)
            else:
                self.high[-1] = min(self.high[-1], h - c + 2)
        n = len(self.x)
        for step in (1, -1):
            for i in (range(1, n) if step == 1 else range(n-2, -1, -1)):
                j = i - step
                drift = abs(self.x[i] - self.x[j]) * self.rate
                self.low[i] = max(self.low[i], self.low[j] - drift)
                self.high[i] = min(self.high[i], self.high[j] + drift)
        require(n and all(abs(lo) < 1e16 and abs(hi) < 1e16 and lo <= hi
                          for lo, hi in zip(self.low, self.high)), "infeasible peer clock")

    def __call__(self, c):
        i = bisect_left(self.x, c)
        neighbors = range(max(0, i-1), min(i+1, len(self.x)))
        low = max(self.low[k] - self.rate*abs(c-self.x[k]) for k in neighbors)
        high = min(self.high[k] + self.rate*abs(c-self.x[k]) for k in neighbors)
        return c + floor(low), c + ceil(high)


def constraints(h, c, *, parse_failures=0):
    for seq, rx in c[Kind.RX].items():
        tx = h[Kind.SEND].get(seq)
        if tx:
            require((tx.a, tx.b, tx.d) == (rx.a, rx.b, rx.e) and tx.c <= tx.t,
                    f"fragment identity mismatch {seq}")
            yield rx.t, tx.c, True
    # Native RTP records transport arrival before NAL parsing. A rejected
    # fragment can constrain the clocks but cannot fill a gap in valid RX.
    members = c[Kind.MEMBER]
    rejected = members.keys() - c[Kind.RX].keys()
    if rejected:
        require(len(rejected) == parse_failures, "unexplained feedback without valid RX")
        batch_sizes = Counter(member.a for member in members.values())
        for seq in rejected:
            member = members[seq]
            tx = h[Kind.SEND].get(seq)
            sent = c[Kind.FEEDBACK].get(member.a)
            ack = h[Kind.ACK].get(member.a)
            require(tx and 0 < tx.c <= tx.t and tx.a not in c[Kind.DRAW],
                    f"invalid rejected packet {seq}")
            require(sent and ack and ack.t >= tx.c and sent.a == ack.a == batch_sizes[member.a]
                    and 0 < member.b <= member.t <= sent.t,
                    f"unverified arrival feedback {seq}")
            yield member.b, tx.c, True
    for seq, member in members.items():
        ack = h[Kind.ACK].get(member.a)
        if ack:
            yield member.t, ack.t, False
    for seq, ping in c[Kind.PING_RX].items():
        if seq in h[Kind.PING]:
            yield ping.t, h[Kind.PING][seq].t, True
        if seq in h[Kind.PONG_RX]:
            # Pong send return can be later than remote receipt. Use request entry for this bound.
            yield ping.t, h[Kind.PONG_RX][seq].t, False


def accepted(h):
    result = {}
    for seq, event in h[Kind.ACCEPT].items():
        begin = h[Kind.PING][seq]
        returned = h[Kind.PONG_RX][seq]
        require(returned.a - begin.a == event.b and event.a not in result, "RTT counter mismatch")
        result[event.a] = seq, event.b - event.c
    return result


def gui_check(c, trace):
    require(trace["overflow"] == 0, "legacy trace overflow")
    start = trace["anchor_steady_us"] + trace["armed_offset_us"]
    end = trace["anchor_steady_us"] + trace["last_offset_us"]
    archived = [trace["anchor_steady_us"] + t for t in trace["frame_offsets_us"]]
    actual = sorted(r.t for r in c[Kind.DRAW].values() if start <= r.t <= end)
    # Ordered, one-to-one cross-check. Never use temporal proximity to assign a frame identity.
    matched = []
    k = 0
    for t in archived:
        while k < len(actual) and actual[k] < t - 2:
            k += 1
        if k < len(actual) and actual[k] - t <= 5000:
            matched.append(actual[k] - t)
            k += 1
    return dict(legacy=len(archived), sidecar=len(actual), matched=len(matched),
                max_delta_us=max(matched, default=None))
