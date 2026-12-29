# SPDX-License-Identifier: MIT
"""Compare original graphics, verify X Present mode, never combine unlike modes."""
import ast
import hashlib
import json
from pathlib import Path
from statistics import median
import sys

root=Path(__file__).resolve().parent
data=root/'data' if (root/'data').is_dir() else root.parent/'data'
script=root/'observe.py'
defaults=next(ast.literal_eval(n.value) for n in ast.parse(script.read_text()).body
              if isinstance(n,ast.Assign) and isinstance(n.targets[0],ast.Name) and n.targets[0].id=='OBASE')
rects={0:[0,1350,26,1,1],1:[2,1350,26,1,1],2:[2,1350,26,118,53],3:[2,0,0,1,1]}

def check(name):
    ev=[json.loads(x) for x in (data/(name+'.jsonl')).read_text().splitlines()]
    first,last=ev[0],ev[-1]
    assert first['event']=='begin' and last['event']=='restored'
    assert [last[k] for k in ('xf','mode','debug')]==['true','1600x768','0']
    assert first['exe']==hashlib.sha256(script.read_bytes().replace(b'\r\n',b'\n')).hexdigest()
    rows=[r for r in ev if r['event']=='result']
    cfg=first['config']
    assert cfg['swaps'] and cfg['cvars'] and cfg['stop']==900 and not cfg['metrics'] and not cfg['debug']
    assert all(r['event'] in ('result','ready','cool') for r in ev[1:-1])
    assert [r['case'] for r in rows]==cfg['cases']
    for r in rows:
        g,w,h,v,build,k=r['case']
        assert [g,w,h,v]==['oa',1600,768,'default'] and build in ('up43','chain43','drop43','store43','wide43','wc46','up46','drop46','wide46','pool46c','hold47','pack47c','pack47b','pack4m')
        assert r['frames']==700 and r['loaded'] and r['mode']=='1600x768' and r['swap_interval']==[200,900]
        assert r['renderer']=='SGX535' and r['cvars']==defaults and max(r['temp'])<72000
        assert any('demo088-test1' in t for t in r['info'])
        assert r['overlap']==[[i,k,*rects[k]] for i in (155,898)]
        copy,flip,skip,suboptimal,count,holes=r['modes']
        assert copy+flip+skip+suboptimal==count and 690<=count<=705 and holes==0,r['modes']
        assert (flip==count if k==0 else copy+suboptimal==count),r['modes']
        gaps=r['gaps_us'][199:899]
        assert len(gaps)==700 and r['window_ns']>0
        r['hz']=7e11/r['window_ns']
        r['p99']=sorted(gaps)[692]/1000
        print(build,k,'fps',round(r['hz'],3),'p99',round(r['p99'],2),'modes',r['modes'])
    if name.startswith('obspack47'):
        keys=['pool46c','hold47','pack47c','pack4m']
        plan=[[0,1,3,2],[1,2,0,3],[2,3,1,0],[3,0,2,1]]
        assert [r["case"][4:] for r in rows]==[[keys[j],0] for group in plan for j in group]
        blocks=[{r["case"][4]:r for r in rows[i:i+4]} for i in range(0,len(rows),4)]
        for key in keys:
            print(key,'median FPS/p99',*[round(median(b[key][k] for b in blocks),4) for k in ('hz','p99')],
                  'vs PR %',[round(100*(b[key]['hz']/b[keys[0]]['hz']-1),2) for b in blocks])
        for a,b in zip(keys,keys[1:]):
            print(a,b,'paired %',[round(100*(block[b]['hz']/block[a]['hz']-1),2) for block in blocks])
        return
    if len(rows)%2 or len(rows)<4: return
    a,b=rows[0]['case'],rows[1]['case']
    pairs=[]
    for l,r in zip(rows[::2],rows[1::2]):
        if l['case']==b: l,r=r,l
        assert l['case']==a and r['case']==b and a!=b
        pairs.append((l,r))
    for group in zip(*pairs):
        print(group[0]['case'][4:], 'median FPS/p99',*[round(median(x[k] for x in group),3) for k in ('hz','p99')])
    print('pair deltas %', [round(100*(v['hz']/u['hz']-1),2) for u,v in pairs])

if __name__=='__main__':
    assert __debug__ and len(sys.argv)>1
    for label in sys.argv[1:]:
        check(label)
