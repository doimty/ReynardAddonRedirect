#!/usr/bin/env python3
"""Local-only, no installation/signing/network. Requires clang, ld64.lld, node."""
import hashlib
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
os.chdir(ROOT)
OUT = ROOT / 'build'
OUT.mkdir(exist_ok=True)
PATCHED = ROOT / 'ReynardAddonRedirect/AddonSettings.sys.mjs'
# Device original (Reynard 0.24.2 / Gecko 161), kept as evidence.
original = (ROOT.parent / 'evidence/AddonSettings.original.sys.mjs').read_bytes()
assert hashlib.sha256(original).hexdigest() == '7c74f6c22811292080fd623a7acd8b2aba4b530368efbb27a453fa345ae8026e'
# Same transform as apply_patch() in Redirect.c: pin the constants to false so
# xpinstall.signatures.required no longer has to be set by hand.
R = (b'makeConstant("REQUIRE_SIGNING", true)', b'makeConstant("REQUIRE_SIGNING", false)')
L = (b'makeConstant("LANGPACKS_REQUIRE_SIGNING", true)', b'makeConstant("LANGPACKS_REQUIRE_SIGNING", false)')
assert original.count(R[0]) == 1 and original.count(L[0]) == 1
p = original.replace(R[0], R[1], 1).replace(L[0], L[1], 1)
assert len(p) == len(original) + 2
PATCHED.write_bytes(p)
assert plistlib.loads((ROOT / 'ReynardAddonRedirect.plist').read_bytes()) == {
    'Filter': {'Executables': ['Reynard']}}
(OUT / 'AddonSettings.original.sys.mjs').write_bytes(original)
header = ''
for name, data in [('expected_original', original), ('expected_patched', p)]:
    header += 'static const unsigned char ' + name + '[] =\n'
    for i in range(0, len(data), 32):
        header += '"' + ''.join('\\x%02x' % x for x in data[i:i+32]) + '"\n'
    header += ';\n'
(OUT / 'payload.h').write_text(header)

def run(*args):
    print('+', ' '.join(str(x) for x in args), flush=True)
    subprocess.run([str(x) for x in args], check=True)

run('node', '--check', PATCHED)
run('node', '--check', OUT / 'AddonSettings.original.sys.mjs')
print('PASS: original hash, REQUIRE_SIGNING pinned false (%d bytes), plist, Node syntax' % len(p))
if '--prepare' in sys.argv:
    sys.exit(0)
run('clang', '--no-default-config', '-std=c11', '-Wall', '-Wextra', '-Werror',
    '-Ibuild', 'test_redirect.c', '-o', OUT / 'test_redirect')
run(OUT / 'test_redirect')
# Minimal link-time interface only; no SDK libraries are copied or fabricated.
exports = ['__error', 'dlsym', 'dlopen', 'rename', 'dladdr', 'strlen', 'strcmp', 'strncmp', 'memcmp', 'memcpy', 'memmove', 'snprintf',
           'open', 'read', 'write', 'close', 'fcntl', 'getcwd', 'getenv', 'syslog', '_tlv_bootstrap',
           '_NSGetExecutablePath']
tbd = '''--- !tapi-tbd-v3
archs: [ arm64 ]
platform: ios
install-name: /usr/lib/libSystem.B.dylib
exports:
  - archs: [ arm64 ]
    symbols: [ %s ]
...\n''' % ', '.join('_' + x for x in exports)
(OUT / 'libSystem.tbd').write_text(tbd)
run('clang', '--no-default-config', '-target', 'arm64-apple-ios15.0',
    '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-fvisibility=hidden',
    '-fno-stack-protector', '-DRA_CACHE_WILDCARD=1', '-Ibuild', '-c', 'Redirect.c', '-o', OUT / 'Redirect.o')
run('ld64.lld', '-dylib', '-arch', 'arm64', '-platform_version', 'ios', '15.0', '15.0',
    '-adhoc_codesign', '-install_name', '@rpath/ReynardAddonRedirect.dylib', '-Lbuild', '-lSystem',
    OUT / 'Redirect.o', '-o', OUT / 'ReynardAddonRedirect.dylib')
stage = OUT / 'stage'
(stage / 'ReynardAddonRedirect').mkdir(parents=True, exist_ok=True)
for src, dst in [(OUT / 'ReynardAddonRedirect.dylib', stage / 'ReynardAddonRedirect.dylib'),
                 (ROOT / 'ReynardAddonRedirect.plist', stage / 'ReynardAddonRedirect.plist'),
                 (PATCHED, stage / 'ReynardAddonRedirect/AddonSettings.sys.mjs')]:
    shutil.copyfile(src, dst)
run('llvm-otool', '-L', OUT / 'ReynardAddonRedirect.dylib')
run('llvm-otool', '-l', OUT / 'ReynardAddonRedirect.dylib')
run('llvm-nm', '-u', OUT / 'ReynardAddonRedirect.dylib')
print('PASS: local arm64 Mach-O candidate; NOT signed, installed, or runtime-validated')
