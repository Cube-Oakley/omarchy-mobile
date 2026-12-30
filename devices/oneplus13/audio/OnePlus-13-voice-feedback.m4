# SPDX-License-Identifier: BSD-3-Clause
# Experimental raw amplifier feedback capture. Requires audio/0006 and the
# Speaker Feedback DT link. No speaker-protection algorithm is enabled here.
include(`OnePlus-13-voice-ecns.m4')dnl

STREAM_SG_PCM_ADD(audioreach/subgraph-stream-capture.m4, FRONTEND_DAI_MULTIMEDIA7,
	`S32_LE', 48000, 48000, 2, 2,
	0x0000400a, 0x0000400a, 0x000060a0, `110000')

DEVICE_SG_ADD(audioreach/subgraph-device-i2s-capture.m4, `Secondary', SECONDARY_MI2S_TX,
	`S32_LE', 48000, 48000, 2, 2,
	LPAIF_INTF_TYPE_LPAIF, I2S_INTF_TYPE_SECONDARY, SD_LINE_IDX_I2S_SD0, DATA_FORMAT_FIXED_POINT,
	0x0000400b, 0x0000400b, 0x000060b0, `SECONDARY_MI2S_TX')

STREAM_DEVICE_CAPTURE_MIXER(FRONTEND_DAI_MULTIMEDIA7, ``SECONDARY_MI2S_TX'')
STREAM_DEVICE_CAPTURE_ROUTE(FRONTEND_DAI_MULTIMEDIA7, ``MultiMedia7 Mixer'', ``SECONDARY_MI2S_TX, device19.logger1'')
