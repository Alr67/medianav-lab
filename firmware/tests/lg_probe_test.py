# SPDX-License-Identifier: MIT
"""Check LG probe verdicts without QEMU. Run with PYTHONPATH=tests:rom:firmware/tests."""

import unittest

from lg_probe import classify

# Lines copied from the simulated 9.1.3 UART output.
FOUND = b"[Upd Manager] [INFO] upgrade file exists. \r\n"
SAME = b"[Upd Manager] CUR and NEW versions are same\r\n"
MOUNTED = b"[Upd Manager] MD directory exists.... g_bUpgrade 0\r\n"
ABSENT = b"[Upd Manager] No upgrade.lgu file in the MD (DEV_NOTIFY_MSG) -- g_bMapUpdate = 1\r\n"


class Verdicts(unittest.TestCase):
    def test_same_version_is_refused(self):
        self.assertEqual(classify(MOUNTED + FOUND + SAME + ABSENT), "same_version_refused")

    def test_completed_scan_without_an_update(self):
        self.assertEqual(classify(MOUNTED + ABSENT), "not_detected")
        for log in (ABSENT, ABSENT + MOUNTED, MOUNTED + SAME + ABSENT, MOUNTED + ABSENT + b"Exception '"):
            self.assertEqual(classify(log), "unknown", log)
        self.assertEqual(classify(MOUNTED + ABSENT, {"dialog"}, {"dialog"}), "unknown")

    def test_absent_line_or_missing_detection_is_unknown(self):
        for log in (b"", ABSENT, SAME + ABSENT):
            self.assertEqual(classify(log, {"dialog"}, {"dialog"}), "unknown", log)

    def test_detection_alone_never_means_confirmation(self):
        for log in (FOUND, FOUND + ABSENT):
            self.assertEqual(classify(log, {"some screen"}), "detected_only", log)

    def test_confirmation_needs_a_reference_screen(self):
        self.assertEqual(classify(FOUND, {"dialog"}, {"dialog"}), "confirmation_visible")

    def test_faults_and_conflicts_are_unknown(self):
        self.assertEqual(classify(FOUND + b"Exception 'Data Abort'"), "unknown")
        self.assertEqual(classify(FOUND + b"ShowErr is running"), "unknown")
        self.assertEqual(classify(FOUND + SAME, {"dialog"}, {"dialog"}), "unknown")
        self.assertEqual(classify(FOUND + SAME + FOUND), "unknown")


if __name__ == "__main__":
    unittest.main()
