# Design

## The parts

| File | Job |
|---|---|
| `src/main.c` | Command line: sends one request, prints the reply |
| `src/supervisor.c` | Event loop, container records, start and stop |
| `src/container.c` | Everything that happens inside a new container before its program starts |
| `src/seccomp.c` | The system call filter |
| `src/logpipe.c` | Moves output to disk: readers, bounded buffer, writer |
| `src/limits.c` | Talks to the kernel module and to cgroups |
| `kernel/microcrate_monitor.c` | Samples memory and kills containers over their limit |

## Starting a container

1. The supervisor makes the pipes, log file and cgroup.
2. `clone3` creates the container's first process, already inside its cgroup and in new PID, mount, hostname, IPC and network namespaces.
3. That process waits on a pipe, the gate. The supervisor registers it with the kernel module, then opens the gate. No program runs before its limits exist.
4. It closes every inherited file, makes its mounts private, switches root with `pivot_root`, mounts `/proc` and a minimal `/dev`, drops most capabilities and installs the system call filter.
5. It starts the program as a child and stays behind as a small init.
6. A second pipe reports failure. Every setup step sends its name and error through it; a successful `exec` closes it silently. So `start` can say "no such file" instead of claiming success.

The supervisor has threads, so the new process may have been copied while another thread held a lock, such as the one inside `malloc`. Until `exec`, it uses only system calls and memory prepared beforehand.

**Why the init?** PID 1 in a namespace ignores any signal it has no handler for. When the program itself was PID 1, `stop` sent a SIGTERM that did nothing unless the program handled it, and ended in SIGKILL. The init forwards signals and also reaps orphans.

## Entering a container: `exec`

Joining a PID namespace does not move the caller. Only its future children are inside. So `exec` takes two processes: a helper that joins, and its child, which runs the program.

- **Finding the container.** The helper joins through a `pidfd`, which refers to one process for good, unlike a number that can be reused.
- **Same rules.** The child starts in the container's cgroup, then drops the same capabilities and installs the same filter. The kernel module counts it too, as it counts the namespace.
- **Direct input and output.** The client sends its own descriptors over the socket, so data never passes through the supervisor.
- **Clean endings.** If the client leaves, the supervisor kills the helper, and the kernel then kills the child. If the container stops, the kernel kills everything in its namespace.

The program has no controlling terminal, so job control and full-screen programs do not work.

## System call filter

The kernel runs a small BPF program on every system call. It blocks about 40: mounts, namespaces, loading kernel code, `io_uring`, keyrings and others.

- **It is a block list.** Docker uses an allow list, which is stricter, because new system calls start out blocked. It also needs several hundred entries kept up to date.
- **`clone3` is "not implemented".** Its flags sit in memory, where a filter cannot look. libc then falls back to `clone`, whose flags can be checked.
- **It checks the architecture first.** The same number means different calls on different architectures.

## Shared root file systems

With `--overlay`, the rootfs is a read-only lower layer and changes go to an upper layer. The upper layer is a tmpfs mounted inside the container's own mount namespace. When the container ends, that namespace goes and the kernel frees the layer. There is no cleanup code to get wrong, even after a crash.

The cost is that changes use memory. Cgroups count it. The kernel module does not, so the layer is also capped at the hard limit: under the module, a container can use up to its limit in processes and as much again in files.

A container without `--overlay` writes to the rootfs directly, so it cannot share one with anybody.

## The event loop

One thread waits in `epoll` for clients, signals (through `signalfd`) and finished logs. Only this thread touches container records, so they need no lock.

The first version locked a mutex inside its SIGCHLD handler. If the signal arrived while the same thread held that mutex, the supervisor would wait for itself forever. We found this by reading the code and did not reproduce it. With `signalfd`, a signal is read like any other input and the problem cannot arise.

Nothing in the loop sleeps. A stop records a deadline, which becomes the `epoll` timeout. A waiting `run` is just a saved connection. The one short wait is during start and `exec`, until `exec` succeeds or fails.

A container is finished when its init has been reaped **and** its last output is on disk. These happen in either order. Waiting for both is what makes `run` print complete output.

## Logging

One reader thread per container puts chunks in a 64-slot buffer. One writer empties it. When the buffer is full, readers wait, the container's pipe fills and its writes block. Memory stays bounded and nothing is dropped.

A reader ends its stream with an empty chunk. Chunks leave in the order they arrived, so when the writer sees it, everything before it has been written. "Written" means handed to the kernel, not synced: a power cut can still lose lines.

## Memory limits

The **kernel module** samples every 100 ms.

- **It keeps a `struct pid`, not a number.** The first version called `find_vpid()` from a timer. That looks the number up in the namespace of whatever process happens to be running. If that process was inside a container, the lookup could fail, and the module dropped the entry. In our test, two busy containers lost their limits within a second.
- **It counts the PID namespace.** The first version checked only the container's first process, so any child was free.
- **It uses a workqueue, not a timer.** A timer callback may not sleep, but the first version called `mmput()` there, which can. In process context a normal mutex works too.
- **It records why it killed.** The runtime asks, instead of treating every SIGKILL as a memory kill.

The module has limits of its own. Memory can pass the limit between two samples. Pages shared by several processes are counted once for each, and file cache is not counted. Every sample walks all processes on the machine.

**Cgroups** check each allocation, so they have none of these gaps. Use `--enforcer cgroup`, or leave the module out. If neither is available, a container is refused unless you pass `--enforcer none`.

Every container also gets a 512-process limit when cgroups are available.

## CPU priority

With cgroups, Linux divides CPU time between groups first and between processes second. A nice value on a process only counts within its own group, so `--nice` sets the group's weight as well.

`--cpus` is different: a cap, not a share. The group gets that much time in every 100 ms and then waits, even if the CPU is idle.

`cpu_hog` reports work done. The first version ran for a fixed time and we compared who finished first, which shows nothing about priority.

## What it does not do

- **No user namespace.** Root in a container is the host's root with eight capabilities left.
- **No image format.** A rootfs is a plain directory; there is nothing to download or build.
- **No outside network.** A container has loopback only, or the host's network with `--host-net`.

## Tests

`make unit` runs the log pipeline under ThreadSanitizer: 8 streams, 20,000 lines each, every line checked.

`make test` boots a stock Ubuntu 24.04 kernel in QEMU and runs `tests/integration.sh` as root. It covers isolation, `exec`, overlays, lifecycle, CPU caps, logging, both enforcers, a crashed supervisor and the kernel log. CI runs both.
