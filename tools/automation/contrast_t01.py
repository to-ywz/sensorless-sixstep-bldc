"""Offline T01 -Contrast comparison. Input raw JSONL, outputs adjacent CSV and SVG."""
import base64, csv, json, re, sys
from pathlib import Path
from collections import defaultdict
from analyze_t01 import arc, PWM, TASK, signed

MODES = ['TEXT','QUERY','SLOW','OFF','BASIC']


def fields(data, label):
    match = re.search(re.escape(label)+rb' ((?:[0-9A-F]{8},){3}[0-9A-F]{8})', data)
    if not match:
        raise ValueError((label,data[:120]))
    return [int(x,16) for x in match[1].split(b',')]


def analyze(path):
    windows=defaultdict(lambda:defaultdict(list))
    for line in path.read_text(encoding='utf-8-sig').splitlines():
        j=json.loads(line)
        data=base64.b64decode(j['raw'],validate=True)
        if j['cmd']=='STATUS' and (fields(data,b'MOE,sector')!=[1,1,0,255] or
            any(fields(data,b'EIF,RAW')[:3]) or fields(data,b'count,faults')[0]):
            raise ValueError('Unexpected board state')
        windows[j['window']][j['cmd']].append((j['sent'],data))
    meta=windows.pop('')
    if b'V03-T01-lock01' not in meta['VERSION'][0][1]:
        raise ValueError('Wrong image')
    print('UART', [fields(b,b'error,rejected') for _,b in meta['STATS']])
    result=[]
    for label,group in windows.items():
        mode,n=label.split('-')
        status=group['STATUS']
        if len(status)!=(10 if mode=='QUERY' else 2) or len(group['RTSTATS'])!=2:
            raise ValueError('Incomplete '+label)
        (start,a),(stop,b)=status[0],status[-1]
        count,faults=[(v-u)%2**32 for u,v in zip(fields(a,b'count,faults')[2:],fields(b,b'count,faults')[2:])]
        rt0,rt1=[fields(x,b'poll,maxPWM') for _,x in group['RTSTATS']]
        adc=fields(group['RTSTATS'][-1][1],b'maxADC,0,0,0')[0]
        old,last=[fields(x,b'cycle,tick,stage') for _,x in group['SAMPLEWHY']]
        reason,cycle,tick,_=last
        frames=sum(x.count(b'\x00\x00\x80\x7f') for key in ['MODE TEXT','MODE JUSTFLOAT'] for _,x in group[key])
        if (frames>0)!=(mode=='BASIC'):
            raise ValueError('Unexpected telemetry '+label)
        # Interpolate a nominal event time. Assumes a common reset origin
        # for cycle and IRQ counts, one T0 per visit and no restart.
        t0,t1=[t for t,_ in group['RTSTATS']]
        span=(rt1[0]-rt0[0])%2**32
        if not span or t1<=t0:
            raise ValueError('Missing PWM timebase')
        estimate=t0+((cycle-rt0[0])%2**32)*(t1-t0)/span
        lo,hi=start,stop
        if mode in ('OFF','BASIC'):
            lo,hi=group['MODE JUSTFLOAT'][0][0],group['MODE TEXT'][0][0]
        dt=stop-start
        result.append(dict(mode=mode,run=int(n),seconds=round(dt,4),count=count,faults=faults,
            fps=round(faults/dt,3),samples_s=round(count/dt,2),frames=frames,queries=len(status)-2,
            reason=reason,cycle=cycle,tick=signed(tick,32),fresh=cycle!=old[1],
            phase=cycle*PWM%TASK,bracket_phase=rt0[0]*PWM%TASK,
            est_from_start_ms=round(1000*(estimate-lo),1),
            est_to_end_ms=round(1000*(hi-estimate),1),
            max_poll=rt1[2],max_pwm=rt1[3],max_adc=adc))
    return result


def report(path,rows):
    with path.with_suffix('.csv').open('w',newline='',encoding='utf-8') as f:
        writer=csv.DictWriter(f,fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)
    svg=['<svg xmlns="http://www.w3.org/2000/svg" width="800" height="374" style="font:15px sans-serif;fill:#162f49">',
         '<rect width="100%" height="100%" fill="#f6f9fc"/>',
         '<text x="28" y="34" font-size="20">lock01 · IDLE　每秒时序异常次数</text>',
         '<text x="28" y="62">横条为合并速率，圆点从上至下为各轮实测</text>']
    scale=530/max(1,max(r['fps'] for r in rows))
    for i,m in enumerate(MODES):
        g=[r for r in rows if r['mode']==m]
        if not g:
            continue
        t=sum(r['seconds'] for r in g)
        f=sum(r['faults'] for r in g)
        avg=f/t
        print(m,[r['fps'] for r in g], f, round(t,3), round(avg,3),round(sum(r['count'] for r in g)/t,2))
        y=105+i*55
        svg.append(f'<text x="28" y="{y+5}">{m}</text><rect x="128" y="{y-17}" height="34" width="{scale*avg}" fill="#aadad8"/><text x="700" y="{y+5}">{avg:.2f}</text>')
        for r in g:
            svg.append(f'<circle cx="{128+scale*r["fps"]}" cy="{y+9*(r["run"]-2)}" r="4" fill="#144e70"/>')
    path.with_suffix('.svg').write_text(''.join(svg)+'</svg>',encoding='utf-8')
    print('phase start,width',arc([r['phase'] for r in rows if r['fresh']]))
    for k in ('reason','tick','max_poll','max_pwm','max_adc','frames','fresh'):
        print(k,sorted({r[k] for r in rows}))


if __name__=='__main__':
    p=Path(sys.argv[1])
    report(p,analyze(p))

