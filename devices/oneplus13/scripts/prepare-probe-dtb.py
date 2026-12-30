#!/usr/bin/env python3
"""Prepare a RAM probe tree using a local CPH2655 stock DT capture.

Requires fdtget, fdtput and dtc. Output must remain in ignored out/ because the
memory map is derived from a particular handset and firmware build.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess


def get(blob, node, prop=None):
    args = ["fdtget", "-t", "x", str(blob), node, prop] if prop else ["fdtget", "-l", str(blob), node]
    return subprocess.check_output(args, text=True).split()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiled-board", type=Path, required=True)
    parser.add_argument("--stock-dtb", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--gpu", action="store_true", help="Retain and verify the stock GPU ZAP reservation")
    parser.add_argument("--adsp", action="store_true", help="Retain and verify this firmware's ADSP and ADSP DT reservations")
    parser.add_argument("--cdsp", action="store_true",
                        help="Retain and verify CDSP, its DT and global-sync reservations; does not enable CDSP")
    parser.add_argument("--fastrpc", action="store_true", help="Keep the stock-matched 12 MiB dynamic ADSP RPC DMA pool")
    parser.add_argument("--mpss", action="store_true",
                        help="Retain and verify the modem's stock reservations and the board's rmtfs region")
    parser.add_argument("--video", action="store_true",
                        help="Retain and verify the video codec's (Iris) stock firmware reservation")
    parser.add_argument("--camera", action="store_true",
                        help="Retain stock's camera and EVA firmware reservations and IPCLite's "
                             "shared memory (stock's camera stack, kernel/camera-stock)")
    args = parser.parse_args()
    if args.fastrpc and not args.adsp:
        parser.error("FastRPC requires the verified ADSP profile")
    stock, out = args.stock_dtb, args.output.resolve()
    root = Path(__file__).resolve().parents[3]
    subprocess.run(["git", "check-ignore", "-q", str(out)], cwd=root, check=True)
    if out.exists():
        parser.error("Output already exists; use a new probe artifact")
    model = subprocess.check_output(["fdtget", "-t", "s", str(stock), "/", "model"], text=True)
    if "Sun MTP,dodge" not in model:
        parser.error("Expected a captured dodge stock tree; independently verify CPH2655/project 23893")
    out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(args.compiled_board, out)

    def put(node, prop, values):
        subprocess.run(["fdtput", "-t", "x", str(out), node, prop] + values, check=True)

    retained = {0x81C60000: (0x20000, "aop-cmd-db@81c60000"),
                0x81D00000: (0x200000, "smem@81d00000")}
    if args.gpu:
        retained[0x9B09A000] = (0x2000, "gpu-micro-code@9b09a000")
    if args.adsp:
        retained[0x9ED80000] = (0x80000, "q6-adsp-dtb@9ed80000")
        retained[0x9EE00000] = (0x5080000, "adspslpi@9ee00000")
    if args.cdsp:
        retained[0x9D200000] = (0x1900000, "cdsp@9d200000")
        retained[0x9EB00000] = (0x80000, "q6-cdsp-dtb@9eb00000")
        retained[0x82600000] = (0x100000, "global-sync@82600000")
    if args.video:
        retained[0x9C300000] = (0x800000, "video@9c300000")
    if args.camera:
        retained[0x9B300000] = (0x800000, "camera@9b300000")
        retained[0x9BB00000] = (0x800000, "camera-2@9bb00000")
        retained[0x9CB00000] = (0x700000, "cvp@9cb00000")	# EVA, which stock's camera pipelines use
        retained[0x82600000] = (0x100000, "global-sync@82600000")	# IPCLite: synx for EVA and the ICP
    if args.mpss:
        retained[0x84A00000] = (0x4900000, "dsm-partition-1@84a00000")
        retained[0x89300000] = (0xA80000, "dsm-partition-2@89300000")
        retained[0x8BA00000] = (0xF600000, "mpss@8ba00000")
        retained[0x9B000000] = (0x80000, "q6-mpss-dtb@9b000000")
        retained[0x9B080000] = (0x10000, "ipa-fw@9b080000")
    # The board's own regions, absent from the stock tree: Android allocates
    # its remote-storage buffer dynamically. They must not touch stock carveouts.
    own = {}
    if args.mpss:
        own[0xD7C00000] = (0x400000, "rmtfs@d7c00000")
        own[0xBFE000000] = (0x200000, "ramoops@bfe000000")
    for address, (size, node) in own.items():
        cells = [int(x, 16) for x in get(out, "/reserved-memory/" + node, "reg")]
        if cells != [address >> 32, address & 0xFFFFFFFF, size >> 32, size & 0xFFFFFFFF]:
            raise RuntimeError("Compiled board region changed: " + node)
    for address, (size, node) in retained.items():
        cells = [int(x, 16) for x in get(out, "/reserved-memory/" + node, "reg")]
        if cells != [0, address, 0, size]:
            raise RuntimeError("Compiled consumer reservation changed: " + node)
    dynamic = []
    if args.fastrpc:
        dynamic = ["adsp-rpc-remote-heap"]
        props = {"size": ["0", "c00000"], "alignment": ["0", "400000"],
                 "alloc-ranges": ["0", "0", "0", "ffffffff"]}
        for prop, expected in props.items():
            for blob, node in [(out, "/reserved-memory/adsp-rpc-remote-heap"),
                               (stock, "/reserved-memory/adsp_heap_region")]:
                if get(blob, node, prop) != expected:
                    raise RuntimeError("ADSP dynamic DMA pool mismatch: " + prop)
        for blob, node in [(out, "/reserved-memory/adsp-rpc-remote-heap"),
                           (stock, "/reserved-memory/adsp_heap_region")]:
            if subprocess.check_output(["fdtget", "-t", "s", str(blob), node,
                                        "compatible"], text=True).strip() != "shared-dma-pool":
                raise RuntimeError("ADSP pool must be shared-dma-pool")
            get(blob, node, "reusable")
        node = "/soc@0/remoteproc@6800000/glink-edge/fastrpc"
        if get(out, node, "memory-region") != get(out, "/reserved-memory/adsp-rpc-remote-heap", "phandle"):
            raise RuntimeError("FastRPC DMA pool reference mismatch")
        banks = set(get(out, node))
        smmu = get(out, "/soc@0/iommu@15000000", "phandle")
        if banks == {"compute-cb@5"}:  # Historical single-bank sensor profile.
            expected = {5: None}
        elif banks == {"compute-cb@3", "compute-cb@4", "compute-cb@5"}:
            get(out, node, "qcom,static-pd-contexts")
            expected = {3: 1, 4: 3, 5: 2}
        else:
            raise RuntimeError("Unexpected FastRPC context-bank set")
        for sid, pd_type in expected.items():
            bank = node + f"/compute-cb@{sid}"
            if get(out, bank, "iommus") != smmu + [f"{0x1000 + sid:x}", "80"] + smmu + [f"{0x1040 + sid:x}", "20"]:
                raise RuntimeError("FastRPC IOMMU streams differ from stock")
            if pd_type is not None and get(out, bank, "pd-type") != [str(pd_type)]:
                raise RuntimeError("FastRPC process type differs from stock")
        if get(out, node, "qcom,vmids") != ["16", "25"]:
            raise RuntimeError("Sensor FastRPC memory owners differ from stock")
    # Consumers are enabled only with their checked stock reservations,
    # preserving the phandles used by their loaders.
    for node in get(out, "/reserved-memory"):
        if node not in dynamic + [value[1] for value in retained.values()] + [value[1] for value in own.values()]:
            subprocess.run(["fdtput", "-r", str(out), "/reserved-memory/" + node], check=True)
    regions = []
    found = set()
    for node in get(stock, "/reserved-memory"):
        result = subprocess.run(["fdtget", "-t", "x", str(stock), "/reserved-memory/" + node, "reg"],
                                capture_output=True, text=True)
        if result.returncode:
            continue  # Dynamic Android allocations do not carry fixed addresses.
        cells = result.stdout.split()
        if len(cells) % 4:
            raise RuntimeError("Unexpected reservation cell count")
        for offset in range(0, len(cells), 4):
            hi, lo, shi, slo = [int(x, 16) for x in cells[offset:offset + 4]]
            address, size = (hi << 32) | lo, (shi << 32) | slo
            if address in retained:
                expected = retained[address][0]
                if size != expected:
                    raise RuntimeError("Stock consumer reservation size changed")
                found.add(address)
                continue
            if size:
                regions.append((address, address + size))
    if found != retained.keys():
        raise RuntimeError("Stock consumer reservation missing")
    for begin, end in regions:
        for address, (size, _) in list(retained.items()) + list(own.items()):
            if begin < address + size and end > address:
                raise RuntimeError("Stock reservation overlaps a retained or board region")
    if args.gpu:
        phandle = get(out, "/reserved-memory/gpu-micro-code@9b09a000", "phandle")
        if get(out, "/soc@0/gpu@3d00000/zap-shader", "memory-region") != phandle:
            raise RuntimeError("GPU ZAP reservation reference mismatch")
    if args.adsp:
        adsp_regions = (get(out, "/reserved-memory/adspslpi@9ee00000", "phandle") +
                        get(out, "/reserved-memory/q6-adsp-dtb@9ed80000", "phandle"))
        if get(out, "/soc@0/remoteproc@6800000", "memory-region") != adsp_regions:
            raise RuntimeError("ADSP reservation reference mismatch")
    if args.cdsp:
        cdsp_regions = []
        for node in ("cdsp@9d200000", "q6-cdsp-dtb@9eb00000", "global-sync@82600000"):
            get(out, "/reserved-memory/" + node, "no-map")
            cdsp_regions += get(out, "/reserved-memory/" + node, "phandle")
        if get(out, "/soc@0/remoteproc@32300000", "memory-region") != cdsp_regions:
            raise RuntimeError("CDSP reservation reference mismatch")
    if args.video:
        if get(out, "/soc@0/video-codec@aa00000", "memory-region") != get(out, "/reserved-memory/video@9c300000", "phandle"):
            raise RuntimeError("Video codec reservation reference mismatch")
    if args.mpss:
        mpss_regions = []
        for node in ("mpss@8ba00000", "q6-mpss-dtb@9b000000",
                     "dsm-partition-1@84a00000", "dsm-partition-2@89300000"):
            mpss_regions += get(out, "/reserved-memory/" + node, "phandle")
        if get(out, "/soc@0/remoteproc@4080000", "memory-region") != mpss_regions:
            raise RuntimeError("Modem reservation reference mismatch")
        if get(out, "/soc@0/ipa@3f40000", "memory-region") != get(out, "/reserved-memory/ipa-fw@9b080000", "phandle"):
            raise RuntimeError("IPA firmware reservation reference mismatch")
        if subprocess.check_output(["fdtget", "-t", "s", str(out), "/reserved-memory/rmtfs@d7c00000",
                                    "compatible"], text=True).strip() != "qcom,rmtfs-mem":
            raise RuntimeError("rmtfs region must be qcom,rmtfs-mem")
    merged = []
    for begin, end in sorted(regions):
        if merged and begin <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(end, merged[-1][1]))
        else:
            merged.append((begin, end))
    for begin, end in merged:
        node = f"/reserved-memory/stock@{begin:x}"
        subprocess.run(["fdtput", "-c", str(out), node], check=True)
        put(node, "reg", [f"{begin >> 32:x}", f"{begin & 0xffffffff:x}",
                          f"{(end-begin) >> 32:x}", f"{(end-begin) & 0xffffffff:x}"])
        subprocess.run(["fdtput", str(out), node, "no-map"], check=True)
    put("/memory@a0000000", "reg", get(stock, "/memory", "reg"))
    subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dtb", "-p", "65536", "-o", str(out), str(out)], check=True)
    out.with_suffix(".reservations.json").write_text(json.dumps(merged, indent=2) + "\n")


if __name__ == "__main__":
    main()
