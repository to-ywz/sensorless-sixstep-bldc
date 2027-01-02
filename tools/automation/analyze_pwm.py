"""Offline PWM10K/16K IDLE windows. CSV to stdout, no device access."""
import base64, csv, json, struct, sys
from collections import defaultdict
from pathlib import Path
from contrast_t01 import fields
from analyze_t01 import carrier_period, decode


def delta(a,b):
    return (b-a) & 0xffffffff


def windows(path):
    groups=defaultdict(lambda:defaultdict(list))
    period=carrier_period(path)
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        j=json.loads(line)
        b=base64.b64decode(j["raw"],validate=True)
        if b.strip()==b"BUSY" and j["cmd"] in ("STATUS","SAMPLEWHY","RTWINDOW"):
            continue
        if j["cmd"]=="STATUS" and j["window"]!="STOP-CHECK":
            if fields(b,b"MOE,sector")!=[1,1,0,255] or any(fields(b,b"EIF,RAW")[:3]) or fields(b,b"count,faults")[0]:
                raise ValueError("not IDLE")
        groups[j["window"]][j["cmd"]].append((j["sent"],b))
    stop=groups.pop("STOP-CHECK",None)
    if stop is not None:
        status=[b for _,b in stop["STATUS"]]
        irq=[fields(b,b"poll,maxPWM")[:2] for _,b in stop["RTSTATS"]]
        if (len(status)!=2 or len(irq)!=2 or irq[0]!=irq[1] or
            stop["STOP"][0][1].strip()!=b"OK" or
            fields(stop["STOPWHY"][0][1],b"detail,0,0")[0]!=1 or
            any(fields(b,b"MOE,sector")!=[4,0,0,255] or
                any(fields(b,b"EIF,RAW")[:3]) or
                any(fields(b,b"count,faults")[:2]) for b in status) or
            fields(status[0],b"count,faults")!=fields(status[1],b"count,faults")):
            raise ValueError("STOP state or evidence changed after shutdown")
    meta=groups.pop("")
    version=meta["VERSION"][0][1].decode().split()[1]
    if version not in ("V03-PWM16K-runr1-dma","V03-PWM10K-dma01","V03-PWM16K-dma01","V03-PWM16K-trace01",
                       "V03-PWM10K-rt02b-dma01","V03-PWM16K-rt02b-dma01",
                       "V03-PWM10K-rt02br1-dma01","V03-PWM16K-rt02br1-dma01",
                       "V03-PWM16K-rt02br1-trace01",
                       "V03-PWM10K-rt02br2-dma01","V03-PWM16K-rt02br2-dma01","V03-PWM16K-rt02br2-trace01",
                       "V03-PWM10K-rt02br2-dma02","V03-PWM16K-rt02br2-dma02","V03-PWM16K-rt02br2-trace02"):
        raise ValueError(version)
    if len(meta["STATUS"])!=2 or len(meta["STATS"])!=2:
        raise ValueError("incomplete session")
    if set(groups)!={f"{mode}-{i}" for mode in ("TEXT","BASIC","OFF","QUERY") for i in range(1,4)}:
        raise ValueError("incomplete matrix")
    for name,g in groups.items():
        mode=name.split("-")[0]
        if len(g["STATUS"])!=(10 if mode=="QUERY" else 2) or any(fields(g["STOPWHY"][0][1],b"detail,0,0")):
            raise ValueError(name)
        (t0,x),(t1,y)=g["RTWINDOW"]
        def win(b):
            return fields(b,b"expired,armed")+fields(b,b"late,min,period")
        a,b=win(x),win(y)
        if a[-1]!=period or b[-1]!=period: raise ValueError("period mismatch")
        ticks,seen,expired,arms,received,late=map(delta,a[:6],b[:6])
        (s0,h),(s1,k)=g["RTSTATS"]
        p,q=[fields(i,b"poll,maxPWM") for i in (h,k)]
        first,last=[fields(i[1],b"count,faults") for i in (g["STATUS"][0],g["STATUS"][-1])]
        seq=[]
        if mode in ("BASIC","OFF"):
            data=g["MODE JUSTFLOAT"][0][1]+g["MODE TEXT"][0][1]
            if not data.endswith(b"OK TEXT\r\n"): raise ValueError("mode")
            for f in struct.iter_unpack("<16fI",data[:-9]):
                if f[-1]!=0x7f800000 or f[0]!=1 or f[1]!=255 or f[6]!=0 or f[14]!=0 or not f[15].is_integer():
                    raise ValueError("frame")
                seq.append(int(f[15]))
            if mode=="OFF" and seq: raise ValueError("stream")
        gaps=[(j-i)%2**24 for i,j in zip(seq,seq[1:])]
        if any(not 0<step<2**23 for step in gaps): raise ValueError("sequence")
        tr={}
        if version.endswith(("trace01","trace02")):
            page=g["ARMTRACE"][0][1].decode()
            if page.strip()!="NO TRACE": tr=decode(page,g["ARMWINDOW"][0][1].decode())
        yield dict(image=version,window=name,period=period,ticks=ticks,seconds=t1-t0,
                   estimated_periods=ticks/period,serviced=seen,estimated_gap=ticks/period-seen,
                   serviced_hz=seen/(t1-t0),expired=expired,armed=arms,received=received,
                   received_hz=received/(t1-t0),late=late,min_margin_boot=b[6],
                   pwm_irq=delta(p[0],q[0]),adc_irq=delta(p[1],q[1]),irq_seconds=s1-s0,
                   max_pwm=q[3],max_adc=fields(k,b"maxADC,0,0,0")[0],
                   faults=delta(first[3],last[3]),last_reason=fields(g["SAMPLEWHY"][-1][1],b"cycle,tick,stage")[0],
                   frames=len(seq),internal_missing=sum(step-1 for step in gaps),
                   trace_serial=tr.get("serial"),protect=tr.get("protect_duration"),state=tr.get("state_duration"),
                   entry_delay=tr["entry"]+period//2 if tr else None,arm_ticks=tr.get("arm_ticks"),
                   margin=-tr["after"] if tr else None)


if __name__=="__main__":
    import argparse
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log",type=Path)
    rows=list(windows(parser.parse_args().log))
    writer=csv.DictWriter(sys.stdout,fieldnames=list(rows[0]))
    writer.writeheader()
    writer.writerows(rows)
