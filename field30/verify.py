# SPDX-License-Identifier: MIT
"""Offline checks of SGX535 hardware measurements. Run without -O."""
from pathlib import Path
from statistics import median
import json
import math
import sys

root = Path(__file__).resolve().parent
libs = {}
for src in ('blend-speed','rgb-speed','grid-speed','combo-pixels'):
    with (root.parent/'review30'/(src+'.jsonl')).open() as f:
        for build, sha in json.loads(next(f))['config']['libs'].items():
            assert libs.setdefault(build, sha) == sha
v = ['main', 'rgb', 'blend', 'combo']
pair = ['main', 'box']


def order(names):
    mid = len(names)//2
    rotated = names[mid:] + names[:mid]
    return [names, names[::-1], rotated, rotated[::-1]]


tron = []

def stats(label, data, builds):
    base = None
    for b in builds:
        fps = [value for name, value in data if name == b]
        assert len(fps) == (8 if label=='gltron-all' else 4) and min(fps) > 0
        if base is None:
            base = fps
        delta = [100*(a/ref - 1) for a,ref in zip(fps,base)]
        print('%-10s %-6s %7.3f FPS %+.2f%%  %d/%d  [%+.2f, %+.2f]%%' %
              (label,b,median(fps),100*(median(fps)/median(base)-1),
               sum(d > 0 for d in delta),len(fps),min(delta),max(delta)))


def games(rows, keys, name):
    if name == 'field':
        assert [(r['key'],r.get('failure')) for r in rows[:2]] == [
            (k, 'Incomplete run, see game.log') for k in ('q1','q2')]
        rows = rows[2:]  # Wine startup failed before rendering. Armagetron timed out before sampling.
    else:
        assert rows.pop() == {'done':True}
    assert set(r['key'] for r in rows)==set(keys)
    for key in keys:
        block = [r for r in rows if r['key']==key]
        builds = v if key in ('pipe','edgar','blob') else pair
        if any('failure' in r for r in block):
            print(key,'EXCLUDED', [r['failure'] for r in block if 'failure' in r])
            continue
        blocks = order(builds)
        if name=='recheck' and key=='gltron':
            blocks = [p[::-1] for p in blocks]
        assert [(r['block'],r['build']) for r in block] == [
            (i,b) for i,names in enumerate(blocks) for b in names]
        values = []
        for r in block:
            assert r['sha256']==libs[r['build']] and not r['errors']
            assert r['start_mC']<66500 and r['end_mC']<72000
            assert r['kernel']=='6.1.196-poulsback-20261228-12eaa1c-30843'
            if name in ('five','city'):
                assert r['start_mC']<=59000
            if key=='city':
                assert r['backend']=='sarek' and r['swapchain']==[640,480]
            elif key in ('edgar','blob','q1','q2'):
                assert r['backend']=='Sarek Legacy'
                assert r['swapchain']==([960,540] if key=='blob' else [640,480])
            else:
                assert r['backend']=='OpenGL'
            a,b,c = r['samples']
            assert a['t_us'] < b['t_us'] < c['t_us']
            assert a['frame']+100==b['frame']==c['frame']-100
            assert a['frame']+1==r['first'] and c['frame']==r['last']
            assert r['draws_per_frame']>0 and math.isclose(
                c['draws_gpu']-a['draws_gpu'],200*r['draws_per_frame'])
            fps = 200e6/(c['t_us']-a['t_us'])
            assert round(fps,3)==r['fps']
            values.append((r['build'],fps))
        if key=='city':
            assert all(r['first']==101 and r['last']==300 for r in block)
            for i in range(4):
                m,x=[next(r for r in block if r['block']==i and r['build']==n) for n in pair]
                print('CityIntro pair',i+1,'%+.2f%%' % (100*(x['fps']/m['fps']-1)))
        if key=='gltron':
            for r in block:
                a,_,c=r['samples']
                assert c['colour_loads_sampled']-a['colour_loads_sampled']==342
                assert c['draws_gpu']-a['draws_gpu']==428175
        stats(key,values,builds)
        if key=='gltron':
            tron.extend(values)
        print('  start frames', sorted(set(r['first'] for r in block)),
              'draws/frame range',min(r['draws_per_frame'] for r in block),max(r['draws_per_frame'] for r in block))


def timed(rows,name):
    header, last = rows[0],rows[-1]
    assert header['event']=='begin' and last['event']=='restored'
    assert (last['xf'],last['mode'],str(last['debug']))==('true','1600x768','0')
    cfg = header.get('config') or header['cfg']
    assert cfg['debug']==0 and not cfg['metrics']
    assert cfg['libs']=={b:libs[b] for b in (pair if name=='qbox' else v)}
    assert all(r['event'] in ('ready','cool','result') for r in rows[1:-1])
    runs = [r for r in rows if r['event']=='result']
    assert len(runs)==len(cfg['cases'])
    if name=='qbox':
        assert [r['rt'] for r in runs]==(pair+pair[::-1])*2
        values=[]
        for r in runs:
            assert r['game']=='q' and r['loaded'] and r['sgx'] and r['mode']=='1600x768'
            assert len(r['gaps'])==r['intervals']==350 and min(r['gaps'])>0
            assert math.isclose(350e9/sum(r['gaps']),r['fps'])
            values.append((r['rt'],r['fps']))
        stats('QuakeSpasm',values,pair)
        return
    assert cfg['binary']=='canvas' and len(runs)==64
    assert [r['case'] for r in runs]==cfg['cases']
    for scene in ('tiles','cards','icons','mixed'):
        group = [r for r in runs if r['case'][3]==scene]
        assert [r['case'][-1] for r in group]==sum(order(v),[])
        assert len(set((r['first'],r['last']) for r in group))==1
        values=[]
        for r in group:
            assert 'SGX535' in r['renderer'] and r['first']!=r['last']
            assert r['case'][:-1]==['window',1600,768,scene,1,2800,0]
            ms=(r['t1']-r['t0'])/1e6
            assert ms>=2800 and abs(ms/r['frames']-r['ms'])<1e-6
            values.append((r['case'][-1],1000*r['frames']/ms))
        stats(scene,values,v)


if __name__=='__main__':
    if not __debug__:
        raise SystemExit('Assertions required')
    groups = {'field':('gltron',),'five':('edgar','blob'),'wine':('q1','q2'),'city':('q1','q2','city'),'recheck':('gltron','pipe','arma')}
    for name in sys.argv[1:] or ('field','five','canvas','qbox','wine','recheck','city','refusal'):
        rows=[json.loads(line) for line in (root/(name+'.jsonl')).read_text().splitlines()]
        if name=='refusal':
            assert len(rows)==4
            assert {(r['sha256'],r['key']) for r in rows}=={(libs[b],k) for b in pair for k in ('q1','q2')}
            for r in rows:
                n = 194 if r['key']=='q1' else 454
                assert r['errors']=={'skipped_draws':n,'refused_total':n}
                assert r['mode']==[640,480] and r['backend']=='Sarek Legacy'
                assert r['frames'][-1]==[300,n,n]
                assert 'a vertex fetch beyond its buffer' in r['reason']
            print('FTE runs rejected on both builds (194 / 454 skipped draws)')
        elif name in groups:
            games(rows,groups[name],name)
        else:
            assert name in ('canvas','qbox')
            timed(rows,name)

    if len(tron)==16:
        stats('gltron-all',tron,pair)
