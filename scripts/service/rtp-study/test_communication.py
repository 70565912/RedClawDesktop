"""Fail closed on mismatched records without imposing a playback speed."""
from collections import defaultdict
from pathlib import Path
import unittest
from unittest.mock import patch

from check_communication import (FULL_SUITE, K, nal_layout, packet_gaps, summarize,
                                 verify_control, verify_progress, verify_video)
from check_paths import inspect_sender
from timeline import Event, constraints


class CommunicationTest(unittest.TestCase):
    def setUp(self):
        self.h, self.c = defaultdict(dict), defaultdict(dict)
        h, c = self.h, self.c
        h[K.ENCODE][1] = Event(1, 109, 30, 3, 1, 0)
        # Three packets: one parameter set and one two-part FU-A.
        for seq, size in enumerate([80, 100, 24], 1):
            h[K.SEND][seq] = Event(seq + 2, 1, size, seq + 1, 3, int(seq == 1))
            c[K.RX][seq] = Event(seq + 10, 1, size, seq-1, 3, 3)
        c[K.ASSEMBLY][1] = Event(14, 109, 0, 0, 0, 0)
        c[K.BEGIN][1] = Event(15, 0, 0, 0, 0, 0)
        c[K.END][1] = Event(16, 1, 1, 0, 0, 0)
        c[K.DRAW][1] = Event(17, 1, 1, 0, 0, 0)
        self.trace = dict(overflow=0, anchor_steady_us=1, armed_offset_us=0,
                          last_offset_us=17, frame_offsets_us=[16])

    def test_normalized_annex_b(self):
        self.assertEqual(nal_layout([self.c[K.RX][1]], 8), (True, False))
        result = verify_video(self.h, self.c, self.trace)
        self.assertEqual(result["with_single_nal_min"], 1)
        self.assertEqual(result["with_fu_a"], 1)
        self.assertEqual(result["missing_valid_rx"], 0)

    def test_incomplete_displayed_unit(self):
        del self.c[K.RX][2]
        with self.assertRaisesRegex(ValueError, "incomplete"):
            verify_video(self.h, self.c, self.trace)

    def add_rejected_packet(self):
        self.h[K.SEND][4] = Event(21, 2, 80, 20, 3, 1)
        self.c[K.MEMBER][4] = Event(23, 5, 22, 0, 0, 0)
        self.c[K.FEEDBACK][5] = Event(24, 1, 0, 0, 0, 0)
        self.h[K.ACK][5] = Event(25, 1, 1, 0, 0, 0)

    def test_rejected_packet_bounds_clocks_but_stays_missing(self):
        self.add_rejected_packet()
        bounds = list(constraints(self.h, self.c, parse_failures=1))
        self.assertIn((22, 20, True), bounds)
        self.assertIn((23, 25, False), bounds)
        gap, = packet_gaps(self.h, self.c, 21)
        self.assertEqual(gap["first_seq"], 4)
        self.assertIsNone(gap["next_visible"])

    def test_rejected_packet_requires_matching_evidence(self):
        self.add_rejected_packet()
        for count in (0, None, 2):
            with self.assertRaisesRegex(ValueError, "unexplained feedback"):
                list(constraints(self.h, self.c, parse_failures=count))
        for records, key in ((self.h[K.SEND], 4), (self.c[K.FEEDBACK], 5), (self.h[K.ACK], 5)):
            saved = records.pop(key)
            with self.assertRaises(ValueError):
                list(constraints(self.h, self.c, parse_failures=1))
            records[key] = saved
        for records, key, edit in ((self.c[K.MEMBER], 4, dict(b=26)),
                                   (self.h[K.ACK], 5, dict(a=2)),
                                   (self.h[K.ACK], 5, dict(t=19)),
                                   (self.h[K.SEND], 4, dict(a=1))):
            saved = records[key]
            records[key] = saved._replace(**edit)
            with self.assertRaises(ValueError):
                list(constraints(self.h, self.c, parse_failures=1))
            records[key] = saved

    def test_gap_and_visible_keyframe(self):
        self.h[K.SEND][4] = Event(200, 2, 100, 199, 3, 1)
        self.h[K.SEND][5] = Event(210, 2, 90, 209, 3, 0)
        gap, = packet_gaps(self.h, self.c, 205)
        self.assertIsNone(gap["next_visible"])
        self.assertFalse(gap["next_is_key"])
        self.h[K.ENCODE][3] = Event(300, 109, 30, 3, 1, 0)
        self.c[K.DRAW][3] = Event(517, 1, 2, 0, 0, 0)
        gap, = packet_gaps(self.h, self.c, 205)
        self.assertEqual(gap["count"], 2)
        self.assertEqual(gap["submit_us_relative_to_release"], [-5, 5])
        self.assertEqual(gap["draw_gap_us"], 500)
        self.assertTrue(gap["next_is_key"])

    def test_wrong_packet_revision(self):
        self.c[K.RX][1] = self.c[K.RX][1]._replace(e=4)
        with self.assertRaisesRegex(ValueError, "identity"):
            verify_video(self.h, self.c, self.trace)

    def test_invalid_normalized_size(self):
        self.c[K.ASSEMBLY][1] = self.c[K.ASSEMBLY][1]._replace(a=110)
        with self.assertRaisesRegex(ValueError, "NAL"):
            verify_video(self.h, self.c, self.trace)

    def test_ack_cannot_substitute_for_display(self):
        self.c[K.DRAW].clear()
        with self.assertRaisesRegex(ValueError, "missing video"):
            verify_video(self.h, self.c, self.trace)

    def test_failed_decode(self):
        self.c[K.END][1] = self.c[K.END][1]._replace(a=0)
        with self.assertRaisesRegex(ValueError, "decode"):
            verify_video(self.h, self.c, self.trace)

    def test_no_control_exchange(self):
        with self.assertRaisesRegex(ValueError, "control exchange"):
            verify_control(self.h, self.c, lambda t: (t, t), [{"steady_us": 100}])

    def test_exclusive_slot(self):
        state = dict(fps_before=30, fps_after=30, active_frames=1,
                     natural_backpressure=1, encoded_waiting=0)
        host = dict(runtime_events=[dict(fields=state)])
        with patch("check_paths.unpack", return_value=self.h), patch.object(Path, "read_bytes", return_value=b""):
            self.assertEqual(inspect_sender(Path(), host, True)["overlap"], 0)
            self.h[K.ENCODE][2] = Event(4, 104, 30, 3, 0, 0)
            with self.assertRaisesRegex(ValueError, "encoded ahead"):
                inspect_sender(Path(), host, True)

    def test_waiting_frame_and_changed_supply_rejected(self):
        state = dict(fps_before=30, fps_after=30, active_frames=1,
                     natural_backpressure=1, encoded_waiting=0)
        with patch("check_paths.unpack", return_value=self.h), patch.object(Path, "read_bytes", return_value=b""):
            for field, value in (("encoded_waiting", 1), ("active_frames", 2), ("fps_after", 15)):
                host = dict(runtime_events=[dict(fields={**state, field: value})])
                with self.subTest(field=field), self.assertRaisesRegex(ValueError, "sender state"):
                    inspect_sender(Path(), host, True)


class RecoveryTest(unittest.TestCase):
    def setUp(self):
        self.h, self.c = defaultdict(dict), defaultdict(dict)
        self.h[K.SEND][7] = Event(90, 2, 100, 89, 3, 1)
        self.release = 100
        self.result = dict(gaps=packet_gaps(self.h, self.c, self.release))

    def draw(self, fid, encoded, displayed):
        self.h[K.ENCODE][fid] = Event(encoded, 100, 30, 3, int(fid == 3), 0)
        self.c[K.DRAW][fid] = Event(displayed, 1, fid, 0, 0, 0)

    def verify(self, end=100_000_000):
        verify_progress(self.h, self.c, lambda t: (t, t), self.release, end, self.result)

    def test_slow_recovery_with_new_content_passes(self):
        self.draw(3, 200, 31_000_000)
        self.draw(4, 32_000_000, 57_000_000)
        self.verify()
        self.assertEqual(self.result["gaps"][0]["progress"], dict(first=3, subsequent=4))
        self.assertEqual(self.result["after_release"], dict(first=3, subsequent=4))

    def test_one_recovery_frame_then_frozen(self):
        self.draw(3, 200, 220)
        with self.assertRaisesRegex(ValueError, "missing fresh playback"):
            self.verify()
        self.assertIsNone(self.result["gaps"][0]["progress"])

    def test_unrecovered_tail_gap_fails_even_after_successful_release(self):
        self.draw(3, 200, 220)
        self.draw(4, 300, 320)
        self.h[K.SEND][10] = Event(400, 5, 100, 399, 3, 1)
        self.result["gaps"] = packet_gaps(self.h, self.c, self.release)
        with self.assertRaisesRegex(ValueError, "packet gap"):
            self.verify()
        self.assertTrue(self.result["gaps"][0]["progress"])
        self.assertIsNone(self.result["gaps"][1]["progress"])

    def test_delayed_pre_release_pictures_do_not_count(self):
        self.result["gaps"] = []
        self.draw(1, 10, 220)
        self.draw(2, 20, 320)
        with self.assertRaisesRegex(ValueError, "after release"):
            self.verify()

    def test_static_refresh_cannot_mask_missing_progress(self):
        self.draw(3, 200, 220)
        self.draw(4, 300, 320)
        with self.assertRaisesRegex(ValueError, "after release"):
            self.verify(end=300)
        self.assertIsNone(self.result["gaps"][0]["progress"])

    def test_incomplete_suite_does_not_pass(self):
        cases = {name: dict(passed=True) for name in FULL_SUITE}
        report = dict(paths=dict(passed=True, profiles=dict(evidence=dict(cases))), evidence=cases)
        summarize(report)
        self.assertTrue(report["passed"])
        del cases["scenes"]
        summarize(report)
        self.assertFalse(report["passed"])
        self.assertEqual(report["missing_profiles"], ["scenes"])


if __name__ == "__main__":
    unittest.main()
