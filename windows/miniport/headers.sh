#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Fetches the WDK and SDK headers from nuget.org, pinned, into DIR, and writes DIR/headers.yaml,
# which lets clang find their files whatever the case of a name. Using them means accepting
# Microsoft's licence for them, named on each package's page; none of them belongs in this repository.
# usage: sh headers.sh DIR
set -eu
version=10.0.26100.6584
dir=$(mkdir -p "$1" && cd "$1" && pwd)
fetch() {
    [ -d "$dir/$1" ] && return
    curl -fsSL -o "$dir/$1.zip" \
        "https://api.nuget.org/v3-flatcontainer/$1/$version/$1.$version.nupkg"
    echo "$2  $dir/$1.zip" | sha256sum -c -
    mkdir "$dir/$1.new"
    unzip -q "$dir/$1.zip" 'c/Include/*' -d "$dir/$1.new"
    mv "$dir/$1.new" "$dir/$1"
    rm "$dir/$1.zip"
}
fetch microsoft.windows.wdk.x86 dfa6cf4884fc7b88d59e2d40afad876bc6b3f4954bdf449d5c0ded9e3db22db1
fetch microsoft.windows.sdk.cpp 5d31b38205bdd9ac761b4cb39fbbc6b7209b01c11194324afc674d7d119483a0
python3 -I - "$dir" <<'EOF'
import json, os, sys

top = sys.argv[1]
wdk, sdk = (
    f"{top}/microsoft.windows.{name}/c/Include/10.0.26100.0" for name in ("wdk.x86", "sdk.cpp")
)
roots = []
for path in (f"{wdk}/km", f"{wdk}/shared", f"{wdk}/km/crt", f"{sdk}/shared"):
    files = [n for n in sorted(os.listdir(path)) if os.path.isfile(f"{path}/{n}")]
    contents = [
        {"name": n, "type": "file", "external-contents": f"{path}/{n}"} for n in files
    ]
    roots.append({"name": path, "type": "directory", "contents": contents})
with open(f"{top}/headers.yaml", "w") as out:
    json.dump({"version": 0, "case-sensitive": "false", "roots": roots}, out)
EOF
