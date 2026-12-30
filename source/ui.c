// The look: badgecade.com's. The arcade photo, darkened, the dark brown header with the
// badge and "BadgeCade", cream cards with dark brown text, orange buttons. Everything
// that draws is in this file, so the app can get a fresh look without touching the rest.
#include "ui.h"
#include "log.h"
#include "bunny.h"
#include "music.h"
#include <citro2d.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#define C(r, g, b, a) C2D_Color32(r, g, b, a)
static u32 INK, CREAM, HEADER, ORANGE, ORANGE_DARK, WHITE, DIMMED, GREEN;
static u32 BUBBLE, BUBBLE_EDGE, SAY, NOTE;  // the 2.2 look: Badge Arcade's speech bubble, the sign's note

static C3D_RenderTarget *top_target, *bottom_target;
static float black;  // ui_black: 0..1 over both screens
static C2D_SpriteSheet sheet;
static C2D_Image bg_top, bg_bottom, badge, logo_nintendo, logo_pretendo, circle_img, xmark, board_img, sticker_img;
static Tex3DS_SubTexture corner_sub[4];  // the smooth circle's quarters: top left, top right, bottom left, bottom right
static C2D_Image corner_img[4];
static bool smooth_corners;
static C2D_Font ui_font;  // the 3DS's own font, loaded so its letters can be sampled smoothly (NULL: the built-in way)
static bool bunny_ok;
static u64 last_frame;
static const char *next_move;
static C2D_TextBuf text_buf;      // transient text (progress), cleared every frame
static C2D_TextBuf top_buf;       // the top screen's text, laid out once when it changes
static C2D_Text t_brand, t_version, t_title, t_body;
static C2D_TextBuf note_buf;      // the sign's text: laid out again at smaller sizes until it fits
static C2D_TextBuf choice_buf;    // a choice's text, laid out once per choice
static u64 frame_ms;
static unsigned frame_no;
static bool light;  // progress screens: keep the Bunny's last picture, don't pose him again
static bool force_bunny;
#define VERSION_SIZE 0.48f
static float top_version_x = 362;
static float top_badge_x = 150, top_brand_x = 182;  // the logo, centred in the header

static char top_title[96];
static u64 top_changed;  // when the Bunny last said something new: his words fade in
static char top_body[2048];
// The 2.2 look (like Badge Arcade): the Bunny's words in the game's bubble across the top. When they don't fit
// there, the bubble says the title and the rest goes on a sign beside him, like the game's Free Play sign.
static char top_raw[2048];   // what he says, as given (top_body is it broken into the bubble's lines)
static bool top_sign;        // the words are on the sign
static float bubble_mid = 72, bubble_side = 46, sign_y = 80, note_scale = 0.46f, title_h, body_h;

static void top_refresh(void);

static u32 fade(u32 color, float a) {
    u32 alpha = (u32)((a < 0 ? 0 : a > 1 ? 1 : a) * ((color >> 24) & 0xFF));
    return (color & 0x00FFFFFF) | (alpha << 24);
}

#define LOGO_BADGE 0.72f  // the header's badge (36 px picture) and "BadgeCade": smaller than before (1.0 and 0.75)
#define LOGO_TEXT 0.6f

void ui_init(void) {
    romfsInit();
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
    top_target = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottom_target = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    sheet = C2D_SpriteSheetLoad("romfs:/gfx/sprites.t3x");
    if (sheet) {
        bg_top = C2D_SpriteSheetGetImage(sheet, 0);
        bg_bottom = C2D_SpriteSheetGetImage(sheet, 1);
        badge = C2D_SpriteSheetGetImage(sheet, 2);
        logo_nintendo = C2D_SpriteSheetGetImage(sheet, 3);
        logo_pretendo = C2D_SpriteSheetGetImage(sheet, 4);
        circle_img = C2D_SpriteSheetGetImage(sheet, 5);
        xmark = C2D_SpriteSheetGetImage(sheet, 6);
        board_img = C2D_SpriteSheetGetImage(sheet, 7);
        sticker_img = C2D_SpriteSheetGetImage(sheet, 8);
        // smooth when scaled (the badge, the logos, the corners): one atlas texture for all of them
        C3D_TexSetFilter((C3D_Tex *)badge.tex, GPU_LINEAR, GPU_LINEAR);
        // round corners come from a soft-edged circle (the 3DS doesn't smooth the edges of drawn triangles)
        const Tex3DS_SubTexture *c = circle_img.subtex;
        float mu = (c->left + c->right) / 2, mv = (c->top + c->bottom) / 2;
        float l[4] = {c->left, mu, c->left, mu}, r[4] = {mu, c->right, mu, c->right};
        float t[4] = {c->top, c->top, mv, mv}, b[4] = {mv, mv, c->bottom, c->bottom};
        for (int k = 0; k < 4; k++) {
            corner_sub[k] = (Tex3DS_SubTexture){c->width / 2, c->height / 2, l[k], t[k], r[k], b[k]};
            corner_img[k] = (C2D_Image){circle_img.tex, &corner_sub[k]};
        }
        smooth_corners = true;
    }
    // the console's own system font with smooth sampling: letters drawn smaller than the font are less jagged
    u8 region = CFG_REGION_USA;
    if (R_SUCCEEDED(cfguInit())) {
        CFGU_SecureInfoGetRegion(&region);
        cfguExit();
    }
    ui_font = C2D_FontLoadSystem((CFG_Region)region);
    if (ui_font) C2D_FontSetFilter(ui_font, GPU_LINEAR, GPU_LINEAR);
    text_buf = C2D_TextBufNew(4096);
    top_buf = C2D_TextBufNew(4096);
    choice_buf = C2D_TextBufNew(2048);
    note_buf = C2D_TextBufNew(2048);
    bunny_ok = bunny_init();
    last_frame = osGetTime();
    INK = C(0x2b, 0x21, 0x18, 255);
    CREAM = C(255, 250, 242, 255);
    HEADER = C(28, 18, 10, 220);
    ORANGE = C(0xff, 0x8a, 0x22, 255);
    ORANGE_DARK = C(0xef, 0x65, 0x08, 255);
    WHITE = C(255, 255, 255, 255);
    DIMMED = C(0x6d, 0x5b, 0x4d, 255);
    GREEN = C(0x23, 0x74, 0x3d, 255);
    BUBBLE = C(255, 253, 231, 255);
    BUBBLE_EDGE = C(240, 128, 128, 255);
    SAY = C(40, 40, 40, 255);
    NOTE = C(255, 251, 236, 255);
    top_refresh();
}

// Tear down Citro2D/Citro3D and the GSP worker before the process returns to HOME Menu.
// Leaving gfxInitDefault's GSP event thread alive can make it fault during process shutdown.
void ui_exit(void) {
    if (ui_font) { C2D_FontFree(ui_font); ui_font = NULL; }
    if (bunny_ok) {
        bunny_exit();
        bunny_ok = false;
    }
    if (text_buf) { C2D_TextBufDelete(text_buf); text_buf = NULL; }
    if (top_buf) { C2D_TextBufDelete(top_buf); top_buf = NULL; }
    if (choice_buf) { C2D_TextBufDelete(choice_buf); choice_buf = NULL; }
    if (note_buf) { C2D_TextBufDelete(note_buf); note_buf = NULL; }
    if (sheet) { C2D_SpriteSheetFree(sheet); sheet = NULL; }
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    romfsExit();
}

// A rounded rectangle drawn with a small triangle fan. This keeps the corners smooth
// without switching Citro2D into circle mode for every card and button.
static void rounded(float x, float y, float w, float h, float r, u32 color) {
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    if (r < 3) {
        C2D_DrawRectSolid(x, y, 0, w, h, color);
        return;
    }
    // three pieces that don't overlap: a see-through colour would be drawn twice where they did (the switcher's
    // dimmed squares showed a dark square in the middle on a test 3DS)
    C2D_DrawRectSolid(x, y + r, 0, w, h - 2 * r, color);
    C2D_DrawRectSolid(x + r, y, 0, w - 2 * r, r, color);
    C2D_DrawRectSolid(x + r, y + h - r, 0, w - 2 * r, r, color);
    if (smooth_corners) {  // the corners: quarters of the soft-edged circle, in this colour
        C2D_ImageTint tint;
        C2D_PlainImageTint(&tint, color, 1.0f);
        float s = r / (float)corner_sub[0].width;
        C2D_DrawImageAt(corner_img[0], x, y, 0, &tint, s, s);
        C2D_DrawImageAt(corner_img[1], x + w - r, y, 0, &tint, s, s);
        C2D_DrawImageAt(corner_img[2], x, y + h - r, 0, &tint, s, s);
        C2D_DrawImageAt(corner_img[3], x + w - r, y + h - r, 0, &tint, s, s);
        return;
    }
    const float pi = 3.14159265f;
    const float cx[] = {x + r, x + w - r, x + w - r, x + r};
    const float cy[] = {y + r, y + r, y + h - r, y + h - r};
    const float start[] = {pi, -pi / 2, 0, pi / 2};
    for (int corner = 0; corner < 4; corner++) {
        float px = cx[corner] + r * cosf(start[corner]);
        float py = cy[corner] + r * sinf(start[corner]);
        for (int segment = 1; segment <= 8; segment++) {
            float angle = start[corner] + (pi / 2) * segment / 8.0f;
            float nx = cx[corner] + r * cosf(angle);
            float ny = cy[corner] + r * sinf(angle);
            C2D_DrawTriangle(cx[corner], cy[corner], color, px, py, color, nx, ny, color, 0);
            px = nx;
            py = ny;
        }
    }
}

// shaded from top to bottom (the lower screen's buttons); outline: a 1 px edge (0: none)
static void rounded_shaded(float x, float y, float w, float h, float r, u32 top, u32 bottom, u32 outline) {
    if (outline) rounded(x - 1, y - 1, w + 2, h + 2, r + 1, outline);
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    C2D_DrawRectSolid(x + r, y, 0, w - 2 * r, r, top);
    C2D_DrawRectangle(x, y + r, 0, w, h - 2 * r, top, top, bottom, bottom);
    C2D_DrawRectSolid(x + r, y + h - r, 0, w - 2 * r, r, bottom);
    if (smooth_corners) {
        C2D_ImageTint tt, tb;
        C2D_PlainImageTint(&tt, top, 1.0f);
        C2D_PlainImageTint(&tb, bottom, 1.0f);
        float s = r / (float)corner_sub[0].width;
        C2D_DrawImageAt(corner_img[0], x, y, 0, &tt, s, s);
        C2D_DrawImageAt(corner_img[1], x + w - r, y, 0, &tt, s, s);
        C2D_DrawImageAt(corner_img[2], x, y + h - r, 0, &tb, s, s);
        C2D_DrawImageAt(corner_img[3], x + w - r, y + h - r, 0, &tb, s, s);
    } else {
        C2D_DrawRectSolid(x, y, 0, r, r, top);
        C2D_DrawRectSolid(x + w - r, y, 0, r, r, top);
        C2D_DrawRectSolid(x, y + h - r, 0, r, r, bottom);
        C2D_DrawRectSolid(x + w - r, y + h - r, 0, r, r, bottom);
    }
}

static void text(float x, float y, float size, u32 color, float wrap, const char *s) {
    C2D_Text t;
    C2D_TextFontParse(&t, ui_font, text_buf, s);
    C2D_TextOptimize(&t);
    if (wrap > 0)
        C2D_DrawText(&t, C2D_WithColor | C2D_WordWrap, x, y, 0, size, size, color, wrap);
    else
        C2D_DrawText(&t, C2D_WithColor, x, y, 0, size, size, color);
}

// the bubble's words, cut where the colour changes: key words in blue like on the sign
#define BUBBLE_RUNS 96
static struct { C2D_Text t; float x, y, size; bool blue; } bubble_run[BUBBLE_RUNS];
static int bubble_runs;


static void draw_cached(const C2D_Text *t, float x, float y, float size, u32 color, float wrap) {
    if (wrap > 0) C2D_DrawText(t, C2D_WithColor | C2D_WordWrap, x, y, 0, size, size, color, wrap);
    else C2D_DrawText(t, C2D_WithColor, x, y, 0, size, size, color);
}

static void text_center(float cx, float y, float size, u32 color, const char *s) {
    C2D_Text t;
    float w, h;
    C2D_TextFontParse(&t, ui_font, text_buf, s);
    C2D_TextGetDimensions(&t, size, size, &w, &h);
    C2D_DrawText(&t, C2D_WithColor, cx - w / 2, y, 0, size, size, color);
}

// Line breaks put in by the glyphs' real widths (the system font's), so every language
// fits its bubble: C2D_WordWrap only breaks at spaces, and Japanese has none, so a
// Japanese sentence ran off the bubble. A line may break at a space (which becomes the
// break) or before/after any wide (CJK) character. Writes into out (size bytes).
static bool wide_char(u32 cp) { return cp >= 0x2E80 && cp < 0xFFEF && !(cp >= 0xFE00 && cp < 0xFE10); }

// Japanese line-break rules: these never start a line (closing marks, small kana, the long vowel mark)
static bool no_line_start(u32 cp) {
    static const u32 marks[] = {0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x300D, 0x300F, 0xFF09, 0x3011, 0xFF01, 0xFF1F, 0x30FC,
                                0x3005, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30A1,
                                0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0xFF1A, 0x30FB};
    for (size_t i = 0; i < sizeof marks / sizeof marks[0]; i++)
        if (cp == marks[i]) return true;
    return false;
}

static float glyph_width(u32 cp) {
    CFNT_s *font = fontGetSystemFont();
    if (!font) return cp < 0x80 ? 12 : 24;
    charWidthInfo_s *w = fontGetCharWidthInfo(font, fontGlyphIndexFromCodePoint(font, cp));
    return w ? w->charWidth : 12;
}

static void wrap_to_width(const char *in, char *out, size_t size, float scale, float max_width) {
    size_t o = 0, line_start = 0, break_at = (size_t)-1;  // break_at: index in out where a break may go
    bool break_replaces = false;                            // that break is a space we turn into '\n'
    float width = 0;
    u32 previous = 0;
    const u8 *p = (const u8 *)in;
    while (*p && o + 8 < size) {
        u32 cp;
        ssize_t n = decode_utf8(&cp, p);
        if (n <= 0) { cp = *p; n = 1; }
        if (cp == '\n') {
            out[o++] = '\n';
            p += n;
            line_start = o; width = 0; break_at = (size_t)-1; previous = 0;
            continue;
        }
        if (cp == ' ') { break_at = o; break_replaces = true; }
        else if (previous && (wide_char(cp) || wide_char(previous)) && !no_line_start(cp)) { break_at = o; break_replaces = false; }
        float w = glyph_width(cp) * scale;
        if (width + w > max_width && break_at != (size_t)-1 && break_at > line_start) {
            if (break_replaces && break_at == o) {  // the space that doesn't fit is this one: it becomes the break
                // (it used to write the '\n' where this space was then copied over it: the break was lost and the
                // next line ran on twice as long)
                out[o++] = '\n';
                p += n;
                line_start = o; width = 0; break_at = (size_t)-1; previous = 0;
                continue;
            }
            if (break_replaces) {
                out[break_at] = '\n';
            } else {  // make room for the '\n' before the character at break_at
                memmove(out + break_at + 1, out + break_at, o - break_at);
                out[break_at] = '\n';
                o++;
            }
            line_start = break_at + 1;
            width = 0;  // measure again what's left on the new line
            const u8 *q = (const u8 *)out + line_start;
            while (q < (const u8 *)out + o) {
                u32 c2;
                ssize_t m = decode_utf8(&c2, q);
                if (m <= 0) { c2 = *q; m = 1; }
                width += glyph_width(c2) * scale;
                q += m;
            }
            break_at = (size_t)-1;
        }
        memcpy(out + o, p, (size_t)n);
        o += (size_t)n;
        width += w;
        previous = cp;
        p += n;
    }
    out[o] = 0;
}

static int wrapped_lines(const char *s, int columns) {
    int lines = 0, column = 0;
    for (; *s; s++) {
        if (*s == '\n') {
            lines++;
            column = 0;
        } else if (++column >= columns) {
            lines++;
            column = 0;
        }
    }
    return lines + (column != 0);
}

// the top screen: header, the Bunny, his words in Badge Arcade's bubble, and the sign when they need one
#define BUBBLE_TOP 30    // the bubble comes down from under the header: only its lower edge shows, as in the game
#define TAIL_X 104       // its little tail points down at the Bunny's head
#define SIGN_X 158
#define SIGN_W 236
#define NOTE_W 204       // the sign's note: room for the words
#define BUNNY_X -66      // he stands closer than before: the screen's edge cuts him at the waist, like Arcade Bunny
#define BUNNY_Y 44
#define BUNNY_SCALE 0.907f

static float bubble_edge(float x) {  // a long, shallow dip, lowest in the middle (traced from the game)
    float u = (x - 200) / 210;
    return bubble_side + (bubble_mid - bubble_side) * (1 - u * u);
}

static void draw_bubble(float shown) {
    if (!*top_title && !*top_body) return;  // nothing to say: no bubble
    for (int pass = 0; pass < 2; pass++) {  // the pink edge, then the pale yellow inside 3 px higher
        u32 col = pass ? BUBBLE : BUBBLE_EDGE;
        float grow = pass ? 0 : 3;
        for (int x = 0; x < 400; x += 4) {
            float e0 = bubble_edge(x) + grow, e1 = bubble_edge(x + 4) + grow;
            C2D_DrawTriangle(x, BUBBLE_TOP, col, x + 4, BUBBLE_TOP, col, x, e0, col, 0);
            C2D_DrawTriangle(x + 4, BUBBLE_TOP, col, x + 4, e1, col, x, e0, col, 0);
        }
        float l = TAIL_X - 6 - grow * 0.6f, r = TAIL_X + 6 + grow * 0.6f;
        C2D_DrawTriangle(l, bubble_edge(l) - 2, col, r, bubble_edge(r) - 2, col,
                         TAIL_X - 3, bubble_edge(TAIL_X) + 20 + grow * 1.4f, col, 0);
    }
    // the A button, as in the game's bubble: right of the words, always inside the bubble's edge
    float ay = bubble_edge(352) - 22;
    text(344, ay > 44 ? 44 : ay, 0.56f, C(230, 30, 30, 255), 0, "\uE000");
    float y = 38 + (1 - shown) * 4;
    for (int i = 0; i < bubble_runs; i++)
        draw_cached(&bubble_run[i].t, bubble_run[i].x, y + bubble_run[i].y, bubble_run[i].size,
                    fade(bubble_run[i].blue ? C(25, 95, 205, 255) : SAY, shown), 0);
}

// ---- the sign's words: one bullet per sentence, key words in blue
#define NOTE_RUNS 192
#define NOTE_DOTS 24
#define NOTE_INDENT 11
static struct { C2D_Text t; float x, y; bool blue; } note_run[NOTE_RUNS];
static int note_runs;
static float note_dot_y[NOTE_DOTS];
static int note_dots;
static float note_line_h;

static const char *const note_keys[] = {"Badge Arcade", "BadgeCade", "Pretendo", "Nintendo", "Luma", "Wi-Fi",
    "Connection Test", "HOME Menu", "HOME", "START", "SELECT", "System Settings", "FBI", "Network ID", "NNID", "PNID", NULL};

// which characters of one line are blue: the names above, error codes (022-2421), "quoted" words, the A in "press A"
static void note_mark(const char *s, char *blue) {
    size_t n = strlen(s);
    memset(blue, 0, n);
    for (size_t i = 0; i < n; i++) {
        if (i > 0 && isalnum((unsigned char)s[i - 1])) continue;
        size_t len = 0;
        for (int k = 0; note_keys[k] && !len; k++) {
            size_t l = strlen(note_keys[k]);
            if (!strncmp(s + i, note_keys[k], l) && !isalnum((unsigned char)s[i + l])) len = l;
        }
        const unsigned char *d = (const unsigned char *)s + i;
        if (!len && i + 8 <= n && isdigit(d[0]) && isdigit(d[1]) && isdigit(d[2]) && d[3] == '-' && isdigit(d[4]) &&
            isdigit(d[5]) && isdigit(d[6]) && isdigit(d[7]) && !isalnum(d[8])) len = 8;
        if (!len && (s[i] == 'A' || s[i] == 'B') && !isalnum((unsigned char)s[i + 1]) && i >= 6 && !strncasecmp(s + i - 6, "press ", 6))
            len = 1;
        if (len) { memset(blue + i, 1, len); i += len - 1; }
    }
    for (const char *q = strchr(s, '"'); q;) {
        const char *e = strchr(q + 1, '"');
        if (!e) break;
        memset(blue + (q - s), 1, e - q + 1);
        q = strchr(e + 1, '"');
    }
    for (size_t i = n; i-- > 0;) if (s[i] == ' ') blue[i] = i + 1 < n ? blue[i + 1] : 0;  // a space goes with the word after it
}

// the message cut into points: each line, and each sentence in it ("Done. Now..." -> two points)
static int note_points(const char *raw, char *out, size_t size) {
    size_t o = 0;
    int points = 0;
    bool fresh = true;
    for (const char *p = raw; *p && o + 2 < size; p++) {
        if (*p == '\n') { if (!fresh) { out[o++] = '\n'; points++; fresh = true; } continue; }
        if (fresh && *p == ' ') continue;
        out[o++] = *p;
        fresh = false;
        if ((*p == '.' || *p == '!' || *p == '?') && p[1] == ' ') {
            const char *q = p + 1;
            while (*q == ' ') q++;
            if (isupper((unsigned char)*q) || isdigit((unsigned char)*q) || *q == '"') { out[o++] = '\n'; points++; fresh = true; p = q - 1; }
        }
    }
    if (!fresh) points++;
    else if (o) o--;  // no newline at the end
    out[o] = 0;
    return points;
}

// lays the points out at this size; returns how tall they are
static float note_layout(const char *raw, float scale) {
    static char points[2048], wrapped[2048], seg[512], blue[512];
    C2D_TextBufClear(note_buf);
    note_runs = note_dots = 0;
    note_line_h = C2D_FontGetInfo(ui_font)->lineFeed * scale;
    int count = note_points(raw, points, sizeof points);
    float indent = count > 1 ? NOTE_INDENT : 0, y = 0;
    for (char *point = points; point && *point;) {
        char *end = strchr(point, '\n');
        if (end) *end = 0;
        wrap_to_width(point, wrapped, sizeof wrapped, scale, NOTE_W - indent);
        if (count > 1 && note_dots < NOTE_DOTS) note_dot_y[note_dots++] = y;
        for (char *line = wrapped; line;) {
            char *next = strchr(line, '\n');
            if (next) *next = 0;
            size_t n = strlen(line);
            if (n >= sizeof blue) n = sizeof blue - 1, line[n] = 0;
            note_mark(line, blue);
            float x = indent;
            for (size_t a = 0; a < n && note_runs < NOTE_RUNS;) {
                size_t b = a;
                while (b < n && blue[b] == blue[a]) b++;
                memcpy(seg, line + a, b - a);
                seg[b - a] = 0;
                C2D_TextFontParse(&note_run[note_runs].t, ui_font, note_buf, seg);
                float w, h;
                C2D_TextGetDimensions(&note_run[note_runs].t, scale, scale, &w, &h);
                note_run[note_runs].x = x;
                note_run[note_runs].y = y;
                note_run[note_runs].blue = blue[a];
                note_runs++;
                x += w;
                a = b;
            }
            y += note_line_h;
            line = next ? next + 1 : NULL;
        }
        y += note_line_h * 0.3f;  // a little room between points
        point = end ? end + 1 : NULL;
    }
    return y > 0 ? y - note_line_h * 0.3f : 0;
}

static void draw_sign(float shown) {
    float h = 236 - sign_y;
    rounded(SIGN_X + 1, sign_y + 3, SIGN_W, h, 12, C(80, 10, 10, 90));                 // its shadow
    if (sheet) C2D_DrawImageAt(board_img, SIGN_X, sign_y, 0, NULL, 1, h / board_img.subtex->height);
    rounded(SIGN_X + 9, sign_y + 29, SIGN_W - 18, h - 37, 9, WHITE);                    // the note's white edge
    rounded(SIGN_X + 10, sign_y + 30, SIGN_W - 20, h - 39, 8, NOTE);
    if (sheet) C2D_DrawImageAt(sticker_img, SIGN_X + 4, sign_y + 2, 0, NULL, 1, 1);   // "Info!", like the game's "Daily!"
    float bx = SIGN_X + 16, by = sign_y + 46 + (1 - shown) * 4;
    for (int i = 0; i < note_dots; i++)
        C2D_DrawCircleSolid(bx + 3.5f, by + note_dot_y[i] + note_line_h * 0.55f, 0, 2.6f, fade(ORANGE_DARK, shown));  // a round bullet
    for (int i = 0; i < note_runs; i++)
        draw_cached(&note_run[i].t, bx + note_run[i].x, by + note_run[i].y, note_scale,
                    fade(note_run[i].blue ? C(25, 95, 205, 255) : INK, shown), 0);
}

static void draw_top(void) {
    C2D_SceneBegin(top_target);
    if (sheet) C2D_DrawImageAt(bg_top, 0, 0, 0, NULL, 1, 1);
    if (bunny_ok) C2D_DrawImageAt(bunny_image(), BUNNY_X, BUNNY_Y, 0, NULL, BUNNY_SCALE, BUNNY_SCALE);
    float shown = (osGetTime() - top_changed) / 180.0f;
    shown = shown > 1 ? 1 : shown;
    draw_bubble(shown);
    C2D_DrawRectSolid(0, 0, 0, 400, 34, HEADER);
    if (sheet) C2D_DrawImageAt(badge, top_badge_x, (34 - 36 * LOGO_BADGE) / 2, 0, NULL, LOGO_BADGE * 36 / 64, LOGO_BADGE * 36 / 64);  // 64 px picture
    draw_cached(&t_brand, top_brand_x, 7, LOGO_TEXT, WHITE, 0);
    draw_cached(&t_version, top_version_x, 9, VERSION_SIZE, C(255, 255, 255, 200), 0);  // bigger, centred in the bar
    if (top_sign) draw_sign(shown);
    if (hidKeysHeld() & KEY_SELECT) {  // hold SELECT: how long a frame takes
        char ms[48];
        snprintf(ms, sizeof ms, "%llu ms/frame", (unsigned long long)frame_ms);
        text(6, 40, 0.4f, WHITE, 0, ms);
    }
}

// how fast it really runs on a 3DS: once, after ~10 s of frames, into the log (the tester log report sends it)
static u64 perf_total, perf_bunny, perf_worst;
static unsigned perf_frames, perf_bunny_frames;
static bool perf_done;

static void perf_note(u64 ms, u64 bunny_ms, bool bunny_drawn) {
    if (perf_done || ms > 1000) return;  // (a long pause is a job running, not drawing)
    perf_total += ms;
    if (ms > perf_worst) perf_worst = ms;
    perf_frames++;
    if (bunny_drawn) { perf_bunny += bunny_ms; perf_bunny_frames++; }
    if (perf_frames == 600) {
        perf_done = true;
        log_line("perf: %u frames, avg %llu.%llu ms/frame, worst %llu ms; Bunny %llu ms per drawing (%u drawings)",
                 perf_frames, perf_total / perf_frames, (perf_total * 10 / perf_frames) % 10, perf_worst,
                 perf_bunny_frames ? perf_bunny / perf_bunny_frames : 0, perf_bunny_frames);
    }
}

// every button takes taps, and lists follow the finger (off, back: players tapped the text
// buttons and nothing happened). The D-Pad works everywhere too; the bar says so
#define TOUCH_ON 1
static float hint_cx = 160, hint_a;
static const char *hint_text;  // set while the lower screen is drawn: where the hint goes, and how much shows
static bool update_offer;  // a new version is downloaded: Update sits in the bar's right corner

static void frame(void (*bottom)(void *), void *arg) {
    u64 now = osGetTime();
    frame_ms = now - last_frame;
    music_tick(frame_ms > 100 ? 0.1f : frame_ms / 1000.0f);
    if (bunny_ok && !light) bunny_update(frame_ms / 1000.0f);
    last_frame = now;
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    u64 bunny_ms = 0;
    bool drew = false;
    if (bunny_ok && !light && (force_bunny || (frame_no++ & 1) == 0)) {  // he moves at 30 fps; his picture stays in between
        u64 b = osGetTime();
        bunny_render();
        C2D_Prepare();
        force_bunny = false;
        bunny_ms = osGetTime() - b;
        drew = true;
    }
    perf_note(frame_ms, bunny_ms, drew);
    C2D_TextBufClear(text_buf);
    C2D_TargetClear(top_target, C(0, 0, 0, 255));
    C2D_TargetClear(bottom_target, C(0, 0, 0, 255));
    draw_top();
    C2D_SceneBegin(bottom_target);
    if (sheet) C2D_DrawImageAt(bg_bottom, 0, 0, 0, NULL, 1, 1);
    // the bar along the lower screen's bottom, like the 3DS's own system screens (Back sits in it)
    C2D_DrawRectangle(0, 212, 0, 320, 28, C(250, 248, 245, 255), C(250, 248, 245, 255), C(222, 216, 210, 255), C(222, 216, 210, 255));
    C2D_DrawRectSolid(0, 212, 0, 320, 1, C(200, 192, 184, 255));
    hint_cx = 160;
    hint_a = 0;
    hint_text = "Tap or use the D-Pad";
    if (bottom) bottom(arg);
    if (hint_a > 0.01f) text_center(hint_cx, 219, update_offer ? 0.38f : 0.42f, C(170, 163, 157, (u8)(255 * hint_a)), hint_text);
    if (black > 0) {  // ui_black: both screens fading out
        C2D_DrawRectSolid(0, 0, 0, 320, 240, C(0, 0, 0, (u8)(255 * black)));
        C2D_SceneBegin(top_target);
        C2D_DrawRectSolid(0, 0, 0, 400, 240, C(0, 0, 0, (u8)(255 * black)));
    }
    C3D_FrameEnd(0);
}

// Both screens go black, as when the 3DS restarts: a
// quick fade, then black until something is drawn again. ui_unblack() brings the screens back (an error to show).
void ui_black(void) {
    u64 start = osGetTime();
    while (black < 1 && aptMainLoop()) {
        black = (osGetTime() - start) / 250.0f;
        if (black > 1) black = 1;
        frame(NULL, NULL);
    }
    black = 1;
    frame(NULL, NULL);
    frame(NULL, NULL);  // (both buffers black)
}

void ui_unblack(void) { black = 0; }

// Start-up: black and silent, as if the 3DS were still opening the app, until the first screen to use (a choice, OK,
// the keyboard, the switcher). It used to show the Bunny standing still with an empty bubble while the start-up
// steps ran.
static bool start_black;

void ui_start_black(void) {
    start_black = true;
    black = 1;
    music_mute(true);
    frame(NULL, NULL);
    frame(NULL, NULL);
}

static void reveal(void) {
    if (!start_black) return;
    start_black = false;
    black = 0;
    music_mute(false);
}

void ui_reveal(void) { reveal(); }

// lays out one block of the bubble's (already wrapped) text, each line centred on x 200, starting at y0
static void bubble_layout(const char *text, float scale, float y0) {
    static char line[512], seg[512], blue[512];
    float line_h = C2D_FontGetInfo(ui_font)->lineFeed * scale, y = y0;
    for (const char *p = text; *p;) {
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, p, n);
        line[n] = 0;
        note_mark(line, blue);
        int first = bubble_runs;
        float x = 0;
        for (size_t a = 0; a < n && bubble_runs < BUBBLE_RUNS;) {
            size_t b = a;
            while (b < n && blue[b] == blue[a]) b++;
            memcpy(seg, line + a, b - a);
            seg[b - a] = 0;
            C2D_TextFontParse(&bubble_run[bubble_runs].t, ui_font, top_buf, seg);
            C2D_TextOptimize(&bubble_run[bubble_runs].t);
            float w, h;
            C2D_TextGetDimensions(&bubble_run[bubble_runs].t, scale, scale, &w, &h);
            bubble_run[bubble_runs].x = x;
            bubble_run[bubble_runs].y = y;
            bubble_run[bubble_runs].size = scale;
            bubble_run[bubble_runs].blue = blue[a];
            bubble_runs++;
            x += w;
            a = b;
        }
        for (int i = first; i < bubble_runs; i++) bubble_run[i].x += 200 - x / 2;  // centre the line
        y += line_h;
        if (!end) break;
        p = end + 1;
    }
}

static void top_refresh(void) {
    char version[24];
    snprintf(version, sizeof version, APP_UNSTABLE ? "v%s unstable" : "v%s", APP_VERSION);
    C2D_TextBufClear(top_buf);
    C2D_TextFontParse(&t_brand, ui_font, top_buf, "BadgeCade");
    C2D_TextFontParse(&t_version, ui_font, top_buf, version);
    C2D_TextFontParse(&t_title, ui_font, top_buf, top_title);
    C2D_TextOptimize(&t_brand);
    C2D_TextOptimize(&t_version);
    C2D_TextOptimize(&t_title);
    float brand_w, brand_h;
    C2D_TextGetDimensions(&t_brand, LOGO_TEXT, LOGO_TEXT, &brand_w, &brand_h);
    float logo_w = 36 * LOGO_BADGE + 4 + brand_w;
    top_badge_x = 200 - logo_w / 2;
    top_brand_x = top_badge_x + 36 * LOGO_BADGE + 4;
    float version_w, version_h;
    C2D_TextGetDimensions(&t_version, VERSION_SIZE, VERSION_SIZE, &version_w, &version_h);
    top_version_x = 390 - version_w;
    // the bubble: the title, and what he says under it when it all fits in 3 lines; otherwise the words go on the sign
    wrap_to_width(top_raw, top_body, sizeof top_body, 0.5f, 300);
    C2D_TextFontParse(&t_body, ui_font, top_buf, top_body);
    C2D_TextOptimize(&t_body);
    float w;
    title_h = body_h = 0;
    if (*top_title) C2D_TextGetDimensions(&t_title, 0.56f, 0.56f, &w, &title_h);
    if (*top_body) C2D_TextGetDimensions(&t_body, 0.5f, 0.5f, &w, &body_h);
    int lines = (*top_title ? wrapped_lines(top_title, 100000) : 0) + (*top_body ? wrapped_lines(top_body, 100000) : 0);
    top_sign = *top_body && lines > 3;
    bubble_runs = 0;
    if (*top_title) bubble_layout(top_title, 0.56f, 0);
    if (*top_body && !top_sign) bubble_layout(top_body, 0.5f, title_h + 2);
    float words = title_h + (*top_body && !top_sign ? 2 + body_h : 0);
    bubble_mid = 38 + words + 14;
    if (bubble_mid < 70) bubble_mid = 70;
    bubble_side = bubble_mid - 26;
    if (top_sign) {
        // the sign under the bubble; its words get smaller until they fit (the newest lines win when even the
        // smallest don't: ui_say adds lines at the end)
        sign_y = bubble_mid + 6;
        float room = 236 - 8 - 6 - (sign_y + 46);
        const char *from = top_raw;
        for (;;) {
            float h = 0;
            for (note_scale = 0.52f; note_scale > 0.335f; note_scale -= 0.02f) {
                h = note_layout(from, note_scale);
                if (h <= room) break;
            }
            if (h <= room) break;
            const char *next = strchr(from, '\n');
            if (!next) next = strchr(from, ' ');
            if (!next) break;
            from = next + 1;
        }
        for (int i = 0; i < note_runs; i++) C2D_TextOptimize(&note_run[i].t);
    }
}

static volatile bool work_running;  // ui_work: the job's thread only leaves numbers; all drawing stays on the main thread
// the start-up check's own thread (main.c bg_run): it never draws, and leaves ui_work's bar alone
static __thread bool quiet;
void ui_quiet(bool on) { quiet = on; }
// the main screen comes back (UI_WAKE) when this turns true: the background check found something new
static volatile bool *wake;
void ui_wake_on(volatile bool *flag) { wake = flag; }

void ui_top(const char *title, const char *fmt, ...) {
    if (work_running || quiet) return;
    static char raw[sizeof top_body];
    wrap_to_width(title ? title : "", top_title, sizeof top_title, 0.56f, 300);
    top_changed = osGetTime();
    top_raw[0] = 0;
    if (fmt && *fmt) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(raw, sizeof raw, fmt, args);
        va_end(args);
        snprintf(top_raw, sizeof top_raw, "%s", raw);
    }
    // the Bunny says it: a talking move (one picked for the moment, or the next of his
    // everyday ones) and his mouth going for about as long as it takes to read
    static const char *moves[] = {"TalkNod_M00", "TalkGladSmile_M00", "TalkRecommend_M00", "TalkEarnest_M00", "TalkGrin_M00"};
    static int turn;
    if (bunny_ok) {
        bunny_act(next_move ? next_move : moves[turn++ % 5]);
        float seconds = (strlen(top_title) + strlen(top_raw)) / 28.0f;
        bunny_talk(seconds < 1 ? 1 : seconds > 4 ? 4 : seconds);
    }
    next_move = NULL;
    top_refresh();
    force_bunny = true;
    frame(NULL, NULL);
}

void ui_mood(const char *move) { next_move = move; }

void ui_say(const char *fmt, ...) {
    if (quiet) return;
    char line[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    // keep the card from overflowing: drop the oldest lines
    size_t lines = 0;
    for (const char *p = top_raw; *p; p++) lines += *p == '\n';
    while (lines >= 10) {
        char *next = strchr(top_raw, '\n');
        if (!next) break;
        memmove(top_raw, next + 1, strlen(next + 1) + 1);
        lines--;
    }
    if (*top_raw) strncat(top_raw, "\n", sizeof top_raw - strlen(top_raw) - 1);
    strncat(top_raw, line, sizeof top_raw - strlen(top_raw) - 1);
    if (bunny_ok) bunny_talk(1.0f);
    top_refresh();
    frame(NULL, NULL);
}

struct progress { const char *what; double done, total, speed_kib; };  // total < 0: finished
#define WORDS_IN_MS 400  // (they take 180 ms, after the bubble)
#define READ_MS 5000  // a quick download's screen stays up this long, so it can be read

static void draw_progress(void *arg) {
    struct progress *p = arg;
    rounded(15, 69, 290, 102, 11, C(214, 206, 198, 255));
    rounded(16, 70, 288, 100, 10, WHITE);
    text(30, 82, 0.55f, INK, 260, p->what);
    rounded(30, 120, 260, 18, 9, C(225, 218, 211, 255));
    float fraction = p->total > 0 ? (float)(p->done / p->total) : p->total < 0 ? 1 : 0;
    if (fraction > 1) fraction = 1;
    if (fraction > 0.04f) rounded(30, 120, 260 * fraction, 18, 9, ORANGE);
    if (p->total > 0) {
        char size[48];
        if (p->speed_kib > 0)
            snprintf(size, sizeof size, "%.1f / %.1f MB  %.0f KB/s", p->done / 1e6, p->total / 1e6, p->speed_kib);
        else
            snprintf(size, sizeof size, "%.1f / %.1f MB", p->done / 1e6, p->total / 1e6);
        text_center(160, 144, 0.45f, DIMMED, size);
    }
}

static volatile bool work_closed;
bool ui_work_closed(void) { return work_closed; }

static volatile int work_steps, work_done;
static volatile float work_part;

void ui_progress(const char *what, double done, double total, double speed_kib) {
    if (quiet) return;
    if (work_running) {
        work_part = total > 0 ? (float)(done / total) : 0;
        return;
    }
    struct progress p = {what, done, total, speed_kib};
    light = true;
    frame(draw_progress, &p);
    light = false;
}

void ui_hold(const char *what, u64 since) {
    if (work_running || quiet) return;
    struct progress p = {what, 0, -1, 0};
    while (osGetTime() - since < READ_MS && aptMainLoop()) frame(draw_progress, &p);
}

void ui_work_steps(int steps) { if (!quiet) work_steps = steps; }

void ui_work_tick(void) {
    if (!work_running || quiet) return;
    work_done = work_done + 1;
    work_part = 0;
}

static void draw_work(void *arg) {
    float fraction = *(float *)arg;
    char percent[8];
    snprintf(percent, sizeof percent, "%d%%", (int)(fraction * 100 + 0.5f));
    text_center(160, 150, 0.5f, INK, percent);
    rounded(30, 172, 260, 18, 9, C(225, 218, 211, 255));
    if (fraction > 0.04f) rounded(30, 172, 260 * fraction, 18, 9, ORANGE);
}

// a wait with no steps to count (ui_wait): three dots hop in turn, so the lower screen shows it's busy
static void draw_waiting(void *arg) {
    (void)arg;
    float t = (osGetTime() % 1200) / 1200.0f;
    for (int i = 0; i < 3; i++) {
        float phase = t * 3 - i;
        float hop = phase > 0 && phase < 1 ? sinf(phase * (float)M_PI) * 10 : 0;
        rounded(136 + i * 20 - 6, 150 - hop - 6, 12, 12, 6, ORANGE);
    }
}

struct work { void (*job)(void *); void *arg; volatile bool finished; };

static void work_thread(void *arg) {
    struct work *w = arg;
    w->job(w->arg);
    w->finished = true;
}

#define HOP_MS 2500  // a check: he hops this long at most, then stands and waits
#define LOADING_MUSIC_AFTER_MS 800  // a quick check doesn't flip the music back and forth

static void work_run(void (*job)(void *), void *arg, const char *jump) {
    struct work w = {job, arg, false};
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    work_steps = work_done = 0;
    work_part = 0;
    work_closed = false;
    work_running = true;
    // ahead of this thread: the job (downloads, installs, patches: mostly waiting on the SD card, the network or the
    // system) goes as fast as it can, and the screen is drawn whenever it waits. It used to run behind the drawing
    // and only got the gaps between frames: a 510 KB install took ~20 s on a 3DS
    Thread thread = threadCreate(work_thread, &w, 128 * 1024, priority > 0x19 ? priority - 1 : priority, -1, false);
    if (!thread) {  // no room for a thread: the same work, with him standing still
        work_running = false;
        frame(NULL, NULL);
        job(arg);
        return;
    }
    // While he waits he stands in his waiting pose: he used to change gesture every 5 s (nod, clap,
    // point, grin) with nothing to say, and hop all through a check; on the longer steps that was a
    // stream of animations. A check still starts with a few hops.
    u64 started = osGetTime();
    float shown = 0;
    bool open = true, loading_music = false;
    if (bunny_ok && jump) bunny_act(jump);
    while (!w.finished) {
        if (open) open = aptMainLoop();  // closing: stop drawing, wait for the job below
        if (!open) { work_closed = true; svcSleepThread(50000000LL); continue; }
        float target = work_steps > 0 ? (work_done + work_part) / work_steps : 0;
        if (target > 1) target = 1;
        shown += (target - shown) * 0.12f;
        if (bunny_ok && jump && osGetTime() - started < HOP_MS && !bunny_acting()) bunny_act(jump);  // a few hops, then he waits
        if (!loading_music && (jump || osGetTime() - started >= LOADING_MUSIC_AFTER_MS)) {  // a check: straight away
            music_loading(true);
            loading_music = true;
        }
        frame(jump ? draw_waiting : draw_work, &shown);
        svcSleepThread(1000000LL);  // whatever the frame took, the job gets its turn
    }
    threadJoin(thread, U64_MAX);
    threadFree(thread);
    // the bar glides to where the job ended (100% when every step ran) before the next screen
    if (!jump && open) {
        float target = work_steps > 0 ? (float)work_done / work_steps : 1;
        if (target > 1) target = 1;
        for (u64 until = osGetTime() + 600; shown < target - 0.005f && osGetTime() < until && (open = aptMainLoop());) {
            shown += (target - shown) * 0.25f + 0.004f;
            if (shown > target) shown = target;
            frame(draw_work, &shown);
        }
    }
    work_running = false;
    if (loading_music) music_loading(false);
    // a quick check still gets one whole jump (up to 2 s) before he talks again
    for (u64 until = osGetTime() + 2000; open && bunny_ok && jump && bunny_acting() && osGetTime() < until;)
        if ((open = aptMainLoop())) frame(NULL, NULL);
    // the bar gets to the end before anything else comes up
    for (int i = 0; open && work_steps > 0 && i < 30; i++) {
        shown += (1 - shown) * 0.2f;
        if (i == 29) shown = 1;
        frame(draw_work, &shown);
    }
}

void ui_work(void (*job)(void *), void *arg) { work_run(job, arg, NULL); }

void ui_wait(void (*job)(void *), void *arg) { work_run(job, arg, "ActNotice_M00"); }

bool ui_quit_requested(void) {
    hidScanInput();
    return !aptMainLoop() || (hidKeysDown() & KEY_START);
}

struct choice {
    const char *question;
    const char **options;
    int count, at;
    C2D_Text q, opt[16];
    float opt_w[16], opt_size[16];
    float card_y, card;           // the question card: top and height (0: none)
    float list_top, list_h;       // the part of the screen the buttons show in
    float scroll, target, speed;  // pixels scrolled now, where it's gliding to, and the flick's speed
    float hl;                     // the highlight, gliding to the chosen button (its index, fractional)
    int back;                     // the option shown as the red X in the corner ("Back"/"Exit"), or -1
    float bh;                     // this list's button height (0: the usual BUTTON_H; the switcher's are smaller)
    float upd_hot;                // the Update button's glow
    float back_hot;               // its glow when the D-pad is on it, 0..1
    float appear;                 // the list fading and sliding in, 0..1
};

#define BUTTON_H 32
#define BUTTON_GAP 6
#define BUTTON_STEP (BUTTON_H + BUTTON_GAP)
#define BH(c) ((c)->bh > 0 ? (c)->bh : BUTTON_H)
#define BSTEP(c) (BH(c) + ((c)->bh > 0 ? 6 : BUTTON_GAP))
#define SCREEN_TOP 12
#define LIST_BOTTOM 204   // above the bar along the bottom
#define CARD_GAP 10       // between the question card and the buttons
#define BAR_X 304         // the scroll bar, right of the buttons
#define BACK_R 40         // the red X: a quarter circle tucked into the lower left corner, like the HOME Menu's
#define BACK_CX 0
#define BACK_CY 240
#define BACK_X_AT 15      // where its X sits
#define BACK_Y_AT 225
#define BACK_TOP 203      // lists stop above it (the buttons start at x 16, where the curve is at y ~204)

static float list_height(const struct choice *c) { return c->count * BSTEP(c) - (BSTEP(c) - BH(c)); }
static bool scrolls(const struct choice *c) { return list_height(c) > c->list_h + 0.5f; }
static float max_scroll(const struct choice *c) { return scrolls(c) ? list_height(c) - c->list_h : 0; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// keep the chosen button fully on screen
static void scroll_to(struct choice *c, int i) {
    float y = i * BSTEP(c);
    if (y < c->target) c->target = y;
    if (y + BH(c) > c->target + c->list_h) c->target = y + BH(c) - c->list_h;
    c->target = clampf(c->target, 0, max_scroll(c));
}

// draw only inside the list (the lower screen is 320x240, stored turned on its side)
// The box is kept on the screen: a scrolling list with the red X runs to the screen's bottom edge, and
// its shadow's 3 px past 240 made 240 - (y + h) negative, which as a u32 wrapped round to a huge number,
// so nothing in the list was drawn while its buttons still took taps. That hit More options once
// ScribbleLit moved in (its extra button makes the list scroll).
static void clip(float x, float y, float w, float h) {
    float x0 = clampf(x, 0, 320), x1 = clampf(x + w, 0, 320), y0 = clampf(y, 0, 240), y1 = clampf(y + h, 0, 240);
    C2D_Flush();
    C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)(240 - y1), (u32)(320 - x1), (u32)(240 - y0), (u32)(320 - x0));
}

static void unclip(void) {
    C2D_Flush();
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}

// Back (or Exit): a small grey button in the bar along the bottom, like the 3DS's own screens
void ui_update_button(bool on) { update_offer = on; }

static void draw_update(float a, float hot) {
    if (hot > 0.01f) rounded(237, 214, 78, 24, 12, fade(HEADER, hot * a));  // the D-pad is on it
    rounded_shaded(240, 217, 72, 18, 9, fade(C(255, 160, 70, 255), a), fade(ORANGE_DARK, a), fade(C(200, 80, 0, 255), a));
    text_center(276, 219, 0.42f, fade(WHITE, a), "Update");
}

static void draw_back(float a, float hot, const char *label) {
    hint_cx = 198;  // the hint moves over: the middle of the bar right of Back
    if (hot > 0.01f) rounded(5, 214, 74, 24, 12, fade(ORANGE, hot * a));  // the D-pad is on it
    rounded_shaded(8, 217, 68, 18, 9, fade(C(214, 210, 206, 255), a), fade(C(178, 173, 168, 255), a), fade(C(150, 145, 140, 255), a));
    text_center(42, 219, 0.42f, fade(C(70, 66, 62, 255), a), label);
}

static bool on_back(touchPosition t) { return t.px < 84 && t.py >= 210; }
static bool on_update(touchPosition t) { return update_offer && t.px >= 234 && t.py >= 210; }

static void draw_choice(void *arg) {
    struct choice *c = arg;
    float a = c->appear > 0 ? c->appear : 1, rise = (1 - a) * 10;  // fresh lists fade in and slide up a little
    hint_a = a;
    if (c->card > 0) {
        rounded(11, c->card_y + rise - 1, 298, c->card + 2, 11, fade(C(214, 206, 198, 255), a));
        rounded(12, c->card_y + rise, 296, c->card, 10, fade(WHITE, a));
        draw_cached(&c->q, 24, c->card_y + 9 + rise, 0.52f, fade(INK, a), 272);
    }
    bool bar = scrolls(c);
    float x = bar ? 16 : 20, width = bar ? 280 : 280;
    if (bar) clip(0, c->list_top, 320, c->list_h + 3);  // + the buttons' shadow
    for (int i = 0; i < c->count; i++) {  // the buttons
        float y = c->list_top + i * BSTEP(c) - c->scroll + rise;
        if (y + BH(c) + 2 < c->list_top || y > c->list_top + c->list_h + rise) continue;
        rounded(x, y + 2, width, BH(c), 8, C(0x2b, 0x21, 0x18, (u8)(40 * a)));
        rounded_shaded(x, y, width, BH(c), 8, fade(WHITE, a), fade(C(234, 228, 222, 255), a), fade(C(200, 190, 182, 255), a));
    }
    if (c->at >= 0 && c->at < c->count) {  // the highlight, gliding from button to button
        float y = c->list_top + c->hl * BSTEP(c) - c->scroll + rise;
        rounded_shaded(x, y, width, BH(c), 8, fade(C(255, 160, 70, 255), a), fade(ORANGE_DARK, a), fade(C(200, 80, 0, 255), a));
    }
    for (int i = 0; i < c->count; i++) {  // their words: white on the highlight
        float y = c->list_top + i * BSTEP(c) - c->scroll + rise;
        if (y + BH(c) + 2 < c->list_top || y > c->list_top + c->list_h + rise) continue;

        float near = c->at >= 0 && c->at < c->count ? 1 - fabsf(c->hl - i) : 0;
        u32 ink = near > 0.5f ? WHITE : INK;
        C2D_DrawText(&c->opt[i], C2D_WithColor, x + width / 2 - c->opt_w[i] / 2, y + (BH(c) - 16) / 2, 0,
                     c->opt_size[i], c->opt_size[i], fade(ink, a));
    }
    if (bar) {
        unclip();
        float track = c->list_h, thumb = track * c->list_h / list_height(c);
        if (thumb < 24) thumb = 24;
        float y = c->list_top + (track - thumb) * c->scroll / max_scroll(c);
        rounded(BAR_X, c->list_top, 8, track, 4, C(0x2b, 0x21, 0x18, 40));
        rounded(BAR_X, y, 8, thumb, 4, ORANGE);
    }
    if (c->back >= 0) draw_back(a, c->back_hot, c->options[c->back]);
    if (update_offer) {
        draw_update(a, c->upd_hot);
        hint_cx = c->back >= 0 ? 158 : 122;  // between the two
    }
}

// the button a tap picks: pressed and let go on the same one (-1 = none); the scroll doesn't move during a tap
static int tapped(const struct choice *c, float top, int count, touchPosition from, touchPosition to) {
    int hit[2];
    touchPosition t[2] = {from, to};
    for (int k = 0; k < 2; k++) {
        float at = t[k].py - top + c->scroll;
        int i = at < 0 ? -1 : (int)(at / BSTEP(c));
        bool in = t[k].px >= 16 && t[k].px < BAR_X - 6 && t[k].py >= top && t[k].py <= top + c->list_h;
        hit[k] = in && i >= 0 && i < count && at - i * BSTEP(c) <= BH(c) ? i : -1;
    }
    return hit[0] == hit[1] ? hit[0] : -1;
}

int ui_choose(const char *question, const char **options, int count) {
    reveal();
    struct choice c = {question, options, count, 0};
    c.appear = 0.01f;
    if (count > 16) count = c.count = 16;
    c.back = -1;
    if (count >= 2 && (!strcmp(options[count - 1], "Back") || !strcmp(options[count - 1], "Exit"))) {
        c.back = count - 1;  // the red X in the corner, not a button in the list
        count = c.count = count - 1;
    }
    float list_bottom = LIST_BOTTOM;  // the red X floats over the list's corner, it doesn't shorten it
    // lay the text out once, not every frame
    C2D_TextBufClear(choice_buf);
    for (int i = 0; i < count; i++) {
        float h;
        C2D_TextFontParse(&c.opt[i], ui_font, choice_buf, options[i]);
        C2D_TextOptimize(&c.opt[i]);
        c.opt_size[i] = 0.55f;
        C2D_TextGetDimensions(&c.opt[i], c.opt_size[i], c.opt_size[i], &c.opt_w[i], &h);
        if (c.opt_w[i] > 256) {
            c.opt_size[i] *= 256 / c.opt_w[i];
            c.opt_w[i] = 256;
        }
    }
    float card = 0;
    if (question && *question) {
        float w, h;
        C2D_TextFontParse(&c.q, ui_font, choice_buf, question);
        C2D_TextOptimize(&c.q);
        C2D_TextGetDimensions(&c.q, 0.52f, 0.52f, &w, &h);
        int lines = 1 + (int)(w / 262);
        for (const char *p = question; *p; p++) lines += *p == '\n';
        card = 18 + lines * h + 4;
        if (card > 120) card = 120;
    }
    // the question and the buttons are one group: centred when it all fits, else the buttons scroll under the card
    float room = list_bottom - SCREEN_TOP - (card > 0 ? card + CARD_GAP : 0);
    if (c.back >= 0 && list_height(&c) > room) {  // a list that scrolls runs on down to the bar
        list_bottom = 210;
        room = list_bottom - SCREEN_TOP - (card > 0 ? card + CARD_GAP : 0);
    }
    float buttons = list_height(&c);
    c.list_h = buttons < room ? buttons : room;
    float group = (card > 0 ? card + CARD_GAP : 0) + c.list_h;
    float top = SCREEN_TOP + (list_bottom - SCREEN_TOP - group) / 2;
    if (count == 1 && card == 0) top = list_bottom - BH(&c);  // a lone Next / OK stays at the bottom, as before
    c.card = card;
    c.card_y = top;
    c.list_top = top + (card > 0 ? card + CARD_GAP : 0);
    int result = -1;
    bool held = false, dragged = false;
    touchPosition start = {0}, last = {0};
    float start_scroll = 0, prev_y = 0;
    u64 repeat_at = 0;  // holding Up or Down keeps moving: after 0.4 s, then every 0.11 s
    while (aptMainLoop()) {
        // glide toward where the list is going; a flick slows down by itself
        if (!held && c.speed != 0) {
            c.target = clampf(c.target + c.speed, 0, max_scroll(&c));
            c.speed *= 0.90f;
            if (c.speed > -0.3f && c.speed < 0.3f) c.speed = 0;
        }
        c.scroll += (c.target - c.scroll) * (held ? 1.0f : 0.28f);
        if (c.scroll - c.target < 0.4f && c.target - c.scroll < 0.4f) c.scroll = c.target;
        if (c.at < count) c.hl += (c.at - c.hl) * 0.35f;  // the highlight glides
        c.back_hot += ((c.at == count && c.back >= 0 ? 1.0f : 0.0f) - c.back_hot) * 0.3f;
        c.upd_hot += ((update_offer && c.at == count + (c.back >= 0) ? 1.0f : 0.0f) - c.upd_hot) * 0.3f;
        c.appear += (1 - c.appear) * 0.22f;         // the list fades in
        frame(draw_choice, &c);
        if (wake && *wake && !held) { result = UI_WAKE; break; }
        hidScanInput();
        u32 down = hidKeysDown(), now = hidKeysHeld(), repeat = down & (KEY_UP | KEY_DOWN);
        u64 ms = osGetTime();
        if (repeat) repeat_at = ms + 400;
        else if ((now & (KEY_UP | KEY_DOWN)) && repeat_at && ms >= repeat_at) {
            repeat = now & (KEY_UP | KEY_DOWN);
            repeat_at = ms + 110;
        } else if (!(now & (KEY_UP | KEY_DOWN))) repeat_at = 0;
        bool held_key = !(down & (KEY_UP | KEY_DOWN));  // a held key stops at the ends; a press wraps round
        int places = count + (c.back >= 0);  // the red X comes after the last button
        int upd = update_offer ? places++ : -1;  // then Update, in the bar's right corner
        if ((down & KEY_RIGHT) && upd >= 0) c.at = upd;
        if ((down & KEY_LEFT) && c.at == upd) c.at = c.back >= 0 ? count : 0;
        if (repeat & KEY_DOWN) {
            c.at = c.at + 1 < places ? c.at + 1 : held_key ? places - 1 : 0;
            c.speed = 0; if (c.at < count) scroll_to(&c, c.at);
        }
        if (repeat & KEY_UP) {
            c.at = c.at > 0 ? c.at - 1 : held_key ? 0 : places - 1;
            c.speed = 0; if (c.at < count) scroll_to(&c, c.at);
        }
        if ((down & KEY_A) && c.at == upd) { result = UI_UPDATE; break; }
        if (!TOUCH_ON && c.back >= 0 && (down & KEY_TOUCH)) {  // taps are off, but Back / Exit can be tapped
            touchPosition tp;
            hidTouchRead(&tp);
            if (on_back(tp)) { result = c.back; break; }
        }
        if (down & KEY_A) { result = c.at < count ? c.at : c.back; break; }
        if (down & KEY_B) break;
        if (TOUCH_ON && (now & KEY_TOUCH)) {
            hidTouchRead(&last);
            if (!held) {
                held = true; dragged = false; start = last; start_scroll = c.target; prev_y = last.py; c.speed = 0;
            }
            if (scrolls(&c)) {
                if (start.px >= BAR_X - 6) {  // on the bar: the list follows the finger
                    float frac = clampf((last.py - c.list_top) / c.list_h, 0, 1);
                    c.target = c.scroll = frac * max_scroll(&c);
                    dragged = true;
                } else if (abs(last.py - start.py) > 6 || dragged) {  // dragging the buttons, pixel by pixel
                    dragged = true;
                    c.target = c.scroll = clampf(start_scroll - (last.py - start.py), 0, max_scroll(&c));
                    c.speed = prev_y - last.py;  // how fast the finger moves: the flick when it lets go
                }
            }
            prev_y = last.py;
        } else if (held) {  // let go: a tap picks the button under it, a flick keeps the list going a bit
            held = false;
            if (!dragged) {
                c.speed = 0;
                if (c.back >= 0 && on_back(last) && on_back(start)) { result = c.back; break; }
                if (on_update(last) && on_update(start)) { result = UI_UPDATE; break; }
                int i = tapped(&c, c.list_top, count, start, last);
                if (i >= 0) { result = i; break; }
            }
        }
    }
    if (result != -1 && result != UI_WAKE) music_click();  // the tap or press that picked it
    return result;
}

bool ui_yes(const char *question) {
    const char *options[] = {"Yes", "No"};
    return ui_choose(question, options, 2) == 0;
}

void ui_ok(const char *fmt, ...) {
    // one button, labelled with the text ("Next", "OK", "Try again")
    char label[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(label, sizeof label, fmt, args);
    va_end(args);
    const char *options[] = {label};
    while (ui_choose("", options, 1) != 0 && aptMainLoop()) {}
}

bool ui_keyboard(const char *hint, char *out, size_t size, bool password) {
    reveal();
    // the keyboard stops the top screen where it is: the Bunny's words must have faded in, or the player types next to an
    while (!quiet && osGetTime() - top_changed < WORDS_IN_MS && aptMainLoop()) frame(NULL, NULL);
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, (int)size - 1);
    swkbdSetHintText(&kb, hint);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    if (password) swkbdSetPasswordMode(&kb, SWKBD_PASSWORD_HIDE_DELAY);
    if (*out && !password) swkbdSetInitialText(&kb, out);
    char buffer[128] = {0};
    SwkbdButton button = swkbdInputText(&kb, buffer, sizeof(buffer));
    if (button != SWKBD_BUTTON_CONFIRM) return false;
    snprintf(out, size, "%s", buffer);
    return true;
}

// ---- the mode switcher (see ui.h)
#define TILE 66   // bigger squares
#define TILE_Y 4
#define TILE_LABEL_Y (TILE_Y + TILE + 3)
#define SW_LIST_TOP 96   // three 32 px buttons still end at LIST_BOTTOM
#define SW_CONFIRM_Y 217   // Confirm: in the bottom bar, right of Back
#define SW_CONFIRM_X 168
#define SW_CONFIRM_W 144
#define SW_CONFIRM_H 18
static const float tile_x[3] = {27, 127, 227};  // Nintendo, BadgeCade, Pretendo (centres 60, 160, 260)

struct sw_screen {
    UiSwitch *sw;
    struct choice c;
    int row, col;     // focus: row 0 the squares (col 0..2), 1 the list, 2 Confirm
    float pick[3];    // each square's "picked" look, gliding 0..1
    float conf;       // Confirm sliding in, 0..1
    float pulse;      // the D-pad cursor's glow
};

static bool sw_changed(const UiSwitch *sw) {
    return sw->mode != sw->cur_mode || sw->badgecade != sw->cur_badgecade || sw->proxy != sw->cur_proxy;
}
static bool sw_picked(const UiSwitch *sw, int i) { return i == 1 ? sw->badgecade || sw->proxy : sw->mode == (i == 0 ? 0 : 1); }

static u32 with_alpha(u32 color, float a) {
    u32 alpha = (u32)(clampf(a, 0, 1) * ((color >> 24) & 0xFF));
    return (color & 0x00FFFFFF) | (alpha << 24);
}

static void draw_tile(struct sw_screen *s, int i) {
    float p = s->pick[i], size = TILE * (0.92f + 0.08f * p);
    float cx = tile_x[i] + TILE / 2, cy = TILE_Y + TILE / 2;
    float x = cx - size / 2, y = cy - size / 2, scale = size / 56.0f;  // the logos were sized for 56 px squares
    bool focused = s->row == 0 && s->col == i;
    // the D-pad cursor: a glow outside the picked ring (it was the ring's size, so a picked tile hid it: the cursor
    // only showed on unpicked tiles)
    // picked: a slim orange line; the D-pad cursor a soft white glow outside it
    if (focused) rounded(x - 5, y - 5, size + 10, size + 10, 19, with_alpha(WHITE, 0.35f + 0.35f * s->pulse));
    rounded(x + 1, y + 3, size, size, 15, C(0x2b, 0x21, 0x18, (u8)(60 + 40 * p)));   // shadow
    rounded(x - 2, y - 2, size + 4, size + 4, 17, with_alpha(ORANGE, p));
    u32 bgc = i == 0 ? C(0xe6, 0x00, 0x12, 255) : i == 1 ? CREAM : C(0x1b, 0x1f, 0x3b, 255);
    rounded(x, y, size, size, 15, bgc);
    if (sheet) {
        if (i == 0) C2D_DrawImageAt(logo_nintendo, cx - 26 * scale, cy - 6.5f * scale, 0, NULL, 0.41f * scale, 0.41f * scale);  // the wordmark
        if (i == 1) C2D_DrawImageAt(badge, cx - 24 * scale, cy - 24 * scale, 0, NULL, 0.755f * scale, 0.755f * scale);
        if (i == 2) C2D_DrawImageAt(logo_pretendo, cx - 24 * scale, cy - 24 * scale, 0, NULL, 1.0f * scale, 1.0f * scale);
    }
    rounded(x, y, size, size, 15, C(0x14, 0x0c, 0x06, (u8)(150 * (1 - p))));        // not picked: clearly dimmed
    // the label, a pill under the square
    const char *label = i == 0 ? "Nintendo" : i == 2 ? "Pretendo"
                      : s->sw->badgecade ? "BadgeCade On" : s->sw->proxy ? "BC (proxy)" : "BadgeCade Off";
    rounded(cx - 40, TILE_LABEL_Y, 80, 17, 8, p > 0.5f ? with_alpha(ORANGE_DARK, 0.4f + 0.6f * p) : C(0x2b, 0x21, 0x18, 110));
    text_center(cx, TILE_LABEL_Y + 2, 0.42f, WHITE, label);
}

static void draw_switcher(void *arg) {
    struct sw_screen *s = arg;
    rounded(8, 0, 304, TILE_LABEL_Y + 20, 14, C(0x2b, 0x21, 0x18, 34));  // a soft panel behind the squares
    for (int i = 0; i < 3; i++) draw_tile(s, i);
    int keep = s->row == 1 ? s->c.at : -1;
    s->c.at = keep;
    bool offer = update_offer;
    update_offer = false;  // the switcher draws Update itself (it shares the corner with Confirm)
    draw_choice(&s->c);
    update_offer = offer;
    hint_a = 1 - s->conf;  // the hint makes room for Confirm and restart
    hint_text = "Tap or use the D-Pad";
    if (update_offer && s->conf < 0.99f) {  // Update, until Confirm takes the corner
        draw_update(1 - s->conf, s->row == 2 && !sw_changed(s->sw) ? 1 : 0);
        hint_cx = s->c.back >= 0 ? 158 : 122;
    }
    if (s->conf > 0.01f) {
        // in the bar along the bottom, on the right (like the 3DS's own "Open"), sliding up into it
        float y = SW_CONFIRM_Y + (1 - s->conf) * 30;
        bool on = s->row == 2;
        if (on) rounded(SW_CONFIRM_X - 3, y - 3, SW_CONFIRM_W + 6, SW_CONFIRM_H + 6, 13, with_alpha(ORANGE, s->conf));
        // the same grey pill as Back, orange ring when picked
        rounded_shaded(SW_CONFIRM_X, y, SW_CONFIRM_W, SW_CONFIRM_H, 9, with_alpha(C(214, 210, 206, 255), s->conf),
                       with_alpha(C(178, 173, 168, 255), s->conf), with_alpha(C(150, 145, 140, 255), s->conf));
        text_center(SW_CONFIRM_X + SW_CONFIRM_W / 2, y + 2, 0.42f, with_alpha(C(70, 66, 62, 255), s->conf), "Confirm and restart");
    }
}

static void sw_layout(struct sw_screen *s) {
    float bottom = LIST_BOTTOM;  // Confirm sits in the bar along the bottom: the list keeps its room
    s->c.list_top = SW_LIST_TOP;
    s->c.list_h = list_height(&s->c) < bottom - SW_LIST_TOP ? list_height(&s->c) : bottom - SW_LIST_TOP;
    s->c.target = clampf(s->c.target, 0, max_scroll(&s->c));
    if (s->c.scroll > s->c.target) s->c.scroll = s->c.target;
}

static void sw_animate(struct sw_screen *s) {
    for (int i = 0; i < 3; i++) s->pick[i] += ((sw_picked(s->sw, i) ? 1.0f : 0.0f) - s->pick[i]) * 0.25f;
    s->conf += ((sw_changed(s->sw) ? 1.0f : 0.0f) - s->conf) * 0.22f;
    s->pulse = 0.5f + 0.5f * sinf(osGetTime() / 260.0f);
}

static void sw_tap_tile(UiSwitch *sw, int i) {
    music_click();
    if (i == 0) sw->mode = 0;
    else if (i == 2) sw->mode = 1;
    // BadgeCade On (without the proxy) <-> Off: proxyless is the only way now (it used to go
    // Off -> "BC (proxy)" -> On). A 3DS still on the proxy shows "BC (proxy)" until tapped: then On.
    else if (sw->proxy) { sw->proxy = false; sw->badgecade = true; }
    else sw->badgecade = !sw->badgecade;
    if (i == 1) {  // said before Confirm: off means no Badge Arcade
        if (sw->badgecade) ui_top("BadgeCade on", "Badge Arcade works with this. Confirm to use it.");
        else ui_top("BadgeCade off", "Badge Arcade won't connect while it's off. Turn it back on here when you want to play.");
    }
}

int ui_switcher(UiSwitch *sw, const char **options, int count) {
    reveal();
    struct sw_screen s;
    memset(&s, 0, sizeof s);
    s.sw = sw;
    if (count > 16) count = 16;
    s.c.options = options;
    s.c.back = -1;
    s.c.bh = 0;  // the same buttons as every other list
    if (count >= 2 && (!strcmp(options[count - 1], "Back") || !strcmp(options[count - 1], "Exit"))) {
        s.c.back = count - 1;  // the red X in the corner
        count--;
    }
    s.c.count = count;
    s.c.at = -1;
    C2D_TextBufClear(choice_buf);
    for (int i = 0; i < count; i++) {
        float h;
        C2D_TextFontParse(&s.c.opt[i], ui_font, choice_buf, options[i]);
        C2D_TextOptimize(&s.c.opt[i]);
        s.c.opt_size[i] = 0.55f;
        C2D_TextGetDimensions(&s.c.opt[i], s.c.opt_size[i], s.c.opt_size[i], &s.c.opt_w[i], &h);
        if (s.c.opt_w[i] > 256) { s.c.opt_size[i] *= 256 / s.c.opt_w[i]; s.c.opt_w[i] = 256; }
    }
    s.col = sw->mode == 1 ? 2 : 0;
    for (int i = 0; i < 3; i++) s.pick[i] = sw_picked(sw, i) ? 1 : 0;
    int list_at = 0, result = -1;
    bool held = false, dragged = false;
    touchPosition start = {0}, last = {0};
    float start_scroll = 0;
    while (aptMainLoop()) {
        sw_animate(&s);
        sw_layout(&s);
        s.c.scroll += (s.c.target - s.c.scroll) * (held ? 1.0f : 0.28f);
        if (s.c.scroll - s.c.target < 0.4f && s.c.target - s.c.scroll < 0.4f) s.c.scroll = s.c.target;
        if (s.row == 1) s.c.at = list_at;
        s.c.hl += (list_at - s.c.hl) * 0.35f;
        s.c.back_hot += ((s.row == 3 ? 1.0f : 0.0f) - s.c.back_hot) * 0.3f;
        frame(draw_switcher, &s);
        if (wake && *wake && !sw_changed(sw)) { result = UI_WAKE; break; }  // (not while the player is picking)
        hidScanInput();
        u32 down = hidKeysDown(), now = hidKeysHeld();
        bool changed = sw_changed(sw);
        bool right = changed || update_offer;  // the bar's right corner: Confirm, or else Update
        if (down & KEY_B) break;
        if (s.row == 0) {
            if (down & KEY_LEFT) s.col = s.col > 0 ? s.col - 1 : 2;
            if (down & KEY_RIGHT) s.col = s.col < 2 ? s.col + 1 : 0;
            if (down & KEY_A) sw_tap_tile(sw, s.col);
            if (down & KEY_DOWN) { s.row = 1; list_at = 0; scroll_to(&s.c, 0); }
            if (down & KEY_UP && right) s.row = 2;
        } else if (s.row == 1) {
            if (down & KEY_DOWN) {
                if (list_at + 1 < count) { list_at++; scroll_to(&s.c, list_at); }
                else if (right) s.row = 2;
                else if (s.c.back >= 0) s.row = 3;
                else { s.row = 0; }
            }
            if (down & KEY_UP) {
                if (list_at > 0) { list_at--; scroll_to(&s.c, list_at); }
                else s.row = 0;
            }
            if (down & KEY_A) { result = list_at; break; }
        } else if (s.row == 3) {  // the red X
            if (down & KEY_UP) { s.row = 1; list_at = count - 1; scroll_to(&s.c, list_at); }
            if (down & KEY_DOWN) s.row = 0;
            if (down & KEY_RIGHT && right) s.row = 2;
            if (down & KEY_A) { result = s.c.back; break; }
        } else {
            if (!right) s.row = 0;
            if (down & KEY_LEFT && s.c.back >= 0) s.row = 3;
            if (down & KEY_UP) { s.row = 1; list_at = count - 1; scroll_to(&s.c, list_at); }
            if (down & KEY_DOWN) s.row = 0;
            if (down & KEY_A) { result = changed ? UI_CONFIRM : UI_UPDATE; break; }
        }
        if ((down & KEY_START) && changed) { result = UI_CONFIRM; break; }
        if (now & KEY_TOUCH) {  // icons, buttons, Back, Update and Confirm all take taps
            hidTouchRead(&last);
            if (!held) { held = true; dragged = false; start = last; start_scroll = s.c.target; }
            if (TOUCH_ON && start.py >= SW_LIST_TOP && start.py < SW_LIST_TOP + s.c.list_h && scrolls(&s.c)
                && (abs(last.py - start.py) > 6 || dragged)) {
                dragged = true;
                s.c.target = s.c.scroll = clampf(start_scroll - (last.py - start.py), 0, max_scroll(&s.c));
            }
        } else if (held) {
            held = false;
            if (dragged) continue;
            for (int i = 0; i < 3; i++)
                if (last.px >= tile_x[i] && last.px < tile_x[i] + TILE && last.py >= TILE_Y && last.py < TILE_LABEL_Y + 14) {
                    s.row = 0; s.col = i;
                    sw_tap_tile(sw, i);
                }
            if (s.c.back >= 0 && on_back(last) && on_back(start)) { result = s.c.back; break; }  // Back / Exit can be tapped too
            if (!TOUCH_ON) continue;
            if (changed && last.py >= 210 && last.px >= SW_CONFIRM_X - 6 && start.py >= 210 && start.px >= SW_CONFIRM_X - 6) {
                result = UI_CONFIRM;
                break;
            }
            if (!changed && on_update(last) && on_update(start)) { result = UI_UPDATE; break; }
            int i = tapped(&s.c, SW_LIST_TOP, count, start, last);
            if (i >= 0) { result = i; break; }
        }
    }
    if (result != -1 && result != UI_WAKE) music_click();  // the tap or press that picked it
    return result;
}
