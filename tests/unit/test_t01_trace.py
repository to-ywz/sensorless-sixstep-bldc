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

    def test_pwm_matrix(self):
        import analyze_pwm as pwm
        self.assertEqual(pwm.delta(0xffffffff,2),3)
        for period,image in [(3001,"PWM16K-runr1-dma"),(3001,"PWM16K-dma01"),(3001,"PWM16K-trace01"),(3001,"PWM16K-rt02b-dma01")]:
            data=[]
            def add(cmd,b="",window=""):
                data.append(json.dumps(dict(cmd=cmd,window=window,sent=len(data),
                            raw=base64.b64encode(b.encode()).decode())))
            status=line(" MOE,sector",1,1,0,255)+line(" EIF,RAW",0,0,0,2)+line(" count,faults",0,0,1,0)
            add("VERSION","test V03-"+image)
            for _ in range(2):
                add("STATUS",status)
                add("STATS")
            for i in range(1,4):
                for mode in ("TEXT","QUERY","BASIC","OFF"):
                    label=f"{mode}-{i}"
                    for _ in range(10 if mode=="QUERY" else 2): add("STATUS",status,label)
                    for j in (0,1):
                        add("RTWINDOW",line(" expired,armed",period*j, j,0,0)+line(" late,min,period",0,0,0,period),label)
                        add("RTSTATS",line(" poll,maxPWM",j,0,0,10)+line(" maxADC,0,0,0",5,0,0,0),label)
                    add("STOPWHY",line(" detail,0,0",0,0,0,0),label)
                    add("SAMPLEWHY",line(" cycle,tick,stage",0,0,0,0),label)
                    add("MODE JUSTFLOAT","",label)
                    add("MODE TEXT","OK TEXT\r\n",label)
                    add("ARMTRACE","NO TRACE",label)
            if "rt02b" in image:
                add("STOP","OK\r\n","STOP-CHECK")
                add("STOPWHY",line(" detail,0,0",1,0,0,0),"STOP-CHECK")
                stopped=line(" MOE,sector",4,0,0,255)+line(" EIF,RAW",0,0,0,2)+line(" count,faults",0,0,17,0)
                for _ in range(2):
                    add("STATUS",stopped,"STOP-CHECK")
                    add("RTSTATS",line(" poll,maxPWM",17,17,0,10),"STOP-CHECK")
            with tempfile.TemporaryDirectory() as tmp:
                path=Path(tmp)/"synthetic.jsonl"
                path.write_text("\n".join(data))
                rows=list(pwm.windows(path))
                self.assertEqual(len(rows),12)
                self.assertTrue(all(r["estimated_gap"]==0 for r in rows))
                with self.assertRaises(ValueError):
                    trace.carrier_period(path,3001 if period==4801 else 4801)
                if "rt02b" in image:
                    data.pop()
                    add("RTSTATS",line(" poll,maxPWM",18,17,0,10),"STOP-CHECK")
                    path.write_text("\n".join(data))
                    with self.assertRaisesRegex(ValueError,"STOP state"):
                        list(pwm.windows(path))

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
