/* bw_dxvk_fence.c - Windows' fence events on DXVK-native (linux-port branch).
 *
 * See include/d3d11_4.h. Each fence that is asked for an event gets one
 * thread, which takes the marks in order (a fence's values only grow), waits
 * for each with DXVK's blocking SetEventOnCompletion(value, NULL) and then
 * sets the mark's event. It holds its own reference to each event (as the
 * Windows kernel does), so the caller may close its handle at any time, and
 * one to the fence. A mark that fails (a lost device) sets no event, as on
 * Windows. A fence's thread lives as long as the process: there are two
 * fences in all (the latency gate's and BW_LATLOG's), made again only after
 * a lost device. */
#define COBJMACROS
#include <windows.h>
#include <d3d11_4.h>
#include <pthread.h>
#include <stdlib.h>

#define BW_FENCE_MARKS 256

typedef struct fence_waiter {
    ID3D11Fence *fence;
    pthread_mutex_t lock;
    pthread_cond_t more;
    struct { UINT64 value; HANDLE event; } mark[BW_FENCE_MARKS];
    unsigned head, tail;                /* head: added, tail: taken */
    struct fence_waiter *next;
} fence_waiter;

static fence_waiter *s_waiters;
static pthread_mutex_t s_waiters_lock = PTHREAD_MUTEX_INITIALIZER;

static void *fence_wait_thread(void *arg)
{
    fence_waiter *w = arg;
    for (;;) {
        UINT64 value;
        HANDLE event;
        pthread_mutex_lock(&w->lock);
        while (w->head == w->tail)
            pthread_cond_wait(&w->more, &w->lock);
        value = w->mark[w->tail % BW_FENCE_MARKS].value;
        event = w->mark[w->tail % BW_FENCE_MARKS].event;
        w->tail++;
        pthread_mutex_unlock(&w->lock);
        if (SUCCEEDED(w->fence->lpVtbl->SetEventOnCompletion(w->fence, value, NULL)))
            SetEvent(event);
        CloseHandle(event);
    }
    return NULL;
}

static fence_waiter *waiter_for(ID3D11Fence *fence)
{
    fence_waiter *w;
    pthread_t t;
    pthread_mutex_lock(&s_waiters_lock);
    for (w = s_waiters; w && w->fence != fence; w = w->next)
        ;
    if (!w && (w = calloc(1, sizeof *w)) != NULL) {
        w->fence = fence;
        pthread_mutex_init(&w->lock, NULL);
        pthread_cond_init(&w->more, NULL);
        if (pthread_create(&t, NULL, fence_wait_thread, w) == 0) {
            ID3D11Fence_AddRef(fence);
            pthread_detach(t);
            w->next = s_waiters;
            s_waiters = w;
        } else {
            free(w);
            w = NULL;
        }
    }
    pthread_mutex_unlock(&s_waiters_lock);
    return w;
}

HRESULT bw_dxvk_fence_set_event(ID3D11Fence *fence, UINT64 value, HANDLE event)
{
    fence_waiter *w;
    HANDLE own;
    if (!event)                         /* Windows' and DXVK's: block until reached */
        return fence->lpVtbl->SetEventOnCompletion(fence, value, NULL);
    if (!(w = waiter_for(fence)))
        return E_OUTOFMEMORY;
    if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &own, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
        return E_FAIL;
    pthread_mutex_lock(&w->lock);
    if (w->head - w->tail >= BW_FENCE_MARKS) {
        pthread_mutex_unlock(&w->lock);
        CloseHandle(own);
        return E_OUTOFMEMORY;
    }
    w->mark[w->head % BW_FENCE_MARKS].value = value;
    w->mark[w->head % BW_FENCE_MARKS].event = own;
    w->head++;
    pthread_cond_signal(&w->more);
    pthread_mutex_unlock(&w->lock);
    return S_OK;
}
