# SPDX-License-Identifier: MIT
from pathlib import Path
import hashlib, json, time
from guard import idle
idle()
v = ['main','rgb','blend','combo']
libs = {n:hashlib.sha256(next((Path(n)/'poulsback').glob('libgallium*.so')).read_bytes()).hexdigest() for n in v}
order = [v, v[::-1], v[2:]+v[:2], v[1::-1]+v[:1:-1]]
cases = [['window',1600,768,s,1,2800,0,k] for block in order for s in ['tiles','cards','icons','mixed'] for k in block]
print(json.dumps(dict(deadline=time.time()+1800,libs=libs,debug=0,metrics=False,binary='canvas',cases=cases)))
