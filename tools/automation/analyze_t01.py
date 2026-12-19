"""Decode T01 ASCII logs or raw capture JSONL. One uninterrupted run per file."""
import argparse
import base64
import csv
import json
from pathlib import Path
import re
import sys

PWM, TASK, MASK = 4801, 48000, 0xffffff
FIELDS = r"([0-9a-fA-F]{8}(?:,[0-9a-fA-F]{8}){3})"


def signed(x, bits=16):
    return (x ^ (1 << (bits-1))) - (1 << (bits-1))


def page(text, keys):
    rows = text.splitlines()
    if len(rows) != len(keys):
        raise ValueError("incomplete trace page")
    values = []
    for key, row in zip(keys, rows):
        m = re.fullmatch("TR" + key + " " + FIELDS, row)
        if not m:
            raise ValueError(f"invalid TR{key} row")
        values.append(tuple(int(v, 16) for v in m[1].split(",")))
    return values


def decode(first, second):
    meta, times, ticks = page(first, "012")
    check, *windows = page(second, "3PSA")
    if meta != check:
        raise ValueError("torn snapshot")
    serial, cycle, reason, flags = meta
    entry, before, after, pwm = times
    a, b, c = [signed(x, 32) for x in ticks[:3]]
    if not serial or (reason, flags) not in {(3, 8), (4, 1), (4, 2), (4, 3), (4, 4)}:
        raise ValueError("invalid rejection")
    row = dict(serial=serial, cycle=cycle, reason=reason, flags=flags, entry=a,
               before=b, after=c, adc_if=ticks[3], entry_to_arm=(entry-before)&MASK,
               arm_ticks=(before-after)&MASK, pwm_count=pwm)
    for label, (start, end, phases, count) in zip(("protect", "state", "adc"), windows):
        if not (start & end & 0x80000000):
            continue
        age = (pwm-count) & 0xffffffff
        data = dict(age=age, start=signed(phases & 65535), end=signed(phases >> 16),
                    duration=(start-end)&MASK, pending_in=(start>>30)&1,
                    pending_out=(end>>30)&1)
        if age < 100:
            data["gap"] = (end-entry)&MASK
        row.update({label+"_"+k: v for k,v in data.items()})
    return row


def records(path):
    pending = None
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        if path.suffix.lower() != ".jsonl":
            m = re.search(r"SAMPLEWHY reason,cycle,tick,stage " + FIELDS, line)
            if m:
                reason, cycle, tick, _ = (int(x,16) for x in m[1].split(","))
                yield dict(reason=reason, cycle=cycle, after=signed(tick,32))
            continue
        data = json.loads(line)
        if data["cmd"] not in ("ARMTRACE", "ARMWINDOW"):
            continue
        raw = base64.b64decode(data["raw"], validate=True).decode("ascii")
        if data["cmd"] == "ARMTRACE":
            if pending:
                raise ValueError("missing ARMWINDOW")
            if raw.strip() != "NO TRACE":
                pending = raw, data["utc"]
        else:
            if not pending:
                raise ValueError("missing ARMTRACE")
            yield dict(utc=pending[1], **decode(pending[0], raw))
            pending = None
    if pending:
        raise ValueError("truncated recording")


def carrier_period(path, override=None):
    """Prefer the image identity. Old logs default to the historical carrier."""
    found=set()
    if path.suffix.lower()==".jsonl":
        for line in path.read_text(encoding="utf-8-sig").splitlines():
            j=json.loads(line)
            if j["cmd"]=="VERSION":
                version=base64.b64decode(j["raw"],validate=True)
                found.add(3001 if b"V03-PWM16K-" in version else PWM)
    if override: found.add(override)
    if len(found)>1: raise ValueError("carrier mismatch")
    return next(iter(found),PWM)


def analyze(paths, override=None):
    rows = []
    for path in paths:
        period=carrier_period(path,override)
        previous = None
        for row in records(path):
            if previous and row["cycle"] == previous["cycle"]:
                if row.get("serial") != previous.get("serial"):
                    raise ValueError("cycle repeated with another snapshot")
                continue
            if previous and "serial" in row:
                delta = (row["serial"]-previous["serial"]) & 0xffffffff
                if not 0 < delta < 0x80000000:
                    raise ValueError("trace reset or reordered")
                row["skipped"] = delta-1
            previous = row
            row["source"] = path.name
            row["period"]=period
            row["phase"] = (row["cycle"]*period) % TASK
            rows.append(row)
    return rows


def arc(phases):
    points = sorted(phases)
    gaps = [(b-a, b%TASK) for a,b in zip(points, points[1:]+[points[0]+TASK])]
    gap, start = max(gaps)
    return start, TASK-gap


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--period",type=int,choices=(3001,4801))
    args = parser.parse_args()
    rows = analyze(args.logs,args.period)
    if len({r["period"] for r in rows})>1: parser.error("separate PWM periods")
    if not rows:
        parser.error("no snapshots")
    out = csv.DictWriter(sys.stdout, lineterminator="\n", fieldnames=sorted(set().union(*(r.keys() for r in rows))))
    out.writeheader()
    out.writerows(rows)
    phases = [r["phase"] for r in rows if r["reason"] == 4]
    if phases:
        period=rows[0]["period"]
        cycles=round(TASK/period)
        start, width = arc(phases)
        print(f"reason4={len(phases)} nominal_phase_start={start} width={width} ticks "
              f"({width/48:.3f} us) drift_per_{cycles}_pwm={cycles*period-TASK}", file=sys.stderr)
