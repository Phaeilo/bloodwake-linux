/* linux-port: included at the end of src/bw_settings.c (upstream's) on Linux: the
 * table for the native launcher, read from that file's own statics. */
#include "bw_settings_table.h"

/* Linux's own rows after the table's, in the same form; bw_settings_apply
 * never sees them (their readers are Linux's: [linux] sandbox, bw_sandbox.c). */
static const BwSetting s_linux_set[] = {
    /* The launcher screen's own (bw_launcher.cpp; F3 flips the music, F2
     * steps the background, both saved here). */
    { "Launcher", "launcher", "music", "Menu music",
      "The game's front-end music while the launcher is up. F3 turns it off or on too.",
      "on", "all",
      { { "on", "On", "" },
        { "off", "Off", "" } },
      "check" },
    { "Launcher", "launcher", "sounds", "Menu sounds",
      "The game's own menu sounds when you move, choose and go back on the launcher.",
      "on", "all",
      { { "on", "On", "" },
        { "off", "Off", "" } },
      "check" },
    { "Launcher", "launcher", "background", "Background",
      "The sea behind the launcher: by where the sun is now in your time zone, so "
      "dawn and dusk come at sunrise and sunset, or always one time of day. F2 "
      "steps through them too.",
      "clock", "all",
      { { "clock", "By the sun", "" },
        { "night", "Night", "" },
        { "dawn", "Dawn", "" },
        { "day", "Day", "" },
        { "dusk", "Dusk", "" } } },
    { "Launcher", "linux", "sandbox", "Sandbox",
      "Keeps the game to its disc, its own folders and the graphics card: no other files, "
      "no network. If the game doesn't start with it, it is turned off by itself. "
      "A change counts from the next game.",
      "on", "all",
      { { "on", "On", "" },
        { "off", "Off", "" } },
      "check" },
};
#define BW_NLINUX ((int)(sizeof s_linux_set / sizeof s_linux_set[0]))

int bw_settings_rows(void)
{
    return BW_NSET + BW_NLINUX;
}

int bw_settings_row(int i, bw_set_row *out)
{
    const BwSetting *st;
    int k;
    if (i < 0 || i >= BW_NSET + BW_NLINUX)
        return -1;
    st = i < BW_NSET ? &s_set[i] : &s_linux_set[i - BW_NSET];
    memset(out, 0, sizeof *out);
    out->tab = st->tab;
    out->section = st->section;
    out->key = st->key;
    out->label = st->label;
    out->tip = st->tip;
    out->dflt = st->dflt;
    out->remastered = !strcmp(st->editions, "remastered");
    out->check = st->kind && !strcmp(st->kind, "check");
    for (k = 0; k < 8 && k < BW_SET_MAXOPT && st->opt[k].value; k++) {
        out->opt[k].value = st->opt[k].value;
        out->opt[k].label = st->opt[k].label;
    }
    out->nopt = k;
    return 0;
}

int bw_settings_presets(void)
{
    return BW_NPRESET;
}

int bw_settings_preset(int i, const char **value, const char **text, const char **choices)
{
    if (i < 0 || i >= BW_NPRESET)
        return -1;
    *value = s_preset[i].value;
    *text = s_preset[i].text;
    *choices = s_preset[i].choices;
    return 0;
}

const char *bw_settings_preset_sets(void)
{
    return BW_PRESET_SETS;
}

const char *bw_settings_read_as(const char *section, const char *key, const char *value,
                                int format)
{
    int i;
    if (!value || format >= BW_SETTINGS_FORMAT)
        return value;
    for (i = 0; i < (int)(sizeof s_old_default / sizeof s_old_default[0]); i++)
        if (!strcmp(section, s_old_default[i].section) && !strcmp(key, s_old_default[i].key)
            && !_stricmp(value, s_old_default[i].was))
            return s_old_default[i].now;
    return value;
}

int bw_settings_format(void)
{
    return BW_SETTINGS_FORMAT;
}

int bw_settings_shader_set(int i, const char **id, const char **classes)
{
    if (i < 0 || i >= BW_NSHADER)
        return -1;
    *id = s_shader_set[i].id;
    *classes = s_shader_set[i].classes;
    return 0;
}
