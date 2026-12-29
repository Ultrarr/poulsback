# SPDX-License-Identifier: MIT
from pathlib import Path
import sys
f=Path(sys.argv[1])/"src/raster/poulsback_frame.h"
s=f.read_text()
assert s.count("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)")==1
f.write_text(s.replace("#define POULSBACK_FRAME_VERTEX_BYTES (1u << 20)", "#define POULSBACK_FRAME_VERTEX_BYTES (2u << 20)"))
