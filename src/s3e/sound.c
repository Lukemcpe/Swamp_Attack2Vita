/* s3eSound (PCM channels), s3eAudio (compressed music) and s3eVideo.
 *
 * Everything is mixed here into one 44.1 kHz stereo stream that the
 * platform plays from its own thread (sf_plat_audio_start). How the game
 * drives it (docs/RE_NOTES.md):
 *
 *   s3eSoundSetInt(DEFAULT_FREQ, 22050) once; effects are mono s16 WAV
 *   data at that rate, played with ChannelPlay(ch, pcm, bytes / 2,
 *   loop ? 0 : 1, 0) after ChannelSetInt(ch, VOLUME, 0..256).
 *   Music is an MP3: s3eAudioPlayFromBuffer, falling back to
 *   s3eAudioPlay(file), with an S3E_AUDIO_STOP callback for the end of
 *   the track. Every volume is 0..256.
 *
 * Video reports failure so any intro movie is skipped rather than waited on.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3.h"

#define OUT_RATE 44100
#define NCHAN    16
#define MAX_VOL  256

/* s3eSoundProperty / s3eSoundChannelProperty / s3eAudioProperty */
enum { SND_VOLUME = 0, SND_OUTPUT_FREQ = 1, SND_DEFAULT_FREQ = 2 };
enum { CH_PITCH = 0, CH_RATE = 1, CH_VOLUME = 3, CH_PAUSED = 5 };
enum { AUD_VOLUME = 0 };
enum { AUDIO_STOP_CB = 2 };

typedef struct {
    const int16_t *pcm;
    uint32_t len, loop_from;
    uint64_t pos;          /* 32.32 fixed point, in samples */
    uint64_t step;
    int32_t repeat;        /* plays left; 0 = forever */
    int32_t volume, paused, playing;
} sf_channel;

typedef struct {
    uint8_t *owned;        /* file data we loaded (NULL for game buffers) */
    const uint8_t *data;
    uint32_t size, start, pos;
    int32_t repeat, playing, paused, volume;
    mp3dec_t dec;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int frames, channels, hz;
    uint64_t fpos;         /* 32.32 into pcm, in frames */
} sf_music;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static sf_channel s_ch[NCHAN];
static sf_music s_music;
static int32_t s_master = MAX_VOL, s_default_freq = 22050;
static int s_started;
static volatile int s_music_ended;
static struct { s3eCallback fn; void *ud; } s_audio_cb[3];

static uint64_t step_for(int32_t hz)
{
    return ((uint64_t)(hz > 0 ? hz : 1) << 32) / OUT_RATE;
}

/* --- music decoding ------------------------------------------------------ */

static uint32_t skip_id3(const uint8_t *d, uint32_t n)
{
    if (n >= 10 && !memcmp(d, "ID3", 3))
        return 10 + ((uint32_t)(d[6] & 0x7f) << 21 | (uint32_t)(d[7] & 0x7f) << 14 |
                     (uint32_t)(d[8] & 0x7f) << 7 | (d[9] & 0x7f));
    return 0;
}

/* Decode the next frame into m->pcm; 0 at the end of the data. */
static int music_decode(sf_music *m)
{
    mp3dec_frame_info_t info;
    while (m->pos < m->size) {
        int n = mp3dec_decode_frame(&m->dec, m->data + m->pos, (int)(m->size - m->pos), m->pcm, &info);
        if (!info.frame_bytes)
            break;
        m->pos += (uint32_t)info.frame_bytes;
        if (n > 0) {
            m->frames = n;
            m->channels = info.channels;
            m->hz = info.hz;
            m->fpos = 0;
            return 1;
        }
    }
    return 0;
}

static void music_free(sf_music *m)
{
    free(m->owned);
    memset(m, 0, sizeof(*m));
    m->volume = MAX_VOL;
}

/* Called with the lock held. */
static void music_mix(int32_t *acc, int frames)
{
    sf_music *m = &s_music;
    int i;

    if (!m->playing || m->paused)
        return;
    for (i = 0; i < frames; i++) {
        uint32_t idx = (uint32_t)(m->fpos >> 32);
        int32_t l, r;
        while (idx >= (uint32_t)m->frames) {
            if (!music_decode(m)) {
                if (m->repeat == 1) {
                    m->playing = 0;
                    s_music_ended = 1;
                    return;
                }
                if (m->repeat > 1)
                    m->repeat--;
                m->pos = m->start;
                mp3dec_init(&m->dec);
                if (!music_decode(m)) {
                    m->playing = 0;
                    return;
                }
            }
            idx = (uint32_t)(m->fpos >> 32);
        }
        if (m->channels == 2) {
            l = m->pcm[idx * 2];
            r = m->pcm[idx * 2 + 1];
        } else {
            l = r = m->pcm[idx];
        }
        acc[i * 2] += l * m->volume / MAX_VOL;
        acc[i * 2 + 1] += r * m->volume / MAX_VOL;
        m->fpos += step_for(m->hz);
    }
}

/* --- PCM channels -------------------------------------------------------- */

static void channel_mix(sf_channel *c, int32_t *acc, int frames)
{
    int32_t vol = c->volume * s_master / MAX_VOL;
    int i;

    for (i = 0; i < frames; i++) {
        uint32_t idx = (uint32_t)(c->pos >> 32);
        int32_t a, b, frac, v;
        if (idx >= c->len) {
            if (c->repeat == 1) {
                c->playing = 0;
                return;
            }
            if (c->repeat > 1)
                c->repeat--;
            c->pos = (uint64_t)(c->loop_from < c->len ? c->loop_from : 0) << 32;
            idx = (uint32_t)(c->pos >> 32);
        }
        a = c->pcm[idx];
        b = idx + 1 < c->len ? c->pcm[idx + 1] : a;
        frac = (int32_t)((c->pos >> 16) & 0xffff);
        v = (a + ((b - a) * frac >> 16)) * vol / MAX_VOL;
        acc[i * 2] += v;
        acc[i * 2 + 1] += v;
        c->pos += c->step;
    }
}

static void mix(int16_t *out, int frames)
{
    int32_t acc[1024 * 2];
    int i, done = 0;

    while (done < frames) {
        int n = frames - done > 1024 ? 1024 : frames - done;
        memset(acc, 0, sizeof(int32_t) * (size_t)n * 2);
        pthread_mutex_lock(&s_lock);
        for (i = 0; i < NCHAN; i++)
            if (s_ch[i].playing && !s_ch[i].paused)
                channel_mix(&s_ch[i], acc, n);
        music_mix(acc, n);
        extern void sf_oal_mix(int32_t *acc, int frames);
        sf_oal_mix(acc, n);
        pthread_mutex_unlock(&s_lock);
        for (i = 0; i < n * 2; i++) {
            int32_t v = acc[i];
            out[done * 2 + i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        done += n;
    }
}

static void ensure_started(void)
{
    int start = 0;
    pthread_mutex_lock(&s_lock);
    if (!s_started) {
        s_started = 1;
        s_music.volume = MAX_VOL;
        start = 1;
    }
    pthread_mutex_unlock(&s_lock);
    if (start) {
        sf_plat_audio_start(OUT_RATE, mix);
        LOGI("audio: mixer started (%d Hz stereo, %d channels)", OUT_RATE, NCHAN);
    }
}

void sf_sound_poll(void)
{
    if (s_music_ended) {
        int32_t data[4] = { 0 };
        s_music_ended = 0;
        if (s_audio_cb[AUDIO_STOP_CB].fn)
            s_audio_cb[AUDIO_STOP_CB].fn(data, s_audio_cb[AUDIO_STOP_CB].ud);
    }
}

/* --- s3eSound ------------------------------------------------------------ */

static int32_t sf_s3eSoundGetFreeChannel(void)
{
    int i;
    ensure_started();
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < NCHAN && s_ch[i].playing; i++) {}
    pthread_mutex_unlock(&s_lock);
    return i < NCHAN ? i : -1;
}

static int32_t sf_s3eSoundChannelPlay(int32_t ch, const int16_t *pcm, uint32_t samples,
                                      int32_t repeat, int32_t loop_from)
{
    sf_channel *c;
    if (ch < 0 || ch >= NCHAN || !pcm || !samples)
        return S3E_RESULT_ERROR;
    ensure_started();
    pthread_mutex_lock(&s_lock);
    c = &s_ch[ch];
    c->pcm = pcm;
    c->len = samples;
    c->loop_from = loop_from > 0 ? (uint32_t)loop_from : 0;
    c->repeat = repeat;
    c->pos = 0;
    if (!c->step)
        c->step = step_for(s_default_freq);
    if (!c->volume)
        c->volume = MAX_VOL;
    c->paused = 0;
    c->playing = 1;
    pthread_mutex_unlock(&s_lock);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eSoundChannelStop(int32_t ch)
{
    if (ch < 0 || ch >= NCHAN)
        return S3E_RESULT_ERROR;
    pthread_mutex_lock(&s_lock);
    s_ch[ch].playing = 0;
    pthread_mutex_unlock(&s_lock);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eSoundChannelSetInt(int32_t ch, uint32_t prop, int32_t v)
{
    if (ch < 0 || ch >= NCHAN)
        return S3E_RESULT_ERROR;
    pthread_mutex_lock(&s_lock);
    switch (prop) {
    case CH_RATE:   s_ch[ch].step = step_for(v); break;
    case CH_PITCH:  s_ch[ch].step = (uint64_t)(v > 0 ? v : 1) << 16; break;   /* 16.16 */
    case CH_VOLUME: s_ch[ch].volume = v < 0 ? 0 : v > MAX_VOL ? MAX_VOL : v; break;
    case CH_PAUSED: s_ch[ch].paused = v != 0; break;
    default:
        LOGV("s3eSoundChannelSetInt(%d, %u, %d) ignored", (int)ch, (unsigned)prop, (int)v);
        break;
    }
    pthread_mutex_unlock(&s_lock);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eSoundSetInt(uint32_t prop, int32_t v)
{
    pthread_mutex_lock(&s_lock);
    if (prop == SND_VOLUME)
        s_master = v < 0 ? 0 : v > MAX_VOL ? MAX_VOL : v;
    else if (prop == SND_DEFAULT_FREQ && v > 0) {
        int i;
        s_default_freq = v;
        for (i = 0; i < NCHAN; i++)
            s_ch[i].step = step_for(v);
    }
    pthread_mutex_unlock(&s_lock);
    LOGI("s3eSoundSetInt(%u, %d)", (unsigned)prop, (int)v);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eSoundGetInt(uint32_t prop)
{
    int32_t v = 0;
    switch (prop) {
    case SND_VOLUME:       v = s_master; break;
    case SND_OUTPUT_FREQ:  v = OUT_RATE; break;
    case SND_DEFAULT_FREQ: v = s_default_freq; break;
    case 3:                v = NCHAN; break;
    default:               v = 0; break;
    }
    static int c; if (c++ < 10) LOGI("s3eSoundGetInt(%u) -> %d", (unsigned)prop, (int)v);
    return v;
}

static int32_t sf_s3eSoundGetError(void) { return 0; }

static void set_all_channels(int what)
{
    int i;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < NCHAN; i++) {
        if (what == 0)
            s_ch[i].playing = 0;
        else
            s_ch[i].paused = what == 1;
    }
    pthread_mutex_unlock(&s_lock);
}
static int32_t sf_s3eSoundStopAllChannels(void) { set_all_channels(0); return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eSoundPauseAllChannels(void) { set_all_channels(1); return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eSoundResumeAllChannels(void) { set_all_channels(2); return S3E_RESULT_SUCCESS; }

/* --- s3eAudio ------------------------------------------------------------ */

static int32_t music_start(uint8_t *owned, const uint8_t *data, uint32_t size, uint32_t repeat)
{
    sf_music *m = &s_music;
    int32_t vol;

    ensure_started();
    pthread_mutex_lock(&s_lock);
    vol = m->volume;
    music_free(m);
    m->volume = vol;
    m->owned = owned;
    m->data = data;
    m->size = size;
    m->start = m->pos = skip_id3(data, size) < size ? skip_id3(data, size) : 0;
    m->repeat = (int32_t)repeat;
    mp3dec_init(&m->dec);
    m->playing = music_decode(m);
    pthread_mutex_unlock(&s_lock);
    if (!m->playing) {
        LOGW("s3eAudio: no MP3 frames in %u bytes", (unsigned)size);
        return S3E_RESULT_ERROR;
    }
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eAudioPlay(const char *file, uint32_t repeat)
{
    uint32_t size = 0;
    uint8_t *data = file ? sf_file_load(file, &size) : NULL;
    LOGI("s3eAudioPlay(%s, %u)%s", file ? file : "", (unsigned)repeat, data ? "" : " -> not found");
    if (!data)
        return S3E_RESULT_ERROR;
    return music_start(data, data, size, repeat);
}

static int32_t sf_s3eAudioPlayFromBuffer(void *buf, uint32_t len, uint32_t repeat)
{
    if (!buf || !len)
        return S3E_RESULT_ERROR;
    LOGI("s3eAudioPlayFromBuffer(%u bytes, %u)", (unsigned)len, (unsigned)repeat);
    return music_start(NULL, buf, len, repeat);
}

static int32_t sf_s3eAudioStop(void)
{
    pthread_mutex_lock(&s_lock);
    s_music.playing = 0;
    pthread_mutex_unlock(&s_lock);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eAudioPause(void) { pthread_mutex_lock(&s_lock); s_music.paused = 1; pthread_mutex_unlock(&s_lock); return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eAudioResume(void) { pthread_mutex_lock(&s_lock); s_music.paused = 0; pthread_mutex_unlock(&s_lock); return S3E_RESULT_SUCCESS; }

static int32_t sf_s3eAudioSetInt(uint32_t prop, int32_t v)
{
    if (prop == AUD_VOLUME) {
        pthread_mutex_lock(&s_lock);
        s_music.volume = v < 0 ? 0 : v > MAX_VOL ? MAX_VOL : v;
        pthread_mutex_unlock(&s_lock);
    } else
        LOGI("s3eAudioSetInt(%u, %d) ignored", (unsigned)prop, (int)v);
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eAudioRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id >= 3)
        return S3E_RESULT_ERROR;
    s_audio_cb[id].fn = fn;
    s_audio_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

/* --- s3eVideo ------------------------------------------------------------ */

static int32_t sf_s3eVideoPlay(const char *file, uint32_t repeat, int32_t x, int32_t y,
                               int32_t w, int32_t h)
{
    LOGI("s3eVideoPlay(%s) -> unsupported, skipping", file ? file : "");
    return S3E_RESULT_ERROR;
}
static int32_t sf_s3eVideoIsPlaying(void) { return 0; }
static int32_t sf_s3eVideoStop(void) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eVideoRegister(uint32_t id, s3eCallback fn, void *ud) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eVideoUnRegister(uint32_t id, s3eCallback fn) { return S3E_RESULT_SUCCESS; }

const sf_export sf_exports_sound[] = {
    { "s3eSoundGetFreeChannel", (void *)sf_s3eSoundGetFreeChannel },
    { "s3eSoundChannelPlay", (void *)sf_s3eSoundChannelPlay },
    { "s3eSoundChannelStop", (void *)sf_s3eSoundChannelStop },
    { "s3eSoundChannelSetInt", (void *)sf_s3eSoundChannelSetInt },
    { "s3eSoundSetInt", (void *)sf_s3eSoundSetInt },
    { "s3eSoundGetInt", (void *)sf_s3eSoundGetInt },
    { "s3eSoundGetError", (void *)sf_s3eSoundGetError },
    { "s3eSoundStopAllChannels", (void *)sf_s3eSoundStopAllChannels },
    { "s3eSoundPauseAllChannels", (void *)sf_s3eSoundPauseAllChannels },
    { "s3eSoundResumeAllChannels", (void *)sf_s3eSoundResumeAllChannels },
    { "s3eAudioPlay", (void *)sf_s3eAudioPlay },
    { "s3eAudioPlayFromBuffer", (void *)sf_s3eAudioPlayFromBuffer },
    { "s3eAudioStop", (void *)sf_s3eAudioStop },
    { "s3eAudioPause", (void *)sf_s3eAudioPause },
    { "s3eAudioResume", (void *)sf_s3eAudioResume },
    { "s3eAudioSetInt", (void *)sf_s3eAudioSetInt },
    { "s3eAudioRegister", (void *)sf_s3eAudioRegister },
    { "s3eVideoPlay", (void *)sf_s3eVideoPlay },
    { "s3eVideoIsPlaying", (void *)sf_s3eVideoIsPlaying },
    { "s3eVideoStop", (void *)sf_s3eVideoStop },
    { "s3eVideoRegister", (void *)sf_s3eVideoRegister },
    { "s3eVideoUnRegister", (void *)sf_s3eVideoUnRegister },
    { NULL, NULL }
};

/* ==== Minimal OpenAL (openalext) mixer on the shared sceAudioOut thread ==== */
#define OAL_MAX_BUFS 512
#define OAL_MAX_SRCS 48
#define OAL_MAX_Q    32

#define OAL_FMT_MONO8    0x1100
#define OAL_FMT_MONO16   0x1101
#define OAL_FMT_STEREO8  0x1102
#define OAL_FMT_STEREO16 0x1103

#define OAL_PITCH             0x1003
#define OAL_LOOPING           0x1007
#define OAL_BUFFER            0x1009
#define OAL_GAIN              0x100A
#define OAL_SOURCE_STATE      0x1010
#define OAL_INITIAL           0x1011
#define OAL_PLAYING           0x1012
#define OAL_PAUSED            0x1013
#define OAL_STOPPED           0x1014
#define OAL_BUFFERS_QUEUED    0x1015
#define OAL_BUFFERS_PROCESSED 0x1016

#define OAL_FAKE_DEV ((void *)0x0A100001u)
#define OAL_FAKE_CTX ((void *)0x0A100002u)

typedef struct {
    uint8_t used;
    uint8_t channels;
    uint8_t bits;
    uint32_t freq;
    uint32_t frames;
    int16_t *pcm;
} oal_buf;

typedef struct {
    uint8_t used;
    uint8_t looping;
    uint8_t single_buf;
    int32_t state;
    float gain;
    float pitch;
    uint64_t pos;
    uint32_t q[OAL_MAX_Q];
    int q_head, q_count, q_proc;
} oal_src;

static oal_buf s_oal_bufs[OAL_MAX_BUFS];
static oal_src s_oal_srcs[OAL_MAX_SRCS];
static float s_oal_lgain = 1.0f;
static volatile int s_oal_suspended = 0;

void sf_oal_mix(int32_t *acc, int frames)
{
    int i, f;
    if (s_oal_suspended) return;
    for (i = 0; i < OAL_MAX_SRCS; i++) {
        oal_src *s = &s_oal_srcs[i];
        if (!s->used || s->state != OAL_PLAYING) continue;
        float g = s->gain * s_oal_lgain;
        if (g > 2.0f) g = 2.0f;
        int32_t gv = (int32_t)(g * 256.0f);
        if (gv <= 0) {
            /* Advance time even when muted so game state / queues keep progressing */
        }
        for (f = 0; f < frames; f++) {
            if (s->q_proc >= s->q_count) {
                s->state = OAL_STOPPED;
                break;
            }
            uint32_t bid = s->q[(s->q_head + s->q_proc) % OAL_MAX_Q];
            if (bid == 0 || bid >= OAL_MAX_BUFS || !s_oal_bufs[bid].used || !s_oal_bufs[bid].pcm || s_oal_bufs[bid].frames == 0) {
                s->q_proc++;
                s->pos = 0;
                continue;
            }
            oal_buf *b = &s_oal_bufs[bid];
            uint32_t idx = (uint32_t)(s->pos >> 32);
            if (idx >= b->frames) {
                if (s->looping && (s->single_buf || s->q_count == 1)) {
                    s->pos -= (uint64_t)b->frames << 32;
                    idx = (uint32_t)(s->pos >> 32);
                    if (idx >= b->frames) idx = 0;
                } else {
                    s->q_proc++;
                    s->pos = 0;
                    if (s->q_proc >= s->q_count) {
                        s->state = OAL_STOPPED;
                        break;
                    }
                    f--;
                    continue;
                }
            }
            if (gv > 0) {
                int32_t l, r;
                if (b->channels == 2) {
                    l = b->pcm[idx * 2];
                    r = b->pcm[idx * 2 + 1];
                } else {
                    l = r = b->pcm[idx];
                }
                acc[f * 2]     += (l * gv) >> 8;
                acc[f * 2 + 1] += (r * gv) >> 8;
            }
            float p = s->pitch > 0.05f ? s->pitch : 1.0f;
            s->pos += (uint64_t)((double)b->freq * (double)p / (double)OUT_RATE * 4294967296.0);
        }
    }
}

static int SOFTFP oal_get_error(void) { return 0; }
static int SOFTFP oal_noop(void) { return 0; }

static void SOFTFP oal_src_queue(uint32_t sid, int32_t n, const uint32_t *bufs)
{
    int i;
    if (sid == 0 || sid >= OAL_MAX_SRCS || !bufs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        s->single_buf = 0;
        for (i = 0; i < n && s->q_count < OAL_MAX_Q; i++) {
            s->q[(s->q_head + s->q_count) % OAL_MAX_Q] = bufs[i];
            s->q_count++;
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_src_unqueue(uint32_t sid, int32_t n, uint32_t *bufs)
{
    int i;
    if (sid == 0 || sid >= OAL_MAX_SRCS || !bufs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        for (i = 0; i < n && s->q_proc > 0; i++) {
            bufs[i] = s->q[s->q_head];
            s->q_head = (s->q_head + 1) % OAL_MAX_Q;
            s->q_count--;
            s->q_proc--;
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_get_sourcei(uint32_t sid, uint32_t prop, int32_t *val)
{
    if (!val) return;
    *val = 0;
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        switch (prop) {
        case OAL_SOURCE_STATE:      *val = s->state; break;
        case OAL_BUFFERS_QUEUED:    *val = s->q_count; break;
        case OAL_BUFFERS_PROCESSED: *val = s->q_proc; break;
        case OAL_LOOPING:           *val = s->looping; break;
        case OAL_BUFFER:            *val = (s->q_count > 0) ? (int32_t)s->q[s->q_head] : 0; break;
        default: break;
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_get_sourcef(uint32_t sid, uint32_t prop, float *val)
{
    if (!val) return;
    *val = 0.0f;
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        if (prop == OAL_GAIN) *val = s->gain;
        else if (prop == OAL_PITCH) *val = s->pitch;
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_sourcef(uint32_t sid, uint32_t prop, float val)
{
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        if (prop == OAL_GAIN) s->gain = val < 0.0f ? 0.0f : val;
        else if (prop == OAL_PITCH) s->pitch = val > 0.05f ? val : 1.0f;
        { static int c; if (c++ < 5) LOGI("oal_sourcef(sid=%u, %#x, %.2f)", (unsigned)sid, (unsigned)prop, val); }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_sourcei(uint32_t sid, uint32_t prop, int32_t val)
{
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        if (prop == OAL_LOOPING) s->looping = val != 0;
        else if (prop == OAL_BUFFER) {
            s->single_buf = 1;
            s->q_head = 0;
            s->q_proc = 0;
            s->pos = 0;
            if (val > 0 && val < OAL_MAX_BUFS) {
                s->q[0] = (uint32_t)val;
                s->q_count = 1;
            } else {
                s->q_count = 0;
            }
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_source_play(uint32_t sid)
{
    { static int c; if (c++ < 8) LOGI("oal_play_enter(sid=%u)", (unsigned)sid); }
    ensure_started();
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        if (s->state == OAL_STOPPED) { s->pos = 0; s->q_proc = 0; }
        s->state = OAL_PLAYING;
        { static int c; if (c++ < 8) LOGI("oal_play(sid=%u, q=%d, g=%.2f, lg=%.2f)", (unsigned)sid, s->q_count, s->gain, s_oal_lgain); }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_source_stop(uint32_t sid)
{
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    oal_src *s = &s_oal_srcs[sid];
    if (s->used) {
        s->state = OAL_STOPPED;
        s->pos = 0;
        s->q_proc = s->q_count;
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_source_pause(uint32_t sid)
{
    if (sid == 0 || sid >= OAL_MAX_SRCS) return;
    pthread_mutex_lock(&s_lock);
    if (s_oal_srcs[sid].used && s_oal_srcs[sid].state == OAL_PLAYING)
        s_oal_srcs[sid].state = OAL_PAUSED;
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_gen_sources(int32_t n, uint32_t *srcs)
{
    { static int c; if (c++ < 5) LOGI("oal_gen_src(n=%d)", (int)n); }
    int i, j;
    if (!srcs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < n; i++) {
        srcs[i] = 0;
        for (j = 1; j < OAL_MAX_SRCS; j++) {
            if (!s_oal_srcs[j].used) {
                memset(&s_oal_srcs[j], 0, sizeof(oal_src));
                s_oal_srcs[j].used = 1;
                s_oal_srcs[j].state = OAL_INITIAL;
                s_oal_srcs[j].gain = 1.0f;
                s_oal_srcs[j].pitch = 1.0f;
                srcs[i] = (uint32_t)j;
                break;
            }
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_del_sources(int32_t n, const uint32_t *srcs)
{
    int i;
    if (!srcs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < n; i++) {
        uint32_t id = srcs[i];
        if (id > 0 && id < OAL_MAX_SRCS)
            memset(&s_oal_srcs[id], 0, sizeof(oal_src));
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_gen_buffers(int32_t n, uint32_t *bufs)
{
    int i, j;
    if (!bufs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < n; i++) {
        bufs[i] = 0;
        for (j = 1; j < OAL_MAX_BUFS; j++) {
            if (!s_oal_bufs[j].used) {
                memset(&s_oal_bufs[j], 0, sizeof(oal_buf));
                s_oal_bufs[j].used = 1;
                bufs[i] = (uint32_t)j;
                break;
            }
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_del_buffers(int32_t n, const uint32_t *bufs)
{
    int i;
    if (!bufs || n <= 0) return;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < n; i++) {
        uint32_t id = bufs[i];
        if (id > 0 && id < OAL_MAX_BUFS) {
            free(s_oal_bufs[id].pcm);
            memset(&s_oal_bufs[id], 0, sizeof(oal_buf));
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static void SOFTFP oal_buffer_data(uint32_t bid, uint32_t fmt, const void *data, int32_t size, int32_t freq)
{
    uint32_t ch = 1, bits = 16, frames = 0, i;
    int16_t *pcm = NULL;
    if (bid == 0 || bid >= OAL_MAX_BUFS || !data || size <= 0 || freq <= 0) return;
    switch (fmt) {
    case OAL_FMT_MONO8:    ch = 1; bits = 8;  frames = (uint32_t)size; break;
    case OAL_FMT_MONO16:   ch = 1; bits = 16; frames = (uint32_t)size / 2; break;
    case OAL_FMT_STEREO8:  ch = 2; bits = 8;  frames = (uint32_t)size / 2; break;
    case OAL_FMT_STEREO16: ch = 2; bits = 16; frames = (uint32_t)size / 4; break;
    default: return;
    }
    if (frames == 0) return;
    { static int c; if (c++ < 8) LOGI("oal_buf(bid=%u, fmt=%#x, size=%d, freq=%d)", (unsigned)bid, (unsigned)fmt, (int)size, (int)freq); }
    pcm = (int16_t *)malloc((size_t)frames * ch * sizeof(int16_t));
    if (!pcm) return;
    if (bits == 16) {
        memcpy(pcm, data, (size_t)frames * ch * 2);
    } else {
        const uint8_t *src = (const uint8_t *)data;
        for (i = 0; i < frames * ch; i++)
            pcm[i] = (int16_t)(((int32_t)src[i] - 128) << 8);
    }
    pthread_mutex_lock(&s_lock);
    if (s_oal_bufs[bid].used) {
        free(s_oal_bufs[bid].pcm);
        s_oal_bufs[bid].channels = (uint8_t)ch;
        s_oal_bufs[bid].bits = 16;
        s_oal_bufs[bid].freq = (uint32_t)freq;
        s_oal_bufs[bid].frames = frames;
        s_oal_bufs[bid].pcm = pcm;
        pcm = NULL;
    }
    pthread_mutex_unlock(&s_lock);
    if (pcm) free(pcm);
}

static void SOFTFP oal_listenerf(uint32_t prop, float val)
{
    if (prop == OAL_GAIN) {
        pthread_mutex_lock(&s_lock);
        s_oal_lgain = val < 0.0f ? 0.0f : (val > 2.0f ? 2.0f : val);
        pthread_mutex_unlock(&s_lock);
    }
    { static int c; if (c++ < 5) LOGI("oal_listenerf(%#x, %.2f)", (unsigned)prop, val); }
}

static void *SOFTFP alc_open_device(const char *name) { (void)name; ensure_started(); return OAL_FAKE_DEV; }
static int SOFTFP alc_close_device(void *dev) { (void)dev; return 1; }
static void *SOFTFP alc_create_ctx(void *dev, const int *attr) { (void)dev; (void)attr; return OAL_FAKE_CTX; }
static int SOFTFP alc_make_ctx_cur(void *ctx) { (void)ctx; return 1; }
static void *SOFTFP alc_get_cur_ctx(void) { return OAL_FAKE_CTX; }
static void *SOFTFP alc_get_ctx_dev(void *ctx) { (void)ctx; return OAL_FAKE_DEV; }
static void SOFTFP alc_suspend(void) { s_oal_suspended = 1; }
static void SOFTFP alc_resume(void) { s_oal_suspended = 0; }

static void *const s_oal_table[32] = {
    [0]  = (void *)oal_get_error,         /* alGetError */
    [1]  = (void *)oal_src_queue,         /* alSourceQueueBuffers */
    [2]  = (void *)oal_src_unqueue,       /* alSourceUnqueueBuffers */
    [3]  = (void *)oal_get_sourcei,       /* alGetSourcei */
    [4]  = (void *)oal_get_sourcef,       /* alGetSourcef */
    [5]  = (void *)oal_sourcef,           /* alSourcef */
    [6]  = (void *)oal_sourcei,           /* alSourcei */
    [7]  = (void *)oal_noop,              /* alSource3f */
    [8]  = (void *)oal_source_play,       /* alSourcePlay */
    [9]  = (void *)oal_source_stop,       /* alSourceStop */
    [10] = (void *)oal_source_pause,      /* alSourcePause */
    [11] = (void *)oal_gen_sources,       /* alGenSources */
    [12] = (void *)oal_del_sources,       /* alDeleteSources */
    [13] = (void *)oal_gen_buffers,       /* alGenBuffers */
    [14] = (void *)oal_del_buffers,       /* alDeleteBuffers */
    [15] = (void *)oal_buffer_data,       /* alBufferData */
    [16] = (void *)oal_listenerf,         /* alListenerf */
    [17] = (void *)oal_noop,              /* alListener3f */
    [18] = (void *)oal_noop,              /* alListenerfv */
    [19] = (void *)oal_noop,              /* alDistanceModel */
    [20] = (void *)oal_noop,              /* 0x5ca4 */
    [21] = (void *)oal_noop,              /* 0x5ca8 */
    [22] = (void *)alc_resume,            /* alcResume */
    [23] = (void *)alc_suspend,           /* alcSuspend */
    [24] = (void *)alc_open_device,       /* alcOpenDevice */
    [25] = (void *)alc_close_device,      /* alcCloseDevice */
    [26] = (void *)alc_create_ctx,        /* alcCreateContext */
    [27] = (void *)alc_make_ctx_cur,      /* alcMakeContextCurrent */
    [28] = (void *)alc_get_ctx_dev,       /* alcGetContextsDevice */
    [29] = (void *)oal_noop,              /* 0x5cb4 */
    [30] = (void *)oal_noop,              /* alcDestroyContext */
    [31] = (void *)alc_get_cur_ctx,       /* alcGetCurrentContext */
};

void *const *sf_oal_get_table(void) { return s_oal_table; }
