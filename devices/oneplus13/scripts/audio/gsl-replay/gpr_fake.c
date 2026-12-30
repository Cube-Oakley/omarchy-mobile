// Fake GPR for an offline GSL replay: logs every packet GSL sends (with
// out-of-band payloads resolved through the shared-memory maps it made) and
// answers as a healthy SPF would. Nothing reaches a DSP.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "gpr_api_inline.h"
#include "gpr_packet.h"

#define APM_CMD_GET_SPF_STATE 0x01001021
#define APM_CMD_RSP_GET_SPF_STATE 0x02001007
#define APM_CMD_SHARED_MEM_MAP_REGIONS 0x0100100C
#define APM_CMD_RSP_SHARED_MEM_MAP_REGIONS 0x02001001
#define APM_CMD_SHARED_MEM_UNMAP_REGIONS 0x0100100D
#define APM_CMD_GET_CFG 0x01001007
#define APM_CMD_RSP_GET_CFG 0x02001000
#define AMDB_CMD_LOAD_MODULES 0x01001020
#define AMDB_CMD_RSP_LOAD_MODULES 0x02001008

struct port { uint32_t id; gpr_callback_fn_t cb; void *data; };
static struct port ports[64];
static int nports;
struct map { uint32_t handle; uint64_t base; uint32_t size; int offset_mode; };
static struct map maps[256];
static int nmaps;
static uint32_t next_handle = 0x1000;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
FILE *gpr_log;
static unsigned seq;

struct queued { gpr_packet_t *pkt; struct queued *next; };
static struct queued *qhead, *qtail;
static pthread_cond_t qcond = PTHREAD_COND_INITIALIZER;
static pthread_t responder;
static int started;

static struct port *find_port(uint32_t id)
{
	for (int i = 0; i < nports; i++)
		if (ports[i].id == id)
			return &ports[i];
	return NULL;
}

uint32_t __gpr_cmd_register(uint32_t src_port, gpr_callback_fn_t cb, void *data)
{
	pthread_mutex_lock(&lock);
	struct port *p = find_port(src_port);
	if (!p)
		p = &ports[nports++];
	p->id = src_port; p->cb = cb; p->data = data;
	pthread_mutex_unlock(&lock);
	return 0;
}

uint32_t __gpr_cmd_deregister(uint32_t src_port)
{
	pthread_mutex_lock(&lock);
	struct port *p = find_port(src_port);
	if (p) p->cb = NULL;
	pthread_mutex_unlock(&lock);
	return 0;
}

uint32_t __gpr_cmd_is_shared_mem_supported(uint32_t dest_domain_id, bool_t *s)
{
	*s = 1;
	return 0;
}

uint32_t __gpr_cmd_get_gpr_packet_info(gpr_cmd_gpr_packet_pool_info_t *args)
{
	memset(args, 0, sizeof(*args));
	return 0;
}

static gpr_packet_t *alloc_pkt(uint32_t payload)
{
	gpr_packet_t *p = calloc(1, sizeof(gpr_packet_t) + payload + 64);
	uint32_t hdr_words = sizeof(gpr_packet_t) / 4;
	p->header = 0 | (hdr_words << 4) | ((sizeof(gpr_packet_t) + payload) << 8);
	return p;
}

uint32_t __gpr_cmd_alloc_ext(gpr_cmd_alloc_ext_t *a)
{
	gpr_packet_t *p = alloc_pkt(a->payload_size);
	p->dst_domain_id = a->dst_domain_id;
	p->src_domain_id = a->src_domain_id;
	p->client_data = a->client_data;
	p->src_port = a->src_port;
	p->dst_port = a->dst_port;
	p->token = a->token;
	p->opcode = a->opcode;
	*a->ret_packet = p;
	return 0;
}

uint32_t __gpr_cmd_free(gpr_packet_t *p)
{
	free(p);
	return 0;
}

static uint32_t payload_size(gpr_packet_t *p)
{
	return ((p->header >> 8) & 0xffffff) - ((p->header >> 4) & 0xf) * 4;
}

static void hexdump(const uint8_t *d, uint32_t n)
{
	for (uint32_t i = 0; i < n; i += 4) {
		uint32_t w = 0;
		memcpy(&w, d + i, n - i >= 4 ? 4 : n - i);
		fprintf(gpr_log, "%s%08x", i % 32 ? " " : (i ? "\n    " : "    "), w);
	}
	fprintf(gpr_log, "\n");
}

static const uint8_t *resolve(uint32_t handle, uint64_t addr)
{
	for (int i = 0; i < nmaps; i++)
		if (maps[i].handle == handle)
			return (const uint8_t *)(uintptr_t)(maps[i].offset_mode ? maps[i].base + addr : addr);
	return NULL;
}

static void enqueue(gpr_packet_t *r)
{
	struct queued *q = calloc(1, sizeof(*q));
	q->pkt = r;
	pthread_mutex_lock(&lock);
	if (qtail) qtail->next = q; else qhead = q;
	qtail = q;
	pthread_cond_signal(&qcond);
	pthread_mutex_unlock(&lock);
}

static void *respond(void *unused)
{
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!qhead)
			pthread_cond_wait(&qcond, &lock);
		struct queued *q = qhead;
		qhead = q->next;
		if (!qhead) qtail = NULL;
		struct port *p = find_port(q->pkt->dst_port);
		gpr_callback_fn_t cb = p ? p->cb : NULL;
		void *data = p ? p->data : NULL;
		pthread_mutex_unlock(&lock);
		usleep(2000);
		if (cb)
			cb(q->pkt, data);
		else
			free(q->pkt);
		free(q);
	}
	return NULL;
}

static gpr_packet_t *reply(gpr_packet_t *cmd, uint32_t opcode, uint32_t size)
{
	gpr_packet_t *r = alloc_pkt(size);
	r->dst_domain_id = cmd->src_domain_id;
	r->src_domain_id = cmd->dst_domain_id;
	r->dst_port = cmd->src_port;
	r->src_port = cmd->dst_port;
	r->token = cmd->token;
	r->opcode = opcode;
	return r;
}

uint32_t __gpr_cmd_async_send(gpr_packet_t *p)
{
	uint32_t n = payload_size(p);
	uint8_t *pl = (uint8_t *)p + ((p->header >> 4) & 0xf) * 4;
	gpr_packet_t *r;

	if (!started) {
		started = 1;
		pthread_create(&responder, NULL, respond, NULL);
	}
	fprintf(gpr_log, "#%u op %08x %02x:%x -> %02x:%x token %x size %u\n", seq++, p->opcode,
		p->src_domain_id, p->src_port, p->dst_domain_id, p->dst_port, p->token, n);
	hexdump(pl, n);
	/* Commands with an APM header: follow an out-of-band payload. */
	if ((p->opcode >> 24) == 0x01 && n >= 16 && p->opcode != APM_CMD_SHARED_MEM_MAP_REGIONS) {
		uint32_t *h = (uint32_t *)pl;
		if (h[2]) {
			const uint8_t *oob = resolve(h[2], ((uint64_t)h[1] << 32) | h[0]);
			fprintf(gpr_log, "  oob handle %x size %u%s\n", h[2], h[3], oob ? "" : " (unresolved)");
			if (oob)
				hexdump(oob, h[3]);
		}
	}
	switch (p->opcode) {
	case APM_CMD_GET_SPF_STATE:
		r = reply(p, APM_CMD_RSP_GET_SPF_STATE, 4);
		((uint32_t *)((uint8_t *)r + sizeof(gpr_packet_t)))[0] = 1;
		break;
	case APM_CMD_SHARED_MEM_MAP_REGIONS: {
		uint32_t *w = (uint32_t *)pl;	/* mem_pool_id(16)|num_regions(16), property_flag, regions */
		struct map *m = &maps[nmaps++];
		m->handle = next_handle++;
		m->offset_mode = (w[1] & 0x4) != 0;	/* APM_MEMORY_MAP_BIT_MASK_IS_OFFSET_MODE */
		m->base = ((uint64_t)w[3] << 32) | w[2];
		m->size = w[4];
		fprintf(gpr_log, "  map handle %x base %llx size %u flags %x\n", m->handle,
			(unsigned long long)m->base, m->size, w[1]);
		r = reply(p, APM_CMD_RSP_SHARED_MEM_MAP_REGIONS, 4);
		((uint32_t *)((uint8_t *)r + sizeof(gpr_packet_t)))[0] = m->handle;
		break;
	}
	case APM_CMD_GET_CFG:
		r = reply(p, APM_CMD_RSP_GET_CFG, 4 + n);
		memcpy((uint8_t *)r + sizeof(gpr_packet_t) + 4, pl + 16, n > 16 ? n - 16 : 0);
		break;
	case AMDB_CMD_LOAD_MODULES:
		r = reply(p, AMDB_CMD_RSP_LOAD_MODULES, n);
		memcpy((uint8_t *)r + sizeof(gpr_packet_t), pl, n);
		break;
	default:
		r = reply(p, GPR_IBASIC_RSP_RESULT, 8);
		((uint32_t *)((uint8_t *)r + sizeof(gpr_packet_t)))[0] = p->opcode;
		break;
	}
	fflush(gpr_log);
	free(p);
	enqueue(r);
	return 0;
}

/* Platform pieces GSL links against: no service registry, no dynamic PDs. */
uint32_t gpr_init(void) { return 0; }
uint32_t gpr_deinit(void) { return 0; }
int32_t ar_osal_servreg_init(void) { return 0; }
int32_t ar_osal_servreg_deinit(void) { return 0; }
int32_t ar_osal_servreg_get_domainlist(void *service, void *list, uint32_t *num)
{
	/* No registry: an empty domain list, after the size query GSL makes. */
	if (num)
		*num = 0;
	return list ? 0 : 18;	/* AR_ENOMEMORY for the size query */
}
void *ar_osal_servreg_register(int type, void *cb, void *ctx, void *a, void *b) { return NULL; }
int32_t ar_osal_servreg_deregister(void *h) { return 0; }
int32_t ar_osal_servreg_restart_service(void *a) { return 0; }
int32_t ar_osal_dyn_pd_init(uint32_t proc) { return 0; }
int32_t ar_osal_dyn_pd_deinit(uint32_t proc) { return 0; }
