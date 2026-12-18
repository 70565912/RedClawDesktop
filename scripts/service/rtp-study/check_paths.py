"""Reject missing or fallback media in either arm independently of D16."""
import json
import os
from pathlib import Path
import sys


def verify(profiles, shared=False):
    failures = []
    for profile in profiles:
        for arm, mode in (("baseline", int(shared)), ("evidence", 1)):
            for role in ("host", "controller"):
                path = Path(arm, f"windows-independent-{role}", profile, f"{role}.json")
                if not path.is_file():
                    failures.append(f"{arm}/{profile}/{role} missing")
                    continue
                row = json.loads(path.read_text(encoding="utf-8-sig"))
                if shared and role == "host" and row.get("priority_modes") != [int(arm == "evidence")]:
                    failures.append(f"{arm}/{profile} missing or wrong Host priority mode")
                paths = row.get("media_paths")
                if paths != [mode] or row.get("requested_rtp") is not bool(mode):
                    failures.append(f"{arm}/{profile}/{role} expected {mode}, got {paths}")
    return failures


if __name__ == "__main__":
    errors = verify(sys.argv[1:], os.environ.get("SRTP_PRIORITY_STUDY") == "1")
    for error in errors:
        print(error)
    sys.exit(int(bool(errors)))
