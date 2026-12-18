"""Independent 1 FPS fixture. Never substitute this score for the natural cap."""
import json
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_cloud_desktop as gate


def check(root, report):
    gate.evaluate(root, report["commit"], ["onefps"], report)
    score = report["profiles"]["onefps"]
    for role in ("host", "controller"):
        peer = root / ("windows-independent-" + role)
        receipt = gate.read(peer / "onefps" / (role + ".json"))
        natural = gate.read(peer / "cap" / (role + ".json"))
        gate.require(receipt["runtime_sha256"] == natural["runtime_sha256"]
                     and receipt["media_paths"] == [1] and receipt["requested_rtp"],
                     "diagnostic path or executable mismatch")
        if role == "host":
            gate.require(receipt["priority_modes"] == [1], "missing SRTP control protection")
            events = receipt["runtime_events"]
            link = gate.read(peer / "onefps" / "link-host.json")
            gate.require(not any(r["fields"].get("qa_one_fps") for r in natural["runtime_events"]),
                         "unexpected clamp in ordinary cap")
        else:
            trace = receipt["presentation_trace"]
    on, off = [gate.utc(link[k]) for k in ("one_fps_set", "one_fps_reset")]
    release = gate.utc(link["events"][-1])
    gate.require(19 * gate.SEC <= off-on <= 22 * gate.SEC and 0 <= off-release < gate.SEC,
                 "invalid diagnostic interval")
    settled = gate.between(events, on + 5 * gate.SEC, release)
    applied = [r["fields"]["applied_fps"] for r in settled if "applied_fps" in r["fields"]]
    low, high = score["clock_offset_us"]
    frames = [trace["anchor_utc_us"] + t for t in trace["frame_offsets_us"]]
    shown = gate.count(frames, on + 5 * gate.SEC + high, release + low)
    report["fixture"] = dict(hold_ms=(off-on)/1000, release_skew_ms=(off-release)/1000,
                             settled_applied=applied, common_presentations=shown)
    gate.require(any(e["fields"].get("qa_one_fps") == 1 for e in gate.between(events,on,off))
                 and len(applied) >= 2 and set(applied) == {1} and shown > 0,
                 "no sustained, visible 1 FPS starting condition")
    gate.require(any(e["fields"].get("qa_one_fps") == 0 for e in gate.between(events,off,off+10*gate.SEC))
                 and not any(e["fields"].get("qa_one_fps") for e in events if gate.utc(e) > off+gate.SEC),
                 "no autonomous controller release")


if __name__ == "__main__":
    root = Path(sys.argv[1])
    report = dict(passed=False, commit=sys.argv[2], run_id=os.environ["GITHUB_RUN_ID"],
                  attempt=os.environ["GITHUB_RUN_ATTEMPT"], profiles={})
    try:
        check(root, report)
    except (ValueError, KeyError, IndexError, StopIteration, OSError, TypeError) as error:
        report.update(passed=False, fixture_error=str(error))
    (root / "onefps-diagnostic.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    sys.exit(0 if report["passed"] else 1)
