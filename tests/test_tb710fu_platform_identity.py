#!/usr/bin/env python3
"""Host tests for tools/tb710fu_platform_identity.py (per-device ADT identity)."""
from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import tb710fu_platform_identity as identity  # noqa: E402
from adt_set_defaults import enc_node  # noqa: E402
from check_adt_identity import read_nodes  # noqa: E402

SYNTHETIC_CHIP = 0x0123456789ABCDEF  # test vector only, never a real device ECID


def synthetic_adt() -> bytes:
    root = [
        ("name", b"device-tree\0"),
        ("model", b"Mac17,11\0"),
        ("compatible", b"K114cAP\0"),
    ]
    chosen = [
        ("name", b"chosen\0"),
        ("unique-chip-id", struct.pack("<Q", SYNTHETIC_CHIP)),
        ("chip-id", struct.pack("<I", 0x6050)),
        ("nvram-bank-size", struct.pack("<I", 8192)),
        ("nvram-proxy-data", b"old-chrp-bank"),
        ("syscfg-v2-data", bytes.fromhex("676643531800000018000000000002000000000000000000")),
    ]
    product = [
        ("name", b"product\0"),
        ("udid-version", struct.pack("<I", 0)),
        ("sub-product-type", b"Mac17,11\0"),
    ]
    return enc_node((root, [(chosen, []), (product, [])]))


class PlatformIdentityTests(unittest.TestCase):
    def test_derivation_is_deterministic_and_formatted(self):
        first = identity.derive_identity(SYNTHETIC_CHIP)
        second = identity.derive_identity(SYNTHETIC_CHIP)
        self.assertEqual(first, second)
        self.assertEqual(first.serial, "MLKTT83RRW")
        self.assertEqual(len(first.serial), 10)
        self.assertTrue(all(c in identity.SERIAL_ALPHABET for c in first.serial))
        self.assertEqual(first.mlb, "XR9VXV44CXWAP7F8M")
        self.assertEqual(len(first.mlb), 17)
        self.assertTrue(all(c in identity.MLB_ALPHABET for c in first.mlb))
        # Matches deriveBoardMac()/deriveMacFile() FNV-1a derivation and is LAA/unicast.
        self.assertEqual(first.mac, bytes.fromhex("62f82403ea7c"))
        self.assertEqual(first.mac[0] & 0x01, 0)
        self.assertEqual(first.mac[0] & 0x02, 0x02)

    def test_derivation_changes_with_chip_and_rejects_zero(self):
        other = identity.derive_identity(SYNTHETIC_CHIP + 1)
        self.assertNotEqual(other.serial, identity.derive_identity(SYNTHETIC_CHIP).serial)
        self.assertNotEqual(other.mlb, identity.derive_identity(SYNTHETIC_CHIP).mlb)
        self.assertNotEqual(other.mac, identity.derive_identity(SYNTHETIC_CHIP).mac)
        with self.assertRaises(ValueError):
            identity.derive_identity(0)

    def test_nvram_v3_layout_and_variables(self):
        ident = identity.derive_identity(SYNTHETIC_CHIP)
        bank = identity.build_nvram_v3(ident)
        self.assertEqual(len(bank), 0x10000)
        signature, size, generation, state, flags, version, reserved, system_size, common_raw = (
            struct.unpack_from("<IIIBBBBII", bank, 0)
        )
        self.assertEqual(signature, 0x4E565633)
        self.assertEqual(bank[:4], b"3VVN")
        self.assertEqual((size, generation, state, flags, version, reserved), (0x10000, 1, 0, 0, 1, 0))
        self.assertEqual(system_size + common_raw, size)
        self.assertEqual(system_size, 0x4000)
        self.assertEqual(common_raw, 0xC000)
        entries = identity.parse_nvram_v3(bank)
        self.assertEqual(entries[(identity.EFI_IDENTITY_GUID, "MLB")], ident.mlb.encode("ascii"))
        self.assertEqual(entries[(identity.EFI_IDENTITY_GUID, "ROM")], ident.mac)
        self.assertEqual(len(entries), 2)
        self.assertEqual(bank[24:26], struct.pack("<H", 0x55AA))
        self.assertEqual(bank[24 + 2], 0x7F)
        # Nothing follows the two variables except the 0xFF free tail.
        self.assertIn(b"\xff" * 4096, bank)

    def test_parse_rejects_corruption(self):
        ident = identity.derive_identity(SYNTHETIC_CHIP)
        bank = bytearray(identity.build_nvram_v3(ident))
        bad = bytearray(bank)
        bad[24 + 36 + 3] ^= 0x01  # flip a byte in MLB data
        with self.assertRaises(ValueError):
            identity.parse_nvram_v3(bytes(bad))
        with self.assertRaises(ValueError):
            identity.parse_nvram_v3(bytes(bank[:-1]))
        bad = bytearray(bank)
        bad[0] ^= 0xFF
        with self.assertRaises(ValueError):
            identity.parse_nvram_v3(bytes(bad))

    def test_apply_identity_publishes_all_properties_and_is_idempotent(self):
        updated = identity.apply_identity(synthetic_adt())
        self.assertEqual(identity.verify_identity(updated), [])
        root, children = read_nodes(updated)
        root_props = dict(root)
        chosen = dict(next(child[0] for child in children if dict(child[0])["name"].rstrip(b"\0") == b"chosen"))
        product = dict(next(child[0] for child in children if dict(child[0])["name"].rstrip(b"\0") == b"product"))
        expected = identity.derive_identity(SYNTHETIC_CHIP)
        self.assertEqual(root_props["serial-number"], expected.serial.encode() + b"\0")
        self.assertEqual(root_props["mlb-serial-number"], expected.mlb.encode() + b"\0")
        self.assertEqual(chosen["mac-address-wifi0"], expected.mac)
        self.assertEqual(struct.unpack("<I", chosen["nvram-bank-size"])[0], 65536)
        self.assertEqual(struct.unpack("<I", chosen["nvram-bank-count"])[0], 1)
        self.assertEqual(struct.unpack("<I", chosen["nvram-current-bank"])[0], 0)
        self.assertEqual(struct.unpack("<I", chosen["nvram-raw"])[0], 0)
        self.assertEqual(struct.unpack("<I", product["udid-version"])[0], 2)
        entries = identity.parse_nvram_v3(chosen["nvram-proxy-data"])
        self.assertEqual(entries[(identity.EFI_IDENTITY_GUID, "MLB")], expected.mlb.encode())
        self.assertEqual(entries[(identity.EFI_IDENTITY_GUID, "ROM")], expected.mac)
        self.assertEqual(identity.apply_identity(updated), updated)

    def test_apply_identity_refuses_to_rotate_chip_id(self):
        with self.assertRaises(ValueError):
            identity.apply_identity(synthetic_adt(), SYNTHETIC_CHIP + 1)

    def test_verify_reports_missing_identity(self):
        problems = identity.verify_identity(synthetic_adt())
        self.assertTrue(any("serial-number" in item for item in problems))
        self.assertTrue(any("NVV3" in item for item in problems))


if __name__ == "__main__":
    unittest.main()
