/* bw_settings_table.h - the settings table for the native launcher
 * (linux-port branch).
 *
 * bw_settings.c's table (the one source of truth, also behind
 * --settings-schema) read in-process: the rows, Remastered's presets and the
 * defaults older files held. The bodies are a Linux-only block at the end of
 * bw_settings.c, so the table itself stays as upstream has it. */
#ifndef BW_SETTINGS_TABLE_H
#define BW_SETTINGS_TABLE_H

#ifdef __cplusplus
extern "C" {
#endif

#define BW_SET_MAXOPT 8

typedef struct {
    const char *value, *label;
} bw_set_opt;

typedef struct {
    const char *tab, *section, *key, *label, *tip, *dflt;
    int remastered;             /* 1: only Remastered (and later editions) has it */
    int check;                  /* 1: an on/off checkbox */
    int nopt;
    bw_set_opt opt[BW_SET_MAXOPT];
} bw_set_row;

/* The rows, in the table's order. */
int bw_settings_rows(void);
int bw_settings_row(int i, bw_set_row *out);          /* 0, or -1 out of range */

/* Remastered's presets: value ("best"...), description, and the choices it
 * names as "section.key=value ..."; every setting in bw_settings_preset_sets()
 * it doesn't name goes to its default. */
int bw_settings_presets(void);
int bw_settings_preset(int i, const char **value, const char **text, const char **choices);
const char *bw_settings_preset_sets(void);            /* "section.key section.key ..." */

/* A value read from a file of the given format (the [launcher] format line;
 * 1 without one), as the game reads it: an old default becomes today's. */
const char *bw_settings_read_as(const char *section, const char *key, const char *value,
                                int format);
int bw_settings_format(void);                         /* the format this build writes */

/* The settings the pixel shaders depend on (the graphics warm-up's record):
 * "section.key", and the choices that make the same shaders as
 * "value=class ..." (empty: each choice its own). 0, or -1 out of range. */
int bw_settings_shader_set(int i, const char **id, const char **classes);

#ifdef __cplusplus
}
#endif
#endif
