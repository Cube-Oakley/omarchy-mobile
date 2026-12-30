// SPDX-License-Identifier: GPL-2.0-only
/* Optional private OnePlus 13 speaker/VI graph; stock assets stay external. */
#include <linux/crc32.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/sizes.h>
#include <linux/unaligned.h>
#include "audioreach.h"
#include "q6apm.h"
#include "q6apm-speaker.h"
#include "q6apm-voice.h"

static char *speaker_firmware;
module_param(speaker_firmware, charp, 0444);
MODULE_PARM_DESC(speaker_firmware, "Private CPH2655 combined speaker/VI firmware; reserves BE 18/19");
static bool speaker_poisoned;
static DEFINE_MUTEX(speaker_lock);
static struct audioreach_graph *speaker_active;

static bool speaker_nlc_registered;

static int speaker_register_nlc(struct q6apm *apm)
{
	/* Matching CPH2655 ACDB registration: generic CAPIv3 NLC module. */
	static const char filename[] = "nlc_bgth_v1_5.so";
	static const char tag[] = "nlc";
	u32 size = ALIGN(32 + sizeof(filename) + sizeof(tag), 4);
	struct gpr_pkt *pkt;
	u8 *p;
	int ret = 0;

	mutex_lock(&speaker_lock);
	if (speaker_nlc_registered)
		goto out;
	pkt = audioreach_alloc_cmd_pkt(size, 0x0100101e, 0,
				      GPR_APM_MODULE_IID, AMDB_MODULE_INSTANCE_ID);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		goto out;
	}
	p = (u8 *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE;
	put_unaligned_le32(2, p); /* ADSP */
	put_unaligned_le32(1, p + 4); /* One module */
	put_unaligned_le32(1, p + 8); /* Registration structure version */
	put_unaligned_le16(2, p + 12); /* CAPI */
	put_unaligned_le16(3, p + 14); /* CAPIv3 */
	put_unaligned_le32(2, p + 16); /* Generic module */
	put_unaligned_le32(0x11000000, p + 20);
	put_unaligned_le16(sizeof(filename), p + 24);
	put_unaligned_le16(sizeof(tag), p + 26);
	memcpy(p + 32, filename, sizeof(filename));
	memcpy(p + 32 + sizeof(filename), tag, sizeof(tag));
	ret = q6apm_send_cmd_sync(apm, pkt, 0);
	kfree(pkt);
	dev_info(apm->dev, "Speaker NLC AMDB registration: %d\n", ret);
	if (!ret)
		speaker_nlc_registered = true;
	else
		WRITE_ONCE(speaker_poisoned, true);
out:
	mutex_unlock(&speaker_lock);
	return ret;
}

static bool speaker_params_valid(const u8 *data, size_t size)
{
	while (size) {
		u32 length;

		if (size < 16)
			return false;
		length = get_unaligned_le32(data + 8);
		if (length > size - 16 || get_unaligned_le32(data + 12))
			return false;
		length = ALIGN(length + 16, 8);
		if (length > size)
			return false;
		data += length;
		size -= length;
	}
	return true;
}

int q6apm_speaker_load(struct audioreach_graph *graph)
{
	struct q6apm_speaker *s;
	const u8 *h, *body;
	size_t remaining;
	int ret;

	if (!speaker_firmware || !*speaker_firmware)
		return 0;
	/* Speaker RX owns the physical VI source; never open a duplicate. */
	if (graph->id == 19)
		return -EBUSY;
	/* Stock receiver SG b000016a has no speaker-protection chain. */
	if (graph->id != 18 || q6apm_voice_uses_receiver())
		return 0;
	if (READ_ONCE(speaker_poisoned))
		return -EIO;
	s = kzalloc_obj(*s);
	if (!s)
		return -ENOMEM;
	ret = request_firmware(&s->fw, speaker_firmware, graph->apm->dev);
	if (ret)
		goto fail;
	h = s->fw->data;
	ret = -EINVAL;
	if (s->fw->size < 48 || s->fw->size > SZ_64K ||
	    memcmp(h, "ARSPEAK1", 8) || get_unaligned_le32(h + 8) != 1 ||
	    get_unaligned_le32(h + 12) != 18 || get_unaligned_le32(h + 16) != 2 ||
	    get_unaligned_le32(h + 32) > 1 || get_unaligned_le32(h + 36))
		goto fail;
	body = h + 40;
	remaining = s->fw->size - 40;
	if ((crc32_le(~0, body, remaining) ^ ~0) != get_unaligned_le32(h + 28) ||
	    get_unaligned_le32(body) != 0x4006 ||
	    get_unaligned_le32(body + 4) != 0xb00000d5)
		goto fail;
	s->sgs = (const __le32 *)body;
	s->open_size = get_unaligned_le32(h + 20);
	s->setup_size = get_unaligned_le32(h + 24);
	remaining -= 8;
	if (!s->open_size || !s->setup_size || s->open_size > remaining ||
	    s->setup_size != remaining - s->open_size)
		goto fail;
	s->open = body + 8;
	s->setup = body + 8 + s->open_size;
	if (!speaker_params_valid(s->open, s->open_size) ||
	    !speaker_params_valid(s->setup, s->setup_size))
		goto fail;
	if (get_unaligned_le32(h + 32)) {
		ret = speaker_register_nlc(graph->apm);
		if (ret)
			goto fail;
	}
	graph->speaker = s;
	return 0;
fail:
	release_firmware(s->fw);
	kfree(s);
	return ret;
}

void *q6apm_speaker_packet(struct audioreach_graph *graph)
{
	struct q6apm_speaker *s = graph->speaker;
	struct audioreach_graph_info *info = graph->info;
	u32 join[10] = { 1, APM_PARAM_ID_MODULE_CONN, 20, 0, 1,
		info->src_mod_inst_id, info->src_mod_op_port_id,
		info->dst_mod_inst_id, info->dst_mod_ip_port_id, 0 };
	u32 extra = info->src_mod_inst_id && info->dst_mod_inst_id ? sizeof(join) : 0;
	struct gpr_pkt *pkt;
	void *payload;

	pkt = audioreach_alloc_apm_cmd_pkt(s->open_size + extra, APM_CMD_GRAPH_OPEN, 0);
	if (IS_ERR(pkt))
		return pkt;
	payload = (void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE;
	memcpy(payload, s->open, s->open_size);
	if (extra)
		memcpy(payload + s->open_size, join, extra);
	return pkt;
}

static int speaker_map_setup(struct audioreach_graph *ar)
{
	struct q6apm_speaker *s = ar->speaker;
	struct of_phandle_args args;
	struct platform_device *pdev;
	struct device_node *node;
	int sid = -1, ret;

	if (s->map_attempted)
		return ar->info->mem_map_handle ? 0 : -EIO;
	/* Use the same DMA/IOMMU context as native AudioReach front ends. */
	node = of_get_child_by_name(ar->apm->dev->of_node, "dais");
	if (!node)
		return -ENODEV;
	pdev = of_find_device_by_node(node);
	ret = of_parse_phandle_with_fixed_args(node, "iommus", 1, 0, &args);
	of_node_put(node);
	if (!ret) {
		sid = args.args[0] & 0xf;
		of_node_put(args.np);
	}
	if (!pdev)
		return -ENODEV;
	s->dma_dev = &pdev->dev;
	s->dma_size = PAGE_ALIGN(s->setup_size);
	s->cpu = dma_alloc_coherent(s->dma_dev, s->dma_size, &s->dma, GFP_KERNEL);
	if (!s->cpu) {
		put_device(s->dma_dev);
		s->dma_dev = NULL;
		return -ENOMEM;
	}
	s->phys = s->dma;
	if (sid >= 0)
		s->phys |= (u64)sid << 32;
	s->map_attempted = true;
	ret = q6apm_map_memory_fixed_region(s->dma_dev, ar->id, s->phys, s->dma_size);
	return ret ?: (ar->info->mem_map_handle ? 0 : -EIO);
}

static int speaker_configure(struct q6apm_graph *graph)
{
	struct audioreach_graph *ar = graph->ar_graph;
	struct q6apm_speaker *s = ar->speaker;
	struct apm_cmd_header *header;
	struct gpr_pkt *pkt;
	u8 *parameter;
	size_t remaining;
	int ret;

	if (!s)
		return 0;
	if (READ_ONCE(speaker_poisoned) || s->query_uncertain)
		return -EIO;
	ret = speaker_map_setup(ar);
	if (ret)
		goto done;
	memcpy(s->cpu, s->setup, s->setup_size);
	dma_wmb();
	pkt = audioreach_alloc_apm_cmd_pkt(0, APM_CMD_SET_CFG, 0);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		goto done;
	}
	header = (void *)pkt + GPR_HDR_SIZE;
	header->payload_address_lsw = lower_32_bits(s->phys);
	header->payload_address_msw = upper_32_bits(s->phys);
	header->mem_map_handle = ar->info->mem_map_handle;
	header->payload_size = s->setup_size;
	ret = q6apm_send_cmd_sync(ar->apm, pkt, 0);
	kfree(pkt);
	dma_rmb();
	/* Walk immutable firmware lengths; DSP error fields are output only. */
	parameter = s->cpu;
	remaining = s->setup_size;
	while (remaining) {
		u32 length = ALIGN(get_unaligned_le32(s->setup +
				   (parameter - (u8 *)s->cpu) + 8) + 16, 8);
		u32 error = get_unaligned_le32(parameter + 12);

		if (error) {
			dev_err(ar->apm->dev, "Speaker parameter %#x/%#x: %#x\n",
				get_unaligned_le32(parameter),
				get_unaligned_le32(parameter + 4), error);
			if (!ret)
				ret = -EINVAL;
		}
		parameter += length;
		remaining -= length;
	}
done:
	q6apm_speaker_result(ar, APM_CMD_SET_CFG, ret);
	return ret;
}

int q6apm_speaker_configure(struct q6apm_graph *graph)
{
	int ret;

	mutex_lock(&speaker_lock);
	ret = speaker_configure(graph);
	if (!ret && graph->ar_graph->speaker)
		speaker_active = graph->ar_graph;
	mutex_unlock(&speaker_lock);
	return ret;
}

void q6apm_speaker_closing(struct audioreach_graph *ar)
{
	mutex_lock(&speaker_lock);
	if (speaker_active == ar)
		speaker_active = NULL;
	mutex_unlock(&speaker_lock);
}

static int speaker_status_get(char *buffer, const struct kernel_param *kp)
{
	/* Stock read-status selector. This never starts calibration/noise. */
	u32 select[] = { 0x4417, 0x10013d2a, 24, 0, 1, 7, 1, 0, 0, 0 };
	struct audioreach_graph *ar;
	struct q6apm_speaker *s;
	struct apm_cmd_header *header;
	struct gpr_pkt *pkt;
	u32 *words;
	int ret;

	mutex_lock(&speaker_lock);
	ar = speaker_active;
	if (!ar || !READ_ONCE(ar->start_count)) {
		ret = sysfs_emit(buffer, "active=0\n");
		goto out;
	}
	s = ar->speaker;
	if (READ_ONCE(speaker_poisoned) || !s->cpu || !ar->info->mem_map_handle) {
		ret = -EIO;
		goto out;
	}
	pkt = audioreach_alloc_apm_cmd_pkt(sizeof(select), APM_CMD_SET_CFG, 0);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		goto out;
	}
	memcpy((void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE, select, sizeof(select));
	ret = q6apm_send_cmd_sync(ar->apm, pkt, 0);
	kfree(pkt);
	if (ret)
		goto query_error;
	memset(s->cpu, 0, 48);
	words = s->cpu;
	words[0] = 0x4417;
	words[1] = 0x10013d2a;
	words[2] = 32;
	dma_wmb();
	pkt = audioreach_alloc_apm_cmd_pkt(0, APM_CMD_GET_CFG, 0);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		goto out;
	}
	header = (void *)pkt + GPR_HDR_SIZE;
	header->payload_address_lsw = lower_32_bits(s->phys);
	header->payload_address_msw = upper_32_bits(s->phys);
	header->mem_map_handle = ar->info->mem_map_handle;
	header->payload_size = 48;
	ret = q6apm_send_cmd_sync(ar->apm, pkt, APM_CMD_RSP_GET_CFG);
	kfree(pkt);
	dma_rmb();
	if (ret)
		goto query_error;
	if (words[0] != 0x4417 || words[1] != 0x10013d2a ||
	    words[2] != 32 || words[3]) {
		ret = -EINVAL;
		goto out;
	}
	ret = sysfs_emit(buffer, "active=1 raw=%d,%d,%d,%d,%d,%d,%d,%d\n",
			 (s32)words[4], (s32)words[5], (s32)words[6], (s32)words[7],
			 (s32)words[8], (s32)words[9], (s32)words[10], (s32)words[11]);
	goto out;
query_error:
	if (ret == -ETIMEDOUT) {
		s->query_uncertain = true;
		WRITE_ONCE(speaker_poisoned, true);
	}
out:
	mutex_unlock(&speaker_lock);
	return ret;
}

static const struct kernel_param_ops speaker_status_ops = {
	.get = speaker_status_get,
};
module_param_cb(speaker_status, &speaker_status_ops, NULL, 0400);
MODULE_PARM_DESC(speaker_status, "Read stock speaker telemetry while protected playback runs");

void q6apm_speaker_release(struct audioreach_graph *ar, int closed)
{
	struct q6apm_speaker *s = ar->speaker;
	int ret = closed;

	if (!s || !s->cpu)
		return;
	if (s->query_uncertain)
		ret = -EIO;
	if (!ret && ar->info->mem_map_handle)
		ret = q6apm_unmap_memory_fixed_region(s->dma_dev, ar->id);
	else if (s->map_attempted)
		ret = ret ?: -EIO;
	if (ret) {
		WRITE_ONCE(speaker_poisoned, true);
		dev_err(ar->apm->dev, "Speaker DMA lifetime uncertain; retaining allocation until reboot\n");
		return;
	}
	dma_free_coherent(s->dma_dev, s->dma_size, s->cpu, s->dma);
	s->cpu = NULL;
	put_device(s->dma_dev);
	s->dma_dev = NULL;
	dev_info(ar->apm->dev, "Speaker setup DMA released\n");
}

void q6apm_speaker_result(struct audioreach_graph *graph, u32 opcode, int result)
{
	if (!graph->speaker)
		return;
	dev_info(graph->apm->dev, "speaker graph %u opcode %#x: %d\n",
		 graph->id, opcode, result);
	if (result) {
		WRITE_ONCE(speaker_poisoned, true);
		dev_err(graph->apm->dev, "Speaker graph failed; refusing further opens until reboot\n");
	}
}

void q6apm_speaker_free(struct audioreach_graph *graph)
{
	if (!graph->speaker)
		return;
	release_firmware(graph->speaker->fw);
	kfree(graph->speaker);
	graph->speaker = NULL;
}
