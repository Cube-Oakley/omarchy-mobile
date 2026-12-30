/* SPDX-License-Identifier: MIT */
/*
 * The camera bridge protocol: a camera HAL run as a service (the OnePlus 13's
 * stock camera stack in its lab, devices/oneplus13/adapter/userspace/
 * camera-stock/cam-bridge.cpp) and the camera engine (stockcamera.cpp).
 *
 * One SOCK_SEQPACKET connection at a time; every message is one struct
 * ocam_msg, and file descriptors ride along with SCM_RIGHTS.
 *
 *   engine -> bridge                      bridge -> engine
 *   LIST                                  CAMERA ... LIST_END
 *   OPEN camera, width, height, video,    OPENED (layout of the frames)
 *     video width, height, fps,
 *     stabilisation
 *                                         VIDEO_OPENED (the video stream's
 *                                           layout, in video mode)
 *                                         FRAME buffer (its dma-buf the first
 *                                           time), sequence, stream, timestamp
 *   RELEASE buffer, stream                FOCUS_STATE
 *   FOCUS x, y in 0..1 of the frame       PHOTO size (a memfd with the JPEG)
 *     (i[0] = 0: back to continuous)      ERROR text
 *   ZOOM ratio
 *   CAPTURE orientation (degrees)
 *   RECORD on (video mode: the video stream's frames come too)
 *   FLASH mode (off, auto, on for photos; torch: a steady light)
 *   CLOSE [i[0]: optional positive cookie] CLOSED cookie (after HAL release)
 *   MANUAL controls (pro mode)            MANUAL_CAPS (with each CAMERA)
 *                                         EXPOSURE (what the camera uses)
 *                                         RAW (a memfd with the sensor's
 *                                           picture, opened with OPEN_RAW)
 *
 * Frames are two-plane YUV, the DRM fourcc in OPENED or VIDEO_OPENED (NV21
 * for the viewfinder, NV12 for video): luma at offset 0, then interleaved
 * chroma at uvOffset, both planes with the same stride. Streams: 0 the
 * viewfinder, 2 video. Slow motion's video can instead come compressed
 * (OCAM_FOURCC_Q08C: Qualcomm's UBWC NV12, V4L2's Q08C, DRM's NV12 with the
 * QCOM_COMPRESSED modifier), several frames to a buffer.
 */
#pragma once

#include <stdint.h>

#define OCAM_SOCKET_NAME "omarchy/camera.sock"	/* under the lab's root */
/* Dual view's second camera, at once with the first (a camera pair the HAL
 * runs concurrently): the same protocol on a socket of its own */
#define OCAM_DUAL_SOCKET_NAME "omarchy/camera-dual.sock"
#define OCAM_VERSION 1

enum ocam_type {
	OCAM_LIST = 1,
	OCAM_CAMERA,		/* i: index, facing (0 back, 1 front), sensor orientation,
				 * flags; f: standard zoom min/max, stock photo min/max;
				 * text: name. Zero stock range means unavailable. */
	OCAM_LIST_END,		/* i[0]: cameras */
	OCAM_OPEN,		/* i: index, width, height, video; in video mode the
				 * video stream's width, height, frame rate and
				 * stabilisation (0: 1920x1080, 30 fps, off; stabilisation
				 * 1 on, 2 ultra steady: stock's super stabilisation,
				 * 1080p30 only, else on; | OCAM_OPEN_NIGHT for night
				 * video, at 30 fps; | OCAM_OPEN_LAPSE for time-lapse,
				 * at 30 fps, stabilised at level 1 if asked) */
	OCAM_OPENED,		/* i: width, height, stride, uvOffset, fourcc, jpeg width,
				 * jpeg height (in video mode: photos while recording,
				 * CAPTURE as in photo mode; 0 without) */
	OCAM_FRAME,		/* i: buffer, has fd, sequence, stream; t: timestamp (ns);
				 * f[0]: the zoom ratio it was taken at (0: unknown) */
	OCAM_RELEASE,		/* i: buffer, stream */
	OCAM_FOCUS,		/* i[0]: 1 focus at f[0], f[1]; 0 continuous */
	OCAM_FOCUS_STATE,	/* i[0]: 0 idle, 1 scanning, 2 focused, 3 failed */
	OCAM_ZOOM,		/* f[0]: zoom ratio; i[0]=1 uses stock photo range */
	OCAM_CAPTURE,		/* i[0]: JPEG orientation (degrees clockwise) */
	OCAM_PHOTO,		/* i[0]: bytes; fd: memfd with the JPEG */
	OCAM_CLOSE,
	OCAM_ERROR,		/* text */
	OCAM_RECORD,		/* i[0]: 1 start, 0 stop; i[1]: 1 holds exposure and
				 * white balance meanwhile (a panorama's sweep) */
	OCAM_VIDEO_OPENED,	/* i: width, height, stride, uvOffset, fourcc, frame
				 * rate, stabilisation (0, 1, 2 as in OPEN) | night video
				 * and time-lapse (OCAM_OPEN_NIGHT, OCAM_OPEN_LAPSE);
				 * compressed (fourcc OCAM_FOURCC_Q08C), i[3] is the bytes
				 * of each frame's share of a buffer and i[7] the frames in
				 * one, the first at offset 0, each 1 / frame rate after the
				 * one before (FRAME's timestamp is the first's) */
	OCAM_FLASH,		/* i[0]: enum ocam_flash */
	OCAM_CLOSED,		/* i[0]: CLOSE cookie; only after successful HAL close */
	OCAM_MANUAL_CAPS,	/* after a camera's CAMERA in the list: i: index, ISO
				 * min, max, white balance min, max (kelvin), exposure
				 * compensation min, max (steps of f[2] EV), the
				 * OCAM_MANUAL_* it takes; t: longest exposure (ns);
				 * f: shortest exposure (ns), nearest focus (diopters),
				 * EV step */
	OCAM_MANUAL,		/* pro mode's controls: those in i[0] (OCAM_MANUAL_*)
				 * set by hand, the rest automatic. i[1] ISO, i[2] white
				 * balance (kelvin), i[3] exposure compensation (steps,
				 * with automatic exposure), t exposure time (ns), f[0]
				 * focus distance (diopters, 0 far) */
	OCAM_EXPOSURE,		/* what the camera uses now, a few times a second: i[0]
				 * ISO, i[1] white balance (kelvin, 0 unknown); t exposure
				 * time (ns); f[0] focus distance (diopters) */
	OCAM_RAW,		/* a photo's RAW, beside its PHOTO, in sessions opened
				 * with OCAM_OPEN_RAW: i[0] bytes; fd: memfd with struct
				 * ocam_raw, the pixels and the lens shading map */
};

enum ocam_manual {
	OCAM_MANUAL_ISO = 1,
	OCAM_MANUAL_EXPOSURE = 2,	/* with ISO by hand, or shutter priority */
	OCAM_MANUAL_WB = 4,
	OCAM_MANUAL_FOCUS = 8,
	OCAM_MANUAL_EV = 16,
	OCAM_MANUAL_PRO = 32,	/* pro mode, everything automatic or not: the
				 * camera's own photos (the bridge ignores it) */
};

enum ocam_flash {
	OCAM_FLASH_OFF = 0,
	OCAM_FLASH_AUTO = 1,	/* photos, when the scene is dark */
	OCAM_FLASH_ON = 2,	/* photos, always */
	OCAM_FLASH_TORCH = 3,	/* a steady light (video) */
};

enum ocam_stream {
	OCAM_STREAM_VIEWFINDER = 0,
	OCAM_STREAM_PHOTO = 1,
	OCAM_STREAM_VIDEO = 2,
	OCAM_STREAM_RAW = 3,
};

enum ocam_camera_flags {
	OCAM_CAN_FOCUS = 1,
	OCAM_LOGICAL = 2,	/* switches lenses with the zoom ratio */
	OCAM_HAS_FLASH = 4,
	OCAM_VIDEO_4K = 8,		/* 3840x2160 video */
	OCAM_VIDEO_60 = 16,		/* 60 fps video */
	OCAM_VIDEO_STABILIZE = 32,	/* video stabilisation */
	OCAM_VIDEO_120 = 64,		/* slow motion: 1080p at 120 fps */
	OCAM_VIDEO_240 = 128,		/* 1080p at 240 fps */
	OCAM_VIDEO_480 = 256,		/* 720p at 480 fps */
	OCAM_CLOSE_ACK = 512,		/* CLOSE can acknowledge HAL ownership release */
	OCAM_VIDEO_NIGHT = 1024,	/* night video: stock's low-light video, 30 fps */
	OCAM_VIDEO_LAPSE = 2048,	/* time-lapse: stock's time-lapse session, 30 fps */
	OCAM_VIDEO_8K = 4096,		/* 7680x4320 at 30 fps: stock's 8K mode, main lens */
	OCAM_HAS_RAW = 8192,		/* photos can come with their RAW (OCAM_OPEN_RAW) */
};

/* VIDEO_OPENED's fourcc for compressed video (V4L2's 'Q08C') */
#define OCAM_FOURCC_Q08C 0x43383051u

/* OPEN's i[7] beside the stabilisation level; OCAM_OPEN_RAW: photos come
 * with their RAW (OCAM_RAW), on cameras with OCAM_HAS_RAW */
enum { OCAM_OPEN_NIGHT = 16, OCAM_OPEN_LAPSE = 32, OCAM_OPEN_RAW = 64 };

/*
 * OCAM_RAW's memfd starts with this: what a DNG needs besides the pixels
 * (Android's names in brackets). The pixels are 16 bits each in rows of
 * stride bytes, at pixelOffset; the lens shading map, if any, at
 * shadingOffset: shadingWidth x shadingHeight points of four gains each (R,
 * green on even rows, green on odd rows, B).
 */
struct ocam_raw {
	uint32_t size;			/* of this struct */
	uint32_t width, height, stride;
	uint32_t cfa;			/* 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR (COLOR_FILTER_ARRANGEMENT) */
	float black[4];			/* the 2x2 pattern's, row by row (DYNAMIC_BLACK_LEVEL) */
	float white;			/* (DYNAMIC_WHITE_LEVEL) */
	float neutral[3];		/* the white point in camera RGB (NEUTRAL_COLOR_POINT) */
	int32_t iso;
	int64_t exposureNs;
	float focalLength, aperture;	/* mm, f-number */
	int32_t orientation;		/* degrees clockwise to turn it upright */
	uint32_t illuminant1, illuminant2;	/* EXIF light sources (REFERENCE_ILLUMINANT) */
	float colour1[9], colour2[9];	/* XYZ to camera (COLOR_TRANSFORM) */
	float forward1[9], forward2[9];	/* camera to XYZ D50 (FORWARD_MATRIX) */
	float calibration1[9], calibration2[9];	/* (CALIBRATION_TRANSFORM) */
	uint32_t shadingWidth, shadingHeight;	/* 0: no map */
	uint32_t pixelOffset, shadingOffset;
	char model[32];			/* the sensor's camera, for the DNG's model */
};

struct ocam_msg {
	uint32_t type;
	uint32_t version;
	int32_t i[8];
	int64_t t;
	float f[4];
	char text[96];
};
