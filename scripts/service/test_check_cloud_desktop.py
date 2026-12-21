"""Offline boundary checks for the independent desktop acceptance job."""

from datetime import datetime, timezone
import unittest
from collections import defaultdict
from peer_observation.rtp_recovery import check_keys
from peer_observation.timeline import Event, Kind
from peer_observation.weak_link import pair_keys, replay_decisions

from check_cloud_desktop import (
    CURVES, REFERENCES, SEC, compare_curves, continuity, motion, natural_motion, segment_metrics, trial_opening, verify_recovery,
)


def timestamp(seconds):
    return datetime.fromtimestamp(seconds, timezone.utc).isoformat()


def confirmation(seconds=30, delivered=120):
    return {"utc": timestamp(seconds), "fields": {
        "trial_confirmed": 1, "trial_landed": 0, "trial_observed_ms": 5000,
        "trial_delivered_frames": delivered, "trial_sent_frames": 120,
        "fps_before": 25, "fps_after": 25, "source_revision": 1, "rate_revision": 4}}


class WeakLink(unittest.TestCase):
    def test_seven_consecutive_and_random_replay(self):
        h, c = defaultdict(dict), defaultdict(dict)
        state = 135145
        for i in range(1, 7002):
            t = (i-1)*10000
            group = next((j for j in range(1, 4) if 0 <= t-(37+8*j)*SEC < 70000), 0)
            state = (48271*state) % 2147483647
            drop = (t < 40*SEC and state <= 21474836) or bool(group)
            c[Kind.RTP_DECISION][i] = Event(t+1, i, 123, t < 40*SEC, drop, group)
            h[Kind.SEND][i] = Event(t+1, i, 123, 0, 0, 0)
        _, seen, groups = replay_decisions(h, c)
        self.assertEqual(seen, 4000)
        self.assertEqual([len(g) for g in groups[1:]], [7, 7, 7])
        self.assertTrue(groups[0])
        decisions = c[Kind.RTP_DECISION]
        decisions[4505] = decisions[4505]._replace(a=4504)
        with self.assertRaises(ValueError):
            replay_decisions(h, c)
        decisions[4505] = decisions[4505]._replace(a=4505)
        decisions[10] = decisions[10]._replace(d=not decisions[10].d)
        with self.assertRaises(ValueError):
            replay_decisions(h, c)

    def test_missing_window_release_fails(self):
        events = [dict(event=k+s, display=1) for k in ["F23", "F13", "F14", "F23", "F24"]
                  for s in ("_down", "_up")]
        requests = [dict(key=k) for k in ("F13", "F14")]
        self.assertEqual(len(pair_keys(requests, events)), 10)
        del events[3]
        with self.assertRaises(ValueError):
            pair_keys(requests, events)


class WindowDelivery(unittest.TestCase):
    def setUp(self):
        keys = ["F24", "F23"] * 3
        self.faults = [dict(key=k, submitted=True, same_session=True, fault_us=i*4000000,
                            request_us=i*4000000 + 550000) for i, k in enumerate(keys)]
        self.rows = [dict(key_after_draw_us=300000) for _ in keys]
        self.events = [dict(event=k+suffix, display=1)
                       for k in ["F23", *keys, "F24"] for suffix in ("_down", "_up")]

    def test_controller_ack_cannot_replace_host_key_up(self):
        self.assertEqual(len(check_keys(self.faults, self.rows, self.events)), 16)
        del self.events[5]
        with self.assertRaises(ValueError):
            check_keys(self.faults, self.rows, self.events)

    def test_reject_key_before_draw_or_after_next_fault(self):
        self.rows[1]["key_after_draw_us"] = -1
        with self.assertRaises(ValueError):
            check_keys(self.faults, self.rows, self.events)
        self.rows[1]["key_after_draw_us"] = 1
        self.faults[1]["request_us"] = self.faults[2]["fault_us"]
        with self.assertRaises(ValueError):
            check_keys(self.faults, self.rows, self.events)


class MotionGate(unittest.TestCase):
    def setUp(self):
        self.first = [5 * SEC + i * SEC // 12 for i in range(60)]
        self.second = [25 * SEC + i * SEC // 24 for i in range(120)]

    def test_last_complete_window_and_exact_deadline(self):
        result = {}
        motion(self.first + self.second, 0, 0, 0, [confirmation()], result)
        self.assertEqual(result["best_five_frames"], 60)
        self.assertEqual(result["confirmed"]["fps"], 24)

    def test_rejects_outside_window_and_uncertain_clock(self):
        for samples, offset in ((self.first[1:] + [10 * SEC], 0), (self.first, 100000)):
            with self.assertRaises(ValueError):
                motion(samples + self.second, 0, -offset, offset, [confirmation()], {})

    def test_natural_recovery_needs_no_trial_and_cannot_use_late_or_missing_frames(self):
        result = {}
        natural_motion(self.first + self.second, 0, 0, 0, result)
        self.assertEqual(result["confirmed"]["after_seconds"], 30)
        self.assertEqual(result["confirmed"]["evidence"], "controller_gui")
        for late in (self.second[1:], [t + 100000 for t in self.second], []):
            with self.assertRaises(ValueError):
                natural_motion(self.first + late, 0, 0, 0, {})

    def test_late_or_uncorroborated_confirmation(self):
        for event, frames in ((confirmation(30.001), self.second),
                              (confirmation(delivered=119), self.second),
                              (confirmation(), [])):
            with self.assertRaises(ValueError):
                motion(self.first + frames, 0, 0, 0, [event], {})


class TrialEvidence(unittest.TestCase):
    def test_provisional_reduction_preserves_budget_and_requires_matching_delivery(self):
        opening = trial_opening(None, dict(fps_before=1, fps_after=9, trial_active=1,
                                           source_revision=3, media_budget_kbps=782))
        step = dict(fps_before=9, fps_after=6, trial_active=1, trial_confirmed=0, source_revision=3,
                    media_budget_kbps=990, rtt_state=3, rtt_new=1, rtt_queue_ms=123,
                    revision_consistent=1, sent_known=1, sent_delta=9, decoded_delta=9, presented_delta=9)
        reduced = trial_opening(opening, step)
        self.assertEqual((reduced["fps_after"], reduced["media_budget_kbps"]), (6, 782))
        for initial, change in ((None, {}), (opening, dict(source_revision=4)), (opening, dict(fps_after=5)),
                                (opening, dict(presented_delta=8)), (opening, dict(rtt_queue_ms=200)),
                                (reduced, dict(fps_before=6, fps_after=4))):
            with self.assertRaises(ValueError):
                trial_opening(initial, dict(step, **change))


class CurveGate(unittest.TestCase):
    def setUp(self):
        def segment(rate, first, last):
            return dict(bps=rate, first_fps=first, last_fps=last, queue_rises=0, repeated_rollback=False)
        self.profiles = {}
        for (name, rate), steady in zip(REFERENCES.items(), (14, 8, 12)):
            self.profiles[name] = dict(passed=True, curve=[segment(rate, 4, steady)])
        for name in (*CURVES, "varying"):
            self.profiles[name] = dict(passed=True, curve=[
                segment(rate, fps, fps) for rate, fps in zip(REFERENCES.values(), (3, 6, 9))])

    def test_entry_cost_then_steady_rates_and_independent_replays(self):
        self.profiles["curve"]["curve"][-1]["last_fps"] = 1
        score = {}
        compare_curves(self.profiles, score)
        self.assertTrue(score["passed"])
        self.assertEqual(score["reference_fps"], [4, 8, 12])
        self.assertEqual(score["median_relative_delivery"], [0.75] * 3)
        self.profiles["curve3"]["curve"][-1]["last_fps"] = 8.99
        with self.assertRaisesRegex(ValueError, "clean curve"):
            compare_curves(self.profiles, {})

    def test_invalid_reference_cannot_lower_bar(self):
        ref = self.profiles["ref840"]["curve"][0]
        ref["last_fps"] = 1
        with self.assertRaisesRegex(ValueError, "low-FPS"):
            compare_curves(self.profiles, {})
        ref["bps"] = 1000000
        with self.assertRaisesRegex(ValueError, "wrong reference"):
            compare_curves(self.profiles, {})

    def test_separate_good_segments_do_not_make_one_successful_replay(self):
        for i, name in enumerate(CURVES):
            self.profiles[name]["curve"][i]["last_fps"] = 1
        with self.assertRaisesRegex(ValueError, "complete clean curve"):
            compare_curves(self.profiles, {})

    def test_loss_case_and_pressure_are_checked_separately(self):
        segment = self.profiles["varying"]["curve"][-1]
        for field, value in (("last_fps", 1), ("queue_rises", 3), ("repeated_rollback", True)):
            old = segment[field]
            segment[field] = value
            with self.assertRaises(ValueError):
                compare_curves(self.profiles, {})
            segment[field] = old

    def test_alignment_repeated_feedback_and_missing_capacity(self):
        decisions = [dict(utc=timestamp(i), fields=dict(
            matched_feedback=i + 1, feedback_fresh=1, media_queue_ms=i * 5,
            queue_allowance_us=1000, delivery_valid=0, acked_bitrate_kbps=600)) for i in range(22)]
        frames = list(range(0, 22 * SEC, SEC))
        def measure():
            return segment_metrics(frames, 0, 22 * SEC, -10000, 10000, decisions)
        result = measure()
        self.assertIsNone(result["median_delivery_kbps"])
        self.assertEqual(result["low_seconds"], 21)
        self.assertEqual(result["queue_rises"], 21)
        self.assertLess(result["first_fps"], 1)
        for decision in decisions:
            decision["fields"]["matched_feedback"] = 1
        self.assertEqual(measure()["queue_rises"], 0)
        decisions.clear()
        with self.assertRaisesRegex(ValueError, "sparse"):
            measure()


class RecoveryGate(unittest.TestCase):
    def test_reassembly_and_old_ack_do_not_prove_recovery(self):
        rows = [{"utc": timestamp(i), "decoder_recovery_displayable_acks": int(i > 0),
                 "gui_presented": 620 + i} for i in range(3)]
        report = {"utc": timestamp(1), "fields": {
            "peer_presented_frame_id": 915, "peer_presented_keyframe_id": 913}}
        verify_recovery(rows, [report], 913)
        with self.assertRaises(ValueError):
            verify_recovery(rows, [report], 916)
        rows[0]["decoder_recovery_displayable_acks"] = 1
        with self.assertRaises(ValueError):
            verify_recovery(rows, [report], 913)

    def test_rejects_worker_or_generation_changes(self):
        rows = [dict(utc=timestamp(i), worker_id=2, generation=2, ice_state="connected",
                     connected=True, channel_open=True, remote_revision_present=True,
                     synthetic=0, gui_decode_failures=0, gui_present_failures=0) for i in range(3)]
        self.assertEqual(continuity(rows, 2 * SEC, "host"), 2)
        for key in ("worker_id", "generation"):
            with self.assertRaises(ValueError):
                continuity([rows[0], {**rows[1], key: 3}, rows[2]], 2 * SEC, "host")


if __name__ == "__main__":
    unittest.main()
