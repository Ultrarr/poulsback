# SPDX-License-Identifier: MIT
"""Report a planned submission, before retry. For mechanism checks only."""
from pathlib import Path
import sys
f=Path(sys.argv[1]) / 'src/gallium/mesa/poulsback/poulsback_context_frame.c'
s=f.read_text()
line='        place.no_depth_store = zs_skip;'
assert s.count(line)==1
s=s.replace(line,line+r'''
        fprintf(stderr, "ZSWAP %d %d %d %d %d %d %d %d %d %d %d\n",
                !!c->swap_flush, !!window, !!c->swap_depth.covers, !!c->swap_depth.drop,
                !!c->swap_depth.keep, !!split, !!c->chain_depth, !!discard, !!unneeded,
                !!place.zfree, !!zs_skip);''')
f.write_text('#include <stdio.h>\n'+s)
