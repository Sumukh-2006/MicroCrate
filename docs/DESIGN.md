# Design

## The parts

| File | Job |
|---|---|
| `src/main.c` | Command line: sends one request, prints the reply |
| `src/supervisor.c` | Event loop, container records, start and stop |
| `src/container.c` | Everything that happens inside a new container before its program starts |
| `src/logpipe.c` | Moves output to disk: readers, bounded buffer, writer |
| `src/limits.c` | Talks to the kernel module and to cgroups |
| `kernel/microcrate_monitor.c` | Samples memory and kills containers over their limit |

## Starting a container

1. The supervisor makes the pipes, log file and cgroup.
2. `clone3` creates the container's first process, already inside its cgroup and in new PID, mount, hostname, IPC and network namespaces.
3. That process waits on a pipe, the gate. The supervisor registers it with the kernel module, then opens the gate. No program runs before its limits exist.
4. It closes every inherited file, makes its mounts private, switches root with `pivot_root`, mounts `/proc` and a minimal `/dev`, and drops most capabilities.
5. It starts the program as a child and stays behind as a small init.
6. A second pipe reports failure. Every setup step sends its name and error through it; a successful `exec` closes it silently. So `start` can say "no such file" instead of claiming success.

The supervisor has threads, so the new process may have been copied while another thread held a lock, such as the one inside `malloc`. Until `exec`, it uses only system calls and memory prepared beforehand.

**Why the init?** PID 1 in a namespace ignores any signal it has no handler for. When the program itself was PID 1, `stop` sent a SIGTERM that did nothing unless the program handled it, and ended in SIGKILL. The init forwards signals and also reaps orphans.

## The event loop

One thread waits in `epoll` for clients, signals (through `signalfd`) and finished logs. Only this thread touches container records, so they need no lock.

The first version locked a mutex inside its SIGCHLD handler. If the signal arrived while the same thread held that mutex, the supervisor would wait for itself forever. We found this by reading the code and did not reproduce it. With `signalfd`, a signal is read like any other input and the problem cannot arise.

Nothing in the loop sleeps. A stop records a deadline, which becomes the `epoll` timeout. A waiting `run` is just a saved connection. The one short wait is during start, until `exec` succeeds or fails.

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

`cpu_hog` reports work done. The first version ran for a fixed time and we compared who finished first, which shows nothing about priority.

## What it does not do

- **No user namespace.** Root in a container is the host's root with eight capabilities left.
- **No system call filter.** A kernel bug is reachable from inside.
- **No image layers.** Each running container needs its own root directory.
- **No outside network.** A container has loopback only, or the host's network with `--host-net`.

## Tests

`make unit` runs the log pipeline under ThreadSanitizer: 8 streams, 20,000 lines each, every line checked.

`make test` boots a stock Ubuntu 24.04 kernel in QEMU and runs `tests/integration.sh` as root. It covers isolation, lifecycle, logging, both enforcers, a crashed supervisor and the kernel log. CI runs both.
