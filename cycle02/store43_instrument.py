# SPDX-License-Identifier: MIT
"""Control only: retain explicit invalidation, suppress the inferred no-store."""
from pathlib import Path
import sys
p = Path(sys.argv[1]) / "src/gallium/mesa/poulsback/poulsback_context_frame.c"
s = p.read_text()
old = "zs_skip = (discard || unneeded) && !c->chain_depth"
assert s.count(old) == 1
p.write_text(s.replace(old, "zs_skip = discard && !c->chain_depth"))
