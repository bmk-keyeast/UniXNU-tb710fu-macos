#!/usr/bin/env python3
"""Publish a per-device Apple platform identity in the TB710FU boot ADT.

The working SM8750 ports (onepluspad-2pro-macos, legion-y700-gen4-macos and
piano-macos) sign in to an Apple Account, the App Store and iCloud only with a
complete per-device identity.  Their loaders publish, before XNU starts:

  * root   /serial-number      10 uppercase ASCII alphanumerics + NUL
  * root   /mlb-serial-number  17 uppercase ASCII alphanumerics + NUL
  * chosen /mac-address-wifi0  6-byte unicast, locally administered MAC
  * chosen /nvram-bank-size    65536 (a 64 KiB Apple Silicon V3 "NVV3" bank)
  * chosen /nvram-raw          <u32 0> (IONVRAMV3Handler requires it)
  * chosen /nvram-proxy-data   NVV3 bank carrying
                               4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:{MLB,ROM}
  * product /udid-version      2 (MobileGestalt derives UniqueDeviceID from
                               /chosen/{chip-id,unique-chip-id})
  * chosen /unique-chip-id     already emitted by the framework from the
                               per-device secret

The reduced UniXNU ADT for this port had none of the identity properties and
used an 8 KiB CHRP NVRAM proxy, whose GUIDs are lost on deserialisation, so
Apple's account services saw an incomplete device (com.apple.appleaccount
Code=403, ICLOUD_UNSUPPORTED_DEVICE).

Every value is derived deterministically from /chosen/unique-chip-id with
domain separation, so rebuilding the payload for the same device keeps the
same identity and never rotates Keychain, FairPlay or Apple Account state.
No real identifier is committed: the values exist only in the private payload
generated at build time.  The MAC uses the same FNV-1a derivation the board's
Ethernet and Wi-Fi fallbacks already use (deriveBoardMac / deriveMacFile).
"""
from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

from adt_set_defaults import enc_node
from check_adt_identity import name_of, read_nodes

SERIAL_LEN = 10
MLB_LEN = 17
# Apple's randomized 10-character serial alphabet (no vowels or look-alikes).
SERIAL_ALPHABET = "CDFGHJKLMNPQRTVWXY0123456789"
# Crockford Base32, the alphabet DRID v2 and the working ports use for MLB.
MLB_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"

NVRAM_BANK_SIZE = 0x10000
NVRAM_V3_SIGNATURE = 0x4E565633  # b"3VVN" in memory
NVRAM_V3_VERSION = 1
NVRAM_V3_SYSTEM_SIZE = 0x4000
NVRAM_V3_COMMON_SIZE = 0xC000
NVRAM_V3_HEADER_BYTES = 24
NVRAM_V3_VAR_HEADER_BYTES = 36
NVRAM_V3_VAR_DATA = 0x55AA
NVRAM_V3_VAR_ADDED = 0x7F
EFI_IDENTITY_GUID = bytes.fromhex("4D1EDE0538C74A6A9CC64BCCA8B38C14")
EFI_MLB_KEY = "4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:MLB"
EFI_ROM_KEY = "4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:ROM"


@dataclass(frozen=True)
class PlatformIdentity:
    chip_id: int
    serial: str
    mlb: str
    mac: bytes


def _token(seed: bytes, alphabet: str, length: int) -> str:
    out: list[str] = []
    limit = 256 - (256 % len(alphabet))
    counter = 0
    while len(out) < length:
        digest = hashlib.sha256(seed + struct.pack("<I", counter)).digest()
        counter += 1
        for byte in digest:
            if byte >= limit:
                continue
            out.append(alphabet[byte % len(alphabet)])
            if len(out) == length:
                break
    return "".join(out)


def derive_mac(chip_id: int) -> bytes:
    """Match deriveBoardMac() in Tb710fuWifiNet.cpp/Tb710fuEthernet.cpp and deriveMacFile()."""
    seed = 0x5442373130465700 ^ chip_id ^ 0x5749464930313130
    value = 0xCBF29CE484222325
    for index in range(8):
        value ^= (seed >> (8 * index)) & 0xFF
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    mac = bytearray((value >> (8 * index)) & 0xFF for index in range(6))
    mac[0] = (mac[0] & 0xFE) | 0x02  # unicast, locally administered
    return bytes(mac)


def derive_identity(chip_id: int) -> PlatformIdentity:
    if not 0 < chip_id < 1 << 64:
        raise ValueError("unique-chip-id must be a nonzero u64")
    base = b"tb710fu-platform-identity-v1" + struct.pack("<Q", chip_id)
    serial = _token(base + b"/serial", SERIAL_ALPHABET, SERIAL_LEN)
    mlb = _token(base + b"/mlb", MLB_ALPHABET, MLB_LEN)
    return PlatformIdentity(chip_id=chip_id, serial=serial, mlb=mlb, mac=derive_mac(chip_id))


def _v3_variable(name: str, value: bytes) -> bytes:
    name_bytes = name.encode("ascii") + b"\0"
    header = struct.pack(
        "<HBBIII",
        NVRAM_V3_VAR_DATA,
        NVRAM_V3_VAR_ADDED,
        0,
        0,
        len(name_bytes),
        len(value),
    )
    header += EFI_IDENTITY_GUID
    header += struct.pack("<I", zlib.crc32(value) & 0xFFFFFFFF)
    if len(header) != NVRAM_V3_VAR_HEADER_BYTES:
        raise AssertionError("bad NVV3 variable header size")
    return header + name_bytes + value


def build_nvram_v3(identity: PlatformIdentity) -> bytes:
    """Build the 64 KiB NVV3 bank with MLB and ROM under the EFI identity GUID."""
    bank = bytearray(b"\xff" * NVRAM_BANK_SIZE)
    struct.pack_into(
        "<IIIBBBBII",
        bank,
        0,
        NVRAM_V3_SIGNATURE,
        NVRAM_BANK_SIZE,
        1,  # generation
        0,  # state
        0,  # flags
        NVRAM_V3_VERSION,
        0,  # reserved1
        NVRAM_V3_SYSTEM_SIZE,
        NVRAM_V3_COMMON_SIZE,
    )
    variables = _v3_variable("MLB", identity.mlb.encode("ascii")) + _v3_variable("ROM", identity.mac)
    end = NVRAM_V3_HEADER_BYTES + len(variables)
    if end > NVRAM_V3_HEADER_BYTES + (NVRAM_V3_COMMON_SIZE - NVRAM_V3_HEADER_BYTES):
        raise AssertionError("NVV3 variables exceed the common region")
    bank[NVRAM_V3_HEADER_BYTES:end] = variables
    return bytes(bank)


def parse_nvram_v3(bank: bytes) -> dict[tuple[bytes, str], bytes]:
    """Validate a 64 KiB NVV3 bank and return {(guid, name): value}."""
    if len(bank) != NVRAM_BANK_SIZE:
        raise ValueError(f"NVV3 bank is {len(bank)} bytes, expected {NVRAM_BANK_SIZE}")
    signature, size, _gen, _state, _flags, version, _reserved, system_size, common_raw = (
        struct.unpack_from("<IIIBBBBII", bank, 0)
    )
    if signature != NVRAM_V3_SIGNATURE or size != NVRAM_BANK_SIZE or version != NVRAM_V3_VERSION:
        raise ValueError("bad NVV3 store header")
    if common_raw < NVRAM_V3_HEADER_BYTES or system_size > size or common_raw > size - system_size:
        raise ValueError("bad NVV3 region sizes")
    if system_size + common_raw != size:
        raise ValueError("NVV3 region sizes do not add up")
    entries: dict[tuple[bytes, str], bytes] = {}
    offset = NVRAM_V3_HEADER_BYTES
    while offset < size:
        if bank[offset] == 0xFF:
            if any(byte != 0xFF for byte in bank[offset:]):
                raise ValueError("NVV3 free area is not 0xFF filled")
            break
        if size - offset <= NVRAM_V3_VAR_HEADER_BYTES:
            raise ValueError("truncated NVV3 variable header")
        start_id, state, reserved, _attrs, name_size, data_size = struct.unpack_from("<HBBIII", bank, offset)
        if start_id != NVRAM_V3_VAR_DATA or state != NVRAM_V3_VAR_ADDED or reserved != 0:
            raise ValueError("bad NVV3 variable header")
        end = offset + NVRAM_V3_VAR_HEADER_BYTES
        if name_size < 2 or name_size > size - end or data_size > size - end - name_size:
            raise ValueError("NVV3 variable exceeds bank")
        name_raw = bank[end:end + name_size]
        if name_raw[-1] != 0 or 0 in name_raw[:-1]:
            raise ValueError("bad NVV3 variable name")
        name = name_raw[:-1].decode("ascii")
        value = bank[end + name_size:end + name_size + data_size]
        crc = struct.unpack_from("<I", bank, offset + 32)[0]
        if crc != (zlib.crc32(value) & 0xFFFFFFFF):
            raise ValueError(f"NVV3 CRC mismatch for {name}")
        guid = bytes(bank[offset + 16:offset + 32])
        entries[(guid, name)] = bytes(value)
        offset = end + name_size + data_size
    return entries


def _set_property(props, key: str, value: bytes) -> None:
    for index, (name, _current) in enumerate(props):
        if name == key:
            props[index] = (key, value)
            return
    props.append((key, value))


def _single_child(children, name: str):
    matches = [child for child in children if name_of(child) == name]
    if len(matches) != 1:
        raise ValueError(f"expected exactly one /{name} node, found {len(matches)}")
    return matches[0]


def apply_identity(blob: bytes, chip_id: int | None = None) -> bytes:
    """Return an ADT with the complete per-device platform identity published."""
    tree = read_nodes(blob)
    if enc_node(tree) != blob:
        raise ValueError("input ADT does not round-trip unchanged")
    root, children = tree
    chosen = _single_child(children, "chosen")
    product = _single_child(children, "product")

    chosen_props = dict(chosen[0])
    raw_ecid = chosen_props.get("unique-chip-id")
    if raw_ecid is not None and len(raw_ecid) == 8:
        adt_chip_id = struct.unpack("<Q", raw_ecid)[0]
    else:
        adt_chip_id = None
    if chip_id is None:
        if adt_chip_id is None:
            raise ValueError("ADT has no /chosen/unique-chip-id; pass --chip-id")
        chip_id = adt_chip_id
    elif adt_chip_id is not None and chip_id != adt_chip_id:
        raise ValueError(
            f"--chip-id {chip_id:#x} differs from /chosen/unique-chip-id {adt_chip_id:#x}; "
            "refusing to rotate the device identity"
        )

    identity = derive_identity(chip_id)
    bank = build_nvram_v3(identity)

    _set_property(root, "serial-number", identity.serial.encode("ascii") + b"\0")
    _set_property(root, "mlb-serial-number", identity.mlb.encode("ascii") + b"\0")
    _set_property(chosen[0], "unique-chip-id", struct.pack("<Q", chip_id))
    _set_property(chosen[0], "mac-address-wifi0", identity.mac)
    _set_property(chosen[0], "nvram-bank-size", struct.pack("<I", NVRAM_BANK_SIZE))
    _set_property(chosen[0], "nvram-bank-count", struct.pack("<I", 1))
    _set_property(chosen[0], "nvram-current-bank", struct.pack("<I", 0))
    _set_property(chosen[0], "nvram-raw", struct.pack("<I", 0))
    _set_property(chosen[0], "nvram-proxy-data", bank)
    _set_property(product[0], "udid-version", struct.pack("<I", 2))

    updated = enc_node(tree)
    if read_nodes(updated) != tree:
        raise ValueError("updated ADT failed readback")
    return updated


def verify_identity(blob: bytes) -> list[str]:
    """Return a list of identity problems (empty when complete and consistent)."""
    problems: list[str] = []
    tree = read_nodes(blob)
    root, children = tree
    root_props = dict(root)
    try:
        chosen = _single_child(children, "chosen")
        product = _single_child(children, "product")
    except ValueError as exc:
        return [str(exc)]
    chosen_props = dict(chosen[0])
    product_props = dict(product[0])

    ecid_raw = chosen_props.get("unique-chip-id")
    if ecid_raw is None or len(ecid_raw) != 8 or not any(ecid_raw):
        return ["/chosen/unique-chip-id missing or invalid"]
    chip_id = struct.unpack("<Q", ecid_raw)[0]
    expected = derive_identity(chip_id)

    serial_raw = root_props.get("serial-number")
    if serial_raw is None or not serial_raw.endswith(b"\0"):
        problems.append("root /serial-number missing or unterminated")
    elif not re.fullmatch(rb"[0-9A-Z]{10}\0", serial_raw):
        problems.append("root /serial-number is not 10 uppercase ASCII alphanumerics")
    elif serial_raw[:-1].decode() != expected.serial:
        problems.append("root /serial-number does not match the per-device derivation")

    mlb_raw = root_props.get("mlb-serial-number")
    if mlb_raw is None or not mlb_raw.endswith(b"\0"):
        problems.append("root /mlb-serial-number missing or unterminated")
    elif not re.fullmatch(rb"[0-9A-Z]{17}\0", mlb_raw):
        problems.append("root /mlb-serial-number is not 17 uppercase ASCII alphanumerics")
    elif mlb_raw[:-1].decode() != expected.mlb:
        problems.append("root /mlb-serial-number does not match the per-device derivation")

    mac = chosen_props.get("mac-address-wifi0")
    if mac is None or len(mac) != 6 or (mac[0] & 1) or not any(mac):
        problems.append("/chosen/mac-address-wifi0 missing or not a unicast MAC")
    elif bytes(mac) != expected.mac:
        problems.append("/chosen/mac-address-wifi0 does not match the per-device derivation")

    for key, expected_value in (("nvram-bank-size", NVRAM_BANK_SIZE), ("nvram-bank-count", 1),
                                ("nvram-current-bank", 0), ("nvram-raw", 0)):
        raw = chosen_props.get(key)
        if raw is None or len(raw) != 4 or struct.unpack("<I", raw)[0] != expected_value:
            problems.append(f"/chosen/{key} is not {expected_value}")
    proxy = chosen_props.get("nvram-proxy-data")
    if proxy is None:
        problems.append("/chosen/nvram-proxy-data missing")
    else:
        try:
            entries = parse_nvram_v3(bytes(proxy))
            if entries.get((EFI_IDENTITY_GUID, "MLB")) != expected.mlb.encode("ascii"):
                problems.append("NVV3 MLB variable missing or does not match the per-device derivation")
            if entries.get((EFI_IDENTITY_GUID, "ROM")) != expected.mac:
                problems.append("NVV3 ROM variable missing or does not match the per-device derivation")
        except ValueError as exc:
            problems.append(f"NVV3 NVRAM proxy invalid: {exc}")

    udid = product_props.get("udid-version")
    if udid is None or len(udid) != 4 or struct.unpack("<I", udid)[0] != 2:
        problems.append("/product/udid-version is not 2")
    return problems


def fingerprint(identity: PlatformIdentity) -> str:
    """Non-reversible digest safe to print in logs."""
    return hashlib.sha256(
        identity.serial.encode("ascii") + b"\0" + identity.mlb.encode("ascii") + b"\0" + identity.mac
    ).hexdigest()[:16]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--adt", type=Path, required=True, help="input kernel.macho.adt")
    parser.add_argument("--out", type=Path, required=True, help="output ADT with platform identity")
    parser.add_argument("--chip-id", default=None, help="override unique-chip-id (hex, only if ADT lacks it)")
    args = parser.parse_args()
    blob = args.adt.read_bytes()
    chip_id = int(args.chip_id, 0) if args.chip_id is not None else None
    updated = apply_identity(blob, chip_id)
    problems = verify_identity(updated)
    if problems:
        raise SystemExit("identity verification failed: " + "; ".join(problems))
    tree = read_nodes(updated)
    chosen = _single_child(tree[1], "chosen")
    identity = derive_identity(struct.unpack("<Q", dict(chosen[0])["unique-chip-id"])[0])
    args.out.write_bytes(updated)
    print(f"platform identity applied: {len(blob)} -> {len(updated)} bytes, "
          f"fingerprint={fingerprint(identity)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
