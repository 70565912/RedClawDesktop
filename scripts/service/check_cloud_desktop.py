"""Score allowlisted RedClaw receipts from two independent Windows jobs."""

import json
import os
import sys
from bisect import bisect_left
from datetime import datetime
from pathlib import Path
from statistics import median


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def utc(row):
    stamp = row["utc"] if isinstance(row, dict) else row
    instant = datetime.fromisoformat(stamp.replace("Z", "+00:00"))
    require(instant.tzinfo is not None, "missing timestamp timezone")
    return round(instant.timestamp() * 1_000_000)


SEC = 1_000_000
REFERENCES = {"ref1100": 1100000, "ref840": 840000, "ref1000": 1000000}
CURVES = ("curve", "curve2", "curve3")


def between(rows, start, end):
    return [r for r in rows if start <= utc(r) < end]


def live(peer):
    rows = peer["session_samples"]
    i = next(i for i, r in enumerate(rows)
             if r["phase"] == "streaming" and r["connected"] and r["channel_open"])
    return rows[i:]


def continuity(rows, end, role):
    samples = [r for r in rows if utc(r) <= end]
    require(len(samples) > 1 and end - utc(samples[-1]) < 6 * SEC, role + " incomplete sampling")
    first = samples[0]
    require(first["generation"] > 0 and first["worker_id"] > 0, role + " missing identity")
    require(all(0 < utc(y) - utc(x) < 6 * SEC for x, y in zip(samples, samples[1:])),
            role + " discontinuous sampling")
    require(all(r["generation"] == first["generation"] and r["worker_id"] == first["worker_id"]
                and r["ice_state"] == "connected" and r["connected"] and r["channel_open"]
                and r["synthetic"] == r["gui_decode_failures"] == r["gui_present_failures"] == 0
                for r in samples), role + " session change or media failure")
    require(any(r["remote_revision_present"] for r in samples), role + " missing DHT peer")
    return first["generation"]


def still(host, controller, directory, end, result):
    start = utc(host["static_requested_utc"])
    scenes = host["host_scenes"]
    images = between(scenes["still_pictures"], start, end)
    admitted = {(r["fields"]["frame_id"], r["fields"]["bytes"])
                for r in images if r["stage"] == "admitted"}
    require(len(admitted) == 1, "expected one unique admitted still")
    frame, size = admitted.pop()
    ack = min(utc(r) for r in images if r["stage"] == "presented" and r["fields"]["frame_id"] == frame)
    require(frame > 0 and ack >= min(utc(r) for r in images if r["stage"] == "admitted"),
            "still presentation preceded admission")
    refresh = between(scenes["static_refresh"], start, ack + 1)[-1]["fields"]
    budget = refresh["still_bitrate_kbps"]
    require(0 < size * 8 <= budget * 1000 and refresh["held_bitrate_kbps"] < budget,
            "invalid one-second still budget")
    # Both status counters are periodically published. Start after their first settled update.
    hs = between(live(host), ack + 6 * SEC, end)
    cs = between(live(controller), ack + 6 * SEC, end)
    require(len(hs) >= 2 and len(cs) >= 2, "missing quiet window")
    quiet = min(utc(hs[-1]), utc(cs[-1])) - max(utc(hs[0]), utc(cs[0]))
    require(quiet >= 10 * SEC and len({(r["captured"], r["transmitted"]) for r in hs}) == 1
            and all(r["board_mode"] == "static" for r in hs)
            and len({r["gui_presented"] for r in cs}) == 1, "still did not settle")
    playback = between(scenes["playback"], ack, end)
    require(playback and all(r["fields"]["applied_fps"] <= refresh["submission_fps"]
                             for r in playback), "static refresh raised cadence")
    require(controller["board_pixels"] and (directory / "board-static.png").is_file(),
            "missing marker-verified static crop")
    result["still"] = dict(frame=frame, bytes=size, nominal_kbps=budget,
                           quiet_seconds=quiet / SEC, visual_review_required=True)


def clock_bounds(events, release, trace):
    # The supervisor can log a second copy later. Use the first record for each ACK.
    matched = {}
    for event in between(events, release - 30 * SEC, release + 40 * SEC):
        f = event["fields"]
        if (f.get("handoff_to_feedback_us", 0) > 0 and f["sent_revision"] == f["feedback_revision"]
                and 0 < f["send_us"] <= f["ack_host_us"] <= f["log_host_us"]):
            matched.setdefault(f["feedback_id"], (utc(event), f))
    require(len(matched) >= 2, "insufficient matched packet timings")
    bounds = []
    for logged, f in matched.values():
        ack = logged + f["ack_host_us"] - f["log_host_us"]
        receive = trace["anchor_utc_us"] + f["recv_us"] - trace["anchor_steady_us"]
        bounds.append((receive - ack, receive - ack + f["handoff_to_feedback_us"]))
    # Account for log stamping, receiver time quantization and clock reading jitter.
    low = max(x for x, _ in bounds) - 15000
    high = min(y for _, y in bounds) + 15000
    require(low <= high and high - low < SEC, "inconsistent or ambiguous peer clocks")
    return low, high


def count(frames, left, right):
    return bisect_left(frames, right) - bisect_left(frames, left)


def presentation_windows(frames, release, low, high, result):
    require(low <= high and high - low < 5 * SEC, "ambiguous presentation clock")
    # Use only five-second windows fully inside the first ten seconds for EVERY
    # feasible clock offset. Include both edges of the search interval.
    begin = release + high
    last = release + low + 5 * SEC
    starts = [begin, last] + frames[bisect_left(frames, begin):bisect_left(frames, last)]
    best, when = max((count(frames, s, s + 5 * SEC), s) for s in starts)
    result["best_five_frames"] = best
    result["window_start_us"] = when - release
    result["first_ten_nominal"] = count(frames, release, release + 10 * SEC)
    require(best >= 60, "fewer than 60 new presentations in every complete five-second window")


def natural_motion(frames, release, low, high, result):
    """R33 uses independent GUI presentations, even when the Host never selected 1 FPS."""
    presentation_windows(frames, release, low, high, result)
    begin, last = release + high, release + low + 25 * SEC
    starts = [begin, *frames[bisect_left(frames, begin):bisect_left(frames, last)], last]
    for start in starts:
        delivered = count(frames, start, start + 5 * SEC)
        if delivered >= 120:
            result["confirmed"] = dict(after_seconds=(start + 5 * SEC - low - release) / SEC,
                                       delivered=delivered, fps=delivered / 5, window_ms=5000,
                                       evidence="controller_gui")
            return
    raise ValueError("no complete five-second GUI window at 24 FPS within 30 seconds")


def motion(frames, release, low, high, events, result):
    """Historical R32 trial corroboration for archived reports only."""
    presentation_windows(frames, release, low, high, result)
    for event in between(events, release, release + 30 * SEC + 1):
        f = event["fields"]
        if not f.get("trial_confirmed") or f.get("trial_landed"):
            continue
        elapsed = f["trial_observed_ms"]
        end = utc(event)
        start = end - elapsed * 1000
        delivered = f["trial_delivered_frames"]
        if (start < release or elapsed < 5000 or delivered * 1000 < 24 * elapsed
                or f["fps_before"] != f["fps_after"] or f["fps_after"] < 24
                or f["trial_sent_frames"] < delivered or min(f["source_revision"], f["rate_revision"]) <= 0):
            continue
        gui = count(frames, start + high, end + low)
        # Check the common portion independently of the Host's counter deltas.
        if (gui + 1) * SEC < 24 * (end + low - start - high):
            continue
        result["confirmed"] = dict(after_seconds=(end - release) / SEC, window_ms=elapsed,
                                   delivered=delivered, fps=round(delivered * 1000 / elapsed, 3),
                                   rate_revision=f["rate_revision"], source_revision=f["source_revision"],
                                   common_window_presentations=gui)
        return
    raise ValueError("no corroborated 24 FPS trial within 30 seconds")


def segment_metrics(frames, start, end, low, high, decisions):
    # Count only the time common to all plausible clock offsets.
    a, b = start + high, end + low
    span = min(22 * SEC, b - a)
    require(span >= 19 * SEC, "short comparison window")
    samples = [r["fields"] for r in between(decisions, start, end)]
    require(samples and len(samples) * 2 * SEC >= end - start, "sparse adaptation decisions")
    last_feedback = 0
    persistent = streak = 0
    estimates, rates = [], []
    for f in samples:
        if not f["feedback_fresh"] or f["matched_feedback"] <= last_feedback:
            streak = 0
            continue
        last_feedback = f["matched_feedback"]
        estimates.append(f["media_queue_ms"])
        if f["delivery_valid"]:
            rates.append(f["measured_delivery_kbps"])
        # A single frame burst or an inherited queue that drains is not a buildup.
        if (len(estimates) > 1 and estimates[-1] > estimates[-2]
                and estimates[-1] * 1000 > f["queue_allowance_us"]):
            streak += 1
            persistent = max(persistent, streak)
        else:
            streak = 0
    require(estimates, "missing matched feedback in limited segment")
    return dict(first_fps=count(frames, a, a + span) * SEC / span,
                last_fps=count(frames, b - span, b) * SEC / span,
                low_seconds=sum(count(frames, t, t + SEC) <= 1 for t in range(a, b - SEC + 1, SEC)),
                queue_rises=persistent, matched_queue_peak_ms=max(estimates),
                median_delivery_kbps=median(rates) if rates else None,
                peak_ack_kbps=max(s["acked_bitrate_kbps"] for s in samples))


def compare_curves(profiles, comparison):
    # Each constant-rate run starts at full speed. Use its entry cost only
    # for the initial downshift, then compare with sustained limited delivery.
    require(all(profiles[p]["passed"] for p in (*REFERENCES, *CURVES, "varying")),
            "incomplete reference or replay")
    refs = [profiles[p]["curve"][0] for p in REFERENCES]
    require([s["bps"] for s in refs] == list(REFERENCES.values()), "wrong reference rate")
    targets = [refs[0]["first_fps"], refs[1]["last_fps"], refs[2]["last_fps"]]
    comparison["reference_fps"] = targets
    require(all(s["last_fps"] > 3 for s in refs) and targets[0] > 0,
            "constant reference did not leave low-FPS recovery")
    complete = comparison["complete_replays"] = []
    for name in (*CURVES, "varying"):
        replay = profiles[name]
        segments = replay["curve"]
        require([s["bps"] for s in segments] == list(REFERENCES.values()), "wrong comparison curve")
        ratios = [s["last_fps"] / ref for s, ref in zip(segments, targets)]
        replay["relative_delivery"] = ratios
        if name in CURVES and min(ratios) >= 0.75:
            complete.append(name)
    scores = [profiles[name]["relative_delivery"] for name in CURVES]
    typical = [median(values) for values in zip(*scores)]
    comparison["median_relative_delivery"] = typical
    # Allow a quarter of a segment for adjustment. A good earlier segment
    # cannot compensate for staying in protection after the bandwidth rises.
    require(len(complete) >= 2, "fewer than two complete clean curve replays at 75 percent of reference")
    require(profiles["varying"]["relative_delivery"][-1] >= 0.75,
            "delivery still suppressed after external loss and bandwidth increase")
    for name in (*CURVES, "varying"):
        for segment in profiles[name]["curve"]:
            require(segment["queue_rises"] < 3, name + " repeated above-allowance queue growth")
            if comparison.get("historical_trials", True):
                require(not segment["repeated_rollback"], name + " repeated failed rate without more budget")
    comparison["passed"] = True


def trial_opening(opening, fields):
    before, after = fields["fps_before"], fields["fps_after"]
    if not fields["trial_active"] or before == after:
        return opening
    if after > before:
        return fields
    # A falling RTT can reduce an unconfirmed trial once. Keep its original
    # wire budget for the repeated-rollback check, even if the estimate changed.
    require(opening and opening["source_revision"] == fields["source_revision"]
            and opening["fps_after"] == before and not opening.get("reduced_from")
            and opening["fps_before"] <= 3 and opening["fps_before"] < after == before * 3 // 4
            and fields["rtt_state"] == 3 and fields["rtt_new"] and fields["rtt_queue_ms"] < 200
            and fields["revision_consistent"] and fields["sent_known"] and fields["sent_delta"] > 0
            and min(fields["decoded_delta"], fields["presented_delta"]) >= fields["sent_delta"]
            and not fields["trial_confirmed"], "unmatched provisional RTT reduction")
    return dict(opening, fps_after=after, reduced_from=before)


def link_case(profile, host, client, hd, cd, result):
    h, c = read(hd / "link-host.json"), read(cd / "link-controller.json")
    for role, item in (("host", h), ("controller", c)):
        require(item["role"] == role and item["matching_udp_endpoint"] and item["complete"]
                and item["removed"] and item["local_udp_port"] == 55000, "incomplete link fixture or cleanup")
    varying = profile in CURVES or profile == "varying"
    reference = profile in REFERENCES
    if reference:
        rates, durations = [REFERENCES[profile]], [66]
    elif varying:
        rates, durations = list(REFERENCES.values()), [22, 22, 22]
    else:
        rates, durations = [630784, 262144], [22, 46]
    timeline = h["events"]
    require([s["stage"] for s in timeline] == ["cap_active"] * len(rates) + ["cap_released"]
            and [s["bits_per_second"] for s in timeline] == rates + [0], "unexpected link curve")
    times = list(map(utc, timeline))
    first, release = times[0], times[-1]
    end = utc(live(client)[-1])
    require(utc(host["static_requested_utc"]) >= release + 60 * SEC, "short post-release motion")
    trace = client["presentation_trace"]
    require(client["trace_armed"] and trace["overflow"] == 0, "trace missing or overflowed")
    anchor = trace["anchor_utc_us"]
    frames = [anchor + x for x in trace["frame_offsets_us"]]
    events = sorted(host["runtime_events"], key=utc)
    low, high = clock_bounds(events, release, trace)
    result["clock_offset_us"] = [low, high]
    require(anchor + trace["armed_offset_us"] <= first - 40 * SEC + low
            and anchor + trace["last_offset_us"] >= release + 60 * SEC + high
            and frames and all(a <= b for a, b in zip(frames, frames[1:])), "incomplete GUI trace")
    loss = c["events"]
    if profile in ("network", "varying"):
        require([s["stage"] for s in loss] == ["loss_window_active", "loss_window_released"]
                and c["dropped_packets"] > 0, "no confirmed WFP drops")
        on, off = map(utc, loss)
        require(on < off < first + low and count(frames, on - 3 * SEC, on)
                and count(frames, off, first + low) >= 2, "no separate recovery after wire loss")
        result["wire_loss"] = dict(dropped=c["dropped_packets"], duration_us=off-on,
                                   first_presentation_us=frames[bisect_left(frames, off)]-off)
    else:
        require(not loss, "unexpected pre-cap impairment")
    base_start = utc(loss[-1]) + SEC if loss else first - 40 * SEC + high
    base_end = first + low
    require(base_end > base_start + 5 * SEC, "missing motion baseline")
    baseline = count(frames, base_start, base_end) * SEC / (base_end - base_start)
    result["baseline_fps"] = round(baseline, 3)
    if profile != "varying":
        require(baseline > 24, "baseline did not sustain above 24 FPS")
    result["curve"] = []
    decisions = {}
    for event in events:
        f = event["fields"]
        if "fps_before" in f:
            decisions.setdefault(f["decision_ms"], event)
    for i, rate in enumerate(rates):
        a, b = times[i:i+2]
        require(abs((b-a)/SEC - durations[i]) < 2, "incorrect cap duration")
        samples = [e["fields"] for e in between(events, a, b)]
        applied = sorted({s["applied_fps"] for s in samples if "applied_fps" in s})
        require(applied and count(frames, a + high, b + low) > 0, "missing applied rate or playback")
        transport = [s for s in samples if "transport_queue_delay_ms" in s]
        metrics = segment_metrics(frames, a, b, low, high, decisions.values()) if varying or reference else {}
        result["curve"].append(dict(bps=rate, seconds=(b-a)/SEC, applied=applied,
                                    **metrics,
                                    fps=round(count(frames, a, b)*SEC/(b-a), 3),
                                    delivery_kbps=sorted({s["delivery_bitrate_kbps"] for s in transport}),
                                    peak_loss_per_mille=max(s["transport_loss_per_mille"] for s in transport),
                                    peak_queue_ms=max(s["transport_queue_delay_ms"] for s in transport),
                                    peak_rtt_ms=max(s["rtt_queue_delay_ms"] for s in samples
                                                    if "rtt_queue_delay_ms" in s)))
    result["post_30_60_fps"] = round(count(frames, release+30*SEC, release+60*SEC)/30, 3)
    rollbacks = result["rollbacks"] = []
    opening = None
    for event in decisions.values():
        f = event["fields"]
        if "trial_active" not in f:
            continue
        opening = trial_opening(opening, f)
        if not first <= utc(event) < release + 60 * SEC:
            continue
        if event.get("rollback"):
            at = utc(event) - release
            reason = event.get("rollback_reason")
            require(reason and reason != "none", "missing trial rollback reason")
            require(opening and opening["source_revision"] == f["source_revision"]
                    and opening["fps_after"] == f["fps_before"], "missing trial opening")
            rollbacks.append(dict(at_us=at, revision=f["rate_revision"], target=f["fps_after"],
                                  candidate=f["fps_before"], reason=reason, budget=opening["media_budget_kbps"]))
            opening = None
    if varying or reference:
        for segment, a, b in zip(result["curve"], times, times[1:]):
            failures = [r for r in rollbacks if a <= release + r["at_us"] < b and r["target"] <= 3]
            segment["repeated_rollback"] = any(
                y["candidate"] >= x["candidate"] and y["budget"] <= x["budget"]
                for x, y in zip(failures, failures[1:]))
        # Compare the independent curve with each transport observation. A
        # complete trace is required even if the link never supports 24 FPS.
        post = []
        for i in range(0, 60, 10):
            a = release + i * SEC
            b = a + 10 * SEC
            post.append(count(frames, a + high, b + low))
        result["post_frames_by_10s"] = post
        require(all(post[-3:]), "playback stalled after varying caps")
        result["curve_review_required"] = True
    else:
        natural_motion(frames, release, low, high, result)
    still(host, client, cd, end, result)
    return end

def scene_case(host, client, cd, result, loss_only):
    cs = live(client)
    counters = client["loss"]["desktop"]
    lost = counters["qa_media_loss_frame_id"]
    recovered = counters["qa_media_recovery_keyframe_id"]
    require(counters["qa_media_fragment_drops"] == 1 and counters["incomplete_frames_dropped"] >= 1
            and 0 < lost < recovered and any(r["fields"]["frame_id"] == lost and r["reason"]
                                             for r in client["loss"]["incomplete"]),
            "missing incomplete-frame discard")
    evidence = host["host_scenes"]
    feedback = [r["fields"] for r in host["loss"]["incomplete"]
                if r["classification"] == "fresh" and r["fields"]["frame_id"] == lost
                and r["fields"]["observed_revision"] == r["fields"]["current_revision"]]
    gaps = [s["fields"]["transport_lost_packets_total"] for s in evidence["transport"]
            if utc(cs[0]) <= utc(s) <= utc(cs[-1])]
    require(feedback and gaps and max(gaps) > min(gaps), "missing same-session packet gap or fresh feedback")
    verify_recovery(cs, evidence["playback"], recovered)
    result["fragment"] = dict(lost=lost, recovered=recovered, feedback_ms=feedback[0]["feedback_age_ms"],
                              packet_gaps=max(gaps)-min(gaps))
    if loss_only:
        return utc(cs[-1])
    scenes = read(cd / "scenes.json")
    still_scene, pause, lease = (scenes[k] for k in ("static_scene", "pause_resume", "input_lease"))
    require(scenes["generation"] == cs[0]["generation"] and still_scene["same_session"]
            and still_scene["measured"] and still_scene["board_pixels_captured"]
            and still_scene["gui_presented_delta"] == 0 and (cd / "board-static.png").is_file(),
            "static scene not confirmed")
    require(pause["passed_on_controller"] and pause["same_session"] and pause["decoder_pause_logged"]
            and pause["gui_presentations_while_paused"] == 0 and pause["new_gui_presentations"] > 0
            and pause["new_displayable_recovery_ack"] and pause["board_pixels_captured_after_resume"]
            and (cd / "board-resumed.png").is_file(), "pause/resume failed")
    result["resume_presentations"] = pause["new_gui_presentations"]
    hold, release = utc(lease["hold_utc"]), utc(lease["release_utc"])
    require(lease["passed_on_controller"] and lease["same_session"] and lease["start_requests"] == 1
            and lease["lease_expired_received"] and lease["automatic_resume_logged"]
            and lease["recovery_key_submitted"], "missing automatic recovery")
    expiries = between(evidence["input_lease_expired"], hold, release)
    require(any(e["fields"]["last_sync_age_ms"] >= 3000 for e in expiries), "Host lease did not expire")
    keys = [e for e in evidence["input_events"] if e["event"] != "click"]
    require([e["event"] for e in keys] == ["F23_down", "F23_up", "F24_down", "F24_up"]
            and utc(keys[1]) < hold and utc(keys[2]) > release, "unexpected Host input sequence")
    result["input"] = dict(start_requests=1, expiry_ms=expiries[0]["fields"]["last_sync_age_ms"],
                           recovery_us=utc(keys[2])-release, applied_keys=["F23", "F24"])
    result["display_switch"] = "not_tested"
    return utc(keys[-1])


def verify_recovery(samples, playback, recovered):
    # Reassembly can succeed even when the GUI discards the output. Require
    # a new recovery ACK, then further draws, and the Host's frame-ID echo
    # from actual GUI draws before the pause or any following scenario.
    require(any(r["decoder_recovery_displayable_acks"] > samples[0]["decoder_recovery_displayable_acks"]
                and r["gui_presented"] < samples[-1]["gui_presented"] for r in samples),
            "missing new recovery ACK and subsequent presentation")
    reports = between(playback, utc(samples[0]), utc(samples[-1]))
    require(any(r["fields"]["peer_presented_frame_id"] >= r["fields"]["peer_presented_keyframe_id"]
                >= recovered for r in reports), "no presented keyframe after incomplete frame")


def evaluate(root, commit, profiles, report):
    jobs = read(root / "jobs.json")
    ids = {job["name"]: job["runner_id"] for job in jobs if job["head_sha"] == commit}
    require(set(ids) == {"host", "controller"} and all(ids.values()) and len(set(ids.values())) == 2,
            "expected two distinct Windows jobs at the candidate SHA")
    report["runner_ids"] = ids
    hashes = report["hashes"] = {}
    report["criteria"] = "r33-visible-delivery"
    for profile in profiles:
        result = report["profiles"][profile] = {"passed": False}
        try:
            hd, cd = (root / ("windows-independent-" + role) / profile for role in ("host", "controller"))
            h, c = read(hd / "host.json"), read(cd / "controller.json")
            for role, peer in (("host", h), ("controller", c)):
                require(peer["commit"] == commit and peer["role"] == role and peer["profile"] == profile
                        and peer["run_id"] == report["run_id"] and peer["attempt"] == report["attempt"]
                        and peer["user_interactive"] and peer["display_count"] > 0,
                        role + " wrong candidate or job")
                binary = peer["runtime_sha256"]
                require(len(binary) == 64 and hashes.setdefault(role, binary) == binary,
                        role + " executable changed between scenarios")
            require(h["runner_public_key_sha256"] != c["runner_public_key_sha256"], "same peer key")
            require(h["loss"]["desktop"]["captured"] > 0 and c["loss"]["desktop"]["received"] > 0,
                    "missing real capture or received media")
            if profile in ("recovery", "weak"):
                from peer_observation.rtp_recovery import verify
                report["criteria"] = "r35-weak-keys" if profile == "weak" else "r34-rtp-recovery-and-window-input"
                scenes = read(cd / "scenes.json")
                require(scenes["generation"] == live(c)[0]["generation"], "different input session")
                end = verify(h, c, hd, cd, scenes, result, utc)
            elif profile in ("scenes", "loss"):
                end = scene_case(h, c, cd, result, profile == "loss")
            else:
                end = link_case(profile, h, c, hd, cd, result)
            hg = continuity(live(h), end, "host")
            cg = continuity(live(c), utc(live(c)[-1]), "controller")
            result["generations"] = [hg, cg]
            result["passed"] = True
        except (KeyError, ValueError, TypeError, IndexError, OSError, StopIteration) as error:
            result["error"] = type(error).__name__ + " " + str(error)
    report["passed"] = bool(profiles) and all(p["passed"] for p in report["profiles"].values())
    if set(profiles).intersection((*REFERENCES, "curve2", "curve3")):
        comparison = report["tracking"] = {"passed": False, "historical_trials": False}
        try:
            compare_curves(report["profiles"], comparison)
        except (KeyError, ValueError, TypeError, IndexError) as error:
            comparison["error"] = str(error)
            report["passed"] = False


if __name__ == "__main__":
    folder, sha, *selected = sys.argv[1:]
    path = Path(folder)
    summary = dict(passed=False, commit=sha, run_id=os.environ["GITHUB_RUN_ID"],
                   attempt=os.environ["GITHUB_RUN_ATTEMPT"], profiles={})
    try:
        evaluate(path, sha, selected, summary)
    finally:
        payload = json.dumps(summary, indent=2)
        print(payload)
        (path / "acceptance.json").write_text(payload, encoding="utf-8")
    sys.exit(0 if summary["passed"] else 1)
