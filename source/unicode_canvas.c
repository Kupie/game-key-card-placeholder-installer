#include "unicode_canvas.h"
#include <switch.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stddef.h>
#include <string.h>

enum { CanvasWidth = 1280, CanvasHeight = 720, MaxFaces = 6 };

static Framebuffer s_framebuffer;
static FT_Library s_library;
static FT_Face s_faces[MaxFaces];
static int s_face_sizes[MaxFaces];
static unsigned s_face_count;
static bool s_pl_ready, s_framebuffer_ready, s_ready;
static uint32_t *s_pixels;
static int s_stride;

/* An invalid byte becomes one replacement character; valid sequences advance
   as a whole, so measurement and truncation share the same boundaries. */
static uint32_t nextCodepoint(const unsigned char **cursor) {
    const unsigned char *p = *cursor;
    unsigned first = *p++;
    if (first < 0x80) { *cursor = p; return first; }
    unsigned count, minimum;
    uint32_t value;
    if (first >= 0xc2 && first <= 0xdf) {
        count = 1; minimum = 0x80; value = first & 0x1f;
    } else if (first >= 0xe0 && first <= 0xef) {
        count = 2; minimum = 0x800; value = first & 0x0f;
    } else if (first >= 0xf0 && first <= 0xf4) {
        count = 3; minimum = 0x10000; value = first & 0x07;
    } else { *cursor = p; return 0xfffd; }
    const unsigned char *next = p;
    for (unsigned i = 0; i < count; ++i) {
        if (!*next || (*next & 0xc0) != 0x80) {
            *cursor = p;
            return 0xfffd;
        }
        value = (value << 6) | (*next++ & 0x3f);
    }
    if (value < minimum || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff)) {
        *cursor = p;
        return 0xfffd;
    }
    *cursor = next;
    return value;
}

static FT_GlyphSlot loadGlyph(uint32_t codepoint, int size, bool render) {
    if (!s_face_count || size <= 0) return NULL;
    unsigned selected = 0;
    uint32_t wanted = codepoint;
    bool found = false;
    for (unsigned i = 0; i < s_face_count; ++i) {
        if (FT_Get_Char_Index(s_faces[i], wanted)) {
            selected = i;
            found = true;
            break;
        }
    }
    if (!found) wanted = '?';
    if (s_face_sizes[selected] != size) {
        if (FT_Set_Pixel_Sizes(s_faces[selected], 0, (FT_UInt)size)) return NULL;
        s_face_sizes[selected] = size;
    }
    if (FT_Load_Char(s_faces[selected], wanted,
            render ? FT_LOAD_RENDER | FT_LOAD_NO_AUTOHINT : FT_LOAD_DEFAULT))
        return NULL;
    return s_faces[selected]->glyph;
}

static int glyphAdvance(uint32_t codepoint, int size) {
    FT_GlyphSlot glyph = loadGlyph(codepoint, size, false);
    return glyph ? (int)(glyph->advance.x >> 6) : 0;
}

bool labCanvasInit(void) {
    if (s_ready) return true;
    if (R_FAILED(plInitialize(PlServiceType_User))) return false;
    s_pl_ready = true;
    if (FT_Init_FreeType(&s_library)) goto fail;
    const PlSharedFontType types[MaxFaces] = {
        PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified,
        PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional,
        PlSharedFontType_KO, PlSharedFontType_NintendoExt,
    };
    for (unsigned i = 0; i < MaxFaces; ++i) {
        PlFontData data = {0};
        if (R_FAILED(plGetSharedFontByType(&data, types[i])) || !data.address || !data.size)
            continue;
        FT_Face face = NULL;
        if (!FT_New_Memory_Face(s_library, data.address, data.size, 0, &face))
            s_faces[s_face_count++] = face;
    }
    if (!s_face_count) goto fail;
    if (R_FAILED(framebufferCreate(&s_framebuffer, nwindowGetDefault(),
            CanvasWidth, CanvasHeight, PIXEL_FORMAT_RGBA_8888, 2))) goto fail;
    s_framebuffer_ready = true;
    if (R_FAILED(framebufferMakeLinear(&s_framebuffer))) goto fail;
    s_ready = true;
    return true;
fail:
    labCanvasExit();
    return false;
}

void labCanvasExit(void) {
    if (s_pixels) labCanvasEnd();
    if (s_framebuffer_ready) framebufferClose(&s_framebuffer);
    s_framebuffer_ready = false;
    for (unsigned i = 0; i < s_face_count; ++i) FT_Done_Face(s_faces[i]);
    s_face_count = 0;
    memset(s_faces, 0, sizeof(s_faces));
    memset(s_face_sizes, 0, sizeof(s_face_sizes));
    if (s_library) FT_Done_FreeType(s_library);
    s_library = NULL;
    if (s_pl_ready) plExit();
    s_pl_ready = s_ready = false;
}

bool labCanvasBegin(uint32_t background) {
    if (!s_ready || s_pixels) return false;
    u32 pitch = 0;
    s_pixels = framebufferBegin(&s_framebuffer, &pitch);
    if (!s_pixels || pitch < CanvasWidth * sizeof(uint32_t)) {
        if (s_pixels) framebufferEnd(&s_framebuffer);
        s_pixels = NULL;
        return false;
    }
    s_stride = (int)(pitch / sizeof(uint32_t));
    for (int y = 0; y < CanvasHeight; ++y)
        for (int x = 0; x < CanvasWidth; ++x)
            s_pixels[y * s_stride + x] = background;
    return true;
}

void labCanvasEnd(void) {
    if (!s_pixels) return;
    framebufferEnd(&s_framebuffer);
    s_pixels = NULL;
}

void labCanvasRect(int x, int y, int width, int height, uint32_t color) {
    if (!s_pixels || width <= 0 || height <= 0) return;
    const int left = x < 0 ? 0 : x;
    const int top = y < 0 ? 0 : y;
    const int right = x + width > CanvasWidth ? CanvasWidth : x + width;
    const int bottom = y + height > CanvasHeight ? CanvasHeight : y + height;
    for (int row = top; row < bottom; ++row)
        for (int col = left; col < right; ++col)
            s_pixels[row * s_stride + col] = color;
}

static void drawGlyph(int x, int baseline, uint32_t codepoint, int size, uint32_t color) {
    if (!s_pixels) return;
    FT_GlyphSlot glyph = loadGlyph(codepoint, size, true);
    if (!glyph || glyph->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) return;
    const FT_Bitmap *bitmap = &glyph->bitmap;
    const int left = x + glyph->bitmap_left;
    const int top = baseline - glyph->bitmap_top;
    for (int row = 0; row < (int)bitmap->rows; ++row) {
        const int py = top + row;
        if (py < 0 || py >= CanvasHeight) continue;
        const unsigned char *source = bitmap->buffer +
            (bitmap->pitch >= 0 ? row * bitmap->pitch :
             ((int)bitmap->rows - row - 1) * -bitmap->pitch);
        for (int col = 0; col < (int)bitmap->width; ++col) {
            const int px = left + col;
            if (px < 0 || px >= CanvasWidth) continue;
            const unsigned coverage = source[col];
            uint32_t *destination = &s_pixels[py * s_stride + px];
            const uint32_t old = *destination;
            unsigned red = ((old & 0xff) * (255 - coverage) +
                (color & 0xff) * coverage) / 255;
            unsigned green = (((old >> 8) & 0xff) * (255 - coverage) +
                ((color >> 8) & 0xff) * coverage) / 255;
            unsigned blue = (((old >> 16) & 0xff) * (255 - coverage) +
                ((color >> 16) & 0xff) * coverage) / 255;
            *destination = RGBA8_MAXALPHA(red, green, blue);
        }
    }
}

int labCanvasMeasure(const char *utf8, int size) {
    if (!utf8) return 0;
    int width = 0;
    const unsigned char *cursor = (const unsigned char *)utf8;
    while (*cursor && *cursor != '\n') width += glyphAdvance(nextCodepoint(&cursor), size);
    return width;
}

void labCanvasText(int x, int baseline, const char *utf8, int size, uint32_t color) {
    if (!utf8) return;
    const unsigned char *cursor = (const unsigned char *)utf8;
    while (*cursor && *cursor != '\n') {
        const uint32_t codepoint = nextCodepoint(&cursor);
        drawGlyph(x, baseline, codepoint, size, color);
        x += glyphAdvance(codepoint, size);
    }
}

void labCanvasTextFit(int x, int baseline, const char *utf8, int size,
                      int max_width, uint32_t color) {
    if (!utf8 || max_width <= 0) return;
    if (labCanvasMeasure(utf8, size) <= max_width) {
        labCanvasText(x, baseline, utf8, size, color);
        return;
    }
    const int ellipsis = glyphAdvance(0x2026, size);
    int width = 0;
    const unsigned char *cursor = (const unsigned char *)utf8;
    while (*cursor && *cursor != '\n') {
        const unsigned char *next = cursor;
        const uint32_t codepoint = nextCodepoint(&next);
        const int advance = glyphAdvance(codepoint, size);
        if (width + advance + ellipsis > max_width) break;
        drawGlyph(x + width, baseline, codepoint, size, color);
        width += advance;
        cursor = next;
    }
    if (width + ellipsis <= max_width)
        drawGlyph(x + width, baseline, 0x2026, size, color);
}
