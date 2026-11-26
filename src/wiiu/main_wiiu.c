/* Space Destroyer - Wii U backend (SDL2 renderer, GX2-backed by wiiu-sdl2).
 * The same file builds on PC (desktop SDL2 renderer) for headless testing: `make wiiu-sdl`.
 * One window, drawn on the TV and mirrored on the GamePad (SDL's Wii U video driver does both).
 * SDL also owns ProcUI (HOME menu, exit) and reads VPAD/KPAD (joystick + touch events). */
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "game.h"
#include "audio.h"
#include "image.h"
#include "font.h"
#ifndef __WIIU__
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#endif

#ifdef __WIIU__
#include <coreinit/debug.h>
#define LOG(...) OSReport(__VA_ARGS__)
#else
#define LOG(...) fprintf(stderr, __VA_ARGS__)
#endif

static SDL_Window *win;
static SDL_Renderer *ren;
static int win_w = 1280, win_h = 720;
static float vscale;                       /* window px per stage unit */

/* ------------------------------------------------------------------ files */
static char asset_dir[256], save_dir[256], save_path[300];
void *plat_read_file(const char *name, long *size) {
    char path[400];
    snprintf(path, sizeof path, "%s%s", asset_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("missing asset %s\n", path); return NULL; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *d = malloc((size_t)n + 1);
    if (!d) { fclose(f); return NULL; }
    long got = (long)fread(d, 1, (size_t)n, f);
    fclose(f);
    d[got] = 0; *size = got;
    return d;
}
static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

static SDL_mutex *audio_mutex;
static void sd3d_audio_cb(void *ud, Uint8 *stream, int len) { (void)ud; audio_mix((int16_t *)stream, len / 4); }
void plat_audio_lock(void) { SDL_LockMutex(audio_mutex); }
void plat_audio_unlock(void) { SDL_UnlockMutex(audio_mutex); }

/* ------------------------------------------------------------------ batching (SDL_RenderGeometry) */
#define MAXQ 2048
static SDL_Vertex vbuf[MAXQ * 4];
static int ibuf[MAXQ * 6];
static int nq;
static SDL_Texture *cur_tex;
static int draw_calls;

static void flush(void) {
    if (!nq) return;
    SDL_RenderGeometry(ren, cur_tex, vbuf, nq * 4, ibuf, nq * 6);
    nq = 0; draw_calls++;
}
static SDL_Color col4(float r, float g, float b, float a) {
    SDL_Color c = { (Uint8)(fminf(fmaxf(r, 0), 1) * 255 + .5f), (Uint8)(fminf(fmaxf(g, 0), 1) * 255 + .5f),
                    (Uint8)(fminf(fmaxf(b, 0), 1) * 255 + .5f), (Uint8)(fminf(fmaxf(a, 0), 1) * 255 + .5f) };
    return c;
}
static void quad(SDL_Texture *t, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, SDL_Color c) {
    if (t != cur_tex || nq >= MAXQ) { flush(); cur_tex = t; }
    SDL_Vertex *v = &vbuf[nq * 4];
    v[0].position.x = x0; v[0].position.y = y0; v[0].tex_coord.x = u0; v[0].tex_coord.y = v0;
    v[1].position.x = x1; v[1].position.y = y0; v[1].tex_coord.x = u1; v[1].tex_coord.y = v0;
    v[2].position.x = x1; v[2].position.y = y1; v[2].tex_coord.x = u1; v[2].tex_coord.y = v1;
    v[3].position.x = x0; v[3].position.y = y1; v[3].tex_coord.x = u0; v[3].tex_coord.y = v1;
    for (int i = 0; i < 4; i++) v[i].color = c;
    nq++;
}

/* ------------------------------------------------------------------ textures (manual mip chain) */
#define MAXLVL 14
typedef struct { SDL_Texture *lv[MAXLVL]; int n, w, h; } MipTex;
static MipTex ctex[CO_COUNT], cmask[CO_COUNT], chue50;
static SDL_Texture *white_tex;
static MipTex disc_tex;

static SDL_Texture *upload(const Image *im) {
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, im->w, im->h);
    if (!t) { LOG("texture %dx%d: %s\n", im->w, im->h, SDL_GetError()); return NULL; }
    SDL_UpdateTexture(t, NULL, im->px, im->w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}
static void make_mips(MipTex *m, Image *im) {
    m->w = im->w; m->h = im->h; m->n = 0;
    Image cur = *im;
    for (;;) {
        m->lv[m->n++] = upload(&cur);
        if ((cur.w <= 2 && cur.h <= 2) || m->n == MAXLVL) break;
        Image nx; image_half(&cur, &nx);
        if (cur.px != im->px) image_free(&cur);
        cur = nx;
    }
    if (cur.px != im->px) image_free(&cur);
}
static int load_mip(MipTex *m, const char *name) {
    Image im;
    if (!image_load(name, &im)) { LOG("failed to load %s\n", name); return 0; }
    make_mips(m, &im);
    image_free(&im);
    return 1;
}
/* level for a texture drawn at s screen px per texel: keep 1..2 texels per px */
static SDL_Texture *pick(const MipTex *m, float s) {
    int l = 0;
    while (l + 1 < m->n && s * 2.0f <= 1.0f) { s *= 2.0f; l++; }
    return m->lv[l];
}

/* ------------------------------------------------------------------ loading screen */
static void loading_bar(float t) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    float w = win_w * 0.4f, h = win_h * 0.02f, x = (win_w - w) / 2, y = win_h * 0.6f;
    SDL_FRect r = { x, y, w, h };
    SDL_SetRenderDrawColor(ren, 0x30, 0x30, 0x40, 255); SDL_RenderFillRectF(ren, &r);
    r.w = w * t;
    SDL_SetRenderDrawColor(ren, 0xff, 0x8c, 0x1a, 255); SDL_RenderFillRectF(ren, &r);
    SDL_RenderPresent(ren);
    SDL_PumpEvents();
}

static int load_textures(void) {
    int total = CO_COUNT + 1;
    for (int i = 0; i < CO_COUNT; i++) {
        loading_bar((float)i / total);
        LOG("sd3d: loading %d\n", i);
        const CostumeInfo *ci = &costume_info[i];
        char name[96];
        snprintf(name, sizeof name, ci->hues ? "%s_h0.png" : "%s.png", ci->file);
        if (!load_mip(&ctex[i], name)) return 0;
        if (ci->layered) { snprintf(name, sizeof name, "%s_mask.png", ci->file); if (!load_mip(&cmask[i], name)) return 0; }
        if (ci->hues) { snprintf(name, sizeof name, "%s_h50.png", ci->file); if (!load_mip(&chue50, name)) return 0; }
    }
    uint8_t w4[4] = { 255, 255, 255, 255 };
    Image wi = { 1, 1, w4 };
    white_tex = upload(&wi);
    Image d; d.w = d.h = 128; d.px = malloc(128 * 128 * 4);
    for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) {
        float dx = x + 0.5f - 64, dy = y + 0.5f - 64, a = 64 - sqrtf(dx * dx + dy * dy) + 0.5f;
        a = a < 0 ? 0 : (a > 1 ? 1 : a);
        uint8_t *p = d.px + (y * 128 + x) * 4; p[0] = p[1] = p[2] = 255; p[3] = (uint8_t)(a * 255);
    }
    make_mips(&disc_tex, &d); image_free(&d);
    loading_bar(1);
    return 1;
}

/* ------------------------------------------------------------------ costumes */
static void stage_to_px(float sx, float sy, float *px, float *py) { *px = win_w * 0.5f + sx * vscale; *py = win_h * 0.5f - sy * vscale; }

static void draw_tex(const MipTex *m, const CostumeInfo *ci, float x, float y, float size, SDL_Color c) {
    if (!m->n || c.a == 0) return;
    float left = x + (ci->wiiu_ox - ci->rcx) * size, top = y + (ci->rcy - ci->wiiu_oy) * size;
    float px0, py0; stage_to_px(left, top, &px0, &py0);
    float s = size * vscale / ci->wiiu_scale;          /* screen px per texel */
    float w = m->w * s, h = m->h * s;
    if (!isfinite(px0) || !isfinite(py0) || !isfinite(s) || s <= 0) return;
    if (px0 > win_w || py0 > win_h || px0 + w < 0 || py0 + h < 0) return;
    quad(pick(m, s), px0, py0, px0 + w, py0 + h, 0, 0, 1, 1, c);
}
static SDL_Color hsv_col(float h, float s, float v, float a) {
    h -= floorf(h); h *= 6;
    int i = (int)h; float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r, g, b;
    switch (i) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
                 case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; break; }
    return col4(r, g, b, a);
}
static void draw_costume(int co, float x, float y, float size, float alpha, float hue) {
    const CostumeInfo *ci = &costume_info[co];
    if (ci->layered) {
        /* Scratch colour effect on the 2-colour (white + yellow) art, exact: white base tinted
           HSV(d, .09, 1) (min-saturation rule), yellow mask tinted HSV(h_yellow + d, 1, 1) */
        float d = hue / 200.0f;
        draw_tex(&ctex[co], ci, x, y, size, hue != 0 ? hsv_col(d, 0.09f, 1, alpha) : col4(1, 1, 1, alpha));
        draw_tex(&cmask[co], ci, x, y, size, hsv_col(0.15294f + d, 1, 1, alpha));
    } else if (ci->hues && hue >= 25) {
        draw_tex(&chue50, ci, x, y, size, col4(1, 1, 1, alpha));
    } else draw_tex(&ctex[co], ci, x, y, size, col4(1, 1, 1, alpha));
}

/* ------------------------------------------------------------------ monitors (Scratch style) */
static void *ttf_regular, *ttf_bold, *ttf_dejavu;
static Font f_label, f_value;
static SDL_Texture *t_label, *t_value;
static float font_scale = -1;

static SDL_Texture *upload_alpha(const Font *f) {
    Image im = { f->aw, f->ah, malloc((size_t)f->aw * f->ah * 4) };
    for (int i = 0; i < f->aw * f->ah; i++) { im.px[i * 4] = im.px[i * 4 + 1] = im.px[i * 4 + 2] = 255; im.px[i * 4 + 3] = f->atlas[i]; }
    SDL_Texture *t = upload(&im);
    free(im.px);
    return t;
}
static void ensure_fonts(float s) {
    if (fabsf(s - font_scale) < 0.01f) return;
    if (font_scale > 0) { font_free(&f_label); font_free(&f_value); SDL_DestroyTexture(t_label); SDL_DestroyTexture(t_value); }
    font_scale = s;
    font_bake(&f_label, ttf_bold, ttf_dejavu, 12 * 1.15f * s);
    font_bake(&f_value, ttf_regular, NULL, 12 * 1.15f * s);
    t_label = upload_alpha(&f_label); t_value = upload_alpha(&f_value);
}
typedef struct { SDL_Texture *t; SDL_Color c; } TextCtx;
static void text_quad(void *ud, float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1) {
    TextCtx *c = ud;
    quad(c->t, x0, y0, x1, y1, s0, t0, s1, t1, c->c);
}
static SDL_Color rgba32(uint32_t rgba) {
    SDL_Color c = { rgba >> 24 & 255, rgba >> 16 & 255, rgba >> 8 & 255, rgba & 255 };
    return c;
}
static void rrect(float x0, float y0, float x1, float y1, float rad, uint32_t rgba) {
    SDL_Color c = rgba32(rgba);
    if (rad * 2 > x1 - x0) rad = (x1 - x0) / 2;
    if (rad * 2 > y1 - y0) rad = (y1 - y0) / 2;
    float xs[4] = { x0, x0 + rad, x1 - rad, x1 }, ys[4] = { y0, y0 + rad, y1 - rad, y1 };
    float us[4] = { 0, 0.5f, 0.5f, 1 };
    SDL_Texture *dt = pick(&disc_tex, rad * 2 / 128.0f);
    for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
        if (i == 1 || j == 1) quad(white_tex, xs[i], ys[j], xs[i + 1], ys[j + 1], 0, 0, 1, 1, c);
        else quad(dt, xs[i], ys[j], xs[i + 1], ys[j + 1], us[i], us[j], us[i + 1], us[j + 1], c);
    }
}
static float mon_x_px(float x) {
    if (x < 160) return x * vscale;
    if (x > 320) return win_w - (480 - x) * vscale;
    return win_w * 0.5f + (x - 240) * vscale;
}
static float mon_y_px(float y) {
    float stage_h = 360 * vscale;
    if (win_h - stage_h < 1) return y * vscale;
    if (y < 120) return y * vscale;
    if (y > 240) return win_h - (360 - y) * vscale;
    return win_h * 0.5f + (y - 180) * vscale;
}

static int slider_drag;
static float slider_x0, slider_x1 = -1, slider_y0, slider_y1;

static void draw_monitors(void) {
    float s = vscale;
    ensure_fonts(s);
    Monitor *m = game_monitors();
    slider_x1 = -1;
    for (int i = 0; i < MON_COUNT; i++) {
        if (!m[i].visible) continue;
        float lw = font_width(&f_label, m[i].label), vw = font_width(&f_value, m[i].value);
        float pad = 3 * s, line = 12 * 1.15f * s * 1.2f, vmin = 40 * s;
        float valw = fmaxf(vmin, vw + 4 * s + 2 * s);
        float w = 2 * s + 2 * pad + 5 * s + lw + 5 * s + 5 * s + valw + 5 * s;
        float h = 2 * s + 2 * pad + line;
        int slider = i == MON_STARS;
        if (slider) h += 20 * s;
        float x = mon_x_px(m[i].x), y = mon_y_px(m[i].y);
        if (x + w > win_w) x = win_w - w;
        rrect(x, y, x + w, y + h, 4 * s, 0x00000026);
        rrect(x + s, y + s, x + w - s, y + h - s, 3 * s, 0xe6f0ffff);
        float base = y + s + pad + line * 0.5f + (f_label.ascent + f_label.descent) * 0.5f;
        TextCtx lc = { t_label, { 0x57, 0x5e, 0x75, 255 } };
        font_draw(&f_label, m[i].label, x + s + pad + 5 * s, base, text_quad, &lc);
        float vx = x + s + pad + 5 * s + lw + 10 * s;
        rrect(vx, y + s + pad, vx + valw, y + s + pad + line, 4 * s, 0xff8c1aff);
        TextCtx vc = { t_value, { 255, 255, 255, 255 } };
        font_draw(&f_value, m[i].value, vx + (valw - vw) * 0.5f, base, text_quad, &vc);
        if (slider) {
            float sy = y + s + pad + line + 10 * s;
            float sx0 = x + s + pad + 8 * s, sx1 = x + w - s - pad - 8 * s;
            rrect(sx0, sy - 2 * s, sx1, sy + 2 * s, 2 * s, 0xc6cbd6ff);
            float t = game_view()->stars_slider / 300.0f;
            rrect(sx0, sy - 2 * s, sx0 + (sx1 - sx0) * t, sy + 2 * s, 2 * s, 0x4c97ffff);
            float kx = sx0 + (sx1 - sx0) * t;
            rrect(kx - 7 * s, sy - 7 * s, kx + 7 * s, sy + 7 * s, 7 * s, 0xffffffff);
            rrect(kx - 6 * s, sy - 6 * s, kx + 6 * s, sy + 6 * s, 6 * s, 0x4c97ffff);
            slider_x0 = sx0; slider_x1 = sx1; slider_y0 = sy - 14 * s; slider_y1 = sy + 14 * s;
        }
    }
}

/* ------------------------------------------------------------------ frame */
#define DRAW_CAP 16384
static DrawItem items[DRAW_CAP];
static void render(void) {
    const GameView *v = game_view();
    SDL_SetRenderDrawColor(ren, (Uint8)(v->bg_r * 255 + .5f), (Uint8)(v->bg_g * 255 + .5f), (Uint8)(v->bg_b * 255 + .5f), 255);
    SDL_RenderClear(ren);
    vscale = fminf(win_w / 480.0f, win_h / 360.0f);
    draw_calls = 0;
    int n = game_draw_list(items, DRAW_CAP);
    for (int i = 0; i < n; i++) {
        DrawItem *d = &items[i];
        if (d->kind == DI_FILL) {
            SDL_Color c = rgba32(d->rgba); c.a = (Uint8)(fminf(fmaxf(d->alpha, 0), 1) * 255 + .5f);
            quad(white_tex, 0, 0, (float)win_w, (float)win_h, 0, 0, 1, 1, c);
        } else draw_costume(d->costume, d->x, d->y, d->size, d->alpha, d->hue);
    }
    draw_monitors();
    flush();
}

/* ------------------------------------------------------------------ records */
static void load_records(double *t, double *s, int *pm) {
    *t = 687.19; *s = 1348; *pm = 1;
    FILE *f = fopen(save_path, "r");
    if (!f) return;
    double a, b; int c;
    if (fscanf(f, "%lf %lf %d", &a, &b, &c) == 3) { if (a > *t) *t = a; if (b > *s) *s = b; *pm = c; }
    fclose(f);
}
static void save_records(void) {
    const GameView *v = game_view();
    mkdir(save_dir, 0777);
    FILE *f = fopen(save_path, "w");
    if (!f) return;
    fprintf(f, "%.3f %.0f %d\n", v->wr_timer, v->wr_score, v->player_music);
    fclose(f);
}

/* ------------------------------------------------------------------ PC test harness */
#ifndef __WIIU__
/* SD3D_SCRIPT="t:act=arg;..." acts: down/up=<key name> (keyboard, or pad:<button index>),
   touch=x,y (stage coords, finger down/move), untouch, shot=file.png, quit */
typedef struct { double t; char act[16]; char arg[128]; } ScriptStep;
static ScriptStep script[128];
static int nscript, iscript;
static int script_keys[SDL_NUM_SCANCODES], script_pad[32];
static int script_touch; static float script_tx, script_ty;
static int want_shot, want_quit; static char shot_path[256];
static void parse_script(const char *s) {
    while (s && *s && nscript < 128) {
        ScriptStep *st = &script[nscript];
        const char *e = strchr(s, ';'); size_t len = e ? (size_t)(e - s) : strlen(s);
        char buf[200]; if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, s, len); buf[len] = 0;
        char *c1 = strchr(buf, ':'); if (!c1) break;
        *c1 = 0; st->t = atof(buf);
        char *eq = strchr(c1 + 1, '=');
        if (eq) { *eq = 0; snprintf(st->arg, sizeof st->arg, "%s", eq + 1); }
        snprintf(st->act, sizeof st->act, "%s", c1 + 1);
        nscript++;
        s = e ? e + 1 : NULL;
    }
}
static void run_script(double t) {
    while (iscript < nscript && script[iscript].t <= t) {
        ScriptStep *st = &script[iscript++];
        int dn = !strcmp(st->act, "down");
        if (dn || !strcmp(st->act, "up")) {
            if (!strncmp(st->arg, "pad:", 4)) script_pad[atoi(st->arg + 4) & 31] = dn;
            else script_keys[SDL_GetScancodeFromName(st->arg)] = dn;
        } else if (!strcmp(st->act, "touch")) { sscanf(st->arg, "%f,%f", &script_tx, &script_ty); script_touch = 1; }
        else if (!strcmp(st->act, "untouch")) script_touch = 0;
        else if (!strcmp(st->act, "shot")) { want_shot = 1; snprintf(shot_path, sizeof shot_path, "%s", st->arg); }
        else if (!strcmp(st->act, "quit")) want_quit = 1;
    }
}
static void screenshot(const char *path) {
    uint8_t *px = malloc((size_t)win_w * win_h * 4);
    SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGBA32, px, win_w * 4);
    for (int i = 0; i < win_w * win_h; i++) px[i * 4 + 3] = 255;
    stbi_write_png(path, win_w, win_h, 4, px, win_w * 4);
    free(px);
    LOG("screenshot %s\n", path);
}
#endif

/* ------------------------------------------------------------------ input */
/* SDL Wii U joystick button indices (same for GamePad, Pro, Classic; Wii Remote uses A,B,1,2,+,-,D-pad) */
enum { JB_A, JB_B, JB_X, JB_Y, JB_LS, JB_RS, JB_L, JB_R, JB_ZL, JB_ZR, JB_PLUS, JB_MINUS,
       JB_LEFT, JB_UP, JB_RIGHT, JB_DOWN, JB_COUNT };
#define MAXPADS 5
static SDL_Joystick *pads[MAXPADS];
static int pad_sideways[MAXPADS];      /* bare Wii Remote: held sideways, D-pad rotated, 2 = shoot */
static void open_pads(void) {
    for (int i = 0; i < MAXPADS; i++) if (pads[i] && !SDL_JoystickGetAttached(pads[i])) { SDL_JoystickClose(pads[i]); pads[i] = NULL; }
    int n = SDL_NumJoysticks();
    for (int d = 0; d < n; d++) {
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(d);
        int have = 0;
        for (int i = 0; i < MAXPADS; i++) if (pads[i] && SDL_JoystickInstanceID(pads[i]) == id) have = 1;
        if (have) continue;
        for (int i = 0; i < MAXPADS; i++) if (!pads[i]) {
            pads[i] = SDL_JoystickOpen(d);
            const char *nm = pads[i] ? SDL_JoystickName(pads[i]) : NULL;
            pad_sideways[i] = nm && !strncmp(nm, "Wii Remote", 10) && !strstr(nm, "Nunchuk");
            LOG("pad %d: %s\n", i, nm ? nm : "?");
            break;
        }
    }
}

/* touch: finger 0 on the GamePad, normalised 0..1 over the whole (mirrored) picture */
static int touch_down; static float touch_nx, touch_ny;
static int touch_up_frames = 99;        /* debounce: resistive panels can drop out for a sample */

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    LOG("sd3d: main\n");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_TIMER) != 0) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) return 1;
    }
    LOG("sd3d: SDL_Init done\n");
#ifdef __WIIU__
    /* .wuhb (Aroma): bundled /vol/content. .rpx (Homebrew Launcher): assets next to it on the SD card */
    snprintf(save_dir, sizeof save_dir, "fs:/vol/external01/wiiu/apps/space_destroyer");
    if (file_exists("fs:/vol/content/title.png")) snprintf(asset_dir, sizeof asset_dir, "fs:/vol/content/");
    else snprintf(asset_dir, sizeof asset_dir, "%s/content/", save_dir);
    mkdir("fs:/vol/external01/wiiu", 0777); mkdir("fs:/vol/external01/wiiu/apps", 0777);
    SDL_DisplayMode dm;
    if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w >= 640) { win_w = dm.w; win_h = dm.h; }
    win = SDL_CreateWindow("Space Destroyer", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, win_w, win_h, 0);
#else
    const char *ad = getenv("SD3D_ASSETS");
    snprintf(asset_dir, sizeof asset_dir, "%s/", ad ? ad : "build/assets/wiiu/content");
    const char *sd = getenv("SD3D_SAVE");
    snprintf(save_dir, sizeof save_dir, "%s", sd ? sd : "build/save");
    const char *ws = getenv("SD3D_WINDOW");
    if (ws) sscanf(ws, "%dx%d", &win_w, &win_h);
    win = SDL_CreateWindow("Space Destroyer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, 0);
#endif
    snprintf(save_path, sizeof save_path, "%s/records.txt", save_dir);
    LOG("sd3d: window %p %dx%d assets %s\n", (void *)win, win_w, win_h, asset_dir);
    if (!win) { LOG("window: %s\n", SDL_GetError()); return 1; }
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) { LOG("renderer: %s\n", SDL_GetError()); return 1; }
    SDL_GetRendererOutputSize(ren, &win_w, &win_h);
    LOG("sd3d: renderer ok %dx%d\n", win_w, win_h);
    for (int i = 0; i < MAXQ; i++) {
        int *ix = &ibuf[i * 6];
        ix[0] = i * 4; ix[1] = i * 4 + 1; ix[2] = i * 4 + 2; ix[3] = i * 4; ix[4] = i * 4 + 2; ix[5] = i * 4 + 3;
    }
    Uint64 freq = SDL_GetPerformanceFrequency(), t_load = SDL_GetPerformanceCounter();
    if (!load_textures()) {
        /* assets missing: show a red bar until HOME / quit */
        SDL_Event e; int run = 1;
        while (run) {
            while (SDL_PollEvent(&e)) if (e.type == SDL_QUIT) run = 0;
            SDL_SetRenderDrawColor(ren, 120, 0, 0, 255); SDL_RenderClear(ren); SDL_RenderPresent(ren);
        }
        SDL_Quit();
        return 1;
    }
    long sz;
    ttf_regular = plat_read_file("LiberationSans-Regular.ttf", &sz);
    ttf_bold = plat_read_file("LiberationSans-Bold.ttf", &sz);
    ttf_dejavu = plat_read_file("DejaVuSans.ttf", &sz);
    if (!ttf_regular || !ttf_bold || !ttf_dejavu) return 1;

    audio_mutex = SDL_CreateMutex();
    int have_audio = audio_init();
    LOG("load %.2f s\n", (double)(SDL_GetPerformanceCounter() - t_load) / freq);
    SDL_AudioSpec want, got; memset(&want, 0, sizeof want);
    want.freq = AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    want.callback = sd3d_audio_cb;       /* native-endian S16 stereo from the shared mixer */
    SDL_AudioDeviceID dev = have_audio ? SDL_OpenAudioDevice(NULL, 0, &want, &got, 0) : 0;
    if (dev) SDL_PauseAudioDevice(dev, 0);
    else LOG("no audio: %s\n", SDL_GetError());

    double wr_t, wr_s; int pm;
    load_records(&wr_t, &wr_s, &pm);
    uint32_t seed = (uint32_t)SDL_GetPerformanceCounter();
#ifndef __WIIU__
    if (getenv("SD3D_SEED")) seed = (uint32_t)strtoul(getenv("SD3D_SEED"), NULL, 0);
    if (getenv("SD3D_SCRIPT")) parse_script(getenv("SD3D_SCRIPT"));
    double fixed_dt = getenv("SD3D_FIXED_DT") ? atof(getenv("SD3D_FIXED_DT")) : 0;
#endif
    game_init(seed, wr_t, wr_s, pm);
    LOG("sd3d: game start, audio %d\n", (int)dev);
    open_pads();

    Uint64 last = SDL_GetPerformanceCounter();
    double clock = 0, fps_t = 0; int fps_n = 0;
    int running = 1, foreground = 1;
    int prev[JB_COUNT] = { 0 };
    int axis_prev = 0;
    float last_mx = 0, last_my = 0;
    while (running) {
        GameInput in; memset(&in, 0, sizeof in);
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: LOG("sd3d: quit\n"); running = 0; break;
            case SDL_JOYDEVICEADDED: case SDL_JOYDEVICEREMOVED: open_pads(); break;
            case SDL_APP_WILLENTERBACKGROUND:
                /* HOME menu: pause the run and save, nothing is drawn until we are back */
                foreground = 0; LOG("sd3d: background\n");
                if (game_view()->state == GS_PLAYING && !game_view()->paused) game_toggle_pause();
                save_records();
                break;
            case SDL_APP_DIDENTERFOREGROUND: LOG("sd3d: foreground\n"); foreground = 1; last = SDL_GetPerformanceCounter(); break;
            case SDL_FINGERDOWN: case SDL_FINGERMOTION:
                if (e.type == SDL_FINGERDOWN) LOG("sd3d: touch down %.3f %.3f\n", e.tfinger.x, e.tfinger.y);
                if (e.tfinger.fingerId == 0 || e.type == SDL_FINGERDOWN) { touch_down = 1; touch_nx = e.tfinger.x; touch_ny = e.tfinger.y; }
                break;
            case SDL_FINGERUP: LOG("sd3d: touch up %.3f %.3f\n", e.tfinger.x, e.tfinger.y); touch_down = 0; touch_nx = e.tfinger.x; touch_ny = e.tfinger.y; break;
#ifndef __WIIU__
            case SDL_KEYDOWN:
                if (e.key.repeat) break;
                switch (e.key.keysym.scancode) {
                case SDL_SCANCODE_RETURN: in.pause_pressed = 1; in.confirm_pressed = 1; break;
                case SDL_SCANCODE_P: in.pause_pressed = 1; break;
                case SDL_SCANCODE_1: in.music_key_pressed = 1; break;
                case SDL_SCANCODE_ESCAPE: in.back_pressed = 1; break;
                case SDL_SCANCODE_UP: in.egg_up_pressed = 1; in.nav_up = 1; break;
                case SDL_SCANCODE_DOWN: in.nav_down = 1; break;
                case SDL_SCANCODE_LEFT: in.nav_left = 1; break;
                case SDL_SCANCODE_RIGHT: in.nav_right = 1; break;
                case SDL_SCANCODE_Q: in.cheat_q_pressed = 1; break;
                default: break;
                }
                break;
#endif
            }
        }
        if (!running) break;
        Uint64 now = SDL_GetPerformanceCounter();
        double dt = (double)(now - last) / freq; last = now;
        if (!foreground) { SDL_Delay(16); continue; }
#ifndef __WIIU__
        if (fixed_dt > 0) dt = fixed_dt;
        clock += dt;
        run_script(clock);
        if (want_quit) running = 0;
        const Uint8 *k = SDL_GetKeyboardState(NULL);
#define KEY(sc) (k[sc] || script_keys[sc])
        in.left = KEY(SDL_SCANCODE_A) || KEY(SDL_SCANCODE_LEFT);
        in.right = KEY(SDL_SCANCODE_D) || KEY(SDL_SCANCODE_RIGHT);
        in.up = KEY(SDL_SCANCODE_W) || KEY(SDL_SCANCODE_UP);
        in.down = KEY(SDL_SCANCODE_S) || KEY(SDL_SCANCODE_DOWN);
        in.space = KEY(SDL_SCANCODE_SPACE);
        in.speed_up = KEY(SDL_SCANCODE_E); in.speed_down = KEY(SDL_SCANCODE_Q);
        in.egg_up = KEY(SDL_SCANCODE_UP); in.egg_down = KEY(SDL_SCANCODE_DOWN);
        in.egg_left = KEY(SDL_SCANCODE_LEFT); in.egg_right = KEY(SDL_SCANCODE_RIGHT);
        in.egg_b = KEY(SDL_SCANCODE_B); in.egg_a = KEY(SDL_SCANCODE_A);
        in.cheat_w = KEY(SDL_SCANCODE_W); in.cheat_e = KEY(SDL_SCANCODE_E); in.cheat_r = KEY(SDL_SCANCODE_R);
        in.cheat_t = KEY(SDL_SCANCODE_T); in.cheat_y = KEY(SDL_SCANCODE_Y);
        for (int i = 0; i < SDL_NUM_SCANCODES; i++) if (k[i] || script_keys[i]) { in.any_key = 1; break; }
        if (script_touch) {
            touch_down = 1;
            vscale = fminf(win_w / 480.0f, win_h / 360.0f);
            touch_nx = (win_w * 0.5f + script_tx * vscale) / win_w; touch_ny = (win_h * 0.5f - script_ty * vscale) / win_h;
        } else if (iscript > 0 && nscript) touch_down = 0;
#endif
        /* ---- buttons: all pads OR'd together */
        int b[JB_COUNT] = { 0 }; float lx = 0, ly = 0;
        for (int p = 0; p < MAXPADS; p++) {
            SDL_Joystick *j = pads[p];
            if (!j) continue;
            int nb = SDL_JoystickNumButtons(j);
            int pb[JB_COUNT] = { 0 };
            for (int i = 0; i < JB_COUNT && i < nb; i++) pb[i] = SDL_JoystickGetButton(j, i);
            if (pad_sideways[p]) {
                /* Wii Remote sideways (D-pad on the left): 2 shoots, 1 = B, D-pad rotated */
                int u = pb[JB_UP], d = pb[JB_DOWN], l = pb[JB_LEFT], r = pb[JB_RIGHT];
                pb[JB_UP] = r; pb[JB_DOWN] = l; pb[JB_LEFT] = u; pb[JB_RIGHT] = d;
                pb[JB_A] |= pb[JB_R]; pb[JB_B] |= pb[JB_L]; pb[JB_L] = pb[JB_R] = 0;
            }
            for (int i = 0; i < JB_COUNT; i++) b[i] |= pb[i];
            if (SDL_JoystickNumAxes(j) >= 2) {
                float x = SDL_JoystickGetAxis(j, 0) / 32767.0f, y = -SDL_JoystickGetAxis(j, 1) / 32767.0f;
                if (fabsf(x) > fabsf(lx)) lx = x;
                if (fabsf(y) > fabsf(ly)) ly = y;
            }
        }
#ifndef __WIIU__
        for (int i = 0; i < JB_COUNT; i++) b[i] |= script_pad[i];
#endif
        int pr[JB_COUNT];
        for (int i = 0; i < JB_COUNT; i++) {
            pr[i] = b[i] && !prev[i];
            if (b[i] != prev[i]) LOG("sd3d: button %d %s\n", i, b[i] ? "down" : "up");
            prev[i] = b[i]; if (b[i]) in.any_key = 1;
        }
        float mag = sqrtf(lx * lx + ly * ly);
        if (mag > 0.2f) { float s = fminf(1.0f, (mag - 0.2f) / 0.65f) / mag; in.ax = lx * s; in.ay = ly * s; }
        int ax_dir = fabsf(lx) > fabsf(ly) ? (lx > 0.6f ? 1 : (lx < -0.6f ? 2 : 0)) : (ly > 0.6f ? 3 : (ly < -0.6f ? 4 : 0));
        if (ax_dir && ax_dir != axis_prev) {
            if (ax_dir == 1) in.nav_right = 1; else if (ax_dir == 2) in.nav_left = 1;
            else if (ax_dir == 3) in.nav_up = 1; else in.nav_down = 1;
        }
        axis_prev = ax_dir;
        in.left |= b[JB_LEFT]; in.right |= b[JB_RIGHT]; in.up |= b[JB_UP]; in.down |= b[JB_DOWN];
        in.egg_up |= b[JB_UP]; in.egg_down |= b[JB_DOWN]; in.egg_left |= b[JB_LEFT]; in.egg_right |= b[JB_RIGHT];
        in.egg_up_pressed |= pr[JB_UP];
        in.egg_b |= b[JB_B]; in.egg_a |= b[JB_A];
        in.nav_left |= pr[JB_LEFT]; in.nav_right |= pr[JB_RIGHT]; in.nav_up |= pr[JB_UP]; in.nav_down |= pr[JB_DOWN];
        in.space |= b[JB_A];
        in.speed_up |= b[JB_R] || b[JB_ZR];
        in.speed_down |= b[JB_L] || b[JB_ZL];
        in.pause_pressed |= pr[JB_PLUS];       /* MINUS does nothing in game, on purpose */
        in.confirm_pressed |= pr[JB_A];
        in.back_pressed |= pr[JB_B];
        in.music_key_pressed |= pr[JB_X] || pr[JB_Y];
        const GameView *v = game_view();
        if (v->state == GS_TITLE) {
            /* + starts the game from the title; A confirms the highlighted button instead of starting */
            if (b[JB_PLUS] && !v->mode_selection && !v->changelog_open) in.space = 1;
            if (v->nav_index >= 0 && b[JB_A]) in.space = 0;
            /* L/R (ZL/ZR) set the number of stars */
            if (!v->mode_selection && !v->changelog_open && (in.speed_up || in.speed_down)) {
                static double acc; acc += dt * 150 * (in.speed_up - in.speed_down);
                int d = (int)acc; acc -= d;
                if (d) game_set_stars_slider(v->stars_slider + d);
            }
            in.pause_pressed = 0;
        }

        /* ---- touch -> pointer (stage coords). Steering, buttons, the pause button, the slider */
        if (touch_down) touch_up_frames = 0; else if (touch_up_frames < 99) touch_up_frames++;
        int held = touch_down || touch_up_frames < 2;
        vscale = fminf(win_w / 480.0f, win_h / 360.0f);
        float fx = touch_nx * win_w, fy = touch_ny * win_h;
        in.mouse_x = (fx - win_w * 0.5f) / vscale;
        in.mouse_y = (win_h * 0.5f - fy) / vscale;
        in.mouse_down = held;
        in.mouse_moved = held && (fabsf(in.mouse_x - last_mx) > 0.5f || fabsf(in.mouse_y - last_my) > 0.5f);
        last_mx = in.mouse_x; last_my = in.mouse_y;
        in.mouse_hover_ok = held;              /* no hover without a finger: the title camera recentres */
        {
            static int was_held;
            if (held && !was_held && slider_x1 > 0 && fx >= slider_x0 - 20 && fx <= slider_x1 + 20 && fy >= slider_y0 && fy <= slider_y1)
                slider_drag = 1;
            if (!held) slider_drag = 0;
            if (slider_drag) {
                game_set_stars_slider((int)lrintf((fx - slider_x0) / (slider_x1 - slider_x0) * 300.0f));
                in.mouse_down = 0; in.mouse_hover_ok = 0;
            }
            was_held = held;
        }

        game_update(dt, &in);
        {
            static int last_state = -1;
            if (game_view()->state != last_state) { last_state = game_view()->state; LOG("sd3d: state %d\n", last_state); }
            static float last_ammo = -1;
            if (game_view()->ammo != last_ammo) { last_ammo = game_view()->ammo; LOG("sd3d: ammo %d\n", (int)last_ammo); }
        }
        if (game_view()->records_dirty) { save_records(); ((GameView *)game_view())->records_dirty = 0; }
        render();
#ifndef __WIIU__
        if (want_shot) { want_shot = 0; screenshot(shot_path); }
#endif
        SDL_RenderPresent(ren);
        fps_n++; fps_t += (double)(SDL_GetPerformanceCounter() - now) / freq;
#ifndef __WIIU__
        if (getenv("SD3D_STATS") && fps_n == 60) {
            LOG("cpu %.2f ms/frame, %d draw calls, %d items\n", fps_t / fps_n * 1000, draw_calls, game_draw_list(items, DRAW_CAP));
            fps_n = 0; fps_t = 0;
        }
        if (fixed_dt > 0 && getenv("SD3D_FAST")) continue;
#endif
    }
    save_records();
    if (dev) SDL_CloseAudioDevice(dev);
    SDL_Quit();
    return 0;
}

