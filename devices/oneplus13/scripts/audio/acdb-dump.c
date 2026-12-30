// SPDX-License-Identifier: MIT
/*
 * acdb-dump: host-side dump of an AudioReach ACDB file (acdb_cal.acdb) using
 * Qualcomm's open ACDB library from audioreach-graphservices.
 *
 * Build (x86 host; G = a clone of github.com/AudioReach/audioreach-graphservices):
 *   G=.../audioreach-graphservices
 *   gcc -O1 -g -w -fcommon -Wno-incompatible-pointer-types -D__unused= \
 *       -DAR_OSAL_USE_SYSLOG -I$G/acdb/inc -I$G/acdb/api -I$G/ar_osal/api \
 *       -o acdb-dump acdb-dump.c $G/acdb/src/acdb*.c \
 *       $G/ar_osal/src/linux/ar_osal_{file_io,heap,log,mem_op,mutex,string}.c
 *
 * Usage:
 *   acdb-dump [-n names.txt] [-o outdir] FILE gkvs [KEY[=VALUE] ...]
 *       list the graph key vectors (all, or those containing every KEY/VALUE)
 *   acdb-dump [-n names.txt] [-o outdir] FILE graph K=V,K=V,... [CK=CV,...]
 *       subgraphs, containers, modules, connections, tags, calibration key
 *       vectors and the calibration sent at graph open (non-persistent and
 *       persistent, default or the given calibration key vector).  With -o,
 *       every parameter payload is written with its subgraph and record
 *       offset in the filename, so common parameter IDs cannot overwrite
 *       another subgraph's graph-open data or persistent calibration.
 *   acdb-dump [-n names.txt] FILE amdb [PROC]
 *       dynamically loaded modules registered for PROC (default 2, ADSP)
 *   acdb-dump [-n names.txt] [-o outdir] FILE tag GKV TAG IID TKV
 *       read one module's tagged parameters for graph/tag key vectors;
 *       TAG and IID are hexadecimal, key vectors use K=V,K=V syntax
 *
 * names.txt holds "0xID NAME" lines; IDs found there are printed with their
 * names.  One way to make it from the AudioReach clones (engine, graphservices,
 * conf): grep '#define (MODULE|PARAM|..._PROP)_ID... 0x...' and the
 * 'NAME = 0x...' enums of audioreach-conf/qcom/kvh2xml.h (keys, values, tags).
 *
 * The output describes a vendor's database: keep dumps of stock files private.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "acdb.h"

#define APM_IID 1
#define PID_SG_CONFIG 0x08001001
#define PID_CONT_CONFIG 0x08001000
#define PID_MOD_LIST 0x08001002
#define PID_MOD_PROP 0x08001003
#define PID_MOD_CONN 0x08001004
#define PID_CTRL_LINK 0x08001061

static struct { uint32_t id; char *name; } *names;
static size_t nnames;
static const char *outdir;
static uint32_t save_sgid;

static const char *nm(uint32_t id)
{
	for (size_t i = 0; i < nnames; i++)
		if (names[i].id == id)
			return names[i].name;
	return "";
}

static void load_names(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512], name[400];
	unsigned long id;

	if (!f) {
		perror(path);
		exit(1);
	}
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%lx %399s", &id, name) != 2)
			continue;
		names = realloc(names, (nnames + 1) * sizeof(*names));
		names[nnames].id = id;
		names[nnames++].name = strdup(name);
	}
	fclose(f);
}

static void hexwords(const uint8_t *p, uint32_t size, uint32_t max, const char *ind)
{
	uint32_t n = size / 4;

	if (n > max)
		n = max;
	printf("%s", ind);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t w;

		memcpy(&w, p + 4 * i, 4);
		printf("%08x%s", w, (i % 8 == 7 && i + 1 < n) ? "\n" : " ");
		if (i % 8 == 7 && i + 1 < n)
			printf("%s", ind);
	}
	if (size / 4 > max)
		printf("... (%u bytes)", size);
	printf("\n");
}

static uint32_t rd(const uint8_t *p, uint32_t off)
{
	uint32_t w;

	memcpy(&w, p + off, 4);
	return w;
}

static void props(const uint8_t *p, uint32_t *off, uint32_t n, const char *ind)
{
	for (uint32_t i = 0; i < n; i++) {
		uint32_t id = rd(p, *off), sz = rd(p, *off + 4);

		printf("%sprop 0x%08x %s (%u):", ind, id, nm(id), sz);
		for (uint32_t j = 0; j < sz / 4 && j < 8; j++)
			printf(" 0x%x", rd(p, *off + 8 + 4 * j));
		printf("\n");
		*off += 8 + sz;
	}
}

/* Decode one APM graph-open parameter (sub-graph/container/module data). */
static void apm_param(uint32_t pid, const uint8_t *p, uint32_t size)
{
	uint32_t off = 4, n = rd(p, 0);

	switch (pid) {
	case PID_SG_CONFIG:
		for (uint32_t i = 0; i < n; i++) {
			uint32_t sg = rd(p, off), np = rd(p, off + 4);

			printf("    subgraph 0x%08x\n", sg);
			off += 8;
			props(p, &off, np, "      ");
		}
		break;
	case PID_CONT_CONFIG:
		for (uint32_t i = 0; i < n; i++) {
			uint32_t c = rd(p, off), np = rd(p, off + 4);

			printf("    container 0x%08x\n", c);
			off += 8;
			props(p, &off, np, "      ");
		}
		break;
	case PID_MOD_LIST:
		for (uint32_t i = 0; i < n; i++) {
			uint32_t sg = rd(p, off), c = rd(p, off + 4), nm_ = rd(p, off + 8);

			printf("    modules in sg 0x%08x container 0x%08x:\n", sg, c);
			off += 12;
			for (uint32_t j = 0; j < nm_; j++, off += 8)
				printf("      mid 0x%08x iid 0x%08x %s\n",
				       rd(p, off), rd(p, off + 4), nm(rd(p, off)));
		}
		break;
	case PID_MOD_PROP:
		for (uint32_t i = 0; i < n; i++) {
			uint32_t iid = rd(p, off), np = rd(p, off + 4);

			printf("    module iid 0x%08x\n", iid);
			off += 8;
			props(p, &off, np, "      ");
		}
		break;
	case PID_MOD_CONN:
		for (uint32_t i = 0; i < n; i++, off += 16)
			printf("    conn 0x%08x:%u -> 0x%08x:%u\n", rd(p, off),
			       rd(p, off + 4), rd(p, off + 8), rd(p, off + 12));
		break;
	case PID_CTRL_LINK:
		/* apm_module_ctrl_link_cfg_t: 4 words + num_props generic props */
		for (uint32_t i = 0; i < n && off + 20 <= size; i++) {
			uint32_t np = rd(p, off + 16);

			printf("    ctrl 0x%08x:0x%x <-> 0x%08x:0x%x\n",
			       rd(p, off), rd(p, off + 4), rd(p, off + 8), rd(p, off + 12));
			off += 20;
			for (uint32_t j = 0; j < np && off + 8 <= size; j++) {
				uint32_t id = rd(p, off), sz = rd(p, off + 4);

				printf("      prop 0x%08x %s:", id, nm(id));
				for (uint32_t k = 0; k < sz / 4 && k < 16; k++)
					printf(" 0x%08x %s", rd(p, off + 8 + 4 * k),
					       k ? nm(rd(p, off + 8 + 4 * k)) : "");
				printf("\n");
				off += 8 + sz;
			}
		}
		break;
	default:
		hexwords(p, size, 32, "    ");
	}
}

static void save(uint32_t iid, uint32_t pid, const uint8_t *p, uint32_t size,
                 const char *tag, uint32_t offset)
{
	char path[1024];
	FILE *f;

	if (!outdir)
		return;
	snprintf(path, sizeof(path), "%s/%s%08x-%08x-%08x-%08x.bin",
		 outdir, tag, save_sgid, offset, iid, pid);
	f = fopen(path, "wb");
	if (!f) { perror(path); exit(1); }
	if (fwrite(p, 1, size, f) != size || fclose(f)) {
		fprintf(stderr, "Cannot save complete payload: %s\n", path);
		exit(1);
	}
}

/* Walk a blob of apm_module_param_data_t records (iid, pid, size, err). */
static void walk(const uint8_t *b, uint32_t len, const char *tag)
{
	uint32_t off = 0;

	while (off + 16 <= len) {
		uint32_t iid = rd(b, off), pid = rd(b, off + 4), sz = rd(b, off + 8);
		if (sz > len - off - 16 || sz > UINT32_MAX - 7) {
			fprintf(stderr, "Truncated parameter at offset %u\n", off);
			exit(1);
		}

		printf("  iid 0x%08x pid 0x%08x %s size %u\n", iid, pid, nm(pid), sz);
		if (iid == APM_IID)
			apm_param(pid, b + off + 16, sz);
		else
			hexwords(b + off + 16, sz, 24, "    ");
		save(iid, pid, b + off + 16, sz, tag, off);
		off += 16 + ((sz + 7) & ~7u);
	}
}

static int parse_kv(const char *s, AcdbKeyValuePair *kv, int max)
{
	int n = 0;
	char *dup = strdup(s), *tok, *save_ = NULL;

	for (tok = strtok_r(dup, ",", &save_); tok && n < max;
	     tok = strtok_r(NULL, ",", &save_)) {
		char *eq = strchr(tok, '=');

		kv[n].key = strtoul(tok, NULL, 16);
		kv[n].value = eq ? strtoul(eq + 1, NULL, 16) : 0;
		n++;
	}
	free(dup);
	return n;
}

static void print_kvs(const char *what, uint8_t *list, uint32_t n, int tagged)
{
	uint32_t off = 0;

	for (uint32_t i = 0; i < n; i++) {
		uint32_t tag = 0, nk;

		if (tagged) {
			tag = rd(list, off);
			off += 4;
		}
		nk = rd(list, off);
		off += 4;
		printf("%s", what);
		if (tagged)
			printf(" tag 0x%08x %s:", tag, nm(tag));
		for (uint32_t k = 0; k < nk; k++, off += 8)
			printf(" %08x=%08x", rd(list, off), rd(list, off + 4));
		printf("\n");
	}
}

static int cmd_gkvs(int argc, char **argv)
{
	AcdbUintList keys = { 0 };
	AcdbKeyVectorList rsp = { 0 };
	AcdbKeyValuePair want[16];
	int nwant = 0;
	uint32_t off = 0;
	int32_t rc;

	for (int i = 0; i < argc && nwant < 16; i++) {
		char *eq = strchr(argv[i], '=');

		want[nwant].key = strtoul(argv[i], NULL, 16);
		want[nwant++].value = eq ? strtoul(eq + 1, NULL, 16) : 0xffffffff;
	}
	rc = acdb_ioctl(ACDB_CMD_GET_SUPPORTED_GKVS, &keys, sizeof(keys), &rsp, sizeof(rsp));
	if (rc) {
		fprintf(stderr, "GET_SUPPORTED_GKVS size: %d\n", rc);
		return 1;
	}
	rsp.key_vector_list = calloc(1, rsp.list_size);
	rc = acdb_ioctl(ACDB_CMD_GET_SUPPORTED_GKVS, &keys, sizeof(keys), &rsp, sizeof(rsp));
	if (rc) {
		fprintf(stderr, "GET_SUPPORTED_GKVS: %d\n", rc);
		return 1;
	}
	for (uint32_t i = 0; i < rsp.num_key_vectors; i++) {
		uint8_t *p = (uint8_t *)rsp.key_vector_list + off;
		uint32_t nk = rd(p, 0);
		int ok = 1;

		for (int w = 0; w < nwant && ok; w++) {
			int hit = 0;

			for (uint32_t k = 0; k < nk; k++)
				if (rd(p, 4 + 8 * k) == want[w].key &&
				    (want[w].value == 0xffffffff ||
				     rd(p, 8 + 8 * k) == want[w].value))
					hit = 1;
			ok = hit;
		}
		if (ok) {
			for (uint32_t k = 0; k < nk; k++)
				printf("%s%08x=%08x", k ? "," : "", rd(p, 4 + 8 * k),
				       rd(p, 8 + 8 * k));
			printf("\n");
		}
		off += 4 + 8 * nk;
	}
	return 0;
}

static int cmd_tag(const char *gkv_s, const char *tag_s, const char *iid_s,
		   const char *tkv_s)
{
	AcdbKeyValuePair gkvp[32], tkvp[32];
	AcdbGetTagDataReq req = { 0 };
	AcdbModuleParamList module = { 0 };
	AcdbBlob blob = { 0 };
	int32_t rc;

	req.graph_key_vector.num_keys = parse_kv(gkv_s, gkvp, 32);
	req.graph_key_vector.graph_key_vector = gkvp;
	req.module_tag.tag_id = strtoul(tag_s, NULL, 16);
	req.module_tag.tag_key_vector.num_keys = parse_kv(tkv_s, tkvp, 32);
	req.module_tag.tag_key_vector.graph_key_vector = tkvp;
	module.instance_id = strtoul(iid_s, NULL, 16);
	req.num_module_instance = 1;
	req.instance_param_list = &module;
	rc = acdb_ioctl(ACDB_CMD_GET_TAG_DATA, &req, sizeof(req), &blob, sizeof(blob));
	if (rc || !blob.buf_size || blob.buf_size > 8 * 1024 * 1024) {
		fprintf(stderr, "GET_TAG_DATA size: rc %d, bytes %u\n", rc, blob.buf_size);
		return 1;
	}
	blob.buf = calloc(1, blob.buf_size);
	if (!blob.buf)
		return 1;
	rc = acdb_ioctl(ACDB_CMD_GET_TAG_DATA, &req, sizeof(req), &blob, sizeof(blob));
	if (!rc)
		walk(blob.buf, blob.buf_size, "tag-");
	else
		fprintf(stderr, "GET_TAG_DATA: %d\n", rc);
	free(blob.buf);
	return rc ? 1 : 0;
}

static int cmd_graph(const char *gkv_s, const char *ckv_s)
{
	AcdbKeyValuePair gkvp[32], ckvp[32];
	AcdbGraphKeyVector gkv = { 0 }, ckv = { 0 };
	AcdbGetGraphRsp g = { 0 };
	uint32_t *sgids, nsg, off = 0;
	int32_t rc;

	gkv.num_keys = parse_kv(gkv_s, gkvp, 32);
	gkv.graph_key_vector = gkvp;
	if (ckv_s) {
		ckv.num_keys = parse_kv(ckv_s, ckvp, 32);
		ckv.graph_key_vector = ckvp;
	}

	{
		AcdbString alias = { 0 };
		char buf[512] = { 0 };

		alias.length = sizeof(buf);
		alias.string = buf;
		if (!acdb_ioctl(ACDB_CMD_GET_GRAPH_ALIAS, &gkv, sizeof(gkv), &alias, sizeof(alias)))
			printf("graph alias: %s\n", buf);
	}

	rc = acdb_ioctl(ACDB_CMD_GET_GRAPH, &gkv, sizeof(gkv), &g, sizeof(g));
	if (rc) {
		fprintf(stderr, "GET_GRAPH size: %d\n", rc);
		return 1;
	}
	g.subgraphs = calloc(1, g.size);
	rc = acdb_ioctl(ACDB_CMD_GET_GRAPH, &gkv, sizeof(gkv), &g, sizeof(g));
	if (rc) {
		fprintf(stderr, "GET_GRAPH: %d\n", rc);
		return 1;
	}
	nsg = g.num_subgraphs;
	sgids = calloc(nsg, 4);
	printf("subgraphs (%u):\n", nsg);
	for (uint32_t i = 0; i < nsg; i++) {
		uint8_t *p = (uint8_t *)g.subgraphs + off;
		uint32_t nd = rd(p, 4);

		sgids[i] = rd(p, 0);
		printf("  sg 0x%08x ->", sgids[i]);
		for (uint32_t d = 0; d < nd; d++)
			printf(" 0x%08x", rd(p, 8 + 4 * d));
		printf("\n");
		off += 8 + 4 * nd;
	}

	for (uint32_t i = 0; i < nsg; i++) {
		AcdbSgIdGraphKeyVector req = { 1, &sgids[i], gkv };
		AcdbGetSubgraphDataRsp sd = { 0 };

		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_DATA, &req, sizeof(req), &sd, sizeof(sd));
		if (rc) {
			printf("\n== subgraph 0x%08x: GET_SUBGRAPH_DATA %d\n", sgids[i], rc);
			continue;
		}
		sd.driver_prop.sub_graph_prop_data = calloc(1, sd.driver_prop.size + 16);
		sd.spf_blob.buf = calloc(1, sd.spf_blob.buf_size + 16);
		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_DATA, &req, sizeof(req), &sd, sizeof(sd));
		printf("\n== subgraph 0x%08x (rc %d)\n", sgids[i], rc);
		{
			uint8_t *p = (uint8_t *)sd.driver_prop.sub_graph_prop_data;
			uint32_t o = 0;

			for (uint32_t s = 0; s < sd.driver_prop.num_sgid; s++) {
				uint32_t np = rd(p, o + 4);

				printf("  driver props of sg 0x%08x:\n", rd(p, o));
				o += 8;
				props(p, &o, np, "    ");
			}
		}
		save_sgid = sgids[i];
		walk(sd.spf_blob.buf, sd.spf_blob.buf_size, "sg-");
	}

	{
		AcdbSubGraphList req = { g.num_subgraphs, g.subgraphs };
		AcdbBlob b = { 0 };
		save_sgid = 0; /* connections belong to the whole graph */

		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CONNECTIONS, &req, sizeof(req), &b, sizeof(b));
		printf("\n== subgraph connections (rc %d)\n", rc);
		if (!rc && b.buf_size) {
			b.buf = calloc(1, b.buf_size);
			if (!acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CONNECTIONS, &req, sizeof(req), &b, sizeof(b)))
				walk(b.buf, b.buf_size, "conn-");
		}
	}

	{
		AcdbCmdGetTagsFromGkvReq req = { &gkv };
		AcdbCmdGetTagsFromGkvRsp t = { 0 };

		rc = acdb_ioctl(ACDB_CMD_GET_TAGS_FROM_GKV, &req, sizeof(req), &t, sizeof(t));
		printf("\n== tagged modules (rc %d)\n", rc);
		if (!rc && t.list_size) {
			uint8_t *p;
			uint32_t o = 0;

			t.tag_module_list = calloc(1, t.list_size);
			acdb_ioctl(ACDB_CMD_GET_TAGS_FROM_GKV, &req, sizeof(req), &t, sizeof(t));
			p = (uint8_t *)t.tag_module_list;
			for (uint32_t i = 0; i < t.num_tags; i++) {
				uint32_t n = rd(p, o + 4);

				printf("  tag 0x%08x %s:", rd(p, o), nm(rd(p, o)));
				o += 8;
				for (uint32_t m = 0; m < n; m++, o += 8)
					printf(" mid 0x%08x/iid 0x%08x", rd(p, o), rd(p, o + 4));
				printf("\n");
			}
		}
	}

	{
		AcdbKeyVectorList l = { 0 };

		rc = acdb_ioctl(ACDB_CMD_GET_GRAPH_CAL_KVS, &gkv, sizeof(gkv), &l, sizeof(l));
		printf("\n== calibration key vectors (rc %d)\n", rc);
		if (!rc && l.list_size) {
			l.key_vector_list = calloc(1, l.list_size);
			if (!acdb_ioctl(ACDB_CMD_GET_GRAPH_CAL_KVS, &gkv, sizeof(gkv), &l, sizeof(l)))
				print_kvs("  ckv", (uint8_t *)l.key_vector_list, l.num_key_vectors, 0);
		}
	}

	{
		AcdbTagKeyVectorList l = { 0 };

		rc = acdb_ioctl(ACDB_CMD_GET_GRAPH_TAG_KVS, &gkv, sizeof(gkv), &l, sizeof(l));
		printf("\n== tag key vectors (rc %d)\n", rc);
		if (!rc && l.list_size) {
			l.key_vector_list = calloc(1, l.list_size);
			if (!acdb_ioctl(ACDB_CMD_GET_GRAPH_TAG_KVS, &gkv, sizeof(gkv), &l, sizeof(l)))
				print_kvs("  tkv", (uint8_t *)l.key_vector_list, l.num_key_vectors, 1);
		}
	}

	for (uint32_t i = 0; i < nsg; i++) {
		AcdbSgIdCalKeyVector req = { 1, &sgids[i], { 0, NULL }, ckv };
		AcdbBlob b = { 0 };
		AcdbSgIdPersistCalData pc = { 0 };
		save_sgid = sgids[i];

		/* GET_GRAPH again so the context is this graph */
		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CALIBRATION_DATA_NONPERSIST,
				&req, sizeof(req), &b, sizeof(b));
		printf("\n== non-persistent cal, sg 0x%08x (rc %d, %u bytes)\n",
		       sgids[i], rc, b.buf_size);
		if (!rc && b.buf_size) {
			b.buf = calloc(1, b.buf_size);
			if (!acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CALIBRATION_DATA_NONPERSIST,
					&req, sizeof(req), &b, sizeof(b)))
				walk(b.buf, b.buf_size, "cal-");
		}
		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CALIBRATION_DATA_PERSIST,
				&req, sizeof(req), &pc, sizeof(pc));
		printf("\n== persistent cal, sg 0x%08x (rc %d, %u bytes)\n",
		       sgids[i], rc, pc.cal_data_size);
		if (!rc && pc.cal_data_size) {
			uint8_t *p;
			uint32_t o = 0;

			pc.cal_data = calloc(1, pc.cal_data_size);
			if (acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_CALIBRATION_DATA_PERSIST,
				       &req, sizeof(req), &pc, sizeof(pc)))
				continue;
			p = (uint8_t *)pc.cal_data;
			for (uint32_t s = 0; s < pc.num_sg_ids; s++) {
				uint32_t sz = rd(p, o + 4);

				printf("  persist data of sg 0x%08x (%u bytes)\n", rd(p, o), sz);
				save_sgid = rd(p, o);
				walk(p + o + 8, sz, "pcal-");
				o += 8 + sz;
			}
		}
	}

	{
		AcdbSgIdCalKeyVector req = { nsg, sgids, { 0, NULL }, ckv };
		AcdbGlbPsistIdentifierList l = { 0 };

		rc = acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_GLB_PSIST_IDENTIFIERS,
				&req, sizeof(req), &l, sizeof(l));
		printf("\n== global persistent cal ids (rc %d, %u)\n", rc,
		       l.num_glb_persist_identifiers);
		if (!rc && l.size) {
			uint8_t *p;
			uint32_t o = 0;

			l.global_persistent_cal_info = calloc(1, l.size);
			if (!acdb_ioctl(ACDB_CMD_GET_SUBGRAPH_GLB_PSIST_IDENTIFIERS,
					&req, sizeof(req), &l, sizeof(l))) {
				p = (uint8_t *)l.global_persistent_cal_info;
				for (uint32_t i = 0; i < l.num_glb_persist_identifiers; i++) {
					uint32_t n = rd(p, o + 4);

					printf("  cal id 0x%08x iids:", rd(p, o));
					o += 8;
					for (uint32_t k = 0; k < n; k++, o += 4)
						printf(" 0x%08x", rd(p, o));
					printf("\n");
				}
			}
		}
	}
	return 0;
}

/*
 * Dynamic module registration (AMDB) for a processor domain: module id ->
 * shared object.  Blob: proc_id, num_modules, struct_version, then per module
 * {u16 interface_type, u16 interface_version, u32 module_type, u32 module_id,
 * u16 file_name_len, u16 tag_len, u32 error_code, file name, tag} padded to 4.
 */
static int cmd_amdb(uint32_t proc)
{
	AcdbAmdbProcID req = { proc };
	AcdbBlob b = { 0 };
	uint32_t off = 12, n;
	const uint8_t *p;

	if (acdb_ioctl(ACDB_CMD_GET_AMDB_REGISTRATION_DATA, &req, sizeof(req), &b, sizeof(b)) ||
	    !b.buf_size)
		return 1;
	b.buf = calloc(1, b.buf_size);
	if (acdb_ioctl(ACDB_CMD_GET_AMDB_REGISTRATION_DATA, &req, sizeof(req), &b, sizeof(b)))
		return 1;
	p = b.buf;
	n = rd(p, 4);
	printf("proc %u modules %u version %u\n", rd(p, 0), n, rd(p, 8));
	for (uint32_t i = 0; i < n && off + 20 <= b.buf_size; i++) {
		uint16_t fl, tl;

		memcpy(&fl, p + off + 12, 2);
		memcpy(&tl, p + off + 14, 2);
		printf("  mid 0x%08x type %u %.*s %.*s %s\n", rd(p, off + 8),
		       rd(p, off + 4), fl, p + off + 20, tl, p + off + 20 + fl,
		       nm(rd(p, off + 8)));
		off += (20 + fl + tl + 3) & ~3u;
	}
	return 0;
}

int main(int argc, char **argv)
{
	AcdbDataFiles files = { 0 };
	int i = 1;

	while (i < argc && argv[i][0] == '-') {
		if (!strcmp(argv[i], "-n") && i + 1 < argc)
			load_names(argv[i + 1]);
		else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
			outdir = argv[i + 1];
			mkdir(outdir, 0755);
		} else
			break;
		i += 2;
	}
	if (argc - i < 2) {
		fprintf(stderr, "usage: %s [-n names] [-o dir] FILE gkvs [K[=V]...] | "
			"graph K=V,... [CK=CV,...] | amdb [PROC] | tag GKV TAG IID TKV\n", argv[0]);
		return 2;
	}
	files.num_files = 1;
	snprintf(files.acdbFiles[0].fileName, MAX_FILENAME_LENGTH, "%s", argv[i]);
	files.acdbFiles[0].fileNameLen = strlen(files.acdbFiles[0].fileName);
	if (acdb_init(&files, NULL)) {
		fprintf(stderr, "acdb_init failed for %s\n", argv[i]);
		return 1;
	}
	if (!strcmp(argv[i + 1], "gkvs"))
		return cmd_gkvs(argc - i - 2, argv + i + 2);
	if (!strcmp(argv[i + 1], "amdb"))
		return cmd_amdb(argc - i >= 3 ? strtoul(argv[i + 2], NULL, 0) : 2);
	if (!strcmp(argv[i + 1], "graph") && argc - i >= 3)
		return cmd_graph(argv[i + 2], argc - i >= 4 ? argv[i + 3] : NULL);
	if (!strcmp(argv[i + 1], "tag") && argc - i == 6)
		return cmd_tag(argv[i + 2], argv[i + 3], argv[i + 4], argv[i + 5]);
	fprintf(stderr, "unknown command %s\n", argv[i + 1]);
	return 2;
}
