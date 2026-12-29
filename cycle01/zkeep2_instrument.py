# SPDX-License-Identifier: MIT
from pathlib import Path
import sys
f=Path(sys.argv[1])/"src/gallium/mesa/poulsback/poulsback_context.c"
s=f.read_text()
needle='            e = poulsback_context_batch_continue(c, attempt);'
assert s.count(needle)==1
s=s.replace(needle,'''            /* A depth-tested draw may follow the boundary. Keep depth in F32Z
             * when the same scratch path as a loop-budget split is available. */
            if (!attempt && !c->mipmap_pass && !c->wide.active && !c->banded &&
                c->fb.zsbuf.texture && poulsback_ws_render_draws(c->render) &&
                !poulsback_ws_render_utility_open(c->render) && depth_split_ready(c))
                e = poulsback_context_split_frame(c);
            else
                e = poulsback_context_batch_continue(c, attempt);''')
f.write_text(s)
# SPDX-License-Identifier: MIT
from pathlib import Path
import sys
f=Path(sys.argv[1])/"src/raster/poulsback_frame.h"
s=f.read_text()
assert s.count("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)")==1
f.write_text(s.replace("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)", "#define POULSBACK_FRAME_VERTEX_BYTES (2u << 20)"))
