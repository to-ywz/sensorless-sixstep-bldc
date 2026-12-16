"""Compare IDLE STATUS counters. Pass T01 report directory and lock01 raw JSONL."""
import sys, re, json, base64, csv
from pathlib import Path
from datetime import datetime

pattern = r'count,faults 00000000,[0-9A-F]{8},([0-9A-F]{8}),([0-9A-F]{8})'
labels = ['TEXT-1','BASIC-1','STARTUP-1','TEXT-2','OFF-1','BASIC-2','OFF-2']


def summaries(root, raw):
    pairs = {}
    for file, keys in [('idle-214154.log',labels[:4]), ('stream-214241.log',labels[4:])]:
        text = (root/file).read_text(encoding='utf-8-sig')
        points = re.findall(r'(\d\d:\d\d:\d\d\.\d+) STATUS MOTOR [^\n]*\n[^\n]*\nSTATUS running,current,'+pattern,text)
        if len(points)!=2*len(keys):
            raise ValueError(file)
        for index,(stamp,c,f) in enumerate(points):
            t = datetime.strptime(stamp,'%H:%M:%S.%f')
            pairs.setdefault(('candidate01',keys[index//2]),[]).append(
                ((t-datetime(1900,1,1)).total_seconds(),int(c,16),int(f,16)))
    for line in raw.read_text(encoding='utf-8-sig').splitlines():
        j=json.loads(line)
        if j['cmd']!='STATUS':
            continue
        text=base64.b64decode(j['raw']).decode('ascii')
        if 'MOE,sector 00000001,00000001,00000000,000000FF' not in text or 'EIF,RAW 00000000,00000000,' not in text:
            raise ValueError('Not disarmed')
        c,f=re.search(pattern,text).groups()
        pairs.setdefault(('lock01',j['window'] or 'session'),[]).append((j['sent'],int(c,16),int(f,16)))
    for key, points in pairs.items():
        (a,b,c),(x,y,z)=points
        yield (*key,x-a,(y-b)%2**32,(z-c)%2**32)


if __name__=='__main__':
    rows=list(summaries(*map(Path,sys.argv[1:])))
    out=csv.writer(sys.stdout,lineterminator='\n')
    out.writerow(['image','window','seconds','samples','faults','samples_s','faults_s','faults_per_10k_samples'])
    for version in ['candidate01','lock01']:
        for mode in ['TEXT','BASIC','STARTUP','OFF','ALL']:
            group=[r[2:] for r in rows if r[0]==version and r[1] in labels and (mode=='ALL' or r[1].startswith(mode))]
            rows.append((version,mode+'-short',*map(sum,zip(*group))))
    for v,w,t,n,f in rows:
        out.writerow([v,w,round(t,4),n,f,round(n/t,2),round(f/t,3),round(f*10000/n,3)])
    modes=['TEXT','BASIC','STARTUP','OFF']
    base={w:(t,n,f) for v,w,t,n,f in rows if v=='candidate01'}
    new={w:(t,n,f) for v,w,t,n,f in rows if v=='lock01'}
    for k in [1,2]:
        weighted=sum(base[w+'-short'][0]*new[w+'-short'][k]/new[w+'-short'][0] for w in modes)/base['ALL-short'][0]
        print(['','samples/s','faults/s'][k], 'lock01 at baseline duration weights', round(weighted,4),file=sys.stderr)

