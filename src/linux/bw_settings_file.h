/* bw_settings_file.h - reading and writing settings.ini (linux-port branch).
 *
 * The native launcher's side of the settings file: the game reads it
 * (bw_settings.c), the launcher changes it. A document keeps every line it
 * doesn't change, comments, unknown sections and keys included, in order;
 * setting a value changes its line in place or adds one to its section.
 * Section and key names compare without case, as the game reads them. */
#ifndef BW_SETTINGS_FILE_H
#define BW_SETTINGS_FILE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bw_ini bw_ini;

/* The file at path, or an empty document if there is none (bw_ini_existed
 * says which). One that is there but can't be read loads empty too, and
 * bw_ini_save then refuses to replace it. NULL only when out of memory. */
bw_ini *bw_ini_load(const char *path);
int bw_ini_existed(const bw_ini *d);
void bw_ini_free(bw_ini *d);

/* The value (the last line that sets it wins, as in the game), or NULL. */
const char *bw_ini_get(const bw_ini *d, const char *section, const char *key);
/* Sets it; 0, or -1 when out of memory or a name is unusable. */
int bw_ini_set(bw_ini *d, const char *section, const char *key, const char *value);

/* Writes the document to path through a temporary file in the same folder,
 * made first if missing. 0, or -1 with errno set. */
int bw_ini_save(const bw_ini *d, const char *path);

#ifdef __cplusplus
}
#endif
#endif
