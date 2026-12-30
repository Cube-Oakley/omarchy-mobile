#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the CPH2655 front-camera graph in compiled DTBs, without a phone."""
import argparse
from pathlib import Path
from struct import pack
import libfdt

GATES = ('front_regulators', 'i2c9', 'front_camera', 'csiphy4', 'camss')


def read_tree(file):
    """Flatten an FDT by absolute path, ignoring node and property order."""
    fdt = libfdt.Fdt(file.read_bytes())
    tree = {}

    def visit(node, path):
        props = tree[path] = {}
        pos = fdt.first_property_offset(node, libfdt.QUIET_NOTFOUND)
        while pos >= 0:
            prop = fdt.get_property_by_offset(pos)
            props[prop.name] = bytes(prop)
            pos = fdt.next_property_offset(pos, libfdt.QUIET_NOTFOUND)
        child = fdt.first_subnode(node, libfdt.QUIET_NOTFOUND)
        while child >= 0:
            visit(child, path.rstrip('/') + '/' + fdt.get_name(child))
            child = fdt.next_subnode(child, libfdt.QUIET_NOTFOUND)

    visit(0, '/')
    return tree


def check(before, after):
    def expect(actual, wanted, what):
        if actual != wanted:
            raise ValueError(f'{what}: expected {wanted!r}, found {actual!r}')

    def node(label):
        return before['/__symbols__'][label].rstrip(b'\0').decode()

    def handle(label):
        return int.from_bytes(before[node(label)]['phandle'], 'big')

    def cells(label, prop, *values):
        expect(after[node(label)][prop], pack(f'>{len(values)}I', *values),
               f'{label}.{prop}')

    # The overlay must flip exactly these five status properties. A new
    # property, altered buffer reservation or change elsewhere also fails.
    expected = {path: attrs.copy() for path, attrs in before.items()}
    for label in GATES:
        attrs = expected[node(label)]
        expect(attrs.get('status'), b'disabled\0', label)
        attrs['status'] = b'okay\0'
    for path in sorted(expected.keys() | after.keys()):
        if expected.get(path) != after.get(path):
            raise ValueError(f'Unexpected overlay change or missing enable at {path}')

    for label, status in [('spi9', 'disabled'), ('gpi_dma2', 'okay'), ('qupv3_2', 'okay')]:
        expect(after[node(label)]['status'], status.encode() + b'\0', label)
    sensor = 'front_camera'
    expect(node(sensor), node('i2c9') + '/camera@10', 'I2C address')
    expect(after[node(sensor)]['compatible'], b'sony,imx615\0', 'sensor')
    cells('i2c9', 'clock-frequency', 400000)
    cells(sensor, 'reg', 0x10)
    cells(sensor, 'clocks', handle('cambistmclkcc'), 8)  # MCLK4
    cells(sensor, 'assigned-clocks', handle('cambistmclkcc'), 8)
    cells(sensor, 'assigned-clock-rates', 19_200_000)
    cells(sensor, 'power-domains', handle('camcc'), 0)  # TITAN_TOP_GDSC
    cells(sensor, 'reset-gpios', handle('tlmm'), 7, 1)
    cells(sensor, 'pinctrl-0', handle('cam_front_default'))
    cells(sensor, 'orientation', 0)
    cells(sensor, 'rotation', 90)
    for rail, label, low, high in [('vio', 'vreg_l5m_1p8', 1800000, 1800000),
                                    ('vdig', 'vreg_l1m_1p1', 1104000, 1104000),
                                    ('vana', 'vreg_l3m_2p8', 2800000, 2904000)]:
        cells(sensor, rail + '-supply', handle(label))
        cells(label, 'regulator-min-microvolt', low)
        cells(label, 'regulator-max-microvolt', high)
    cells('csiphy4', 'vdda-0p9-supply', handle('vreg_l3i_0p88'))
    cells('csiphy4', 'vdda-1p2-supply', handle('vreg_l3g_1p2'))
    cells('camss', 'iommus', handle('apps_smmu'), 0x1c00, 0)
    ports = node('camss') + '/ports/'
    expect([path for path in after if path.startswith(ports) and '/' not in path[len(ports):]],
           [ports + 'port@4'], 'CAMSS ports')
    cells('front_out', 'link-frequencies', 0, 709_250_000)
    cells('csiphy4_in', 'bus-type', 4)  # D-PHY
    for label in ('front_out', 'csiphy4_in', 'camss_csiphy4_ep'):
        cells(label, 'data-lanes', 1, 2, 3, 4)
    for a, b in [('front_out', 'csiphy4_in'), ('csiphy4_out', 'camss_csiphy4_ep')]:
        cells(a, 'remote-endpoint', handle(b))
        cells(b, 'remote-endpoint', handle(a))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disabled', type=Path)
    parser.add_argument('enabled', type=Path)
    args = parser.parse_args()
    check(read_tree(args.disabled), read_tree(args.enabled))
    print('Five enable flags changed. IMX615, CSIPHY4 and CAMSS wiring checks passed.')
