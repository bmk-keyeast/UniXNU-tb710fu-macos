# TB710FU locked bootloader (LTBox testkey) notes

This fork targets a TB710FU whose bootloader stays **locked**: ABL trusts the AOSP testkey
(`2597c218…`, the key LTBox signs `vbmeta_a` with), `fastboot flash` is refused, and partitions are
written from rooted Android or EDL. Upstream signs for an unlocked device; this records what changes.

## Slot b signing

Upstream `prepare.py` makes a standalone `vbmeta_b` with **Flags 2**. It holds only the `boot` and
`vendor_boot` hash descriptors, uses its own RSA4096 key, and has rollback 0. Here slot b is built the
way bmk-keyeast/UniXNU-tb710fu `scripts/sign-images.sh` does it:

- `vbmeta_b` is a copy of the device's `vbmeta_a`. Only the `vendor_boot` hash descriptor is
  recomputed, then it is re-signed with the testkey.
- `boot_b` gets a testkey hash footer at boot_a's rollback index (location 3), with boot_a's
  `com.android.build.boot.os_version` and `security_patch` properties.
- `dtbo`, `init_boot`, `vbmeta_system`, `pvmfw` and `recovery` are copied from slot a.

## Offline results (2026-12-23)

`tools/locked/avbverify.c` is AOSP libavb `avb_slot_verify`. It runs locked, trusts only the testkey,
and requests boot, dtbo, vendor_boot, init_boot and pvmfw. It is built as `avbverify.exe` by
`.github/workflows/locked-avbverify.yml`. The rollback floors used are 0, 1, 1780617600 and 1736035200.

The boot image is the upstream carrier format: v4, no ramdisk, gzip(BootShim + 3 MiB FD) plus the
DTB. It carries `limingerf/unixnu-tb710uefi` `Artifacts/SILICIUM_UEFI.fd` (`451fe545…`), repacked
with `tools/repack_handoff_boot.py`.

| Case | libavb | Partitions loaded |
|---|---|---|
| Stock slot a (control) | OK | all |
| Re-signed slot b (vbmeta_a chain + testkey) | OK; ABL os_version check passes from the footer (14 / 2025-01-05) | 5 of 5, all verified |
| Upstream profile, Flags 0 (testkey) | OK | **2 of 5** (boot, vendor_boot) |
| Upstream profile, Flags 2 (testkey) | OK | 5 of 5, unverified (whole partitions) |

Qualcomm ABL (`abl_a`) carries `AvbSlotVerify slot data error: num of loaded partitions %d,
requested %d`. The Flags 0 upstream profile therefore fails in ABL even though libavb returns OK.
Flags 2 gets past libavb by skipping verification. Whether this ABL accepts that while locked cannot
be tested offline. The re-signed chain is the path already proven on this device: a UniXNU boot on
2026-11-11 and the Linux slot b.

## Boot-loop / PMIC safety

A reset while USB-C is in host (OTG) mode can leave the PMIC with USB input blocked until the ADSP
charger firmware starts again (2026-11-15). In this ROM, Android starts it, and so does
macOS once ADSP comes up. Three things keep slot b from looping without an escape:

- Keep `boot_b` **not successful**. Upstream uses 0x7F (successful bit set, so ABL never falls back).
  Use 0x3F instead: ABL counts down 7 tries and then falls back to slot a.
- Set the UEFI menu default to Android, with a timeout. A macOS panic or reboot then ends up in
  slot a, where kShimC defaults to Android and Android re-initialises the ADSP.
- Never leave slot b active from Linux without re-arming it.
