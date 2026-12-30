/* bw_launcher_sound.c - the launcher screen's music and UI sounds
 * (bw_launcher_sound.h). Experimental. */
#include "bw_launcher_sound.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MUSIC_GAIN   0.45f
#define SFX_GAIN     0.70f
#define FADE_IN_S    1.5f
#define FADE_OUT_S   0.4f
#define VOICES       4

struct snd {
    int16_t *pcm;               /* stereo, at the output rate */
    uint32_t frames;
};

/* Written by the loader before s_ready is set, then only read. */
static struct snd s_music, s_sfx[BW_LSND_COUNT];
static int s_ready;             /* atomic: the sounds are loaded */
static int s_loading;           /* the loader has been started */
static int s_rate;

/* From the launcher's thread to the sound thread. */
static int s_music_on;          /* atomic: fade in (1) or out (0) */
static int s_music_muted;       /* atomic: [launcher] music = off */
static int s_sfx_muted;         /* atomic: [launcher] sounds = off */
static unsigned s_pending;      /* atomic: BW_LSND_* bits to start */

/* The sound thread's own. */
static uint32_t s_music_pos;
static float s_music_gain;
static struct { int id; uint32_t pos; } s_voice[VOICES];

static const char *const k_names[BW_LSND_COUNT] = {
    "Up", "Down", "Select", "Back", "SelectInvalid", "SliderBead", "GoToGame",
};

static int enabled(void)
{
    const char *e = getenv("BW_LAUNCHER_SOUND");
    return !(e && *e == '0');
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* A RIFF WAVE in memory (16-bit PCM, mono or stereo, any rate) as stereo at
 * the output rate, resampled linearly. */
static int wav_decode(const uint8_t *d, size_t n, struct snd *out)
{
    size_t at = 12;
    const uint8_t *data = NULL;
    uint32_t dlen = 0, rate = 0;
    unsigned ch = 0, bits = 0, fmt = 0;
    if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4))
        return 0;
    while (at + 8 <= n) {
        uint32_t len = rd32(d + at + 4);
        const uint8_t *body = d + at + 8;
        size_t room = n - at - 8;
        if (!memcmp(d + at, "fmt ", 4) && len >= 16 && room >= 16) {
            fmt = rd16(body);
            ch = rd16(body + 2);
            rate = rd32(body + 4);
            bits = rd16(body + 14);
        } else if (!memcmp(d + at, "data", 4)) {
            data = body;
            dlen = len > room ? (uint32_t)room : len;
            break;
        }
        at += 8 + (size_t)len + (len & 1);
    }
    if (!data || fmt != 1 || bits != 16 || (ch != 1 && ch != 2) || !rate)
        return 0;
    uint32_t in_frames = dlen / (2 * ch);
    if (!in_frames)
        return 0;
    uint64_t out_frames = (uint64_t)in_frames * (uint64_t)s_rate / rate;
    int16_t *pcm = malloc((size_t)out_frames * 4);
    if (!pcm)
        return 0;
    for (uint64_t i = 0; i < out_frames; i++) {
        double src = (double)i * rate / s_rate;
        uint32_t a = (uint32_t)src, b = a + 1 < in_frames ? a + 1 : a;
        float t = (float)(src - a);
        for (unsigned c = 0; c < 2; c++) {
            unsigned k = ch == 2 ? c : 0;
            float sa = (int16_t)rd16(data + 2 * ((size_t)a * ch + k));
            float sb = (int16_t)rd16(data + 2 * ((size_t)b * ch + k));
            pcm[2 * i + c] = (int16_t)(sa + (sb - sa) * t);
        }
    }
    out->pcm = pcm;
    out->frames = (uint32_t)out_frames;
    return 1;
}

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *d = NULL;
    long len;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0
        && (d = malloc((size_t)len)) != NULL) {
        if (fread(d, 1, (size_t)len, f) != (size_t)len) {
            free(d);
            d = NULL;
        } else
            *n = (size_t)len;
    }
    fclose(f);
    return d;
}

/* The pak: "spak", a "CHNK" at 0x80 whose count is at 0x8c, then that many
 * 44-byte entries (name[32], offset, size, type) from 0x90; the offsets
 * count from the end of the entries. */
static int pak_load(const char *path)
{
    size_t n = 0, got = 0;
    uint8_t *d = slurp(path, &n);
    if (!d)
        return 0;
    if (n >= 0x90 && !memcmp(d, "spak", 4) && !memcmp(d + 0x80, "CHNK", 4)) {
        uint32_t count = rd32(d + 0x8c);
        size_t base = 0x90 + (size_t)count * 44;
        for (uint32_t i = 0; i < count && base <= n; i++) {
            const uint8_t *e = d + 0x90 + (size_t)i * 44;
            char name[33];
            memcpy(name, e, 32);
            name[32] = 0;
            uint32_t off = rd32(e + 32), len = rd32(e + 36);
            if (base + off > n || len > n - base - off)
                continue;
            for (int s = 0; s < BW_LSND_COUNT; s++)
                if (!s_sfx[s].pcm && !strcmp(name, k_names[s]))
                    got += (size_t)wav_decode(d + base + off, len, &s_sfx[s]);
        }
    }
    free(d);
    return (int)got;
}

static int SDLCALL loader(void *ud)
{
    char path[4096];
    const char *disc = getenv("BW_GAME_DIR");
    size_t n = 0;
    uint8_t *d;
    int sfx;
    (void)ud;
    if (!disc || !*disc)
        disc = "game/disc";
    snprintf(path, sizeof path, "%s/audio/screensounds_english.pak", disc);
    sfx = pak_load(path);
    snprintf(path, sizeof path, "%s/music/Screens.wav", disc);
    if ((d = slurp(path, &n)) != NULL) {
        wav_decode(d, n, &s_music);
        free(d);
    }
    fprintf(stderr, "[LAUNCHER] sound: %d of %d UI sounds, music %s (%s)\n", sfx, BW_LSND_COUNT,
            s_music.pcm ? "loaded" : "not found", disc);
    __atomic_store_n(&s_ready, 1, __ATOMIC_RELEASE);
    return 0;
}

void bw_lsound_start(int rate)
{
    if (!enabled())
        return;
    if (!s_loading) {
        SDL_Thread *t;
        s_loading = 1;
        s_rate = rate > 0 ? rate : 48000;
        t = SDL_CreateThread(loader, "bw_lsound", NULL);
        if (t)
            SDL_DetachThread(t);
    }
    __atomic_store_n(&s_music_on, 1, __ATOMIC_RELEASE);
}

void bw_lsound_stop(void)
{
    __atomic_store_n(&s_music_on, 0, __ATOMIC_RELEASE);
}

void bw_lsound_set(int music, int sounds)
{
    __atomic_store_n(&s_music_muted, !music, __ATOMIC_RELEASE);
    __atomic_store_n(&s_sfx_muted, !sounds, __ATOMIC_RELEASE);
}

void bw_lsound_play(int id)
{
    if (id >= 0 && id < BW_LSND_COUNT && s_loading && !__atomic_load_n(&s_sfx_muted, __ATOMIC_ACQUIRE))
        __atomic_or_fetch(&s_pending, 1u << id, __ATOMIC_ACQ_REL);
}

static int16_t clip(float v)
{
    return (int16_t)(v > 32767.f ? 32767.f : v < -32768.f ? -32768.f : v);
}

void bw_lsound_mix(int16_t *out, int n)
{
    unsigned pend;
    int on;
    if (!__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE))
        return;
    on = __atomic_load_n(&s_music_on, __ATOMIC_ACQUIRE)
         && !__atomic_load_n(&s_music_muted, __ATOMIC_ACQUIRE);
    pend = __atomic_exchange_n(&s_pending, 0u, __ATOMIC_ACQ_REL);
    for (int id = 0; pend && id < BW_LSND_COUNT; id++) {
        if (!(pend & (1u << id)) || !s_sfx[id].pcm)
            continue;
        int v, free_v = -1, oldest = 0;
        for (v = 0; v < VOICES; v++) {
            if (s_voice[v].id == id + 1)
                break;                              /* playing: from its start again */
            if (!s_voice[v].id && free_v < 0)
                free_v = v;
            if (s_voice[v].pos > s_voice[oldest].pos)
                oldest = v;
        }
        if (v == VOICES)
            v = free_v >= 0 ? free_v : oldest;
        s_voice[v].id = id + 1;
        s_voice[v].pos = 0;
    }
    float in_step = 1.0f / (FADE_IN_S * (float)s_rate), out_step = 1.0f / (FADE_OUT_S * (float)s_rate);
    for (int i = 0; i < n; i++) {
        float l = out[2 * i], r = out[2 * i + 1];
        if (on && s_music_gain < 1)
            s_music_gain = s_music_gain + in_step > 1 ? 1 : s_music_gain + in_step;
        else if (!on && s_music_gain > 0) {
            s_music_gain -= out_step;
            if (s_music_gain <= 0) {
                s_music_gain = 0;
                if (!__atomic_load_n(&s_music_on, __ATOMIC_ACQUIRE))
                    s_music_pos = 0;                /* closed: next time from the top */
            }
        }
        if (s_music.pcm && s_music_gain > 0) {
            float gn = MUSIC_GAIN * s_music_gain * s_music_gain;
            l += s_music.pcm[2 * s_music_pos] * gn;
            r += s_music.pcm[2 * s_music_pos + 1] * gn;
            if (++s_music_pos >= s_music.frames)
                s_music_pos = 0;
        }
        for (int v = 0; v < VOICES; v++) {
            if (!s_voice[v].id)
                continue;
            const struct snd *s = &s_sfx[s_voice[v].id - 1];
            l += s->pcm[2 * s_voice[v].pos] * SFX_GAIN;
            r += s->pcm[2 * s_voice[v].pos + 1] * SFX_GAIN;
            if (++s_voice[v].pos >= s->frames)
                s_voice[v].id = 0;
        }
        out[2 * i] = clip(l);
        out[2 * i + 1] = clip(r);
    }
}
