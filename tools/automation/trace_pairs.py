"""Classify trace02 paired captures. Exclude boundary events from cause analysis."""
from collections import defaultdict, Counter
from pathlib import Path
from contrast_t01 import fields
from analyze_t01 import decode, PWM, TASK
import csv, json, base64, sys


def pairs(path, version="V03-T01-trace02"):
    groups=defaultdict(lambda:defaultdict(list))
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        j=json.loads(line)
        data=base64.b64decode(j["raw"],validate=True)
        if j["cmd"]=="STATUS" and data.strip()==b"BUSY": continue
        if j["cmd"]=="STATUS":
            if fields(data,b"MOE,sector")!=[1,1,0,255] or any(fields(data,b"EIF,RAW")[:3]) or fields(data,b"count,faults")[0]:
                raise ValueError("Not idle")
        groups[j["window"]][j["cmd"]].append((j["sent"],data))
    meta=groups.pop("")
    if version.encode() not in meta["VERSION"][0][1]:
        raise ValueError("Wrong version")
    print("STATS",[fields(x,b"error,rejected") for _,x in meta["STATS"]])
    seen=set()
    for label,g in groups.items():
        mode,n=label.split("-")
        (a,x),(b,y)=g["STATUS"]
        before,after=[fields(s,b"count,faults") for s in [x,y]]
        start,stop=g["RTSTATS"]
        pc0,pc1=[fields(s,b"poll,maxPWM")[0] for _,s in (start,stop)]
        lo=g["MODE JUSTFLOAT" if mode=="OFF" else "MODE TEXT"][0][0]
        hi=g["MODE TEXT"][-1][0]
        if g["MODE TEXT"][-1][1].strip()!=b"OK TEXT" or (mode=="OFF" and g["MODE JUSTFLOAT"][0][1]):
            raise ValueError("Mode mismatch")
        row=dict(mode=mode,pair=int(n),seconds=b-a,mode_seconds=hi-lo,
                 samples=after[2]-before[2],faults=after[3]-before[3],usable=False)
        page=g["ARMTRACE"][0][1].decode()
        if page.strip()!="NO TRACE":
            tr=decode(page,g["ARMWINDOW"][0][1].decode())
            # TR1 records completed IRQ count at fault; interpolate between RTSTATS.
            frac=((tr["pwm_count"]-pc0)%2**32)/((pc1-pc0)%2**32)
            event=start[0]+frac*(stop[0]-start[0])
            margin=round(min(hi-event,event-lo)*1000,2)
            row.update(tr,phase=tr["cycle"]*PWM%TASK,margin_ms=margin,
                       usable=margin>20 and tr["serial"] not in seen)
            seen.add(tr["serial"])
        yield row


def report(path):
    version="V03-RT01R-trace01" if "--rt01r" in sys.argv else "V03-T01-trace02"
    rows=list(pairs(path,version))
    with path.with_suffix(".csv").open("w",newline="") as f:
        w=csv.DictWriter(f,fieldnames=sorted(set().union(*(r.keys() for r in rows))))
        w.writeheader()
        w.writerows(rows)
    for m in ("TEXT","OFF"):
        g=[r for r in rows if r["mode"]==m]
        t=sum(r["seconds"] for r in g)
        n=sum(r["faults"] for r in g)
        u=[r for r in g if r["usable"]]
        print(m,len(g),round(t,3),n,round(n/t,3),round(sum(r["samples"] for r in g)/t,2),"usable",len(u))
        print("reason,flags,age,pending in/out",Counter(tuple(r.get(k) for k in
           ("reason","flags","protect_age","protect_pending_in","protect_pending_out")) for r in u))
        for key in ("entry","before","after","entry_to_arm","arm_ticks","protect_duration",
                    "protect_gap","state_age","adc_age","adc_gap","phase"):
            v=[r[key] for r in u if key in r]
            if v: print(key,min(v),max(v))
        print("guard sensitivity",[(s,sum(r.get("margin_ms",-1)>s for r in g)) for s in (0,20,50)])
    rates={(r["pair"],r["mode"]):r["faults"]/r["seconds"] for r in rows}
    svg=['<svg xmlns="http://www.w3.org/2000/svg" width="780" height="390" style="font:14px sans-serif;fill:#23364a">',
         '<rect width="100%" height="100%" fill="#f8fafc"/>',
         f'<text x="36" y="32" font-size="19">{version} · 每秒时序异常次数（含切换与读取）</text>',
         '<text x="40" y="60" style="fill:#145799">● TEXT</text><text x="150" y="60" style="fill:#b64b12">● OFF</text>']
    top=10*(int(max(rates.values())/10)+1)
    for j in range(0,top+1,10):
        y=330-245*j/top
        svg.append(f'<path d="M58 {y}H745" stroke="#d7e0ea"/><text x="24" y="{y+4}">{j}</text>')
    ids=sorted({i for i,m in rates})
    for i in ids:
        x=45+683*(i-.5)/len(ids)
        y,z=[330-245*rates[i,k]/top for k in ("TEXT","OFF")]
        svg.append(f'<path d="M{x} {y}V{z}" stroke="#91a3b5" stroke-width="2"/><circle cx="{x}" cy="{y}" r="5" fill="#145799"/><circle cx="{x}" cy="{z}" r="5" fill="#b64b12"/><text text-anchor="middle" x="{x}" y="356">{i}</text>')
    path.with_suffix(".svg").write_text("".join(svg)+"</svg>",encoding="utf-8")
    print("TEXT>OFF",sum(rate>rates[i,"OFF"] for (i,m),rate in rates.items() if m=="TEXT"))


if __name__=="__main__":
    report(Path(sys.argv[1]))

