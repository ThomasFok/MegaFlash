# Uthernet II emulation

MegaFlash answers `$C0C4`–`$C0C7` as a W5100, the same window a Uthernet II uses. `$C0C0`–`$C0C3` stay the MegaFlash command registers. `$C0C8` is only a stage marker. `$C0C9`–`$C0CF` are left alone.

The 6502 sees the Wiznet common registers, four sockets, and the 8 KiB TX/RX memory. The Pico 2 W carries the packets on its WiFi station interface through lwIP. The bus core runs the register file from SRAM. Core 0 runs lwIP.

This is the emulation at MegaFlash commit `938cf29`, wired into this tree without the fork's network-pump layer. Sockets are opened here. While TFTP, NTP, or Test WiFi is running and socket 0 is not in MACRAW, station frames stay with lwIP. With MACRAW open, the Apple gets those frames.

## What the Apple can open

| `Sn_MR` protocol | Behaviour |
|---|---|
| MACRAW (`0x04`), socket 0 | Raw Ethernet. The path ip65, Contiki, and ADTPro use. The bus core queues a transmit without taking the lwIP lock. |
| TCP | OPEN, CONNECT, LISTEN, SEND, RECV, DISCON, CLOSE. `Sn_CR` stays set until core 0 accepts the command. A listener does not get `tcp_recv` / `tcp_err` (lwIP asserts on a LISTEN pcb). |
| UDP | Datagrams with the W5100 8-byte header. |
| IPRAW | Raw IP using `Sn_PROTO`. |

`Sn_IR` is write-1-to-clear. PPPoE, `SEND_MAC`, and the W5100 interrupt pin are not implemented.

Core 0 services sockets, polls CYW43, then services sockets again. An OPEN or LISTEN that arrives during the Wi-Fi poll is finished before the 6502 reads `Sn_SR`. Apple reset sets a flag; the next core-0 poll drops the pcbs that belong to the previous command epoch.

`TCP_WND` is 8192 so a TCP peer cannot advertise more than one W5100 socket buffer. `SO_REUSE` lets two sockets bind the same local port.

## RAM disk

`RAMDISK_SIZE` is 320 KiB. It was 400 KiB. The W5100 image is 32 KiB and the MACRAW transmit queue is 16 frames, and those share the same SRAM as the RAM disk and the lwIP heap.

## Files

| File | Role |
|---|---|
| `pico/u2/w5100_regs.h` | Register offsets and socket commands. |
| `pico/u2/uthernet2.c` | Register file and `$C0C4`–`$C0C7` access. Bus core, SRAM. |
| `pico/u2/uthernet2_net.cpp` | lwIP sockets and MACRAW TX/RX. Core 0. |
| `pico/u2/u2_busram.h` | Puts the bus-core call tree in SRAM. |
| `pico/u2/u2_monitor.c` | UART trace. Stubs unless the build is Debug. |
| `pico/u2/u2_busaudit.c` | Bus-pipeline audit. Empty unless `-DU2_BUS_AUDIT=1`. |
| `pico/busloop.c` | Decodes `$C0C4`–`$C0C7` and publishes that chunk as one word. |
| `pico/main.c` | `U2_Init()`. Core 0 polls while idle, and waits to start NTP while the window was used in the last 60 seconds. |
| `pico/udptask.cpp` | Wi-Fi connect and the retry delay keep servicing sockets. |
| `pico/tools/check_bus_ram.py` | Optional check that the bus-core call tree is not in flash. |

## Build

Same Pico 2 W firmware as the rest of MegaFlash (`./cmakeall.sh`, then `make` in `pico2_release`).

`-DU2_BUS_AUDIT=1` builds the measurement image. It wraps `abort` and `panic` and prints on UART0. A normal Release build leaves the flag at 0.

## Trying it

Use a program that already works on a real Uthernet II: ADTPro Ethernet, ip65, or Contiki. The card does not need a slot-select pin. The Apple reaches it at `$C0C4`–`$C0C7`.
