"""Verify same-session recovery on the paired Windows receipts, without an FPS target."""
from collections import defaultdict
from itertools import groupby
import json
import os
from pathlib import Path
import sys

from check_paths import read, verify
from timeline import Clock, Kind as K, constraints, gui_check, require, unpack

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_cloud_desktop as gate

FULL_SUITE = {"cap", *gate.REFERENCES, *gate.CURVES, "varying", "scenes"}


def nal_layout(packets, assembled_bytes):
    # H.264, 12-byte RTP header, 64-byte first-packet extension including its header.
    # Relative to one four-byte Annex B prefix per packet, each FU-A part
    # removes 4+2 bytes. Each fragmented NAL restores a prefix and one NAL byte.
    # Only count forms implied by *every* possible split. No access to raw payload.
    n = len(packets)
    diff = sum(p.b - 12 + 4 for p in packets) - 64 - assembled_bytes
    if diff == 0:
        return True, False
    for units in range(1, n // 2 + 1):
        fragments, remainder = divmod(diff + 5 * units, 6)
        if not remainder and 2 * units <= fragments <= n:
            # The first solution need not be unique. Rule out all-FU layouts.
            all_fu, rem = divmod(6 * n - diff, 5)
            return rem != 0 or not 1 <= all_fu <= n // 2, True
    raise ValueError("inconsistent H.264 NAL and FU-A sizes")


def verify_video(h, c, trace):
    tx, rx, encoded = h[K.SEND], c[K.RX], h[K.ENCODE]
    require(tx and rx and c[K.DRAW], "missing video timeline")
    require(rx.keys() <= tx.keys(), "received unknown packet")
    require(all(12 < p.b <= 1200 and p.a in encoded and encoded[p.a].c == p.d
                for p in tx.values()), "invalid RTP size or frame revision")
    by_frame = defaultdict(list)
    for seq, packet in rx.items():
        require((packet.a, packet.b, packet.e, packet.c == 0) ==
                (tx[seq].a, tx[seq].b, tx[seq].d, tx[seq].e), "RTP identity mismatch")
        by_frame[packet.a].append(seq)
    single = fragmented = keys = 0
    for fid, draw in c[K.DRAW].items():
        ids = sorted(by_frame[fid])
        require(ids and all(seq == ids[0] + i and rx[seq].c == i and rx[seq].d == len(ids)
                            for i, seq in enumerate(ids)), f"incomplete displayed unit {fid}")
        assembly, start, end = c[K.ASSEMBLY][fid], c[K.BEGIN][fid], c[K.END][fid]
        require(assembly.b == 0 and end.a == end.b == 1
                and max(rx[seq].t for seq in ids) <= assembly.t <= start.t <= end.t <= draw.t,
                f"invalid receive/decode/draw sequence {fid}")
        small, split = nal_layout([rx[seq] for seq in ids], assembly.a)
        single += small
        fragmented += split
        keys += encoded[fid].d == 1
    gui = gui_check(c, trace)
    require(gui["matched"] == gui["legacy"] > 0 and keys, "unverified presentation")
    require(single and fragmented, "both H.264 NAL modes must reach the display")
    missing = sorted(tx.keys() - rx.keys())
    times = sorted(v.t for v in c[K.DRAW].values())
    return dict(rtp_sent=len(tx), rtp_parsed=len(rx), missing_valid_rx=len(missing),
                first_last_missing=[missing[0], missing[-1]] if missing else [],
                affected_frames=sorted({tx[n].a for n in missing}),
                draw=len(times), visible_keys=keys, gui=gui,
                with_single_nal_min=single, with_fu_a=fragmented,
                max_draw_gap_us=max((b-a for a, b in zip(times, times[1:])), default=0))


def verify_control(h, c, clock, stages):
    pings = h[K.PING]
    replies = (pings.keys() & h[K.PING_SENT].keys() & c[K.PING_RX].keys()
               & c[K.PONG_SENT].keys() & h[K.PONG_RX].keys())
    require(all(h[K.PING_SENT][n].a == 1 and c[K.PING_RX][n].t <= c[K.PONG_SENT][n].t
                and pings[n].t <= h[K.PONG_RX][n].t for n in replies), "invalid control ordering")
    # Bound the interval by actual motion telemetry. Exclude exit-time Pings
    # when the Controller has stopped and the Host is still shutting down.
    cuts = [s["steady_us"] for s in stages]
    cuts = [cuts[0] - 40_000_000, *cuts, cuts[-1] + 60_000_000]
    draws = [clock(row.t) for row in c[K.DRAW].values()]
    results = []
    for left, right in zip(cuts, cuts[1:]):
        requests = {n for n, ping in pings.items() if left <= ping.t < right}
        rtts = [h[K.PONG_RX][n].t - pings[n].t for n in requests & replies]
        visible = sum(left <= lo <= hi < right for lo, hi in draws)
        require(visible and rtts, "no displayed media or control exchange in load interval")
        results.append(dict(ping=len(requests), pong=len(rtts), longest_rtt_us=max(rtts),
                            visible=visible))
    return results


def counter(peer, key):
    return max((e["fields"][key] for e in peer["runtime_events"] if key in e["fields"]), default=None)


def packet_gaps(h, c, release_us):
    # RX starts after RTP validation. A gap can include rejected packets.
    # Keep SEND on the Host clock, DRAW intervals on the Controller clock.
    tx, draws = h[K.SEND], c[K.DRAW]
    missing = sorted(tx.keys() - c[K.RX].keys())
    gaps = []
    for _, group in groupby(enumerate(missing), lambda item: item[1] - item[0]):
        ids = [seq for _, seq in group]
        first, last = tx[ids[0]], tx[ids[-1]]
        before = max((i for i in draws if i < first.a), default=None)
        after = min((i for i in draws if i > last.a), default=None)
        gaps.append(dict(first_seq=ids[0], last_seq=ids[-1], count=len(ids),
                         first_frame=first.a, last_frame=last.a,
                         submit_us_relative_to_release=[first.t-release_us, last.t-release_us],
                         last_visible=before, next_visible=after,
                         next_is_key=bool(after and h[K.ENCODE][after].d),
                         draw_gap_us=draws[after].t-draws[before].t if before and after else None))
    return gaps


def verify_progress(h, c, clock, release_us, motion_end_us, result):
    # verify_video has already validated the full packet-to-display chain for
    # every DRAW. A delayed old frame or a solitary recovery image is insufficient.
    frames = sorted((event.t, fid, h[K.ENCODE][fid].t) for fid, event in c[K.DRAW].items())

    def progress(since, last_id=0):
        first_id = first_time = None
        for stamp, fid, encoded in frames:
            if fid <= last_id or encoded <= since:
                continue
            if since < motion_end_us and clock(stamp)[1] >= motion_end_us:
                continue
            if first_id is None:
                first_id, first_time = fid, stamp
            elif fid > first_id and stamp > first_time:
                return dict(first=first_id, subsequent=fid)
        return None

    result["after_release"] = progress(release_us)
    for gap in result["gaps"]:
        last = h[K.SEND][gap["last_seq"]]
        gap["progress"] = progress(last.t, gap["last_frame"])
    require(result["after_release"], "missing fresh playback after release during motion")
    require(all(g["progress"] for g in result["gaps"]), "missing playback progress after packet gap")


def network(profile, hd, cd, host, client, result):
    link = read(hd / "link-host.json")
    loss = read(cd / "link-controller.json")
    for role, fixture in (("host", link), ("controller", loss)):
        require(fixture["role"] == role and fixture["matching_udp_endpoint"]
                and fixture["complete"] and fixture["removed"] and fixture["local_udp_port"] == 55000,
                "missing or incomplete network fixture")
    stages = link["events"]
    rates = ([gate.REFERENCES[profile]] if profile in gate.REFERENCES else
             list(gate.REFERENCES.values()) if profile in (*gate.CURVES, "varying") else [630784, 262144])
    require([s["stage"] for s in stages] == ["cap_active"] * len(rates) + ["cap_released"]
            and [s["bits_per_second"] for s in stages] == rates + [0], "wrong load")
    if profile in ("network", "varying"):
        require(loss["dropped_packets"] > 0 and [s["stage"] for s in loss["events"]] ==
                ["loss_window_active", "loss_window_released"], "unverified loss fixture")
    else:
        require(not loss["events"], "unexpected external loss fixture")
    h = unpack((hd / "timeline-host.bin").read_bytes(), host)
    c = unpack((cd / "timeline-controller.bin").read_bytes(), client)
    result.update(load_bps=rates, injected_loss=loss.get("dropped_packets", 0),
                  load_us=[b["steady_us"] - a["steady_us"] for a, b in zip(stages, stages[1:])],
                  parse_failures=counter(client, "fragment_parse_failures"),
                  reassembly_failures=client["loss"]["desktop"]["reassembly_failures"],
                  incomplete_drops=client["loss"]["desktop"]["incomplete_frames_dropped"],
                  deadline_drops=counter(host, "pacer_deadline_drops"),
                  control_deferrals=counter(host, "control_deferrals"))
    result.update(verify_video(h, c, client["presentation_trace"]))
    result["feedback_without_valid_rx"] = len(c[K.MEMBER].keys() - c[K.RX].keys())
    clock = Clock(list(constraints(h, c, parse_failures=result["parse_failures"])))
    release = stages[-1]["steady_us"]
    # Translate a Host fixture event onto the same Host clock as SEND.
    motion_end = release + gate.utc(host["static_requested_utc"]) - gate.utc(stages[-1])
    require(motion_end >= release + 60 * gate.SEC, "incomplete post-release observation")
    result["gaps"] = packet_gaps(h, c, release)
    result["intervals"] = verify_control(h, c, clock, stages)
    verify_progress(h, c, clock, release, motion_end, result)
    require(all(s["ping"] == s["pong"] for s in result["intervals"]), "unanswered control request")
    return gate.utc(gate.live(client)[-1])


def evaluate(profiles):
    sha = os.environ["GITHUB_SHA"]
    jobs = read(Path("evidence/jobs.json"))
    ids = {j["name"]: j["runner_id"] for j in jobs if j["head_sha"] == sha}
    require(set(ids) == {"host", "controller"} and all(ids.values()) and len(set(ids.values())) == 2,
            "need two independent Windows jobs at the harness SHA")
    require(profiles and len(profiles) == len(set(profiles)), "empty or duplicate profile")
    paths = verify(profiles, os.environ["R32_COMMIT"], sha)
    Path("evidence/backpressure.json").write_text(json.dumps(paths, indent=2), encoding="utf-8")
    report = dict(criteria="r33-communication-recovery-v2", run_id=os.environ["GITHUB_RUN_ID"],
                  attempt=os.environ["GITHUB_RUN_ATTEMPT"], runner_ids=ids, paths=paths)
    for arm in ("baseline", "evidence"):
        cases = report[arm] = {}
        for profile in profiles:
            result = cases[profile] = dict(passed=False)
            try:
                hd, cd = [Path(arm, "windows-independent-" + role, profile)
                          for role in ("host", "controller")]
                h, c = read(hd / "host.json"), read(cd / "controller.json")
                require(all(p["user_interactive"] and p["display_count"] for p in (h, c))
                        and h["runner_public_key_sha256"] != c["runner_public_key_sha256"],
                        "no independent interactive desktops")
                result["captured"] = h["loss"]["desktop"]["captured"]
                result["received"] = c["loss"]["desktop"]["received"]
                require(result["captured"] and result["received"], "no live desktop")
                if profile in ("scenes", "loss"):
                    end = gate.scene_case(h, c, cd, result, profile == "loss")
                else:
                    end = network(profile, hd, cd, h, c, result)
                result["generations"] = [gate.continuity(gate.live(h), end, "host"),
                                         gate.continuity(gate.live(c), gate.utc(gate.live(c)[-1]), "controller")]
                result["passed"] = True
            except (KeyError, OSError, TypeError, ValueError, IndexError, StopIteration) as error:
                result["error"] = type(error).__name__ + " " + str(error)
    summarize(report)
    return report


def summarize(report):
    cases, paths = report["evidence"], report["paths"]
    network_cases = [r for r in cases.values() if "intervals" in r]
    report["missing_profiles"] = sorted(FULL_SUITE - cases.keys())
    report["sender_verified"] = paths["passed"] and all(
        name in paths["profiles"]["evidence"] for name in FULL_SUITE - {"scenes"})
    report["passed"] = (not report["missing_profiles"] and report["sender_verified"]
                        and all(r["passed"] for r in cases.values()))
    # These diagnostics do not impose a zero-loss requirement or delay threshold.
    groups = report["observations"] = {}
    for key, injected in (("without_injection", False), ("with_injection", True)):
        selected = [r for r in network_cases if bool(r["injected_loss"]) == injected]
        gaps = [gap for r in selected for gap in r["gaps"]]
        intervals = [s for r in selected for s in r["intervals"]]
        groups[key] = dict(sessions=len(selected),
                           submitted_packets=sum(r["rtp_sent"] for r in selected),
                           missing_valid_rx=sum(r["missing_valid_rx"] for r in selected),
                           gaps=len(gaps), recovered=sum(bool(g.get("progress")) for g in gaps),
                           release_progress=sum(bool(r.get("after_release")) for r in selected),
                           requests=sum(s["ping"] for s in intervals),
                           replies=sum(s["pong"] for s in intervals),
                           longest_rtt_us=max((s["longest_rtt_us"] for s in intervals), default=None),
                           longest_draw_gap_us=max((r["max_draw_gap_us"] for r in selected), default=None))


if __name__ == "__main__":
    summary = evaluate(sys.argv[1:])
    payload = json.dumps(summary, indent=2)
    Path("evidence/communication.json").write_text(payload, encoding="utf-8")
    print(payload)
    sys.exit(0 if summary["passed"] else 1)
