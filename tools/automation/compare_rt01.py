"""Offline comparison of lock01 and RT01 IDLE JSONL, including wire data."""
import base64, csv, json, math, re, struct, sys
from collections import Counter, defaultdict
from pathlib import Path
from compare_t01_idle import labels, pattern

def inspect(path, version):
    groups=defaultdict(list)
    data=[json.loads(line) for line in path.read_text(encoding="utf-8-sig").splitlines()]
    busy=Counter()
    for j in data:
        b=base64.b64decode(j['raw'],validate=True)
        if b==b'BUSY\r\n':
            busy[j['cmd']]+=1
            continue
        groups[j['window']].append((j['cmd'],j['sent'],b))
    print(version,'BUSY',busy)
    assert any(cmd=='VERSION' and version.encode() in b for cmd,_,b in groups[''])
    print([b.strip() for cmd,_,b in groups[''] if cmd=='STATS'])
    assert set(groups)==set(labels+['','TEXT-long','BASIC-long'])
    for key,g in groups.items():
        points=[]
        frames=miss=reason=tick=0
        wire=0
        for cmd,t,b in g:
            if cmd=='STATUS':
                assert b'MOE,sector 00000001,00000001,00000000,000000FF' in b and b'EIF,RAW 00000000,00000000,' in b
                points.append((t,*[int(x,16) for x in re.search(pattern,b.decode()).groups()]))
            if cmd=='SAMPLEWHY':
                m=re.search(rb'tick,stage (\w+),\w+,(\w+),',b)
                reason,tick=int(m[1],16),int(m[2],16)
        if any(c=='MODE JUSTFLOAT' for c,_,_ in g):
            (x,a),(y,b)=[(t,b) for c,t,b in g if c.startswith('MODE ')]
            assert b.endswith(b'OK TEXT\r\n')
            payload=a+b[:-9]
            wire=round(y-x,4)
            seq=[]
            for f in struct.iter_unpack('<16fI',payload):
                assert f[-1]==0x7f800000 and all(map(math.isfinite,f[:16]))
                assert f[0]==1 and f[1]==255 and f[14]==(2 if key.startswith('STARTUP') else 0)
                if f[14]==2: assert not any(f[2:14])
                else: assert f[6]==0
                assert f[15].is_integer()
                seq.append(int(f[15]))
            frames=len(seq)
            assert bool(frames)==(not key.startswith('OFF'))
            for i,j in zip(seq,seq[1:]):
                step=(j-i)%2**24
                assert 0<step<1000
                miss+=step-1
        (a,n,e),(b,m,f)=points
        yield [version,key or 'session',b-a,m-n,f-e,reason,tick,wire,frames,miss]

if __name__=='__main__':
    out=Path(sys.argv[2])
    rows=[]
    versions=('V03-RT01-dma01','V03-RT01R-dma01') if '--rt01r' in sys.argv else ('V03-T01-lock01','V03-RT01-dma01')
    for v,p in zip(versions,(Path(sys.argv[1]),out)):
        r=list(inspect(p,v))
        for name in ['TEXT','BASIC','STARTUP','OFF','ALL']:
            g=[i[2:5] for i in r if i[1] in labels and (name=='ALL' or i[1].startswith(name))]
            r.append([v,name+'-short',*map(sum,zip(*g)),0,0,0,0,0])
        for i in r:
            i.extend([round(i[3]/i[2],2),round(i[4]/i[2],3),round(i[8]/i[7],2) if i[7] else ''])
            i[2]=round(i[2],4)
            print(*i)
        rows.extend(r)
    with out.with_suffix('.csv').open('w',newline='') as f:
        w=csv.writer(f)
        w.writerow('image window seconds samples faults last_reason last_tick wire_s frames internal_missing samples_s faults_s frames_s'.split())
        w.writerows(rows)

