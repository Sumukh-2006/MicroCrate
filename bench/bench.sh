#!/bin/sh
# Three measurements, printed as tables. Runs in the VM; see tests/vm.sh.
export MICROCRATE_DIR=/run/mc
mc=/mc/microcrate
for r in a b; do mkdir -p /r/$r/bin; cp /bin/busybox /r/$r/bin/; ln -s busybox /r/$r/bin/true
	cp /mc/cpu_hog /mc/memory_hog /r/$r/; done

up() { insmod /mc/microcrate_monitor.ko interval_ms=$1; $mc supervisor 2>/dev/null & sup=$!
	until $mc ps >/dev/null 2>&1; do sleep 0.1; done; }
down() { kill $sup; wait $sup; rmmod microcrate_monitor; }
column() { $mc ps | awk -v id=m -v c=$1 '$1 == id { print $c }'; }
peak() { # enforcer, sleep between 4 MiB steps -> peak MiB
	$mc start m /r/a /memory_hog --hard-mib 64 --enforcer $1 -- 4 $2 >/dev/null
	until [ "$(column 3)" = memory-limit ]; do sleep 0.1; done; column 7; }

echo "## memory: peak in MiB with a 64 MiB limit, three runs each"
for ms in 100 10; do up $ms
	for step in 40 10; do echo "module, ${ms} ms samples, 4 MiB every ${step} ms: $(peak module $step) $(peak module $step) $(peak module $step)"; done
	[ $ms = 10 ] && for step in 40 10; do echo "cgroup, 4 MiB every ${step} ms: $(peak cgroup $step) $(peak cgroup $step) $(peak cgroup $step)"; done
	down
done

up 100
echo "## cpu: share of work for a nice 0 container against nice N, same CPU, 5 s, two runs"
for n in 0 5 10; do for run in 1 2; do
	$mc run hi /r/a /cpu_hog --cpu 1 -- 5 2>/dev/null > /tmp/hi & h=$!
	$mc run lo /r/b /cpu_hog --cpu 1 --nice $n -- 5 2>/dev/null > /tmp/lo; wait $h
	echo "nice 0 vs $n: $(cat /tmp/hi /tmp/lo | awk -F= '{ w[NR] = $2 } END { printf "%.1f%% / %.1f%%", 100*w[1]/(w[1]+w[2]), 100*w[2]/(w[1]+w[2]) }')"
done; done
echo "## startup: 50 runs of /bin/true, one after another"
s=$(cut -d' ' -f1 /proc/uptime); i=0
while [ $i -lt 50 ]; do $mc run t /r/a /bin/true 2>/dev/null; i=$((i + 1)); done
echo "$s $(cut -d' ' -f1 /proc/uptime)" | awk '{ printf "%.1f ms each\n", ($2 - $1) * 20 }'
down
