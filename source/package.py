#!/usr/bin/env python3
"""Build one deb per jailbreak layout from build/stage (run build.py first).

0.0.6 shipped a single iphoneos-arm64e deb with rootful paths: that is only
right for RootHide. Rootless (Dopamine/palera1n) needs iphoneos-arm64 with
/var/jb paths; rootful needs iphoneos-arm. The dylib is ad-hoc signed at link
time (ld64.lld -adhoc_codesign), so no on-device ldid is required."""
import os, shutil, subprocess, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parent
STAGE = ROOT / 'build' / 'stage'
OUT = ROOT / 'build' / 'debs'
VERSION = '0.0.7'
LAYOUTS = [  # (arch, prefix, label)
    ('iphoneos-arm64e', '', 'roothide'),
    ('iphoneos-arm64', 'var/jb', 'rootless'),
    ('iphoneos-arm', '', 'rootful'),
]
CONTROL = '''Package: com.doimty.reynardaddonredirect
Name: ReynardAddonRedirect
Version: {v}
Architecture: {arch}
Depends: mobilesubstrate
Maintainer: doimty
Author: doimty
Section: Tweaks
Description: Let Reynard install unsigned extensions ({label})
'''
POSTINST = '''#!/bin/sh
# Never fail the install: the dylib is already ad-hoc signed.
DYLIB="{root}/Library/MobileSubstrate/DynamicLibraries/ReynardAddonRedirect.dylib"
chmod 0755 "$DYLIB" 2>/dev/null || true
exit 0
'''
if OUT.exists(): shutil.rmtree(OUT)
OUT.mkdir(parents=True)
for arch, prefix, label in LAYOUTS:
    pkg = OUT / label
    lib = pkg / prefix / 'Library/MobileSubstrate/DynamicLibraries'
    shutil.copytree(STAGE, lib)
    for p in lib.rglob('*'):
        os.chmod(p, 0o755 if p.is_dir() or p.suffix == '.dylib' else 0o644)
    (pkg / 'DEBIAN').mkdir()
    (pkg / 'DEBIAN/control').write_text(CONTROL.format(v=VERSION, arch=arch, label=label))
    post = pkg / 'DEBIAN/postinst'
    post.write_text(POSTINST.format(root='/' + prefix if prefix else ''))
    os.chmod(post, 0o755)
    deb = OUT / f'ReynardAddonRedirect_{VERSION}_{arch}.deb'
    subprocess.run(['dpkg-deb', '--root-owner-group', '-Zgzip', '-b', str(pkg), str(deb)], check=True)
    print(deb.name)
