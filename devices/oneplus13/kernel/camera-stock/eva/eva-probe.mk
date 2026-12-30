# Mainline probe: Qualcomm's EVA driver (msm-eva) as stock builds it for
# SM8750 (sun.bzl), without the DSP path or MMRM.
ccflags-y += -DCONFIG_EVA_SUN=1
ccflags-y += -I$(EVA_ROOT)/compat -I$(CAMERA_KERNEL_ROOT)/compat
ccflags-y += -include $(CAMERA_KERNEL_ROOT)/compat/cam_mainline_compat.h
ccflags-y += -Wno-error=incompatible-pointer-types
ccflags-y += -DCVP_MAINLINE_PROBE=1
ccflags-y += -include $(EVA_ROOT)/compat/eva_mainline_compat.h
# Synx fences (kernel/camera-stock/synx): CamX gives EVA its input fences as
# synx handles.
ccflags-y += -I$(SYNX_ROOT)/msm/synx -I$(SYNX_ROOT)/include/uapi/synx/media
