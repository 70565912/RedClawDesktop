"""Match native RTP faults to displayed frames using the Controller clock."""
from collections import defaultdict

from .timeline import Kind as K, require, unpack


def check_draw(h, c, packets, fid):
    seqs = sorted(packets[fid])
    rx = c[K.RX]
    require(seqs and all(s in rx and rx[s].a == fid and rx[s].c == i and rx[s].d == len(seqs)
                         and h[K.SEND][s].b == rx[s].b and h[K.SEND][s].e == (i == 0)
                         and h[K.SEND][s].d == rx[s].e == h[K.ENCODE][fid].c
                         for i, s in enumerate(seqs)), f"unmatched frame {fid}")
    assembly, end = c[K.ASSEMBLY][fid], c[K.END][fid]
    require(assembly.b == 0 and end.a == end.b == 1 and
            max(rx[s].t for s in seqs) <= assembly.t <= c[K.BEGIN][fid].t <= end.t <= c[K.DRAW][fid].t,
            f"invalid decode or presentation {fid}")


def measure(h, c, faults):
    require([f["kind"] for f in faults] == ["reorder", "loss"] * 3, "incomplete fault sequence")
    require({e.b for e in h[K.ENCODE].values()} == {30}, "changed supply ceiling")
    draws = sorted((e.t, fid) for fid, e in c[K.DRAW].items())
    packets = defaultdict(list)
    for seq, packet in h[K.SEND].items():
        packets[packet.a].append(seq)
    rows = []
    for i, fault in enumerate(faults):
        t, fid = fault["fault_us"], fault["frame"]
        require(len(packets[fid]) >= 3 and not h[K.ENCODE][fid].d, "unexpected fault target")
        before = max((at for at, _ in draws if at < t), default=None)
        require(before is not None, "missing baseline presentation")
        first, shown = next((at, f) for at, f in draws if at >= t and f >= fid)
        second, following = next((at, f) for at, f in draws if at > first and f > shown)
        check_draw(h, c, packets, shown)
        check_draw(h, c, packets, following)
        missing = set(packets[fid]) - c[K.MEMBER].keys()
        if fault["kind"] == "loss":
            require(missing == {sorted(packets[fid])[1]} and fid not in c[K.DRAW]
                    and shown > fid and h[K.ENCODE][shown].d == 1, "missing isolated loss or recovery IDR")
        else:
            require(not missing and shown == fid, "reordered frame did not reach display intact")
        if i + 1 < len(faults):
            require(second < faults[i+1]["fault_us"] and following < faults[i+1]["frame"],
                    "recovery crossed the next fault")
        rows.append(dict(kind=fault["kind"], frame=fid, shown=shown, following=following,
                         missing=len(missing), recovery_us=first-t, next_us=second-t,
                         visible_gap_us=first-before, key_after_draw_us=fault["request_us"]-first))
    return rows


def check_keys(faults, rows, events):
    wanted = ["F24", "F23"] * 3
    require([f["key"] for f in faults] == wanted and len(rows) == 6, "wrong key sequence")
    for i, (fault, row) in enumerate(zip(faults, rows)):
        require(fault["submitted"] and fault["same_session"] and row["key_after_draw_us"] >= 0
                and (i == 5 or fault["request_us"] < faults[i+1]["fault_us"]),
                f"key outside recovery {i+1}")
    expected = [key + suffix for key in ["F23", *wanted, "F24"] for suffix in ("_down", "_up")]
    keys = [event for event in events if event["event"] != "click"]
    require([e["event"] for e in keys] == expected and len({e["display"] for e in keys}) == 1,
            "missing, extra or misordered Host window key event")
    return keys


def verify(host, client, hd, cd, scenes, result, utc):
    h = unpack((hd / "timeline-host.bin").read_bytes(), host)
    c = unpack((cd / "timeline-controller.bin").read_bytes(), client)
    require(host["media_paths"] == client["media_paths"] == [1] and host["priority_modes"] == [1],
            "native track or control priority missing")
    result["codec"] = host["video_codecs"]
    result["draws"] = len(c[K.DRAW])
    evidence, lease = host["host_scenes"], scenes["input_lease"]
    if client["profile"] == "weak":
        from .weak_link import verify_weak
        faults = scenes["presses"]
        keys = verify_weak(h, c, scenes, evidence["input_events"], result)
    else:
        faults = scenes["faults"]
        result["faults"] = measure(h, c, faults)
        keys = check_keys(faults, result["faults"], evidence["input_events"])
    result["window_key_pairs"] = len(keys) // 2
    require(lease["start_requests"] == 1 and lease["same_session"] and lease["passed_on_controller"]
            and lease["lease_expired_received"] and lease["automatic_resume_logged"]
            and lease["recovery_key_submitted"], "missing single-Start automatic recovery")
    hold, release = utc(lease["hold_utc"]), utc(lease["release_utc"])
    require(utc(lease["visible_F23_utc"]) < utc(faults[0]["request_utc"])
            < utc(faults[-1]["request_utc"]) < utc(scenes["post_fault_tile"]) < hold < release
            < utc(lease["visible_F24_utc"]), "missing visible application response")
    expiries = [e for e in evidence["input_lease_expired"] if hold <= utc(e) < release
                and e["fields"]["last_sync_age_ms"] >= 3000]
    require(expiries and utc(keys[-3]) < hold and utc(keys[-2]) > release,
            "missing Host lease expiration or resumed key")
    result.update(start_requests=lease["start_requests"], expiry_ms=expiries[0]["fields"]["last_sync_age_ms"],
                  automatic_resume=True)
    return utc(keys[-1])
