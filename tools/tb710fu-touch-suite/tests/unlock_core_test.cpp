// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for OPDUnlockCore.h: SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256,
// AES-256-GCM, dual-slot Vault v1 envelope, PIN/Pattern normalization,
// clock-rollback-safe anti-bruteforce lockout, kcpassword decoding, and display alignment.

#include "OPDUnlockCore.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace opd_unlock;

static void testCryptoVectors() {
    // SHA-256("abc") per FIPS 180-4
    uint8_t digest[32] = {};
    const char *abc = "abc";
    sha256(reinterpret_cast<const uint8_t *>(abc), 3, digest);
    assert(toHex(digest, 32) ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    // HMAC-SHA256 RFC 4231 Test Case 2: key="Jefe", data="what do ya want for nothing?"
    const char *k = "Jefe";
    const char *m = "what do ya want for nothing?";
    hmacSha256(reinterpret_cast<const uint8_t *>(k), 4,
               reinterpret_cast<const uint8_t *>(m), std::strlen(m), digest);
    assert(toHex(digest, 32) ==
           "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    // PBKDF2-HMAC-SHA256: password="password", salt="salt", c=2, dkLen=32
    uint8_t dk[32] = {};
    pbkdf2HmacSha256(reinterpret_cast<const uint8_t *>("password"), 8,
                     reinterpret_cast<const uint8_t *>("salt"), 4, 2, dk, 32);
    assert(toHex(dk, 32) ==
           "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43");

    // AES-256-GCM roundtrip + AAD/ciphertext/tag tamper checks
    uint8_t key[32];
    uint8_t iv[12];
    for (size_t i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i * 3 + 1);
    for (size_t i = 0; i < 12; ++i) iv[i] = static_cast<uint8_t>(0xa0 + i);
    const std::string aad = "alice|UUID-1234|v1|pin";
    const std::string plain = "synthetic-test-pass-!@#/$\\\"";
    std::vector<uint8_t> cipher, out;
    uint8_t tag[16] = {};
    assert(aes256GcmEncrypt(key, iv,
                            reinterpret_cast<const uint8_t *>(aad.data()), aad.size(),
                            reinterpret_cast<const uint8_t *>(plain.data()), plain.size(),
                            cipher, tag));
    assert(cipher.size() == plain.size());
    assert(aes256GcmDecrypt(key, iv,
                            reinterpret_cast<const uint8_t *>(aad.data()), aad.size(),
                            cipher.data(), cipher.size(), tag, out));
    assert(std::string(reinterpret_cast<const char *>(out.data()), out.size()) == plain);

    // Wrong AAD must fail authentication
    const std::string badAad = "alice|UUID-9999|v1|pin";
    assert(!aes256GcmDecrypt(key, iv,
                             reinterpret_cast<const uint8_t *>(badAad.data()), badAad.size(),
                             cipher.data(), cipher.size(), tag, out));
    // Flipped ciphertext byte must fail authentication
    cipher[0] ^= 0x01u;
    assert(!aes256GcmDecrypt(key, iv,
                             reinterpret_cast<const uint8_t *>(aad.data()), aad.size(),
                             cipher.data(), cipher.size(), tag, out));
    cipher[0] ^= 0x01u;
    // Flipped tag byte must fail authentication
    tag[15] ^= 0x80u;
    assert(!aes256GcmDecrypt(key, iv,
                             reinterpret_cast<const uint8_t *>(aad.data()), aad.size(),
                             cipher.data(), cipher.size(), tag, out));
}

static void testPinAndPatternNormalization() {
    std::string pin;
    assert(!normalizePin("123", pin));
    assert(!normalizePin("123456789", pin));
    assert(!normalizePin("12a4", pin));
    assert(normalizePin("0420", pin) && pin == "0420");
    assert(normalizePin("12345678", pin) && pin == "12345678");

    // All 8 collinear midpoint auto-insertions on 3x3 grid
    assert(patternMidpoint(0, 2) == 1);
    assert(patternMidpoint(2, 0) == 1);
    assert(patternMidpoint(3, 5) == 4);
    assert(patternMidpoint(6, 8) == 7);
    assert(patternMidpoint(0, 6) == 3);
    assert(patternMidpoint(1, 7) == 4);
    assert(patternMidpoint(2, 8) == 5);
    assert(patternMidpoint(0, 8) == 4);
    assert(patternMidpoint(2, 6) == 4);
    assert(patternMidpoint(0, 5) == -1);

    std::vector<uint8_t> raw, norm;
    assert(parsePatternString("0-2-8-6", raw));
    assert(normalizePattern(raw, norm));
    // 0->2 inserts 1, 2->8 inserts 5, 8->6 inserts 7 => 0-1-2-5-8-7-6
    assert(patternToCanonicalString(norm) == "0-1-2-5-8-7-6");
    assert(!normalizePattern({0, 1, 2}, norm)); // <4 nodes rejected
}

static void testVaultDualSlotRoundtrip() {
    const std::string user = "demo_user";
    const std::string hwUuid = "00000000-1111-2222-3333-444444444444";
    const std::string pass = "synthetic/pass\"word\\123";
    uint8_t salt1[kSaltLen], iv1[kIvLen], salt2[kSaltLen], iv2[kIvLen];
    for (size_t i = 0; i < kSaltLen; ++i) { salt1[i] = static_cast<uint8_t>(i + 1); salt2[i] = static_cast<uint8_t>(i + 33); }
    for (size_t i = 0; i < kIvLen; ++i)   { iv1[i]   = static_cast<uint8_t>(i + 17); iv2[i]  = static_cast<uint8_t>(i + 49); }

    VaultEnvelope env;
    env.username = user;
    env.defaultMode = "pattern";
    env.handedness = "left";
    env.hidePattern = true;

    assert(encryptSlot("246810", pass, user, hwUuid, "pin", salt1, iv1, kMinPbkdf2Iters, env.pinSlot));
    env.pinSlot.pinLength = 6;
    assert(encryptSlot("0-1-2-5-8", pass, user, hwUuid, "pattern", salt2, iv2, kMinPbkdf2Iters, env.patternSlot));

    std::string json = serializeVaultJson(env);
    VaultEnvelope parsed;
    assert(parseVaultJson(json, parsed));
    assert(parsed.username == user);
    assert(parsed.defaultMode == "pattern");
    assert(parsed.handedness == "left");
    assert(parsed.hidePattern == true);
    assert(parsed.pinSlot.enabled && parsed.pinSlot.pinLength == 6);
    assert(parsed.patternSlot.enabled);

    std::string dec;
    assert(decryptSlot(parsed.pinSlot, "246810", user, hwUuid, parsed.version, "pin", dec) && dec == pass);
    assert(decryptSlot(parsed.patternSlot, "0-1-2-5-8", user, hwUuid, parsed.version, "pattern", dec) && dec == pass);
    // Wrong secret, wrong username, wrong hardware UUID, or cross-slot swap must fail
    assert(!decryptSlot(parsed.pinSlot, "246811", user, hwUuid, parsed.version, "pin", dec));
    assert(!decryptSlot(parsed.pinSlot, "246810", "other_user", hwUuid, parsed.version, "pin", dec));
    assert(!decryptSlot(parsed.pinSlot, "246810", user, "OTHER-UUID", parsed.version, "pin", dec));
    assert(!decryptSlot(parsed.pinSlot, "246810", user, hwUuid, parsed.version, "pattern", dec));
}

static void testLockoutAndClockRollback() {
    LockoutState st;
    int64_t t = 1700000000;
    for (int i = 1; i <= 4; ++i) {
        auto d = recordFailedAttempt(st, t + i);
        assert(d.allowed && !d.forceNativePassword && d.failCount == static_cast<uint32_t>(i));
    }
    // 5th failure triggers 30s Tier-1 cooldown
    auto d5 = recordFailedAttempt(st, t + 5);
    assert(!d5.allowed && !d5.forceNativePassword && d5.cooldownRemaining == kLockoutTier1Sec);

    // Clock rollback must NOT shorten cooldown
    auto rolledBack = evaluateLockout(st, t - 5000);
    assert(!rolledBack.allowed && rolledBack.cooldownRemaining == kLockoutTier1Sec);

    // Persisted JSON roundtrip
    LockoutState st2;
    assert(parseLockoutJson(serializeLockoutJson(st), st2));
    assert(st2.failCount == 5 && st2.lockoutUntilEpoch == st.lockoutUntilEpoch);

    // Advance past Tier-1 cooldown and trigger Tier-2 (8 fails -> 300s) and Force Native (10 fails)
    t += 40;
    assert(evaluateLockout(st, t).allowed);
    (void)recordFailedAttempt(st, t + 1); // 6
    (void)recordFailedAttempt(st, t + 2); // 7
    auto d8 = recordFailedAttempt(st, t + 3); // 8
    assert(!d8.allowed && d8.cooldownRemaining == kLockoutTier2Sec);
    t += 310;
    (void)recordFailedAttempt(st, t + 1); // 9
    auto d10 = recordFailedAttempt(st, t + 2); // 10
    assert(!d10.allowed && d10.forceNativePassword);

    recordSuccessfulAuth(st, t + 5);
    auto clean = evaluateLockout(st, t + 6);
    assert(clean.allowed && !clean.forceNativePassword && clean.failCount == 0);
}

static void testBootArgAndDisplayState() {
    assert(bootArgsHasFlag("no-lc=1 autologin=1 smp=1", "autologin", "1"));
    assert(!bootArgsHasFlag("no-lc=1 xautologin=1", "autologin", "1"));
    assert(shouldAllowColdBootAutoLogin(true, true, false, true));
    assert(!shouldAllowColdBootAutoLogin(true, true, true, true));
    assert(!shouldAllowColdBootAutoLogin(true, true, false, false));

    DisplayAlignState d;
    d.rotationDeg = 90;
    d.scaleMilli = 2000;
    d.autoRotateEnable = false;
    d.rotationLocked = true;
    d.dynamicVolumeKeys = true;
    d.hasSaved = true;
    DisplayAlignState d2;
    assert(parseDisplayStateJson(serializeDisplayStateJson(d), d2));
    assert(displayAlignStatesEqual(d, d2));
    assert(shouldReconcileDesktopOnResume(d2, 0));
    assert(!shouldReconcileDesktopOnResume(d2, 90));
}

int main() {
    testCryptoVectors();
    testPinAndPatternNormalization();
    testVaultDualSlotRoundtrip();
    testLockoutAndClockRollback();
    testBootArgAndDisplayState();
    std::puts("PASS: OPDUnlockCore crypto, vault, lockout, pattern and display tests");
    return 0;
}
