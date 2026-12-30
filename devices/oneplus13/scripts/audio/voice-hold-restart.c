// SPDX-License-Identifier: GPL-2.0-only
/* Hold both hostless PCMs open. Never dials or sends audio from userspace. */
#include <alsa/asoundlib.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }
static int configure(snd_pcm_t *pcm, unsigned int channels)
{
    snd_pcm_hw_params_t *p;
    snd_pcm_hw_params_alloca(&p);
    unsigned int rate = 48000, periods = 4;
    snd_pcm_uframes_t period = 3840; /* mono capture minimum is 6144 bytes */
    int rc;
#define CHECK(call) do { rc = (call); if (rc < 0) { fprintf(stderr, "%s: %s\n", #call, snd_strerror(rc)); return rc; } } while (0)
    CHECK(snd_pcm_hw_params_any(pcm, p));
    CHECK(snd_pcm_hw_params_set_access(pcm, p, SND_PCM_ACCESS_RW_INTERLEAVED));
    CHECK(snd_pcm_hw_params_set_format(pcm, p, SND_PCM_FORMAT_S16_LE));
    CHECK(snd_pcm_hw_params_set_channels(pcm, p, channels));
    CHECK(snd_pcm_hw_params_set_rate(pcm, p, rate, 0));
    CHECK(snd_pcm_hw_params_set_period_size(pcm, p, period, 0));
    CHECK(snd_pcm_hw_params_set_periods(pcm, p, periods, 0));
    CHECK(snd_pcm_hw_params(pcm, p));
    snd_pcm_sw_params_t *sw;
    snd_pcm_uframes_t boundary;
    snd_pcm_sw_params_alloca(&sw);
    CHECK(snd_pcm_sw_params_current(pcm, sw));
    CHECK(snd_pcm_sw_params_get_boundary(sw, &boundary));
    CHECK(snd_pcm_sw_params_set_start_threshold(pcm, sw, boundary));
    CHECK(snd_pcm_sw_params_set_stop_threshold(pcm, sw, boundary));
    CHECK(snd_pcm_sw_params(pcm, sw));
    return 0;
}
static volatile sig_atomic_t restart_pending;
static void restart_tx(int sig) { (void)sig; restart_pending = 1; }

int main(int argc, char **argv)
{
    snd_pcm_t *rx = NULL, *tx = NULL;
    unsigned int seconds = 20;
    unsigned int tx_channels = 1;
    int rc = 1, err, arg = 1;
    if (arg < argc && !strcmp(argv[arg], "--stereo")) { tx_channels = 2; arg++; }
    if (argc - arg > 1) { fprintf(stderr, "usage: %s [--stereo] [seconds 1..300 | --hold]\n", argv[0]); return 2; }
    if (arg < argc && !strcmp(argv[arg], "--hold")) seconds = 0;
    else if (arg < argc) { char *end; unsigned long n = strtoul(argv[arg], &end, 10);
        if (*end || n < 1 || n > 300) return 2;
        seconds = n;
    }
    signal(SIGINT, stop); signal(SIGTERM, stop); signal(SIGUSR1, restart_tx);
    err = snd_pcm_open(&rx, "hw:0,4", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) { fprintf(stderr, "open RX: %s\n", snd_strerror(err)); goto out; }
    err = snd_pcm_open(&tx, "hw:0,5", SND_PCM_STREAM_CAPTURE, 0);
    if (err < 0) { fprintf(stderr, "open TX: %s\n", snd_strerror(err)); goto out; }
    puts("Both voice graphs opened"); fflush(stdout);
    if (configure(rx, 2) < 0 || configure(tx, tx_channels) < 0) goto out;
    /* snd_pcm_hw_params() already prepares each PCM through alsa-lib. */
    /* One dummy ALSA frame permits the playback START ioctl. The hostless
     * driver never maps or submits this buffer to the DSP. START is still
     * needed to start the DPCM hardware back ends (I2S and codec DMA). */
    short silence[2] = {0, 0};
    if ((err = snd_pcm_writei(rx, silence, 1)) != 1) {
        fprintf(stderr, "prime RX: %s\n", snd_strerror(err)); goto out;
    }
    if ((err = snd_pcm_start(rx)) < 0) { fprintf(stderr, "start RX: %s\n", snd_strerror(err)); goto out; }
    if ((err = snd_pcm_start(tx)) < 0) { fprintf(stderr, "start TX: %s\n", snd_strerror(err)); goto out; }
    puts("Voice RX/TX and hardware back ends started"); fflush(stdout);
    if (!seconds) {
        while (!stopping) {
            pause();
            if (restart_pending) {
                /* Bench: stop, re-prepare and restart TX (graph stays open). */
                restart_pending = 0;
                int e1 = snd_pcm_drop(tx), e2 = snd_pcm_prepare(tx), e3 = snd_pcm_start(tx);
                printf("TX restarted: drop %d prepare %d start %d\n", e1, e2, e3); fflush(stdout);
            }
        }
    }
    else while (seconds-- && !stopping) sleep(1);
    rc = 0;
out:
    if (tx) { snd_pcm_drop(tx); snd_pcm_close(tx); }
    if (rx) { snd_pcm_drop(rx); snd_pcm_close(rx); }
    return rc;
}
