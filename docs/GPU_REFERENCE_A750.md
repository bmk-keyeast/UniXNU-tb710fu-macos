# Adreno 750v2 Hardware & NativeMetal Reference (SM8650 / TB710FU)

Verified hardware parameters for the TB710FU Adreno 750v2 (`Gen7.9.1`, `chipid = 0x43051401`) GPU stack.

## Hardware MMIO & Firmware

| Block | Base / Size | Notes |
| --- | --- | --- |
| `kgsl-3d0` (GPU) | `0x03d00000 / 0x40000` | `qcom,adreno-gpu-gen7-9-1`, 3 MiB GMEM (`0x2AC000` usable after VPC attr + CCU carveouts) |
| `cx_dbgc` / `rscc` / `cx_misc` | `0x03d61000 / 0x3000`, `0x03d50000 / 0x10000`, `0x03d9e000 / 0x2000` | Clock/reset & CX debug |
| `GMU` / `gmu_pdc` / `gmu_ao` | `0x03d68000 / 0x37000`, `0x0b280000 / 0x10000`, `0x03d40000 / 0x10000` | `qcom,gen7-gmu`, HFI DCVS up to 903 MHz |
| `kgsl-smmu` / `tcu` | `0x03da0000 / 0x40000`, `0x03de6000 / 0x40` | GPU Stage-1 SMMU |
| Firmware (`gen70900`) | `gmu_gen70900.bin` (78,588 B), `gen70900_sqe.fw` (85,364 B), `gen70900_zap.mbn` (12,088 B) | Loaded by `package/Tb710fuA750/` |

## Compiler and runtime verification

Use the same framework, Mesa sources, work and output paths for
`scripts/build-tb710fu-native-metal-v2.py` and
`scripts/check-tb710fu-native-metal-host.py`. On macOS the second script
verifies the production receipt, runs the Rust, C++ and ObjC++ tests, checks
three Python hash seeds and builds separate host libraries for AIR. A
missing external cffdump decoder is reported separately. PM4 emission and
compiler shim tests still run under ASan and UBSan.

Pass `--cffdump /absolute/path/to/cffdump` to the host script to decode
all ten synthetic command streams with Mesa. An explicit missing decoder
fails the check. Only the temporary test copy uses the PM4 fixture patch.
The 32-byte copy exercises `CP_MEMCPY` and a second, shorter copy exercises
`CP_MEM_TO_MEM`. A shader-only barrier and a barrier with a pending CP
write cover `CACHE_CLEAN` and `CACHE_FLUSH7`. The UBWC test requests GMEM
for its load/store pass without overriding the other tests or device policy.

The debug optimization applies only to `metal-plan`. The AIR function cache
clones the binning shader and its attempted flag together under the source
lock. The device-aware scheduled present policy remains unchanged.

## Driver Stack Architecture

- **Kernel (`package/Tb710fuA750/`)**: Direct-ring GMU/HFI/SMMU bring-up, single-ring fence/submission tunnel, coordinated thermal DCVS (`84–91°C` soft taper, 578 MHz floor), and `IOGLBundleName=AppleMetalOpenGLRenderer`.
- **Userland (`scripts/build-tb710fu-native-metal-v2.py`)**: Zero-Vulkan, zero-Turnip `UniXNU/NativeMetal` (`7b8620cbd28a257d87d67d1ce3298dd4ad7f8911`) + compiler-only Mesa NIR/IR3 (`85fda3b36405`) + the 45 patches through `0061` listed in `DEVICE_NATIVE_METAL_PATCHES`, packaged as `NGPUADD2` (`NativeAdrenoMetal.bundle`) with matching TrustCache.
- **Key Guardrails**: Never copy SM8550 `ShengGmu` sequences or K80/iOS26 panel constants; keep userland Metal strictly free of Vulkan/Turnip/m2v runtime dependencies.

## DCVS vote limits

The HFI count includes the off entry. The conservative table ends at level 4
(422 MHz), and the default stock table ends at 12 (903 MHz). Stock DVFS
requires BCL acknowledgement for votes above 4. Saver further caps votes at
8 (680 MHz). All requests, including diagnostic ones, pass through the same
thermal taper and cooling hysteresis. Invalid samples and the 93.5 °C
emergency threshold force level 1.

Run `tests/tb710fu-power-policy.cpp` for boundary cases. On hardware check
cold boot, sustained graphics, idle and resume in each power mode. Compare
GPU votes, frame times and fault counters. Keep thermal fault injection
and disabled-BCL scenarios in the host model.
