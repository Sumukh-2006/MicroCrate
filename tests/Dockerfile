# Compiler, a stock Ubuntu kernel with headers, and QEMU to boot it.
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential linux-image-virtual linux-headers-virtual \
    qemu-system-arm qemu-system-x86 busybox-static cpio kmod zstd
