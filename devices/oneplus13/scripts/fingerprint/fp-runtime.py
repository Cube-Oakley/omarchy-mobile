#!/usr/bin/env python3
"""fp-runtime.py OUT.tar: assemble the fingerprint lab's Android runtime from
the extracted stock images (out/fp-survey): stock's fingerprint HAL, the
service managers and every library they need, resolved through each ELF's
NEEDED entries in the order the lab's LD_LIBRARY_PATH searches for that
program (vendor programs /odm/lib64, /vendor/lib64, /system/lib64; system
ones /system/lib64 first), with Bionic and the linker from the runtime
APEX and the VINTF manifests the service managers check.

libQSEEComAPI.so is left out: the lab supplies its own (fp-qseecom.c),
which forwards to the QTEE bridge. The archive is stock's proprietary code:
it stays under out/ and is never committed."""
import argparse
import io
import struct
import sys
import tarfile
from pathlib import Path

SURVEY = Path(__file__).resolve().parents[2] / 'out' / 'fp-survey'
ROOTS = [
    'odm/bin/hw/vendor.oplus.hardware.biometrics.fingerprint@2.1-service_uff',
    'system/bin/servicemanager',
    'system_ext/bin/hwservicemanager',
    'vendor/bin/vndservicemanager',
]
VENDOR_SEARCH = ['odm/lib64', 'vendor/lib64', 'vendor/lib64/hw', 'system/lib64']
SYSTEM_SEARCH = ['system/lib64', 'system_ext/lib64', 'vendor/lib64']
OWN = {'libQSEEComAPI.so'}
TREES = ['etc/vintf']	# under odm, vendor, system and system_ext


def source(path):
    """Where a runtime path comes from in the extracted images."""
    top, rest = path.split('/', 1)
    if top == 'system':
        apex = SURVEY / 'apex-runtime' / 'root'
        name = rest.split('/')[-1]
        if rest == 'bin/linker64':
            return apex / 'bin' / 'linker64'
        if rest.startswith('lib64/') and (apex / 'lib64' / 'bionic' / name).exists():
            return apex / 'lib64' / 'bionic' / name
        if rest.startswith('lib64/') and (apex / 'lib64' / name).exists():
            return apex / 'lib64' / name
        return SURVEY / 'system' / 'system' / rest
    return SURVEY / top / rest


def needed(data):
    """DT_NEEDED names of a 64-bit little-endian ELF."""
    if data[:4] != b'\x7fELF' or data[4] != 2:
        return []
    phoff, = struct.unpack_from('<Q', data, 0x20)
    phentsize, phnum = struct.unpack_from('<HH', data, 0x36)
    loads, dynamic = [], None
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz, _, _ = struct.unpack_from(
            '<IIQQQQQQ', data, phoff + i * phentsize)
        if p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == 2:
            dynamic = (p_offset, p_filesz)
    if not dynamic:
        return []

    def offset(vaddr):
        for va, off, size in loads:
            if va <= vaddr < va + size:
                return off + vaddr - va
        raise ValueError(hex(vaddr))

    entries, strtab = [], None
    for i in range(0, dynamic[1], 16):
        tag, val = struct.unpack_from('<qQ', data, dynamic[0] + i)
        if tag == 0:
            break
        if tag == 1:
            entries.append(val)
        elif tag == 5:
            strtab = offset(val)
    names = []
    for e in entries:
        end = data.index(b'\0', strtab + e)
        names.append(data[strtab + e:end].decode())
    return names


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('output', type=Path)
    ap.add_argument('--credentials', action='store_true',
                    help='Include stock Gatekeeper and KeyMint for the Mink bridge lab')
    a = ap.parse_args()
    files, missing = {}, set()
    roots = ROOTS + ['system/bin/linker64']
    if a.credentials:
        roots += ['vendor/bin/hw/android.hardware.gatekeeper-service-qti',
                  'vendor/bin/hw/android.hardware.security.keymint-service-qti']
    for root in roots:
        search = SYSTEM_SEARCH if root.startswith('system') else VENDOR_SEARCH
        queue, seen = [root], set()
        while queue:
            path = queue.pop()
            if path in seen:
                continue
            seen.add(path)
            src = source(path)
            if not src.is_file():
                missing.add(path)
                continue
            files[path] = src
            for lib in needed(src.read_bytes()):
                if lib in OWN:
                    continue
                for d in search:
                    if source(f'{d}/{lib}').is_file():
                        queue.append(f'{d}/{lib}')
                        break
                else:
                    missing.add(lib)
    for top in ('odm', 'vendor', 'system', 'system_ext'):
        for tree in TREES:
            base = SURVEY / 'system' / 'system' / tree if top == 'system' else SURVEY / top / tree
            for f in sorted(base.rglob('*')) if base.is_dir() else []:
                if f.is_file():
                    files[f'{top}/{tree}/{f.relative_to(base)}'] = f
    if a.credentials and missing:
        raise SystemExit('Missing credential runtime dependencies: ' + ' '.join(sorted(missing)))
    with tarfile.open(a.output, 'w') as tar:
        for path, src in sorted(files.items()):
            info = tar.gettarinfo(str(src), path)
            info.uid = info.gid = 0
            info.uname = info.gname = 'root'
            info.mode = 0o755 if '/bin/' in path or path.endswith('linker64') else 0o644
            with open(src, 'rb') as f:
                tar.addfile(info, f)
        if a.credentials:
            # Use the versions belonging to these extracted HALs, never the
            # build host's version or an invented secure boot state.
            for prop, build in (
                ('ro.build.version.release', 'system/build.prop'),
                ('ro.build.version.security_patch', 'system/build.prop'),
                ('ro.vendor.build.security_patch', 'vendor/build.prop'),
            ):
                values = [line.split('=', 1)[1].strip() for line in
                          source(build).read_text().splitlines()
                          if line.startswith(prop + '=')]
                if len(values) != 1 or not values[0]:
                    raise SystemExit(f'Missing or ambiguous stock property: {prop}')
                value = values[0].encode()
                info = tarfile.TarInfo('properties/' + prop)
                info.mode, info.size = 0o644, len(value)
                tar.addfile(info, io.BytesIO(value))
    size = sum(src.stat().st_size for src in files.values())
    print(f'{len(files)} files, {size / 1e6:.1f} MB -> {a.output}')
    if missing:
        print('missing:', ' '.join(sorted(missing)), file=sys.stderr)


if __name__ == '__main__':
    main()
