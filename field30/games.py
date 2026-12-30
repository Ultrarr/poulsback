# SPDX-License-Identifier: MIT
"""Paired comparison inside a private copy of the games-plus scripts. Hold both lab locks."""
import json, os, sys, time
from pathlib import Path
root = Path(__file__).resolve().parent
sys.path[:0] = [str(root), str(root.parent)]
import suite
import guard

def emit(**k):
    print(json.dumps(k, separators=(',', ':')), flush=True)

def cool():
    import subprocess
    def stat():
        ticks = list(map(int,Path('/proc/stat').read_text().splitlines()[0].split()[1:9]))
        return sum(ticks),ticks[3]
    def busy():
        return subprocess.run(['pgrep','-x','sftp-server'],stdout=subprocess.DEVNULL).returncode==0
    start = time.monotonic()
    while time.monotonic()-start < 1800:
        t = int(Path('/sys/class/thermal/thermal_zone0/temp').read_text())
        if not 0 < t < 72000:
            raise RuntimeError('thermal stop')
        if t>59000 or busy():
            time.sleep(6)
            continue
        total, idle = stat()
        time.sleep(4)
        b, j = stat()
        if j-idle > .78*(b-total) and not busy() and suite.health()[0] <= 59000:
            return
    raise RuntimeError('not idle and cool')

def run(key, name, i):
    cool()
    suite.verify(key)
    lib = root.parent/name
    before = set((root/'runs').glob('*'))
    print('START', key, name, i, flush=True, file=sys.stderr)
    import contextlib
    try:
        with contextlib.redirect_stdout(sys.stderr):
            suite.trial(key,lib)
    except RuntimeError as ex:
        if not str(ex).startswith(('Incomplete run','Rejected due','Wrong ','Unexpected ','Missing ','Sarek ','Hardware renderer','No GPU','Discontinuous')):
            raise
        emit(key=key, build=name, block=i, failure=str(ex))
        return False
    out, = set((root/'runs').glob('*')) - before
    r = json.loads((out/'result.json').read_text())
    for k in ['cmd','mesa']:
        del r[k]
    r['build'] = name
    r['block'] = i
    fields = 'frame t_us draws_gpu vertices_gpu colour_loads_sampled upload_bytes fs_body_compiles frame_gap_p99_us'.split()
    r['samples'] = [{k:row[k] for k in fields if k in row} for row in json.loads((out/'sample.json').read_text())]
    emit(**r)
    return True

if __name__=='__main__':
    guard.idle()
    for key in sys.argv[1:]:
        variants = ['main','rgb','blend','combo'] if key in ('pipe','edgar','blob','stars','water','guys') else ['main','box']
        for i in range(4):
            order = variants if i<2 else variants[len(variants)//2:]+variants[:len(variants)//2]
            if i%2:
                order=order[::-1]
            if not all(run(key, name, i) for name in order):
                break
    cool()
    emit(done=True)
