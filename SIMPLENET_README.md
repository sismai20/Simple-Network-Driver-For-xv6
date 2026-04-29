# Simple Network Driver for xv6/QEMU

This is the fully integrated xv6/QEMU version of the CS 461 simple network driver project.

## What Was Added

- `simplenet.c`: xv6 kernel driver module
- `simplenet.h`: driver structs, constants, and function declarations
- `sys_simplenet.c`: syscall wrapper
- `nettest.c`: xv6 user program
- Makefile changes to build the driver and include `_nettest` in `fs.img`
- syscall wiring in `syscall.h`, `syscall.c`, `user.h`, and `usys.S`
- startup call to `simplenetinit()` in `main.c`
- QEMU e1000 device wiring through `-device e1000`
- PCI config-space scanning, MMIO register setup, and e1000 descriptor rings

## What It Demonstrates

- xv6 kernel module structure
- syscall path from user space into kernel space
- spinlock-protected driver state
- TX ring for outgoing packets
- RX ring for incoming packets
- e1000 interrupt hook through `simplenetintr()`
- simple Ethernet, ARP, IPv4, and UDP frame construction
- packet validation and counters
- QEMU/xv6 shell demo through `nettest`

## Build

Use the plain `C` locale so xv6's Perl build scripts work reliably on macOS:

```bash
cd "/Users/daanishismail/Documents/New project/Simple-Network-Driver-For-xv6"
env LC_ALL=C LANG=C make clean
env LC_ALL=C LANG=C make
```

## Run in QEMU

```bash
env LC_ALL=C LANG=C make qemu-nox
```

Inside the xv6 shell:

```text
nettest
```

Expected output:

```text
simplenet xv6 self-test passed
```

To quit QEMU in `qemu-nox`, press:

```text
Ctrl-a x
```

## Honest Scope

This is integrated into xv6 and runs in QEMU with an emulated Intel e1000 NIC. The driver programs the NIC through PCI discovery, MMIO registers, and TX/RX descriptors. It also builds small ARP and UDP/IPv4 packets. It is still an educational driver, not a production network stack: it does not include sockets, TCP, DNS, routing, or a full reusable IP layer.
