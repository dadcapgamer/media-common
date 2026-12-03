/* Async art cache. Slots live in a fixed table; each is EMPTY -> QUEUED -> (worker) LOADING ->
 * READY (pixels waiting for upload) -> DONE (texture, or none). The worker always takes the most
 * recently requested queued slot, so whatever is on screen right now loads first; slots that
 * scroll away before their turn simply wait (or get recycled). */
#include "mc.h"
#include <SDL.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { S_EMPTY, S_QUEUED, S_LOADING, S_READY, S_DONE };
typedef struct {
    char key[MC_PATH + 8];
    uint32_t hash;        /* of key: compared before the string */
    int state;
    uint32_t used;        /* frame it was last asked for */
    uint32_t asked;       /* request order, for LIFO loading */
    uint8_t *px;
    int w, h;
    AsImage *img;
    uint32_t shown;       /* frame its texture was uploaded, for the fade-in */
    bool later;           /* the loader deferred it (see mc_art_refresh): not missing */
    bool again;           /* refreshed while loading: load once more */
} Slot;

static Slot *g_slot;
static int g_cap;
static McArtLoadFn g_fn;
static void *g_user;
static SDL_mutex *g_mu;
static SDL_cond *g_cv;
#define MAX_WORKERS 2   /* one on the background core, one low-priority beside the audio thread */
static SDL_Thread *g_th[MAX_WORKERS];
static int g_workers = 1;
static volatile int g_run, g_paused, g_busy;
static McArtIdleFn g_idle;
static void *g_idle_user;
static volatile int g_idle_more;   /* the idle function still has work */
static int g_idle_on;              /* a worker is in the idle function: one at a time */
static uint32_t g_frame, g_ask;
static unsigned g_st_new, g_st_evict, g_st_upload, g_st_slow;   /* for mc_art_stats */

/* Textures of evicted covers, kept for reuse: on the Vita, SDL waits for the GPU to finish all
 * its work before it frees a texture, so freeing one per cover while scrolling fast stalls every
 * frame. A recycled texture just gets new pixels. */
#define POOL 24
static struct { AsImage *img; int w, h; uint32_t last; } g_pool[POOL];
static int g_pool_n;

static void pool_put(AsImage *img, int w, int h, uint32_t last) {
    if (g_pool_n < POOL) { g_pool[g_pool_n].img = img; g_pool[g_pool_n].w = w; g_pool[g_pool_n].h = h; g_pool[g_pool_n].last = last; g_pool_n++; }
    else as_image_free(img);   /* (rare: only when sizes keep changing) */
}
/* A pooled texture of this size that the GPU is done with, refilled with px; NULL if none. */
static AsImage *pool_take(const uint8_t *px, int w, int h) {
    for (int i = 0; i < g_pool_n; i++)
        if (g_pool[i].w == w && g_pool[i].h == h && g_pool[i].last + 3 < g_frame) {
            AsImage *img = g_pool[i].img;
            g_pool[i] = g_pool[--g_pool_n];
            if (as_image_update(img, px, w, h)) return img;
            as_image_free(img);
            return NULL;
        }
    return NULL;
}

static int worker(void *arg) {
    mc_thread_background_on((int)(intptr_t)arg);
    SDL_LockMutex(g_mu);
    while (g_run) {
        Slot *pick = NULL;
        if (!g_paused)
            for (int i = 0; i < g_cap; i++)
                if (g_slot[i].state == S_QUEUED && (!pick || g_slot[i].asked > pick->asked)) pick = &g_slot[i];
        if (!pick && !g_paused && g_idle && g_idle_more && !g_idle_on) {
            /* nothing on screen is waiting: one unit of background work, then look again */
            McArtIdleFn fn = g_idle;
            void *u = g_idle_user;
            g_busy++;
            g_idle_on = 1;
            SDL_UnlockMutex(g_mu);
            bool more = fn(u);
            SDL_LockMutex(g_mu);
            g_idle_on = 0;
            g_busy--;
            if (!more) g_idle_more = 0;
            SDL_CondBroadcast(g_cv);
            continue;
        }
        if (!pick) { SDL_CondWaitTimeout(g_cv, g_mu, 250); continue; }
        char key[MC_PATH + 8];
        memcpy(key, pick->key, sizeof key);
        pick->state = S_LOADING;
        pick->again = false;
        g_busy++;
        SDL_UnlockMutex(g_mu);
        int w = 0, h = 0;
        Uint64 t0 = SDL_GetTicks64();
        uint8_t *px = g_fn(key, g_user, &w, &h);
        SDL_LockMutex(g_mu);
        if (SDL_GetTicks64() - t0 > 100) g_st_slow++;
        g_busy--;
        SDL_CondBroadcast(g_cv);   /* mc_art_pause may be waiting for us */
        if (pick->state == S_LOADING && !strcmp(pick->key, key) && !px && g_paused) {
            pick->state = S_QUEUED;   /* cut short by a pause: try again afterwards */
        } else if (pick->state == S_LOADING && !strcmp(pick->key, key) && !px && w < 0) {
            /* deferred: the app calls mc_art_refresh when it's ready (if it already did while we
             * worked, the image may be there now: try again straight away) */
            if (pick->again) { pick->state = S_QUEUED; pick->asked = ++g_ask; }
            else { pick->state = S_DONE; pick->later = true; }
            pick->again = false;
        } else if (pick->state == S_LOADING && !strcmp(pick->key, key)) {
            pick->px = px; pick->w = w; pick->h = h;
            pick->state = S_READY;
        } else {   /* cleared while we worked */
            free(px);
            if (pick->state == S_LOADING) { pick->state = S_EMPTY; pick->key[0] = 0; }
        }
    }
    SDL_UnlockMutex(g_mu);
    return 0;
}

void mc_art_init(McArtLoadFn fn, void *user, int capacity) {
    g_fn = fn; g_user = user; g_cap = capacity;
    g_slot = calloc((size_t)capacity, sizeof(Slot));
    g_mu = SDL_CreateMutex();
    g_cv = SDL_CreateCond();
    g_run = 1;
    for (int i = 0; i < g_workers; i++)
        g_th[i] = SDL_CreateThreadWithStackSize(worker, "mc_art", 256 * 1024, (void *)(intptr_t)i);
}

void mc_art_set_workers(int n) { g_workers = n < 1 ? 1 : n > MAX_WORKERS ? MAX_WORKERS : n; }

void mc_art_idle(McArtIdleFn fn, void *user) {
    if (!g_mu) return;
    SDL_LockMutex(g_mu);
    g_idle = fn; g_idle_user = user;
    g_idle_more = fn != NULL;
    SDL_CondBroadcast(g_cv);
    SDL_UnlockMutex(g_mu);
}

void mc_art_shutdown(void) {
    if (!g_th[0]) return;
    SDL_LockMutex(g_mu);
    g_run = 0;
    SDL_CondBroadcast(g_cv);
    SDL_UnlockMutex(g_mu);
    for (int i = 0; i < MAX_WORKERS; i++) { if (g_th[i]) SDL_WaitThread(g_th[i], NULL); g_th[i] = NULL; }
    for (int i = 0; i < g_cap; i++) { free(g_slot[i].px); if (g_slot[i].img) as_image_free(g_slot[i].img); }
    for (int i = 0; i < g_pool_n; i++) as_image_free(g_pool[i].img);
    g_pool_n = 0;
    free(g_slot);
    g_slot = NULL;
    SDL_DestroyCond(g_cv);
    SDL_DestroyMutex(g_mu);
}

static void release(Slot *s) {
    free(s->px);
    if (s->img) pool_put(s->img, s->w, s->h, s->used);
    memset(s, 0, sizeof *s);
}

static Slot *lookup(const char *key, bool create) {
    Slot *victim = NULL;
    uint32_t h = mc_hash(key);
    for (int i = 0; i < g_cap; i++) {
        Slot *s = &g_slot[i];
        if (s->state != S_EMPTY && s->hash == h && !strcmp(s->key, key)) return s;
        if (!create || s->state == S_LOADING) continue;
        if (s->state == S_EMPTY) { if (!victim || victim->state != S_EMPTY) victim = s; }
        else if (!victim || (victim->state != S_EMPTY && s->used < victim->used)) victim = s;
    }
    if (!create || !victim) return NULL;
    if (victim->state != S_EMPTY && victim->used + 2 >= g_frame) return NULL;   /* everything is on screen */
    if (victim->state != S_EMPTY) g_st_evict++;
    g_st_new++;
    release(victim);
    snprintf(victim->key, sizeof victim->key, "%s", key);
    victim->hash = h;
    victim->state = S_QUEUED;
    victim->later = false;
    return victim;
}

#define FADE_FRAMES 10   /* about 170 ms at 60 fps */

const AsImage *mc_art_get_fade(const char *key, float *fade_in) {
    if (fade_in) *fade_in = 0;
    if (!g_slot || !key || !key[0]) return NULL;
    SDL_LockMutex(g_mu);
    Slot *s = lookup(key, true);
    const AsImage *img = NULL;
    if (s) {
        s->used = g_frame;
        if (s->state == S_QUEUED) { s->asked = ++g_ask; SDL_CondBroadcast(g_cv); }
        img = s->img;
        if (img && fade_in && g_frame - s->shown < FADE_FRAMES)
            *fade_in = 1.f - (float)(g_frame - s->shown) / FADE_FRAMES;
    }
    SDL_UnlockMutex(g_mu);
    return img;
}

const AsImage *mc_art_get(const char *key) { return mc_art_get_fade(key, NULL); }

bool mc_art_missing(const char *key) {
    if (!g_slot) return true;
    SDL_LockMutex(g_mu);
    Slot *s = lookup(key, false);
    bool m = s && s->state == S_DONE && !s->img && !s->later;
    SDL_UnlockMutex(g_mu);
    return m;
}

void mc_art_pump(void) {
    if (!g_slot) return;
    g_frame++;
    SDL_LockMutex(g_mu);
    int uploads = 0;
    for (int i = 0; i < g_cap && uploads < 3; i++) {   /* a few per frame keeps scrolling smooth */
        Slot *s = &g_slot[i];
        if (s->state != S_READY) continue;
        if (s->px && s->w > 0 && s->h > 0) {
            s->img = pool_take(s->px, s->w, s->h);
            if (!s->img) s->img = as_image_rgba(s->px, s->w, s->h);
            s->shown = g_frame;
            uploads++;
            g_st_upload++;
        }
        free(s->px);
        s->px = NULL;
        s->state = S_DONE;
    }
    SDL_UnlockMutex(g_mu);
}

void mc_art_pause(bool p) {
    if (!g_mu) return;
    SDL_LockMutex(g_mu);
    g_paused = p;
    SDL_CondBroadcast(g_cv);
    /* pausing hands the worker's resources back (Cutscene's decoder): wait for the load in hand */
    for (int i = 0; p && g_busy && i < 40; i++) SDL_CondWaitTimeout(g_cv, g_mu, 50);
    SDL_UnlockMutex(g_mu);
}

bool mc_art_paused(void) { return g_paused; }

bool mc_art_put(const char *key, const uint8_t *px, int w, int h) {
    if (!g_slot || !key || !px || w <= 0 || h <= 0) return false;
    SDL_LockMutex(g_mu);
    Slot *s = lookup(key, false);
    bool took = false;
    if (s && (s->state == S_QUEUED || (s->state == S_DONE && !s->img))) {
        uint8_t *copy = malloc((size_t)w * h * 4);
        if (copy) {
            memcpy(copy, px, (size_t)w * h * 4);
            s->px = copy; s->w = w; s->h = h;
            s->state = S_READY;
            s->later = false;
            took = true;
        }
    } else if (s && s->state == S_LOADING) s->again = true;   /* the loader will look again */
    SDL_UnlockMutex(g_mu);
    return took;
}

bool mc_art_on_screen(const char *key) {
    if (!g_slot || !key) return false;
    SDL_LockMutex(g_mu);
    Slot *s = lookup(key, false);
    bool on = s && s->used + 2 >= g_frame;
    SDL_UnlockMutex(g_mu);
    return on;
}

void mc_art_refresh(const char *key) {
    if (!g_slot || !key) return;
    SDL_LockMutex(g_mu);
    Slot *s = lookup(key, false);
    if (s && s->state == S_DONE && !s->img) {
        s->state = S_QUEUED;
        s->later = false;
        s->asked = ++g_ask;
        SDL_CondBroadcast(g_cv);
    } else if (s && s->state == S_LOADING) s->again = true;
    SDL_UnlockMutex(g_mu);
}

void mc_art_clear(void) {
    if (!g_slot) return;
    SDL_LockMutex(g_mu);
    for (int i = 0; i < g_cap; i++) if (g_slot[i].state != S_LOADING) release(&g_slot[i]);
        else g_slot[i].key[0] = 0;   /* the worker drops its result */
    SDL_UnlockMutex(g_mu);
}

void mc_art_stats(unsigned *requested, unsigned *evicted, unsigned *uploaded, unsigned *slow) {
    if (!g_mu) { *requested = *evicted = *uploaded = *slow = 0; return; }
    SDL_LockMutex(g_mu);
    *requested = g_st_new; *evicted = g_st_evict; *uploaded = g_st_upload; *slow = g_st_slow;
    SDL_UnlockMutex(g_mu);
}
