/* media-common - shared pieces for the Astro media apps (Mixtape, the music player, and Cutscene, the
 * video player). Everything here is plain C11 on top of Astro and SDL2, and builds for the Vita
 * and for the desktop.
 *
 *   files      paths, directory listing, natural sort, small file helpers
 *   conf       a key = value settings file
 *   tags       ID3v1/v2, FLAC / Vorbis comments and MP4 (iTunes) metadata, embedded cover art
 *   art        an async image cache: a worker decodes, the main thread uploads (LRU)
 *   browser    the Folders view: a touch + button file browser built from Astro rows
 *   menu       an options sheet (a short list of actions)
 *   viewpick   the "Library or Folders?" chooser, shared by first run and Settings
 *   shot       desktop screenshot / scripted-input harness for design review */
#pragma once
#include "astro/astro.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MC_PATH 512

/* ================================================================== files */
void        mc_path_join(char *out, size_t n, const char *dir, const char *name);
const char *mc_basename(const char *p);
void        mc_dirname(const char *p, char *out, size_t n);   /* "ux0:music/a/b.mp3" -> "ux0:music/a" */
const char *mc_ext(const char *p);                            /* "mp3" (no dot), "" if none */
bool        mc_ext_in(const char *p, const char *const *exts); /* NULL-terminated, case-insensitive */
bool        mc_is_dir(const char *p);
bool        mc_exists(const char *p);
long long   mc_file_size(const char *p);
long long   mc_file_mtime(const char *p);
bool        mc_file_info(const char *p, long long *size, long long *mtime);   /* both from one stat */
bool        mc_mkdirs(const char *p);
int         mc_natcmp(const char *a, const char *b);          /* natural order, case-insensitive */
int         mc_strcasecmp(const char *a, const char *b);
/* Whole file into a NUL-terminated buffer (free()). max = 0: no limit. */
char       *mc_read_file(const char *p, size_t *len, size_t max);
bool        mc_write_file(const char *p, const void *d, size_t n);   /* via a temp file + rename */
uint32_t    mc_hash(const char *s);                           /* FNV-1a */
/* Title from a file name: drops the extension and a leading "01 - " / "01. " track number,
 * turns '_' into spaces. */
void        mc_pretty_name(const char *file, char *out, size_t n, bool strip_number);
/* Device roots that exist (ux0:, uma0:, imc0:, xmc0:, grw0: on the Vita; "/" on desktop). */
int         mc_roots(char out[][16], int max);
bool        mc_is_root(const char *p);
/* Call at the start of a worker thread: on the Vita it drops below the UI thread's priority and
 * moves to the third CPU core, so decoding art or scanning never stalls a frame. */
void        mc_thread_background(void);
void        mc_thread_background_on(int n);   /* n = 0: the background core; 1: the core beside audio */
/* Where the app keeps its data: ux0:data/<App> on the Vita, $<APP>_DATA or ./data on desktop. */
void        mc_set_data_dir(const char *app);
const char *mc_data_dir(void);
void        mc_data_path(char *out, size_t n, const char *name);

typedef struct McEntry { char *name; bool dir; long long size, mtime; } McEntry;
typedef struct McDir { McEntry *e; int n; } McDir;
/* Folders first, then files, each in natural order. exts filters files (NULL = all files);
 * dirs_only lists folders only. Dot-files and the Vita's own system folders are skipped. */
bool mc_dir_read(const char *path, McDir *d, const char *const *exts, bool dirs_only);
void mc_dir_free(McDir *d);

/* ================================================================== conf */
void        mc_conf_load(const char *path);
bool        mc_conf_save(void);
int         mc_conf_int(const char *key, int def);
const char *mc_conf_str(const char *key, const char *def);
void        mc_conf_set_int(const char *key, int v);
void        mc_conf_set_str(const char *key, const char *v);

/* ================================================================== tags */
typedef struct McTags {
    char title[192], artist[160], album[192], albumartist[160], genre[64];
    int track, disc, year;
    int duration_ms;          /* only when the container says so cheaply (MP4); else 0 */
    /* Embedded cover art: where the encoded image sits in the file (0 = none). Read it with
     * mc_tags_art(), so a library scan never holds image bytes in memory. */
    long long art_off;
    int art_len;
} McTags;
/* Reads whatever tags the file carries (by content, not extension). false = none found. */
bool     mc_tags_read(const char *path, McTags *t);
/* The embedded image bytes (malloc'd) or NULL. */
uint8_t *mc_tags_art(const char *path, long long off, int len);

/* ================================================================== art cache
 * Images are requested by key every frame they are on screen; a worker thread runs the app's
 * loader (decode + resize + round corners, all on the CPU) and the main thread uploads the
 * result in mc_art_pump(). Least recently drawn images are freed past `capacity`. The most
 * recently requested key loads first, so whatever is on screen now wins. */
typedef uint8_t *(*McArtLoadFn)(const char *key, void *user, int *w, int *h);
/* A loader that can't produce the image yet (it's being made elsewhere) returns NULL with
 * *w = -1: the key shows its placeholder, isn't counted missing, and loads again after
 * mc_art_refresh(key). */
void           mc_art_set_workers(int n);      /* before init: loader threads (default 1, max 2);
                                                * more than one only if the loader is thread-safe */
void           mc_art_init(McArtLoadFn fn, void *user, int capacity);
void           mc_art_shutdown(void);
const AsImage *mc_art_get(const char *key);   /* NULL while loading or when there is no art */
/* mc_art_get, plus how much of its fade-in is left (1 = just arrived, 0 = settled): pass it to
 * AsArt.fade_in so art eases in over its placeholder instead of popping. */
const AsImage *mc_art_get_fade(const char *key, float *fade_in);
bool           mc_art_missing(const char *key);   /* the loader ran and found nothing */
bool           mc_art_on_screen(const char *key); /* asked for in the last couple of frames */
void           mc_art_pump(void);              /* once per frame, main thread */
void           mc_art_pause(bool paused);      /* hold the worker (e.g. while a video plays);
                                                * pausing waits for a load in progress to end */
bool           mc_art_paused(void);            /* for loaders: give up early, the result is retried */
void           mc_art_refresh(const char *key);   /* load a deferred (or missing) key again */
/* Hands over pixels made elsewhere for a key that's waiting (deferred or queued): it shows on
 * the next pump without a load. px is copied; false if the key isn't waiting. */
bool           mc_art_put(const char *key, const uint8_t *px, int w, int h);
/* Background work for when nothing on screen is waiting (e.g. filling a disk cache): one
 * worker at a time calls fn, one unit per call, while idle; it returns false once there's nothing left.
 * Call again (with the same fn) when there's new work. */
typedef bool (*McArtIdleFn)(void *user);
void           mc_art_idle(McArtIdleFn fn, void *user);
/* counts since start: covers asked for (not in memory), dropped for room, made into textures,
 * and loads that took over 0.1 s (for diagnosing) */
void           mc_art_stats(unsigned *requested, unsigned *evicted, unsigned *uploaded, unsigned *slow);
void           mc_art_clear(void);             /* drop everything (after a rescan) */

/* ================================================================== screen chrome */
/* Top bar for a pushed screen: ○ glyph + where back goes, the title, the status on the right.
 * Tapping the back affordance presses back. */
void mc_back_bar(const char *back_to, const char *title);
/* A soft fade of the ground behind floating chrome at the bottom of the screen (mini player). */
void mc_floor_fade(float y);

/* ================================================================== browser (Folders view) */
typedef struct McBrowser McBrowser;
/* Called for each file row: fill a second line (detail), a right-hand value and an icon. */
typedef void (*McRowFn)(McBrowser *b, const char *path, const McEntry *e, char *detail, size_t dn,
                        char *value, size_t vn, AsIcon *icon, bool *selected, void *user);
struct McBrowser {
    char cwd[MC_PATH];
    char top[MC_PATH];          /* "home" folder; ○ at the device list leaves the browser */
    McDir dir;
    bool at_roots;              /* listing the device roots (ux0:, uma0: ...) */
    char roots[8][16];
    int nroots;
    AsList list;
    float scroll_target;
    const char *const *exts;
    bool dirs_only;             /* folder picker */
    bool hide_ext;              /* show file names without their extension */
    AsIcon file_icon;
    McRowFn row_fn;
    void *user;
    char remember[MC_PATH];     /* re-focus this name after going up */
};
typedef enum {
    MC_BR_NONE,
    MC_BR_OPEN,       /* a file was chosen: *index is its entry */
    MC_BR_OPTIONS,    /* △ / long press on an entry (file or folder) */
    MC_BR_SECONDARY,  /* □ on an entry */
    MC_BR_LEAVE       /* back pressed at the top */
} McBrowserEvent;
void mc_browser_init(McBrowser *b, const char *top, const char *const *exts, AsIcon file_icon);
void mc_browser_go(McBrowser *b, const char *path);   /* "" = device roots */
void mc_browser_refresh(McBrowser *b);
/* Draws the list in area and handles input when active. */
McBrowserEvent mc_browser_frame(McBrowser *b, AsRect area, bool active, int *index);
/* Full path of entry i in the current folder. */
void mc_browser_path(const McBrowser *b, int i, char *out, size_t n);
/* Short "ux0: › music › Albums" for a top bar (the tail, if it doesn't fit max_w). */
void mc_browser_crumb(const McBrowser *b, char *out, size_t n, float max_w);

/* ================================================================== options sheet */
typedef struct McMenuItem { AsIcon icon; const char *label; const char *detail; bool danger; } McMenuItem;
typedef struct McMenu { bool open; int focus; float anim; char title[128]; McMenuItem items[10]; int n; } McMenu;
void mc_menu_open(McMenu *m, const char *title, const McMenuItem *items, int n);
/* Draws it (call last, over the screen) and returns the chosen item, -1 nothing, -2 cancelled.
 * While it is open it owns input. */
int  mc_menu_frame(McMenu *m);
bool mc_menu_active(const McMenu *m);

/* ================================================================== view chooser */
typedef enum { MC_VIEW_LIBRARY, MC_VIEW_FOLDERS } McView;
/* Two side-by-side cards that preview the two ways to browse. kind: 0 music (square art),
 * 1 video (wide art). Returns the tapped card or -1; `focus` is the D-pad card (-1 = none). */
int  mc_view_cards(AsId id, AsRect r, int kind, McView current, int focus);
/* Full-screen first-run chooser. Returns the choice once made, -1 while open. */
int  mc_view_first_run(int kind, const char *app_name, int *focus);

/* ================================================================== screenshot harness
 * Desktop only: MC_SHOT=out.png MC_SCRIPT="r,r,ok,wait" ./app runs the script (one token every
 * 12 frames: u d l r L R ok back tri sq start select wait), lets the screen settle, writes the
 * PNG and quits. A no-op on the Vita. */
void mc_shot_init(void);
bool mc_shot_tick(void);   /* call once per frame after drawing, before as_frame_end; false = quit */
bool mc_shot_active(void);
