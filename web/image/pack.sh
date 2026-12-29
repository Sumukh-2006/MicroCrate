#!/bin/bash
# Runs in the image from Dockerfile: cross-build MicroCrate and pack what the
# machine boots from into web/build.
set -euo pipefail
cc=i686-linux-gnu-gcc linux=/usr/src/linux root=/image
cp -r /src /work; cd /work; rm -rf build
make -s user CC=$cc LDFLAGS=-static CFLAGS='-O2 -Werror'
for f in tests/escape.c tests/syscalls.c web/image/tank.c web/image/look.c; do
	$cc -std=gnu11 -O2 -Wall -Wextra -static -o build/$(basename $f .c) $f -pthread
done
make -s module KDIR=$linux
i686-linux-gnu-strip build/*; i686-linux-gnu-strip --strip-debug kernel/*.ko
mkdir -p $root/{bin,proc,sys,dev,mc}
cp /bb/usr/bin/busybox $root/bin/
cp build/* kernel/microcrate_monitor.ko $linux/fs/overlayfs/overlay.ko tests/integration.sh web/image/{agent,term} $root/mc/
install -m755 web/image/init $root/init
install -m755 web/image/start $root/mc/start
mkdir -p /src/web/build
(cd $root && find . | cpio -o -H newc --quiet | gzip -9) > /src/web/build/initrd.gz
cp $linux/arch/x86/boot/bzImage /src/web/build/
