# A small 32-bit Linux kernel and the tools to build MicroCrate for it. The page
# runs it in v86, which has no 64-bit mode.
FROM debian:trixie
RUN dpkg --add-architecture i386 && apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential gcc-i686-linux-gnu libc6-dev-i386-cross flex bison bc libelf-dev libssl-dev cpio kmod xz-utils curl ca-certificates python3 perl
RUN cd /tmp && apt-get download busybox-static:i386 && dpkg-deb -x busybox-static_*.deb /bb
ENV LINUX=6.12.123 SUM=392e4f76ff9c70efabf4dc6d35ed340934b8b8c58e1c02fe8e19c53d842d37d5 ARCH=i386 CROSS_COMPILE=i686-linux-gnu-
RUN cd /usr/src && curl -fsSO https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$LINUX.tar.xz && \
    echo "$SUM  linux-$LINUX.tar.xz" | sha256sum -c && tar xf linux-$LINUX.tar.xz && rm linux-$LINUX.tar.xz && mv linux-$LINUX linux
COPY kernel.config /
RUN cd /usr/src/linux && make -s tinyconfig && scripts/kconfig/merge_config.sh -m .config /kernel.config >/dev/null && make -s olddefconfig && \
    { ! grep CONFIG_ /kernel.config | grep -vxFf .config; } && make -s -j"$(nproc --ignore=4)" bzImage modules
