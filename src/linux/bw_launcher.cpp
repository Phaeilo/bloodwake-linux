// bw_launcher.cpp - the launcher screen in the play host (bw_launcher.h).
//
// The layout is the "5-final" prototype: the title and the edition bottom
// left, a centred menu, a settings list (the common settings, then one
// sub-list per tab) with a help line, button prompts bottom right. Behind it
// a sea in lines that follows the time of day, with colours to match
// (bw_launcher_scene.h). Everything is laid out on a 1280x720 canvas scaled
// to the window (S), anchored to the window's edges, so a wide or tall window
// only gets more room.
#define IMGUI_DEFINE_MATH_OPERATORS
#include "bw_build_info.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#include <algorithm>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <string>
#include <vector>

extern "C" {
#include "../bw_settings.h"
#include "bw_launcher.h"
#include "bw_settings_file.h"
#include "bw_settings_table.h"
#include "bw_keys_table.h"
}
#include "bw_launcher_scene.h"
#include "bw_launcher_sound.h"
extern "C" {
extern int xbox_InputSdlKeyToVk(int sdl_keycode);     // the input layer's key codes
extern int xbox_InputSdlButtonToVk(int sdl_button);
extern const unsigned char bw_font_franklin_500[], bw_font_franklin_700[], bw_font_franklin_900[];
extern const unsigned int bw_font_franklin_500_len, bw_font_franklin_700_len,
    bw_font_franklin_900_len;
}

namespace {

// The button prompts' rings: a controller's colours.
const ImU32 RING_A = IM_COL32(63, 207, 142, 255), RING_B = IM_COL32(255, 74, 95, 255);
const ImU32 RING_X = IM_COL32(74, 163, 255, 255), RING_Y = IM_COL32(245, 176, 65, 255);
const ImU32 TRACK = IM_COL32(255, 255, 255, 40);   // the countdown's and the scrollbar's tracks
const float HALO_R = 1.0f, HALO_A = 0.15f;         // the title's faint dark edge
const float PANEL_A = 0.82f;                       // the panels' opacity over the sea

const double COUNTDOWN_S = 5.0;

// Rows that do nothing on Linux: HDR output, High Priority Mode (Windows'
// power throttling and audio thread priority; their calls are stand-ins here),
// and Vertical sync (the host's window always syncs; the game's own interval
// is ignored, bw_remote_swap.c).
const char *const k_windows_only[] = { "graphics.hdr", "graphics.gamut", "display.high_priority",
                                       "display.vsync" };
// The first section, "Common": these, then At launch.
const char *const k_common[] = { "edition.edition", "edition.preset", "display.mode",
                                 "display.framerate" };
const char *const k_at_launch[] = { "menu", "countdown", "start" };
const char *const k_at_launch_label[] = { "Show this screen", "Count down 5 seconds",
                                          "Start right away" };
const char *const k_at_launch_tip[] = {
    "Waits here until you choose Play.",
    "Starts the game by itself after 5 seconds. A or Enter starts it at once, B or Esc opens the menu.",
    "Skips this screen and starts the game. bloodwake --menu shows it again.",
};

// The game's own cheats ([cheats] bits; tools/launcher.pyw's list, the bits
// as the game reads them). remastered: not in Original.
struct Cheat {
    unsigned bits;
    const char *name, *tip;
    bool remastered;
};
const Cheat k_cheats[] = {
    { 0x001, "Unlimited ammo", "Weapons never run out.", false },
    { 0x002, "Unlimited turbo", "Turbo never runs out.", false },
    { 0x004, "Invincibility", "Your boat takes no damage.", false },
    { 0x010, "All boats", "Every boat to choose from, without unlocking them.", false },
    { 0x020, "All battle modes", "Every Battle Mode game.", false },
    { 0x040, "All arenas", "Every Battle Mode arena.", false },
    { 0x080 | 0x400, "Rubber duck",
      "Rubber-duck boats in multiplayer battles, and a hidden game against them.", false },
    { 0x100, "Import boat", "Adds a tuner-style speedboat to the boats.", false },
    { 0x200, "Blood Ball", "A ball game for multiplayer battles.", false },
    { 0x800, "Puffer Fish", "Adds an explosive sampan for multiplayer battles.", false },
    { 0x008, "All missions",
      "Every Story Mode mission and act to choose from. Saving is off while this is on.", true },
};
const char *const CHEATS = "Cheats";

// [keys]' four numbers (bw_keys.c's ranges; tools/launcher.pyw's words).
struct Sens {
    const char *key, *label, *unit, *tip;
    int dflt, lo, hi, step;
};
const Sens k_sens[4] = {
    { "ramp_ms", "Steering ramp", "ms",
      "How long a held steering key takes to reach a full turn; 0 is instant.", 0, 0, 2000, 50 },
    { "strength_pct", "Key strength", "%", "How far a key moves the stick; 100% is all the way.",
      100, 10, 100, 5 },
    { "deadzone_left", "Left stick deadzone", "%",
      "How far a controller's left stick can move before the game notices; 0% leaves it to "
      "the game.", 0, 0, 95, 1 },
    { "deadzone_right", "Right stick deadzone", "%", "The same for the right stick.", 0, 0, 95, 1 },
};      // its sub-list's name (no tab of the table)

struct Row {
    bw_set_row r;
    int val = 0;
    bool windows_only = false, common = false;
    std::string id;                       // "section.key"
};

enum Screen { SCR_MENU, SCR_SETTINGS, SCR_GROUP, SCR_WARMUP, SCR_SAFE };

struct State {
    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    ImGuiContext *ctx = nullptr;
    ImFont *body = nullptr, *bold = nullptr, *black = nullptr;

    std::vector<Row> rows;
    int at_launch = BW_AT_LAUNCH_COUNTDOWN;
    bw_ini *ini = nullptr;
    std::string path;                     // the settings file; empty: none (--no-settings)
    bool dirty = false;
    std::vector<std::vector<int>> keys, keys_def;   // [keys]: each control's keys, and the shipped
    int sens[4] = { 0, 100, 0, 0 };       // ramp_ms, strength_pct, deadzone_left, deadzone_right
    int cap = -1;                         // the control waiting for its next key; -1 none
    bool cap_add = false;                 // ... added to its keys, not replacing them
    bool cap_pads_off = false;            // ImGui doesn't read the controllers while capturing
    SDL_Keycode eat = 0;                  // the key that ended a capture: its repeats go nowhere
    std::string moved;                    // "Z moved from A": a key taken off another control
    double moved_t = -10;                 // ... and when (it shows a while)
    int moved_c = -1;                     // ... to which control
    bool on_key_row = false;              // the focus is on a key row (its prompts)
    std::vector<int> custom_vals;         // the Custom choices a preset replaced (restored by Custom)
    float header_y = -1;                  // the last header's top (list content units); -1 none
    bool after_header = false;            // the next row is the first under a header
    bool safe_offer = false;              // Play asks about safe mode first (bw_launcher_safe_offer)
    bool cheats_on = false;               // [cheats] enabled
    unsigned cheat_bits = 0;              // [cheats] bits (kept while off; unknown ones too)

    Screen screen = SCR_MENU;
    std::string group;                    // SCR_GROUP: the tab shown
    int group_entry = 0;                  // its entry's row in the settings list
    bw_look look;                         // this frame's colours (bw_scene_look)
    int time_mode = -1;                   // [launcher] background: -1 the clock, else a BW_TIME_*
    double time_note_t = -10;             // when F2 was last pressed (its label shows a while)
    bool music_note = false;              // the label is F3's (the music), not F2's
    Screen snd_screen = SCR_MENU;         // the UI sounds: the screen and focused row last frame
    int snd_focus = 0;
    int snd_quiet = 2;                    // frames to settle (a new screen's focus) before sounds
    float stick_y = 0;                    // the left stick, -1 up .. 1 down (events)
    int stick_dir = 0;                    // its direction held, and when it next repeats
    double stick_next = 0;
    double hour = 0, hour_t = -1;         // the hour, and when it was last read
    int want_focus = 0;                   // the row to focus on arrival; -1 none
    bool switched = false;                // the screen changed this frame (go())
    bool hold = false;                    // ignore activations until the keys that changed
                                          // the screen are let go (go())
    bool scroll_top = false;              // the next list starts at its top
    int row_n = 0;                        // rows drawn so far this frame
    int last_focus = 0;                   // the row last focused (to give the focus back)
    float tip_h = 0;                      // the help text's height last frame (the panel fits it)
    bool countdown = false;
    double count_t0 = 0;
    bool pad_input = false;               // the last input was a controller's
    bool stop_count = false;              // an input that stops the countdown arrived
    std::string note, tip;
    float warm_frac = 0;                  // SCR_WARMUP: how far
    int warm_scene = 0, warm_scenes = 0;  // ... and which scene of how many
    int action = BW_LAUNCH_NONE;

    float S = 1, W = 1280, H = 720;       // scale, and the window in canvas units
    ImDrawList *dl = nullptr;
};
State *g;

// ---- the settings ----------------------------------------------------------

int find_row(const char *id)
{
    for (size_t i = 0; i < g->rows.size(); i++)
        if (g->rows[i].id == id)
            return (int)i;
    return -1;
}

int opt_index(const bw_set_row &r, const char *v)
{
    for (int k = 0; v && k < r.nopt; k++)
        if (!strcasecmp(r.opt[k].value, v))
            return k;
    return -1;
}

bool remastered()
{
    int e = find_row("edition.edition");
    return e >= 0 && !strcmp(g->rows[e].r.opt[g->rows[e].val].value, "remastered");
}

bool visible(const Row &w)
{
    return !w.windows_only && (!w.r.remastered || remastered());
}

void set_value(const char *id, const char *v)
{
    int i = find_row(id), k;
    if (i >= 0 && (k = opt_index(g->rows[i].r, v)) >= 0)
        g->rows[i].val = k;
}

// Every setting a preset sets, to its choice or the setting's default.
void apply_preset(const char *preset)
{
    const char *value, *text, *choices;
    for (int p = 0; p < bw_settings_presets(); p++) {
        if (bw_settings_preset(p, &value, &text, &choices) || strcmp(value, preset))
            continue;
        std::string sets = bw_settings_preset_sets();
        size_t a = 0;
        while (a < sets.size()) {
            size_t b = sets.find(' ', a);
            std::string id = sets.substr(a, b == std::string::npos ? std::string::npos : b - a);
            a = b == std::string::npos ? sets.size() : b + 1;
            int i = find_row(id.c_str());
            if (i < 0)
                continue;
            std::string want = g->rows[i].r.dflt, key = id + "=";
            std::string ch = std::string(" ") + choices + " ";
            size_t at = ch.find(" " + key);
            if (at != std::string::npos) {
                size_t s = at + 1 + key.size(), e = ch.find(' ', s);
                want = ch.substr(s, e - s);
            }
            set_value(id.c_str(), want.c_str());
        }
    }
}

// The preset whose choices the settings now match, else Custom.
void match_preset()
{
    int pr = find_row("edition.preset");
    if (pr < 0)
        return;
    std::vector<int> saved;
    for (auto &w : g->rows)
        saved.push_back(w.val);
    const char *found = "custom", *value, *text, *choices;
    for (int p = 0; p < bw_settings_presets() && !strcmp(found, "custom"); p++) {
        if (bw_settings_preset(p, &value, &text, &choices))
            continue;
        apply_preset(value);
        bool same = true;
        for (size_t i = 0; i < g->rows.size(); i++)
            same = same && g->rows[i].val == saved[i];
        if (same)
            found = value;
        for (size_t i = 0; i < g->rows.size(); i++)
            g->rows[i].val = saved[i];
    }
    set_value("edition.preset", found);
}

void load_keys()
{
    int n = bw_keys_controls();
    g->keys.assign(n, {});
    g->keys_def.assign(n, {});
    for (int c = 0; c < n; c++) {
        int vk[BW_KEYS_PER_CONTROL];
        int k = bw_keys_default(c, vk);
        g->keys_def[c].assign(vk, vk + k);
        g->keys[c] = g->keys_def[c];
        const char *v = g->ini ? bw_ini_get(g->ini, "keys", bw_keys_control_name(c)) : nullptr;
        if (!v)
            continue;
        // As the game reads it: "none" is no key; names it doesn't know are
        // skipped, and a line with none it knows keeps the shipped keys.
        std::vector<int> got;
        bool named = false;
        std::string s = v;
        for (size_t p = 0; p <= s.size();) {
            size_t e = s.find(',', p);
            std::string t = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
            t.erase(0, t.find_first_not_of(" \t"));
            t.erase(t.find_last_not_of(" \t") + 1);
            if (!t.empty() && strcasecmp(t.c_str(), "none")) {
                named = true;
                int code = bw_keys_code(t.c_str());
                if (code > 0 && code < 256 && std::find(got.begin(), got.end(), code) == got.end()
                    && got.size() < BW_KEYS_PER_CONTROL)
                    got.push_back(code);
            }
            if (e == std::string::npos)
                break;
            p = e + 1;
        }
        if (!named || !got.empty())
            g->keys[c] = got;
    }
    for (int i = 0; i < 4; i++) {
        const Sens &d = k_sens[i];
        const char *v = g->ini ? bw_ini_get(g->ini, "keys", d.key) : nullptr;
        int x = v ? atoi(v) : d.dflt;
        g->sens[i] = x < d.lo ? d.lo : x > d.hi ? d.hi : x;
    }
}

std::string keys_text(const std::vector<int> &k);
bool same_keys(std::vector<int> a, std::vector<int> b);

bool save_keys()
{
    bool ok = true;
    for (int c = 0; c < bw_keys_controls(); c++) {
        const char *name = bw_keys_control_name(c);
        // Only what differs; a line already there is set back to the default.
        if (!same_keys(g->keys[c], g->keys_def[c]) || bw_ini_get(g->ini, "keys", name))
            ok = bw_ini_set(g->ini, "keys", name, keys_text(g->keys[c]).c_str()) == 0 && ok;
    }
    for (int i = 0; i < 4; i++) {
        char v[16];
        snprintf(v, sizeof v, "%d", g->sens[i]);
        if (g->sens[i] != k_sens[i].dflt || bw_ini_get(g->ini, "keys", k_sens[i].key))
            ok = bw_ini_set(g->ini, "keys", k_sens[i].key, v) == 0 && ok;
    }
    return ok;
}

void load_settings()
{
    const char *p = bw_settings_path();
    g->path = p ? p : "";
    g->ini = bw_ini_load(p);
    g->rows.clear();
    for (int i = 0; i < bw_settings_rows(); i++) {
        Row w;
        if (bw_settings_row(i, &w.r) || w.r.nopt <= 0)
            continue;
        w.id = std::string(w.r.section) + "." + w.r.key;
        for (auto id : k_windows_only)
            w.windows_only = w.windows_only || w.id == id;
        for (auto id : k_common)
            w.common = w.common || w.id == id;
        w.val = opt_index(w.r, w.r.dflt);
        if (w.val < 0)
            w.val = 0;
        g->rows.push_back(w);
    }
    load_keys();
    if (!g->ini || !bw_ini_existed(g->ini)) {
        // A fresh start shows the default preset's choices, as the
        // Python launcher did.
        int pr = find_row("edition.preset");
        if (pr >= 0)
            apply_preset(g->rows[pr].r.dflt);
        return;
    }
    const char *ce = bw_ini_get(g->ini, "cheats", "enabled"), *cb = bw_ini_get(g->ini, "cheats", "bits");
    g->cheats_on = ce && atoi(ce) == 1;
    g->cheat_bits = cb ? (unsigned)strtoul(cb, nullptr, 0) & 0xFFFFFFFFu : 0;
    const char *f = bw_ini_get(g->ini, "launcher", "format");
    int format = f && atoi(f) > 0 ? atoi(f) : 1;
    for (auto &w : g->rows) {
        const char *v = bw_settings_read_as(w.r.section, w.r.key,
                                            bw_ini_get(g->ini, w.r.section, w.r.key), format);
        int k = opt_index(w.r, v);
        if (k >= 0)
            w.val = k;
    }
    match_preset();
}

int read_at_launch(const bw_ini *ini)
{
    const char *v = ini && bw_ini_existed(ini) ? bw_ini_get(ini, "launcher", "at_launch") : NULL;
    if (!ini || !bw_ini_existed(ini))
        return BW_AT_LAUNCH_MENU;           // the first run
    for (int k = 0; v && k < 3; k++)
        if (!strcasecmp(v, k_at_launch[k]))
            return k;
    return BW_AT_LAUNCH_COUNTDOWN;
}

bool save_settings()
{
    if (g->path.empty() || !g->ini)
        return false;
    bool ok = true;
    char fmt[16];
    for (auto &w : g->rows)
        ok = bw_ini_set(g->ini, w.r.section, w.r.key, w.r.opt[w.val].value) == 0 && ok;
    snprintf(fmt, sizeof fmt, "%d", bw_settings_format());
    ok = bw_ini_set(g->ini, "launcher", "format", fmt) == 0 && ok;
    ok = bw_ini_set(g->ini, "launcher", "at_launch", k_at_launch[g->at_launch]) == 0 && ok;
    ok = save_keys() && ok;
    // Off with nothing chosen writes nothing (no section means off), unless
    // the file already has the section.
    if (g->cheats_on || g->cheat_bits || bw_ini_get(g->ini, "cheats", "enabled")
        || bw_ini_get(g->ini, "cheats", "bits")) {
        char bits[16];
        snprintf(bits, sizeof bits, "0x%03x", g->cheat_bits);
        ok = bw_ini_set(g->ini, "cheats", "enabled", g->cheats_on ? "1" : "0") == 0 && ok;
        ok = bw_ini_set(g->ini, "cheats", "bits", bits) == 0 && ok;
    }
    if (ok && bw_ini_save(g->ini, g->path.c_str()) != 0) {
        fprintf(stderr, "[LAUNCHER] cannot write %s: %s\n", g->path.c_str(), strerror(errno));
        ok = false;
    }
    if (ok)
        g->dirty = false;
    return ok;
}

std::string subtitle()
{
    if (!remastered())
        return "Original";
    int pr = find_row("edition.preset");
    std::string s = "Remastered";
    if (pr >= 0)
        s += std::string(", ") + g->rows[pr].r.opt[g->rows[pr].val].label;
    return s;
}

// The settings the pixel shaders depend on, as tools/bw_warmup.py writes
// them: "id=class ..." by id, a choice's class from the table's "value=class"
// list, else the choice itself.
std::string shader_signature()
{
    std::vector<std::string> parts;
    const char *id, *classes;
    for (int i = 0; bw_settings_shader_set(i, &id, &classes) == 0; i++) {
        int r = find_row(id);
        std::string v = r >= 0 ? g->rows[r].r.opt[g->rows[r].val].value : "", c = v;
        std::string cl = classes ? classes : "";
        for (size_t p = 0; p < cl.size();) {
            size_t sp = cl.find(' ', p);
            std::string tok = cl.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
            size_t eq = tok.find('=');
            if (eq != std::string::npos && tok.substr(0, eq) == v)
                c = tok.substr(eq + 1);
            if (sp == std::string::npos)
                break;
            p = sp + 1;
        }
        parts.push_back(std::string(id) + "=" + c);
    }
    std::sort(parts.begin(), parts.end());
    std::string s;
    for (auto &p : parts)
        s += (s.empty() ? "" : " ") + p;
    return s;
}

// ---- drawing ----------------------------------------------------------------

ImVec2 P(float x, float y) { return ImVec2(x * g->S, y * g->S); }

ImVec2 measure(ImFont *f, float size, const char *s, float wrap = 0)
{
    return f->CalcTextSizeA(size * g->S, FLT_MAX, wrap * g->S, s) / g->S;
}

// Text with its vertical centre at cy; align 0 left, 1 centre, 2 right.
void text(ImFont *f, float size, float x, float cy, ImU32 c, const char *s, int align = 0,
          float wrap = 0)
{
    ImVec2 m = measure(f, size, s, wrap);
    x -= align == 1 ? m.x / 2 : align == 2 ? m.x : 0;
    float y = wrap > 0 ? cy : cy - size * 0.49f;
    g->dl->AddText(f, size * g->S, ImVec2(floorf(x * g->S), floorf(y * g->S)), c, s, nullptr,
                   wrap * g->S);
}

void rect(float x, float y, float w, float h, ImU32 c, float r = 0)
{
    g->dl->AddRectFilled(P(x, y), P(x + w, y + h), c, r * g->S);
}

void frame_rect(float x, float y, float w, float h, ImU32 c, float r, float t)
{
    g->dl->AddRect(P(x, y), P(x + w, y + h), c, r * g->S, 0, t * g->S);
}

// The focus bar: a filled bar with a brighter left edge.
void focus_bar(float x, float y, float w, float h, float r)
{
    rect(x, y, w, h, bw_col(g->look.bar), r);
    g->dl->AddRectFilled(P(x, y), P(x + 5, y + h), bw_col(g->look.stripe), r * g->S,
                         ImDrawFlags_RoundCornersLeft);
}

// The button prompts, right to left from x: {button, what it does}.
void prompts(float x, float cy, std::initializer_list<std::pair<const char *, const char *>> l)
{
    for (auto &p : l) {
        float w = measure(g->body, 18, p.second).x;
        text(g->body, 18, x, cy, bw_col(g->look.prompt), p.second, 2);
        x -= w + 9;
        float k = strlen(p.first) > 1 ? measure(g->bold, 13, p.first).x + 14 : 24;
        ImU32 ring = !strcmp(p.first, "A") ? RING_A : !strcmp(p.first, "B") ? RING_B
                   : !strcmp(p.first, "X") ? RING_X : !strcmp(p.first, "Y") ? RING_Y
                   : bw_col(g->look.prompt);
        frame_rect(x - k, cy - 12, k, 24, ring, 12, 1.6f);
        text(g->bold, 13, x - k / 2, cy, bw_col(g->look.title), p.first, 1);
        x -= k + 20;
    }
}

const char *btn(const char *pad, const char *key) { return g->pad_input ? pad : key; }

// To another screen, with the focus on one of its rows, scrolled into view.
// The press that got here doesn't act there too (hold).
void go(Screen to, int focus)
{
    g->screen = to;
    g->want_focus = focus;
    g->switched = true;
    g->hold = true;
    g->scroll_top = focus == 0;         // the first row: the list from its top, header too
}

// Any key or button that acts (not those that only move the focus) down.
bool acting_key_down()
{
    static const ImGuiKey keys[] = {
        ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space, ImGuiKey_Escape,
        ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_GamepadFaceDown,
        ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadStart, ImGuiKey_GamepadDpadLeft,
        ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight,
        ImGuiKey_MouseLeft, ImGuiKey_MouseRight,
    };
    for (ImGuiKey k : keys)
        if (ImGui::IsKeyDown(k))
            return true;
    return false;
}

// A focusable item at the cursor (ImGui's navigation moves between these).
// Returns true when activated (A, Enter, a click); *focused says whether it
// has the focus now.
bool item(const char *id, float w, float h, bool *focused)
{
    bool hit = ImGui::InvisibleButton(id, P(w, h), ImGuiButtonFlags_EnableNav) && !g->hold;
    ImGuiID iid = ImGui::GetItemID();
    if (g->want_focus == g->row_n) {
        ImGui::SetFocusID(iid, ImGui::GetCurrentWindow());
        // ImGui's own cursor shown (it is drawn invisible: NavCursor): while
        // hidden, the next Enter or A would only show it, not activate.
        ImGui::SetNavCursorVisible(true);
        if (g->row_n > 0)               // (the first row: scroll_top shows it, with its header)
            ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);   // and in view
        g->want_focus = -1;
    }
    // The pointer moves the focus too, once it has moved over an item.
    if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.x * ImGui::GetIO().MouseDelta.x
                                          + ImGui::GetIO().MouseDelta.y * ImGui::GetIO().MouseDelta.y
                                      > 0)
        ImGui::SetFocusID(iid, ImGui::GetCurrentWindow());
    *focused = ImGui::GetFocusID() == iid;
    // The first row under a header, just reached: its header in view too
    // (ImGui's own scrolling shows only the row).
    bool first = g->after_header;
    g->after_header = false;
    if (*focused && first && g->last_focus != g->row_n && g->header_y >= 0
        && g->header_y < ImGui::GetScrollY())
        ImGui::SetScrollY(g->header_y);
    if (*focused)
        g->last_focus = g->row_n;
    g->row_n++;
    return hit;
}

// Any of the keys pressed this frame (or repeating). ImGuiKey_None is no key.
bool pressed(ImGuiKey a, ImGuiKey b = ImGuiKey_None, ImGuiKey c = ImGuiKey_None)
{
    if (g->hold)
        return false;
    for (ImGuiKey k : { a, b, c })
        if (k != ImGuiKey_None && ImGui::IsKeyPressed(k, true))
            return true;
    return false;
}

// The banner: the countdown's and the warm-up's one layout, centred on the
// screen as the menu is, on the same panel (scene()): a title, a line under
// it, and a bar. BANNER_W is the bar's width; the panel reaches 32 past it.
const float BANNER_W = 440, BANNER_H = 140;
float banner_top() { return g->H / 2 - BANNER_H / 2; }

// t: how full the bar is, 0 to 1; drain: from both ends to the middle (a
// timer running out), else filling from the left (progress).
void banner(const char *title, const char *line, float t, bool drain)
{
    const bw_look &L = g->look;
    float cx = g->W / 2, y = banner_top(), x = cx - BANNER_W / 2;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    text(g->bold, 30, cx, y + 42, bw_col(L.title), title, 1);
    text(g->body, 20, cx, y + 80, bw_col(L.accent), line, 1);
    rect(x, y + 106, BANNER_W, 4, TRACK, 2);
    float a = drain ? cx - BANNER_W / 2 * t : x, b = drain ? cx + BANNER_W / 2 * t : x + BANNER_W * t;
    g->dl->AddRectFilledMultiColor(P(a, y + 106), P(b, y + 110), bw_col(L.fill_a), bw_col(L.fill_b),
                                   bw_col(L.fill_b), bw_col(L.fill_a));
}

// The countdown: what happens and how to stop it, so it reads as a choice,
// not a loading screen. Its bar drains, as a timer's.
void countdown_banner()
{
    double left = COUNTDOWN_S - (ImGui::GetTime() - g->count_t0);
    int secs = (int)ceil(left > 0 ? left : 0);
    char title[64];
    snprintf(title, sizeof title, "Starting in %d", secs < 1 ? 1 : secs);
    banner(title, g->pad_input ? "A plays now, B opens the menu" : "Enter plays now, Esc opens the menu",
           (float)(left / COUNTDOWN_S), true);
}

// Title and edition, bottom left.
void corner()
{
    const bw_look &L = g->look;
    float x = 56, y = g->H - 112, bw = measure(g->black, 38, "BLOOD ").x;
    // A thin dark halo round the letters: the waves run behind the title,
    // and every stroke still has dark next to it.
    for (int k = 0; k < 8; k++) {
        float a = k * 3.14159265f / 4;
        text(g->black, 38, x - 1 + cosf(a) * HALO_R, y + sinf(a) * HALO_R, bw_col(L.panel, HALO_A),
             "BLOOD WAKE");
    }
    text(g->black, 38, x - 1, y, bw_col(L.title), "BLOOD ");
    text(g->black, 38, x - 1 + bw, y, bw_col(L.wake), "WAKE");
    text(g->body, 18, x, y + 31, bw_col(L.accent), subtitle().c_str());
    // The build, small and faint in the corner (bw_build_info.h): for a
    // report, the version is on screen.
    text(g->body, 13, x, g->H - 30, bw_col(L.accent, 0.45f), bw_build_version());
    if (g->countdown)
        countdown_banner();
    if (!g->note.empty()) {             // on a panel of its own: readable over any sea
        ImVec2 m = measure(g->body, 18, g->note.c_str(), 560);
        rect(x - 12, y - 64 - 9, m.x + 24, m.y + 18, bw_col(L.panel, PANEL_A), 10);
        text(g->body, 18, x, y - 64, bw_col(L.title), g->note.c_str(), 0, 560);
    }
}

void menu()
{
    static const char *const label[] = { "Play", "Settings", "Quit" };
    if (g->countdown) {                   // only the countdown: A plays now, anything else stops it
        if (pressed(ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space)
            || pressed(ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadStart))
            g->action = BW_LAUNCH_PLAY;
        prompts(g->W - 56, g->H - 57, { { btn("A", "Enter"), "Play now" }, { btn("B", "Esc"), "Menu" } });
        return;
    }
    float w = 320, x = (g->W - w) / 2, y = g->H / 2 - 102;
    for (int k = 0; k < 3; k++) {
        bool f;
        ImGui::SetCursorScreenPos(P(x, y));
        if (item(label[k], w, 60, &f)) {
            if (k == 0)
                g->action = BW_LAUNCH_PLAY;
            else if (k == 1) {
                go(SCR_SETTINGS, 0);
                g->countdown = false;
            } else
                g->action = BW_LAUNCH_QUIT;
        }
        if (f)
            focus_bar(x, y, w, 60, 0);
        text(f ? g->bold : g->body, 26, g->W / 2, y + 30,
             bw_col(f ? g->look.bar_text : g->look.menu_text), label[k], 1);
        y += 68;
    }
    // Back on the menu: to Quit (the countdown, if any, stops anyway).
    if (pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight))
        g->want_focus = 2;
    prompts(g->W - 56, g->H - 57, { { btn("A", "Enter"), "Select" } });
}

// One row of the list: the label left, the value right, the arrows on focus.
// Returns -1/+1 to step the value, 0 for nothing.
// sub: an entry that opens a sub-list (a chevron, no left arrow; Left does
// nothing). check: an on/off setting, 1 on, 0 off (a check box, no arrows;
// Left and Right still flip it); -1 not one.
// An on/off setting's value: a check box in the text's colour (on the
// focus bar, its text's), filled with a check mark when on, an outline
// when off; square, at the row's right edge vr, centred on cy. Easier to
// scan down a long list than the words On and Off.
void check_box(float vr, float cy, bool on, bool f, float a)
{
    const bw_look &L = g->look;
    float b = 22, x0 = vr - b, y0 = cy - b / 2, S = g->S;
    if (on) {
        ImVec2 pts[3] = { P(x0 + 5, cy), P(x0 + 9.5f, cy + 4.5f), P(x0 + 17, cy - 5) };
        g->dl->AddRectFilled(P(x0, y0), P(x0 + b, y0 + b), bw_col(f ? L.bar_text : L.text, a));
        g->dl->AddPolyline(pts, 3, bw_col(f ? L.bar : L.panel, a), 0, 2.6f * S);
    } else
        g->dl->AddRect(P(x0, y0), P(x0 + b, y0 + b), bw_col(f ? L.bar_text : L.text, a * 0.55f), 0,
                       0, 2 * S);
}

int value_row(const char *id, const char *label, const char *value, float w, float h,
              bool sub = false, bool dim = false, int check = -1)
{
    bool f;
    ImVec2 at = ImGui::GetCursorScreenPos() / g->S;
    int step = item(id, w, h, &f) ? +1 : 0;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !sub)
        step = -1;
    if (f) {
        if (!sub && pressed(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft))
            step = -1;
        if (pressed(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight))
            step = +1;
    }
    if (step && !sub)
        bw_lsound_play(BW_LSND_STEP);
    const bw_look &L = g->look;
    float x = at.x, y = at.y, cy = y + h / 2, vr = x + w - 28;
    float a = dim && !f ? 0.45f : 1.0f;   // dim: in effect only once something else is on
    ImU32 fg = bw_col(f ? L.bar_text : L.title, a), vc = bw_col(f ? L.bar_text : L.text, a);
    if (f)
        focus_bar(x, y, w, h, 0);
    text(f ? g->bold : g->body, 20, x + 26, cy, fg, label);
    // One right edge R for every value: a check box's side, a chevron's
    // tip, a picker's text (right-justified). The focused picker makes room
    // for its arrows: the right one's tip at R, the text 10 px inside each.
    float R = vr + 6;
    ImFont *vf = f ? g->bold : g->body;
    auto arrow = [&](float tip, float d) {   // tip at `tip`, pointing d (+1 right)
        g->dl->AddTriangleFilled(P(tip, cy), P(tip - d * 8, cy - 6), P(tip - d * 8, cy + 6), vc);
    };
    if (check >= 0)
        check_box(R, cy, check != 0, f, a);
    else if (sub) {
        arrow(R, 1);
        text(vf, 19, R - 18, cy, vc, value, 2);
    } else if (f) {
        float vw = measure(vf, 19, value).x;
        arrow(R, 1);
        text(vf, 19, R - 18, cy, vc, value, 2);
        arrow(R - 18 - vw - 18, -1);
    } else
        text(vf, 19, R, cy, vc, value, 2);
    return step;
}

void header(const char *s, float w)
{
    g->header_y = ImGui::GetCursorPosY();
    g->after_header = true;
    ImVec2 at = ImGui::GetCursorScreenPos() / g->S;
    ImGui::Dummy(P(w, 40));
    text(g->bold, 16, at.x + 26, at.y + 26, bw_col(g->look.accent), s);
}

void setting_row(Row &w, float width, float h)
{
    int check = -1;                       // two choices, on and off: a check box
    if (w.r.nopt == 2 && ((!strcmp(w.r.opt[0].value, "on") && !strcmp(w.r.opt[1].value, "off"))
                          || (!strcmp(w.r.opt[0].value, "off") && !strcmp(w.r.opt[1].value, "on"))))
        check = !strcmp(w.r.opt[w.val].value, "on");
    int step = value_row(w.id.c_str(), w.r.label, w.r.opt[w.val].label, width, h, false, false, check);
    if (ImGui::IsItemFocused())
        g->tip = w.r.tip;
    if (!step)
        return;
    int was = w.val;
    w.val = (w.val + step + w.r.nopt) % w.r.nopt;
    g->dirty = true;
    if (w.id == "edition.preset") {
        // Leaving Custom keeps its choices; coming back to it restores them,
        // so a preset picked by mistake loses nothing.
        if (!strcmp(w.r.opt[was].value, "custom")) {
            g->custom_vals.clear();
            for (auto &r : g->rows)
                g->custom_vals.push_back(r.val);
        }
        if (strcmp(w.r.opt[w.val].value, "custom"))
            apply_preset(w.r.opt[w.val].value);
        else if (g->custom_vals.size() == g->rows.size()) {
            std::string sets = std::string(" ") + bw_settings_preset_sets() + " ";
            for (size_t i = 0; i < g->rows.size(); i++)     // only what a preset sets
                if (sets.find(" " + g->rows[i].id + " ") != std::string::npos)
                    g->rows[i].val = g->custom_vals[i];
        }
    } else if ((std::string(" ") + bw_settings_preset_sets() + " ").find(" " + w.id + " ")
               != std::string::npos)
        match_preset();                   // a setting a preset sets: Custom, or a preset again
}

// The tabs with settings to show, in the table's order (the Edition tab's
// are all common), and how many each has.
std::vector<std::pair<std::string, int>> groups()
{
    std::vector<std::pair<std::string, int>> l;
    for (auto &r : g->rows) {
        if (r.common || !visible(r) || !strcmp(r.r.tab, "Edition"))
            continue;
        if (l.empty() || l.back().first != r.r.tab)
            l.push_back({ r.r.tab, 0 });
        l.back().second++;
    }
    for (auto &e : l)
        if (e.first == "Controls")
            e.second += bw_keys_controls() + 4;   // the keys and sensitivity (key_rows)
    return l;
}

// The list's frame: a child window with its own scroll (one per list, so
// each keeps its place), the panel behind it, the scrollbar right of it.
const float LIST_W = 620, ROW_H = 46, LIST_TOP = 64;
float list_h() { return g->H - LIST_TOP - 210; }
float list_x() { return (g->W - LIST_W) / 2; }
float TIP_Y() { return g->H - 64 - 200 + 70; }

void list_begin(const char *id)
{
    float x = list_x();
    ImGui::SetCursorScreenPos(P(x - 12, LIST_TOP));
    ImGui::BeginChild(id, P(LIST_W + 24, list_h()), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    if (g->scroll_top) {
        ImGui::SetScrollY(0);
        g->scroll_top = false;
    }
    g->dl = ImGui::GetWindowDrawList();
}

void list_end()
{
    ImGui::Dummy(P(0, 12));
    float sy = ImGui::GetScrollY(), smax = ImGui::GetScrollMaxY();
    ImGui::EndChild();
    g->dl = ImGui::GetWindowDrawList();
    float x = list_x(), lh = list_h();
    if (smax > 0) {
        float content = lh + smax / g->S, thumb = lh * lh / content;
        float ty = LIST_TOP + (lh - thumb) * (sy / smax);
        rect(x + LIST_W + 18, LIST_TOP, 3, lh, TRACK, 2);
        rect(x + LIST_W + 18, ty, 3, thumb, bw_col(g->look.accent), 2);
    }
    g->tip_h = 0;
    if (!g->tip.empty()) {
        g->tip_h = measure(g->body, 18, g->tip.c_str(), LIST_W - 52).y;
        text(g->body, 18, x + 26, TIP_Y(), bw_col(g->look.text), g->tip.c_str(), 0, LIST_W - 52);
    }
    if (getenv("BW_SETTINGS_SESSION"))
        text(g->body, 16, x + 26, g->H - 64 - 200 + 40, bw_col(g->look.wake),
             "No settings file (--no-settings): changes last until you quit.", 0, LIST_W - 52);
    else if (g->path.empty())
        text(g->body, 16, x + 26, g->H - 64 - 200 + 40, bw_col(g->look.wake),
             "No settings file (--no-settings): changes aren't used.", 0, LIST_W - 52);
}

void at_row(Row &r)
{
    ImGui::SetCursorPosX(12 * g->S);
    setting_row(r, LIST_W, ROW_H);
}

void play_and_prompts()
{
    if (pressed(ImGuiKey_GamepadStart))
        g->action = BW_LAUNCH_PLAY;
    if (g->pad_input)
        prompts(g->W - 56, g->H - 57, { { "B", "Back" }, { "START", "Play" } });
    else
        prompts(g->W - 56, g->H - 57, { { "Esc", "Back" } });
}

// The settings list: the common settings and At launch, then an entry per
// tab that opens its sub-list.
int cheats_chosen();

void settings()
{
    list_begin("list");
    ImGui::SetCursorPosX(12 * g->S);
    header("Common", LIST_W);
    for (auto &r : g->rows)
        if (r.common && visible(r))
            at_row(r);
    ImGui::SetCursorPosX(12 * g->S);
    int s = value_row("at_launch", "At launch", k_at_launch_label[g->at_launch], LIST_W, ROW_H);
    if (ImGui::IsItemFocused())
        g->tip = k_at_launch_tip[g->at_launch];
    if (s) {
        g->at_launch = (g->at_launch + s + 3) % 3;
        g->dirty = true;
    }
    ImGui::SetCursorPosX(12 * g->S);
    header("More settings", LIST_W);
    for (auto &gr : groups()) {
        char count[32];
        snprintf(count, sizeof count, "%d setting%s", gr.second, gr.second == 1 ? "" : "s");
        ImGui::SetCursorPosX(12 * g->S);
        int entry = g->row_n;
        if (value_row(("tab:" + gr.first).c_str(), gr.first.c_str(), count, LIST_W, ROW_H, true) > 0) {
            g->group = gr.first;
            g->group_entry = entry;
            go(SCR_GROUP, 0);
        }
    }
    {
        char count[32] = "Off";
        if (g->cheats_on)
            snprintf(count, sizeof count, "%d on", cheats_chosen());
        ImGui::SetCursorPosX(12 * g->S);
        int entry = g->row_n;
        if (value_row("tab:Cheats", CHEATS, count, LIST_W, ROW_H, true) > 0) {
            g->group = CHEATS;
            g->group_entry = entry;
            go(SCR_GROUP, 0);
        }
        if (ImGui::IsItemFocused())
            g->tip = "The game's own cheat codes, without typing them at the title screen.";
    }
    list_end();

    if (pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight)) {
        save_settings();
        go(SCR_MENU, 1);
    }
    play_and_prompts();
}

// One tab's settings; Back returns to its entry.
bool cheat_shown(const Cheat &c) { return !c.remastered || remastered(); }

int cheats_chosen()
{
    int n = 0;
    for (auto &c : k_cheats)
        n += cheat_shown(c) && (g->cheat_bits & c.bits) == c.bits;
    return n;
}

// The Cheats sub-list: the switch, then a row per cheat (dim while the
// switch is off; their choices kept for the next time it's on).
void cheat_rows()
{
    ImGui::SetCursorPosX(12 * g->S);
    if (value_row("cheats.enabled", "Cheats", g->cheats_on ? "On" : "Off", LIST_W, ROW_H, false,
                  false, g->cheats_on)) {
        g->cheats_on = !g->cheats_on;
        g->dirty = true;
    }
    if (ImGui::IsItemFocused())
        g->tip = "The game's own cheat codes, without typing them at the title screen. "
                 "Off keeps the ones chosen below for next time.";
    for (auto &c : k_cheats) {
        if (!cheat_shown(c))
            continue;
        bool on = (g->cheat_bits & c.bits) == c.bits;
        ImGui::SetCursorPosX(12 * g->S);
        if (value_row(c.name, c.name, on ? "On" : "Off", LIST_W, ROW_H, false, !g->cheats_on, on)) {
            g->cheat_bits = on ? g->cheat_bits & ~c.bits : g->cheat_bits | c.bits;
            g->dirty = true;
        }
        if (ImGui::IsItemFocused())
            g->tip = c.tip;
    }
}

// ---- the keyboard keys and sensitivity ([keys]; bw_keys.c) -----------------

// What the launcher calls a key name ("Numpad 8", "Left arrow").
std::string key_label(const char *name)
{
    static const char *const map[][2] = {
        { "mouse_left", "Left mouse button" }, { "mouse_right", "Right mouse button" },
        { "mouse_middle", "Middle mouse button" }, { "mouse4", "Mouse button 4" },
        { "mouse5", "Mouse button 5" }, { "backspace", "Backspace" }, { "tab", "Tab" },
        { "enter", "Enter" }, { "shift", "Shift" }, { "ctrl", "Ctrl" }, { "alt", "Alt" },
        { "pause", "Pause" }, { "capslock", "Caps Lock" }, { "escape", "Esc" },
        { "space", "Space" }, { "pageup", "Page Up" }, { "pagedown", "Page Down" },
        { "end", "End" }, { "home", "Home" }, { "left", "Left arrow" }, { "up", "Up arrow" },
        { "right", "Right arrow" }, { "down", "Down arrow" }, { "insert", "Insert" },
        { "delete", "Delete" }, { "numpadmultiply", "Numpad *" }, { "numpadadd", "Numpad +" },
        { "numpadsubtract", "Numpad -" }, { "numpaddecimal", "Numpad ." },
        { "numpaddivide", "Numpad /" }, { "lshift", "Left Shift" }, { "rshift", "Right Shift" },
        { "lctrl", "Left Ctrl" }, { "rctrl", "Right Ctrl" }, { "lalt", "Left Alt" },
        { "ralt", "Right Alt" }, { "semicolon", ";" }, { "equals", "=" }, { "comma", "," },
        { "minus", "-" }, { "period", "." }, { "slash", "/" }, { "grave", "`" },
        { "leftbracket", "[" }, { "backslash", "\\" }, { "rightbracket", "]" }, { "quote", "'" },
    };
    if (!name)
        return "?";
    for (auto &m : map)
        if (!strcasecmp(name, m[0]))
            return m[1];
    if (!strncasecmp(name, "numpad", 6) && name[6] >= '0' && name[6] <= '9' && !name[7])
        return std::string("Numpad ") + name[6];
    return name;
}

std::string keys_label(const std::vector<int> &k)
{
    std::string s;
    for (int vk : k)
        s += (s.empty() ? "" : ", ") + key_label(bw_keys_name(vk));
    return s.empty() ? "None" : s;
}

std::string keys_text(const std::vector<int> &k)      // as settings.ini holds them
{
    std::string s;
    for (int vk : k)
        s += (s.empty() ? "" : ", ") + std::string(bw_keys_name(vk) ? bw_keys_name(vk) : "?");
    return s.empty() ? "none" : s;
}

bool same_keys(std::vector<int> a, std::vector<int> b)
{
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    return a == b;
}

// The next key (or mouse button) for a control: the screen's events go
// here first while it waits (bw_launcher_event). 1 if the event was taken.
bool capture_event(const SDL_Event *ev)
{
    if (g->cap < 0)
        return false;
    int vk = 0;
    if (ev->type == SDL_KEYDOWN) {
        if (ev->key.repeat)
            return true;                  // the held Enter that started it isn't the new key
        if (ev->key.keysym.sym == SDLK_ESCAPE) {
            g->cap = -1;
            g->hold = true;
            g->eat = SDLK_ESCAPE;
            return true;
        }
        vk = xbox_InputSdlKeyToVk(ev->key.keysym.sym);
    } else if (ev->type == SDL_MOUSEBUTTONDOWN)
        vk = xbox_InputSdlButtonToVk(ev->button.button);
    else if (ev->type == SDL_CONTROLLERBUTTONDOWN) {
        if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_B) {   // a pad can't be a key: cancel
            g->cap = -1;
            g->hold = true;
        }
        return true;
    } else if (ev->type == SDL_CONTROLLERAXISMOTION) {
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
            g->stick_y = ev->caxis.value / 32768.0f;   // kept, so a release isn't lost
        return true;                      // but it moves nothing while waiting (stick_move)
    } else                                // releases still reach ImGui (it tracks what's held)
        return ev->type == SDL_TEXTINPUT;
    if (vk <= 0 || vk > 255 || !bw_keys_name(vk))
        return true;                      // a key the game can't read: keep waiting
    // A key does one thing: taken off any other control that had it.
    g->moved.clear();
    for (size_t o = 0; o < g->keys.size(); o++) {
        std::vector<int> &ok = g->keys[o];
        if ((int)o == g->cap || std::find(ok.begin(), ok.end(), vk) == ok.end())
            continue;
        ok.erase(std::remove(ok.begin(), ok.end(), vk), ok.end());
        g->moved = key_label(bw_keys_name(vk)) + " moved from " + bw_keys_control_label((int)o)
                   + ".";
        g->moved_t = ImGui::GetTime();
        g->moved_c = g->cap;
    }
    std::vector<int> &k = g->keys[g->cap];
    if (g->cap_add) {
        k.erase(std::remove(k.begin(), k.end(), vk), k.end());
        if (k.size() < BW_KEYS_PER_CONTROL)
            k.push_back(vk);
    } else
        k.assign(1, vk);
    g->cap = -1;
    g->hold = true;                       // the key that was taken doesn't act on the list
    g->dirty = true;
    if (ev->type == SDL_KEYDOWN)
        g->eat = ev->key.keysym.sym;
    return true;
}

// A control's keys: Enter or A changes them (the next key), Insert or X
// adds one, Delete or Y clears them; changed ones in the accent colour.
void key_row(int c)
{
    bool f;
    ImGui::SetCursorPosX(12 * g->S);
    ImVec2 at = ImGui::GetCursorScreenPos() / g->S;
    char id[48];
    snprintf(id, sizeof id, "key:%d", c);
    bool hit = item(id, LIST_W, ROW_H, &f);
    if (f) {
        g->on_key_row = true;
        g->tip = "Enter or A: press the new key (or click a mouse button). Insert or X: add "
                 "another. Delete or Y: none. Esc cancels. A key does one thing: it moves "
                 "from where it was. The keys work with Keyboard as a controller on.";
        if (c == g->moved_c && !g->moved.empty() && ImGui::GetTime() - g->moved_t < 5)
            g->tip = g->moved + " " + g->tip;
        if (g->cap < 0) {
            if (hit)
                g->cap = c, g->cap_add = false, bw_lsound_play(BW_LSND_SELECT);
            else if (pressed(ImGuiKey_Insert, ImGuiKey_GamepadFaceLeft)) {
                if (g->keys[c].size() < BW_KEYS_PER_CONTROL)
                    g->cap = c, g->cap_add = true, bw_lsound_play(BW_LSND_SELECT);
                else
                    bw_lsound_play(BW_LSND_INVALID);
            } else if (pressed(ImGuiKey_Delete, ImGuiKey_GamepadFaceUp)) {
                bw_lsound_play(BW_LSND_BACK);
                g->keys[c].clear();
                g->dirty = true;
            }
        }
    }
    const bw_look &L = g->look;
    float x = at.x, y = at.y, cy = y + ROW_H / 2, vr = x + LIST_W - 28;
    bool changed = !same_keys(g->keys[c], g->keys_def[c]);
    if (f)
        focus_bar(x, y, LIST_W, ROW_H, 0);
    text(f ? g->bold : g->body, 20, x + 26, cy, bw_col(f ? L.bar_text : L.title),
         bw_keys_control_label(c));
    std::string v = g->cap == c ? "Press a key..." : keys_label(g->keys[c]);
    ImU32 vc = bw_col(f ? L.bar_text : changed ? L.accent : L.text);
    text(f || changed ? g->bold : g->body, 19, vr + 6, cy, vc, v.c_str(), 2);
}

void action_row(const char *id, const char *label, const char *tip, void (*act)())
{
    ImGui::SetCursorPosX(12 * g->S);
    if (value_row(id, label, "", LIST_W, ROW_H, true) > 0) {
        bw_lsound_play(BW_LSND_SELECT);
        act();
        g->dirty = true;
    }
    if (ImGui::IsItemFocused())
        g->tip = tip;
}

void key_rows()
{
    ImGui::SetCursorPosX(12 * g->S);
    header("Keyboard keys", LIST_W);
    for (int c = 0; c < bw_keys_controls(); c++)
        key_row(c);
    action_row("keys:default", "Default keys", "Every control back to its shipped keys.",
               [] { g->keys = g->keys_def; g->cap = -1; });
    ImGui::SetCursorPosX(12 * g->S);
    header("Sensitivity", LIST_W);
    for (int i = 0; i < 4; i++) {
        const Sens &d = k_sens[i];
        char v[48];
        snprintf(v, sizeof v, "%d %s%s", g->sens[i], d.unit, g->sens[i] == d.dflt ? " (default)" : "");
        ImGui::SetCursorPosX(12 * g->S);
        int s = value_row(d.key, d.label, v, LIST_W, ROW_H);
        if (ImGui::IsItemFocused())
            g->tip = d.tip;
        if (s) {
            int x = g->sens[i] + s * d.step;
            g->sens[i] = x < d.lo ? d.lo : x > d.hi ? d.hi : x;
            g->dirty = true;
        }
    }
    action_row("sens:default", "Default sensitivity", "The four above back to their defaults.",
               [] { for (int i = 0; i < 4; i++) g->sens[i] = k_sens[i].dflt; });
}

void group()
{
    list_begin(("list:" + g->group).c_str());
    ImGui::SetCursorPosX(12 * g->S);
    header(g->group.c_str(), LIST_W);
    if (g->group == CHEATS)
        cheat_rows();
    else
        for (auto &r : g->rows)
            if (!r.common && visible(r) && g->group == r.r.tab)
                at_row(r);
    if (g->group == "Controls")
        key_rows();
    list_end();

    if (g->cap >= 0) {                    // waiting for a key: nothing else acts
        prompts(g->W - 56, g->H - 57, { { btn("B", "Esc"), "Cancel" } });
        return;
    }
    if (pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight)) {
        go(SCR_SETTINGS, g->group_entry);
    }
    if (g->on_key_row) {
        if (g->pad_input)
            prompts(g->W - 56, g->H - 57,
                    { { "Y", "None" }, { "X", "Add" }, { "A", "Change" }, { "B", "Back" } });
        else
            prompts(g->W - 56, g->H - 57,
                    { { "Del", "None" }, { "Ins", "Add" }, { "Enter", "Change" }, { "Esc", "Back" } });
        return;
    }
    play_and_prompts();
}

// The safe-mode question on Play, after two starts that didn't reach the
// title (tools/launcher.pyw's words).
const char *const SAFE_TEXT =
    "Blood Wake didn't reach its title screen the last two times. Safe mode plays Original in "
    "a window with nothing extra; your settings are kept for next time.";
const float SAFE_W = 520;

float safe_text_h() { return measure(g->body, 18, SAFE_TEXT, SAFE_W).y; }
float safe_top() { return g->H / 2 - (96 + safe_text_h() + 136) / 2; }

void safe()
{
    static const char *const label[] = { "Start in safe mode", "Start normally" };
    float y0 = safe_top(), w = 360, x = (g->W - w) / 2;
    text(g->bold, 26, g->W / 2, y0 + 40, bw_col(g->look.title), "Start in safe mode?", 1);
    text(g->body, 18, (g->W - SAFE_W) / 2, y0 + 72, bw_col(g->look.text), SAFE_TEXT, 0, SAFE_W);
    float y = y0 + 72 + safe_text_h() + 24;
    for (int k = 0; k < 2; k++) {
        bool f;
        ImGui::SetCursorScreenPos(P(x, y));
        if (item(label[k], w, 56, &f))
            g->action = k == 0 ? BW_LAUNCH_PLAY_SAFE : BW_LAUNCH_PLAY;
        if (f)
            focus_bar(x, y, w, 56, 0);
        text(f ? g->bold : g->body, 22, g->W / 2, y + 28,
             bw_col(f ? g->look.bar_text : g->look.menu_text), label[k], 1);
        y += 62;
    }
    if (pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight))
        go(SCR_MENU, 0);
    prompts(g->W - 56, g->H - 57, { { btn("A", "Enter"), "Select" }, { btn("B", "Esc"), "Back" } });
}

// The warm-up's screen: the banner, how far; Skip.
void warmup()
{
    float t = g->warm_frac < 0 ? 0 : g->warm_frac > 1 ? 1 : g->warm_frac;
    char line[64];
    if (g->warm_scenes > 0)
        snprintf(line, sizeof line, "Scene %d of %d", g->warm_scene, g->warm_scenes);
    else
        line[0] = 0;
    banner("Compiling shaders", line, t, false);
    if (pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight))
        g->action = BW_LAUNCH_SKIP;
    prompts(g->W - 56, g->H - 57, { { btn("B", "Esc"), "Skip" } });
}

// The background, and a plain dark panel behind the menu or the settings
// list (the sea quiet there): the text reads at any time of day.
void scene()
{
    float px0, py0, px1, py1;             // the panel's solid part
    if (g->screen == SCR_MENU && !g->countdown) {
        px0 = g->W / 2 - 168, px1 = g->W / 2 + 168;
        py0 = g->H / 2 - 112, py1 = g->H / 2 - 102 + 3 * 68 + 2;
    } else if (g->screen == SCR_SAFE) {
        px0 = g->W / 2 - SAFE_W / 2 - 40, px1 = g->W / 2 + SAFE_W / 2 + 40;
        py0 = safe_top(), py1 = safe_top() + 96 + safe_text_h() + 130;
    } else if (g->screen == SCR_WARMUP || (g->screen == SCR_MENU && g->countdown)) {
        px0 = g->W / 2 - BANNER_W / 2 - 32, px1 = g->W / 2 + BANNER_W / 2 + 32;
        py0 = banner_top(), py1 = banner_top() + BANNER_H;
    } else {
        px0 = list_x() - 4, px1 = list_x() + LIST_W + 26;
        py0 = LIST_TOP - 6;
        py1 = (g->tip_h > 0 ? TIP_Y() + g->tip_h : TIP_Y()) + 10;
        if (g->path.empty())
            py1 = fmaxf(py1, TIP_Y() + 30);
    }
    std::vector<bw_quiet> q;
    q.push_back({ 0, g->H - 92, 260, g->H - 40, 0.5f });              // the subtitle line
    q.push_back({ 0, g->H - 36, 260, g->H - 12, 0.4f });              // the build's version
    q.push_back({ g->W - 380, g->H - 80, g->W, g->H - 34, 0.8f });   // the prompts
    q.push_back({ px0, py0, px1, py1, 0.9f });
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    bw_scene_draw(dl, g->S, g->W, g->H, g->look, ImGui::GetTime(), q.data(), (int)q.size());
    dl->AddRectFilled(P(px0, py0), P(px1, py1), bw_col(g->look.panel, PANEL_A));
}

// The left stick up or down: the focus a row up or down, repeating while
// held, as the d-pad does.
void stick_move()
{
    int dir = g->stick_y < -0.5f ? -1 : g->stick_y > 0.5f ? 1 : 0;
    double now = ImGui::GetTime();
    bool step = false;
    if (g->cap >= 0) {                    // a key row waiting: the stick moves nothing
        g->stick_dir = dir;
        g->stick_next = now + 0.4;
        return;
    }
    if (dir != g->stick_dir) {
        g->stick_dir = dir;
        step = dir != 0;
        g->stick_next = now + 0.35;
    } else if (dir && now >= g->stick_next) {
        step = true;
        g->stick_next = now + 0.11;
    }
    if (!step || g->switched || g->want_focus >= 0)
        return;
    g->pad_input = true;
    g->stop_count = true;               // a move stops the countdown, as a button does
    int to = g->last_focus + dir;
    if (to < 0 || to >= g->row_n)
        return;
    g->want_focus = to;
    g->scroll_top = to == 0;
}

// The UI sounds for what changed this frame: the focus a row up or down,
// another screen (deeper: Select, back: Back), Play.
void ui_sounds()
{
    static const int depth[] = { 0, 1, 2, 1, 1 };   // SCR_MENU .. SCR_SAFE
    if (g->screen != g->snd_screen) {
        if (g->screen != SCR_WARMUP)
            bw_lsound_play(depth[g->screen] > depth[g->snd_screen] ? BW_LSND_SELECT : BW_LSND_BACK);
        g->snd_screen = g->screen;
        g->snd_quiet = 2;
    } else if (g->snd_quiet > 0 || g->countdown)
        g->snd_quiet -= g->snd_quiet > 0;
    else if (g->last_focus != g->snd_focus)
        bw_lsound_play(g->last_focus < g->snd_focus ? BW_LSND_UP : BW_LSND_DOWN);
    g->snd_focus = g->last_focus;
    if (g->action == BW_LAUNCH_PLAY || g->action == BW_LAUNCH_PLAY_SAFE)
        bw_lsound_play(BW_LSND_GO);
}

// A launcher setting's row: on (a check box's), or its value.
bool row_on(const char *id)
{
    int i = find_row(id);
    return i < 0 || !strcmp(g->rows[i].r.opt[g->rows[i].val].value, "on");
}

// F2 and F3 change the settings they show, as their rows would (saved).
void row_set(const char *id, const char *v)
{
    if (find_row(id) >= 0) {
        set_value(id, v);
        g->dirty = true;
    }
}

// The launcher's own settings, each frame: the music, the sounds, and the
// background ([launcher] background: the clock, or one time of day).
void launcher_settings()
{
    bw_lsound_set(row_on("launcher.music"), row_on("launcher.sounds"));
    int i = find_row("launcher.background"), was = g->time_mode;
    g->time_mode = -1;
    for (int t = 0; i >= 0 && t < BW_TIMES; t++)
        if (!strcmp(g->rows[i].r.opt[g->rows[i].val].value, bw_scene_time_name(t)))
            g->time_mode = t;
    if (g->time_mode != was)
        g->hour_t = -1;                   // back to the clock: read it now
}

// F2's label, top right, for a moment: which time of day shows.
void time_note()
{
    double t = ImGui::GetTime() - g->time_note_t;
    if (t > 2.0)
        return;
    float a = t < 1.5 ? 1 : (float)(1 - (t - 1.5) / 0.5);
    char s[64];
    if (g->music_note)
        snprintf(s, sizeof s, "Menu music: %s", row_on("launcher.music") ? "on" : "off");
    else if (g->time_mode < 0)
        snprintf(s, sizeof s, "Time of day: by the sun");
    else {
        const char *n = bw_scene_time_name(g->time_mode);
        snprintf(s, sizeof s, "Time of day: %c%s", n[0] - 32, n + 1);
    }
    float w = measure(g->body, 18, s).x, x = g->W - 56 - w, y = 40;
    rect(x - 14, y - 16, w + 28, 32, bw_col(g->look.panel, PANEL_A * a));
    text(g->body, 18, x, y, bw_col(g->look.text, a), s);
}

} // namespace

extern "C" int bw_launcher_at_launch(void)
{
    const char *p = bw_settings_path();
    bw_ini *ini = bw_ini_load(p);
    int a = read_at_launch(p ? ini : nullptr);
    bw_ini_free(ini);
    return a;
}

extern "C" int bw_launcher_safe_offer(void)
{
    const char *p = bw_settings_path(), *slash = p ? strrchr(p, '/') : nullptr;
    if (!p || !slash)
        return 0;                       // no settings file in use: no record
    std::string path = std::string(p, slash - p) + "/start_state.ini", hist;
    FILE *f = fopen(path.c_str(), "r");
    char line[256];
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        const char *v = line;
        while (*v == ' ' || *v == '\t')
            v++;
        if (strncasecmp(v, "history", 7) || !strchr(v, '='))
            continue;
        hist.clear();
        for (const char *c = strchr(v, '=') + 1; *c && *c != ';' && *c != '\n'; c++)
            if (*c == '0' || *c == '1')
                hist += *c;
    }
    fclose(f);
    return hist.size() >= 2 && hist.compare(hist.size() - 2, 2, "00") == 0;
}

extern "C" int bw_launcher_open(SDL_Window *win, SDL_Renderer *ren, int countdown)
{
    if (g)
        return 1;
    g = new State;
    g->win = win;
    g->ren = ren;
    g->hour = bw_scene_hour();
    bw_scene_look(g->hour, &g->look);
    load_settings();
    // The setting as saved; without a file the default (the first run
    // shows the menu anyway: bw_launcher_at_launch).
    g->at_launch = g->ini && bw_ini_existed(g->ini) ? read_at_launch(g->ini)
                                                    : BW_AT_LAUNCH_COUNTDOWN;
    g->countdown = countdown != 0;
    g->safe_offer = bw_launcher_safe_offer() != 0;

    IMGUI_CHECKVERSION();
    g->ctx = ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigNavEscapeClearFocusItem = false;   // Esc and B keep the focus (they go back)
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    g->body = io.Fonts->AddFontFromMemoryTTF((void *)bw_font_franklin_500,
                                             (int)bw_font_franklin_500_len, 20, &fc);
    g->bold = io.Fonts->AddFontFromMemoryTTF((void *)bw_font_franklin_700,
                                             (int)bw_font_franklin_700_len, 20, &fc);
    g->black = io.Fonts->AddFontFromMemoryTTF((void *)bw_font_franklin_900,
                                              (int)bw_font_franklin_900_len, 20, &fc);
    if (!ImGui_ImplSDL2_InitForSDLRenderer(win, ren) || !ImGui_ImplSDLRenderer2_Init(ren)) {
        fprintf(stderr, "[LAUNCHER] cannot start the screen's renderer\n");
        bw_launcher_close();
        return 0;
    }
    ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);
    g->count_t0 = ImGui::GetTime();
    g->want_focus = 0;
    fprintf(stderr, "[LAUNCHER] open (%s%s)\n", g->path.empty() ? "no settings file" : g->path.c_str(),
            g->countdown ? ", counting down" : "");
    return 1;
}

extern "C" void bw_launcher_note(const char *s)
{
    if (g)
        g->note = s ? s : "";
}

extern "C" void bw_launcher_event(const SDL_Event *ev)
{
    if (!g)
        return;
    if (capture_event(ev))
        return;
    if (g->eat && (ev->type == SDL_KEYDOWN || ev->type == SDL_KEYUP)
            && ev->key.keysym.sym == g->eat) {
        if (ev->type == SDL_KEYUP)
            g->eat = 0;                   // its release still reaches ImGui
        else if (ev->key.repeat)
            return;                       // held on past a capture: not a press on the list
    }
    ImGui_ImplSDL2_ProcessEvent(ev);
    switch (ev->type) {
    case SDL_CONTROLLERBUTTONDOWN:
        g->pad_input = true;
        SDL_ShowCursor(SDL_DISABLE);
        if (ev->cbutton.button != SDL_CONTROLLER_BUTTON_A
            && ev->cbutton.button != SDL_CONTROLLER_BUTTON_START)   // both play now
            g->stop_count = true;
        break;
    case SDL_KEYDOWN:
        g->pad_input = false;
        if (ev->key.keysym.sym != SDLK_RETURN && ev->key.keysym.sym != SDLK_KP_ENTER
            && ev->key.keysym.sym != SDLK_SPACE && ev->key.keysym.sym != SDLK_F2)
            g->stop_count = true;
        break;
    case SDL_CONTROLLERAXISMOTION:
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
            g->stick_y = ev->caxis.value / 32768.0f;
        break;
    case SDL_MOUSEMOTION:
        if (ev->motion.which != SDL_TOUCH_MOUSEID && (ev->motion.xrel || ev->motion.yrel)) {
            g->pad_input = false;
            SDL_ShowCursor(SDL_ENABLE);
        }
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEWHEEL:
        g->pad_input = false;
        g->stop_count = true;
        break;
    }
}

extern "C" int bw_launcher_frame(void)
{
    if (!g)
        return BW_LAUNCH_PLAY;
    g->action = BW_LAUNCH_NONE;
    // While a key row waits for a key, the controllers don't move or change
    // anything (ImGui polls them itself, so swallowing their events isn't
    // enough); B still cancels, through capture_event.
    if (g->cap_pads_off != (g->cap >= 0)) {
        g->cap_pads_off = g->cap >= 0;
        if (g->cap_pads_off)
            ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_Manual, nullptr, 0);
        else
            ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);
    }
    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    // The left stick's up and down move the focus (stick_move), as the game's
    // menus do; ImGui would scroll with them, so it doesn't see them.
    ImGui::GetIO().AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, false, 0);
    ImGui::GetIO().AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, false, 0);
    ImGui::NewFrame();

    ImGuiIO &io = ImGui::GetIO();
    g->S = fminf(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
    if (g->S <= 0)
        g->S = 1;
    g->W = io.DisplaySize.x / g->S;
    g->H = io.DisplaySize.y / g->S;
    g->row_n = 0;
    g->tip.clear();
    g->on_key_row = false;
    g->switched = false;
    if (g->hold && !acting_key_down())
        g->hold = false;
    if (g->stop_count && g->countdown) {  // the menu appears, Play focused; the input that
        g->countdown = false;             // stopped it does nothing else
        g->want_focus = 0;
        g->hold = true;
    }
    g->stop_count = false;

    ImGui::PushStyleColor(ImGuiCol_NavCursor, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 4 * g->S));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("launcher", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground
                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    g->dl = ImGui::GetWindowDrawList();
    launcher_settings();
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) {   // the background: clock, night .. dusk
        int t = g->time_mode + 1 >= BW_TIMES ? -1 : g->time_mode + 1;
        row_set("launcher.background", t < 0 ? "clock" : bw_scene_time_name(t));
        g->time_note_t = ImGui::GetTime();
        g->music_note = false;
        g->hour_t = -1;
        launcher_settings();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) {   // the menu music off or on
        row_set("launcher.music", row_on("launcher.music") ? "off" : "on");
        g->music_note = true;
        g->time_note_t = ImGui::GetTime();
        launcher_settings();
    }
    if (g->time_mode >= 0)
        g->hour = bw_scene_time_hour(g->time_mode);
    else if (ImGui::GetTime() - g->hour_t >= 30 || g->hour_t < 0) {
        g->hour = bw_scene_hour();
        g->hour_t = ImGui::GetTime();
    }
    bw_scene_look(g->hour, &g->look);
    scene();
    if (g->screen == SCR_WARMUP)
        warmup();
    else if (g->screen == SCR_SAFE)
        safe();
    else if (g->screen == SCR_MENU)
        menu();
    else if (g->screen == SCR_SETTINGS)
        settings();
    else
        group();
    g->dl = ImGui::GetWindowDrawList();
    corner();
    time_note();
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    // Something always has the focus: ImGui drops it on Esc or B (its "cancel";
    // an Esc still held from the game's quit hold too), so give it back.
    if (!ImGui::GetFocusID() && g->want_focus < 0)
        g->want_focus = g->last_focus;
    // A row that went (the edition changed); not one on the screen just
    // switched to, which is drawn from the next frame.
    if (!g->switched && g->want_focus >= g->row_n)
        g->want_focus = g->row_n - 1;
    stick_move();

    if (g->countdown && ImGui::GetTime() - g->count_t0 >= COUNTDOWN_S)
        g->action = BW_LAUNCH_PLAY;
    // Play after two failed starts: ask first (the answer comes from SCR_SAFE).
    if (g->action == BW_LAUNCH_PLAY && g->screen != SCR_SAFE && g->safe_offer) {
        g->action = BW_LAUNCH_NONE;
        g->countdown = false;
        go(SCR_SAFE, 0);
    }
    ui_sounds();

    ImGui::Render();
    SDL_RenderSetScale(g->ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(g->ren, 0, 0, 0, 255);
    SDL_RenderClear(g->ren);
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), g->ren);
    SDL_RenderPresent(g->ren);
    SDL_RenderSetScale(g->ren, 1, 1);

    if (g->action == BW_LAUNCH_PLAY || g->action == BW_LAUNCH_PLAY_SAFE) {
        if (!save_settings() && !g->path.empty())
            fprintf(stderr, "[LAUNCHER] settings not saved; playing with the last saved ones\n");
        g->note.clear();
        g->countdown = false;
    } else if (g->action == BW_LAUNCH_QUIT && g->dirty)
        save_settings();
    return g->action;
}

extern "C" int bw_launcher_signature(char *out, int n)
{
    State tmp, *was = g;
    if (!out || n <= 0)
        return 0;
    if (!g) {                           // the screen isn't up: the file's choices
        g = &tmp;
        load_settings();
    }
    std::string s = shader_signature();
    if (!was) {
        bw_ini_free(tmp.ini);
        g = nullptr;
    }
    snprintf(out, (size_t)n, "%s", s.c_str());
    return !s.empty();
}

extern "C" void bw_launcher_warmup(float frac, int scene, int scenes)
{
    if (!g)
        return;
    if (g->screen != SCR_WARMUP) {
        g->screen = SCR_WARMUP;
        g->countdown = false;
        g->hold = true;                 // a press still down from Play doesn't skip it
    }
    g->warm_frac = frac;
    g->warm_scene = scene;
    g->warm_scenes = scenes;
}

extern "C" void bw_launcher_close(void)
{
    if (!g)
        return;
    if (g->dirty)
        save_settings();                 // the window closed mid-edit: keep the changes, as Quit does
    if (g->ctx) {
        if (ImGui::GetIO().BackendRendererUserData)
            ImGui_ImplSDLRenderer2_Shutdown();
        if (ImGui::GetIO().BackendPlatformUserData)
            ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext(g->ctx);
    }
    bw_ini_free(g->ini);
    delete g;
    g = nullptr;
}
