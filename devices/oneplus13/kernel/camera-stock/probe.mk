# Mainline probe: the core Spectra stack only (no CESTA, RPMh DRV, synx,
# MMRM or secure camera).
CONFIG_SPECTRA_ISP=y
CONFIG_SPECTRA_ICP=y
CONFIG_SPECTRA_JPEG=y
CONFIG_SPECTRA_SENSOR=y
CONFIG_INTERCONNECT_QCOM=y
CONFIG_SPECTRA_OPLUS=y
# Stock's Bazel build (camera_modules.bzl) turns the configs into defines and
# defines OPLUS's feature flags for every file; make needs them spelled out.
ccflags-y += -DCONFIG_SPECTRA_ISP=1 -DCONFIG_SPECTRA_ICP=1 -DCONFIG_SPECTRA_JPEG=1
ccflags-y += -DCONFIG_SPECTRA_SENSOR=1 -DCONFIG_SPECTRA_OPLUS=1
ccflags-y += -DOPLUS_FEATURE_CAMERA_COMMON -DFEATURE_ENABLE=1
ccflags-y += -I$(CAMERA_KERNEL_ROOT)/compat
ccflags-y += -include $(CAMERA_KERNEL_ROOT)/compat/cam_mainline_compat.h
# platform_driver.remove returns void now; the drivers' int returns are ignored.
ccflags-y += -Wno-error=incompatible-pointer-types
# The camera NoC's QoS is TrustZone's on SM8750: through an SCM call
# (compat/cam_compat_scm.c), as stock does.
ccflags-y += -DCONFIG_SPECTRA_SECURE_CAMNOC_REG_UPDATE=1
# The flash driver joins the camera only with downstream's QTI flash LED
# driver; compat/cam_compat_flash.c stands in for its two hooks.
ccflags-y += -DCONFIG_LEDS_QTI_FLASH=1
# Kbuild discovers header directories with an unsorted find. Both the UAPI
# and the sensor driver ship oplus_cam_sensor.h. The sensor sources need the
# driver's prototypes, regardless of the host filesystem's traversal order.
LINUXINCLUDE += -I$(CAMERA_KERNEL_ROOT)/drivers/oplus/cam_sensor_module/cam_link
