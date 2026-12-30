#!/bin/bash
# Build the offline GSL replay (host): GSL + ACDB + OSAL from
# audioreach-graphservices, with gpr_fake.c in place of the GPR library.
set -e
cd "$(dirname "$0")"
G=${G:-../../../out/audio-survey/audioreach-graphservices}
INC="-I$G/gsl/inc -I$G/gsl/api -I$G/gsl/rtc_api -I$G/gsl/hw_rsc_api -I$G/gsl/dls_client_api
     -I$G/ar_osal/api -I$G/ar_util/api -I$G/ar_util/inc -I$G/gpr/api -I$G/acdb/api -I$G/acdb/inc
     -I$G/spf/api/ar_utils -I$G/spf/api/apm -I$G/spf/api/modules -I$G/spf/api/vcpm"
SRC=""
for f in gsl_graph gsl_main gsl_mdf_utils gsl_spf_timeout gsl_shmem_mgr gsl_subgraph \
         gsl_subgraph_pool gsl_common gsl_datapath gsl_dynamic_module_mgr gsl_spf_ss_state \
         gsl_rtc gsl_rtc_main gsl_hw_rsc_mgr gsl_msg_builder gsl_global_persist_cal \
         gsl_dls_client gsl_cshm_mgr; do SRC="$SRC $G/gsl/src/$f.c"; done
sed -e 's|syslog(prio, "%s - %s", tag, msg);|fprintf(stderr, "%d %s - %s\\n", prio, tag, msg);|' $G/ar_osal/src/linux/ar_osal_log.c > ar_osal_log_stderr.c
SRC="$SRC ar_osal_log_stderr.c"
for f in file_io heap mem_op mutex signal sleep string thread timer shmem_virtual stub_log_pkt_op; do
    SRC="$SRC $G/ar_osal/src/linux/ar_osal_$f.c"
done
SRC="$SRC $G/acdb/src/acdb*.c $G/ar_util/src/ar_util_data_log.c $G/ar_util/src/ar_util_err_detection.c $G/ar_util/src/ar_util_list.c"
gcc -O0 -g -w -fcommon -D__unused= -DAR_OSAL_USE_SYSLOG \
    -Wno-incompatible-pointer-types -Wno-implicit-function-declaration -Wno-int-conversion \
    $INC -o replay replay.c gpr_fake.c $SRC -lpthread "$@"
