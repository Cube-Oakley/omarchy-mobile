/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Stock's interconnect names on mainline's IDs. Stock's per-IFE CAMNOC paths
 * are CESTA voters (off here): they are the plain CAMNOC HF path.
 */
#include <dt-bindings/interconnect/qcom,sm8750-rpmh.h>
#define MASTER_CAMNOC_HF_CAM_IFE_0	MASTER_CAMNOC_HF
#define MASTER_CAMNOC_HF_CAM_IFE_1	MASTER_CAMNOC_HF
#define MASTER_CAMNOC_HF_CAM_IFE_2	MASTER_CAMNOC_HF
#define SLAVE_EBI1_CAM_IFE_0		SLAVE_EBI1
#define SLAVE_EBI1_CAM_IFE_1		SLAVE_EBI1
#define SLAVE_EBI1_CAM_IFE_2		SLAVE_EBI1
