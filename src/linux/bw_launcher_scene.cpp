// bw_launcher_scene.cpp - the launcher screen's sea (bw_launcher_scene.h).
#include "bw_launcher_scene.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

namespace {

constexpr bw_rgb hx(unsigned h) { return { ((h >> 16) & 255) / 255.f, ((h >> 8) & 255) / 255.f, (h & 255) / 255.f }; }

// The four times. Their UI colours were measured against their scene and
// the blends between them, headless, at 1280x720: text at least 4.5:1
// against what is behind it, the focus bar 3:1 against what is around it
// (the title is the exception: the waves run behind it).
// sea_mid as hx() needs a value: SAME_MID marks "on the straight line from
// far to near" (one plain gradient), filled in by looks().
constexpr bw_rgb SAME_MID = { -1, -1, -1 };
const bw_look k_looks_src[BW_TIMES] = {
    // night: deep blue, stars, a crescent moon high up
    { hx(0x03070f), hx(0x0f2740), hx(0x0e2a45), SAME_MID, hx(0x040912), hx(0x7cc4ff), hx(0xdcecff),
      0.50f, 22, 1, 1,
      hx(0x2f80c4), hx(0xf4f7fb), hx(0xbfe4ff), hx(0xc4d6e8),
      hx(0xc4d6e8), hx(0xf4f7fb), hx(0xff5a6e), hx(0x7cc4ff), hx(0xc4d4e4), hx(0x7cc4ff), hx(0x3d78a8),
      hx(0x040912) },
    // dawn: a mauve sky, a peach sun on the horizon
    { hx(0x0d1830), hx(0x6e4a66), hx(0x3a3352), SAME_MID, hx(0x08101e), hx(0xffb38a), hx(0xffd6a8),
      0.89f, 26, 0, 0,
      hx(0xffcfb0), hx(0x1c1428), hx(0xff7a5c), hx(0xe8d6dc),
      hx(0xe8d6dc), hx(0xfff4ec), hx(0xff6b7d), hx(0xffc2a0), hx(0xe0d0d8), hx(0xffcfb0), hx(0xff8a6a),
      hx(0x08101e) },
    // day: a bright sky, the sea light far off where it mirrors the sky and
    // deep blue near (the title and prompts sit there); the menu and the
    // settings on their dark panels
    { hx(0x4f9fd8), hx(0xcbe6f6), hx(0xb3d9f0), hx(0x3f7fb0), hx(0x021325), hx(0x8fc0e4), hx(0xfff6d8),
      0.32f, 26, 0, 0,
      hx(0xeaf3fb), hx(0x0a1a2c), hx(0xffc94a), hx(0xdce9f5),
      hx(0xdce9f5), hx(0xffffff), hx(0xff97a3), hx(0xcfe6ff), hx(0xdce9f5), hx(0xffc94a), hx(0xff9a3c),
      hx(0x04203c) },
    // dusk: a red sky, the sun half sunk, in Blood Wake's red
    { hx(0x090b17), hx(0x7a1e2c), hx(0x2c1424), SAME_MID, hx(0x06070e), hx(0xff6a5a), hx(0xff7a50),
      0.99f, 36, 0, 0,
      hx(0xff4a5f), hx(0xffffff), hx(0xffd0d6), hx(0xe6cfd4),
      hx(0xe6cfd4), hx(0xfff0f2), hx(0xff6b7d), hx(0xffa8b2), hx(0xe0ccd2), hx(0xff6b7d), hx(0xb3122e),
      hx(0x06070e) },
};

// When each time holds, by the local hour; between two, a blend.
struct Key { float hour; int time; };
const Key k_keys[] = {
    { 0.0f, BW_TIME_NIGHT }, { 5.0f, BW_TIME_NIGHT }, { 6.0f, BW_TIME_DAWN }, { 7.5f, BW_TIME_DAWN },
    { 9.0f, BW_TIME_DAY },   { 17.5f, BW_TIME_DAY },  { 19.0f, BW_TIME_DUSK }, { 20.5f, BW_TIME_DUSK },
    { 22.0f, BW_TIME_NIGHT }, { 24.0f, BW_TIME_NIGHT },
};

const float HORIZON = 0.42f;              // the horizon, as a part of the height
const float LIGHT_X = 0.69f;              // the light, as a part of the width

float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
float smooth(float a, float b, float x) { float t = clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t); }
float lerp(float a, float b, float t) { return a + (b - a) * t; }
bw_rgb mix(const bw_rgb &a, const bw_rgb &b, float t) { return { lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t) }; }
const bw_look *looks()
{
    static bw_look l[BW_TIMES];
    static bool done;
    if (!done) {
        for (int i = 0; i < BW_TIMES; i++) {
            l[i] = k_looks_src[i];
            if (l[i].sea_mid.r < 0)
                l[i].sea_mid = mix(l[i].sea_far, l[i].sea_near, BW_SEA_MID);
        }
        done = true;
    }
    return l;
}
float hash(float x, float y) { float h = sinf(x * 127.1f + y * 311.7f) * 43758.5453f; return h - floorf(h); }

// How much of the decoration shows at (x, y): 1 all, less in a quiet part.
float quiet_at(const bw_quiet *q, int n, float x, float y)
{
    float k = 1;
    const float soft = 40;
    for (int i = 0; i < n; i++) {
        float inx = smooth(q[i].x0 - soft, q[i].x0, x) * (1 - smooth(q[i].x1, q[i].x1 + soft, x));
        float iny = smooth(q[i].y0 - soft, q[i].y0, y) * (1 - smooth(q[i].y1, q[i].y1 + soft, y));
        k *= 1 - q[i].fade * inx * iny;
    }
    return k;
}

} // namespace

const bw_look &bw_scene_time(int time) { return looks()[time < 0 || time >= BW_TIMES ? 0 : time]; }

void bw_scene_look(double hour, bw_look *out)
{
    hour = fmod(fmod(hour, 24.0) + 24.0, 24.0);
    int i = 0;
    while (i + 2 < (int)(sizeof k_keys / sizeof k_keys[0]) && hour >= k_keys[i + 1].hour)
        i++;
    const Key &a = k_keys[i], &b = k_keys[i + 1];
    float t = smooth(0, 1, (float)((hour - a.hour) / (b.hour - a.hour)));
    const bw_look &A = looks()[a.time], &B = looks()[b.time];
    *out = t < 0.5f ? A : B;              // the UI: one time's
    out->sky_top = mix(A.sky_top, B.sky_top, t);
    out->sky_bot = mix(A.sky_bot, B.sky_bot, t);
    out->sea_far = mix(A.sea_far, B.sea_far, t);
    out->sea_mid = mix(A.sea_mid, B.sea_mid, t);
    out->sea_near = mix(A.sea_near, B.sea_near, t);
    out->line = mix(A.line, B.line, t);
    out->light = mix(A.light, B.light, t);
    out->light_y = lerp(A.light_y, B.light_y, t);
    out->light_r = lerp(A.light_r, B.light_r, t);
    out->moon = lerp(A.moon, B.moon, t);
    out->stars = lerp(A.stars, B.stars, t);
}

static const char *const k_names[BW_TIMES] = { "night", "dawn", "day", "dusk" };
static const float k_hours[BW_TIMES] = { 2.0f, 6.75f, 13.0f, 19.75f };

double bw_scene_time_hour(int time) { return k_hours[time < 0 || time >= BW_TIMES ? 0 : time]; }
const char *bw_scene_time_name(int time) { return k_names[time < 0 || time >= BW_TIMES ? 0 : time]; }

double bw_scene_hour(void)
{
    const char *v = getenv("BW_LAUNCHER_TIME");
    if (v && *v) {
        for (int i = 0; i < BW_TIMES; i++)
            if (!strcasecmp(v, k_names[i]))
                return k_hours[i];
        char *end;
        double h = strtod(v, &end);
        if (end != v && h >= 0 && h <= 24)
            return h;
    }
    time_t now = time(nullptr);
    struct tm tm;
    localtime_r(&now, &tm);
    return tm.tm_hour + tm.tm_min / 60.0 + tm.tm_sec / 3600.0;
}

void bw_scene_draw(ImDrawList *dl, float s, float w, float h, const bw_look &L, double t,
                   const bw_quiet *quiet, int nquiet)
{
    auto P = [s](float x, float y) { return ImVec2(x * s, y * s); };
    const float hy = h * HORIZON, lx = w * LIGHT_X, ly = hy * L.light_y, lr = L.light_r;
    const float ft = (float)fmod(t, 10000.0);

    // the sky, and the sea's own gradient
    dl->AddRectFilledMultiColor(P(0, 0), P(w, hy), bw_col(L.sky_top), bw_col(L.sky_top),
                                bw_col(L.sky_bot), bw_col(L.sky_bot));
    float my = hy + (h - hy) * BW_SEA_MID;
    dl->AddRectFilledMultiColor(P(0, hy), P(w, my), bw_col(L.sea_far), bw_col(L.sea_far),
                                bw_col(L.sea_mid), bw_col(L.sea_mid));
    dl->AddRectFilledMultiColor(P(0, my), P(w, h), bw_col(L.sea_mid), bw_col(L.sea_mid),
                                bw_col(L.sea_near), bw_col(L.sea_near));
    if (L.stars > 0.01f) {
        int n = (int)(90 * w / 1280);
        for (int i = 0; i < n; i++) {
            float x = hash(i, 1) * w, y = powf(hash(i, 2), 1.4f) * (hy - 40), r = 0.6f + hash(i, 3) * 0.9f;
            float tw = 0.75f + 0.25f * sinf(ft * (0.6f + hash(i, 5)) + i);
            float a = (0.25f + 0.5f * hash(i, 4) * (1 - y / hy)) * tw * L.stars * quiet_at(quiet, nquiet, x, y);
            dl->AddCircleFilled(P(x, y), r * s, bw_col(hx(0xdcecff), a), 8);
        }
    }
    // the light, cut off at the horizon so a low sun sinks into it; the
    // moon a crescent, cut by a disc of the sky
    // (faded too where the screen wants quiet: behind the settings panel)
    float lq = quiet_at(quiet, nquiet, lx, ly);
    lq *= lq;
    bw_rgb behind = mix(L.sky_top, L.sky_bot, L.light_y);   // the sky at its height
    dl->PushClipRect(P(0, 0), P(w, hy), true);
    dl->AddCircleFilled(P(lx, ly), lr * s, bw_col(mix(behind, L.light, lq)), 96);
    if (L.moon > 0.01f)
        dl->AddCircleFilled(P(lx + lr * 0.42f, ly - lr * 0.22f), lr * 0.86f * s,
                            bw_col(mix(L.sky_top, L.sky_bot, L.light_y), L.moon * lq), 96);
    dl->PopClipRect();

    // the horizon: a thin line, brightest in the middle
    {
        ImU32 a = bw_col(L.line, 0.55f), z = bw_col(L.line, 0);
        dl->AddRectFilledMultiColor(P(0, hy), P(w / 2, hy + 1), z, a, a, z);
        dl->AddRectFilledMultiColor(P(w / 2, hy), P(w, hy + 1), a, z, z, a);
    }

    // the swells: lines closer together towards the horizon, drifting
    // towards the viewer; each keeps its shape as it comes
    const int rows = 14, seg = 80;
    float drift = ft * 0.035f, cyc = floorf(drift), fr = drift - cyc;
    for (int i = 0; i < rows; i++) {
        float f = (i + fr) / rows, y = hy + (h - hy) * f * f;
        float id = i - cyc, amp = 0.8f + 4 * f, a0 = (0.08f + 0.22f * f) * smooth(0, 0.08f, f);
        float k1 = 0.010f / (0.25f + f), k2 = 0.023f / (0.25f + f);
        auto wave = [&](float x) {
            return y + (sinf(x * k1 + id * 1.3f + ft * 0.30f) + 0.45f * sinf(x * k2 + id * 2.1f - ft * 0.22f)) * amp;
        };
        float x0 = 0, y0 = wave(0);
        for (int k = 1; k <= seg; k++) {
            float x1 = w * k / seg, y1 = wave(x1);
            float a = a0 * quiet_at(quiet, nquiet, (x0 + x1) / 2, y0);
            if (a > 0.004f)
                dl->AddLine(P(x0, y0), P(x1, y1), bw_col(L.line, a), (0.6f + 0.8f * f) * s);
            x0 = x1;
            y0 = y1;
        }
    }

    // the reflection: dashes under the light, wider and more broken further
    // down; a low sun's is wider. They shimmer.
    {
        float w0 = lr * (L.light_y > 0.85f ? 1.6f : 0.9f);
        for (int i = 0; i < 26; i++) {
            float f = (i + 0.5f) / 26, y = hy + 3 + (h - hy) * f * f;
            float half = w0 * (0.5f + 2.4f * f) * (0.55f + 0.45f * (0.5f + 0.5f * sinf(ft * 1.1f + i * 2.7f)));
            float off = sinf(ft * 0.5f + i * 1.9f) * 0.5f * w0 * 1.3f * f;
            float a = 0.85f * (1 - f * 0.65f) * quiet_at(quiet, nquiet, lx + off, y);
            dl->AddRectFilled(P(lx + off - half, y), P(lx + off + half, y + 1.2f + 2.4f * f),
                              bw_col(L.light, a), 1 * s);
        }
    }
}
