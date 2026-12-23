#!/usr/bin/env python3
"""Download the encrypted CI root image to disk, resumably, then verify it.

usage: fetch_root.py RUN_ID OUT_DIR --key KEYFILE --openssl OPENSSL [--parallel 32]
Writes OUT_DIR/userdata-root.img.enc (+ .sha256, .bytes). Progress is kept in
OUT_DIR/userdata-root.img.enc.done, so a rerun only fetches missing 16 MiB chunks.
At the end the ciphertext is decrypted in a pipe and hashed (no plaintext on disk);
the digest must equal the plaintext SHA-256 the CI recorded before encrypting.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stream_root as s  # noqa: E402

STEP = 16 << 20


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run_id")
    ap.add_argument("out", type=Path)
    ap.add_argument("--key", required=True)
    ap.add_argument("--openssl", required=True)
    ap.add_argument("--parallel", type=int, default=32)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    url, total = s.blob_url(a.run_id)
    s._URL.update(run=a.run_id, url=url)
    entries = s.zip_entries(url, total)
    e = entries[s.ENTRY]
    if e["method"] != 0:
        raise SystemExit("root image entry is compressed")
    want_sha = s.small(url, entries, "userdata-root.img.sha256").split()[0].decode()
    want_bytes = int(s.small(url, entries, "userdata-root.img.bytes").strip())
    (a.out / "userdata-root.img.sha256").write_text(want_sha + "  userdata-root.img\n")
    (a.out / "userdata-root.img.bytes").write_text(f"{want_bytes}\n")
    start = s.entry_data(url, e)
    size = e["csize"]
    target = a.out / s.ENTRY
    donefile = a.out / (s.ENTRY + ".done")
    done = set(json.loads(donefile.read_text())) if donefile.is_file() else set()
    if not target.is_file() or target.stat().st_size != size:
        with open(target, "wb") as f:
            f.truncate(size)
        done = set()
    chunks = [i for i in range((size + STEP - 1) // STEP) if i not in done]
    print(f"{len(chunks)} of {(size + STEP - 1) // STEP} chunks to fetch", flush=True)
    t0, got = time.time(), 0
    fd = os.open(target, os.O_RDWR | getattr(os, "O_BINARY", 0))

    def fetch(i):
        lo = i * STEP
        hi = min(size, lo + STEP) - 1
        return i, lo, s.get_range(url, start + lo, start + hi)

    try:
        with ThreadPoolExecutor(a.parallel) as ex:
            futs = [ex.submit(fetch, i) for i in chunks]
            for n, f in enumerate(as_completed(futs), 1):
                i, lo, data = f.result()
                os.lseek(fd, lo, 0)
                os.write(fd, data)
                done.add(i)
                got += len(data)
                if n % 8 == 0 or n == len(futs):
                    donefile.write_text(json.dumps(sorted(done)))
                    print(f"{time.strftime('%H:%M:%S')} {len(done)} chunks, "
                          f"{got / 2**20 / (time.time() - t0):5.1f} MiB/s", flush=True)
    finally:
        os.fsync(fd)
        os.close(fd)
        donefile.write_text(json.dumps(sorted(done)))
    if len(done) != (size + STEP - 1) // STEP:
        raise SystemExit("incomplete; rerun to resume")
    print("download complete; verifying the plaintext digest", flush=True)
    dec = subprocess.Popen([a.openssl, "enc", "-d", "-aes-256-ctr", "-pbkdf2", "-iter", "200000",
                            "-pass", f"file:{a.key}", "-in", str(target)], stdout=subprocess.PIPE)
    h, n = hashlib.sha256(), 0
    while True:
        b = dec.stdout.read(8 << 20)
        if not b:
            break
        h.update(b)
        n += len(b)
    dec.wait()
    ok = dec.returncode == 0 and n == want_bytes and h.hexdigest() == want_sha
    print(json.dumps({"plaintext_bytes": n, "sha256": h.hexdigest(), "expected": want_sha, "ok": ok}))
    if not ok:
        raise SystemExit("VERIFY FAILED")
    (a.out / "VERIFIED").write_text(f"{want_sha}\n")
    print("ROOT IMAGE DOWNLOADED AND VERIFIED")


if __name__ == "__main__":
    main()
