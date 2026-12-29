#!/usr/bin/env bash
# Build the machine for the web page: web/site/vm. Needs Docker, Node and zstd.
set -euo pipefail
cd "$(dirname "$0")/.."
v86=0.5.532 commit=816e46e
mkdir -p web/build web/site/vm
docker build -q -t microcrate-web web/image >/dev/null # instant when nothing changed
docker run --rm -v "$PWD:/src" microcrate-web bash /src/web/image/pack.sh

cd web/site/vm
if [[ $(cat version 2>/dev/null) != "$v86" ]]; then
	curl -fsSL "https://registry.npmjs.org/v86/-/v86-$v86.tgz" | tar xz --strip-components 1 package/LICENSE package/build/libv86.mjs package/build/v86.wasm
	mv build/* .; rmdir build
	for f in seabios vgabios; do curl -fsSLO "https://raw.githubusercontent.com/copy/v86/$commit/bios/$f.bin"; done
	echo "$v86" > version
fi
cd ../..
node vm.mjs save
zstd -q -f -19 --rm build/machine.bin -o site/vm/machine.bin.zst
ls -l site/vm
