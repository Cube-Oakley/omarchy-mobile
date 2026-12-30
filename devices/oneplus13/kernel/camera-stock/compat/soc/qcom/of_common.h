/* SPDX-License-Identifier: GPL-2.0-only */
/* Mainline probe shim: the DDR type (LPDDR5X on SM8750). */
#ifndef _COMPAT_QCOM_OF_COMMON_H
#define _COMPAT_QCOM_OF_COMMON_H
#define DDR_TYPE_LPDDR5X	8
static inline int of_fdt_get_ddrtype(void) { return DDR_TYPE_LPDDR5X; }
#endif
