# SPDX-License-Identifier: GPL-2.0-or-later
import pathlib
import runpy
import unittest

check_history = runpy.run_path(str(
    pathlib.Path(__file__).resolve().parents[1] /
    "whp-build/python-readline-check.py"
))["check_history"]


class OldLibedit:
    backend = "editline"
    _READLINE_LIBRARY_VERSION = "EditLine wrapper"

    def __init__(self):
        self.history = ["existing"]

    def get_current_history_length(self):
        return len(self.history)

    def add_history(self, value):
        self.history.append(value)

    def get_history_item(self, index):
        return self.history[index - 1]


class ReadlineProbeTests(unittest.TestCase):
    def test_older_libedit_without_clear_history(self):
        check_history(OldLibedit(), "editline")

    def test_backend_mismatch_reports_both_names(self):
        with self.assertRaisesRegex(RuntimeError, "readline.*editline"):
            check_history(OldLibedit(), "readline")

    def test_reverse_mismatch_is_rejected(self):
        module = OldLibedit()
        module.backend = "readline"
        module._READLINE_LIBRARY_VERSION = "8.2"
        with self.assertRaisesRegex(RuntimeError, "editline.*readline"):
            check_history(module, "editline")

    def test_bad_history_reports_library_and_length(self):
        module = OldLibedit()
        module.add_history = lambda value: None
        with self.assertRaisesRegex(RuntimeError, "EditLine wrapper.*1 -> 1"):
            check_history(module, "editline")


if __name__ == "__main__":
    unittest.main()
