#include "title_name.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static bool copyName(char *out, size_t capacity, const uint8_t *entry) {
    size_t length = 0;
    while (length < LabTitleNameSize && entry[length]) length++;
    if (length >= capacity) {
        length = capacity - 1;
        /* Do not split a UTF-8 sequence at the display-buffer boundary. */
        while (length && (entry[length] & 0xc0) == 0x80) length--;
    }
    bool visible = false;
    for (size_t i = 0; i < length; i++) {
        uint8_t c = entry[i];
        out[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
        if ((unsigned char)out[i] > ' ') visible = true;
    }
    out[length] = 0;
    return visible;
}

LabTitleResult labReadTitleName(char *out, size_t capacity, const void *nacp,
    size_t size, unsigned preferred_language, LabTitleInfo *info) {
    LabTitleInfo local_info = {.language_index = -1};
    if (!info) info = &local_info;
    *info = local_info;
    if (!out || !capacity || !nacp) return LabTitle_BadInput;
    out[0] = 0;
    if (size < LabNacpSize) return LabTitle_TruncatedNacp;
    const uint8_t *bytes = nacp;
    info->format = bytes[LabTitleFormatOffset];
    const uint8_t *entries = bytes;
    uint8_t *decoded = NULL;
    unsigned count = 16;
    if (info->format == 1) {
        info->compressed_size = bytes[0] | ((unsigned)bytes[1] << 8);
        if (!info->compressed_size || info->compressed_size > LabTitleCompressedCapacity)
            return LabTitle_BadCompressedSize;
        count = 32;
        const size_t decoded_size = count * LabTitleEntrySize;
        decoded = malloc(decoded_size);
        if (!decoded) return LabTitle_NoMemory;
        z_stream stream = {0};
        stream.next_in = (Bytef *)bytes + 2;
        stream.avail_in = info->compressed_size;
        stream.next_out = decoded;
        stream.avail_out = decoded_size;
        int rc = inflateInit2(&stream, -15);
        bool valid = false;
        if (rc == Z_OK) {
            rc = inflate(&stream, Z_FINISH);
            valid = rc == Z_STREAM_END && stream.total_out == decoded_size && stream.avail_in == 0;
            inflateEnd(&stream);
        }
        if (!valid) {
            free(decoded);
            return LabTitle_InvalidDeflate;
        }
        entries = decoded;
    } else if (info->format != 0) {
        return LabTitle_UnsupportedFormat;
    }

    if (preferred_language < count &&
        copyName(out, capacity, entries + preferred_language * LabTitleEntrySize)) {
        info->language_index = (int)preferred_language;
    } else {
        /* A publisher-only entry must not hide a real title in another slot. */
        for (unsigned i = 0; i < count; i++) {
            if (copyName(out, capacity, entries + i * LabTitleEntrySize)) {
                info->language_index = (int)i;
                break;
            }
        }
    }
    free(decoded);
    if (info->language_index < 0) {
        out[0] = 0;
        return LabTitle_Empty;
    }
    return LabTitle_Ok;
}

/* libounce's default console has 256 glyphs and prints one glyph per byte.
   UTF-8 bytes such as C3 A9 therefore appear as two CP437 characters. */
static const uint16_t s_cp437_unicode[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

static bool nextUtf8(const unsigned char **text, uint32_t *codepoint) {
    unsigned first = *(*text)++;
    if (first < 0x80) { *codepoint = first; return true; }
    unsigned continuation, minimum;
    uint32_t value;
    if (first >= 0xC2 && first <= 0xDF) {
        continuation = 1; minimum = 0x80; value = first & 0x1F;
    } else if (first >= 0xE0 && first <= 0xEF) {
        continuation = 2; minimum = 0x800; value = first & 0x0F;
    } else if (first >= 0xF0 && first <= 0xF4) {
        continuation = 3; minimum = 0x10000; value = first & 0x07;
    } else return false;
    while (continuation--) {
        unsigned byte = **text;
        if ((byte & 0xC0) != 0x80) return false;
        (*text)++;
        value = (value << 6) | (byte & 0x3F);
    }
    if (value < minimum || value > 0x10FFFF ||
        (value >= 0xD800 && value <= 0xDFFF)) return false;
    *codepoint = value;
    return true;
}

static int consoleByte(uint32_t codepoint) {
    if (codepoint >= 0x20 && codepoint <= 0x7E) return (int)codepoint;
    /* Common punctuation absent from CP437 still has a readable equivalent. */
    if (codepoint == 0x2018 || codepoint == 0x2019) return '\'';
    if (codepoint == 0x201C || codepoint == 0x201D) return '"';
    if (codepoint == 0x2013 || codepoint == 0x2014 || codepoint == 0x2212) return '-';
    if (codepoint == 0x2026) return '.';
    for (unsigned i = 0; i < 128; i++)
        if (s_cp437_unicode[i] == codepoint) return (int)(i + 0x80);
    return -1;
}

static bool copyConsoleName(char *out, size_t capacity, const char *utf8) {
    size_t written = 0;
    const unsigned char *cursor = (const unsigned char *)utf8;
    bool visible = false;
    while (*cursor) {
        uint32_t codepoint;
        if (!nextUtf8(&cursor, &codepoint)) { out[0] = 0; return false; }
        int byte = consoleByte(codepoint);
        if (byte < 0) { out[0] = 0; return false; }
        if (written + 1 < capacity) out[written++] = (char)byte;
        if (byte != ' ') visible = true;
    }
    out[written] = 0;
    return visible && written;
}

LabTitleResult labReadConsoleTitleName(char *out, size_t capacity, const void *nacp,
    size_t size, unsigned preferred_language, LabTitleInfo *info) {
    if (!out || !capacity || !nacp) return LabTitle_BadInput;
    out[0] = 0;
    char utf8[LabTitleNameSize + 1];
    LabTitleInfo first_info;
    LabTitleResult rc = labReadTitleName(utf8, sizeof(utf8), nacp, size,
        preferred_language, &first_info);
    if (info) *info = first_info;
    if (rc != LabTitle_Ok) return rc;
    unsigned count = first_info.format == 1 ? 32 : 16;
    /* Try the preferred language, both English slots, then every other slot.
       A Japanese-only title gets an honest fallback rather than byte garbage. */
    for (unsigned pass = 0; pass < count + 3; pass++) {
        unsigned language = pass == 0 ? preferred_language :
            pass == 1 ? 0 : pass == 2 ? 1 : pass - 3;
        if (language >= count || (pass > 0 && language == preferred_language) ||
            (pass > 2 && language < 2)) continue;
        LabTitleInfo candidate;
        if (pass) {
            rc = labReadTitleName(utf8, sizeof(utf8), nacp, size, language, &candidate);
            if (rc != LabTitle_Ok) return rc;
        } else candidate = first_info;
        if (candidate.language_index != (int)language) continue;
        if (copyConsoleName(out, capacity, utf8)) {
            if (info) *info = candidate;
            return LabTitle_Ok;
        }
    }
    snprintf(out, capacity, "Name unavailable in console font");
    return LabTitle_Ok;
}

const char *labTitleResultName(LabTitleResult result) {
    switch (result) {
        case LabTitle_Ok: return "ok";
        case LabTitle_TruncatedNacp: return "truncated NACP";
        case LabTitle_UnsupportedFormat: return "unsupported title format";
        case LabTitle_BadCompressedSize: return "invalid compressed size";
        case LabTitle_InvalidDeflate: return "invalid compressed title data";
        case LabTitle_NoMemory: return "allocation failed";
        case LabTitle_Empty: return "no nonempty title name";
        default: return "invalid input";
    }
}
