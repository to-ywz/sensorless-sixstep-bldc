import sys,collections,json,base64
from pathlib import Path
sys.path.insert(0,'tools/automation')
import analyze_t01 as t
rows=[]
for name in ['b','c']:
 p=Path(sys.argv[1])/(name+'.jsonl')
 r=t.analyze([p]); rows+=r
 print(name,len(r))
 status=[]
 for line in p.read_text().splitlines():
  j=json.loads(line)
  s=base64.b64decode(j['raw']).decode('ascii','replace')
  if j['cmd']=='STATS':print(s.strip())
  if j['cmd']=='STATUS':
   assert '00000001,00000001,00000000,000000FF' in s and 'RAW 00000000,00000000,' in s
   status.append((j['utc'],int(s.strip().split(',')[-1],16)))
 print(status[0],status[-1],status[-1][1]-status[0][1])
print(collections.Counter((i['reason'],i['flags'],i['protect_pending_in'],i['protect_pending_out'],i['protect_age'],i['adc_age']) for i in rows))
for k in ['entry','before','after','entry_to_arm','arm_ticks','protect_duration','protect_gap','state_age','adc_gap','phase']:
 a=[i[k] for i in rows];print(k,min(a),max(a))
print('phase bins',collections.Counter(i['phase']//1000 for i in rows))
print('cnt deltas',collections.Counter((i['entry']-i['protect_end'],i['after']-i['entry']) for i in rows))

