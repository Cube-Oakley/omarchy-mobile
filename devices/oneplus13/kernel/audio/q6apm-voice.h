/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q6APM_VOICE_H
#define Q6APM_VOICE_H
#include <linux/firmware.h>
#include <linux/dma-mapping.h>

struct audioreach_graph;
struct q6apm_graph;
struct audioreach_module_config;

struct q6apm_voice {
	const struct firmware *fw;
	u32 direction, num_sgs, tx_input;
	const __le32 *sgs;
	const void *open, *cal, *setup, *links;
	u32 open_size, cal_size, setup_size, links_size;
	struct device *dma_dev;
	void *cal_cpu;
	dma_addr_t cal_dma;
	phys_addr_t cal_phys;
	size_t dma_size;
	bool map_attempted, register_attempted, registered, links_open;
	bool setup_sent, vcpm_sent;
	u32 tx_channels_sent;
};

extern bool q6apm_voice_debug_get;
bool q6apm_voice_tap(unsigned int graph_id, u32 *iid, u32 *port);
bool q6apm_voice_uses_receiver(void);
bool q6apm_voice_graph_id(unsigned int id);
int q6apm_voice_load(struct audioreach_graph *graph);
void *q6apm_voice_graph_packet(struct audioreach_graph *graph);
int q6apm_voice_prepare(struct q6apm_graph *graph, struct device *dev,
		       int sid, struct audioreach_module_config *cfg);
void q6apm_voice_release(struct audioreach_graph *graph);
void q6apm_voice_free(struct audioreach_graph *graph);
#endif
