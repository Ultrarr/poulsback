# SPDX-License-Identifier: MIT
"""Only for isolated diagnostic builds of mask2. Add callsite metadata."""
from pathlib import Path
import sys
root = Path(sys.argv[1]) / 'src/gallium/mesa/poulsback'
h = root / 'poulsback_context_private.h'
f = root / 'poulsback_context_frame.c'
m = root / 'poulsback_metrics.c'
head, body = h.read_text(), f.read_text()
for kind in ('split', 'flush'):
    n = 'poulsback_context_' + kind + '_frame'
    sig = 'int ' + n + '(struct poulsback_context *);'
    assert head.count(sig) == 1
    head = head.replace(sig, 'int '+n+'_diag(struct poulsback_context *, const char *, int);\n'
                        '#define '+n+'(c) '+n+'_diag((c), __func__, __LINE__)')
    s = 'int '+n+'(struct poulsback_context *c)\n{'
    assert body.count(s) == 1
    body = body.replace(s,'int '+n+'_diag(struct poulsback_context *c, const char *caller, int line)\n{\n'
                        '    if (c->frame && c->frame_cleared)\n'
                        '        fprintf(stderr, "PB_JOB '+kind+' %s %d %u %d %d %d %u %u\\n", caller, line,\n'
                        '                (unsigned)poulsback_ws_render_draws(c->render), !!c->swap_flush,\n'
                        '                !!c->frame_loaded, !!c->no_depth_load, (unsigned)c->fb.width, (unsigned)c->fb.height);')
h.write_text(head)
f.write_text('#include <stdio.h>\n'+body)
s = m.read_text()
assert s.count('    if (frames++) {') == 1
m.write_text(s.replace('    if (frames++) {','    fprintf(stderr, "PB_SWAP %u\\n", (unsigned)frames+1u);\n    if (frames++) {'))

# Record occupancy and exact reason in the slow capacity check only.
f=Path(sys.argv[1]) / "src/raster/poulsback_frame_gpu.c"
s=f.read_text()
a=s.index('static bool space_room(')
b=s.index('bool poulsback_frame_room(',a)
part=s[a:b]
part=part.replace('        return false;', r'''        {
            if (w->open)
                fprintf(stderr,"PB_LIMIT %u %u %u %u %u %u %u %u %u %u\n",
                    window > TA_WINDOW-w->window_bytes ? 1u :
                    stream+p->stream_bytes > limit.stream ? 2u :
                    pds+p->gpu_pds_bytes > limit.pds ? 3u : 4u,
                    w->draw_count, stream, p->stream_bytes, limit.stream, pds,
                    p->gpu_pds_bytes,limit.pds,bos,s->anonymous_bos);
            return false;
        }''',1).replace('    return bos + s->anonymous_bos','    const bool fits = bos + s->anonymous_bos').replace('(unprepared && code_room(w, p, true)));',r'''(unprepared && code_room(w, p, true)));
    if (!fits && w->open)
        fprintf(stderr,"PB_LIMIT %u %u %u %u %u %u %u %u %u %u\n",
            bos+s->anonymous_bos > POULSBACK_FRAME_EXTRA_BOS ? 5u : 6u,
            w->draw_count, stream, p->stream_bytes, limit.stream, pds,
            p->gpu_pds_bytes,limit.pds,bos,s->anonymous_bos);
    return fits;''')
assert part.count('PB_LIMIT')==2
f.write_text('#include <stdio.h>\n'+s[:a]+part+s[b:])
# SPDX-License-Identifier: MIT
from pathlib import Path
import sys
f=Path(sys.argv[1])/"src/raster/poulsback_frame.h"
s=f.read_text()
assert s.count("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)")==1
f.write_text(s.replace("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)", "#define POULSBACK_FRAME_VERTEX_BYTES (2u << 20)"))
