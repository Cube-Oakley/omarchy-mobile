/* SPDX-License-Identifier: MIT
 * Hash visible NV12/P010 samples without saving decoded images or padding.
 * Build: cc -O2 -Wall -Wextra -Werror codec-digest.c -o codec-digest \
 *           $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0)
 * Usage: codec-digest WIDTH HEIGHT FRAMES 'filesrc ... ! decoder ! appsink name=sink'
 * Compare sha256 with ffmpeg's rawvideo output in the reported pixel format.
 */
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <gst/video/video-info-dma.h>
#include <stdio.h>

static guint number(const char *s)
{
	char *end;

	guint64 n = g_ascii_strtoull(s, &end, 10);
	return *s && !*end && n > 0 && n <= G_MAXUINT ? (guint)n : 0;
}

int main(int argc, char **argv)
{
	GstElement *pipeline = NULL, *sink = NULL;
	GstBus *bus = NULL;
	GChecksum *sum = NULL;
	GError *error = NULL;
	guint width, height, expected, frames = 0;
	GstVideoFormat format = GST_VIDEO_FORMAT_UNKNOWN;
	gint64 start;
	int rc = 1;

	if (argc != 5 || !(width = number(argv[1])) ||
	    !(height = number(argv[2])) || !(expected = number(argv[3])) ||
	    width > 8192 || height > 8192 || width % 2 || height % 2) {
		fprintf(stderr, "Usage: codec-digest EVEN_WIDTH EVEN_HEIGHT FRAMES PIPELINE\n");
		return 2;
	}
	gst_init(NULL, NULL);
	pipeline = gst_parse_launch(argv[4], &error);
	if (error || !pipeline || !GST_IS_BIN(pipeline))
		goto out;
	sink = gst_bin_get_by_name(GST_BIN(pipeline), "sink");
	if (!sink || !GST_IS_APP_SINK(sink)) {
		fprintf(stderr, "Pipeline requires appsink name=sink\n");
		goto out;
	}
	g_object_set(sink, "sync", FALSE, "max-buffers", 2u, "drop", FALSE, NULL);
	bus = gst_element_get_bus(pipeline);
	sum = g_checksum_new(G_CHECKSUM_SHA256);
	start = g_get_monotonic_time();
	if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
		goto out;
	for (;;) {
		GstSample *sample;
		GstMessage *message;
		GstVideoInfo info;
		GstVideoFrame frame;
		GstVideoCropMeta *crop;
		guint x = 0, y = 0, bpp;

		if (g_get_monotonic_time() - start > 60 * G_USEC_PER_SEC) {
			fprintf(stderr, "Decode deadline exceeded\n");
			goto out;
		}
		sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), GST_SECOND);
		message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
		if (message) {
			gst_message_parse_error(message, &error, NULL);
			gst_message_unref(message);
			if (sample)
				gst_sample_unref(sample);
			goto out;
		}
		if (!sample) {
			if (gst_app_sink_is_eos(GST_APP_SINK(sink)))
				break;
			continue;
		}
		gst_video_info_init(&info);
		if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample))) {
			gst_sample_unref(sample);
			goto out;
		}
		if (GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_DMA_DRM) {
			GstVideoInfoDmaDrm drm;

			gst_video_info_dma_drm_init(&drm);
			if (!gst_video_info_dma_drm_from_caps(&drm, gst_sample_get_caps(sample)) ||
			    drm.drm_modifier != 0 || !gst_video_info_dma_drm_to_video_info(&drm, &info)) {
				fprintf(stderr, "Cannot hash non-linear DMA frames\n");
				gst_sample_unref(sample);
				goto out;
			}
		}
		crop = gst_buffer_get_video_crop_meta(gst_sample_get_buffer(sample));
		if (crop) {
			x = crop->x;
			y = crop->y;
		}
		if ((crop ? crop->width : (guint)info.width) != width ||
		    (crop ? crop->height : (guint)info.height) != height ||
		    x % 2 || y % 2 || width > (guint)info.width || height > (guint)info.height ||
		    x > (guint)info.width - width || y > (guint)info.height - height ||
		    (format != GST_VIDEO_FORMAT_UNKNOWN && format != GST_VIDEO_INFO_FORMAT(&info))) {
			fprintf(stderr, "Unexpected visible dimensions or format change\n");
			gst_sample_unref(sample);
			goto out;
		}
		format = GST_VIDEO_INFO_FORMAT(&info);
		if (format != GST_VIDEO_FORMAT_NV12 && format != GST_VIDEO_FORMAT_P010_10LE) {
			fprintf(stderr, "Unsupported format %s\n", gst_video_format_to_string(format));
			gst_sample_unref(sample);
			goto out;
		}
		bpp = format == GST_VIDEO_FORMAT_NV12 ? 1 : 2;
		if (!gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ)) {
			gst_sample_unref(sample);
			goto out;
		}
		for (guint plane = 0; plane < 2; plane++) {
			gint stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, plane);
			guint div = plane ? 2 : 1;
			const guint8 *data = GST_VIDEO_FRAME_PLANE_DATA(&frame, plane);

			if (stride < (gint)((x + width) * bpp)) {
				gst_video_frame_unmap(&frame);
				gst_sample_unref(sample);
				goto out;
			}
			for (guint row = 0; row < height / div; row++)
				g_checksum_update(sum, data + (y / div + row) * stride + x * bpp,
						  width * bpp);
		}
		gst_video_frame_unmap(&frame);
		gst_sample_unref(sample);
		if (++frames > expected) {
			fprintf(stderr, "Too many decoded frames\n");
			goto out;
		}
	}
	if (frames != expected) {
		fprintf(stderr, "Decoded %u frames; expected %u\n", frames, expected);
		goto out;
	}
	printf("{\"frames\":%u,\"width\":%u,\"height\":%u,\"format\":\"%s\","
	       "\"sha256\":\"%s\",\"seconds\":%.3f}\n", frames, width, height,
	       gst_video_format_to_string(format), g_checksum_get_string(sum),
	       (g_get_monotonic_time() - start) / (double)G_USEC_PER_SEC);
	rc = 0;
out:
	if (error) {
		fprintf(stderr, "%s\n", error->message);
		g_error_free(error);
	}
	if (pipeline)
		gst_element_set_state(pipeline, GST_STATE_NULL);
	if (bus)
		gst_object_unref(bus);
	if (sink)
		gst_object_unref(sink);
	if (pipeline)
		gst_object_unref(pipeline);
	if (sum)
		g_checksum_free(sum);
	return rc;
}
