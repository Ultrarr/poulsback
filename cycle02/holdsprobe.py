# SPDX-License-Identifier: MIT
"""Diagnostic variant of a0cc6c0 only. No changes to the kernel or its BO limit."""
import sys
from pathlib import Path
root=Path(sys.argv[1])
mb=int(sys.argv[2])
assert mb in (2,4)
p=root/'src/raster'
def edit(f,a,b):
    s=f.read_text()
    assert s.count(a)==1,(f,a)
    f.write_text(s.replace(a,b))
edit(p/'poulsback_frame.h','POULSBACK_FRAME_VERTEX_BYTES (2u << 20)',f'POULSBACK_FRAME_VERTEX_BYTES ({mb}u << 20)')
g=root/'src/gallium/mesa/poulsback/poulsback_metrics.c'
edit(g,'    if (frames++) {',r'''    fprintf(stderr,"PB_SWAP %u\n", (unsigned)frames+1u);
    if (frames++) {''')
f=p/'poulsback_frame_gpu.c'
edit(f,'''s->anonymous_bos > POULSBACK_FRAME_EXTRA_BOS)
        return false;''',r'''s->anonymous_bos > POULSBACK_FRAME_EXTRA_BOS) {
        if (w->open)
            fprintf(stderr,"PB_CAP %u %u %u %u %u\n",
                window > TA_WINDOW-w->window_bytes ? 1u :
                stream+p->stream_bytes > limit.stream ? 2u :
                pds+p->gpu_pds_bytes > limit.pds ? 3u : 4u,
                stream,p->stream_bytes,limit.stream,frame_extra_limit(w));
        return false;
    }''')
edit(f,'    return (p->total_extra <=','    const bool fits = (p->total_extra <=')
edit(f,'(unprepared && code_room(w, p, true)));',r'''(unprepared && code_room(w, p, true)));
    if (!fits && w->open)
        fprintf(stderr,"PB_CAP %u %u %u %u %u\n",
           p->total_extra > frame_extra_limit(w)?5u:6u,
           stream,p->stream_bytes,p->total_extra,frame_extra_limit(w));
    return fits;''')
f.write_text('#include <stdio.h>\n'+f.read_text())
f=p/'poulsback_frame.c'
edit(f,'''            if (planned.total_extra > POULSBACK_FRAME_EXTRA_BOS)
                return POULSBACK_PREPARE_NO_FIT;''',r'''            if (planned.total_extra > POULSBACK_FRAME_EXTRA_BOS) {
                fprintf(stderr,"PB_CAP 7 %u %u %u %u\n",w->vertex_bytes,
                        planned.stream_bytes,planned.total_extra,frame_extra_limit(w));
                return POULSBACK_PREPARE_NO_FIT;
            }''')
edit(f,'    fs->last_use = ++w->frames;',r'''    fprintf(stderr,"PB_PART %u %u %u %u %u %u %u %u",
        w->draw_count,w->vertex_bytes,w->gpu_pds_bytes,w->window_bytes,
        w->extra_count,frame_extra_limit(w),job->bo_count,!!w->load);
    for (unsigned k=0;k<w->extra_count;k++)
        fprintf(stderr," %u",w->extra[k]);
    fprintf(stderr,"\n");
    fs->last_use = ++w->frames;''')
f.write_text('#include <stdio.h>\n'+f.read_text())
g.write_text('#include <stdio.h>\n'+g.read_text())
edit(root/'src/gallium/mesa/poulsback/poulsback_context_private.h',
     '#define POULSBACK_CONTEXT_FRAME_TEXTURES 96u',
     '#define POULSBACK_CONTEXT_FRAME_TEXTURES 128u')
