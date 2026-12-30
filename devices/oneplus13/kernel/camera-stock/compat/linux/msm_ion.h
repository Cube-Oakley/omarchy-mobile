/* SPDX-License-Identifier: GPL-2.0-only */
/* Mainline probe shim: the ION constants the camera driver still names. */
#ifndef _COMPAT_MSM_ION_H
#define _COMPAT_MSM_ION_H
#define ION_HEAP(bit)			(1U << (bit))
#define ION_FLAG_CACHED			1
#define ION_FLAG_CP_CAMERA		(1U << 25)
#define ION_FLAG_CP_CDSP		(1U << 29)
#define ION_FLAG_SECURE			(1U << 31)
#define ION_SYSTEM_HEAP_ID		25
#define ION_CAMERA_HEAP_ID		20
#define ION_SECURE_DISPLAY_HEAP_ID	10
#endif
