/* Shared screens and chrome for the Astro media apps: the Folders browser, the options sheet, the
 * Library-or-Folders chooser, the back bar, and the screenshot harness. All drawing is Astro. */
#include "mc.h"
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TH (as_theme())

/* ------------------------------------------------------------------ chrome */
void mc_back_bar(const char *back_to, const char *title) {
    AsRect bar = as_frame_top();
    as_glyph(AS_BACK, bar.x + AS_GLYPH * 0.5f, as_cy(bar), AS_GLYPH);
    float x = bar.x + AS_GLYPH + AS_U(1);
    float bw = back_to ? ceilf(as_txt_w(AS_T_META, back_to)) : 0;
    if (back_to) as_txt_mid(AS_T_META, back_to, as_rect(x, bar.y, bw + 1, bar.h), TH->text2, AS_AL_LEFT);
    if (as_touch_item(as_id("mc.back"), as_rect(bar.x - AS_U(1), bar.y, AS_GLYPH + AS_U(3) + bw, bar.h), 0) == AS_G_TAP)
        as_input_inject(AS_BACK);
    if (title) {
        float tx = x + bw + (back_to ? AS_U(3) : 0);
        as_txt_fit(AS_T_HEADING, title, tx, roundf(as_cy(bar) - as_txt_h(AS_T_HEADING) * 0.5f),
                   as_right(bar) - tx - AS_U(15), TH->text, AS_AL_LEFT);
    }
    as_status(as_right(bar), as_cy(bar));
}

void mc_floor_fade(float y) {
    as_fill_v(as_rect(0, y - AS_U(6), AS_SCREEN_W, AS_U(6)), 0, as_alpha(TH->bg_bottom, 0), TH->bg_bottom);
    as_fill(as_rect(0, y, AS_SCREEN_W, AS_SCREEN_H - y), 0, TH->bg_bottom);
}

/* ------------------------------------------------------------------ browser */
void mc_browser_init(McBrowser *b, const char *top, const char *const *exts, AsIcon file_icon) {
    memset(b, 0, sizeof *b);
    snprintf(b->top, sizeof b->top, "%s", top ? top : "");
    b->exts = exts;
    b->file_icon = file_icon ? file_icon : as_icon_folder;
}

static void load(McBrowser *b) {
    mc_dir_free(&b->dir);
    b->at_roots = !b->cwd[0];
    if (b->at_roots) {
        b->nroots = mc_roots(b->roots, 8);
        as_list_set(&b->list, b->nroots, 0);
    } else {
        if (!mc_dir_read(b->cwd, &b->dir, b->exts, b->dirs_only)) memset(&b->dir, 0, sizeof b->dir);
        as_list_set(&b->list, b->dir.n, 0);
    }
    int focus = 0;
    if (b->remember[0]) {   /* came up from a child: land on it */
        for (int i = 0; i < b->list.count; i++) {
            const char *n = b->at_roots ? b->roots[i] : b->dir.e[i].name;
            if (!mc_strcasecmp(n, b->remember)) { focus = i; break; }
        }
        b->remember[0] = 0;
    }
    b->list.index = focus;
    b->list.scroll = b->list.scroll_target = 0;
    as_list_focus(&b->list, focus, 7);
    b->list.scroll = b->list.scroll_target;
}

void mc_browser_go(McBrowser *b, const char *path) {
    char tmp[MC_PATH];
    snprintf(tmp, sizeof tmp, "%s", path ? path : "");
    memcpy(b->cwd, tmp, sizeof b->cwd);
    load(b);
}

void mc_browser_refresh(McBrowser *b) {
    int keep = b->list.index;
    float sc = b->list.scroll_target;
    load(b);
    b->list.index = AS_CLAMP(keep, 0, AS_MAX(0, b->list.count - 1));
    b->list.scroll = b->list.scroll_target = sc;
}

void mc_browser_path(const McBrowser *b, int i, char *out, size_t n) {
    if (b->at_roots) snprintf(out, n, "%s", i >= 0 && i < b->nroots ? b->roots[i] : "");
    else if (i >= 0 && i < b->dir.n) mc_path_join(out, n, b->cwd, b->dir.e[i].name);
    else snprintf(out, n, "%s", b->cwd);
}

void mc_browser_crumb(const McBrowser *b, char *out, size_t n, float max_w) {
    if (b->at_roots) { snprintf(out, n, "Memory cards"); return; }
    /* "ux0: › music › Albums" with the separator in UTF-8; drop leading parts until it fits */
    char parts[24][128];
    int np = 0;
    const char *p = b->cwd;
    const char *colon = strchr(p, ':');
    if (colon) { snprintf(parts[np++], 128, "%.*s", (int)(colon - p + 1), p); p = colon + 1; }
    else if (*p == '/') { snprintf(parts[np++], 128, "/"); }
    while (*p && np < 24) {
        while (*p == '/') p++;
        const char *e = strchr(p, '/');
        int l = e ? (int)(e - p) : (int)strlen(p);
        if (l > 0) snprintf(parts[np++], 128, "%.*s", l, p);
        p += l;
    }
    for (int start = 0; start < np; start++) {
        size_t k = 0;
        out[0] = 0;
        if (start > 0) k += (size_t)snprintf(out + k, n - k, "\xE2\x80\xA6  \xE2\x80\xBA  ");
        for (int i = start; i < np && k < n; i++)
            k += (size_t)snprintf(out + k, n - k, "%s%s", parts[i], i + 1 < np ? "  \xE2\x80\xBA  " : "");
        if (as_txt_w(AS_T_HEADING, out) <= max_w || start == np - 1) return;
    }
}

static void up(McBrowser *b) {
    if (b->at_roots) return;
    snprintf(b->remember, sizeof b->remember, "%s", mc_is_root(b->cwd) ? b->cwd : mc_basename(b->cwd));
    if (mc_is_root(b->cwd)) { b->cwd[0] = 0; load(b); return; }
    char parent[MC_PATH];
    mc_dirname(b->cwd, parent, sizeof parent);
    mc_browser_go(b, parent);
}

static void fmt_size(long long s, char *o, size_t n) {
    if (s >= 1024LL * 1024 * 1024) snprintf(o, n, "%.1f GB", s / (1024.0 * 1024 * 1024));
    else if (s >= 1024 * 1024) snprintf(o, n, "%.1f MB", s / (1024.0 * 1024));
    else snprintf(o, n, "%lld KB", (s + 1023) / 1024);
}

McBrowserEvent mc_browser_frame(McBrowser *b, AsRect area, bool active, int *index) {
    McBrowserEvent ev = MC_BR_NONE;
    AsId id = as_id("mc.browser");
    const float rh = AS_H_ROW;
    float visible = area.h / rh;
    AsList *l = &b->list;
    static bool was_touch;
    bool touch = as_touch_mode();
    if (active) {
        /* coming back from touch: if the focus scrolled away, pick it up where the eye is */
        if (was_touch && !touch && l->count) {
            int first = (int)ceilf(l->scroll), last = (int)floorf(l->scroll + visible) - 1;
            if (l->index < first || l->index > last) l->index = AS_CLAMP(first, 0, l->count - 1);
        }
        if (as_nav(AS_UP) || as_nav(AS_DOWN)) as_list_nav(l, false, visible);
        if (as_nav(AS_L)) as_list_focus(l, l->index - (int)visible + 1, visible);
        if (as_nav(AS_R)) as_list_focus(l, l->index + (int)visible - 1, visible);
    }
    was_touch = touch;
    float max = AS_MAX(0.f, l->count - visible);
    l->scroll = as_touch_scroll(id, area, false, &l->scroll_target, rh, max);

    int act = -1;   /* activated row */
    if (l->count == 0) {
        if (b->at_roots) as_empty(area, as_icon_folder, "No memory card found", "Insert a memory card and try again.", AS_NO_BTN, NULL);
        else as_empty(area, as_icon_folder, "Nothing to play here",
                      b->dirs_only ? "This folder has no folders inside." : "This folder has no files this app can play.",
                      AS_BACK, "Go up");
    } else {
        as_clip_push(as_rect(0, area.y - AS_HALF, AS_SCREEN_W, area.h + AS_HALF * 2));
        int first = AS_MAX(0, (int)floorf(l->scroll)), last = AS_MIN(l->count - 1, (int)ceilf(l->scroll + visible));
        for (int pass = 0; pass < 2; pass++)
            for (int i = first; i <= last; i++) {
                bool f = active && i == l->index;
                if ((pass == 1) != f) continue;
                AsRect r = as_rect(area.x - AS_U(2), roundf(area.y + (i - l->scroll) * rh), area.w + AS_U(4), rh);
                AsRowSpec row = { 0 };
                char detail[160] = "", value[64] = "", name[MC_PATH];
                if (b->at_roots) {
                    row.icon = as_icon_folder;
                    row.label = b->roots[i];
                    row.acc = AS_ACC_CHEVRON;
                } else {
                    McEntry *e = &b->dir.e[i];
                    if (e->dir) {
                        row.icon = as_icon_folder;
                        row.acc = AS_ACC_CHEVRON;
                        row.label = e->name;
                    } else {
                        AsIcon ic = b->file_icon;
                        bool sel = false;
                        snprintf(name, sizeof name, "%s", e->name);
                        if (b->hide_ext) { char *dot = strrchr(name, '.'); if (dot && dot != name) *dot = 0; }
                        char path[MC_PATH];
                        mc_path_join(path, sizeof path, b->cwd, e->name);
                        fmt_size(e->size, value, sizeof value);
                        if (b->row_fn) b->row_fn(b, path, e, detail, sizeof detail, value, sizeof value, &ic, &sel, b->user);
                        row.icon = ic;
                        row.label = name;
                        row.value = value[0] ? value : NULL;
                        row.acc = value[0] ? AS_ACC_VALUE : AS_ACC_NONE;
                        row.selected = sel;
                    }
                }
                AsGesture g = as_row(as_idx(id, i), r, &row, f);
                if (g == AS_G_TAP) { l->index = i; act = i; }
                else if (g == AS_G_LONG_PRESS) { l->index = i; ev = MC_BR_OPTIONS; }
            }
        as_clip_pop();
        as_scrollbar(as_rect(area.x, area.y, area.w + AS_U(2), area.h), l->scroll, visible, (float)l->count);
    }

    if (active && act < 0) {
        if (as_pressed(AS_CONFIRM) && l->count) act = l->index;
        else if (as_pressed(AS_BACK)) { if (b->at_roots) ev = MC_BR_LEAVE; else up(b); }
        else if (as_pressed(AS_TRIANGLE) && l->count) ev = MC_BR_OPTIONS;
        else if (as_pressed(AS_SQUARE) && l->count) ev = MC_BR_SECONDARY;
    }
    if (act >= 0) {
        if (b->at_roots) mc_browser_go(b, b->roots[act]);
        else if (b->dir.e[act].dir) { char p[MC_PATH]; mc_browser_path(b, act, p, sizeof p); mc_browser_go(b, p); }
        else ev = MC_BR_OPEN;
        as_input_consume();
    }
    if (index) *index = l->index;
    return ev;
}

/* ------------------------------------------------------------------ options sheet */
void mc_menu_open(McMenu *m, const char *title, const McMenuItem *items, int n) {
    m->open = true;
    m->focus = 0;
    snprintf(m->title, sizeof m->title, "%s", title ? title : "");
    m->n = AS_MIN(n, (int)AS_LEN(m->items));
    memcpy(m->items, items, sizeof(McMenuItem) * (size_t)m->n);
    as_input_consume();
}
bool mc_menu_active(const McMenu *m) { return m->open || m->anim > 0.02f; }

int mc_menu_frame(McMenu *m) {
    m->anim = as_spring(as_id("mc.menu.open"), m->open ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (m->anim <= 0.01f && !m->open) return -1;
    int chosen = -1;
    AsRowSpec rows[10];
    for (int i = 0; i < m->n; i++) {
        memset(&rows[i], 0, sizeof rows[i]);
        rows[i].icon = m->items[i].icon;
        rows[i].label = m->items[i].label;
        rows[i].detail = m->items[i].detail;
        rows[i].danger = m->items[i].danger;
    }
    if (m->open) {
        if (as_nav(AS_UP) && m->focus > 0) m->focus--;
        if (as_nav(AS_DOWN) && m->focus < m->n - 1) m->focus++;
        if (as_pressed(AS_CONFIRM)) chosen = m->focus;
        else if (as_pressed(AS_BACK) || as_pressed(AS_TRIANGLE)) chosen = -2;
    }
    as_scrim(m->anim * 0.85f);
    AsGesture outside = as_touch_block(as_id("mc.menu.scrim"), as_screen());
    if (m->open && outside == AS_G_TAP) chosen = -2;
    const float w = AS_U(60);
    float gh = as_group_h(rows, m->n);
    float h = AS_U(4) + as_txt_h(AS_T_TITLE) + AS_U(2) + gh + AS_U(4);
    AsRect r = as_rect(roundf((AS_SCREEN_W - w) * 0.5f), roundf((AS_SCREEN_H - h) * 0.5f), w, h);
    as_alpha_push(AS_CLAMP(m->anim * 1.4f, 0.f, 1.f));
    AsRect in = as_sheet(r, m->anim, true);
    as_txt_fit(AS_T_TITLE, m->title, in.x, in.y, in.w, TH->text, AS_AL_LEFT);
    AsHit hit;
    as_group(as_id("mc.menu.rows"), in.x, in.y + as_txt_h(AS_T_TITLE) + AS_U(2), in.w, rows, m->n, m->open ? m->focus : -1, &hit);
    if (m->open && hit.gesture == AS_G_TAP) { m->focus = hit.index; chosen = hit.index; }
    as_alpha_pop();
    if (chosen != -1) { m->open = false; as_input_consume(); }
    else if (m->open) as_input_consume();   /* the screen underneath gets nothing while open */
    return chosen;
}

/* ------------------------------------------------------------------ view chooser */
/* The little pictures on the cards: a wall of covers, or a list of folders. */
static void draw_library_pic(AsRect r, int kind) {
    static const uint32_t TONES[] = { 0x5D3B78, 0x2F6B70, 0x8C4D3D, 0x30518A, 0x8D6B2F, 0x546D3B, 0x8B3F63, 0x46526D };
    int cols = kind ? 2 : 3, rows = 2;
    float gap = AS_U(1);
    float aspect = kind ? 16.f / 9.f : 1.f;
    float cw = floorf(AS_MIN((r.w - gap * (cols - 1)) / cols, (r.h - gap * (rows - 1)) / rows * aspect));
    float ch = roundf(cw / aspect);
    float total_h = ch * rows + gap * (rows - 1);
    float y0 = roundf(r.y + (r.h - total_h) * 0.5f);
    float x0 = roundf(r.x + (r.w - (cw * cols + gap * (cols - 1))) * 0.5f);
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < cols; x++) {
            AsColor base = as_hex(TONES[(y * cols + x + kind * 3) % AS_LEN(TONES)]);
            AsRect c = as_rect(x0 + x * (cw + gap), y0 + y * (ch + gap), cw, ch);
            as_fill_4(c, AS_R_SM, as_mix(base, as_hex(0xFFFFFF), 0.18f), as_mix(base, as_hex(0xFFFFFF), 0.04f),
                      as_mix(base, as_hex(0x000000), 0.12f), as_mix(base, as_hex(0x000000), 0.3f));
            (kind ? as_icon_film : as_icon_music)(as_right(c) - AS_U(2), c.y + AS_U(2), 16, as_hexa(0xFFFFFF, 0.6f));
        }
}

static void draw_folders_pic(AsRect r, int kind) {
    float rh = AS_MIN(AS_U(5), floorf(r.h / 4));
    float total = rh * 4;
    float y = roundf(r.y + (r.h - total) * 0.5f);
    static const float W[] = { 0.62f, 0.48f, 0.7f, 0.54f };
    for (int i = 0; i < 4; i++) {
        AsRect row = as_rect(r.x, y + i * rh, r.w, rh);
        bool file = i >= 2;
        AsColor ink = i == 0 ? TH->accent_text : TH->text2;
        (file ? (kind ? as_icon_film : as_icon_music) : as_icon_folder)(row.x + AS_U(2), as_cy(row), 20, ink);
        as_fill(as_rect(row.x + AS_U(5), roundf(as_cy(row)) - 3, roundf((r.w - AS_U(7)) * W[i]), 6), 3, as_alpha(ink, 0.55f));
        if (i < 3) as_divider(row.x + AS_U(5), as_bottom(row), r.w - AS_U(5));
    }
}

int mc_view_cards(AsId id, AsRect r, int kind, McView current, int focus) {
    int tapped = -1;
    const float gap = AS_U(3);
    float cw = floorf((r.w - gap) * 0.5f);
    static const char *const TITLE[] = { "Library", "Folders" };
    const char *desc[2] = {
        kind ? "Posters and thumbnails, Continue Watching, and your videos grouped by folder."
             : "Album covers, artists and songs, read from the tags in your music.",
        kind ? "Your memory card as it is: folders and files, in a simple list."
             : "Your memory card as it is: folders and files, in a simple list.",
    };
    for (int i = 0; i < 2; i++) {
        AsId cid = as_idx(id, i);
        AsRect c = as_rect(r.x + i * (cw + gap), r.y, cw, r.h);
        AsGesture g = as_touch_item(cid, c, 0);
        if (g == AS_G_TAP) tapped = i;
        bool f = focus == i;
        float lift = as_focus_anim(cid, f), ring = as_spring(as_idx(cid, 7), f ? 1.f : 0.f, AS_SPRING_SNAP);
        float press = as_spring(as_idx(cid, 9), as_touch_pressed(cid) || (f && as_held(AS_CONFIRM) && !as_touch_mode()) ? 1.f : 0.f, AS_SPRING_SNAP);
        AsRect body = as_offset(c, 0, roundf(-AS_HALF * lift + 2 * press));
        as_surface(body, AS_R_LG, AS_RAISED, lift);
        AsRect in = as_inset(body, AS_U(3));
        AsRect pic = as_cut_top(&in, roundf(in.h * 0.5f));
        as_fill(pic, AS_R_MD, as_alpha(TH->well, TH->light ? 0.6f : 0.8f));
        AsRect pin = as_inset(pic, AS_U(2));
        if (i == 0) draw_library_pic(pin, kind); else draw_folders_pic(pin, kind);
        as_cut_top(&in, AS_U(2));
        bool cur = (int)current == i;
        float tw = ceilf(as_txt_w(AS_T_HEADING, TITLE[i]));
        as_txt(AS_T_HEADING, TITLE[i], in.x, in.y, cur ? TH->accent_text : TH->text, AS_AL_LEFT);
        if (cur) as_txt(AS_T_META, "In use", as_right(in), in.y + AS_HALF, TH->accent_text, AS_AL_RIGHT);
        (void)tw;
        as_txt_wrap(AS_T_CALLOUT, desc[i], in.x, in.y + as_txt_h(AS_T_HEADING) + AS_U(1), in.w, TH->text2, AS_AL_LEFT, 3);
        as_focus_ring(body, AS_R_LG, ring);
    }
    return tapped;
}

int mc_view_first_run(int kind, const char *app_name, int *focus) {
    if (as_nav(AS_LEFT)) *focus = 0;
    if (as_nav(AS_RIGHT)) *focus = 1;
    int chosen = -1;
    if (as_pressed(AS_CONFIRM)) chosen = *focus;
    as_ambient(as_hexa(0, 0));
    as_backdrop();
    AsRect bar = as_frame_top();
    as_txt_mid(AS_T_META, app_name, bar, TH->text2, AS_AL_LEFT);
    as_status(as_right(bar), as_cy(bar));
    AsRect body = as_frame_body();
    as_txt(AS_T_TITLE, "How would you like to browse?", body.x, body.y, TH->text, AS_AL_LEFT);
    as_txt(AS_T_CALLOUT, "Pick the one that suits you. You can switch any time in Settings.", body.x,
           body.y + as_txt_h(AS_T_TITLE) + AS_U(1), TH->text2, AS_AL_LEFT);
    AsRect cards = as_rect(body.x, body.y + AS_U(11), body.w, body.h - AS_U(11));
    int t = mc_view_cards(as_id("mc.first"), cards, kind, (McView)-1, *focus);
    if (t >= 0) { *focus = t; chosen = t; }
    AsHint h[] = { { AS_LEFT, AS_RIGHT, "Move" }, { AS_CONFIRM, 0, "Choose" } };
    as_hints(as_frame_hints(), h, 2);
    return chosen;
}

/* ------------------------------------------------------------------ screenshot harness */
#ifndef __vita__
static struct { const char *out; char script[512]; char *tok, *save; int frame, settle; bool on; } S;
void mc_shot_init(void) {
    S.out = getenv("MC_SHOT");
    if (!S.out) return;
    S.on = true;
    snprintf(S.script, sizeof S.script, "%s", getenv("MC_SCRIPT") ? getenv("MC_SCRIPT") : "");
    S.tok = strtok_r(S.script, ",", &S.save);   /* (_r: the app may use strtok in between) */
}
bool mc_shot_active(void) { return S.on; }
bool mc_shot_tick(void) {
    if (!S.on) return true;
    S.frame++;
    if (S.tok) {
        if (S.frame % 12 == 0) {
            static const struct { const char *t; AsButton b; } M[] = {
                { "u", AS_UP }, { "d", AS_DOWN }, { "l", AS_LEFT }, { "r", AS_RIGHT }, { "L", AS_L }, { "R", AS_R },
                { "ok", AS_CONFIRM }, { "back", AS_BACK }, { "tri", AS_TRIANGLE }, { "sq", AS_SQUARE },
                { "start", AS_START }, { "select", AS_SELECT },
            };
            for (size_t i = 0; i < AS_LEN(M); i++) if (!strcmp(S.tok, M[i].t)) as_input_inject(M[i].b);
            if (!strcmp(S.tok, "zz")) SDL_Delay(200);   /* a real-time pause (tests against something outside the app) */
            S.tok = strtok_r(NULL, ",", &S.save);
        }
        return true;
    }
    if (++S.settle < 100) return true;
    as_gfx_flush();
    printf("%s %s\n", as_screenshot(S.out) ? "wrote" : "FAILED", S.out);
    return false;
}
#else
void mc_shot_init(void) {}
bool mc_shot_active(void) { return false; }
bool mc_shot_tick(void) { return true; }
#endif
