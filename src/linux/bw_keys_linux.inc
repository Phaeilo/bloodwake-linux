/* linux-port: included at the end of src/bw_keys.c (upstream's) on Linux: the
 * table for the native launcher, read from that file's own statics. */
#include "bw_keys_table.h"

int bw_keys_controls(void)
{
    return INPUT_CONTROL_COUNT;
}

const char *bw_keys_control_name(int c)
{
    return xbox_InputMap_ControlName(c);
}

const char *bw_keys_control_label(int c)
{
    return c >= 0 && c < INPUT_CONTROL_COUNT ? k_labels[c] : NULL;
}

int bw_keys_default(int c, int vk[BW_KEYS_PER_CONTROL])
{
    InputBindings def;
    int k;
    if (c < 0 || c >= INPUT_CONTROL_COUNT)
        return 0;
    xbox_InputKeyboardBindings(&def);
    for (k = 0; k < def.count[c] && k < BW_KEYS_PER_CONTROL; k++)
        vk[k] = def.key[c][k];
    return k;
}

const char *bw_keys_name(int vk)
{
    return key_name(vk);
}

int bw_keys_code(const char *name)
{
    return key_code(name);
}
