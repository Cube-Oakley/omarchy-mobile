# SM8750 CAMSS patch stack (Linux 7.3-rc2)

Apply all 47 patches in sequence with
[check-camss.sh](../../../scripts/check-camss.sh). The original 38
provide RDI raw capture and the test pattern generator. Patches
0039–0047 add board-specific support and fixes. See the
[camera guide](../../../docs/camera.md#check-the-linux-drivers) for
the 15 sensor patches and how to compile without a phone. The
[Omamobile variant](../../../docs/omamobile.md) targets a separate
7.3-rc6 kernel.

## Series

| Patches | Series | Author | Source |
|---|---|---|---|
| 0001-0002 | `fwnode_graph_for_each_endpoint_scoped()` and its CAMSS user | Frank Li | linux-next 3b696f0d04fa, aedd77ea8168 |
| 0003-0005 | CAMSS VFE fixes (vfe-17x write masters; VFE reset while another line streams), the first 3 patches of the 2026-09-28 series | Hitesh Patel | linux-next eed550a8191c, fc02156a3efb, e5d4b0e69a40; newest posting v5: lore `20260928121508.1404808-1-hitesh@ebytelogic.com` |
| 0006, 0020-0021 | sa8775p `gcc_axi_hf`; drop the qcs8300 tables | Hans de Goede | linux-next 583b27edfe66, a0f07f41c69b, 05d5f6195605 |
| 0007-0010 | CAMSS PM clocks, QCM2290 clocks, hardware version in media controller | Loic Poulain | linux-next e4a73365ec8c, 907488352d41, bf20f1372423, da70645cdfbb |
| 0011, 0014 | Glymur CAMSS compatible and CSI2 PHY compatible, from v4 | Nihal Kumar Gupta | linux-next 09d6c30d3fae, a93b9de71466; lore `20260925-glymur_camss-v4-0-d7c2983d6d7b@oss.qualcomm.com` |
| 0012-0013 | phy: qcom-mipi-csi2: Add a CSI2 MIPI DPHY driver, **v18** | Bryan O'Donoghue | https://lore.kernel.org/all/20260917-x1e-csi2-phy-v18-0-6515b5255fa9@linaro.org/ (linux-next 42b96f94929c, 772ff99404a1) |
| 0015-0019 | x1e80100 CAMSS: PHY API devices, **v20** (the phy-core part and the CAMSS part) | Bryan O'Donoghue | https://lore.kernel.org/all/20260918-b4-linux-next-25-03-13-dtsi-x1e80100-camss-v20-0-dc244e124e71@linaro.org/ (linux-next df4cdf0a63cc, 89c5ae2b1961, 2ee4e00dc1a3, 0ee6c8a921b1, ba5752445d3d) |
| 0022-0031 | media: qcom: camss: Add Kaanapali support, **v21** (patches 1-10) | Hangxiang Ma | https://lore.kernel.org/all/20261011-kaanapali-camss-v21-0-04fd28d815c6@oss.qualcomm.com/ |
| 0032-0038 | media: qcom: camss: Add SM8750 support, **v6** (newest posted) | Hangxiang Ma | https://lore.kernel.org/all/20260721-add-support-for-camss-on-sm8750-v6-0-a5f841061d18@oss.qualcomm.com/ |

The SM8750 v6 cover names older dependencies: CSI2 PHY v13, x1e80100 CAMSS
v12 and Kaanapali v15. The CSI2 PHY (v18) and the CAMSS PHY API (v20) have
since been applied for 7.4 (they are in linux-next next-20261009). Kaanapali
reached v21 on 2026-10-12, based on next-20261009. This stack uses those
newer versions. Patches 0001-0021 are the linux-next commits exactly as the
maintainers applied them, so Kaanapali v21 applies unchanged.

## Changes needed to apply

- 0001-0031: none. Every patch applies cleanly. After 0021 the CAMSS
  directory matches next-20261009, except for the skipped v4l2-subdev
  change listed under Skipped.
- 0032 (SM8750 CSI2 PHY binding): the SM8750 `items:` pair
  (`qcom,sm8750-csi2-phy`, `qcom,kaanapali-csi2-phy`) is added beside the
  merged Glymur pair.
- 0033 (SM8750 CAMSS binding): rewritten from the Kaanapali v21 schema.
  v6 still used the v15 model (`phys`/`phy-names`, CSIPHY child nodes,
  4 interconnects). The rewrite uses standalone `phy@` nodes found through
  the ports graph, 2 interconnects, and data-lanes numbered from 1. The
  compatible, addresses and headers come from v6. Both Reviewed-by tags
  are dropped, as Krzysztof asked on v6.
- 0034/0035: offsets only.
- 0036 (CSID 980): the Makefile and `camss-csid.h` context changed because
  of the gen4 to 1080 rename. The lane-count fallback (0 means 4 lanes)
  from Kaanapali v18+ CSID 1080 is also carried here.
- 0037 (VFE 980): the hunks are retargeted from `camss-vfe-gen4.c` to
  `camss-vfe-1080.c`.
- 0038 (TPG 2.3.0): the version gate is lowered to 2.3.0 in v21's reshaped
  `tpg_stream_on()`/`tpg_reset()`, and the CSID 980 TPG-mux hunk is
  re-applied by hand.

Every ported commit carries an `[omarchy port: ...]` note.

## Skipped

- linux-next 7eef49c16461 (`v4l2_subdev_client_info` in pad ops) and its
  prerequisites: a tree-wide media API change that this code does not need.
- Kaanapali v21 patches 11-14 (Kaanapali DTS).
- The x1e80100 and Glymur CAMSS binding updates (87543f1a9e89,
  8eadfa9c13f4, 1e0c8f82d710).
- "Add CCI and CAMSS support for SM8750" v2 (DT,
  `20260618-pakala-camera-v2-0-9fbb729fd242@oss.qualcomm.com`). It uses
  the pre-split binding and was used only as the reference for CSIPHY
  addresses and IRQs.

## Build (W=1, aarch64-linux-gnu, our .config + `CONFIG_PHY_QCOM_MIPI_CSI2=m`)

- `qcom-camss.ko` and `phy-qcom-mipi-csi2.ko` build with no compiler
  warnings. `drivers/phy/phy-core.o` compiles cleanly.
  `dt_binding_check` passes on the sm8750-camss, kaanapali-camss and
  x1e80100-csi2-phy schemas.
- **A new Image is needed.** 0015-0017 change the built-in `phy-core.c`
  (`CONFIG_GENERIC_PHY=y`) and export `devm_phy_get_by_of_node()`. Against
  the current vmlinux, modpost reports that symbol as undefined, so
  `qcom-camss.ko` will not load on the running kernel. 0001 changes a
  header only.
- Build with `LOCALVERSION=` (empty). The tree is a git repository now,
  and without it the release becomes `...-probe20+`.

## Known issues

- Board follow-up `0046` adds SCM's static camera QoS operation and calls it
  after SM8750 CAMNOC clocks are enabled. This phone's stock firmware owns
  those registers; direct writes are ignored. **Build and install the Image
  and CAMSS module together**: the module uses the new built-in SCM export.
  Image 74 readback, sixty 300-frame front captures and recordings from all
  four cameras passed. `0046` alone leaves rapid front/ultrawide stalls.
- Follow-up `0047` resets full CSID 980 instances with the stock software
  reset and restores capture IRQ masks cleared by that reset. It fixes the
  reproduced retained-power switching case: sixty alternating captures,
  every directed camera transition twice and a 1000-frame front stream
  passed with the original sensor autosuspend delay. Lite reset is unchanged.

- Board follow-up `0045` requires two queued buffers on SM8750 before
  starting hardware, matching CSID 980's two unconditional initial address
  updates. A bounded live trace verified that both addresses are present
  at startup. It does not resolve all intermittent capture stalls; see
  `docs/camera-plan.md` for the separate overflow/startup investigation.

- Upstream review status: Krzysztof objected to the Kaanapali fallback for
  the SM8750 PHY. The proposed alternative is a standalone
  `qcom,sm8750-csi2-phy`, which would need a new PHY driver match. Expect
  the compatible to change.
- If no CAMSS port links to a node named `phy@...`, CAMSS falls back to
  legacy PHY mode. In that mode it calls `csiphy_res_kaanapali[].hw_ops`,
  which is NULL for SM8750 and Kaanapali, and dereferences it. Wire at
  least one CSIPHY in the graph, even for TPG-only tests.
- `camss-csid-980.c` ends with a blank line, as posted in v6 (`git am`
  warns about it). `TPG_HW_VER_2_4_0` is now unused.

## DT shape (from 0032/0033 and the driver)

CAMSS `isp@ad27000`, `compatible = "qcom,sm8750-camss"`, no `phys`:

- reg/reg-names (13): csid0-2 `0xad27000/0xad2a000/0xad2d000` (0x2b00),
  csid_lite0/1 `0xad6d000/0xad72000` (0xa00), csitpg0-2
  `0xad8b000-0xad8d000` (0x400), vfe0-2 `0xac86000/0xac96000/0xaca6000`
  (0x10000), vfe_lite0/1 `0xad6e000/0xad73000` (0x3000).
- clocks (23, this order): camnoc_nrt_axi, camnoc_rt_axi, cpas_ahb
  (CAM_TOP_AHB), cpas_fast_ahb (CAM_TOP_FAST_AHB), cpas_vfe0-2
  (CAMNOC_RT_TFE_n_MAIN), cpas_vfe_lite (CAMNOC_RT_IFE_LITE), csid,
  csid_csiphy_rx, gcc_axi_hf, gcc_axi_sf (GCC_CAMERA_HF/SF_AXI), vfe0-2 and
  vfe0-2_fast_ahb (TFE_n_MAIN / TFE_n_MAIN_FAST_AHB), vfe_lite, vfe_lite_ahb,
  vfe_lite_cphy_rx, vfe_lite_csid, qdss_debug_xo.
- interrupts (10, edge rising): csid0-2 601/603/431, csid_lite0/1 605/376,
  vfe0-2 433/436/457, vfe_lite0/1 606/377.
- interconnects: `ahb` = gem_noc MASTER_APPSS_PROC -> config_noc
  SLAVE_CAMERA_CFG (active only); `hf_mnoc` = mmss_noc MASTER_CAMNOC_HF ->
  mc_virt SLAVE_EBI1.
- `iommus = <&apps_smmu 0x1c00 0x0>`.
- power-domains: ife0/1/2 = CAM_CC_TFE_0/1/2_GDSC, top =
  CAM_CC_TITAN_TOP_GDSC.
- `ports`: port@N links to CSIPHY N. Its endpoint needs `data-lanes`
  starting at 1 and `remote-endpoint` pointing at that PHY's port@1.

CSIPHY N, a sibling `phy@...` node (the name matters),
`compatible = "qcom,sm8750-csi2-phy", "qcom,kaanapali-csi2-phy"`:

- reg `0xada9000 + N*0x2000`, size 0x2000.
- IRQs 477/478/479/448/122/89 for N = 0-5.
- clocks core/timer/ahb = CAM_CC_CSIPHYn_CLK / CAM_CC_CSInPHYTIMER_CLK /
  CAM_CC_CORE_AHB_CLK.
- power-domains top/mmcx/mx = TITAN_TOP_GDSC / RPMHPD_MMCX / RPMHPD_MXC.
- `operating-points-v2` (required). The core clock runs at the OPP ceiling
  of link_freq/4, and each OPP needs two `required-opps` (mmcx, mx). camcc
  offers 266.67/400/480 MHz for the core clock; the timer clock rounds to
  400 MHz.
- `vdda-0p9-supply` and `vdda-1p2-supply`. The driver sets no load, so keep
  the LDOs in HPM.
- ports: port@0 is the sensor endpoint (D-PHY only, `data-lanes` 1-4,
  clock lane fixed at 0, optional `lane-polarities`, no split mode); port@1
  goes to CAMSS. No `#phy-cells`.

## Ours: 0039-0042

- `0039` phy: qcom-mipi-csi2: SM8750's own lane sequence (Qualcomm's
  camera-kernel v2.3.0 tables), D-PHY mode in `COMMON_CTRL0`, skew
  calibration from 1.5 Gbps, programmed in reset and released last as
  Qualcomm's driver does; matched by `qcom,sm8750-csi2-phy` ahead of the
  Kaanapali fallback, which used the X1E table. `skew_cal`, `settle`,
  `cmn_ctrl35` and `release_last` parameters for bring-up.
- `0040` csid-980: `rx_debug=1` logs the CSI-2 receiver's interrupts.
- `0041` camss: C-PHY endpoints through a PHY device; the CSID's C-PHY bit.
- `0042` phy: qcom-mipi-csi2: C-PHY on SM8750 (Qualcomm's 3-phase sequence
  and rate tables), `cphy_settle_ns`.

## Later fixes

- 0043–0044 set newer CSID clock rates and add optional frame diagnostics.
- 0045–0047 require initial buffers, configure CAMNOC QoS and reset
  retained SM8750 CSID state when opening another sensor.

See the [sensor log](../../../docs/camera-plan.md) for the ultrawide
C-PHY selection and the alternating-camera tests.
