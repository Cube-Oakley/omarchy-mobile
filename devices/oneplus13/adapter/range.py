#!/usr/bin/env python3
"""On-demand laser-ranging diagnostic; no camera focus or screen policy changes."""
import json
from pathlib import Path
import subprocess
import sys

PACKAGE = Path('/opt/oneplus13-tof')
PROBE = '/usr/local/lib/omarchy-mobile/oneplus13/tof-identify.py'
POWER = Path('/sys/devices/platform/tof-power/enabled')


def main():
    action = sys.argv[1:]
    if action not in (['status'], ['sample']):
        raise ValueError('Usage: range.py status|sample')
    available = POWER.exists() and (PACKAGE / 'manifest.json').exists()
    if action == ['status']:
        return {'supported': available, 'powered': POWER.read_text().strip() == '1' if available else False,
                'diagnostic': True, 'distance_accuracy_verified': False}
    if not available:
        raise RuntimeError('Native ToF diagnostic unavailable on this boot')
    manifest = json.loads((PACKAGE / 'manifest.json').read_text())
    calibration = PACKAGE / 'tof8801_fac_calib.bin'
    result = subprocess.run([
        'python3', PROBE, '--firmware', str(PACKAGE / 'tof8801_firmware.bin'),
        '--factory-calibration', str(calibration), '--calibration-sha256',
        manifest[calibration.name]['sha256'], '--range-seconds', '2',
    ], capture_output=True, text=True, timeout=25)
    if result.returncode:
        raise RuntimeError(result.stderr.strip().splitlines()[-1] if result.stderr.strip() else 'Ranging failed')
    report = json.loads(result.stdout.strip().splitlines()[-1])
    if not report.get('with_confidence'):
        raise RuntimeError('No uninterrupted ranging result with confidence')
    return {'supported': True, 'diagnostic': True, **report}


if __name__ == '__main__':
    try:
        print(json.dumps(main()))
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        print(json.dumps({'ok': False, 'error': str(error)}))
        raise SystemExit(1)
