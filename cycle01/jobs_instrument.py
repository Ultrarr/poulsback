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
