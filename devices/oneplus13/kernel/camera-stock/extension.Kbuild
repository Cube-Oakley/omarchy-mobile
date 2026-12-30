# Mainline probe: OPLUS's camera_extension.ko (vendor/oplus/kernel/camera),
# as camera_extension_modules.bzl builds it: OPLUS's sensor, actuator, EEPROM
# and OIS commands hooked into camera.ko's subdevice ops, its OIS firmware
# loaders and the ToF drivers. Built by ../build.sh against camera.ko's tree
# (CAMERA_KERNEL_ROOT) and Module.symvers.
cam_dirs := $(shell find $(CAMERA_KERNEL_ROOT)/drivers -type f -name '*.h' -printf '%h\n' | sort -u)
ext_dirs := $(shell find $(src) -type f -name '*.h' -printf '%h\n' | sort -u)
ccflags-y += $(addprefix -I,$(ext_dirs)) -I$(src)
ccflags-y += $(addprefix -I,$(cam_dirs)) -I$(CAMERA_KERNEL_ROOT)
ccflags-y += -I$(CAMERA_KERNEL_ROOT)/include/uapi/camera -I$(CAMERA_KERNEL_ROOT)/include/uapi/camera/media
ccflags-y += -I$(CAMERA_KERNEL_ROOT)/compat
ccflags-y += -include $(CAMERA_KERNEL_ROOT)/compat/cam_mainline_compat.h
# camera.ko's configuration, which its headers depend on (probe.mk).
ccflags-y += -DCONFIG_SPECTRA_ISP=1 -DCONFIG_SPECTRA_ICP=1 -DCONFIG_SPECTRA_JPEG=1
ccflags-y += -DCONFIG_SPECTRA_SENSOR=1 -DCONFIG_SPECTRA_OPLUS=1
ccflags-y += -DCONFIG_SPECTRA_SECURE_CAMNOC_REG_UPDATE=1
ccflags-y += -DOPLUS_FEATURE_CAMERA_COMMON -DFEATURE_ENABLE=1
ccflags-y += -Wno-error=incompatible-pointer-types

sensor := cam_sensor_module
obj-m += camera_extension.o
camera_extension-y := main.o cam_ext_compat.o \
	$(sensor)/cam_actuator/cam_actuator_custom.o \
	$(sensor)/cam_sensor_io/cam_sensor_io_custom.o \
	$(sensor)/cam_sensor_io/cam_sensor_util_custom.o \
	$(sensor)/cam_eeprom/cam_eeprom_custom.o \
	$(sensor)/cam_sensor/cam_sensor_custom.o \
	$(sensor)/cam_ois/cam_ois_custom.o \
	$(sensor)/cam_ois/fw_download_interface.o \
	$(sensor)/cam_ois/SEM1217S/sem1217_fw.o \
	$(sensor)/cam_ois/BU24721/bu24721_fw.o \
	$(sensor)/cam_ois/DW9786/dw9786_fw.o \
	cam_monitor/cam_monitor.o \
	cam_utils/cam_debug.o \
	$(sensor)/cam_tof/cam_tof8801/tof8801_driver.o \
	$(sensor)/cam_tof/cam_tof8801/tof8801_bootloader.o \
	$(sensor)/cam_tof/cam_tof8801/tof_hex_interpreter.o \
	$(sensor)/cam_tof/cam_tof8801/tof8801_app0.o \
	$(sensor)/cam_tof/cam_tof8806/ams_i2c.o \
	$(sensor)/cam_tof/cam_tof8806/tmf8806_driver.o \
	$(sensor)/cam_tof/cam_tof8806/tmf8806_hex_interpreter.o \
	$(sensor)/cam_tof/cam_tof8806/tmf8806_shim.o \
	$(sensor)/cam_tof/cam_tof8806/tmf8806.o \
	$(sensor)/cam_tof/cam_tof8806/tmf8806_image.o \
	$(sensor)/cam_tof/cam_tof_common/tof_pdrv.o
