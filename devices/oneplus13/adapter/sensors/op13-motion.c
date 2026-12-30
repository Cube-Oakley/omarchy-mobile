// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * op13-motion: whether the phone is moving, from the sensor hub.
 *
 * Opens the SSC's absolute motion detector ("amd", QTI's ccd_amd: it runs
 * on the accelerometer's own motion interrupt in the hub's low-power island
 * and reports only a change) and prints its state, one line an event:
 * "still" or "moving" (or "state N" for one it does not know). The hub
 * wakes the phone for each event (libssc's default delivery), which is the
 * point: programs that would look again and again while the phone lies
 * still (the car key at the edge of range, the pocket check under the
 * clock) can rest until it moves. Exits 1 when the sensor is missing or
 * closes; the service (oneplus13-motion.py) starts it again.
 *
 * Events: message 772 (sns_amd's event), field 1 the state: 1 stationary,
 * 2 motion (seen on this phone, October 21).
 *
 *   op13-motion [DATA-TYPE]   (default amd)
 */
#include <glib-unix.h>
#include <libssc.h>
#include <signal.h>
#include <stdio.h>

#define MSG_AMD_EVENT 772

static GMainLoop *loop;
static SSCSensor *sensor;
static GObject *client;
static guint64 uid_high, uid_low;
static int result = 1;

/* Field 1 as a varint from a protobuf message, or -1. */
static long long field1(const guint8 *p, guint len)
{
    guint i = 0;
    while (i < len) {
        guint64 key = 0;
        int shift = 0;
        while (i < len) {
            guint8 b = p[i++];
            key |= (guint64)(b & 0x7f) << shift;
            if (!(b & 0x80)) break;
            shift += 7;
        }
        guint field = key >> 3, wire = key & 7;
        if (wire == 0) {
            guint64 value = 0;
            shift = 0;
            while (i < len) {
                guint8 b = p[i++];
                value |= (guint64)(b & 0x7f) << shift;
                if (!(b & 0x80)) break;
                shift += 7;
            }
            if (field == 1) return (long long)value;
        } else if (wire == 5) {
            i += 4;
        } else if (wire == 1) {
            i += 8;
        } else if (wire == 2) {
            guint64 n = 0;
            shift = 0;
            while (i < len) {
                guint8 b = p[i++];
                n |= (guint64)(b & 0x7f) << shift;
                if (!(b & 0x80)) break;
                shift += 7;
            }
            i += n;
        } else {
            return -1;
        }
    }
    return -1;
}

static void report(GObject *source, guint msg, guint64 high, guint64 low,
                   GArray *data, gpointer unused)
{
    (void)source; (void)unused;
    if (high != uid_high || low != uid_low) return;
    long long state = field1((const guint8 *)data->data, data->len);
    if (msg != MSG_AMD_EVENT) printf("message %u field1 %lld bytes %u\n", msg, state, data->len);
    else if (state == 1) puts("still");
    else if (state == 2) puts("moving");
    else printf("state %lld\n", state);
    fflush(stdout);
}

static void opened(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    if (!ssc_sensor_open_finish(SSC_SENSOR(source), res, &error)) {
        fprintf(stderr, "op13-motion: open: %s\n", error ? error->message : "failed");
        g_clear_error(&error);
        g_main_loop_quit(loop);
    }
}

static void discovered(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)source; (void)unused;
    GError *error = NULL;
    sensor = ssc_sensor_new_finish(res, &error);
    if (!sensor) {
        fprintf(stderr, "op13-motion: no motion detector: %s\n", error ? error->message : "empty SUID response");
        g_clear_error(&error);
        g_main_loop_quit(loop);
        return;
    }
    g_object_get(sensor, SSC_SENSOR_UID_HIGH, &uid_high, SSC_SENSOR_UID_LOW, &uid_low,
                 SSC_SENSOR_CLIENT, &client, NULL);
    g_signal_connect(client, "report", G_CALLBACK(report), NULL);
    ssc_sensor_open(sensor, NULL, opened, NULL);
}

static gboolean stop(gpointer unused)
{
    (void)unused;
    result = 0;
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGTERM, stop, NULL);
    g_unix_signal_add(SIGINT, stop, NULL);
    ssc_sensor_new(argc > 1 ? argv[1] : "amd", NULL, discovered, NULL);
    g_main_loop_run(loop);
    g_clear_object(&client);
    g_clear_object(&sensor);
    g_main_loop_unref(loop);
    return result;
}
