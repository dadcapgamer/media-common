/* Renders a Astro media app's LiveArea art with Astro itself, so the icon uses the same keycap,
 * palette and type as the app:  mc_livearea <music|video> <Name> "<tagline>" <accent> <out dir>
 * Writes icon.png (128), bg.png (840 x 500) and startup.png (280 x 158) as RGBA in the top-left of
 * a screen-sized PNG each; make_livearea.sh crops and converts them to the 8-bit PNGs the Vita
 * shell requires. */
#include "astro/astro.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_kind;
static void glyph(float cx, float cy, float s, AsColor c) { (g_kind ? as_icon_film : as_icon_music)(cx, cy, s, c); }

static void keycap(AsRect r, float rad, float icon) {
    const AsTheme *t = as_theme();
    as_shadow(as_offset(r, 0, r.h * 0.06f), rad, r.h * 0.12f, 0, as_alpha(t->shadow, 0.6f));
    as_fill_v(r, rad, as_mix(t->accent, as_hex(0xFFFFFF), 0.18f), as_mix(t->accent, as_hex(0x000000), 0.08f));
    as_fill(as_rect(r.x + rad, r.y, r.w - rad * 2, 1), 0, as_hexa(0xFFFFFF, 0.45f));
    glyph(as_cx(r), as_cy(r), icon, t->on_accent);
}

static void ground(AsRect r) {
    const AsTheme *t = as_theme();
    as_fill_v(r, 0, t->bg_top, t->bg_bottom);
    as_glow(r.x + r.w * 0.5f, r.y - r.h * 0.15f, r.w * 0.75f, r.h * 0.8f, t->lamp);
    as_glow(r.x + r.w * 0.25f, r.y + r.h * 0.2f, r.w * 0.6f, r.h * 0.7f, as_alpha(t->accent, 0.16f));
}

static void shot(const char *dir, const char *name) {
    char p[1024];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    as_gfx_end_frame();
    if (!as_screenshot(p)) fprintf(stderr, "failed: %s\n", p);
    SDL_RenderPresent(as_gfx_renderer());
    as_gfx_begin_frame();
}

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "usage: mc_livearea <music|video> <Name> <tagline> <accent 0-4> <out dir>\n"); return 1; }
    g_kind = !strcmp(argv[1], "video");
    setenv("ASTRO_SHOT", "1", 1);
    AsAppConfig cfg = { .title = "livearea", .mode = AS_MODE_DUSK, .accent = atoi(argv[4]) };
    if (!as_app_init(&cfg)) return 1;
    as_frame_begin();
    const AsTheme *t = as_theme();

    /* icon: the keycap fills most of the tile, glyph centred */
    as_clear(t->bg_bottom);
    ground(as_rect(0, 0, 128, 128));
    keycap(as_rect(20, 18, 88, 88), 24, 48);
    shot(argv[5], "icon.png");

    /* bg: name and tagline on the lamp-lit ground, keycap to the right */
    as_clear(t->bg_bottom);
    ground(as_rect(0, 0, 840, 500));
    keycap(as_rect(600, 166, 168, 168), 40, 96);
    as_text(argv[2], 72, 168, 88, AS_W_SEMIBOLD, t->text, AS_AL_LEFT);
    as_text(argv[3], 76, 288, 28, AS_W_MEDIUM, t->text2, AS_AL_LEFT);
    shot(argv[5], "bg.png");

    /* startup: the gate button */
    as_clear(t->bg_bottom);
    ground(as_rect(0, 0, 280, 158));
    keycap(as_rect(32, 39, 80, 80), 20, 40);
    as_text(argv[2], 136, as_text_center_y(79, 40, AS_W_SEMIBOLD), 40, AS_W_SEMIBOLD, t->text, AS_AL_LEFT);
    shot(argv[5], "startup.png");
    as_app_shutdown();
    return 0;
}
