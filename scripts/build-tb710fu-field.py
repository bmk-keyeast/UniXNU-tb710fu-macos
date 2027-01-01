#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build standalone arm64 executables for comparing two revisions on one desktop."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from tb710fu_camera_reference import BASE, camera_reference

ROOT = Path(__file__).resolve().parents[1]
IRIS = Path('package/Tb710fuIris/qcom-iris/kernel')


def capture(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path, help='new or empty directory on a macOS host')
    dest = parser.parse_args().out.resolve()
    if dest.exists() and (not dest.is_dir() or any(dest.iterdir())):
        parser.error('Use a fresh output directory')
    dest.mkdir(parents=True, exist_ok=True)
    (dest / 'libexec').mkdir()
    # Resolve the exact source once, including when called outside the tree.
    commit = capture('git', 'rev-parse', 'HEAD')
    common = ['-arch', 'arm64', '-mmacosx-version-min=26.0', '-Wall', '-Wextra', '-Werror', '-O2']
    native = ['-std=c++17', '-mgeneral-regs-only']
    artifacts = {}

    def build(name, *flags, objc=False):
        f = dest / name
        cmd = ['xcrun', 'clang' if objc else 'clang++', *common]
        cmd.extend(['-fobjc-arc', '-framework', 'Foundation'] if objc else native)
        subprocess.run([*cmd, *flags, '-o', f], cwd=ROOT, check=True)
        subprocess.run(['codesign', '--force', '--sign', '-', f], check=True)
        subprocess.run(['codesign', '--verify', '--strict', f], check=True)
        artifacts[name] = hashlib.sha256(f.read_bytes()).hexdigest()

    with tempfile.TemporaryDirectory(prefix='tb710fu-field-') as tmp:
        scratch = Path(tmp)
        (scratch / 'baseline.inc').write_text(camera_reference(ROOT), encoding='utf-8')
        old = subprocess.check_output(['git', 'show', f'{BASE}:{IRIS}/IrisPicture.h'], cwd=ROOT)
        (scratch / 'IrisPicture.h').write_bytes(old)
        (scratch / 'IrisBaseline.h').write_bytes(old)
        build('libexec/iris-copy-paired', '-I', IRIS, '-I', scratch, 'scripts/tests/tb710fu_iris_copy_bench.cpp')
        for name, flags in (('camera-check', []), ('camera', ['-DTB_CAM_BENCH'])):
            build('libexec/' + name, *flags, '-I', scratch, '-Ipackage/Tb710fuCamera',
                  'tests/tb710fu_camera_raw.cpp')
        for name, headers in (('before', scratch), ('after', IRIS)):
            build('libexec/iris-' + name, '-I', headers, 'scripts/tests/tb710fu_iris_picture_bench.cpp')
        build('libexec/iris-check', '-I', IRIS, 'scripts/tests/tb710fu_iris_picture_test.cpp')
    build('tb710fu-check', '-framework', 'IOKit', 'tools/tb710fu-field/check.m', objc=True)
    build('tb710fu-compare', 'tools/tb710fu-field/compare.m', objc=True)
    build('tb710fu-target', '-framework', 'AppKit', '-framework', 'IOKit',
          'tools/tb710fu-field/target.m', 'tools/tb710fu-field/TBPenWindow.m', objc=True)
    shutil.copy2(ROOT / 'tools/tb710fu-field/README.md', dest / 'README.md')
    shutil.copy2(ROOT / 'tools/tb710fu-field/pen-service.sh', dest / 'pen-service.sh')
    manifest = {
        'base': BASE, 'commit': commit,
        'tree': capture('git', 'rev-parse', 'HEAD^{tree}'),
        'tracked_changes': bool(capture('git', 'status', '--porcelain', '--untracked-files=no')),
        'compiler': capture('xcrun', 'clang++', '--version').splitlines()[0],
        'benchmark_flags': common + native, 'sha256': artifacts,
    }
    if capture('git', 'rev-parse', 'HEAD') != commit:
        raise RuntimeError('Source revision changed during the build')
    (dest / 'build.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    for exe in ('tb710fu-check', 'tb710fu-compare', 'tb710fu-target'):
        subprocess.run([dest / exe, '--self-test'], check=True)
    # Include the provenance and instructions alongside the signed executables.
    # Only publish the transfer checklist after all self-tests succeed.
    names = sorted([*artifacts, 'README.md', 'build.json', 'pen-service.sh'])
    checks = ''.join(f'{hashlib.sha256((dest / name).read_bytes()).hexdigest()}  {name}\n'
                     for name in names)
    (dest / 'SHA256SUMS').write_text(checks, encoding='utf-8')
    subprocess.run(['shasum', '-a', '256', '-c', 'SHA256SUMS'], cwd=dest, check=True)


if __name__ == '__main__':
    main()
