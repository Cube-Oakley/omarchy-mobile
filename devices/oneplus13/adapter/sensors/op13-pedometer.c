// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * op13-pedometer: the sensor hub's step counter, as a running total.
 *
 * Opens the SSC "pedometer" sensor (OPLUS, in the sensor DSP) and prints its
 * step count, one decimal number a line, at start and at every change. The
 * count runs from when this client enabled the sensor. Run it with
 * LIBSSC_SUSPEND_MODE=nowakeup and the libssc with patch 0003
 * (adapter/userspace/libssc): the hub then holds its events while the phone
 * sleeps instead of waking it, and the next delivered event carries the
 * total. Exits 1 when the sensor is missing or closes; the service
 * (oneplus13-steps.py) starts it again.
 *
 * Events, from the sensor's own protobuf (sns_pedometer): message 775, the
 * count when enabled, and 1028, a step event; both carry the count as
 * field 1 (varint).
 */
#include <glib-unix.h>
#include <libssc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#define MSG_STEP_EVENT_CONFIG 775
#define MSG_STEP_EVENT 1028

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
    if (msg != MSG_STEP_EVENT && msg != MSG_STEP_EVENT_CONFIG) return;
    long long steps = field1((const guint8 *)data->data, data->len);
    if (steps < 0) return;
    printf("%lld\n", steps);
    fflush(stdout);
}

static void opened(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    if (!ssc_sensor_open_finish(SSC_SENSOR(source), res, &error)) {
        fprintf(stderr, "op13-pedometer: open: %s\n", error ? error->message : "failed");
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
        fprintf(stderr, "op13-pedometer: no pedometer: %s\n", error ? error->message : "empty SUID response");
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

int main(void)
{
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGTERM, stop, NULL);
    g_unix_signal_add(SIGINT, stop, NULL);
    ssc_sensor_new("pedometer", NULL, discovered, NULL);
    g_main_loop_run(loop);
    g_clear_object(&client);
    g_clear_object(&sensor);
    g_main_loop_unref(loop);
    return result;
}
