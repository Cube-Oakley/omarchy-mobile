/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q6APM_SPEAKER_H
#define Q6APM_SPEAKER_H
#include <linux/firmware.h>
#include <linux/dma-mapping.h>
struct audioreach_graph;
struct q6apm_graph;
struct q6apm_speaker {
	const struct firmware *fw;
	const __le32 *sgs;
	const void *open, *setup;
	u32 open_size, setup_size;
	struct device *dma_dev;
	void *cpu;
	dma_addr_t dma;
	phys_addr_t phys;
	size_t dma_size;
	bool map_attempted, query_uncertain;
};
int q6apm_speaker_load(struct audioreach_graph *graph);
void *q6apm_speaker_packet(struct audioreach_graph *graph);
int q6apm_speaker_configure(struct q6apm_graph *graph);
void q6apm_speaker_closing(struct audioreach_graph *graph);
void q6apm_speaker_release(struct audioreach_graph *graph, int closed);
void q6apm_speaker_free(struct audioreach_graph *graph);
void q6apm_speaker_result(struct audioreach_graph *graph, u32 opcode, int result);
#endif
