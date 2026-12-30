#!/usr/bin/env python3
"""Give an image's embedded device tree the USB-C port (desktop mode, stage 1).

    usbc-dtb.py IN.dtb OUT.dtb

The embedded trees carry no symbol table, so kernel/sm8750-oneplus13-usbc.dts
cannot be applied as an overlay; this makes the same changes with fdtput on
an image's own tree (docs/desktop-mode.md), so nothing else in it changes:

  - pmic-glink gets the usb-c-connector: port 0 (USB 2) to the controller,
    port 1 (SuperSpeed) to the combo PHY, port 2 (SBU) to the WCD939x switch,
    so UCSI can switch the controller's role and the altmode client can
    steer the PHY and the switch;
  - I2C3 (qupv3_se3) on, with the WCD9395's USB-SS block at 0x0e (L15B);
  - the USB3/DP combo PHY on (L2D 0.88 V, L3G 1.2 V, as on the MTP and
    stock);
  - DisplayPort 0 on, with its link rates;
  - the controller dual-role (OTG): it stays a USB 2 device towards a
    computer, and becomes a USB 2 host when UCSI says so. Stage 1 keeps its
    PHYs as they are (USB 2, UTMI as the PIPE clock), so the USB link that
    development runs over does not depend on the new parts.

The PHY, Type-C and altmode drivers are modules: start-ram-desktop.sh loads
them before the panel, as the display waits for DisplayPort's chain.
"""
import subprocess
import sys

CONNECTOR = '/pmic-glink/connector@0'
USB = '/soc@0/usb@a600000'
PHY = '/soc@0/phy@88e8000'
DP = '/soc@0/display-subsystem@ae00000/displayport-controller@af54000'
L15B, L2D, L3G = 0xd4, 0xab, 0xac
# Link rates in Hz, as 64-bit values (two cells each).
LINK_RATES = [1620000000, 2700000000, 5400000000, 8100000000]


def run(*args):
    subprocess.run(args, check=True)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.strip().split('\n\n')[1])
    src, out = sys.argv[1], sys.argv[2]
    run('cp', src, out)
    # Where the nodes are in this tree (the QUP wrapper's address may differ).
    paths = subprocess.run(['fdtget', '-l', out, '/soc@0'], capture_output=True, text=True).stdout.split()
    wrapper = next((p for p in paths if p.startswith('geniqup@') and
                    'i2c@a8c000' in subprocess.run(['fdtget', '-l', out, f'/soc@0/{p}'],
                                                   capture_output=True, text=True).stdout.split()), None)
    if wrapper is None:
        raise SystemExit('i2c@a8c000 not found')
    i2c = f'/soc@0/{wrapper}/i2c@a8c000'
    for node in (USB, PHY, DP, i2c, '/pmic-glink'):
        if subprocess.run(['fdtget', '-l', out, node], capture_output=True).returncode:
            raise SystemExit(f'{node} not found')
    # New phandles above the tree's highest.
    dts = subprocess.run(['dtc', '-q', '-I', 'dtb', '-O', 'dts', out], capture_output=True, text=True).stdout
    used = [int(line.split('<')[1].split('>')[0], 16) for line in dts.splitlines()
            if line.strip().startswith('phandle = <')]
    nxt = max(used) + 1
    usb_hs, phy_ss, con_hs, con_ss, con_sbu, wcd_sbu = range(nxt, nxt + 6)

    def put(node, prop, *values, kind='x'):
        run('fdtput', '-t', kind, out, node, prop, *[hex(v) if kind == 'x' else v for v in values])

    def make(node):
        run('fdtput', '-c', '-p', out, node)

    # The connector under pmic-glink.
    put('/pmic-glink', '#address-cells', 1)
    put('/pmic-glink', '#size-cells', 0)
    make(CONNECTOR)
    put(CONNECTOR, 'compatible', 'usb-c-connector', kind='s')
    put(CONNECTOR, 'reg', 0)
    put(CONNECTOR, 'power-role', 'dual', kind='s')
    put(CONNECTOR, 'data-role', 'dual', kind='s')
    make(f'{CONNECTOR}/ports')
    put(f'{CONNECTOR}/ports', '#address-cells', 1)
    put(f'{CONNECTOR}/ports', '#size-cells', 0)
    for port, mine, theirs in ((0, con_hs, usb_hs), (1, con_ss, phy_ss), (2, con_sbu, wcd_sbu)):
        node = f'{CONNECTOR}/ports/port@{port}'
        make(f'{node}/endpoint')
        put(node, 'reg', port)
        put(f'{node}/endpoint', 'remote-endpoint', theirs)
        put(f'{node}/endpoint', 'phandle', mine)
    # The controller's USB 2 endpoint, and dual role.
    put(f'{USB}/ports/port@0/endpoint', 'remote-endpoint', con_hs)
    put(f'{USB}/ports/port@0/endpoint', 'phandle', usb_hs)
    put(USB, 'dr_mode', 'otg', kind='s')
    # The combo PHY.
    put(PHY, 'vdda-phy-supply', L2D)
    put(PHY, 'vdda-pll-supply', L3G)
    put(PHY, 'status', 'okay', kind='s')
    put(f'{PHY}/ports/port@0/endpoint', 'remote-endpoint', con_ss)
    put(f'{PHY}/ports/port@0/endpoint', 'phandle', phy_ss)
    # The WCD939x USB-SS switch on I2C3.
    put(i2c, 'status', 'okay', kind='s')
    mux = f'{i2c}/typec-mux@e'
    make(f'{mux}/ports/port@0/endpoint')
    run('fdtput', '-t', 's', out, mux, 'compatible', 'qcom,wcd9395-usbss', 'qcom,wcd9390-usbss')
    put(mux, 'reg', 0xe)
    put(mux, 'vdd-supply', L15B)
    run('fdtput', '-t', 'x', out, mux, 'mode-switch')
    run('fdtput', '-t', 'x', out, mux, 'orientation-switch')
    put(f'{mux}/ports', '#address-cells', 1)
    put(f'{mux}/ports', '#size-cells', 0)
    put(f'{mux}/ports/port@0', 'reg', 0)
    put(f'{mux}/ports/port@0/endpoint', 'remote-endpoint', con_sbu)
    put(f'{mux}/ports/port@0/endpoint', 'phandle', wcd_sbu)
    # DisplayPort 0.
    put(DP, 'status', 'okay', kind='s')
    cells = []
    for rate in LINK_RATES:
        cells += [rate >> 32, rate & 0xffffffff]
    put(f'{DP}/ports/port@1/endpoint', 'link-frequencies', *cells)
    print(f'{out}: connector, WCD939x on {i2c}, combo PHY, DP 0, OTG; phandles {hex(nxt)}..{hex(nxt + 5)}')


if __name__ == '__main__':
    main()
