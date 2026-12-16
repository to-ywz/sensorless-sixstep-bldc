"""Offline tests only. No serial device is opened."""
import base64
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"/"automation"))
import analyze_t01 as trace


def line(label, *words):
    return "TR"+label+" "+",".join(f"{x&0xffffffff:08X}" for x in words)+"\r\n"


def pages(n):
    meta = n, 10*n, 4, 1
    first = line("0", *meta)+line("1", 10, 2, 0xfffffc, 100)+line("2", -900, -60, 43, 1)
    second = line("3", *meta)+line("P", 0x80000120, 0xc0000010, 0xf83008fc, 100)
    return first, second+line("S", 0,0,0,0)+line("A", 0,0,0,0)


class DecodeTest(unittest.TestCase):
    def test_phases(self):
        self.assertEqual(trace.arc([47999, 1, 2]), (47999, 3))
        self.assertEqual(trace.arc([5]), (5, 0))
        self.assertEqual(10*trace.PWM-trace.TASK, 10)

    def test_wrap(self):
        row = trace.decode(*pages(1))
        self.assertEqual((row["entry"], row["arm_ticks"]), (-900, 6))
        self.assertEqual((row["protect_start"], row["protect_end"]), (2300, -2000))
        self.assertEqual((row["protect_pending_out"], row["protect_gap"]), (1,6))
        self.assertNotIn("adc_gap", row)

    def test_torn(self):
        with self.assertRaises(ValueError):
            trace.decode(pages(1)[0], pages(2)[1])

    def test_capture(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/"raw.jsonl"
            with path.open("w") as f:
                for n in [1,1,4]:
                    for cmd, raw in zip(("ARMTRACE","ARMWINDOW"),pages(n)):
                        f.write(json.dumps(dict(utc="test", cmd=cmd,
                                raw=base64.b64encode(raw.encode()).decode()))+"\n")
            rows = trace.analyze([path])
            self.assertEqual(len(rows), 2)
            self.assertEqual(rows[1]["skipped"], 2)


if __name__ == "__main__":
    unittest.main()
