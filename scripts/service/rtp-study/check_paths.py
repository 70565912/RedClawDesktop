"""Validate the protected R32/R33 pair without trusting an environment flag."""
import json
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "peer_observation"))
from timeline import Kind, require, unpack


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def inspect_sender(directory, host, candidate):
    events = unpack((directory / "timeline-host.bin").read_bytes(), host)
    encoded = events[Kind.ENCODE]
    packets = events[Kind.SEND]
    require(encoded and packets, "empty Host timing")
    completed = {}
    for packet in packets.values():
        require(packet.a in encoded and encoded[packet.a].t <= packet.c <= packet.t,
                "fragment without causal encode")
        completed[packet.a] = max(packet.t, completed.get(packet.a, 0))
    busy_until = overlap = 0
    for identity, event in sorted(encoded.items(), key=lambda item: item[1].t):
        overlap += event.t < busy_until
        busy_until = max(busy_until, completed.get(identity, 0))
    rates = sorted({row.b for row in encoded.values()})
    decisions = [e["fields"] for e in host["runtime_events"] if "fps_before" in e["fields"]]
    require(decisions, "no decision samples")
    if candidate:
        require(rates == [30] and not overlap, "target changed or encoded ahead of sender")
        require(all(d.get("natural_backpressure") == 1 and d["encoded_waiting"] == 0
                    and d["active_frames"] in (0, 1) and d["fps_before"] == d["fps_after"] == 30
                    for d in decisions), "missing or inconsistent sender state")
    return dict(encoded=len(encoded), submitted=len(completed), overlap=overlap, supply_fps=rates)


def verify(profiles, reference, current):
    errors, hashes, results = [], {}, {}
    for arm, sha in (("baseline", reference), ("evidence", current)):
        results[arm] = {}
        for profile in profiles:
            for role in ("host", "controller"):
                directory = Path(arm, "windows-independent-" + role, profile)
                try:
                    row = read(directory / (role + ".json"))
                    require(row["source_commit"] == sha and row["commit"] == current
                            and row["profile"] == profile and row["role"] == role
                            and row["attempt"] == os.environ["GITHUB_RUN_ATTEMPT"]
                            and row["run_id"] == os.environ["GITHUB_RUN_ID"], "wrong build or session")
                    digest = row["runtime_sha256"]
                    require(len(digest) == 64 and hashes.setdefault((arm, role), digest) == digest,
                            "executable changed")
                    require(row["media_paths"] == [1] and row["requested_rtp"] is True, "SRTP not active")
                    if arm == "evidence" and os.environ.get("REQUIRE_MEDIA_DEFAULTS") == "1":
                        require(row.get("media_defaults") is True, "missing default-mode launch evidence")
                    if role == "host":
                        require(row["priority_modes"] == [1], "control priority not active")
                        require(row["video_codecs"] == ["h264"], "unexpected video codec")
                        if profile not in ("scenes", "loss"):
                            results[arm][profile] = inspect_sender(directory, row, arm == "evidence")
                except (KeyError, OSError, TypeError, ValueError) as exc:
                    errors.append(f"{arm}/{profile}/{role} {exc}")
    for role in ("host", "controller"):
        if hashes.get(("baseline", role)) == hashes.get(("evidence", role)):
            errors.append(f"identical binaries for {role}")
    return dict(passed=not errors, errors=errors, reference=reference, candidate=current, profiles=results)


if __name__ == "__main__":
    result = verify(sys.argv[1:], os.environ["R32_COMMIT"], os.environ["GITHUB_SHA"])
    payload = json.dumps(result, indent=2)
    Path("evidence/backpressure.json").write_text(payload, encoding="utf-8")
    print(payload)
    sys.exit(0 if result["passed"] else 1)
