# SPDX-License-Identifier: MIT
"""Private Sarek suite, run under both device locks in the field directory."""
import contextlib, json, sys
from types import SimpleNamespace
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
from games import run, cool, emit, root, guard
import bench
guard.idle()
bench.verify()
for k in ('q1','q2'):
    run(k,'box',0)
for i,b in enumerate(('main','box','box','main','box','main','main','box')):
    cool()
    print('START city',i,b,file=sys.stderr,flush=True)
    before = set((root/'runs').glob('*'))
    args=SimpleNamespace(game='city',direct=False,width=640,mesa=root.parent/b)
    try:
        with contextlib.redirect_stdout(sys.stderr):
            bench.trial(args)
    except RuntimeError as e:
        if not str(e).startswith(('Game did not','Driver reported','No complete','Sarek','Missing windowed','Unexpected size')):
            raise
        emit(key='city',build=b,block=i//2,failure=str(e))
        break
    out, = set((root/'runs').glob('*'))-before
    data=json.loads((out/'result.json').read_text())
    del data['cmd'], data['mesa']
    data['errors']=data.pop('errors_through_frame_300')
    data.update(build=b,block=i//2,key='city')
    rows = bench.samples(out/('metrics.'+(out/'pid').read_text()))
    data['samples']=[{k:rows[n][k] for k in ('frame','t_us','draws_gpu','vertices_gpu','colour_loads_sampled')} for n in (100,200,300)]
    emit(**data)
if i<7:
    for i,names in enumerate([['main','box'],['box','main'],['box','main'],['main','box']]):
        if not all(run('mt',n,i) for n in names):
            break
cool()
emit(done=True)
