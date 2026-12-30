/* SPDX-License-Identifier: GPL-2.0-only */
/* Mainline probe shim: no fused-off camera blocks (every sub-part present). */
#ifndef _COMPAT_QCOM_SOCINFO_H
#define _COMPAT_QCOM_SOCINFO_H
#include <linux/string.h>
#define PART_CAMERA		1
#define CAM_COMPAT_CAMERA_PARTS	1
static inline int socinfo_get_part_count(int part) { return CAM_COMPAT_CAMERA_PARTS; }
static inline int socinfo_get_subpart_info(int part, unsigned int *info, unsigned int n)
{
	memset(info, 0, sizeof(*info) * n);
	return 0;
}
#endif
