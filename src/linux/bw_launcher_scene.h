// bw_launcher_scene.h - the launcher screen's background and colours.
//
// A sea drawn in lines (a horizon, perspective swells, the light's reflection
// in dashes) that follows the time of day: night, dawn, day and dusk, blended
// in between. Each time has its own UI colours, chosen for contrast against
// its sea (WCAG: text 4.5:1, the focus bar 3:1; the title aside). Only ImGui draw-list calls,
// so the swells can drift every frame for next to nothing.
#pragma once
#include "imgui.h"

struct bw_rgb { float r, g, b; };

struct bw_look {
    // the scene
    bw_rgb sky_top, sky_bot, sea_far, sea_mid, sea_near, line, light;   // sea_mid: at SEA_MID
    float light_y;                        // the light's height: 0 the top, 1 the horizon
    float light_r;                        // its radius, canvas units
    float moon, stars;                    // 0..1: a crescent, the stars
    // the UI over it
    bw_rgb bar, bar_text, stripe;         // the focus bar, its text, its left edge
    bw_rgb menu_text;                     // the menu's other items (on its panel)
    bw_rgb text, title, wake, accent;     // text (on the panel; the help), BLOOD, WAKE, headers
    bw_rgb prompt, fill_a, fill_b;        // prompt labels, the countdown's gradient
    bw_rgb panel;                         // behind the menu, the settings list, a note
};

// A part of the screen the scene keeps quiet behind (text): its lines fade
// by `fade` there, with soft edges. Canvas units.
struct bw_quiet { float x0, y0, x1, y1, fade; };

// The sea's gradient has two stages: far to mid, then mid to near; SEA_MID is
// where mid is, as a part of the sea's height.
#define BW_SEA_MID 0.45f

enum { BW_TIME_NIGHT, BW_TIME_DAWN, BW_TIME_DAY, BW_TIME_DUSK, BW_TIMES };

// The look at a local hour (0..24, fractional). The scene's colours blend
// between the times; the UI's switch half way, so they are always one
// time's (the tested ones).
void bw_scene_look(double hour, bw_look *out);
// A time's own look.
const bw_look &bw_scene_time(int time);
// The hour BW_LAUNCHER_TIME asks for (night, dawn, day, dusk or an hour,
// 0-24), or the local time's.
double bw_scene_hour(void);
// A time's hour (where it shows unblended) and its name ("night", ...).
double bw_scene_time_hour(int time);
const char *bw_scene_time_name(int time);

// Draws the scene over a canvas of w x h units at scale s (pixels per unit);
// t is the time in seconds, for the swells' drift.
void bw_scene_draw(ImDrawList *dl, float s, float w, float h, const bw_look &look, double t,
                   const bw_quiet *quiet, int nquiet);

inline ImU32 bw_col(const bw_rgb &c, float a = 1)
{
    auto u = [](float v) { return (int)((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + 0.5f); };
    return IM_COL32(u(c.r), u(c.g), u(c.b), u(a));
}
