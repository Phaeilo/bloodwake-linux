/* bw_keys_table.h - the [keys] table for the native launcher (linux-port
 * branch).
 *
 * bw_keys.c's controls, key names and defaults read in-process (the same
 * table --keys-schema prints), so the launcher's Controls list can show and
 * change the keyboard bindings. The bodies are a Linux-only block at the end
 * of bw_keys.c. Keys are the toolkit's virtual-key codes (1-255); names are
 * what settings.ini holds ("Z", "Numpad8", "mouse_left"). */
#ifndef BW_KEYS_TABLE_H
#define BW_KEYS_TABLE_H

#ifdef __cplusplus
extern "C" {
#endif

#define BW_KEYS_PER_CONTROL 4

int bw_keys_controls(void);                          /* 24 */
const char *bw_keys_control_name(int c);             /* "dpad_up" ... */
const char *bw_keys_control_label(int c);            /* "D-pad up" ... */
/* The shipped keys of control c into vk[]; how many (up to 4). */
int bw_keys_default(int c, int vk[BW_KEYS_PER_CONTROL]);
const char *bw_keys_name(int vk);                    /* the name written; NULL if none */
int bw_keys_code(const char *name);                  /* any spelling; -1 if unknown */

#ifdef __cplusplus
}
#endif
#endif
