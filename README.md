<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/banner-dark.svg">
  <img src="docs/assets/banner-light.svg" width="100%" alt="MicroCrate: A tiny container runtime for Linux, written in C.">
</picture>

<br><br>

<img src="https://img.shields.io/badge/C-A8B9CC?style=flat-square&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/Linux_kernel_module-e08a1e?style=flat-square&logo=linux&logoColor=white" alt="Linux kernel module">
<img src="https://img.shields.io/badge/Namespaces-444c56?style=flat-square" alt="Namespaces">
<img src="https://img.shields.io/badge/cgroups_v2-444c56?style=flat-square" alt="cgroups v2">
<img src="https://img.shields.io/badge/seccomp-444c56?style=flat-square" alt="seccomp">
<img src="https://img.shields.io/badge/POSIX_threads-444c56?style=flat-square" alt="POSIX threads">

<br><br>

**[Try it in your browser](https://microcrate.vercel.app/)**

</div>

## Watch how it works

https://github.com/user-attachments/assets/5d107193-100f-4eab-a8f5-a59a8417056c

## Try it in your browser

<a href="https://microcrate.vercel.app/"><img src="docs/assets/site.webp" width="100%" alt="The MicroCrate website: a box to name a crate, beside a drawing of the running container and its two processes"></a>

[**microcrate.vercel.app**](https://microcrate.vercel.app/) runs a real Linux machine in the page, with MicroCrate and its kernel module on it. Nothing to install.

- Seal a program in a container and see what it sees
- Try five ways to break out
- Fill it with memory until the kernel module stops it
- Use a shell on the machine, or take the guided tour

The machine is Linux 6.12 for 32-bit x86, running in the [v86](https://github.com/copy/v86) emulator. All 72 tests pass on it too. `web/build.sh` builds everything from source with Docker.

## What it does

Ever wondered what Docker does underneath? MicroCrate is a small version built from raw Linux system calls. It runs several isolated programs at once, saves their output and stops any that use too much memory.

<table>
  <tr>
    <td width="33%" valign="top"><h3>Isolation</h3>Each container gets its own processes, hostname, network and file system, only a few of root's powers and a filtered set of system calls.</td>
    <td width="33%" valign="top"><h3>Memory limits</h3>A kernel module watches the whole container: it warns at the soft limit and kills at the hard limit. Cgroups can do it instead.</td>
    <td width="33%" valign="top"><h3>Safe logging</h3>Output flows through a bounded buffer to disk. A slow disk slows the program down instead of losing lines.</td>
  </tr>
</table>

| Command | What it does |
|---|---|
| `start`, `run` | Start a container in the background, or wait for it to finish |
| `exec` | Run another program inside a running container |
| `ps`, `logs`, `stop` | List containers, read their output, stop them |
| `--overlay` | Let containers share one file system, each with private changes |
| `--cpus 0.5` | Cap CPU time. `--nice` sets priority instead |
| `--soft-mib`, `--hard-mib` | Set the memory limits |

## See it work

Two child processes, each under the limit alone. Together they pass it, and the kernel module stops the whole container. This is real output, with a few columns left out.

<img src="docs/assets/terminal.svg" width="100%" alt="Two children together pass a 40 MiB limit and their container is stopped, while two other containers keep running">

## Measured

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/measured-dark.svg">
  <img src="docs/assets/measured-light.svg" width="100%" alt="CPU share follows Linux's weights. The module notices late, by up to 5.3 MiB; cgroups do not.">
</picture>

A checker that samples always notices late, which is why real runtimes use cgroups. MicroCrate has both, so you can compare them with `make bench`. Measured in an emulated 2-CPU virtual machine: CPU is the average of two runs, memory the worst of three.

## What testing changed

The first version looked finished. Running it in a virtual machine and trying to break it showed otherwise:

| Tried | First version | Now |
|---|---|---|
| Keeping the CPU busy | Memory limits stopped working within a second | Still enforced |
| Splitting memory between child processes | Not counted | Whole container counted |
| Looking for a container's mounts on the host | Visible | Private |
| Listing the files a container inherits | Supervisor's socket and the kernel device | Only input, output and errors |
| Using `ps` while `run` is waiting | Hangs | Answers |
| Starting a program that doesn't exist | Reports success | Reports the error |

[DESIGN.md](docs/DESIGN.md) explains why each happened and how it was fixed.

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/flow-dark.svg">
  <img src="docs/assets/flow-light.svg" width="100%" alt="Command line to supervisor to containers and logs, with memory limits from the kernel module or cgroups">
</picture>

## Run the tests

With Docker installed, on Linux or a Mac:

```bash
git clone https://github.com/Sumukh-2006/MicroCrate.git
cd MicroCrate
make test
```

This builds everything, starts a throwaway virtual machine with a real Ubuntu kernel, loads the module and runs all 72 tests inside. Your own system is never touched.

## Use it

You need a Linux VM with kernel headers. It loads a kernel module as root, so **don't use your main system**.

```bash
sudo apt install -y build-essential linux-headers-$(uname -r) busybox-static
make
sudo insmod kernel/microcrate_monitor.ko
sudo build/microcrate supervisor &

mkdir -p box/bin && cp /bin/busybox box/bin/sh
sudo build/microcrate run hello ./box /bin/sh -- -c 'echo hello from $$'
sudo build/microcrate ps

# Two containers from one file system, and a look inside the first
sudo build/microcrate start one ./box /bin/sh --overlay -- -c 'echo hi > /note; while :; do :; done'
sudo build/microcrate start two ./box /bin/sh --overlay --cpus 0.5 -- -c 'while :; do :; done'
sudo build/microcrate exec one /bin/sh -- -c 'read x < /note; echo $x'
sudo build/microcrate stop one; sudo build/microcrate stop two
```

> **Scope:** a learning project. Root inside a container is still root on the host, with fewer powers. Don't run untrusted code in it.

## Background

Built by [**Sumukh Shandilya**](https://github.com/Sumukh-2006), starting from a [course brief and starter files](docs/course-brief.md). The [original report](docs/course-report.md) is kept as submitted.
