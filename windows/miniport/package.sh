#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Makes an installable package in OUT from the driver build.sh left there: the INF, a catalog and
# its signature by a test certificate that this script makes once, in KEYS.
# usage: sh package.sh OUT KEYS [pbd3d9.dll]
# Needs openssl, osslsigncode and python3.
set -eu
out=$(cd "$1" && pwd)
keys=$(mkdir -p "$2" && cd "$2" && pwd)
dll=${3:-}
here=$(cd "$(dirname "$0")" && pwd)
if [ ! -f "$keys/test.pem" ]; then
    # Valid from two days ago: a test machine's clock may be behind.
    (umask 077 && openssl req -newkey rsa:2048 -nodes -subj "/CN=poulsback test certificate" \
        -keyout "$keys/test.key" -out "$keys/test.csr" 2>/dev/null)
    : >"$keys/index.txt"
    cat >"$keys/ca.cnf" <<EOF
[ca]
default_ca = own
[own]
database = $keys/index.txt
new_certs_dir = $keys
rand_serial = yes
default_md = sha1
policy = any
x509_extensions = signer
[any]
commonName = supplied
[signer]
basicConstraints = critical,CA:FALSE
extendedKeyUsage = codeSigning
EOF
    openssl ca -batch -selfsign -config "$keys/ca.cnf" -keyfile "$keys/test.key" -days 3650 \
        -startdate "$(date -u -d '2 days ago' +%y%m%d%H%M%SZ)" -in "$keys/test.csr" \
        -notext -out "$keys/test.pem" 2>/dev/null
fi
mkdir -p "$out/package"
cd "$out/package"
rm -f poulsback.* pbd3d9.dll
cp "$out/poulsback.sys" "$out/modes.exe" "$here"/*.cmd .
# Windows keeps the installed driver unless the new date or version is higher: the version is the time.
sed "$(date -u +'s|@DATE@|%m/%d/%Y|; s|@VERSION@|0.1.%-H.%-M|')" "$here/poulsback.inf" >poulsback.inf
files="poulsback.inf poulsback.sys"
if [ -n "$dll" ]; then
    cp "$dll" pbd3d9.dll
    sed -i 's/^;DLL //' poulsback.inf
    files="$files pbd3d9.dll"
fi
sed -i 's/$/\r/' poulsback.inf ./*.cmd
# shellcheck disable=SC2086 # one word per file
python3 -I "$here/mkcat.py" unsigned.cat $files
osslsigncode sign -h sha1 -certs "$keys/test.pem" -key "$keys/test.key" -in unsigned.cat \
    -out poulsback.cat
rm unsigned.cat
openssl x509 -in "$keys/test.pem" -outform DER -out poulsback.cer
