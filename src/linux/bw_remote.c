/* bw_remote.c - a boot's side of the play host interface (linux-port
 * branch; see bw_remote.h). The boot trusts the host, which made it. */
#define _GNU_SOURCE
#include "bw_remote.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

char bw_remote_window_token;

static int s_state = -1;             /* -1 not looked yet, 0 no host, 1 connected */
static int s_sock = -1;
static struct bw_rm_shm *s_shm;
static volatile int s_win_w = 640, s_win_h = 480;
static volatile unsigned s_free = (1u << BW_RM_SLOTS) - 1;   /* slots the boot may write */

int bw_remote_child(void)
{
    const char *e;
    int sock, mem;
    void *p;

    if (s_state >= 0)
        return s_state;
    s_state = 0;
    e = getenv("BW_REMOTE_FDS");
    if (!e || sscanf(e, "%d,%d", &sock, &mem) != 2 || sock < 0 || mem < 0)
        return 0;
    p = mmap(NULL, BW_RM_SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "[REMOTE] cannot map the play host's memory (%s): no host\n",
                strerror(errno));
        return 0;
    }
    s_shm = (struct bw_rm_shm *)p;
    if (s_shm->magic != BW_RM_MAGIC || s_shm->version != BW_RM_VERSION) {
        fprintf(stderr, "[REMOTE] the play host's memory is not version %d: no host\n",
                BW_RM_VERSION);
        munmap(p, BW_RM_SHM_BYTES);
        s_shm = NULL;
        return 0;
    }
    close(mem);
    s_sock = sock;
    s_state = 1;
    fprintf(stderr, "[REMOTE] a boot of the play host: its window, input and sound\n");
    return 1;
}

int bw_remote_socket(void)
{
    return bw_remote_child() ? s_sock : -1;
}

struct bw_rm_shm *bw_remote_shm(void)
{
    return bw_remote_child() ? s_shm : NULL;
}

int bw_remote_send(int type, int a, int b, int c, int d)
{
    struct bw_rm_msg m;
    if (!bw_remote_child())
        return 0;
    m.type = type;
    m.a = a;
    m.b = b;
    m.c = c;
    m.d = d;
    /* MSG_NOSIGNAL: a host gone away is an error here, not a SIGPIPE. */
    return send(s_sock, &m, sizeof m, MSG_NOSIGNAL) == (ssize_t)sizeof m;
}

int bw_remote_send_fds(int type, int a, int b, int c, int d, const int *fds, int nfds)
{
    struct bw_rm_msg m = { type, a, b, c, d };
    union {
        char buf[CMSG_SPACE(sizeof(int) * BW_RM_SLOTS)];
        struct cmsghdr align;
    } u;
    struct iovec iov = { &m, sizeof m };
    struct msghdr mh;
    struct cmsghdr *c_;
    if (!bw_remote_child() || nfds < 1 || nfds > BW_RM_SLOTS)
        return 0;
    memset(&mh, 0, sizeof mh);
    memset(&u, 0, sizeof u);
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = u.buf;
    mh.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfds);
    c_ = CMSG_FIRSTHDR(&mh);
    c_->cmsg_level = SOL_SOCKET;
    c_->cmsg_type = SCM_RIGHTS;
    c_->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfds);
    memcpy(CMSG_DATA(c_), fds, sizeof(int) * (size_t)nfds);
    return sendmsg(s_sock, &mh, MSG_NOSIGNAL) == (ssize_t)sizeof m;
}

/* ---- the window ---------------------------------------------------------- */

int bw_remote_is_window(const void *h)
{
    return h && h == BW_REMOTE_HWND;
}

void bw_remote_window_size(int *w, int *h)
{
    *w = s_win_w;
    *h = s_win_h;
}

void bw_remote_set_window_size(int w, int h)
{
    if (w > 0 && h > 0) {
        s_win_w = w;
        s_win_h = h;
    }
}

/* ---- frames -------------------------------------------------------------- */

int bw_remote_slot_take(void)
{
    for (;;) {
        unsigned f = __atomic_load_n(&s_free, __ATOMIC_ACQUIRE);
        int i;
        if (!f)
            return -1;
        i = __builtin_ctz(f);
        if (__atomic_compare_exchange_n(&s_free, &f, f & ~(1u << i), 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return i;
    }
}

uint8_t *bw_remote_slot_ptr(int slot)
{
    if (!bw_remote_child() || slot < 0 || slot >= BW_RM_SLOTS)
        return NULL;
    return (uint8_t *)s_shm + BW_RM_SHM_HEADER + (size_t)slot * BW_RM_SLOT_BYTES;
}

void bw_remote_slot_send(int slot, int w, int h, int stride)
{
    if (!bw_remote_send(BW_RM_FRAME, slot, w, h, stride))
        bw_remote_slot_freed(slot);   /* the host is gone; keep the slot usable */
}

void bw_remote_slot_send_dmabuf(int slot, unsigned gen)
{
    if (!bw_remote_send(BW_RM_FRAME_DMABUF, slot, (int)gen, 0, 0))
        bw_remote_slot_freed(slot);
}

void bw_remote_slot_freed(int slot)
{
    if (slot >= 0 && slot < BW_RM_SLOTS)
        __atomic_or_fetch(&s_free, 1u << slot, __ATOMIC_ACQ_REL);
}

void bw_remote_frame_xrgb(const uint32_t *px, int w, int h)
{
    int slot;
    uint8_t *dst;
    if (w <= 0 || h <= 0 || (unsigned)w > BW_RM_FRAME_MAX_W || (unsigned)h > BW_RM_FRAME_MAX_H)
        return;
    slot = bw_remote_slot_take();
    if (slot < 0)
        return;                       /* the host still shows them all: dropped */
    dst = bw_remote_slot_ptr(slot);
    memcpy(dst, px, (size_t)w * (size_t)h * 4u);
    bw_remote_slot_send(slot, w, h, w * 4);
}

/* ---- the reboot request -------------------------------------------------- */

int bw_remote_relaunch(const void *record, uint32_t n)
{
    struct bw_rm_shm *m = bw_remote_shm();
    if (!m || !record || n == 0 || n > BW_RM_LAUNCH_MAX)
        return 0;
    memcpy(m->launch, record, n);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return bw_remote_send(BW_RM_RELAUNCH, (int)n, 0, 0, 0);
}

/* recomp_manual.c's reboot (sub_000DB8B9) in a boot of the play host: the
 * request in the record bw_relaunch.bin holds on Windows ("BWRL", version 1,
 * the path's length and the path, the launch data's length and the data),
 * handed to the host in memory; the host gives it to the next boot without
 * touching the disk. data: the launch data (dlen bytes), or NULL for none. */
void bw_remote_relaunch_request(const char *path, uint32_t n, const void *data, uint32_t dlen)
{
    static uint8_t rec[BW_RM_LAUNCH_MAX];
    const uint32_t *w = data;
    uint32_t ver = 1;
    if (!data)
        dlen = 0;
    if (16u + n + dlen > sizeof rec) {
        fprintf(stderr, "[BW] relaunch requested: path='%s', a record too long for the play "
                "host (%u bytes); the reboot is lost\n", path, 16u + n + dlen);
        return;
    }
    memcpy(rec, "BWRL", 4);
    memcpy(rec + 4, &ver, 4);
    memcpy(rec + 8, &n, 4);
    memcpy(rec + 12, path, n);
    memcpy(rec + 12 + n, &dlen, 4);
    if (dlen)
        memcpy(rec + 16 + n, data, dlen);
    if (bw_remote_relaunch(rec, 16 + n + dlen))
        fprintf(stderr, "[BW] relaunch requested: path='%s' launch data %s"
                " (first bytes %08X %08X %08X), handed to the play host\n",
                path, data ? "present" : "none",
                data ? w[0] : 0, data ? w[1] : 0, data ? w[2] : 0);
    else
        fprintf(stderr, "[BW] relaunch requested: path='%s', but the play host could "
                "not be told (it has gone?); the reboot is lost\n", path);
}

/* ---- pads ---------------------------------------------------------------- */

int bw_remote_pad(int port, struct bw_rm_pad *out)
{
    uint32_t s0, s1;
    if (!bw_remote_child() || port < 0 || port >= BW_RM_PADS)
        return 0;
    do {
        s0 = __atomic_load_n(&s_shm->pad_seq, __ATOMIC_ACQUIRE);
        memcpy(out, (const void *)&s_shm->pads[port], sizeof *out);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        s1 = __atomic_load_n(&s_shm->pad_seq, __ATOMIC_ACQUIRE);
    } while ((s0 & 1) || s0 != s1);
    return out->connected != 0;
}

/* ---- sound --------------------------------------------------------------- */

int bw_remote_audio_write(const int16_t *frames, int n)
{
    uint64_t w, r;
    int i;
    if (!bw_remote_child() || n <= 0)
        return 0;
    w = s_shm->audio_write;
    r = __atomic_load_n(&s_shm->audio_read, __ATOMIC_ACQUIRE);
    if (w - r + (uint64_t)n > BW_RM_AUDIO_FRAMES)
        return 0;                     /* full: the host is not playing */
    for (i = 0; i < n; i++) {
        uint32_t k = (uint32_t)((w + (uint64_t)i) & (BW_RM_AUDIO_FRAMES - 1));
        s_shm->audio[2 * k] = frames[2 * i];
        s_shm->audio[2 * k + 1] = frames[2 * i + 1];
    }
    __atomic_store_n(&s_shm->audio_write, w + (uint64_t)n, __ATOMIC_RELEASE);
    return 1;
}

int bw_remote_audio_queued(void)
{
    uint64_t w, r;
    if (!bw_remote_child())
        return 0;
    w = s_shm->audio_write;
    r = __atomic_load_n(&s_shm->audio_read, __ATOMIC_ACQUIRE);
    return w > r ? (int)(w - r) : 0;
}

uint64_t bw_remote_audio_played(void)
{
    return bw_remote_child() ? __atomic_load_n(&s_shm->audio_read, __ATOMIC_ACQUIRE) : 0;
}
