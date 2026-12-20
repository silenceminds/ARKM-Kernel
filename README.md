# ARKM Kernel

[![Architecture](https://img.shields.io/badge/arch-x86__64-blue.svg)](#architecture)
[![Boot](https://img.shields.io/badge/boot-UEFI--Only%20%7C%20Multiboot2-informational.svg)](#architecture)
[![ARKM Kernel CI](https://github.com/silenceminds/ARKM-Kernel/actions/workflows/ci.yml/badge.svg)](https://github.com/silenceminds/ARKM-Kernel/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](./LICENSE)

A 64-bit (`x86_64`) C and x86-64 assembly language kernel and runtime. Provides UEFI Multiboot2 boot (patched GRUB 2.14 `x86_64-efi` + OVMF), SMP core detection and activation, execution of Ring 3 ELF files and has storage, network and USB HID, plus graphics device drivers.

[![ARKM Kernel Video Demo](https://img.youtube.com/vi/sQ-p2lf3CV0/maxresdefault.jpg)](https://www.youtube.com/watch?v=sQ-p2lf3CV0 "Watch ARKM Kernel on YouTube")

Video demo: [https://www.youtube.com/watch?v=sQ-p2lf3CV0](https://www.youtube.com/watch?v=sQ-p2lf3CV0)

---

## Repository layout

```text
arkm-kernel/
├── arch/x86_64/                  # Low-level x86_64 entry, tables, CPU & SMP bring-up
│   ├── boot.S                    # Multiboot2 header (efi64_start), paging, long mode, AP trampoline
│   ├── gdt.s                     # GDT load & segment flush
│   ├── idt.s                     # IDT load and IRQ/exception/syscall stubs (SMAP clac)
│   ├── linker.ld                 # Kernel ELF linker script (1 MiB load base)
│   └── cpu.c                     # LAPIC, IOAPIC, TSC, SMP INIT/SIPI, exception & AP entry
├── include/arkm/
│   └── kernel.h                  # Shared kernel types, macros, externs, and prototypes
├── init/
│   └── main.c                    # kernel_main, boot initialization sequence, Ring 3 entry
├── kernel/
│   ├── core.c                    # Core kernel services and cross-subsystem helpers
│   ├── globals.c                 # Shared kernel state definitions
│   ├── resource_mgr.c            # Process resource accounting (PID/generation identity)
│   ├── sync.c                    # Spinlocks, mutexes, semaphores, futexes, memory/string helpers
│   └── syscall.c                 # int 0x80 syscall handler, ELF loader, IPC, service manager
├── mm/
│   └── memory.c                  # PMM, VMM, page tables, kmalloc/kfree heap, swap & CoW
├── sched/
│   └── scheduler.c               # AMP hybrid scheduler, timer tick, task rebalance & dispatch
├── security/
│   └── aegis.c                   # SMAP/SMEP/NX setup, Ring 3 pointer validation, capabilities
├── drivers/
│   ├── bus/
│   │   ├── acpi.c                # ACPI RSDP/RSDT/MADT/MCFG/FADT parsing & S3 power state
│   │   └── pci.c                 # PCIe ECAM discovery, BAR mapping, MSI, DMAR/IVRS IOMMU
│   ├── input/
│   │   └── hid.c                 # i8042 PS/2 keyboard/mouse fallback
│   ├── net/
│   │   └── e1000.c               # Intel E1000 NIC driver
│   ├── storage/
│   │   └── block.c               # AHCI/SATA, ATA, PCIe NVMe drivers, and sector cache
│   ├── usb/
│   │   └── xhci.c                # USB xHCI controller and HID keyboard/mouse enumeration
│   └── video/
│       └── framebuffer.c         # GOP/VBE framebuffer, GPU 2M mapping, font & pixel drawing
├── fs/
│   ├── vfs.c                     # FAT32 VFS and file descriptor table
│   └── luna.c                    # LunaFS (LUNA.VOL), superblock, inodes, events, self-test
├── net/
│   └── netstack.c                # Ethernet, ARP, IPv4, ICMP, UDP, TCP, DHCP, IPv6 SLAAC/DAD, sockets
├── ui/
│   └── compositor.c              # Split-screen console, window manager, system dashboard, CLI
├── hal/
│   └── qemu_hal.c                # QEMU hardware abstraction layer and serial diagnostics
├── userspace/                    # Ring 3 user-space programs and linker scripts
│   ├── app.c                     # VYOM 9-module test suite (APP.ELF)
│   ├── daemon.c                  # Ring 3 IPC supervisor daemon (DAEMON.ELF)
│   ├── webserver.c               # Multi-worker Ring 3 HTTP server (WEB.ELF)
│   ├── web.c                     # Single-connection Ring 3 HTTP server
│   ├── lib.c                     # Minimal user-space libc stubs
│   ├── app.ld / app_linker.ld    # Ring 3 ELF linker scripts
│   └── dockerapp.c               # Ring 3 container workload (DOCKER.ELF)
├── docker/                       # Native in-kernel Docker engine
│   ├── docker_core.c             # PMM buffers, SHA-256, tar codec, RAM rootfs, LunaFS bundles
│   ├── docker_image.c            # docker save load/import, Dockerfile build, layers, commit, rmi
│   └── docker.c                  # container lifecycle, ELF launch, ARKM-X namespaces, CLI & self-test
├── firmware/ovmf/                # OVMF_CODE.fd and OVMF_VARS_TEMPLATE.fd
├── iso/                          # UEFI ISO staging (GRUB 2.14 BOOTX64.EFI + grub.cfg)
├── tests/
│   └── qemu_smoke_test.sh        # Headless QEMU UEFI boot smoke test (used in CI)
├── build.sh                      # Modular build, symbol/gate checks, and ISO packaging
└── run-arkm-uefi-only-qemu.sh    # Interactive QEMU Q35 + OVMF launcher
```

---

## Architecture

- **Boot (`arch/x86_64/boot.S`, `idt.s`, `gdt.s`)**: Multiboot2 magic number (`0xE85250D6`), `efi64_start`, CPUID, 4-level page table (including high mappings for LAPIC `0xfee00000`, graphics and PCI ECAM), long mode, and AP jump code. Interrupt and exception stubs are in `idt.s`.
- **Memory and security (`mm/memory.c`, `security/aegis.c`)**: Physical memory management, 4-level virtual memory, kernel heap (with canary protection), TSS and SMAP/SMEP/NX, and Ring 3 syscall pointer checking.
- **SMP and scheduler (`arch/x86_64/cpu.c`, `sched/scheduler.c`)**: Core detection using ACPI, and INIT/SIPI-based AP initialisation (locally tested for up to 12 vCPUs and 4 in GitHub Actions TCG CI). Runs in `AMP_MODE_HYBRID` scheduler mode.
- **Storage and filesystems (`drivers/storage/block.c`, `fs/vfs.c`, `fs/luna.c`)**: AHCI/SATA and PCIe NVMe block devices; FAT32 VFS for loading Ring 3 ELFs (`APP.ELF`, `DAEMON.ELF`, `WEB.ELF`, `DOCKER.ELF`) and LunaFS (`LUNA.VOL`).
- **Devices and network (`drivers/`, `net/netstack.c`)**: PCIe ECAM, IOMMU, USB xHCI HID (`usb-kbd`, `usb-mouse`) using `i8042` for alternate input, Intel `e1000` network interface card, IPv4/IPv6 (SLAAC and DAD), TCP and BSD socket system calls.
- **Graphics (`drivers/video/framebuffer.c`, `ui/compositor.c`)**: `1280x720` GOP graphics device, along with console and dashboard.
- **Docker engine (`docker/`, `userspace/dockerapp.c`)**: Native in-kernel Docker-compatible engine. Imports `docker save` tar archives (manifest + config JSON + layered tars, whiteouts, directories, symlinks), builds images from a Dockerfile subset (`FROM`, `COPY`, `ADD`, `RUN` mkdir/write/append/remove/copy, `ENV`, `LABEL`, `WORKDIR`, `EXPOSE`, `CMD`, `ENTRYPOINT`), persists each image as a SHA-256-addressed LunaFS bundle (`/system/docker/<id>.dkr`), and reloads bundles at boot. Containers get a RAM rootfs, an ARKM-X namespace, a per-container page limit, and a real Ring 3 process launched from the container rootfs through the `int 0x80` gate on the Ring 3 AP pool; lifecycle covers create/start/stop/kill/rm/exec/commit/tag/rmi/inspect/logs/ps/images/info.

### Docker engine

The Docker engine is built into the kernel and driven from the ARKM console with the `DOCKER` command (serial log tag `[DOCKER]`). It uses no Linux kernel, libc or foreign runtime: images, layers and containers are handled by ARKM's own code on top of the PMM, LunaFS and the Ring 3 ELF runtime.

```text
DOCKER help | version | info | images | ps [-a]
DOCKER load <file>
DOCKER build [-t tag] [-f Dockerfile] [context]
DOCKER create [--name N] <image> [cmd]
DOCKER start|stop|kill <container>
DOCKER run [--name N] <image> [cmd]
DOCKER rm [-f] <container> | inspect <obj> | logs <container>
DOCKER exec <container> <ls|cat|env|pwd|cmd|write|rm|mkdir> ...
DOCKER commit <container> <tag> | tag <image> <tag> | rmi <image>
```

At boot `docker_init()` scans `/system/docker` on LunaFS and restores persisted images. The boot self-test then round-trips the full pipeline before `sti`: builds a two-layer archive containing `DOCKER.ELF`, writes a Docker config JSON and `manifest.json`, imports the `docker save` stream, persists and reloads the LunaFS bundle, verifies whiteout removal and merged rootfs contents, re-checks the parsed config, creates container `self-test`, launches it in Ring 3, and waits for its `SYS_EXIT(0)` exit code.

---

## Quick Start

### Prerequisites
On MSYS2 (UCRT64), Linux or WSL, install:
- Compiler toolchain (`clang`, `ld.lld`) for `x86_64-unknown-elf`
- `nm`, `od`, `dd`, `tr`
- `mtools` (`mformat`, `mcopy`, `mdir`)
- `xorriso`
- `qemu-system-x86_64` with OVMF (`firmware/ovmf/OVMF_CODE.fd` and `firmware/ovmf/OVMF_VARS_TEMPLATE.fd`)

### 1. Kernel, Ring 3 applications and UEFI ISO compilation
```bash
UPDATE_RUNTIME_DISK=1 ./build.sh
```
`build.sh` assembles the Ring 3 ELF files (including `DOCKER.ELF`). It then compiles each kernel component (enforcing `-Wall -Wextra -Werror`), confirms that mandatory symbols exist and that interrupt stubs are owned by the correct components. Where `UPDATE_RUNTIME_DISK=1` is defined, it then builds/updates `hdd.img` and `swap.img`. Finally, it generates `arkm-uefi-only-test.iso` which contains an EFI-only El Torito table of contents.

By default, `build.sh` uses the built-in `iso/EFI/BOOT/BOOTX64.EFI` UEFI loader.
Typical parameters include:

- `UPDATE_RUNTIME_DISK=0` (default) Prevents overwrite of `hdd.img` and `swap.img`.
- `SMP_CPUS=1` For single CPU testing.
- `QEMU_PROFILE=legacy` Uses the E1000-only device profile.
- `OVMF_CODE=/path/to/code.fd OVMF_VARS=/path/to/vars.fd` To specify alternative OVMF firmware files.

### 2. QEMU (UEFI only) execution
```bash
./run-arkm-uefi-only-qemu.sh
```
Verifies the EFI El Torito table of contents. Makes a temporary copy of `hdd.img` (`hdd-uefi-test.img`). Generates a temporary `OVMF_VARS` file. Invokes `qemu-system-x86_64` with the following options: `q35` machine type, `512MiB` memory, `12` SMP virtual CPUs, `1280x720` StdVGA display, `e1000` network interface (with port forwarding `hostfwd=tcp::8080-:80`), `qemu-xhci` USB HID and `-monitor stdio`.
Typical parameters include:

- `QEMU_ACCEL=whpx|kvm|hvf|tcg,thread=multi|auto` (Default is `tcg,thread=multi`)
- `RAM_MB=512`, `SMP_CPUS=12`
- `RESET_OVMF_VARS=1` Causes erasure of the temporary UEFI variables.

---

## QEMU testing

### Automated headless test
```bash
./tests/qemu_smoke_test.sh
```
Unattended boot of `arkm-uefi-only-test.iso`. Monitors serial output for:
- `ARKM-GRUB-DIAG: configuration loaded`
- `[BOOT-TRACE] EFI64 entry reached`
- `[UEFI] ExitBootServices PASS`
- `[BOOT-TRACE] kernel_main entered`
- `[SMP] final online/discovered=<N>/<N>`
- `[DOCKER] init` and the `[DOCKER]` image import/persist/reload, container create/start/exit markers
- `[DOCKER] self-test PASS` (import → persist → reload → rootfs/whiteout check → Ring 3 container exit 0)

### Manual test (`./run-arkm-uefi-only-qemu.sh`)
1. Display and monitoring: The QEMU window shows the `1280x720` console and dashboard. A terminal session provides access to the QEMU HMP (hypervisor monitor) for viewing information such as CPU, register and PCI details. Type `quit` to exit.
2. Logging: `arkm_uefi_serial`, `arkm_boot_timing`, `arkm_uefi_debug`, `arkm_uefi_qemu` and `arkm_uefi_host` logs are generated for every execution, with a timestamp in the filename.
3. Ring 3 VYOM testing (`APP.ELF`): Press `1`-`9` to execute the 9 test modules (Aegis pointer validation, memory protection, inter-process communication (IPC) testing, Ring 3 `cli` interrupt, recovery loop, stack overflow, storage non-aligned data testing, Ring 3 UI rendering and E1000 broadcast data packet). Press `~` to save data to storage. `ESC` exits Ring 3.
4. Ring 3 WEB server (`WEB.ELF`): With QEMU executing, test host port forwarding:
   ```bash
   curl http://localhost:8080
   ```

---

## License

This work is distributed under the GNU General Public License v3.0. Full terms are presented in [LICENSE](./LICENSE).
