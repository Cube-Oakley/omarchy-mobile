#!/usr/bin/env python3
"""make-dts.py SRC TREE: stock's camera device tree, for our board's tree.

SRC is OnePlus's opensource directory as ../build.sh fetches it (holding
camera-devicetree and camera-kernel); TREE is our kernel tree. Writes, in
TREE/arch/arm64/boot/dts/qcom:
  stockcam/sun-camera.dtsi, stockcam/dodge-t1.dtsi, stockcam/dodge-pid.dtsi,
  stockcam/ftm_camera_settings.dtsi
      Qualcomm's SM8750 camera nodes and OnePlus's production (T1) overlay
      for this phone, with downstream names for things mainline names
      differently: pin functions, PMIC LDO and GPIO labels, the QUP buses;
      stock's SoC nodes on a bus of their own (one-cell addresses),
      interconnect paths with mainline's tags, none of its LDO constraint
      overrides, and its supply voltages on mainline's 8 mV LDO steps
  sm8750-oneplus13-stockcam.dts
      our board's tree (sm8750-oneplus13-tof.dts) with mainline's camera
      parts off, the glue (stockcam-glue.dtsi, stockcam-after.dtsi), the
      files above, EVA (../eva/stockcam-eva.dtsi) and IPCLite, synx's shared
      memory (../synx/stockcam-ipclite.dtsi)
and in TREE/include/dt-bindings the binding headers stock's files include:
camera-kernel's msm-camera.h, and include/ here (downstream header names
for mainline's clock, interconnect and RPMh level IDs, which mainline
keeps).
"""
import re
import shutil
import sys
from pathlib import Path

src, tree = Path(sys.argv[1]), Path(sys.argv[2])
out = tree / 'arch/arm64/boot/dts/qcom'
here = Path(__file__).resolve().parent
(out / 'stockcam').mkdir(parents=True, exist_ok=True)
shutil.copytree(here / 'include/dt-bindings', tree / 'include/dt-bindings', dirs_exist_ok=True)
shutil.copy(src / 'camera-kernel/dt-bindings/msm-camera.h', tree / 'include/dt-bindings/')

# Downstream label or name -> ours.
LABELS = {
    # PMIC LDOs (rpmh-regulator labels downstream).
    'L5M': 'vreg_l5m_1p8', 'L7M': 'vreg_l7m_2p8', 'L3G': 'vreg_l3g_1p2',
    'L3M': 'vreg_l3m_2p8', 'L1M': 'vreg_l1m_1p1', 'L16B': 'vreg_l16b_3p0',
    'L1F': 'vreg_l1f_0p88', 'L4M': 'vreg_l4m_2p2', 'L2M': 'vreg_l2m_1p1',
    'L1I': 'vreg_l1i_1p0', 'L14B': 'vreg_l14b_2p8', 'L6M': 'vreg_l6m_1p8',
    'L3I': 'vreg_l3i_0p88',
    # PMIC GPIOs: our tree's default PM8550VE is stock's "I" instance.
    'pm8550ve_i_gpios': 'pm8550ve_gpios',
    # QUP buses.
    'qupv3_se9_i2c': 'i2c9', 'qupv3_hub_i2c2': 'i2c_hub_2',
}
FUNCTIONS = [(re.compile(r'"cci_i2c_(sda|scl)[0-9]"'), r'"cci_i2c_\1"'),
             (re.compile(r'"cam_asc_mclk([0-9])"'), r'"cam_aon_mclk\1"')]


def tag_paths(match):
    """Mainline's interconnect specifiers carry a tag after each endpoint."""
    def tag(path):
        cpu = path.group(2) == 'MASTER_APPSS_PROC'   # register access: awake only
        t = 'QCOM_ICC_TAG_ACTIVE_ONLY' if cpu else 'QCOM_ICC_TAG_ALWAYS'
        return f'<&{path.group(1)} {path.group(2)} {t}\n\t\t\t\t&{path.group(3)} {path.group(4)} {t}>'
    return re.sub(r'<&(\w+)\s+(\w+)\s+&(\w+)\s+(\w+)>', tag, match.group(0))


# Mainline's RPMh LDOs step in 8 mV from bases on that grid; stock's sensors
# ask exact values between steps (1.100 V on L1M/L2M, 2.900 V on L3M, 3.100 V
# on L16B), which mainline cannot set. Such a request becomes the range of
# the steps either side (min down, max up), and the regulator core picks the
# one our board allows (1.104 V on L1M/L2M, 2.896 V on L3M, 3.096 V on L16B).
LDO_STEP = 8000


def on_step(supply, value, up):
    if not supply.startswith('vreg_') or value % LDO_STEP == 0:
        return value
    return (value // LDO_STEP + up) * LDO_STEP


NODE = re.compile(r'\{((?:[^{}]|\{[^{}]*\})*?regulator-names[^;]*;(?:[^{}]|\{[^{}]*\})*?)\}')


def supply_voltages(match):
    """A node's rgltr-min/max-voltage entries, stepped where mainline must."""
    body = match.group(1)
    names = re.search(r'regulator-names\s*=([^;]*);', body)
    names = re.findall(r'"([^"]+)"', names.group(1))
    supplies = [re.search(r'\b%s-supply\s*=\s*<&(\w+)>' % re.escape(n), body) for n in names]
    supplies = [s.group(1) if s else None for s in supplies]

    def step(prop):
        up = 'max' in prop.group(1)
        values = prop.group(2).split()
        values = [str(on_step(r, int(v, 0), up)) if r else v
                  for v, r in zip(values, supplies + [None] * len(values))]
        return f'{prop.group(1)}<{" ".join(values)}>'
    body = re.sub(r'(rgltr-m(?:in|ax)-voltage\s*=\s*)<([^>]*)>', step, body)
    return '{' + body + '}'


def translate(text):
    for old, new in LABELS.items():
        text = re.sub(r'&%s\b' % re.escape(old), '&' + new, text)
    for pattern, repl in FUNCTIONS:
        text = pattern.sub(repl, text)
    # Downstream's soc bus has one address and one size cell, mainline's
    # two: stock's SoC nodes go on a bus of their own (stockcam-glue.dtsi).
    # Setting the cells on &soc misreads every SoC node (the image resets).
    text = re.sub(r'^&soc\s*\{', '&stockcam_soc {', text, flags=re.M)
    # Our board's LDO constraints stay: stock's are for downstream's
    # regulator driver (1.100 V on PM8010 is between mainline's 8 mV steps).
    text = re.sub(r'^&vreg_\w+\s*\{[^{}]*\};[ \t]*\n', '', text, flags=re.M)
    text = re.sub(r'\binterconnects\s*=[^;]*;', tag_paths, text)
    text = NODE.sub(supply_voltages, text)
    # Our tree is a whole tree, not an overlay.
    text = re.sub(r'^/dts-v1/;\s*$|^/plugin/;\s*$', '', text, flags=re.M)
    return text


files = {
    'sun-camera.dtsi': 'sun-camera.dtsi',
    'oplus/dodge_camera_overlay_common_T1.dtsi': 'dodge-t1.dtsi',
    'oplus/dodge_actuator_pid_settings.dtsi': 'dodge-pid.dtsi',
    'oplus/ftm_camera_settings.dtsi': 'ftm_camera_settings.dtsi',  # included by T1
}
for name, dest in files.items():
    text = (src / 'camera-devicetree' / name).read_text()
    (out / 'stockcam' / dest).write_text(translate(text))

(out / 'sm8750-oneplus13-stockcam.dts').write_text('''// SPDX-License-Identifier: BSD-3-Clause
/* Generated by kernel/camera-stock/dt/make-dts.py: stock's camera stack. */
#include "sm8750-oneplus13-tof.dts"
#include <dt-bindings/clock/qcom,camcc-sun.h>
#include <dt-bindings/clock/qcom,gcc-sun.h>
#include <dt-bindings/clock/qcom,cambistmclkcc-sun.h>
#include <dt-bindings/interconnect/qcom,icc.h>
#include <dt-bindings/interconnect/qcom,sun.h>
#include <dt-bindings/regulator/qcom,rpmh-regulator-levels.h>
#include "stockcam-glue.dtsi"
#include "stockcam/sun-camera.dtsi"
#include "stockcam/dodge-t1.dtsi"
#include "stockcam/dodge-pid.dtsi"
#include "stockcam-after.dtsi"
#include "stockcam-eva.dtsi"
#include "stockcam-ipclite.dtsi"
''')
for glue in ('stockcam-glue.dtsi', 'stockcam-after.dtsi', '../eva/stockcam-eva.dtsi',
             '../synx/stockcam-ipclite.dtsi'):
    (out / Path(glue).name).write_text((here / glue).read_text())
print(f'stock camera tree sources in {out}')
