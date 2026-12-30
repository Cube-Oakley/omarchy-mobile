// Offline GSL replay of PAL's voice call start (stock ACDB, fake GPR):
//   replay ACDB_FILE LOG [AD_VALUE] [AC_VALUE]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gsl_intf.h"

extern FILE *gpr_log;
#define VCPM 4

static void note(const char *what, int rc)
{
	fprintf(gpr_log, "== %s: %d\n", what, rc);
	fflush(gpr_log);
	fprintf(stderr, "%s: %d\n", what, rc);
}

static int vcpm(gsl_handle_t g, uint32_t pid, const uint32_t *v, uint32_t n)
{
	uint32_t buf[32] = { VCPM, pid, n * 4, 0 };
	memcpy(buf + 4, v, n * 4);
	return gsl_set_custom_config(g, (uint8_t *)buf, (4 + n + (n & 1)) * 4);
}

int main(int argc, char **argv)
{
	static struct gsl_acdb_data_files files;
	struct gsl_init_data init = { 0 };
	uint32_t ad = argc > 3 ? strtoul(argv[3], NULL, 16) : 0xAD000008;
	uint32_t ac = argc > 4 ? strtoul(argv[4], NULL, 16) : 0xAC000005;
	/* Devices: handset A2000004/A3000004, speaker A2000001/A3000001
	 * (stock's usecaseKvManager.xml). */
	uint32_t a2 = argc > 5 ? strtoul(argv[5], NULL, 16) : 0xA2000004;
	uint32_t a3 = argc > 6 ? strtoul(argv[6], NULL, 16) : 0xA3000004;
	/* Sorted by key, as AGM merges them. */
	struct gsl_key_value_pair rxk[] = {
		{ 0xA1000000, 0xA1000010 }, { 0xA2000000, a2 },
		{ 0xAC000000, ac }, { 0xAF000000, 0xAF000001 },
		{ 0xB3000000, 0xB3000001 },
	};
	struct gsl_key_value_pair txk[] = {
		{ 0xA3000000, a3 }, { 0xAD000000, ad },
		{ 0xB1000000, 0xB1000007 }, { 0xB3000000, 0xB3000001 },
	};
	struct gsl_key_vector rx = { 5, rxk }, tx = { 4, txk }, none = { 0, NULL };
	gsl_handle_t grx = NULL, gtx = NULL;
	const uint32_t vsid = 0x11C05000;
	int rc;

	gpr_log = fopen(argv[2], "w");
	files.num_files = 1;
	strncpy(files.acdbFiles[0].fileName, argv[1], sizeof(files.acdbFiles[0].fileName) - 1);
	files.acdbFiles[0].fileNameLen = strlen(files.acdbFiles[0].fileName);
	init.acdb_files = &files;
	init.max_num_ready_checks = 1;
	init.ready_check_interval_ms = 100;
	note("init", gsl_init(&init));

	note("open rx", rc = gsl_open(&rx, &none, &grx));
	note("open tx", rc = gsl_open(&tx, &none, &gtx));
	/* PAL plugin START: VSID on both, TX channel info, cal keys (volume 4/5 -> index 1) */
	note("rx vsid", vcpm(grx, 0x080011BC, &vsid, 1));
	note("tx vsid", vcpm(gtx, 0x080011BC, &vsid, 1));
	{
		uint32_t ch[] = { vsid, 2 };
		note("tx channel info", vcpm(gtx, 0x08001310, ch, 2));
	}
	{
		uint32_t keys[] = { vsid, 3, 0x08001166, 1, 0x080011B6, 0, 0x08001167, 0 };
		note("rx cal keys", vcpm(grx, 0x0800116B, keys, 8));
	}
	note("prepare rx", gsl_ioctl(grx, GSL_CMD_PREPARE, NULL, 0));
	note("start rx", gsl_ioctl(grx, GSL_CMD_START, NULL, 0));
	note("prepare tx", gsl_ioctl(gtx, GSL_CMD_PREPARE, NULL, 0));
	note("start tx", gsl_ioctl(gtx, GSL_CMD_START, NULL, 0));
	fclose(gpr_log);
	return 0;
}
