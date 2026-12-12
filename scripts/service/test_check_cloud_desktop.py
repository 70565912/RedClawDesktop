"""Offline boundary checks for the independent desktop acceptance job."""

from datetime import datetime, timezone
import unittest

from check_cloud_desktop import SEC, continuity, motion, verify_recovery


def timestamp(seconds):
    return datetime.fromtimestamp(seconds, timezone.utc).isoformat()


def confirmation(seconds=30, delivered=120):
    return {"utc": timestamp(seconds), "fields": {
        "trial_confirmed": 1, "trial_landed": 0, "trial_observed_ms": 5000,
        "trial_delivered_frames": delivered, "trial_sent_frames": 120,
        "fps_before": 25, "fps_after": 25, "source_revision": 1, "rate_revision": 4}}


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

    def test_late_or_uncorroborated_confirmation(self):
        for event, frames in ((confirmation(30.001), self.second),
                              (confirmation(delivered=119), self.second),
                              (confirmation(), [])):
            with self.assertRaises(ValueError):
                motion(self.first + frames, 0, 0, 0, [event], {})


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
