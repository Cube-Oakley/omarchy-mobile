# Mainline probe: Qualcomm's synx fences and IPCLite (synx-kernel/msm) as
# stock builds them for SM8750 (sun.bzl), without hardware fences
# (mm-drivers hw_fence).
ccflags-y += -I$(SYNX_ROOT)/include -I$(SYNX_ROOT)/include/uapi \
	     -I$(SYNX_ROOT)/include/uapi/synx/media -I$(SYNX_ROOT)/msm/synx
ccflags-y += -DTARGET_SYNX_ENABLE=1 -Wno-format -Wno-array-bounds

obj-m += synx-driver.o synx/ipclite.o
synx-driver-objs := synx/synx.o synx/synx_global.o synx/synx_util.o synx/synx_debugfs.o \
		    synx/synx_debugfs_util.o synx/synx_compat.o
