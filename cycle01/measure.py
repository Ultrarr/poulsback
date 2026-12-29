# SPDX-License-Identifier: MIT
"""Process-private QA replay. Retain aggregate differences, never game images."""
import hashlib, json, os, signal, subprocess as sp, tempfile, time, sys, fcntl
from pathlib import Path
import run as lab

D = Path(__file__).resolve().parent
Q = Path(sys.argv[1]).resolve(strict=True)
assert Q.parent == Path("/var/tmp") and Q.name.startswith("pb-qa.")
binpath = Q / "usr/bin/glretrace"
tr = Q / "fullframes.trace"
assert tr.is_file() and binpath.is_file()

def readpnm(f):
    while True:
        sig=f.readline()
        if not sig: break
        assert sig.strip()==b"P6",sig[:12]
        line=f.readline()
        while line.startswith(b"#"):
            line=f.readline()
        w,h=map(int,line.split())
        assert 1 <= w <= 4096 and 1 <= h <= 2048
        assert f.readline().strip()==b"255"
        img=f.read(w*h*3)
        assert len(img)==w*h*3
        yield w,h,img

def readback(dest, rt, cfg):
    lab.check()
    lab.health()
    lab.cool()
    while lab.temp()>58000:
        lab.check()
        time.sleep(5)
    root=D/rt
    lib=next((root/"poulsback").glob("libgallium*.so"))
    assert hashlib.sha256(lib.read_bytes()).hexdigest()==cfg["libs"][rt]
    with tempfile.TemporaryDirectory(dir=Q) as tmp, tempfile.TemporaryFile(dir=Q) as err:
        env=dict(os.environ,HOME=tmp,XDG_CACHE_HOME=tmp,MESA_SHADER_CACHE_DIR=tmp,
            LD_LIBRARY_PATH=f"{root}:{root}/poulsback:{Q}/usr/lib/i386-linux-gnu",
            LIBGL_DRIVERS_PATH=str(root/"dri"),__GLX_VENDOR_LIBRARY_NAME="poulsback",
            POULSBACK_METRICS=tmp+"/counts",vblank_mode="0")
        cmd=["bwrap","--ro-bind","/","/","--dev-bind","/dev","/dev","--proc","/proc",
            "--bind",tmp,tmp,"--unshare-net","--die-with-parent","--",str(binpath),
            "--headless","-s","-","--snapshot-interval="+str(cfg["interval"]),str(tr)]
        p=sp.Popen(cmd,env=env,cwd=tmp,stdout=dest,stderr=err,stdin=sp.DEVNULL,start_new_session=True)
        temps=[]
        start=time.monotonic()
        try:
            while p.poll() is None:
                lab.check()
                temps.append(lab.temp())
                assert temps[-1]<72000 and time.monotonic()-start<280
                assert os.fstat(dest.fileno()).st_size < 2350000000
                time.sleep(.3)
        finally:
            if p.poll() is None:
                os.killpg(p.pid,signal.SIGTERM)
                try: p.wait(4)
                except sp.TimeoutExpired:
                    os.killpg(p.pid,signal.SIGKILL)
                    p.wait(5)
        lab.health()
        err.seek(0)
        info=err.read(2000000).decode("latin1")
        bad=[s[:130] for s in info.splitlines() if any(k in s.lower() for k in ("error","refused","skipped draw","failed"))]
        if p.returncode or bad:
            print("check",p.returncode,bad[:3],file=sys.stderr)
        assert p.returncode==0
        paths=list(Path(tmp).glob("counts.*"))
        assert len(paths)==1
        stats=[json.loads(s) for s in paths[0].read_text().splitlines()]
        assert stats
        end=stats[-1]
        failures={k:end.get(k,0) for k in ("skipped_maps","skipped_draws","skipped_clears",
                "skipped_blits","context_stops","programs_refused")}
        assert not any(failures.values())
        counts={k:end.get(k,0) for k in ("frame","draws_gpu","vertices_gpu","colour_loads_sampled","mask_objects")}
        assert counts["draws_gpu"]>0
        lab.emit("run",build=rt,peak=max(temps),rc=p.returncode,errors=len(bad),skips=failures,counts=counts,size=os.fstat(dest.fileno()).st_size)
        dest.seek(0)

def compare(a,b):
    from itertools import zip_longest
    from collections import Counter
    import ctypes as ct
    fn = ct.CDLL(str(D/"delta.so")).pixel_delta
    fn.argtypes=[ct.c_char_p,ct.c_char_p,ct.c_int,ct.c_int,ct.POINTER(ct.c_uint64)]
    fn.restype=None
    changes=[]
    dims=Counter()
    mismatches=[]
    ha=hashlib.sha256()
    hb=hashlib.sha256()
    for index,(left,right) in enumerate(zip_longest(readpnm(a),readpnm(b)),1):
        assert left and right and left[:2]==right[:2]
        w,h,x=left
        y=right[2]
        dims[str(w)+"x"+str(h)]+=1
        ha.update(x)
        hb.update(y)
        if x!=y:
            mismatches.append(index)
            out=(ct.c_uint64*9)()
            fn(x,y,w,h,out)
            changes.append([index,*out])
    print("Observed",dict(dims),file=sys.stderr)
    assert dims["1600x768"]>0
    lab.emit("compare",delta=changes,sizes=dict(dims),mismatched=mismatches,ref=ha.hexdigest(),test=hb.hexdigest())

if __name__=="__main__":
    cfg=json.load(sys.stdin)
    assert __debug__ and cfg["interval"]>=1
    lock=open(D/"lab.lock","a")
    fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
    lab.until=cfg["deadline"]
    old=lab.out(*lab.xf)
    assert old=="true" and lab.mode()=="1600x768" and lab.out("sudo","-n","cat",lab.debug)=="0"
    for sig in (signal.SIGHUP,signal.SIGTERM):
        signal.signal(sig,lambda s,f: sys.exit(1))
    lab.emit("begin",config=cfg)
    try:
        sp.check_call(lab.xf+["-s","false"])
        time.sleep(.7)
        with tempfile.TemporaryFile(dir=Q) as a,tempfile.TemporaryFile(dir=Q) as b:
            readback(a,cfg["pair"][0],cfg)
            readback(b,cfg["pair"][1],cfg)
            compare(a,b)
    finally:
        try: lab.setmode("1600x768")
        finally: sp.check_call(lab.xf+["-s",old])
        lab.emit("restored",mode=lab.mode(),xf=lab.out(*lab.xf),debug=lab.out("sudo","-n","cat",lab.debug),temp=lab.temp())
