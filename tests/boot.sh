#!/usr/bin/env bash
# Inside the test image: build, pack an initramfs, boot it, read back the result.
set -euo pipefail
cp -r /src /work; cd /work; rm -rf build
version=$(ls /lib/modules | head -1)
make -s user LDFLAGS=-static CFLAGS='-O2 -g -Werror'
gcc -O2 -static -o build/escape tests/escape.c
gcc -O2 -static -o build/syscalls tests/syscalls.c
zstd -dq "/lib/modules/$version/kernel/fs/overlayfs/overlay.ko.zst" -o build/overlay.ko
make -s module KDIR="/lib/modules/$version/build" 2>&1 | grep -E 'error|warning: [^t]' || true

root=/image; mkdir -p $root/{bin,proc,sys,dev,mc}
cp /bin/busybox $root/bin/
cp build/* kernel/microcrate_monitor.ko tests/integration.sh bench/bench.sh $root/mc/
[[ $1 == bench ]] && script=bench.sh || script=integration.sh
cat > $root/init <<EOF
#!/bin/busybox sh
# pivot_root cannot leave the initramfs, so move onto a normal mount first.
/bin/busybox mkdir /new
/bin/busybox mount -t tmpfs -o size=900m t /new
/bin/busybox cp -a /bin /proc /sys /dev /mc /new/
/bin/busybox cat > /new/start <<'EOS'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t proc p /proc; mount -t sysfs s /sys; mount -t devtmpfs d /dev
mount -t cgroup2 c /sys/fs/cgroup; mount --make-rshared /; mkdir /tmp /run
cd /mc; sh ./$script; echo "RESULT=\$?"; poweroff -f
EOS
/bin/busybox chmod +x /new/start
exec /bin/busybox switch_root /new /start
EOF
chmod +x $root/init
(cd $root && find . | cpio -o -H newc --quiet | gzip -1) > /initramfs

accel=tcg,thread=multi; [[ -w /dev/kvm ]] && accel=kvm
case $(uname -m) in
aarch64) qemu=(qemu-system-aarch64 -M virt -append "console=ttyAMA0 loglevel=1 panic=-1") ;;
*)       qemu=(qemu-system-x86_64 -append "console=ttyS0 loglevel=1 panic=-1") ;;
esac
timeout 280 "${qemu[@]}" -accel $accel -cpu max -smp 2 -m 2048 -nographic -no-reboot \
	-kernel /boot/vmlinuz -initrd /initramfs </dev/null | tr -d '\r' | tee /console
grep -q '^RESULT=0$' /console
