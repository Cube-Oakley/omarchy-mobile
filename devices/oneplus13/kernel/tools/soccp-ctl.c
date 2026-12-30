// SPDX-License-Identifier: GPL-2.0
/*
 * soccp-ctl: bring-up tool. Drives the SoCCP's D-state as stock's PAS
 * driver does (rproc_set_state): in the APPS entry "master-kernel" of the
 * APPS-to-SoCCP SMP2P item (SMEM 616, remote pid 19), bit 9 "sleep" asks
 * for D3 and bit 10 "wakeup" for D0 (mask 0x600); the SoCCP reports in TCSR
 * 0x1fda000 (2 D0, 4 D1, 8 D3). The image's IPCC has no channel to spare for
 * an SMP2P edge added after boot (it sizes its table from the devicetree at
 * probe), so this writes the SMP2P item itself and rings the SoCCP's
 * doorbell directly: IPCC send register, client 46, signal 2 (SMP2P).
 * Load it after soccp-boot. state: 0 asks for D3, 1 for D0, reading reads
 * the register; items: both SMP2P items' entries.
 */
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/soc/qcom/smem.h>
#include <linux/string.h>

#define SOCCP_DSTATE	0x1fda000
#define SOCCP_D0	0x2
#define SOCCP_D1	0x4
#define SOCCP_D3	0x8
#define SOCCP_STATE_MASK 0x600
#define SOCCP_WAKEUP_BIT 10
#define SOCCP_SLEEP_BIT	9
#define SOCCP_PID	19
#define SMEM_IN		617	/* SoCCP to APPS */
#define SMEM_OUT	616	/* APPS to SoCCP */
#define IPCC_BASE	0x406000
#define IPCC_SEND_ID	0x0c
#define IPCC_SOCCP_SMP2P ((46 << 16) | 2)

#define SMP2P_MAGIC	0x504d5324
#define SMP2P_MAX_ENTRY	16

struct smp2p_item {
	u32 magic;
	u8 version;
	unsigned features:24;
	u16 local_pid;
	u16 remote_pid;
	u16 total_entries;
	u16 valid_entries;
	u32 flags;
	struct {
		u8 name[16];
		u32 value;
	} entries[SMP2P_MAX_ENTRY];
} __packed;

static void __iomem *dreg, *ipcc;
static struct smp2p_item *out;
static u32 *entry;

static void kick(void)
{
	wmb();
	writel(IPCC_SOCCP_SMP2P, ipcc + IPCC_SEND_ID);
}

static int request_state(bool on)
{
	u32 val;
	int ret;

	*entry = (*entry & ~SOCCP_STATE_MASK) | BIT(on ? SOCCP_WAKEUP_BIT : SOCCP_SLEEP_BIT);
	kick();
	ret = readl_poll_timeout(dreg, val, val & (on ? SOCCP_D0 | SOCCP_D1 : SOCCP_D3), 100, 2000000);
	pr_info("soccp-ctl: asked for %s: D-state 0x%x%s\n", on ? "D0" : "D3", val,
		ret ? " (timed out)" : "");
	return ret;
}

static int state_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int ret = kstrtobool(val, &on);

	return ret ?: request_state(on);
}

static int state_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "0x%x\n", readl(dreg));
}

static const struct kernel_param_ops state_ops = { .set = state_set, .get = state_get };
module_param_cb(state, &state_ops, NULL, 0644);

static int show_item(char *buf, int n, const char *what, struct smp2p_item *item)
{
	int i;

	if (IS_ERR_OR_NULL(item))
		return n + sysfs_emit_at(buf, n, "%s: none\n", what);
	n += sysfs_emit_at(buf, n, "%s: magic %08x version %u features %x pid %u->%u entries %u/%u flags %x\n",
			   what, item->magic, item->version, item->features, item->local_pid,
			   item->remote_pid, item->valid_entries, item->total_entries, item->flags);
	for (i = 0; i < item->valid_entries && i < SMP2P_MAX_ENTRY; i++)
		n += sysfs_emit_at(buf, n, "  %.16s = 0x%x\n", item->entries[i].name,
				   item->entries[i].value);
	return n;
}

static int items_get(char *buf, const struct kernel_param *kp)
{
	int n = show_item(buf, 0, "in", qcom_smem_get(SOCCP_PID, SMEM_IN, NULL));

	return show_item(buf, n, "out", out);
}

static const struct kernel_param_ops items_ops = { .get = items_get };
module_param_cb(items, &items_ops, NULL, 0444);

static int __init soccp_ctl_init(void)
{
	struct smp2p_item *in;
	int i, ret;

	dreg = ioremap(SOCCP_DSTATE, 4);
	ipcc = ioremap(IPCC_BASE, 0x1000);
	if (!dreg || !ipcc) {
		ret = -ENOMEM;
		goto unmap;
	}
	ret = qcom_smem_alloc(SOCCP_PID, SMEM_OUT, sizeof(*out));
	if (ret < 0 && ret != -EEXIST)
		goto unmap;
	out = qcom_smem_get(SOCCP_PID, SMEM_OUT, NULL);
	if (IS_ERR(out)) {
		ret = PTR_ERR(out);
		goto unmap;
	}
	if (out->magic != SMP2P_MAGIC) {
		in = qcom_smem_get(SOCCP_PID, SMEM_IN, NULL);
		memset(out, 0, sizeof(*out));
		out->magic = SMP2P_MAGIC;
		out->local_pid = 0;
		out->remote_pid = SOCCP_PID;
		out->total_entries = SMP2P_MAX_ENTRY;
		out->features = 1;	/* SSR ack */
		wmb();
		out->version = !IS_ERR(in) && in->version && in->version <= 2 ? in->version : 2;
	}
	for (i = 0; i < out->valid_entries; i++)
		if (!strncmp(out->entries[i].name, "master-kernel", 16))
			break;
	if (i == out->valid_entries) {
		if (i >= SMP2P_MAX_ENTRY) {
			ret = -ENOSPC;
			goto unmap;
		}
		strscpy(out->entries[i].name, "master-kernel", 16);
		out->entries[i].value = 0;
		wmb();
		out->valid_entries++;
	}
	entry = &out->entries[i].value;
	kick();
	pr_info("soccp-ctl: SMP2P item up (entry %d), D-state 0x%x\n", i, readl(dreg));
	return 0;
unmap:
	if (ipcc)
		iounmap(ipcc);
	if (dreg)
		iounmap(dreg);
	return ret;
}

static void __exit soccp_ctl_exit(void)
{
	iounmap(ipcc);
	iounmap(dreg);
}

module_init(soccp_ctl_init);
module_exit(soccp_ctl_exit);
MODULE_DESCRIPTION("SoCCP D-state requests over SMP2P (bring-up)");
MODULE_LICENSE("GPL");
