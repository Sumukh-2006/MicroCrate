#!/bin/sh
# Runs as root on a disposable machine. See tests/vm.sh.
export MICROCRATE_DIR=/run/mc
mc=/mc/microcrate
passed=0 failed=0
touch /host-marker

check() { # name, expected, actual
	if [ "$2" = "$3" ]; then passed=$((passed + 1)); echo "ok    $1"
	else failed=$((failed + 1)); echo "FAIL  $1: expected '$2', got '$3'"; fi
}
rootfs() {
	mkdir -p /r/$1/bin /r/$1/tmp; cp /bin/busybox /r/$1/bin/
	for t in dd rm grep sh ls cat ps id seq sleep hostname mount true kill wc; do ln -sf busybox /r/$1/bin/$t; done
	cp /mc/cpu_hog /mc/memory_hog /mc/escape /mc/syscalls /r/$1/; echo /r/$1
}
state() { $mc ps | awk -v id="$1" '$1 == id { print $3 }'; }
wait_for() { # id, state, tenths of a second
	n=0; while [ "$(state $1)" != "$2" ] && [ $n -lt $3 ]; do sleep 0.1; n=$((n + 1)); done; state $1
}
inside() { $mc run probe "$A" /bin/sh -- -c "$1" 2>/dev/null; }
supervisor() { $mc supervisor 2>>/run/supervisor.log & sup=$!; n=0
	while ! $mc ps >/dev/null 2>&1 && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done; }

dmesg -c >/dev/null # boot messages, such as CPU security notices, are not ours
insmod ./microcrate_monitor.ko && insmod ./overlay.ko || exit 1
A=$(rootfs a) B=$(rootfs b) C=$(rootfs c)
supervisor

echo "== isolation"
check "sees only its own processes" 2 "$(inside 'set -- /proc/[0-9]*; echo $#')"
check "own hostname" probe "$(inside hostname)"
check "no host mounts are visible" 0 "$(inside 'cat /proc/mounts' | grep -c ' /mc\| /r')"
$mc start hold "$B" /bin/sleep -- 60 >/dev/null
sleep 0.5
check "only stdin, stdout and stderr are open" "0 1 2" "$(ls /proc/$(pidof sleep | cut -d' ' -f1)/fd | xargs)"
check "container mounts do not leak to the host" 0 "$(grep -c ' /r/' /proc/mounts)"
check "chroot escape is contained" contained "$($mc run probe "$A" /escape 2>/dev/null)"
check "dangerous capabilities are gone" 00000000000004fb "$(inside 'cat /proc/self/status' | awk '/CapBnd/ { print $2 }')"
check "sysrq-trigger is read-only" blocked "$(inside '(echo h > /proc/sysrq-trigger) 2>/dev/null && echo open || echo blocked')"
check "own network, loopback only" lo "$(inside 'cat /proc/net/dev' | awk -F: 'NR > 2 { gsub(/ /, "", $1); print $1 }' | xargs)"
$mc stop hold >/dev/null

check "system call filter" filtered "$($mc run probe "$A" /syscalls 2>/dev/null)"
check "the filter is what stops them" unfiltered "$([ "$(/mc/syscalls)" = filtered ] || echo unfiltered)"

echo "== exec"
in_box() { $mc exec box "$@"; }
$mc start box "$A" /bin/sleep --hard-mib 40 -- 71 >/dev/null
check "exec joins the container" "box 1" "$(in_box /bin/sh -- -c 'echo $(hostname) $(ps | grep -c "[s]leep 71")')"
check "exec returns the exit code" 9 "$(in_box /bin/sh -- -c 'exit 9'; echo $?)"
check "exec returns 128 + signal" 137 "$(in_box /bin/sh -- -c 'kill -9 $$'; echo $?)"
check "exec passes input through" hello "$(echo hello | in_box /bin/cat)"
check "exec reports a missing program" 1 "$(in_box /missing 2>/dev/null; echo $?)"
check "exec is filtered too" filtered "$(in_box /syscalls)"
check "exec drops capabilities too" 00000000000004fb "$(in_box /bin/cat -- /proc/self/status | awk '/CapEff/ { print $2 }')"
$mc exec box /bin/sleep -- 72 & client=$!; sleep 0.5
check "exec opens only stdin, stdout and stderr" "0 1 2" "$(ls /proc/$(pidof sleep | xargs -n1 | while read p; do grep -q 72 /proc/$p/cmdline && echo $p; done)/fd | xargs)"
check "an exec program is in the container's cgroup" 3 "$(wc -l < /sys/fs/cgroup/microcrate/box/cgroup.procs)"
kill -9 $client; sleep 0.5
check "a program ends when its exec client dies" 0 "$(ps | grep -c '[s]leep 72')"
$mc exec box /bin/sleep -- 73 & client=$!; sleep 0.5; kill -INT $client; wait $client
check "Ctrl+C on exec ends it" "130 0" "$? $(sleep 0.3; ps | grep -c '[s]leep 73')"
check "the container survives all that" running "$(state box)"
in_box /memory_hog -- 4 20 >/dev/null; check "memory used by exec counts" memory-limit "$(wait_for box memory-limit 50)"
$mc exec box /bin/true 2>/dev/null; check "exec into a stopped container is an error" 1 $?
$mc start box "$A" /bin/sleep -- 71 >/dev/null; $mc exec box /bin/sleep -- 74 & client=$!; sleep 0.5; $mc stop box >/dev/null; wait $client
check "stopping the container ends its exec programs" 137 $?
check "no helpers are left" "stopped 0" "$(wait_for box stopped 30) $(ls /proc/$sup/task/$sup/children >/dev/null 2>&1 && wc -w < /proc/$sup/task/$sup/children)"

echo "== overlay"
$mc start o1 "$A" /bin/sh --overlay -- -c 'echo one > /made; rm /cpu_hog; sleep 75' >/dev/null
$mc start o2 "$A" /bin/sh --overlay -- -c 'sleep 75' >/dev/null; sleep 0.5
check "two containers share one rootfs" "running running" "$(state o1) $(state o2)"
check "each sees only its own changes" "one /cpu_hog" "$($mc exec o1 /bin/cat -- /made) $($mc exec o2 /bin/ls -- /cpu_hog /made 2>/dev/null)"
check "the rootfs itself is unchanged" "/r/a/cpu_hog" "$(ls /r/a/cpu_hog /r/a/made 2>/dev/null)"
$mc start o3 "$A" /bin/true >/dev/null 2>&1; check "a writable container cannot join them" 1 $?
$mc exec o1 /bin/dd -- if=/dev/zero of=/big bs=1M count=100 2>/dev/null; check "files kept in memory are capped" 1 $?
$mc stop o1 >/dev/null; $mc stop o2 >/dev/null; wait_for o1 stopped 30 >/dev/null; wait_for o2 stopped 30 >/dev/null
check "changes are gone after a restart" 0 "$($mc run o1 "$A" /bin/ls --overlay -- / 2>/dev/null | grep -c made)"
check "nothing is left on the host" "0 0" "$(ls /run/mc/layer | wc -l) $(grep -c 'mc/layer' /proc/mounts)"

echo "== lifecycle"
$mc run probe "$A" /bin/sh -- -c 'exit 7' 2>/dev/null; check "run returns the exit code" 7 $?
$mc run probe "$A" /bin/sh -- -c 'kill -9 $$' 2>/dev/null; check "run returns 128 + signal" 137 $?
$mc start nope "$A" /missing >/dev/null 2>&1; check "a missing program is an error" 1 $?
$mc start ../x "$A" /bin/true >/dev/null 2>&1; check "an unsafe id is refused" 1 $?
check "stop ends a container that never handles signals" stopped "$($mc start s "$A" /bin/sleep -- 60 >/dev/null; $mc stop s >/dev/null; wait_for s stopped 15)"
$mc start s "$A" /bin/sh -- -c 'trap "" TERM; while true; do sleep 1; done' >/dev/null; sleep 0.3
$mc start s "$B" /bin/true >/dev/null 2>&1; check "a running id cannot be reused" 1 $?
$mc start t "$A" /bin/true >/dev/null 2>&1; check "a rootfs in use cannot be shared" 1 $?
$mc stop s >/dev/null; check "stop kills after the grace period" stopped "$(wait_for s stopped 50)"
$mc start s "$A" /bin/sleep -- 60 >/dev/null; kill -9 $($mc ps | awk '$1 == "s" { print $2 }')
check "an outside kill is not blamed on memory" killed "$(wait_for s killed 30)"
$mc run fg "$B" /bin/sleep -- 60 2>/dev/null & run=$!; sleep 0.5
timeout 2 $mc ps >/dev/null; check "ps answers while run is waiting" 0 $?
kill -INT $run; wait $run; check "Ctrl+C on run stops the container" 143 $?
i=0; bad=0; (while :; do $mc ps >/dev/null 2>&1; done) & noise=$!
while [ $i -lt 40 ]; do $mc run churn "$A" /bin/true 2>/dev/null || bad=$((bad + 1)); i=$((i + 1)); done
kill $noise; check "40 quick containers under constant ps" 0 $bad

echo "== logging"
seq 1 200000 > /tmp/want
$mc run probe "$A" /bin/seq -- 1 200000 2>/dev/null > /tmp/got
check "1.3 MB written right before exit is all kept" "$(md5sum < /tmp/want)" "$(md5sum < /tmp/got)"
# Starve the log writer, so output is still waiting when the container exits.
seq 1 12000 > /tmp/want; i=0; bad=0
writer=$(ls /proc/$sup/task | grep -v "^$sup$")
renice -n 19 -p $writer
/mc/cpu_hog 60 >/dev/null & h1=$!; /mc/cpu_hog 60 >/dev/null & h2=$!
while [ $i -lt 10 ]; do
	$mc run probe "$A" /bin/seq -- 1 12000 2>/dev/null | cmp -s - /tmp/want || bad=$((bad + 1)); i=$((i + 1))
done
kill $h1 $h2; renice -n -19 -p $writer
check "run waits for the last output, even with a slow log writer" 0 $bad
$mc run probe "$A" /bin/sh -- -c 'echo out; echo err >&2' > /tmp/got 2>/dev/null
check "stderr is captured too" "out err" "$(xargs < /tmp/got)"

echo "== memory"
for e in module cgroup; do
	$mc start m "$A" /memory_hog --hard-mib 40 --enforcer $e -- 4 20 >/dev/null
	check "$e: over the limit" memory-limit "$(wait_for m memory-limit 100)"
	$mc start m "$A" /bin/sh --hard-mib 40 --enforcer $e -- -c '/memory_hog 4 20 24 & /memory_hog 4 20 24 & wait' >/dev/null
	check "$e: two children, each under the limit alone" memory-limit "$(wait_for m memory-limit 100)"
	$mc start m "$A" /memory_hog --hard-mib 40 --enforcer $e -- 4 10 24 >/dev/null; sleep 2
	check "$e: under the limit keeps running" running "$(state m)"
	$mc stop m >/dev/null; wait_for m stopped 30 >/dev/null
done
$mc start busy1 "$B" /cpu_hog -- 60 >/dev/null; $mc start busy2 "$C" /cpu_hog -- 60 >/dev/null; sleep 3
$mc start m "$A" /memory_hog --hard-mib 40 --enforcer module -- 4 20 >/dev/null
check "module: still enforced while containers fill every CPU" memory-limit "$(wait_for m memory-limit 200)"
check "module: still watching the busy containers" 2 "$($mc ps | awk '/^busy/ && $7 + 0 > 0' | wc -l)"
$mc stop busy1 >/dev/null; $mc stop busy2 >/dev/null; wait_for busy2 stopped 40 >/dev/null
check "soft limit warns once per container" 1 "$($mc run soft "$A" /bin/sh --soft-mib 8 --hard-mib 40 -- -c '/memory_hog 4 10 16 & sleep 2' 2>/dev/null >&2; dmesg | grep -c 'soft limit: id=soft')"
# The inner shell gives up when fork fails; what it started stays behind.
$mc start forks "$A" /bin/sh --hard-mib 1500 -- -c '(i=0; while [ $i -lt 600 ]; do sleep 30 & i=$((i+1)); done); sleep 30; sleep 30' >/dev/null; sleep 8
now=$(cat /sys/fs/cgroup/microcrate/forks/pids.current)
check "a fork bomb stops at 512 processes" "running yes" "$(state forks) $([ "$now" -ge 505 ] && [ "$now" -le 512 ] && echo yes || echo $now)"
$mc stop forks >/dev/null; wait_for forks stopped 60 >/dev/null

echo "== cpu"
$mc start half "$A" /cpu_hog --cpus 0.5 -- 60 >/dev/null; sleep 1
used() { awk '/^usage_usec/ { print $2 }' /sys/fs/cgroup/microcrate/half/cpu.stat; }
u1=$(used); t1=$(cut -d' ' -f1 /proc/uptime); sleep 4; u2=$(used); t2=$(cut -d' ' -f1 /proc/uptime)
share=$(echo "$u1 $u2 $t1 $t2" | awk '{ printf "%d", ($2 - $1) / ($4 - $3) / 10000 }')
check "--cpus 0.5 gets half a CPU" yes "$([ $share -ge 45 ] && [ $share -le 55 ] && echo yes || echo $share%)"
$mc stop half >/dev/null; wait_for half stopped 30 >/dev/null
$mc start half "$A" /bin/true --cpus 0 >/dev/null 2>&1; check "a zero cap is refused" 2 $?

echo "== shutdown"
rmmod microcrate_monitor 2>/dev/null; check "the module cannot be unloaded while in use" 1 $?
$mc start x "$A" /bin/sleep -- 61 >/dev/null; $mc start y "$B" /bin/sleep -- 61 >/dev/null
kill -9 $sup; wait $sup 2>/dev/null; sleep 0.5
check "containers die with a crashed supervisor" 0 "$(ps | grep -c '[s]leep 61')"
supervisor; $mc start x "$A" /bin/sleep -- 62 >/dev/null
check "a new supervisor starts cleanly after a crash" running "$(state x)"
kill -TERM $sup; wait $sup; check "orderly shutdown" 0 $?
check "no containers or zombies are left" 0 "$(ps -o stat,args | grep -v grep | grep -c 'sleep 62\|^Z')"
check "no cgroups are left" 0 "$(ls -d /sys/fs/cgroup/microcrate 2>/dev/null | wc -l)"
rmmod microcrate_monitor; check "the module unloads" 0 $?

echo "== without the module"
supervisor
$mc start m "$A" /memory_hog --hard-mib 40 --enforcer module >/dev/null 2>&1
check "asking for the module is an error, not a missing limit" 1 $?
$mc start m "$A" /memory_hog --hard-mib 40 -- 4 20 >/dev/null
check "the default falls back to cgroups" "memory-limit cgroup" "$(wait_for m memory-limit 100) $($mc ps | awk '$1 == "m" { print $9 }')"
kill -TERM $sup; wait $sup

echo "== kernel log"
# The cgroup tests make the kernel print an out-of-memory report with a call trace.
# Those are expected, one per kill; a trace from anything else is not.
check "every kernel trace is one of the expected memory reports" "$(dmesg | grep -c 'invoked oom-killer')" "$(dmesg | grep -ci 'call trace')"
dmesg | grep -E 'microcrate_monitor: loading|BUG|WARNING:|Oops|soft lockup|hung task' | sed 's/^/      log: /'
check "the kernel log has no bugs or warnings" 0 "$(dmesg | grep -cE 'BUG|WARNING:|Oops|soft lockup|hung task')"

echo "$passed passed, $failed failed"
[ $failed -eq 0 ] || { tail -20 /run/supervisor.log; exit 1; }
