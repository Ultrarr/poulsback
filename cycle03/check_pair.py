# SPDX-License-Identifier: MIT
"""Offline verification of post-swap colours and GLX depth decisions."""
import json
from pathlib import Path
import sys

def flags(row):
    assert len(row)==11 and all(x in (0,1) for x in row)
    swap,window,covers,drop,keep,split,chain,discard,unneeded,zfree,skip=row
    if split:
        assert not skip
    if chain and skip:
        assert swap and window and covers and drop and not keep and not split
        assert unneeded and not zfree

def check(name):
    root=Path(__file__).resolve().parent
    data=root/'data' if (root/'data').is_dir() else root.parent/'data'
    events=[json.loads(s) for s in (data/(name+'.jsonl')).read_text().splitlines()]
    begin,end=events[0],events[-1]
    assert begin['event']=='begin' and end['event']=='restored'
    assert [end[k] for k in ('xf','mode','debug')]==['true','1600x768','0']
    cfg=begin['config']
    assert cfg['binary']=='texpair' and cfg['metrics'] and cfg['debug']==0
    assert all(e['event'] in ('result','cool','ready') for e in events[1:-1])
    rows=[e for e in events if e['event']=='result']
    assert [r['case'] for r in rows]==cfg['cases']
    total=0
    for r in rows:
        target,w,h,mode,k,ms,loop,variant=r['case']
        assert [target,w,h,loop]==['window',1600,768,0] and 0<=k<=2
        assert 'SGX535' in r['renderer'] and r['z']==24 and r['bits'][:3]==[8,8,8]
        assert r['frames']>0 and max(r['temp'])<72000 and variant in cfg['libs']
        assert r['counts']['texture_moves']>=16 and r['counts']['draws_gpu']>0
        seq=r['visible']
        assert len(seq)==8
        assert [z[0] for z in seq[:4]]==list(range(r['warm']-4,r['warm']))
        assert [z[0] for z in seq[4:]]==list(range(r['warm']+r['frames'],r['warm']+r['frames']+4))
        assert [sum(z[2] for z in half) for half in (seq[:4],seq[4:])]==r['err']
        assert all(0<=max(z[3],z[4])<=z[2]<=w*h for z in seq)
        skipped=0
        for key,num in r['plans'].items():
            assert num>0
            flags(list(map(int,key)))
        if variant=='drop43d':
            assert r['plans']
            for index,plans,errors,red,previous in seq:
                for f in plans:
                    flags(f)
                finals=[f for f in plans if f[0] and not f[5]]
                assert len(finals)==1,(index,plans)
                final=finals[0]
                assert final[1] and final[3]==(mode in ('drop','both'))
                assert final[4]==(mode in ('keep','both'))
                assert bool(final[6])==(k>=36)
                assert sum(p[5] for p in plans)=={0:0,36:1,72:2,96:3}[k]
                if mode in ('keep','both','normal'):
                    assert not final[10]
                if mode=='drop' and final[2]:
                    assert final[8] and final[10]
                skipped+=final[10]
            if mode=='drop':
                assert skipped>0, 'no checked swap exercised the skip'
        print(variant,mode,k,'rows, checked skips',skipped,'errors',r['err'])
        if variant in ('up43','up46') and k>=36:
            # Positive control for the known depth error. This is a failed rendering.
            assert all((red,errors,previous)==(614400,614400,0)
                       for _,_,errors,red,previous in seq)
            print("Observed GL_EQUAL failure in the unmodified control")
        else:
            assert r['err']==[0,0]
            assert all(errors==0 for _,_,errors,_,_ in seq)
        total+=w*h*len(seq)
    print(name,len(rows),'runs, verified RGB positions',total)

if __name__=='__main__':
    assert __debug__ and len(sys.argv)>1
    for name in sys.argv[1:]:
        check(name)
