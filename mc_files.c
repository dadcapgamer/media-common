/* Files, paths, directory listing and the settings file. */
#include "mc.h"
#ifdef __psp__
#include <pspthreadman.h>
#include <pspsdk.h>
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __vita__
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------------ paths */
void mc_path_join(char *out, size_t n, const char *dir, const char *name) {
    size_t l = strlen(dir);
    if (l == 0) snprintf(out, n, "%s", name);
    else if (dir[l - 1] == '/' || dir[l - 1] == ':') snprintf(out, n, "%s%s", dir, name);
    else snprintf(out, n, "%s/%s", dir, name);
}

const char *mc_basename(const char *p) {
    const char *s = strrchr(p, '/');
    if (s) return s + 1;
    s = strrchr(p, ':');
    return s ? s + 1 : p;
}

void mc_dirname(const char *p, char *out, size_t n) {
    snprintf(out, n, "%s", p);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;   /* trailing slashes */
    char *s = strrchr(out, '/');
    if (s) {
        if (s > out && s[-1] == ':') s[0] = 0;          /* "ux0:/x" -> "ux0:" */
        else if (s == out) s[1] = 0;                    /* "/x" -> "/" */
        else *s = 0;
    } else {
        char *c = strrchr(out, ':');
        if (c) c[1] = 0;
        else out[0] = 0;
    }
}

const char *mc_ext(const char *p) {
    const char *b = mc_basename(p), *d = strrchr(b, '.');
    return d && d != b ? d + 1 : "";
}

int mc_strcasecmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}

bool mc_ext_in(const char *p, const char *const *exts) {
    if (!exts) return true;
    const char *e = mc_ext(p);
    for (; *exts; exts++) if (!mc_strcasecmp(e, *exts)) return true;
    return false;
}

bool mc_is_root(const char *p) {
    size_t l = strlen(p);
    if (!strcmp(p, "/")) return true;
    return l > 0 && (p[l - 1] == ':' || (l > 1 && p[l - 1] == '/' && p[l - 2] == ':'));
}

#ifdef __vita__
static long long dt_num(const SceDateTime *t) {   /* yyyymmddhhmmss: orders like time */
    return (((((long long)t->year * 100 + t->month) * 100 + t->day) * 100 + t->hour) * 100 + t->minute) * 100 + t->second;
}
bool mc_is_dir(const char *p) { SceIoStat s; return sceIoGetstat(p, &s) >= 0 && SCE_S_ISDIR(s.st_mode); }
bool mc_exists(const char *p) { SceIoStat s; return sceIoGetstat(p, &s) >= 0; }
long long mc_file_size(const char *p) { SceIoStat s; return sceIoGetstat(p, &s) >= 0 ? (long long)s.st_size : -1; }
long long mc_file_mtime(const char *p) { SceIoStat s; return sceIoGetstat(p, &s) >= 0 ? dt_num(&s.st_mtime) : 0; }
bool mc_file_info(const char *p, long long *size, long long *mtime) {
    SceIoStat s;
    if (sceIoGetstat(p, &s) < 0) { *size = -1; *mtime = 0; return false; }
    *size = (long long)s.st_size; *mtime = dt_num(&s.st_mtime);
    return true;
}
static bool mk(const char *p) { return sceIoMkdir(p, 0777) >= 0 || mc_is_dir(p); }
static bool mv(const char *a, const char *b) { sceIoRemove(b); return sceIoRename(a, b) >= 0; }
#else
bool mc_is_dir(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISDIR(s.st_mode); }
bool mc_exists(const char *p) { struct stat s; return stat(p, &s) == 0; }
long long mc_file_size(const char *p) { struct stat s; return stat(p, &s) == 0 ? (long long)s.st_size : -1; }
long long mc_file_mtime(const char *p) { struct stat s; return stat(p, &s) == 0 ? (long long)s.st_mtime : 0; }
bool mc_file_info(const char *p, long long *size, long long *mtime) {
    struct stat s;
    if (stat(p, &s) != 0) { *size = -1; *mtime = 0; return false; }
    *size = (long long)s.st_size; *mtime = (long long)s.st_mtime;
    return true;
}
static bool mk(const char *p) { return mkdir(p, 0777) == 0 || mc_is_dir(p); }
static bool mv(const char *a, const char *b) { return rename(a, b) == 0; }
#endif

bool mc_mkdirs(const char *p) {
    char b[MC_PATH];
    snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++) {
        if (*s != '/') continue;
        if (s[-1] == ':') continue;
        *s = 0;
        mk(b);
        *s = '/';
    }
    return mk(b);
}

#ifdef __vita__
/* One sceIo call per file: newlib's buffered stdio moves data through the card ~1 KB at a time,
 * several times slower for the 100 KB cache files the apps read and write. */
char *mc_read_file(const char *p, size_t *len, size_t max) {
    SceUID fd = sceIoOpen(p, SCE_O_RDONLY, 0);
    if (fd < 0) return NULL;
    SceOff n = sceIoLseek(fd, 0, SCE_SEEK_END);
    char *b = NULL;
    if (n >= 0 && !(max && (size_t)n > max) && sceIoLseek(fd, 0, SCE_SEEK_SET) == 0 && (b = malloc((size_t)n + 1))) {
        size_t got = 0;
        while (got < (size_t)n) { int r = sceIoRead(fd, b + got, (SceSize)((size_t)n - got)); if (r <= 0) break; got += (size_t)r; }
        if (got != (size_t)n) { free(b); b = NULL; }
    }
    sceIoClose(fd);
    if (b) { b[n] = 0; if (len) *len = (size_t)n; }
    return b;
}

bool mc_write_file(const char *p, const void *d, size_t n) {
    char tmp[MC_PATH + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    SceUID fd = sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd < 0) return false;
    size_t put = 0;
    while (put < n) { int r = sceIoWrite(fd, (const char *)d + put, (SceSize)(n - put)); if (r <= 0) break; put += (size_t)r; }
    bool ok = sceIoClose(fd) >= 0 && put == n;
    return ok && mv(tmp, p);
}
#else
char *mc_read_file(const char *p, size_t *len, size_t max) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || (max && (size_t)n > max)) { fclose(f); return NULL; }
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; if (len) *len = (size_t)n; }
    return b;
}

bool mc_write_file(const char *p, const void *d, size_t n) {
    char tmp[MC_PATH + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    return ok && mv(tmp, p);
}
#endif

uint32_t mc_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return h;
}

/* Natural order: runs of digits compare by value, everything else case-insensitively. */
int mc_natcmp(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            const char *ea = a, *eb = b;
            while (isdigit((unsigned char)*ea)) ea++;
            while (isdigit((unsigned char)*eb)) eb++;
            if (ea - a != eb - b) return (int)(ea - a) - (int)(eb - b);
            for (; a < ea; a++, b++) if (*a != *b) return *a - *b;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

void mc_pretty_name(const char *file, char *out, size_t n, bool strip_number) {
    char b[MC_PATH];
    snprintf(b, sizeof b, "%s", mc_basename(file));
    char *dot = strrchr(b, '.');
    if (dot && dot != b) *dot = 0;
    char *s = b;
    if (strip_number) {   /* "01 - Title", "01. Title", "1-03 Title", "A1 Title" stay readable */
        char *p = s;
        while (isdigit((unsigned char)*p)) p++;
        if (*p == '-' && isdigit((unsigned char)p[1])) { p++; while (isdigit((unsigned char)*p)) p++; }
        if (p > s && p - s <= 4) {
            char *q = p;
            while (*q == ' ' || *q == '.' || *q == '-' || *q == '_') q++;
            if (q > p && *q) s = q;
        }
    }
    for (char *p = s; *p; p++) if (*p == '_') *p = ' ';
    snprintf(out, n, "%s", s);
}

/* ------------------------------------------------------------------ roots + data dir */
int mc_roots(char out[][16], int max) {
#ifdef __vita__
    static const char *const R[] = { "ux0:", "uma0:", "imc0:", "xmc0:", "grw0:", "ur0:" };
    int n = 0;
    for (size_t i = 0; i < AS_LEN(R) && n < max; i++) {
        SceUID d = sceIoDopen(R[i]);
        if (d < 0) continue;
        sceIoDclose(d);
        snprintf(out[n++], 16, "%s", R[i]);
    }
    return n;
#elif defined(__psp__)
    static const char *const R[] = { "ms0:", "ef0:" };   /* Memory Stick; PSP Go internal storage */
    int n = 0;
    for (size_t i = 0; i < AS_LEN(R) && n < max; i++) if (mc_is_dir(R[i])) snprintf(out[n++], 16, "%s", R[i]);
    return n;
#else
    if (max < 1) return 0;
    snprintf(out[0], 16, "/");
    return 1;
#endif
}

void mc_thread_background(void) { mc_thread_background_on(0); }

void mc_thread_background_on(int n) {
#ifdef __vita__
    SceUID me = sceKernelGetThreadId();
    sceKernelChangeThreadPriority(me, 0x10000100 + 32);   /* default is 0x10000100; bigger = lower */
    /* core 2: core 0 draws the interface, core 1 is the audio's (a worker there, even at a lower
     * priority, held up Mixtape's decoder until the music ran dry while covers loaded) */
    (void)n;
    sceKernelChangeThreadCpuAffinityMask(me, SCE_KERNEL_CPU_MASK_USER_2);
#elif defined(__psp__)
    /* One core, and the PSP never time-slices threads of equal priority: a worker at the UI's
     * priority would hold the CPU through a whole decode. Below it, the worker gets the time the
     * UI leaves while it waits for the GPU and vsync. (Bigger number = lower priority.) */
    (void)n;
    sceKernelChangeThreadPriority(0, sceKernelGetThreadCurrentPriority() + 8);
    pspSdkDisableFPUExceptions();   /* per thread: the FPU traps would kill the app (as_app.c) */
#else
    (void)n;
#endif
}

static char g_data[MC_PATH];
void mc_set_data_dir(const char *app) {
#ifdef __vita__
    snprintf(g_data, sizeof g_data, "ux0:data/%s", app);
#else
    char env[64];
    snprintf(env, sizeof env, "%s_DATA", app);
    for (char *p = env; *p; p++) *p = (char)toupper((unsigned char)*p);
    const char *e = getenv(env);
    snprintf(g_data, sizeof g_data, "%s", e ? e : "data");
#endif
    mc_mkdirs(g_data);
}
const char *mc_data_dir(void) { return g_data; }
void mc_data_path(char *out, size_t n, const char *name) { mc_path_join(out, n, g_data, name); }

/* ------------------------------------------------------------------ directory listing */
static bool skip_name(const char *dir, const char *name, bool is_dir) {
    if (name[0] == '.') return true;
    if (!is_dir) return false;
    if (!strncmp(name, "sce_", 4) || !strcmp(name, "$RECYCLE.BIN") || !strcmp(name, "System Volume Information"))
        return true;
    if (mc_is_root(dir)) {   /* the Vita's own folders at the top of a memory card */
        static const char *const SYS[] = { "app", "appmeta", "cache", "license", "patch", "savedata", "user",
                                           "vsh", "mms", "tm0", "ud0", "LOST.DIR", NULL };
        for (const char *const *s = SYS; *s; s++) if (!mc_strcasecmp(name, *s)) return true;
    }
    return false;
}

static int entry_cmp(const void *a, const void *b) {
    const McEntry *x = a, *y = b;
    if (x->dir != y->dir) return x->dir ? -1 : 1;
    return mc_natcmp(x->name, y->name);
}

static void push(McDir *d, int *cap, const char *name, bool dir, long long size, long long mtime) {
    if (d->n == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        McEntry *e = realloc(d->e, sizeof(McEntry) * (size_t)*cap);
        if (!e) return;
        d->e = e;
    }
    McEntry *e = &d->e[d->n];
    e->name = strdup(name);
    if (!e->name) return;
    e->dir = dir; e->size = size; e->mtime = mtime;
    d->n++;
}

bool mc_dir_read(const char *path, McDir *d, const char *const *exts, bool dirs_only) {
    memset(d, 0, sizeof *d);
    int cap = 0;
#ifdef __vita__
    SceUID h = sceIoDopen(path);
    if (h < 0) return false;
    SceIoDirent de;
    memset(&de, 0, sizeof de);
    while (sceIoDread(h, &de) > 0) {
        bool dir = SCE_S_ISDIR(de.d_stat.st_mode);
        if (!skip_name(path, de.d_name, dir) && (dir || (!dirs_only && mc_ext_in(de.d_name, exts))))
            push(d, &cap, de.d_name, dir, (long long)de.d_stat.st_size, dt_num(&de.d_stat.st_mtime));
        memset(&de, 0, sizeof de);
    }
    sceIoDclose(h);
#else
    DIR *h = opendir(path);
    if (!h) return false;
    struct dirent *de;
    while ((de = readdir(h))) {
        char full[MC_PATH];
        mc_path_join(full, sizeof full, path, de->d_name);
        struct stat s;
        if (stat(full, &s) != 0) continue;
        bool dir = S_ISDIR(s.st_mode);
        if (!skip_name(path, de->d_name, dir) && (dir || (!dirs_only && mc_ext_in(de->d_name, exts))))
            push(d, &cap, de->d_name, dir, (long long)s.st_size, (long long)s.st_mtime);
    }
    closedir(h);
#endif
    if (d->n > 1) qsort(d->e, (size_t)d->n, sizeof(McEntry), entry_cmp);
    return true;
}

void mc_dir_free(McDir *d) {
    for (int i = 0; i < d->n; i++) free(d->e[i].name);
    free(d->e);
    memset(d, 0, sizeof *d);
}

/* ------------------------------------------------------------------ conf (key = value) */
typedef struct { char key[48]; char val[MC_PATH]; } KV;
static KV g_kv[96];
static int g_nkv;
static char g_conf_path[MC_PATH];

void mc_conf_load(const char *path) {
    snprintf(g_conf_path, sizeof g_conf_path, "%s", path);
    g_nkv = 0;
    char *b = mc_read_file(path, NULL, 64 * 1024);
    if (!b) return;
    for (char *line = strtok(b, "\n"); line; line = strtok(NULL, "\n")) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ') k++;
        for (char *e = eq - 1; e >= k && (*e == ' ' || *e == '\r'); e--) *e = 0;
        while (*v == ' ') v++;
        size_t vl = strlen(v);
        while (vl && (v[vl - 1] == '\r' || v[vl - 1] == ' ')) v[--vl] = 0;
        mc_conf_set_str(k, v);
    }
    free(b);
}

bool mc_conf_save(void) {
    if (!g_conf_path[0]) return false;
    size_t cap = (size_t)g_nkv * (48 + MC_PATH + 4) + 1, n = 0;
    char *b = malloc(cap);
    if (!b) return false;
    for (int i = 0; i < g_nkv; i++) n += (size_t)snprintf(b + n, cap - n, "%s = %s\n", g_kv[i].key, g_kv[i].val);
    bool ok = mc_write_file(g_conf_path, b, n);
    free(b);
    return ok;
}

static KV *find(const char *k) {
    for (int i = 0; i < g_nkv; i++) if (!strcmp(g_kv[i].key, k)) return &g_kv[i];
    return NULL;
}
const char *mc_conf_str(const char *key, const char *def) { KV *kv = find(key); return kv ? kv->val : def; }
int mc_conf_int(const char *key, int def) { KV *kv = find(key); return kv && kv->val[0] ? atoi(kv->val) : def; }
void mc_conf_set_str(const char *key, const char *v) {
    KV *kv = find(key);
    if (!kv) {
        if (g_nkv >= (int)AS_LEN(g_kv)) return;
        kv = &g_kv[g_nkv++];
        snprintf(kv->key, sizeof kv->key, "%s", key);
    }
    snprintf(kv->val, sizeof kv->val, "%s", v ? v : "");
}
void mc_conf_set_int(const char *key, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); mc_conf_set_str(key, b); }
