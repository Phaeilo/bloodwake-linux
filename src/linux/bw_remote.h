/* bw_remote.h - the play host and its boots (linux-port branch).
 *
 * With BW_HOST=1 the process that starts is the play host (bw_host_linux.c):
 * it owns the one window, the keyboard, the mouse, the controllers and the
 * sound device, and runs each boot of the game as a child process. The game
 * reboots itself between the title, the attract demo and a match; each
 * reboot is a new child, and the window, the pads and the sound stay. A boot
 * draws and plays into the host's window and sound through this interface,
 * and takes its input from it: it needs no display, no input device and no
 * sound server of its own, which is what lets it be sandboxed.
 *
 * Two things pass between them, both made by the host for each boot:
 *   - a socket pair (SOCK_SEQPACKET): fixed-size messages, struct bw_rm_msg,
 *     both ways;
 *   - one shared memory block (memfd), struct bw_rm_shm: the pads' state
 *     (host writes), the sound ring (boot writes samples, host reads them),
 *     the game's reboot request (boot writes, BW_RM_RELAUNCH), and three
 *     frame slots (boot writes a frame, the host shows it).
 * Frames take one of two ways. Shared GPU images: the boot draws each frame
 * into one of three images whose memory it exported as dma-bufs (sent once,
 * with BW_RM_DMABUF, as descriptors), and the host shows that image as it
 * is, no copy (bw_remote_dmabuf.c, bw_host_dmabuf.c). Or, where either side
 * can't (no export, no import, BW_DMABUF=0), the frame slots in memory.
 * The reboot request never touches the disk: the host keeps it and hands
 * the next boot an in-memory file (memfd) holding it, at descriptor 5, as
 * BW_LAUNCH_DATA_FILE=/proc/self/fd/5 (main.c reads it as it reads a file).
 * The child finds both in BW_REMOTE_FDS=<socket fd>,<memory fd>.
 *
 * The host trusts nothing the boot sends: every message and every index,
 * size and position read from the shared block is checked before use.
 * The boot trusts the host, which made it. */
#ifndef BW_REMOTE_H
#define BW_REMOTE_H

#include <stddef.h>
#include <stdint.h>

#define BW_RM_VERSION      4
#define BW_RM_MAGIC        0x42575231u          /* "BWR1" */
#define BW_RM_PADS         4
#define BW_RM_SLOTS        3                    /* frame slots */
#define BW_RM_FRAME_MAX_W  3840u
#define BW_RM_FRAME_MAX_H  2400u
#define BW_RM_SLOT_BYTES   ((size_t)BW_RM_FRAME_MAX_W * BW_RM_FRAME_MAX_H * 4u)
#define BW_RM_AUDIO_FRAMES 16384u               /* stereo frames in the ring; a power of 2 */
#define BW_RM_AUDIO_RATE   48000
#define BW_RM_LAUNCH_MAX   4096u                /* a reboot request (recomp_manual.c's BWRL record) */
#define BW_RM_LAUNCH_FD    5                    /* the next boot's copy of it */

/* One controller as the host read it: the XInput-style state the game's
 * xbox_InputGetState returns (XBOX_INPUT_STATE's fields, without the
 * keyboard, which the boot merges itself). */
struct bw_rm_pad {
    uint32_t connected;
    uint32_t packet;                 /* changes whenever the state does */
    uint16_t buttons;                /* XBOX_GAMEPAD_* bits */
    uint8_t  analog[8];              /* bAnalogButtons[] */
    int16_t  lx, ly, rx, ry;         /* sticks, Y up */
};

struct bw_rm_shm {
    uint32_t magic, version;
    /* Pads: a sequence lock. The host makes pad_seq odd, writes, makes it
     * even; the boot reads until it sees the same even value either side. */
    volatile uint32_t pad_seq;
    struct bw_rm_pad pads[BW_RM_PADS];
    /* Sound: 48 kHz stereo 16-bit frames. The boot writes at audio_write
     * and then advances it; the host plays from audio_read and advances
     * that. Both only grow; positions are taken modulo BW_RM_AUDIO_FRAMES. */
    volatile uint64_t audio_write, audio_read;
    int16_t audio[BW_RM_AUDIO_FRAMES * 2];
    /* The game's reboot request, as recomp_manual.c records it ("BWRL",
     * version, path, launch data), written just before BW_RM_RELAUNCH. */
    uint8_t launch[BW_RM_LAUNCH_MAX];
    /* The display the host's window is on, as the host found it when the
     * boot started: the boot's monitor calls answer with it (it has no
     * display of its own). 0 if unknown. */
    uint32_t display_w, display_h, display_hz;
    /* Shared GPU images. host_dmabuf: the host can show them (it clears it
     * when an import fails; the boot then sends frames through memory). The
     * boot describes its images in dmabuf before BW_RM_DMABUF: all three
     * alike, one plane each. */
    volatile uint32_t host_dmabuf;
    struct bw_rm_dmabuf {
        uint32_t gen;                /* as BW_RM_DMABUF's a */
        uint32_t width, height;
        uint32_t fourcc;             /* DRM_FORMAT_XRGB8888 */
        uint32_t stride, offset;     /* bytes */
        uint64_t modifier;           /* DRM_FORMAT_MOD_LINEAR */
    } dmabuf;
    /* The frames follow at slot_offset, BW_RM_SLOT_BYTES apart. */
    uint32_t slot_offset;
};

#define BW_RM_SHM_HEADER   ((sizeof(struct bw_rm_shm) + 4095u) & ~(size_t)4095u)
#define BW_RM_SHM_BYTES    (BW_RM_SHM_HEADER + BW_RM_SLOTS * BW_RM_SLOT_BYTES)

enum bw_rm_type {
    /* boot -> host */
    BW_RM_FRAME = 1,        /* a: slot, b: width, c: height, d: bytes per row */
    BW_RM_RUMBLE,           /* a: port, b: left motor, c: right motor (0..65535) */
    BW_RM_RUMBLE_OFF,       /* every controller, now */
    BW_RM_CURSOR,           /* a: the menus' mouse: 1 show, 0 hide, -1 the host's choice */
    BW_RM_QUIT,             /* the game's own Quit Game: end the game, back to the launcher */
    BW_RM_RELAUNCH,         /* a: bytes in launch[]: the game asks to reboot with them */
    BW_RM_TITLE,            /* the game reached its title (or a launched mission): once */
    BW_RM_DMABUF,           /* a: generation; BW_RM_SLOTS dma-buf descriptors come with
                               it (SCM_RIGHTS), the images of shm dmabuf, slot by slot */
    BW_RM_FRAME_DMABUF,     /* a: slot, b: generation: that image holds a finished frame */
    /* host -> boot */
    BW_RM_SIZE = 32,        /* a: width, b: height, in pixels */
    BW_RM_SLOT_FREE,        /* a: slot shown, the boot may write it again */
    BW_RM_KEY,              /* a: virtual key, b: 1 down, 0 up */
    BW_RM_MOUSE,            /* a: x, b: y (-1: not over the window), c: width, d: height */
    BW_RM_MOUSE_MOVED,      /* the pointer really moved (a move, not where it starts) */
    BW_RM_CLICK,            /* a: 1 left, 2 right */
    BW_RM_WHEEL,            /* a: notches, positive away from the player */
    BW_RM_FOCUS,            /* a: 1 the window has the focus, 0 it hasn't */
    BW_RM_CLOSE,            /* the window was closed: end the game */
};

struct bw_rm_msg {
    int32_t type, a, b, c, d;
};

/* ---- the boot's side (bw_remote.c) ------------------------------------- */

/* 1 in a boot started by the play host (BW_REMOTE_FDS); connects on the
 * first call. */
int  bw_remote_child(void);
int  bw_remote_socket(void);                 /* the message socket, -1 if none */
int  bw_remote_send(int type, int a, int b, int c, int d);
/* The same with descriptors passed along (SCM_RIGHTS). */
int  bw_remote_send_fds(int type, int a, int b, int c, int d, const int *fds, int nfds);
struct bw_rm_shm *bw_remote_shm(void);

/* The game's window handle in a boot: a token, not an SDL window. */
extern char bw_remote_window_token;
#define BW_REMOTE_HWND ((void *)&bw_remote_window_token)
int  bw_remote_is_window(const void *h);
void bw_remote_window_size(int *w, int *h);  /* the host window's pixels */
void bw_remote_set_window_size(int w, int h);

/* Frames: a free slot to write into (-1: none, drop the frame), and the
 * slot written. bw_remote_slot_freed is the main loop's, on BW_RM_SLOT_FREE. */
int  bw_remote_slot_take(void);
uint8_t *bw_remote_slot_ptr(int slot);
void bw_remote_slot_send(int slot, int w, int h, int stride);
void bw_remote_slot_freed(int slot);
/* A finished frame in shared GPU image `slot` of generation `gen`. */
void bw_remote_slot_send_dmabuf(int slot, unsigned gen);
/* A 32-bit X8R8G8B8 frame in one call (the software path). */
void bw_remote_frame_xrgb(const uint32_t *px, int w, int h);

/* The game's reboot request (a BWRL record) to the host; 1 when sent. */
int  bw_remote_relaunch(const void *record, uint32_t n);
/* recomp_manual.c's reboot: the record made from its parts, sent, logged. */
void bw_remote_relaunch_request(const char *path, uint32_t n, const void *data, uint32_t dlen);

/* Pads: the host's reading of port `port`; 0 when not connected. */
int  bw_remote_pad(int port, struct bw_rm_pad *out);

/* Sound: frames written, and frames the host has not played yet. */
int      bw_remote_audio_write(const int16_t *frames, int n);
int      bw_remote_audio_queued(void);
uint64_t bw_remote_audio_played(void);

#endif
