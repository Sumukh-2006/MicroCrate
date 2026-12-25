#!/usr/bin/env bash
# Runs tests/integration.sh or bench/bench.sh as root in a throwaway VM, so a bug
# in the kernel module cannot touch this machine. Usage: tests/vm.sh test|bench
set -euo pipefail
cd "$(dirname "$0")/.."
image=${MICROCRATE_IMAGE:-microcrate-test}
docker image inspect "$image" >/dev/null 2>&1 || docker build -t "$image" tests
kvm=(); [[ -e /dev/kvm ]] && kvm=(--device /dev/kvm)
docker run --rm ${kvm[@]+"${kvm[@]}"} -v "$PWD:/src:ro" "$image" bash /src/tests/boot.sh "${1:-test}"
