// SPDX-License-Identifier: GPL-2.0-or-later
/* SSC discovery and short sample probes; never writes registry/calibration. */
#include <libssc.h>
#include <stdio.h>
#include <stdlib.h>
static GMainLoop *loop;
static SSCSensor *active;
static GObject *client;
static guint64 uid_high, uid_low;
static guint seconds, samples;
static gulong report_id;
static int result = 1;
static void report(GObject *source, guint msg, guint64 high, guint64 low,
                   GArray *data, gpointer unused)
{
    (void)source; (void)unused;
    static guint reports;
    if (high != uid_high || low != uid_low) return;
    if (msg == 1025) samples++;
    if (++reports > 12) return;
    printf("sample msg=%u bytes=%u data=", msg, data->len);
    for (guint i = 0; i < data->len && i < 128; i++) printf("%02x", (unsigned char)data->data[i]);
    puts(""); fflush(stdout);
}
static void closed(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    if (!ssc_sensor_close_finish(SSC_SENSOR(source), res, &error)) {
        fprintf(stderr, "close: %s\n", error ? error->message : "failed"); result = 1;
    } else result = samples ? 0 : 1;
    g_clear_error(&error); g_main_loop_quit(loop);
}
static gboolean finish(gpointer unused)
{
    (void)unused;
    ssc_sensor_close(active, NULL, closed, NULL);
    return G_SOURCE_REMOVE;
}
static void opened(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)unused;
    GError *error = NULL;
    if (!ssc_sensor_open_finish(SSC_SENSOR(source), res, &error)) {
        fprintf(stderr, "open: %s\n", error ? error->message : "failed");
        g_clear_error(&error); g_main_loop_quit(loop); return;
    }
    g_timeout_add_seconds(seconds, finish, NULL);
}
static void discovered(GObject *source, GAsyncResult *res, gpointer unused)
{
    (void)source; (void)unused;
    GError *error = NULL;
    active = ssc_sensor_new_finish(res, &error);
    if (active) {
        gchar *name = NULL, *vendor = NULL, *type = NULL;
        gboolean available = FALSE;
        gfloat rate = 0;
        g_object_get(active, SSC_SENSOR_NAME, &name, SSC_SENSOR_VENDOR, &vendor,
                     SSC_SENSOR_DATA_TYPE, &type, SSC_SENSOR_UID_HIGH, &uid_high,
                     SSC_SENSOR_UID_LOW, &uid_low, NULL);
        /* libssc 0.4.4 incorrectly declares these as strings. Never pass a
         * four-byte destination to a property getter expecting a pointer. */
        GParamSpec *available_spec = g_object_class_find_property(G_OBJECT_GET_CLASS(active), SSC_SENSOR_AVAILABLE);
        GParamSpec *rate_spec = g_object_class_find_property(G_OBJECT_GET_CLASS(active), SSC_SENSOR_SAMPLE_RATE);
        gboolean typed = available_spec && rate_spec &&
            G_PARAM_SPEC_VALUE_TYPE(available_spec) == G_TYPE_BOOLEAN &&
            G_PARAM_SPEC_VALUE_TYPE(rate_spec) == G_TYPE_FLOAT;
        if (typed) g_object_get(active, SSC_SENSOR_AVAILABLE, &available, SSC_SENSOR_SAMPLE_RATE, &rate, NULL);
        printf("type=%s name=%s vendor=%s available=%s rate=%.3f uid=%016lx%016lx\n",
               type ? type : "", name ? name : "", vendor ? vendor : "",
               typed ? (available ? "yes" : "no") : "unknown-property-type", rate,
               (unsigned long)uid_high, (unsigned long)uid_low);
        g_free(name); g_free(vendor); g_free(type); fflush(stdout);
        if (seconds) {
            g_object_get(active, SSC_SENSOR_CLIENT, &client, NULL);
            report_id = g_signal_connect(client, "report", G_CALLBACK(report), NULL);
            ssc_sensor_open(active, NULL, opened, NULL);
            return;
        }
        result = 0;
    } else printf("unavailable: %s\n", error ? error->message : "empty SUID response");
    g_clear_error(&error); g_main_loop_quit(loop);
}
int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) { fprintf(stderr, "usage: %s data-type [sample-seconds 1..10]\n", argv[0]); return 2; }
    if (argc == 3) {
        char *end; unsigned long n = strtoul(argv[2], &end, 10);
        if (*end || n < 1 || n > 10) return 2;
        seconds = n;
    }
    loop = g_main_loop_new(NULL, FALSE);
    ssc_sensor_new(argv[1], NULL, discovered, NULL);
    g_main_loop_run(loop);
    if (report_id) g_signal_handler_disconnect(client, report_id);
    g_clear_object(&client); g_clear_object(&active);
    g_main_loop_unref(loop);
    return result;
}
