// SPDX-License-Identifier: GPL-2.0-only
/* Experimental, opt-in hostless voice profiles for the OnePlus 13 port.
 * Firmware bundles are generated privately from the matching stock ACDB.
 * Ordinary multimedia graphs are unaffected when voice_firmware is unset.
 */
#include <linux/crc32.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/unaligned.h>
#include "q6apm.h"
#include "q6apm-voice.h"

#define VOICE_REGISTER 0x01001008
#define VOICE_DEREGISTER 0x01001009
#define VCPM_VSID 0x080011bc
#define VCPM_CAL_KEYS 0x0800116b
#define VCPM_TX_CHANNELS 0x08001310
#define VCPM_LOOPBACK_DELAY 0x08001311

static char *voice_firmware;
module_param(voice_firmware, charp, 0444);
MODULE_PARM_DESC(voice_firmware, "Private voice firmware directory; enables FE graph IDs 4/5");
static uint voice_vsid = 0x12006000;
static bool voice_tx_vsid = true;
static bool voice_tx_links_at_open;
module_param(voice_tx_links_at_open, bool, 0644);
MODULE_PARM_DESC(voice_tx_links_at_open, "Open TX control links with the TX graph (its capture back end already exists)");
module_param(voice_tx_vsid, bool, 0644);
MODULE_PARM_DESC(voice_tx_vsid, "Also send VCPM_PARAM_ID_VSID on the TX graph");
/* Stock's graph service sends VCPM's parameters (VSID, TX channel info, cal
 * keys) to VCPM's own GPR port, the module instance ID, not through APM. */
static unsigned int voice_vcpm_port = 4;
module_param(voice_vcpm_port, uint, 0644);
MODULE_PARM_DESC(voice_vcpm_port, "GPR port for VCPM SET_CFG: 4 (VCPM, as stock) or 1 (through APM)");
/* TX channels VCPM is told before the TX PCM's own parameters exist. */
static unsigned int voice_tx_channels;
module_param(voice_tx_channels, uint, 0644);
MODULE_PARM_DESC(voice_tx_channels, "TX device channels for VCPM (0: 2 for two-microphone profiles, else 1)");
static uint voice_volume = 4;
static atomic_t voice_users = ATOMIC_INIT(0);
static bool voice_poisoned;
static bool voice_mute;
static bool voice_speaker;
static DEFINE_MUTEX(voice_control_lock);
static struct audioreach_graph *voice_active[2];
/* Voice graphs between load and release: the first prepare sets up both. */
static struct audioreach_graph *voice_open[2];
static int send_volume(struct audioreach_graph *graph, unsigned int volume);
static int send_mute(struct audioreach_graph *graph, bool mute);

static int voice_uint_set(const char *value, const struct kernel_param *kp)
{
	unsigned int number;
	int ret = kstrtouint(value, 0, &number);
	if (ret) return ret;
	if (kp->arg == &voice_vsid && number != 0x12006000 && number != 0x11c05000)
		return -EINVAL;
	if (kp->arg == &voice_volume && number > 9) return -EINVAL;
	mutex_lock(&voice_control_lock);
	if (kp->arg == &voice_vsid && atomic_read(&voice_users))
		ret = -EBUSY;
	else if (kp->arg == &voice_volume && voice_active[0])
		ret = send_volume(voice_active[0], number);
	if (!ret) *(unsigned int *)kp->arg = number;
	mutex_unlock(&voice_control_lock);
	return ret;
}
static int voice_mute_set(const char *value, const struct kernel_param *kp)
{
	bool mute;
	int ret = kstrtobool(value, &mute);
	if (ret) return ret;
	mutex_lock(&voice_control_lock);
	if (voice_active[1]) ret = send_mute(voice_active[1], mute);
	if (!ret) *(bool *)kp->arg = mute;
	mutex_unlock(&voice_control_lock);
	return ret;
}
static const struct kernel_param_ops voice_mute_ops = {
	.set = voice_mute_set, .get = param_get_bool,
};
module_param_cb(voice_mute, &voice_mute_ops, &voice_mute, 0644);
static int voice_speaker_set(const char *value, const struct kernel_param *kp)
{
	bool speaker;
	int ret = kstrtobool(value, &speaker);
	if (ret) return ret;
	mutex_lock(&voice_control_lock);
	if (atomic_read(&voice_users)) ret = -EBUSY;
	else *(bool *)kp->arg = speaker;
	mutex_unlock(&voice_control_lock);
	return ret;
}
static const struct kernel_param_ops voice_speaker_ops = {
	.set = voice_speaker_set, .get = param_get_bool,
};
module_param_cb(voice_speaker, &voice_speaker_ops, &voice_speaker, 0644);
MODULE_PARM_DESC(voice_speaker, "Select private -speaker bundles, only while voice is closed");
static const struct kernel_param_ops voice_uint_ops = {
	.set = voice_uint_set, .get = param_get_uint,
};
module_param_cb(voice_vsid, &voice_uint_ops, &voice_vsid, 0644);
module_param_cb(voice_volume, &voice_uint_ops, &voice_volume, 0644);

static int send_blob(struct audioreach_graph *graph, u32 opcode, const void *data, u32 size);
static int send_port(struct audioreach_graph *graph, u32 port, u32 opcode,
		     const void *data, u32 size, u32 rsp_opcode);
bool q6apm_voice_debug_get;
/* Development only: "tx|rx WORD..." (hex u32s) sends one raw APM SET_CFG
 * payload (iid, pid, size, 0, data...) to that open voice graph, e.g. a TX
 * DTMF tone as a known test signal; "get WORD..." sends it as GET_CFG and
 * dumps the reply; "tx4", "rx4", "get4" address VCPM's port 4 instead of
 * APM. Results are in the kernel log. */
static int voice_debug_cfg_set(const char *value, const struct kernel_param *kp)
{
	u32 words[64] = { 0 };
	unsigned int count = 0, direction = 0, port = APM_MODULE_INSTANCE_ID;
	char *copy, *cursor, *word;
	bool get = false;
	int ret = 0;
	copy = kstrdup(value, GFP_KERNEL);
	if (!copy) return -ENOMEM;
	cursor = strim(copy);
	word = strsep(&cursor, " ");
	if (strlen(word) > 1 && word[strlen(word) - 1] == '4') {
		port = 4;	/* "tx4", "rx4", "get4": VCPM's own GPR port */
		word[strlen(word) - 1] = 0;
	}
	if (!strcmp(word, "tx") || !strcmp(word, "get")) direction = 1, get = *word == 'g';
	else if (strcmp(word, "rx")) ret = -EINVAL;
	while (!ret && cursor && (word = strsep(&cursor, " "))) {
		if (!*word) continue;
		if (count == ARRAY_SIZE(words)) ret = -E2BIG;
		else ret = kstrtou32(word, 16, &words[count++]);
	}
	kfree(copy);
	if (!ret && (count < 4 || words[2] > (count - 4) * 4)) ret = -EINVAL;
	if (ret) return ret;
	mutex_lock(&voice_control_lock);
	if (!voice_active[direction]) {
		ret = -ENODEV;
	} else if (get) {
		struct audioreach_graph *graph = voice_active[direction];
		struct gpr_pkt *pkt = audioreach_alloc_cmd_pkt(ALIGN(count * 4, 8), APM_CMD_GET_CFG, 0,
							       GPR_APM_MODULE_IID, port);
		if (IS_ERR(pkt)) {
			ret = PTR_ERR(pkt);
		} else {
			memcpy((void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE, words, count * 4);
			q6apm_voice_debug_get = true;
			ret = q6apm_send_cmd_sync(graph->apm, pkt, APM_CMD_RSP_GET_CFG);
			q6apm_voice_debug_get = false;
			dev_info(graph->apm->dev, "voice debug get_cfg: %d\n", ret);
			kfree(pkt);
		}
	} else if (port != APM_MODULE_INSTANCE_ID) {
		ret = send_port(voice_active[direction], port, APM_CMD_SET_CFG, words,
				ALIGN(count * 4, 8), 0);
	} else {
		ret = send_blob(voice_active[direction], APM_CMD_SET_CFG, words, ALIGN(count * 4, 8));
	}
	mutex_unlock(&voice_control_lock);
	return ret;
}
static const struct kernel_param_ops voice_debug_cfg_ops = { .set = voice_debug_cfg_set };
module_param_cb(voice_debug_cfg, &voice_debug_cfg_ops, NULL, 0200);

/* Development only: "GRAPH IID PORT" (hex) makes the next opens of capture
 * graph GRAPH take their input from that module output, e.g. a spare port of
 * a TX stream splitter while a call runs; "0 0 0" disarms it. */
static u32 voice_tap_graph, voice_tap_iid, voice_tap_port;
static int voice_tap_set(const char *value, const struct kernel_param *kp)
{
	u32 graph, iid, port;
	if (sscanf(value, "%x %x %x", &graph, &iid, &port) != 3) return -EINVAL;
	mutex_lock(&voice_control_lock);
	voice_tap_graph = graph; voice_tap_iid = iid; voice_tap_port = port;
	mutex_unlock(&voice_control_lock);
	return 0;
}
static const struct kernel_param_ops voice_tap_ops = { .set = voice_tap_set };
module_param_cb(voice_tap, &voice_tap_ops, NULL, 0200);

bool q6apm_voice_tap(unsigned int graph_id, u32 *iid, u32 *port)
{
	bool tap;
	mutex_lock(&voice_control_lock);
	tap = voice_tap_graph && voice_tap_graph == graph_id && voice_active[1];
	if (tap) { *iid = voice_tap_iid; *port = voice_tap_port; }
	mutex_unlock(&voice_control_lock);
	return tap;
}

bool q6apm_voice_uses_receiver(void)
{
	bool receiver;

	mutex_lock(&voice_control_lock);
	receiver = atomic_read(&voice_users) && !voice_speaker;
	mutex_unlock(&voice_control_lock);
	return receiver;
}

bool q6apm_voice_graph_id(unsigned int id)
{
	return voice_firmware && *voice_firmware && (id == 4 || id == 5);
}
EXPORT_SYMBOL_GPL(q6apm_voice_graph_id);

static bool valid_params(const u8 *data, size_t size)
{
	while (size) {
		u32 length;
		if (size < 16) return false;
		length = get_unaligned_le32(data + 8);
		if (length > size - 16 || get_unaligned_le32(data + 12)) return false;
		length = ALIGN(length + 16, 8);
		if (length > size) return false;
		data += length;
		size -= length;
	}
	return true;
}

int q6apm_voice_load(struct audioreach_graph *graph)
{
	struct q6apm_voice *v;
	const u8 *h, *body;
	char name[256];
	size_t remaining, sg_bytes;
	u32 sizes[4], version;
	const void **sections[4];
	int ret;
	if (!q6apm_voice_graph_id(graph->id)) return 0;
	/* Serialize profile/VSID selection with the first firmware load. */
	mutex_lock(&voice_control_lock);
	if (voice_poisoned) { ret = -EIO; goto unlock; }
	v = kzalloc(sizeof(*v), GFP_KERNEL);
	if (!v) { ret = -ENOMEM; goto unlock; }
	if (snprintf(name, sizeof(name), "%s/voice-%s%s.bin", voice_firmware,
		     graph->id == 4 ? "rx" : "tx", voice_speaker ? "-speaker" : "") >= sizeof(name)) {
		ret = -ENAMETOOLONG; goto fail;
	}
	ret = request_firmware(&v->fw, name, graph->apm->dev);
	if (ret) goto fail;
	h = v->fw->data;
	ret = -EINVAL;
	if (v->fw->size < 48 || v->fw->size > SZ_1M || memcmp(h, "ARVOICE1", 8) ||
	    get_unaligned_le32(h + 12) != graph->id ||
	    get_unaligned_le32(h + 16) != graph->id - 4) goto fail;
	version = get_unaligned_le32(h + 8);
	v->tx_input = get_unaligned_le32(h + 44);
	if (version == 1) {
		if (v->tx_input) goto fail;
	} else if (version == 2) {
		/* Calibrated ECNS inputs; diagnostics: the stream logger, the
		 * DUMMY_TX timer's input, or no microphone join at all (~0).
		 * RX takes ~0 only: stock's single graph with its own endpoint. */
		if (graph->id == 4 ? v->tx_input != 0xffffffff :
		    (v->tx_input != 0x4448 && v->tx_input != 0x4423 &&
		     v->tx_input != 0x47b8 && v->tx_input != 0x42e0 &&
		     v->tx_input != 0xffffffff)) goto fail;
	} else goto fail;
	v->direction = graph->id - 4;
	v->num_sgs = get_unaligned_le32(h + 20);
	if (!v->num_sgs || v->num_sgs > 16) goto fail;
	body = h + 48;
	remaining = v->fw->size - 48;
	if ((crc32_le(~0, body, remaining) ^ ~0) != get_unaligned_le32(h + 40)) goto fail;
	sg_bytes = ALIGN(v->num_sgs * 4, 8);
	if (sg_bytes > remaining) goto fail;
	v->sgs = (const __le32 *)body;
	body += sg_bytes; remaining -= sg_bytes;
	sections[0] = &v->open; sections[1] = &v->cal;
	sections[2] = &v->setup; sections[3] = &v->links;
	for (int i = 0; i < 4; i++) {
		sizes[i] = get_unaligned_le32(h + 24 + i * 4);
		if (sizes[i] > remaining || (sizes[i] & 7) || !valid_params(body, sizes[i])) goto fail;
		*sections[i] = body;
		body += sizes[i]; remaining -= sizes[i];
	}
	if (remaining || !sizes[0] || !sizes[1]) goto fail;
	v->open_size = sizes[0]; v->cal_size = sizes[1];
	v->setup_size = sizes[2]; v->links_size = sizes[3];
	graph->voice = v;
	voice_open[v->direction] = graph;
	atomic_inc(&voice_users);
	mutex_unlock(&voice_control_lock);
	return 0;
fail:
	if (v->fw) release_firmware(v->fw);
	kfree(v);
unlock:
	mutex_unlock(&voice_control_lock);
	return ret;
}

void *q6apm_voice_graph_packet(struct audioreach_graph *graph)
{
	struct q6apm_voice *v = graph->voice;
	struct audioreach_graph_info *info = graph->info;
	u32 join[10] = { 1, APM_PARAM_ID_MODULE_CONN, 20, 0, 1,
		info->src_mod_inst_id, info->src_mod_op_port_id,
		info->dst_mod_inst_id, info->dst_mod_ip_port_id, 0 };
	u32 extra = info->src_mod_inst_id && info->dst_mod_inst_id &&
		    v->tx_input != 0xffffffff ? sizeof(join) : 0;
	/* Capture back ends open before their front end, so TX can open its
	 * cross-graph links together with its own graph, as one stock open. */
	u32 links = v->direction && voice_tx_links_at_open ? v->links_size : 0;
	struct gpr_pkt *pkt = audioreach_alloc_apm_cmd_pkt(v->open_size + extra + links,
							   APM_CMD_GRAPH_OPEN, 0);
	void *payload;
	if (IS_ERR(pkt)) return pkt;
	if (v->tx_input && extra) join[7] = v->tx_input;
	payload = (void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE;
	memcpy(payload, v->open, v->open_size);
	if (extra) memcpy(payload + v->open_size, join, extra);
	if (links) {
		memcpy(payload + v->open_size + extra, v->links, links);
		v->links_open = true;
	}
	return pkt;
}

static int send_blob(struct audioreach_graph *graph, u32 opcode, const void *data, u32 size)
{
	struct gpr_pkt *pkt;
	int ret;
	if (!size) return 0;
	pkt = audioreach_alloc_apm_cmd_pkt(size, opcode, 0);
	if (IS_ERR(pkt)) return PTR_ERR(pkt);
	memcpy((void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE, data, size);
	ret = q6apm_send_cmd_sync(graph->apm, pkt, 0);
	dev_info(graph->apm->dev, "voice graph %u opcode %#x: %d\n", graph->id, opcode, ret);
	kfree(pkt);
	return ret;
}

static int send_port(struct audioreach_graph *graph, u32 port, u32 opcode,
		     const void *data, u32 size, u32 rsp_opcode)
{
	struct gpr_pkt *pkt;
	int ret;
	pkt = audioreach_alloc_cmd_pkt(size, opcode, 0, GPR_APM_MODULE_IID, port);
	if (IS_ERR(pkt)) return PTR_ERR(pkt);
	memcpy((void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE, data, size);
	ret = q6apm_send_cmd_sync(graph->apm, pkt, rsp_opcode);
	dev_info(graph->apm->dev, "voice graph %u port %u opcode %#x: %d\n", graph->id, port, opcode, ret);
	kfree(pkt);
	return ret;
}

static int send_vcpm(struct audioreach_graph *graph, u32 pid, const u32 *values, u32 count)
{
	u32 buffer[16] = { 4, pid, count * 4, 0 };
	if (count > ARRAY_SIZE(buffer) - 4) return -EINVAL;
	memcpy(buffer + 4, values, count * 4);
	if (voice_vcpm_port != 1)
		return send_port(graph, voice_vcpm_port, APM_CMD_SET_CFG, buffer,
				 ALIGN((count + 4) * 4, 8), 0);
	return send_blob(graph, APM_CMD_SET_CFG, buffer, ALIGN((count + 4) * 4, 8));
}

static int send_volume(struct audioreach_graph *graph, unsigned int volume)
{
	u32 values[] = { voice_vsid, 3, 0x08001166, volume,
		0x080011b6, 0, 0x08001167, 0 };
	return send_vcpm(graph, VCPM_CAL_KEYS, values, ARRAY_SIZE(values));
}

static int send_mute(struct audioreach_graph *graph, bool mute)
{
	/* Stock DUMMY_TX TAG_MUTE is VOL_CTRL instance 0x455e. */
	u32 parameter[] = { 0x455e, 0x08001036, 4, 0, mute, 0 };
	return send_blob(graph, APM_CMD_SET_CFG, parameter, sizeof(parameter));
}

/* One command per subgraph's calibration table, as stock's graph service
 * registers them (separate APM_CMD_REGISTER_CFG for each persistent
 * parameter). Parameters are 8-byte aligned and validated at load. */
static int persistent_command(struct audioreach_graph *graph, u32 opcode)
{
	struct q6apm_voice *v = graph->voice;
	u32 offset = 0, size;
	int ret = 0, err;
	while (offset + 16 <= v->cal_size) {
		struct gpr_pkt *pkt = audioreach_alloc_apm_cmd_pkt(0, opcode, 0);
		struct apm_cmd_header *header;
		size = ALIGN(16 + get_unaligned_le32((const u8 *)v->cal + offset + 8), 8);
		if (IS_ERR(pkt)) return PTR_ERR(pkt);
		header = (void *)pkt + GPR_HDR_SIZE;
		header->payload_address_lsw = lower_32_bits(v->cal_phys + offset);
		header->payload_address_msw = upper_32_bits(v->cal_phys + offset);
		header->mem_map_handle = graph->info->mem_map_handle;
		header->payload_size = size;
		err = q6apm_send_cmd_sync(graph->apm, pkt, 0);
		dev_info(graph->apm->dev, "voice graph %u persistent opcode %#x (%u bytes at %u): %d\n",
			 graph->id, opcode, size, offset, err);
		kfree(pkt);
		if (err && !ret) ret = err;
		offset += size;
	}
	return ret;
}

/* Non-persistent calibration, then the persistent tables (stock's graph
 * service sends SET_CFG before REGISTER_CFG). */
static int voice_register(struct audioreach_graph *ar, struct device *dev, int sid)
{
	struct q6apm_voice *v = ar->voice;
	int ret;
	if (!v->setup_sent) {
		ret = send_blob(ar, APM_CMD_SET_CFG, v->setup, v->setup_size);
		if (ret) return ret;
		v->setup_sent = true;
	}
	if (v->registered) return 0;
	if (v->map_attempted) return -EIO;
	v->dma_dev = dev;
	v->dma_size = PAGE_ALIGN(v->cal_size);
	v->cal_cpu = dma_alloc_coherent(dev, v->dma_size, &v->cal_dma, GFP_KERNEL);
	if (!v->cal_cpu) return -ENOMEM;
	memcpy(v->cal_cpu, v->cal, v->cal_size);
	v->cal_phys = v->cal_dma;
	if (sid >= 0) v->cal_phys |= (u64)sid << 32;
	v->map_attempted = true;
	ret = q6apm_map_memory_fixed_region(dev, ar->id, v->cal_phys, v->dma_size);
	if (ret) { voice_poisoned = true; return ret; }
	v->register_attempted = true;
	ret = persistent_command(ar, VOICE_REGISTER);
	if (ret) return ret;
	v->registered = true;
	return 0;
}

static u32 voice_default_tx_channels(struct q6apm_voice *v)
{
	if (voice_tx_channels) return voice_tx_channels;
	return v->tx_input == 0x4448 || v->tx_input == 0x4423 || v->tx_input == 0xffffffff ? 2 : 1;
}

/* VCPM's session parameters for both directions, before either is
 * prepared: VSID, TX channel information (which VCPM requires after the
 * VSID and before any voice subgraph's prepare), calibration keys. */
static int voice_session(void)
{
	struct audioreach_graph *rx = voice_open[0], *tx = voice_open[1];
	u32 values[2] = { voice_vsid, 1000 };
	int ret;
	if (rx && !rx->voice->vcpm_sent) {
		ret = send_vcpm(rx, VCPM_VSID, values, 1);
		if (!ret && voice_vsid == 0x12006000) ret = send_vcpm(rx, VCPM_LOOPBACK_DELAY, values, 2);
		if (ret) return ret;
	}
	if (tx && !tx->voice->vcpm_sent) {
		/* PAL's call start sends the VSID on RX only; TX learns it from
		 * its channel info. voice_tx_vsid=0 does the same. */
		ret = voice_tx_vsid ? send_vcpm(tx, VCPM_VSID, values, 1) : 0;
		if (!ret && voice_tx_vsid && voice_vsid == 0x12006000)
			ret = send_vcpm(tx, VCPM_LOOPBACK_DELAY, values, 2);
		values[1] = voice_default_tx_channels(tx->voice);
		ret = ret ?: send_vcpm(tx, VCPM_TX_CHANNELS, values, 2);
		if (ret) return ret;
		tx->voice->tx_channels_sent = values[1];
		tx->voice->vcpm_sent = true;
	}
	if (rx && !rx->voice->vcpm_sent) {
		ret = send_volume(rx, voice_volume);
		if (ret) return ret;
		rx->voice->vcpm_sent = true;
	}
	return 0;
}

static int voice_prepare(struct q6apm_graph *graph, struct device *dev,
		       int sid, struct audioreach_module_config *cfg)
{
	struct audioreach_graph *ar = graph->ar_graph;
	struct q6apm_voice *v = ar->voice;
	/* Both private RX profiles retain this formatted-output MFC. The ECNS
	 * profile's DAPM boundary is a splitter after it, not the MFC itself. */
	struct audioreach_module mfc = {
		.module_id = MODULE_ID_MFC, .instance_id = 0x4432,
	};
	u32 values[2];
	int ret, d;
	if (!v || voice_poisoned || v->direction != cfg->direction) return -EINVAL;
	/* Both voice PCMs are opened before either is prepared; the first
	 * prepare sets up both graphs in stock's order. The BE DPCM prepare has
	 * opened the device graphs, so cross-graph link peers exist. */
	for (d = 0; d < 2; d++) {
		if (!voice_open[d]) continue;
		ret = voice_register(voice_open[d], dev, sid);
		if (ret) return ret;
	}
	for (d = 0; d < 2; d++) {
		struct audioreach_graph *g = voice_open[d];
		if (!g || g->voice->links_open) continue;
		ret = send_blob(g, APM_CMD_GRAPH_OPEN, g->voice->links, g->voice->links_size);
		if (ret) return ret;
		g->voice->links_open = true;
	}
	ret = voice_session();
	if (ret) return ret;
	if (v->direction) {
		if (cfg->num_channels == v->tx_channels_sent) return 0;
		/* Device switch semantics: the TX PCM differs from the default. */
		values[0] = voice_vsid;
		values[1] = cfg->num_channels;
		ret = send_vcpm(ar, VCPM_TX_CHANNELS, values, 2);
		if (!ret) v->tx_channels_sent = cfg->num_channels;
		return ret;
	}
	/* A graph with its own endpoint has no native output formatter. */
	if (v->tx_input == 0xffffffff) return 0;
	return audioreach_set_media_format(graph, &mfc, cfg);
}
int q6apm_voice_prepare(struct q6apm_graph *graph, struct device *dev,
		       int sid, struct audioreach_module_config *cfg)
{
	int ret;
	mutex_lock(&voice_control_lock);
	ret = voice_prepare(graph, dev, sid, cfg);
	if (!ret && cfg->direction) ret = send_mute(graph->ar_graph, voice_mute);
	if (!ret) voice_active[cfg->direction] = graph->ar_graph;
	mutex_unlock(&voice_control_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(q6apm_voice_prepare);

void q6apm_voice_release(struct audioreach_graph *graph)
{
	struct q6apm_voice *v = graph->voice;
	int ret = 0;
	if (!v) return;
	mutex_lock(&voice_control_lock);
	if (voice_active[v->direction] == graph) voice_active[v->direction] = NULL;
	if (voice_open[v->direction] == graph) voice_open[v->direction] = NULL;
	mutex_unlock(&voice_control_lock);
	if (!v->cal_cpu) return;
	if (v->register_attempted) ret = persistent_command(graph, VOICE_DEREGISTER);
	if (!ret && graph->info->mem_map_handle)
		ret = q6apm_unmap_memory_fixed_region(v->dma_dev, graph->id);
	/* An ambiguous mapping/registration lifetime must never become DSP DMA
	 * into freed RAM. Retain the small allocation and require a reboot. */
	if (ret || voice_poisoned) {
		voice_poisoned = true;
		dev_err(graph->apm->dev, "Voice calibration lifetime uncertain; retaining DMA and refusing further voice opens until reboot\n");
		return;
	}
	dma_free_coherent(v->dma_dev, v->dma_size, v->cal_cpu, v->cal_dma);
	v->cal_cpu = NULL;
}

void q6apm_voice_free(struct audioreach_graph *graph)
{
	if (!graph->voice) return;
	release_firmware(graph->voice->fw);
	kfree(graph->voice);
	graph->voice = NULL;
	atomic_dec(&voice_users);
}
