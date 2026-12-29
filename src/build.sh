#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Offline build in the pinned i386 container. Provide trusted local sources and inputs.
set -euo pipefail
if [[ $# != 3 ]]; then
    echo "Usage: bash $0 DRIVER_TREE INPUT_DIR NEW_OUTPUT_DIR" >&2
    exit 2
fi
src=$(realpath -e -- "$1")
inputs=$(realpath -e -- "$2")
test -f "$src/packaging/tools/mesa.py"
test -f "$inputs/meson-1.12.1-py3-none-any.whl"
mkdir -- "$3"
out=$(realpath -e -- "$3")
mkdir "$out/tool" "$out/cache"
python3 -I -B - "$inputs" "$out/tool" <<'PY'
import sys,zipfile
from pathlib import Path
with zipfile.ZipFile(Path(sys.argv[1])/"meson-1.12.1-py3-none-any.whl") as z:
    for member in z.namelist():
        if member.startswith("mesonbuild/") and not member.endswith("/"):
            z.extract(member,sys.argv[2])
PY
docker_cmd=(docker)
if [[ ${PB_DOCKER_SUDO:-0} == 1 ]]; then docker_cmd=(sudo -n docker); fi
image=ghcr.io/ishad0w/poulsback-build@sha256:2daef07715e6ca85c5940f93b6b5bc7b8ab0f129abaea1a0ee3a80f57bb7187c
i386() {
    "${docker_cmd[@]}" run --rm --pull=never --platform linux/386 --network none --read-only \
      --user "$(id -u):$(id -g)" --cap-drop ALL --security-opt=no-new-privileges \
      --tmpfs /tmp:exec --tmpfs /run --workdir /out \
      --mount "type=bind,src=$src,dst=/driver,readonly" \
      --mount "type=bind,src=$inputs,dst=/inputs,readonly" \
      --mount "type=bind,src=$out/tool,dst=/tool,readonly" \
      --mount "type=bind,src=$out/cache,dst=/cache" \
      --mount "type=bind,src=$out,dst=/out" \
      -e PATH=/usr/lib/ccache:/usr/local/bin:/usr/local/sbin:/usr/sbin:/usr/bin:/sbin:/bin \
      -e HOME=/tmp -e LC_ALL=C.UTF-8 -e CCACHE_DIR=/cache -e CCACHE_MAXSIZE=6G \
      -e PYTHONDONTWRITEBYTECODE=1 -e PYTHONPATH=/tool -i "$image" "$@"
}
i386 python3 -I -B - <<'PY'
import json,runpy
from pathlib import Path
root=Path("/driver")
m=runpy.run_path(str(root/"packaging/tools/mesa.py"))
lock=json.loads((root/"packaging/release.lock.json").read_text())["mesa"]
assert m["tree_digest"](Path("/tool/mesonbuild"))==lock["meson_tree_sha256"]
def checked(rec):
    f=Path("/inputs")/rec.get("name",rec.get("filename"))
    assert m["digest"](f)==rec["sha256"],f
    return f
archive=checked(json.loads((root/"src/gallium/graphics.lock.json").read_text())["artifacts"]["mesa"])
m["stage"](Path("/out"),archive,root,checked(lock["wayland"]))
PY
i386 sh /driver/packaging/tools/build-mesa.sh "${JOBS:-6}"
sha256sum "$out"/mesa/poulsback/libgallium*.so
