<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/banner-dark.svg">
  <img src="docs/assets/banner-light.svg" width="100%" alt="MicroCrate: A tiny container runtime for Linux, written in C.">
</picture>

<br><br>

<img src="https://img.shields.io/badge/C-A8B9CC?style=flat-square&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/Linux_kernel_module-e08a1e?style=flat-square&logo=linux&logoColor=white" alt="Linux kernel module">
<img src="https://img.shields.io/badge/Namespaces-444c56?style=flat-square" alt="Namespaces">
<img src="https://img.shields.io/badge/POSIX_threads-444c56?style=flat-square" alt="POSIX threads">

</div>

## Watch it in under a minute

https://github.com/user-attachments/assets/e370f149-0529-4bd4-8e2b-19c0b6fc9da2

## What it does

Ever wondered what Docker does underneath? MicroCrate is a small version built from raw Linux system calls. It runs several isolated programs at once, saves their output and stops any that use too much memory.

<table>
  <tr>
    <td width="33%" valign="top"><h3>Isolation</h3>Each container gets its own process list, hostname and file system.</td>
    <td width="33%" valign="top"><h3>Memory limits</h3>A kernel module warns at the soft limit and kills at the hard limit.</td>
    <td width="33%" valign="top"><h3>Safe logging</h3>Output flows through a shared buffer, so nothing is lost at shutdown.</td>
  </tr>
</table>

## See it work

<table>
  <tr>
    <td width="50%"><img src="screenshots/engine_ps_output.jpeg" alt="Two containers running"><br><b>Two containers</b> running side by side</td>
    <td width="50%"><img src="screenshots/memory_limit_enforcement.jpeg" alt="Memory limit enforcement"><br><b>Memory limit</b> hit, container stopped</td>
  </tr>
  <tr>
    <td><img src="screenshots/scheduling_experiments.jpeg" alt="Scheduling experiment"><br><b>CPU sharing</b> with different priorities</td>
    <td><img src="screenshots/clean_teardown.jpeg" alt="Clean shutdown"><br><b>Clean shutdown</b>, no leftover processes</td>
  </tr>
</table>

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/flow-dark.svg">
  <img src="docs/assets/flow-light.svg" width="100%" alt="Command line to supervisor to containers and logs, watched by a kernel monitor">
</picture>

## Run it locally

You need a Linux machine or VM with kernel headers. It loads a kernel module as root, so **use a VM, not your main system**.

```bash
sudo apt install -y build-essential linux-headers-$(uname -r)
git clone https://github.com/Sumukh-2006/MicroCrate.git
cd MicroCrate/boilerplate
make all
sudo insmod monitor.ko
```

Then follow the [technical guide](docs/GUIDE.md) to set up a file system and start your first container. It also explains the design choices and scheduling experiments.

> **Scope:** a learning project. Containers share the host's network and use `chroot`, so don't run untrusted code in it.

## Who built it

**Surjo Sarkar** and [**Sumukh Shandilya**](https://github.com/Sumukh-2006), building on a [course starter project](project-guide.md).
