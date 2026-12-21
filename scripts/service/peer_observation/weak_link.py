"""Controlled RTP omissions, GUI stalls and end-window key observations."""
from bisect import bisect_left
from collections import defaultdict
from math import ceil

from .rtp_recovery import check_draw
from .timeline import Clock, Kind as K, require


def distribution(values):
    ordered = sorted(values)
    if not ordered:
        return {"count": 0}
    return dict(count=len(ordered), p50=ordered[ceil(.50*len(ordered))-1],
                p95=ordered[ceil(.95*len(ordered))-1], maximum=ordered[-1])


def replay_decisions(h, c):
    # Reject wrap ambiguity instead of guessing which sent sequence was dropped.
    tx = h[K.SEND]
    full = {s & 65535: s for s in tx}
    require(len(full) == len(tx), "ambiguous low RTP sequence")
    events = c[K.RTP_DECISION]
    require(events and sorted(events) == list(range(1, len(events)+1)), "missing ingress records")
    start = events[1].t
    state, seen = 135145, 0
    groups = [[] for _ in range(4)]
    for i in sorted(events):
        event = events[i]
        sequence = full[event.a]
        require(tx[sequence].b == event.b, "decision size mismatch")
        require(event.c == (event.t - start < 40_000_000), "random phase mismatch")
        if event.c:
            state = (48271 * state) % 2147483647
            seen += 1
            require(not event.e and event.d == (state <= 21474836), "random replay mismatch")
        elif event.d:
            require(1 <= event.e <= 3, "unexpected additional omission")
        if event.d:
            require(sequence not in c[K.MEMBER] and sequence not in c[K.RX], "discarded packet accepted")
            groups[event.e].append((event.t, sequence, tx[sequence].a))
    require(groups[0] and seen and events[len(events)].t >= start + 65_000_000, "short impairment")
    for index, group in enumerate(groups[1:]):
        require(len(group) == 7 and [s for _, s, _ in group] == list(range(group[0][1], group[0][1]+7))
                and group[0][0] >= start + (45+index*8)*1_000_000, "not seven consecutive RTP packets")
    return start, seen, groups


def recoveries(h, c, groups):
    packets = defaultdict(list)
    for seq, tx in h[K.SEND].items():
        packets[tx.a].append(seq)
    draws = sorted((e.t, fid) for fid, e in c[K.DRAW].items())
    for _, fid in draws:
        check_draw(h, c, packets, fid)
    require({frame.b for frame in h[K.ENCODE].values()} == {30}, "supply ceiling changed")
    rows = []
    for phase, group in enumerate(groups):
        # Several random omissions may share one decoder recovery. Count that
        # freeze once, starting at the first omission that prevented delivery.
        for stamp, seq, fid in group:
            require(fid not in c[K.DRAW], "displayed a damaged frame")
            if rows and stamp < rows[-1]["draw_us"]:
                require(rows[-1]["phase"] == phase, "overlapping impairment phases")
                rows[-1]["drops"] += 1
                continue
            index = next(i for i, (at, f) in enumerate(draws) if at >= stamp and f > fid)
            at, shown = draws[index]
            require(index and h[K.ENCODE][shown].d == 1, "no independent recovery frame")
            previous = draws[index-1][0]
            following = next(t for t, f in draws[index+1:] if t > at and f > shown)
            rows.append(dict(phase=phase, drops=1, seq=seq, frame=fid, shown=shown,
                             fault_us=stamp, draw_us=at, freeze_start_us=max(stamp, previous),
                             recovery_us=at-stamp, gap_us=at-previous, next_us=following-stamp))
    return rows


def pair_keys(presses, events):
    keys = [e for e in events if e["event"] != "click"]
    require(len({e["display"] for e in keys}) == 1, "changed application display")
    require([e["event"] for e in keys[:2]+keys[-4:]] ==
            ["F23_down", "F23_up", "F23_down", "F23_up", "F24_down", "F24_up"],
            "baseline, post-loss or resumed key missing")
    expected = [p["key"] + suffix for p in presses for suffix in ("_down", "_up")]
    require([e["event"] for e in keys[2:-4]] == expected, "missing, extra or misordered application keys")
    return keys


def ping_bounds(h, c):
    for seq, rx in c[K.PING_RX].items():
        if seq in h[K.PING] and seq in h[K.PONG_RX]:
            yield rx.t, h[K.PING][seq].t, True
            yield rx.t, h[K.PONG_RX][seq].t, False


def verify_weak(h, c, scene, events, result):
    start, seen, groups = replay_decisions(h, c)
    result.update(random_packets=seen, random_drops=len(groups[0]))
    rows = result["episodes"] = recoveries(h, c, groups)
    presses = scene["presses"]
    result.update(attempts=len(presses), submitted=sum(p["submitted"] for p in presses),
                  app_down=sum(e["event"].endswith("_down") and e["event"][:3] not in ("F23","F24") for e in events),
                  app_up=sum(e["event"].endswith("_up") and e["event"][:3] not in ("F23","F24") for e in events))
    keys = pair_keys(presses, events)
    require(scene["same_session"] and result["attempts"] == result["submitted"] and
            presses[0]["request_us"] < start and presses[-1]["request_us"] > rows[-1]["draw_us"],
            "rejected input or incomplete coverage")
    clock = Clock(ping_bounds(h, c))
    visible = {e["count"]: e["us"] for e in scene["visible"]}
    require(scene["observer_completed"] and 0 in visible and max(visible) == len(presses),
            "missing initial or final visible board counter")
    counts = sorted(visible)
    samples = []
    for n, (press, key) in enumerate(zip(presses, keys[2:-4:2]), 1):
        stamp = press["request_us"]
        lo, hi = clock(stamp)
        applied = key["steady_us"]
        require(applied >= lo and applied <= keys[2*n+1]["steady_us"], "impossible key timing")
        # The midpoint estimates one-way time. Bounds allow asymmetric paths.
        shown = counts[bisect_left(counts, n)]
        require(visible[shown] >= stamp, "board changed before input")
        samples.append(dict(stamp=stamp, app_us=applied-(lo+hi)//2,
                            uncertainty_us=(hi-lo+1)//2, exact=shown == n,
                            visible_us=visible[shown]-stamp))
    for row in rows:
        row["keys"] = sum(row["freeze_start_us"] <= s["stamp"] < row["draw_us"] for s in samples)
    require(all(row["keys"] for row in rows if row["phase"]), "burst without in-stall input")
    stalls = [s for s in samples if any(r["freeze_start_us"] <= s["stamp"] < r["draw_us"] for r in rows)]
    require(stalls, "no input during stalls")
    result["clock_error_us"] = max(s["uncertainty_us"] for s in samples)
    for label, items in (("all", samples), ("stalled", stalls)):
        result[label] = dict(app_us=distribution(s["app_us"] for s in items),
                             visible_us=distribution(s["visible_us"] for s in items if s["exact"]),
                             catchup_us=distribution(s["visible_us"] for s in items))
    return keys
