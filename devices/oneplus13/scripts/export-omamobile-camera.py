#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate git-am mailboxes for the dodge-v4-20261220 kernel, offline.

A disposable index borrows only the kernel objects. No checkout, write to the
input repository, phone, kernel build or proprietary sensor data is needed.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

DEVICE = Path(__file__).resolve().parents[1]
SERIES = DEVICE / 'kernel/camera'
BASE = '367831f0d5484589f566b72df38df33667001bb0'
I2C = 'drivers/media/i2c'
SENSORS = ('imx615', 'lyt808', 'lyt600', 's5kjn5')
TOPICS = {
    'imx615': """media: i2c: add the IMX615 front camera on dodge

Use the 19.2 MHz crystal and expose the pixel array and crop so that
libcamera can configure the fixed-focus front sensor. The gain code
saturates at 1008 and the default frame rate is 15 fps. The register
tables derive from OnePlus's MT6893 imx615mipiraw_Sensor.c (GPL-2.0).
Includes the IMX615 changes from sensors/0002, 0007, 0009, 0010 and 0013.""",
    'lyt808': """media: i2c: add the LYT-808 main camera on dodge

Support the three-trio C-PHY module and its binned 4096x3072 readout.
Use a 19.2 MHz reference and report the crop to libcamera. The register
tables derive from OPPO's MT6989 nvwamain_mipi_raw (GPL-2.0).
Includes sensors/0003, the LYT-808 part of 0007 and 0012.""",
    'lyt600': """media: i2c: add the LYT-600 telephoto camera on dodge

Drive the three-trio C-PHY module from the 19.2 MHz crystal. Reverse
the periscope mirror before streaming and report the resulting Bayer
order. The register tables derive from OPPO's MT6989
omegas2main_mipi_raw (GPL-2.0). Includes the LYT-600 changes from
sensors/0004, 0007, 0011 and 0014.""",
    's5kjn5': """media: i2c: adapt S5KJN5 to the dodge ultrawide module

Based on Wenmeng Liu's S5KJN5 driver (Qualcomm, resend v3 2/2):
https://ratatoskr.run/lkml/2026/09/17489983

Use the C-PHY mode and report array and crop sizes. This combines
sensors/0001, 0006 and 0008. The original attribution and source
reference are in sensors/0001. No new sign-off is implied.

The S variant requires s5kjn5-oneplus13-s.h generated locally from
the matching module file. Keep this driver disabled without that
private header. Neither the header nor any module file is included.""",
}
FALLBACK = {
    43: """media: qcom: camss: use the highest CSID rate while streaming

The LYT-808 can exceed the first CSID clock level. For CSID clocks
without a rate rule, request the highest available level.""",
    44: 'media: qcom: camss: expose CSID 980 RDI frame diagnostics',
}


def patch(folder, number):
    file, = (SERIES / folder).glob(f'{number:04d}-*.patch')
    return file


def message(file, fallback=''):
    preamble = re.split(r'^---(?: [ab]/| /dev/null|\s*$)', file.read_text(),
                        maxsplit=1, flags=re.M)[0].strip()
    if preamble.startswith('Subject: [PATCH] '):
        return preamble.removeprefix('Subject: [PATCH] ')
    if not fallback:
        raise ValueError(f'No subject in {file.name}')
    return (fallback + '\n\n' + preamble).strip()


def export(linux, scratch, output):
    # Do not copy the caller's Git identity, hooks or signing configuration.
    env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
    env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM='1',
               GIT_TERMINAL_PROMPT='0', GIT_NO_LAZY_FETCH='1')
    for role in ('AUTHOR', 'COMMITTER'):
        env[f'GIT_{role}_NAME'] = 'Omarchy Mobile contributors'
        env[f'GIT_{role}_EMAIL'] = 'dev@omarchy.invalid'
        env[f'GIT_{role}_DATE'] = '2026-12-30T00:00:00Z'

    def git(*args, data=None, cwd=scratch):
        return subprocess.check_output(['git', *args], cwd=cwd, env=env, input=data)

    objects = git('rev-parse', '--path-format=absolute', '--git-path', 'objects',
                  cwd=linux).rstrip(b'\n')
    if b'\n' in objects:
        raise ValueError('Invalid Git object directory')
    git('init', '-q', '--template=')
    (scratch / '.git/objects/info/alternates').write_bytes(objects + b'\n')
    git('read-tree', BASE)

    def apply(file, *options):
        git('apply', '--cached', '--whitespace=fix', *options, str(file))

    def tree():
        return git('write-tree').strip().decode()

    def commit(parent, body):
        text = body.strip() + '\n\nAssisted-by: OpenAI Codex\n'
        return git('commit-tree', tree(), '-p', parent,
                   data=text.encode()).strip().decode()

    def save(name, start, end, prefix=b''):
        mail = git('format-patch', '--stdout', '--no-signature', '--no-numbered',
                   '--zero-commit', f'{start}..{end}')
        if not mail:
            raise ValueError('No changes for ' + name)
        (output / name).write_bytes(prefix + mail)

    # Preserve the original authors, messages and trailers in the 38 upstream
    # mail patches. Local raw diffs need a Git header and accurate hunk ranges.
    original = [patch('camss', i) for i in range(1, 39)]
    for file in original:
        apply(file)
    start = git('commit-tree', tree(), '-m', 'After CAMSS 0001-0038').strip().decode()
    head = start
    for i in range(39, 48):
        file = patch('camss', i)
        apply(file)
        head = commit(head, message(file, FALLBACK.get(i, '')))
    save('01-camss.patch', start, head, b''.join(p.read_bytes() for p in original))

    # First resolve every sensor change, exactly as check-camss.sh does.
    for i in range(1, 5):
        apply(patch('sensors', i), f'--exclude={I2C}/Makefile')
    apply(SERIES / 'omamobile/dodge-sensor-kbuild.patch')
    focus = SERIES / 'omamobile/dodge-ak7316.patch'
    apply(focus)
    for i in range(6, 16):
        apply(patch('sensors', i))
    git('diff', '--cached', '--check', BASE)
    complete = tree()

    # Split the result by driver, with its own Kconfig and Makefile lines.
    # The front camera and both Sony rear cameras have no vendor prerequisite.
    git('read-tree', head)
    tables = {name: git('show', f'{complete}:{I2C}/{name}').decode()
              for name in ('Kconfig', 'Makefile')}
    remaining = list(SENSORS)
    for name, drivers in [('02-front.patch', ('imx615',)),
                          ('03-main-tele.patch', ('ak7375', 'lyt808', 'lyt600')),
                          ('04-ultrawide.patch', ('dw9719', 's5kjn5'))]:
        start = head
        for driver in drivers:
            git('restore', '--staged', '--source=' + complete, '--', f'{I2C}/{driver}.c')
            if driver in SENSORS:
                remaining.remove(driver)
                for table, text in tables.items():
                    for later in remaining:
                        sym = 'VIDEO_' + later.upper()
                        pattern = (rf'^config {sym}\n.*?(?=^\S)' if table == 'Kconfig'
                                   else rf'^obj-\$\(CONFIG_{sym}\)[^\n]*\n')
                        text, count = re.subn(pattern, '', text, flags=re.M | re.S)
                        if count != 1:
                            raise ValueError(f'Unexpected {sym} entry in {table}')
                    blob = git('hash-object', '-w', '--stdin', data=text.encode()).strip()
                    git('update-index', '--cacheinfo', '100644', blob.decode(), f'{I2C}/{table}')
                subject = TOPICS[driver]
            else:
                subject = message(focus if driver == 'ak7375' else patch('sensors', 15))
            head = commit(head, subject)
        save(name, start, head)
    if tree() != complete:
        raise ValueError('Export lost changes from the full driver series')
    (output / 'tree.txt').write_text(complete + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path, help='local clone containing dodge-v4-20261220')
    args = parser.parse_args()
    out = DEVICE / 'out'
    out.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        scratch = Path(tmp)
        result = scratch / 'mail'
        result.mkdir()
        export(args.kernel.resolve(strict=True), scratch, result)
        final = out / ('dodge-camera-' + scratch.name)
        result.rename(final)
        print(final)


if __name__ == '__main__':
    main()
