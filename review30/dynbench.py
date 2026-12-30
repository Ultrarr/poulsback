# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
import os,sys,tempfile,time,json,hashlib,signal,fcntl,statistics,subprocess as sp
from pathlib import Path
D=Path(__file__).resolve().parent
sys.path.insert(0,str(D))
import mem47d as m
lab=m.lab
cfg=json.load(sys.stdin)
lab.until=cfg['deadline']
lock=open(D/'lab.lock','a')
fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
assert __debug__ and lab.mode()=='1600x768' and lab.out(*lab.xf)=='true' and lab.out('sudo','-n','cat',lab.debug)=='0'
def trial(tmp,game,rt,stop):
    args,env,name,lib=m.command(tmp,[game if game!='doom' else 'oa',1600,768,'default',rt,0],cfg)
    if game=='doom':
        args=args[:args.index('--')+1]+['stdbuf','-oL','-eL','/usr/games/glboom-plus','-iwad','/usr/share/games/doom/freedoom2.wad','-vidmode','gl','-width','1600','-height','768','-fullscreen','-nosound','-nomusic','-nojoy','-timedemo','demo1']
        name='glboom-plus'
    assert hashlib.sha256(lib.read_bytes()).hexdigest()==cfg['libs'][rt]
    log=Path(tmp)/'swaps'
    temps=[]; pid=None; loaded=False; mode=None; snapshots=[];start=time.monotonic()
    with tempfile.TemporaryFile(dir=tmp) as out:
        p=sp.Popen(args,cwd=tmp,env=env,stdin=sp.DEVNULL,stdout=out,stderr=sp.STDOUT,start_new_session=True)
        try:
            while p.poll() is None:
                lab.check(); temps.append(lab.temp())
                if max(temps)>=72000 or time.monotonic()-start>155: break
                if not pid: pid=m.child(p.pid,name)
                if pid and not loaded:
                    try: loaded=str(lib) in Path(f'/proc/{pid}/maps').read_text()
                    except OSError: pass
                if cfg["debug"]: snapshots.append(m.snapshot(pid))
                if log.exists():
                    with open(log,'rb') as f:
                        f.seek(max(0,os.fstat(f.fileno()).st_size-600))
                        idx=max([int(s.split()[1]) for s in f.read().splitlines(keepends=True) if s.startswith(b'S ') and s.endswith(b'\n') and len(s.split())==4]+[0])
                    if idx>=125 and not mode: mode=lab.mode()
                    if idx>=stop+2:break
                try: p.wait(0.27)
                except sp.TimeoutExpired: pass
        finally: m.end_game(p,pid)
        out.seek(0);output=out.read().decode('latin1')
    lab.health()
    rows=[l.split() for l in log.read_text().splitlines() if l.startswith('S ') and len(l.split())==4] if log.exists() else []
    if cfg.get('pilot'):
        print(game,len(rows),loaded,mode,output[-950:],flush=True)
    good=loaded and mode=='1600x768' and len(rows)>=stop and max(temps)<72000
    good=good and not any(x in output for x in ['poulsback: refused','skipped draw','context stopped','Assertion','Failed to load demo'])
    if game=='doom':
        good=good and 'demo1' in output.lower() and 'SGX535' in output
    elif game=='q':
        good=good and 'Playing demo from demo1.dem' in output and 'PB_BEGIN' in output and 'SGX535' in output
    else:
        good=good and 'Demo file: demos/'+m.DEMOS[game] in output and 'PB_BEGIN' in output and 'SGX535' in output
    if not good:
        lab.emit("invalid",game=game,rt=rt,n=len(rows),loaded=loaded,mode=mode,temp=max(temps),sgx="SGX535" in output,dem="demo1" in output.lower())
        if cfg.get('pilot'):return
        raise RuntimeError('invalid trial')
    seq=[(int(r[1]),int(r[2])) for r in rows[199:stop]]
    assert [x[0] for x in seq]==list(range(200,stop+1))
    gaps=[b[1]-a[1] for a,b in zip(seq,seq[1:])]
    mem=[r for r in snapshots if seq[0][1]<=r['t_ns']<=seq[-1][1]]
    assert not cfg['debug'] or mem
    lab.emit("result",game=game,rt=rt,temp=max(temps),mode=mode,loaded=loaded,sgx=True,intervals=len(gaps),fps=1e9/statistics.mean(gaps),p99=sorted(gaps)[-max(1,len(gaps)//100)]/1e6,gaps=gaps,mem=mem)
def quit_signal(sig,f):sys.exit(1)
for sig in (signal.SIGTERM,signal.SIGHUP): signal.signal(sig,quit_signal)
lab.check();lab.health()
lab.emit("begin",cfg=cfg,exe=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
try:
    sp.check_call(lab.xf+['-s','false']);time.sleep(.8)
    if cfg['debug']:lab.setdebug(cfg['debug'])
    for game,rt,stop in cfg['cases']:
        lab.cool()
        while lab.temp()>cfg.get('max_start',63500):
            lab.check();time.sleep(4)
        lab.check();lab.health()
        with tempfile.TemporaryDirectory(dir=D) as tmp: trial(tmp,game,rt,stop)
finally:
    try:
        if cfg['debug']:lab.setdebug(0)
    finally:
        try:lab.setmode("1600x768")
        finally:sp.check_call(lab.xf+['-s','true'])
    lab.emit("restored",mode=lab.mode(),xf=lab.out(*lab.xf),debug=lab.out('sudo','-n','cat',lab.debug),temp=lab.temp())
