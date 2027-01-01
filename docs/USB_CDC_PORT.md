# TB710FU USB CDC-ACM Console (`COM5`)

`package/Tb710fuUsbCdc/` provides a hardware-verified USB CDC-ACM diagnostic console and interactive shell (`VID:PID 1209:0001`, serial `TB710FUCDC001`, Windows `COM5`) over the SM8650 DWC3 controller (`tb710fu-cdc=1`).

## Hardware & Transport Facts

- **Controller**: DWC3 core `0x00a600000` (`dr_mode = "otg"`), SMMU stream ID `0x40`, eUSB2 PHY `0x088e3000`.
- **Protocol & Buffering**:
  - `CdcKernelTap` (`patches/xnu/core/` tap on `_cnputc` / `PE_kputc`) captures early kernel console text into a static 64 KiB lock-free ring buffer without duplicating `serial_putc_options`.
  - `CdcTransportGuard` fails closed unless device role, clocks/PHY, identity SMMU route, and aligned contiguous DMA are verified.
  - `GopDisplay` startup is sequenced after CDC streaming is armed so early boot output is never masked.
- **USB 3.0 OTG Coexistence**: `Tb710fuOtg` (`kern.tb710fu_otg_usb3=8` default, `tb710fu-otg-usb3=0` USB2 fallback) switches the Type-C port cleanly between 5 Gbps Host mode and `COM5` CDC device mode when an external device is attached/detached.

## Interactive Diagnostic Commands (`COM5`, 115200 8N1)

Common built-in commands: `help`, `disp`, `gpu`, `cpu`, `power`, `bl`, `input`, `wifi`, `bt`, `iris`, `cam`, `audio`, `frame`, `type <text>`, `ps`, `ioreg`, `ls`, `cat`, `stat`, `edl`, `reboot`.

## Collecting startup events

Match the USB identity above before opening a port. The firmware menu and
kernel enumerate separately. Port numbers are assigned by the host. Arm a
reader before the kernel appears, set DTR and feed the kernel byte stream to
`python3 -u tools/tb710fu_boot_events.py` on stdin. The parser is passive.
It reports fixed JSON labels and selected numeric error codes. It drops
paths, addresses and the source text. Each label appears at most once per
invocation. Use one stream per boot and retain only the event stream. The
parser keeps at most 2048 bytes of a partial line between reads, so a missing
label is inconclusive.

- `mountroot_called` records entry. `apfs_boot_shim` is much later, after
  Data and firmlinks. A reference to the APFS tools alone is not a mount error.
- `init_exec_begin` is an attempt. Check `signature_page_rejected`,
  `init_load_error` and `init_exec_panic` separately. Do not infer a PID 1
  errno from the code-signature validator's return value.
- The normal panic handling in core patch 0014 can drain CDC for 6 seconds
  before `panic_loop`. The message marks a terminal state. It does not
  identify the faulting function. Host receive timestamps include buffering.
- `root_notification_observed` comes from the lower-priority display thread
  after a 250 ms settle. A panic immediately after notification can hide it.
  Firmware radio readiness does not demonstrate association or SSH.

## Host Verification & Limits

```sh
python3 scripts/check_usb_cdc_protocol.py
python3 tools/test_tb710fu_boot_events.py
```

Compiles the CDC-ACM protocol, ring buffer, and `CdcTransportGuard` test suite with `-Wall -Wextra -Werror` and ASan/UBSan. Because the USB drain runs on a scheduled kernel worker, final panic lines after the scheduler halts may not flush over USB.
