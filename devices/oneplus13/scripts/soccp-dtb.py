#!/usr/bin/env python3
"""Give an image's embedded device tree the SoCCP as a remoteproc.

    soccp-dtb.py IN.dtb OUT.dtb

armada-os's 0556a (their SM8750 SoCCP nodes, after the vendor's sun.dtsi),
made with fdtput on an image's own tree (it has no symbol table, as in
usbc-dtb.py), with kernel/power/0011 as the driver:

  - /smp2p-soccp: the SoCCP's SMP2P edge (IPCC client 46, SMEM 617 in and
    616 out, remote pid 19), with its master-kernel and slave-kernel entries;
  - /remoteproc-soccp: qcom,sm8750-soccp-pas with the watchdog (SPI 167) and
    the q6v5 interrupts on that edge, CXO, the CX and MX domains, the aggre2
    NoC to DDR path (the driver's vote until it parks), its memory (a no-map
    region at 0x9ec00000 inside stock's reservation there), the stop state,
    the D-state register and the firmware name;
  - /soc@0/syscon@1fc0000: the TCSR block as a plain syscon, for that
    register (0x1fda000).

The output keeps the input's total size (the tree carries free space), so the
blob can replace the old one inside the kernel Image byte for byte.
"""
import subprocess
import sys

FIRMWARE = 'qcom/sm8750/oneplus13/soccp.mbn'
IPCC_SOCCP, IPCC_SMP2P = 46, 2
EDGE_RISING = 1
GIC_SPI, SOCCP_WDOG = 0, 167
RPMHPD_CX, RPMHPD_MX = 0, 8
MASTER_SOCCP_AGGR_NOC, SLAVE_EBI1, TAG_ALWAYS = 4, 1, 7
SOCCP_MEM = (0x9ec00000, 0x180000)
TCSR = (0x1fc0000, 0x30000)
DSTATE = 0x1fda000


def run(*args):
    subprocess.run(args, check=True)


def get(blob, node, prop):
    out = subprocess.run(['fdtget', '-t', 'x', blob, node, prop], capture_output=True, text=True)
    if out.returncode:
        raise SystemExit(f'{node} {prop} not found')
    return int(out.stdout.split()[0], 16)


def find(blob, compatible):
    out = subprocess.run(['fdtget', '-l', blob, '/'], capture_output=True, text=True).stdout.split()
    out += ['soc@0/' + n for n in
            subprocess.run(['fdtget', '-l', blob, '/soc@0'], capture_output=True, text=True).stdout.split()]
    for node in out:
        value = subprocess.run(['fdtget', blob, '/' + node, 'compatible'], capture_output=True, text=True).stdout
        if compatible in value.split():
            return '/' + node
    raise SystemExit(f'{compatible} not found')


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.strip().split('\n\n')[1])
    src, out = sys.argv[1], sys.argv[2]
    size = int(subprocess.run(['fdtdump', '-s', src], capture_output=True, text=True).stdout
               .split('totalsize:')[1].split()[0], 0)
    tmp = out + '.grown'
    run('cp', src, tmp)
    for node in ('/smp2p-soccp', '/remoteproc-soccp', '/soc@0/syscon@1fc0000'):
        if not subprocess.run(['fdtget', '-l', tmp, node], capture_output=True).returncode:
            raise SystemExit(f'{node} is there already')
    ipcc = get(tmp, '/soc@0/mailbox@406000', 'phandle')
    intc = get(tmp, '/soc@0/interrupt-controller@16000000', 'phandle')
    rpmhcc = get(tmp, '/soc@0/rsc@16500000/clock-controller', 'phandle')
    rpmhpd = get(tmp, '/soc@0/rsc@16500000/power-controller', 'phandle')
    aggre2 = get(tmp, find(tmp, 'qcom,sm8750-aggre2-noc'), 'phandle')
    mc_virt = get(tmp, find(tmp, 'qcom,sm8750-mc-virt'), 'phandle')
    dts = subprocess.run(['dtc', '-q', '-I', 'dtb', '-O', 'dts', tmp], capture_output=True, text=True).stdout
    used = [int(line.split('<')[1].split('>')[0], 16) for line in dts.splitlines()
            if line.strip().startswith('phandle = <')]
    out_entry, in_entry, tcsr, mem = range(max(used) + 1, max(used) + 5)

    def put(node, prop, *values, kind='x'):
        run('fdtput', '-t', kind, tmp, node, prop, *[hex(v) if kind == 'x' else v for v in values])

    def make(node):
        run('fdtput', '-c', '-p', tmp, node)

    # Its memory, inside stock's no-map reservation at 0x9eb80000.
    node = f'/reserved-memory/soccp@{SOCCP_MEM[0]:x}'
    make(node)
    run('fdtput', '-t', 'x', tmp, node, 'no-map')
    put(node, 'reg', 0, SOCCP_MEM[0], 0, SOCCP_MEM[1])
    put(node, 'phandle', mem)
    # The SMP2P edge.
    edge = '/smp2p-soccp'
    make(f'{edge}/master-kernel')
    make(f'{edge}/slave-kernel')
    put(edge, 'compatible', 'qcom,smp2p', kind='s')
    put(edge, 'interrupts-extended', ipcc, IPCC_SOCCP, IPCC_SMP2P, EDGE_RISING)
    put(edge, 'mboxes', ipcc, IPCC_SOCCP, IPCC_SMP2P)
    put(edge, 'qcom,smem', 617, 616)
    put(edge, 'qcom,local-pid', 0)
    put(edge, 'qcom,remote-pid', 19)
    put(f'{edge}/master-kernel', 'qcom,entry-name', 'master-kernel', kind='s')
    put(f'{edge}/master-kernel', '#qcom,smem-state-cells', 1)
    put(f'{edge}/master-kernel', 'phandle', out_entry)
    put(f'{edge}/slave-kernel', 'qcom,entry-name', 'slave-kernel', kind='s')
    run('fdtput', '-t', 'x', tmp, f'{edge}/slave-kernel', 'interrupt-controller')
    put(f'{edge}/slave-kernel', '#interrupt-cells', 2)
    put(f'{edge}/slave-kernel', 'phandle', in_entry)
    # The TCSR block, for the D-state register.
    node = f'/soc@0/syscon@{TCSR[0]:x}'
    make(node)
    put(node, 'compatible', 'syscon', kind='s')
    put(node, 'reg', 0, TCSR[0], 0, TCSR[1])
    put(node, 'phandle', tcsr)
    # The remoteproc.
    rproc = '/remoteproc-soccp'
    make(rproc)
    put(rproc, 'compatible', 'qcom,sm8750-soccp-pas', kind='s')
    put(rproc, 'interrupts-extended', intc, GIC_SPI, SOCCP_WDOG, EDGE_RISING,
        *[v for bit in range(4) for v in (in_entry, bit, EDGE_RISING)])
    put(rproc, 'interrupt-names', 'wdog', 'fatal', 'ready', 'handover', 'stop-ack', kind='s')
    put(rproc, 'clocks', rpmhcc, 0)
    put(rproc, 'clock-names', 'xo', kind='s')
    put(rproc, 'power-domains', rpmhpd, RPMHPD_CX, rpmhpd, RPMHPD_MX)
    put(rproc, 'power-domain-names', 'cx', 'mx', kind='s')
    put(rproc, 'interconnects', aggre2, MASTER_SOCCP_AGGR_NOC, TAG_ALWAYS, mc_virt, SLAVE_EBI1, TAG_ALWAYS)
    put(rproc, 'memory-region', mem)
    put(rproc, 'qcom,smem-states', out_entry, 0)
    put(rproc, 'qcom,smem-state-names', 'stop', kind='s')
    put(rproc, 'qcom,soccp-dstate', tcsr, DSTATE - TCSR[0])
    put(rproc, 'firmware-name', FIRMWARE, kind='s')
    # Back to the input's size, to fit its place in the Image.
    run('dtc', '-q', '-I', 'dtb', '-O', 'dtb', '-S', str(size), '-o', out, tmp)
    run('rm', tmp)
    print(f'{out}: SoCCP remoteproc, SMP2P edge, TCSR syscon; phandles {hex(out_entry)}..{hex(mem)}; {size} bytes')


if __name__ == '__main__':
    main()
