# SPDX-License-Identifier: BSD-3-Clause
# Hostless voice: only the real graph boundaries appear in DAPM. The opt-in
# q6apm voice loader supplies the remaining modules from private stock ACDB.
include(`util/pcm.m4')dnl
include(`audioreach/subgraph.m4')dnl
include(`audioreach/container.m4')dnl

define(`OP13_VOICE_ENDPOINT', `
SectionVendorTuples."NAME_PREFIX.voice_tuples" {
    tokens "audioreach_tokens"
    tuples."word.u32_data" {
        AR_TKN_U32_MODULE_INSTANCE_ID STR($1)
        AR_TKN_U32_MODULE_ID STR($2)
        AR_TKN_U32_MODULE_MAX_IP_PORTS "1"
        AR_TKN_U32_MODULE_MAX_OP_PORTS "1"
        AR_TKN_U32_MODULE_SRC_OP_PORT_ID "1"
        AR_TKN_U32_MODULE_DST_IN_PORT_ID "2"
        AR_TKN_U32_MODULE_SRC_INSTANCE_ID STR($1)
        AR_TKN_U32_MODULE_DST_INSTANCE_ID "0"
    }
}
SectionData."NAME_PREFIX.voice_data" { tuples "NAME_PREFIX.voice_tuples" }
SectionWidget."NAME_PREFIX.voice" {
    index "1"
    type "$3"
    stream_name "$4"
    no_pm "true"
    subseq "10"
    data [ "NAME_PREFIX.sub_graph1_data" "NAME_PREFIX.container1_data" "NAME_PREFIX.voice_data" ]
}
')dnl

define(`NAME_PREFIX', `stream4')dnl
AR_PCM_PLAYBACK(4, `S16_LE', 48000, 48000, 2, 2)
AR_SUBGRAPH(1, 4, 0xb00001bc, APM_SG_PERF_MODE_LOW_LATENCY, APM_SUB_GRAPH_DIRECTION_RX, APM_SUB_GRAPH_SID_AUDIO_PLAYBACK)
AR_CONTAINER(1, 0xe00001bc, APM_CONTAINER_TYPE_ID_GC, 8192, APM_CONT_GRAPH_POS_STREAM, APM_PROC_DOMAIN_ID_ADSP)
ifdef(`OP13_VOICE_ECNS', `OP13_VOICE_ENDPOINT(0x4614, MODULE_ID_SPLITTER, `aif_in', `MultiMedia5 Playback')', `OP13_VOICE_ENDPOINT(0x4432, MODULE_ID_MFC, `aif_in', `MultiMedia5 Playback')')
STREAM_PLAYBACK_MIXER(4, 1)

define(`NAME_PREFIX', `stream5')dnl
ifdef(`OP13_VOICE_ECNS', `AR_PCM_CAPTURE(5, `S16_LE', 48000, 48000, 2, 2)', `AR_PCM_CAPTURE(5, `S16_LE', 48000, 48000, 1, 1)')
AR_SUBGRAPH(1, 5, 0xb000003f, APM_SG_PERF_MODE_LOW_LATENCY, APM_SUB_GRAPH_DIRECTION_TX, APM_SUB_GRAPH_SID_AUDIO_RECORD)
AR_CONTAINER(1, 0xe000003f, APM_CONTAINER_TYPE_ID_GC, 8192, APM_CONT_GRAPH_POS_STREAM, APM_PROC_DOMAIN_ID_ADSP)
ifdef(`OP13_VOICE_ECNS', `OP13_VOICE_ENDPOINT(0x4448, 0x0700105a, `aif_out', `MultiMedia6 Capture')', `OP13_VOICE_ENDPOINT(0x47b8, MODULE_ID_LOG, `aif_out', `MultiMedia6 Capture')')
STREAM_DEVICE_CAPTURE_MIXER(5, ``TX_CODEC_DMA_TX_3'')
STREAM_DEVICE_CAPTURE_ROUTE(5, ``MultiMedia6 Mixer'', ``TX_CODEC_DMA_TX_3, device120.logger1'')
SectionGraph."voice-tx-boundary" {
    index "5"
    lines [ "stream5.voice, , MultiMedia6 Mixer" ]
}
