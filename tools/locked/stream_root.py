#!/usr/bin/env python3
"""Stream the encrypted CI root image into the tablet's unixnu partition.

Nothing lands on the PC disk: one entry of the GitHub artifact zip is read with HTTP
Range requests (the artifact is uploaded with compression-level 0, so the entry is
stored), decrypted by OpenSSL, hashed on the way and written with `dd` over
`adb exec-in` as root.  Afterwards the device hashes the written bytes again and both
digests must equal the plaintext SHA-256 the CI recorded before encrypting.

usage: stream_root.py RUN_ID --key KEYFILE --adb ADB --openssl OPENSSL [--write]
Without --write it only resolves the artifact, checks sizes and the target, and
decrypts the first 64 MiB to show that the key is right (nothing is written).
"""
import http.client
import argparse
import hashlib
import json
import os
import struct
import subprocess
import sys
import time
import urllib.request
import zlib

REPO = os.environ.get("TB710FU_REPO", "bmk-keyeast/UniXNU-tb710fu-macos")
ENTRY = "userdata-root.img.enc"
TARGET = "/dev/block/by-name/unixnu"
CHUNK = 8 << 20


def gh(*args):
    return subprocess.check_output(["gh", *args], text=True).strip()


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def blob_url(run_id):
    arts = json.loads(gh("api", f"repos/{REPO}/actions/runs/{run_id}/artifacts"))["artifacts"]
    art = [a for a in arts if a["name"] == f"tb710fu-macos-userdata-{run_id}"]
    if not art or art[0]["expired"]:
        raise SystemExit("artifact missing or expired")
    req = urllib.request.Request(art[0]["archive_download_url"],
                                 headers={"Authorization": "Bearer " + gh("auth", "token"),
                                          "Accept": "application/vnd.github+json"})
    try:
        urllib.request.build_opener(NoRedirect).open(req)
    except urllib.error.HTTPError as e:
        if e.code in (301, 302, 303, 307, 308):
            return e.headers["Location"], art[0]["size_in_bytes"]
        raise
    raise SystemExit("artifact download did not redirect")


import threading
_URL = {"run": None, "url": None, "lock": threading.Lock()}


def refresh_url(stale):
    with _URL["lock"]:
        if _URL["run"] and _URL["url"] == stale:
            _URL["url"] = blob_url(_URL["run"])[0]
            print("  refreshed the signed artifact URL", file=sys.stderr)


def get_range(url, start, end):
    for attempt in range(8):
        url = _URL["url"] or url
        try:
            req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}"})
            with urllib.request.urlopen(req, timeout=120) as r:
                if r.status != 206:
                    raise SystemExit(f"no range support (HTTP {r.status})")
                data = r.read()
            if len(data) != end - start + 1:
                raise ConnectionError(f"short range read {len(data)}")
            return data
        except urllib.error.HTTPError as e:
            if e.code in (401, 403) and attempt < 7:
                refresh_url(url); continue
            raise
        except (urllib.error.URLError, TimeoutError, ConnectionError, OSError, http.client.HTTPException) as e:
            if attempt == 7:
                raise
            print(f"  retry range {start}: {e}", file=sys.stderr)
            time.sleep(3 * (attempt + 1))


def zip_entries(url, total):
    tail = get_range(url, max(0, total - 65536), total - 1)
    base = total - len(tail)
    eocd = tail.rfind(b"PK\x05\x06")
    if eocd < 0:
        raise SystemExit("zip end record not found")
    count, cd_size, cd_off = struct.unpack_from("<HII", tail, eocd + 10)
    loc = tail.rfind(b"PK\x06\x07")
    if loc >= 0:
        z64 = struct.unpack_from("<Q", tail, loc + 8)[0]
        rec = get_range(url, z64, z64 + 55)
        count, cd_size, cd_off = struct.unpack_from("<QQQ", rec, 32)
    cd = get_range(url, cd_off, cd_off + cd_size - 1)
    out, p = {}, 0
    for _ in range(count):
        (method, crc, csize, usize, nlen, xlen, clen, off) = (
            struct.unpack_from("<H", cd, p + 10)[0], *struct.unpack_from("<III", cd, p + 16),
            *struct.unpack_from("<HHH", cd, p + 28), struct.unpack_from("<I", cd, p + 42)[0])
        name = cd[p + 46:p + 46 + nlen].decode()
        extra = cd[p + 46 + nlen:p + 46 + nlen + xlen]
        q = 0
        while q + 4 <= len(extra):
            hid, hlen = struct.unpack_from("<HH", extra, q)
            if hid == 1:
                vals, r = [], q + 4
                for present in (usize == 0xFFFFFFFF, csize == 0xFFFFFFFF, off == 0xFFFFFFFF):
                    if present:
                        vals.append(struct.unpack_from("<Q", extra, r)[0]); r += 8
                it = iter(vals)
                usize = next(it) if usize == 0xFFFFFFFF else usize
                csize = next(it) if csize == 0xFFFFFFFF else csize
                off = next(it) if off == 0xFFFFFFFF else off
            q += 4 + hlen
        out[name] = dict(method=method, crc=crc, csize=csize, usize=usize, off=off)
        p += 46 + nlen + xlen + clen
    return out


def entry_data(url, e):
    hdr = get_range(url, e["off"], e["off"] + 29)
    nlen, xlen = struct.unpack_from("<HH", hdr, 26)
    return e["off"] + 30 + nlen + xlen


def small(url, entries, name):
    e = entries[name]
    start = entry_data(url, e)
    data = get_range(url, start, start + e["csize"] - 1)
    return data if e["method"] == 0 else zlib.decompress(data, -15)


def adb(adb_path, cmd, **kw):
    return subprocess.run([adb_path, "shell", f"su -c '{cmd}'"], capture_output=True, text=True, **kw)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run_id")
    ap.add_argument("--key", required=True)
    ap.add_argument("--adb", required=True)
    ap.add_argument("--openssl", required=True)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--parallel", type=int, default=32)
    ap.add_argument("--from-dir", help="write from a fetch_root.py download (VERIFIED) instead of GitHub")
    a = ap.parse_args()
    if a.from_dir:
        return from_dir(a)

    url, total = blob_url(a.run_id)
    _URL.update(run=a.run_id, url=url)
    entries = zip_entries(url, total)
    for need in (ENTRY, "userdata-root.img.sha256", "userdata-root.img.bytes"):
        if need not in entries:
            raise SystemExit(f"artifact lacks {need}: {sorted(entries)}")
    e = entries[ENTRY]
    if e["method"] != 0:
        raise SystemExit("root image entry is compressed; expected a stored entry")
    want_sha = small(url, entries, "userdata-root.img.sha256").split()[0].decode()
    want_bytes = int(small(url, entries, "userdata-root.img.bytes").strip())
    part = int(adb(a.adb, f"blockdev --getsize64 {TARGET}").stdout.strip())
    link = adb(a.adb, f"readlink -f {TARGET}").stdout.strip()
    print(json.dumps({"artifact_bytes": total, "ciphertext_bytes": e["csize"], "plaintext_bytes": want_bytes,
                      "plaintext_sha256": want_sha, "target": link, "target_bytes": part}, indent=1))
    # aes-256-ctr with -salt: 16-byte "Salted__"+salt header, no padding.
    if e["csize"] != want_bytes + 16 or want_bytes > part or want_bytes % 4096:
        raise SystemExit("size check failed")
    if not link.startswith("/dev/block/sd"):
        raise SystemExit("unexpected unixnu device node")

    start = entry_data(url, e)
    dec = subprocess.Popen([a.openssl, "enc", "-d", "-aes-256-ctr", "-pbkdf2", "-iter", "200000",
                            "-pass", f"file:{a.key}"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    if not a.write:
        head, _ = dec.communicate(get_range(url, start, start + (64 << 20) + 15))
        print("dry run: decrypted", len(head), "bytes; first 64 bytes nonzero:", any(head[:64]))
        return

    sink = subprocess.Popen([a.adb, "exec-in", f"su -c 'dd of={TARGET} bs=4194304 2>/dev/null'"],
                            stdin=subprocess.PIPE)
    import threading
    h = hashlib.sha256(); written = [0]

    def pump_out():
        while True:
            b = dec.stdout.read(CHUNK)
            if not b:
                break
            h.update(b); sink.stdin.write(b); written[0] += len(b)
        sink.stdin.close()

    t = threading.Thread(target=pump_out); t.start()
    # The link is the bottleneck (one connection ~2 MiB/s): fetch 16 MiB ranges on
    # PARALLEL connections, a window ahead, and feed them to OpenSSL in order.
    from collections import deque
    from concurrent.futures import ThreadPoolExecutor
    end, t0, step = start + e["csize"], time.time(), 16 << 20
    ranges = iter([(p, min(end, p + step) - 1) for p in range(start, end, step)])
    done = 0
    with ThreadPoolExecutor(a.parallel) as ex:
        from itertools import islice   # zip(ranges, ...) would swallow one range
        window = deque(ex.submit(get_range, url, *r) for r in islice(ranges, a.parallel * 2))
        while window:
            data = window.popleft().result()
            nxt = next(ranges, None)
            if nxt:
                window.append(ex.submit(get_range, url, *nxt))
            dec.stdin.write(data); done += len(data)
            print(f"{time.strftime('%H:%M:%S')} {done / 2**30:6.2f} / {e['csize'] / 2**30:.2f} GiB  "
                  f"{done / 2**20 / (time.time() - t0):5.1f} MiB/s", file=sys.stderr, flush=True)
    dec.stdin.close(); t.join(); dec.wait(); rc = sink.wait()
    print(file=sys.stderr)
    got = h.hexdigest()
    print(json.dumps({"written": written[0], "stream_sha256": got, "dd_exit": rc, "openssl_exit": dec.returncode}))
    if rc or dec.returncode or written[0] != want_bytes or got != want_sha:
        raise SystemExit("stream verification FAILED")
    dev = adb(a.adb, f"head -c {want_bytes} {TARGET} | sha256sum", timeout=3600).stdout.split()[0]
    print("device readback sha256:", dev)
    if dev != want_sha:
        raise SystemExit("device readback FAILED")
    print("ROOT IMAGE WRITTEN AND VERIFIED")


def from_dir(a):
    from pathlib import Path
    d = Path(a.from_dir)
    want_sha = (d / "userdata-root.img.sha256").read_text().split()[0]
    want_bytes = int((d / "userdata-root.img.bytes").read_text())
    if not (d / "VERIFIED").is_file() or (d / "VERIFIED").read_text().strip() != want_sha:
        raise SystemExit("download not verified; run fetch_root.py first")
    enc = d / ENTRY
    part = int(adb(a.adb, f"blockdev --getsize64 {TARGET}").stdout.strip())
    link = adb(a.adb, f"readlink -f {TARGET}").stdout.strip()
    print(json.dumps({"source": str(enc), "plaintext_bytes": want_bytes, "plaintext_sha256": want_sha,
                      "target": link, "target_bytes": part}, indent=1))
    if enc.stat().st_size != want_bytes + 16 or want_bytes > part or not link.startswith("/dev/block/sd"):
        raise SystemExit("size or target check failed")
    if not a.write:
        print("check only (pass --write)"); return
    dec = subprocess.Popen([a.openssl, "enc", "-d", "-aes-256-ctr", "-pbkdf2", "-iter", "200000",
                            "-pass", f"file:{a.key}", "-in", str(enc)], stdout=subprocess.PIPE)
    sink = subprocess.Popen([a.adb, "exec-in", f"su -c 'dd of={TARGET} bs=4194304 2>/dev/null'"],
                            stdin=subprocess.PIPE)
    h, n, t0 = hashlib.sha256(), 0, time.time()
    while True:
        b = dec.stdout.read(CHUNK)
        if not b:
            break
        h.update(b); sink.stdin.write(b); n += len(b)
        if n % (1 << 30) < CHUNK:
            print(f"{time.strftime('%H:%M:%S')} {n / 2**30:6.2f} GiB {n / 2**20 / (time.time() - t0):6.1f} MiB/s",
                  file=sys.stderr, flush=True)
    sink.stdin.close(); rc = sink.wait(); dec.wait()
    got = h.hexdigest()
    print(json.dumps({"written": n, "stream_sha256": got, "dd_exit": rc, "openssl_exit": dec.returncode}))
    if rc or dec.returncode or n != want_bytes or got != want_sha:
        raise SystemExit("stream verification FAILED")
    dev = adb(a.adb, f"head -c {want_bytes} {TARGET} | sha256sum", timeout=3600).stdout.split()[0]
    print("device readback sha256:", dev)
    if dev != want_sha:
        raise SystemExit("device readback FAILED")
    print("ROOT IMAGE WRITTEN AND VERIFIED")


if __name__ == "__main__":
    main()
