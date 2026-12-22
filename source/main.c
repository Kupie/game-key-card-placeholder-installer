#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "title_name.h"
#include "unicode_canvas.h"

#ifndef __SWITCH2__
#error This test is intended for Switch 2.
#endif

#define DIR "sdmc:/switch/game-key-card-placeholder-installer"
#define LOG_PATH DIR "/diagnostics.log"
#define CARD_CAPACITY 16
#define MARKER_PATH_SIZE 128

typedef struct {
    NcmContentMetaKey key;
    u8 storage_id;
    u8 padding[7];
} ContentStorageRecord;

_Static_assert(sizeof(ContentStorageRecord) == 0x18, "NS content storage record ABI");
_Static_assert(sizeof(NcmContentMetaKey) == 0x10, "NCM key ABI");

static FILE *s_log;
static Service s_manager;
static bool s_ns, s_ncm, s_manager_open;
static bool s_ready, s_record_exists, s_record_matches, s_entity_installed, s_marker;
static u64 s_card_ids[CARD_CAPACITY];
static s32 s_card_count;
static s32 s_selected;
static u64 s_card_id;
static NcmContentMetaKey s_key;
static char s_marker_path[MARKER_PATH_SIZE];
static char s_status[192] = "Press Y to inspect the inserted card.";
static char s_title_name[LabTitleNameSize + 1];
static unsigned s_title_language;
static bool s_gui;

static void note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (s_log) {
        vfprintf(s_log, fmt, ap);
        fputc('\n', s_log);
        fflush(s_log);
    }
    va_end(ap);
}

static void result(const char *step, Result rc) {
    note("%s: %08x module=%u description=%u", step, rc, R_MODULE(rc), R_DESCRIPTION(rc));
}

static void title_marker_path(char path[MARKER_PATH_SIZE]) {
    snprintf(path, MARKER_PATH_SIZE, DIR "/%016llx.created.txt",
        (unsigned long long)s_card_id);
}

static bool marker_matches_path(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    unsigned long long id = 0;
    unsigned version = 0, type = 0, install = 0;
    int n = fscanf(f, "%llx %x %x %x", &id, &version, &type, &install);
    fclose(f);
    return n == 4 && id == s_card_id && version == s_key.version &&
        type == s_key.type && install == s_key.install_type;
}

static bool marker_matches(void) {
    title_marker_path(s_marker_path);
    return marker_matches_path(s_marker_path);
}

static bool write_marker(void) {
    title_marker_path(s_marker_path);
    FILE *f = fopen(s_marker_path, "w");
    if (!f) return false;
    bool ok = fprintf(f, "%016llx %08x %02x %u\n",
        (unsigned long long)s_card_id, s_key.version, s_key.type,
        s_key.install_type) > 0;
    if (fflush(f)) ok = false;
    if (fclose(f)) ok = false;
    return ok;
}

static Result query_record(void) {
    u8 has = 0;
    const u64 app_id = s_card_id;
    Result rc = serviceDispatchInOut(&s_manager, 910, app_id, has);
    result("NS HasApplicationRecord", rc);
    if (R_FAILED(rc)) return rc;
    s_record_exists = has != 0;
    s_record_matches = false;
    note("Record exists=%u", s_record_exists);
    if (!s_record_exists) return 0;

    const struct { u64 offset; u64 application_id; } input = {0, s_card_id};
    ContentStorageRecord records[8] = {0};
    s32 count = 0;
    rc = serviceDispatchInOut(&s_manager, 17, input, count,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { records, sizeof(records) } });
    result("NS ListApplicationRecordContentMeta", rc);
    if (R_FAILED(rc)) return rc;
    note("Record meta count=%d", count);
    for (s32 i = 0; i < count && i < 8; ++i)
        note("Record meta[%d] id=%016llx version=%08x type=%02x install=%u storage=%u",
            i, (unsigned long long)records[i].key.id, records[i].key.version,
            records[i].key.type, records[i].key.install_type, records[i].storage_id);
    s_record_matches = count == 1 &&
        memcmp(&records[0].key, &s_key, sizeof(s_key)) == 0 &&
        records[0].storage_id == NcmStorageId_GameCard;
    return 0;
}

/* Read the card's Control NCA directly. A key card may not have an NS control
   cache yet, so the HOME menu API cannot supply its title at this point. */
static void read_card_title(void) {
    s_title_name[0] = 0;
    NcmContentMetaDatabase db = {0};
    NcmContentStorage storage = {0};
    FsFileSystem fs = {0};
    FsFile file = {0};
    bool db_open = false, storage_open = false, fs_ready = false;
    bool fs_open = false, file_open = false;
    Result rc = ncmOpenContentMetaDatabase(&db, NcmStorageId_GameCard);
    result("Title open GameCard database", rc);
    if (R_FAILED(rc)) goto done;
    db_open = true;
    NcmContentInfo control = {0};
    bool found = false;
    for (s32 offset = 0; offset < 32; ++offset) {
        NcmContentInfo info = {0};
        s32 count = 0;
        rc = ncmContentMetaDatabaseListContentInfo(&db, &count, &info, 1, &s_key, offset);
        if (R_FAILED(rc) || count == 0) break;
        if (info.content_type == NcmContentType_Control) {
            control = info;
            found = true;
            break;
        }
    }
    result("Title list Control content", rc);
    if (R_FAILED(rc) || !found) goto done;
    rc = ncmOpenContentStorage(&storage, NcmStorageId_GameCard);
    result("Title open GameCard storage", rc);
    if (R_FAILED(rc)) goto done;
    storage_open = true;
    char path[0x300] = {0};
    rc = ncmContentStorageGetPath(&storage, path, sizeof(path), &control.content_id);
    result("Title resolve Control content", rc);
    if (R_FAILED(rc)) goto done;
    rc = fsInitialize();
    result("Title initialize FS", rc);
    if (R_FAILED(rc)) goto done;
    fs_ready = true;
    rc = fsOpenFileSystemWithId(&fs, s_card_id, FsFileSystemType_ContentControl,
        path, (FsContentAttributes)control.attr);
    result("Title mount Control FS", rc);
    if (R_FAILED(rc)) goto done;
    fs_open = true;
    rc = fsFsOpenFile(&fs, "/control.nacp", FsOpenMode_Read, &file);
    result("Title open NACP", rc);
    if (R_FAILED(rc)) goto done;
    file_open = true;
    NacpStruct nacp;
    u64 read = 0;
    rc = fsFileRead(&file, 0, &nacp, sizeof(nacp), FsReadOption_None, &read);
    result("Title read NACP", rc);
    if (R_FAILED(rc) || read != sizeof(nacp)) goto done;
    LabTitleInfo info = {0};
    LabTitleResult decoded = labReadTitleName(s_title_name, sizeof(s_title_name),
        &nacp, sizeof(nacp), s_title_language, &info);
    note("Title decode=%s format=%u language=%d name=%s", labTitleResultName(decoded),
        info.format, info.language_index, s_title_name);
done:
    if (file_open) fsFileClose(&file);
    if (fs_open) fsFsClose(&fs);
    if (fs_ready) fsExit();
    if (storage_open) ncmContentStorageClose(&storage);
    if (db_open) ncmContentMetaDatabaseClose(&db);
}

static void inspect(void) {
    const u64 previous_card_id = s_card_id;
    s_ready = s_record_exists = s_record_matches = s_entity_installed = s_marker = false;
    s_card_id = 0;
    s_card_count = 0;
    s_selected = 0;
    memset(s_card_ids, 0, sizeof(s_card_ids));
    s_marker_path[0] = 0;
    memset(&s_key, 0, sizeof(s_key));
    s_title_name[0] = 0;
    note("=== inspect tick=%llu ===", (unsigned long long)armGetSystemTick());
    if (!s_ns || !s_ncm || !s_manager_open) {
        snprintf(s_status, sizeof(s_status), "Could not connect to system services. See diagnostics.log.");
        return;
    }
    bool inserted = false;
    Result rc = nsIsGameCardInserted(&inserted);
    result("NS IsGameCardInserted", rc);
    if (R_FAILED(rc) || !inserted) {
        snprintf(s_status, sizeof(s_status), "No accessible game card inserted.");
        return;
    }
    rc = nsEnsureGameCardAccess();
    result("NS EnsureGameCardAccess", rc);
    if (R_FAILED(rc)) goto fail;
    u64 card_ids[CARD_CAPACITY] = {0};
    s32 count = 0;
    rc = nsListApplicationIdOnGameCard(card_ids, CARD_CAPACITY, &count);
    result("NS ListApplicationIdOnGameCard", rc);
    note("Card application count=%d", count);
    if (R_FAILED(rc)) goto fail;
    if (count < 0) count = 0;
    if (count > CARD_CAPACITY) count = CARD_CAPACITY;
    for (s32 i = 0; i < count; ++i) {
        if (!card_ids[i]) continue;
        s_card_ids[s_card_count++] = card_ids[i];
        note("Card application[%d]=%016llx", s_card_count - 1, (unsigned long long)card_ids[i]);
    }
    if (s_card_count <= 0) {
        snprintf(s_status, sizeof(s_status), "No game was found on the inserted card.");
        return;
    }
    if (previous_card_id) {
        for (s32 i = 0; i < s_card_count; ++i) {
            if (s_card_ids[i] == previous_card_id) {
                s_selected = i;
                break;
            }
        }
    }
    s_card_id = s_card_ids[s_selected];
    note("Selected card application[%d/%d]=%016llx", s_selected + 1, s_card_count,
        (unsigned long long)s_card_id);
    NcmContentMetaDatabase db = {0};
    rc = ncmOpenContentMetaDatabase(&db, NcmStorageId_GameCard);
    result("NCM Open GameCard database", rc);
    if (R_FAILED(rc)) goto fail;
    rc = ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &s_key, s_card_id);
    result("NCM GetLatestContentMetaKey", rc);
    ncmContentMetaDatabaseClose(&db);
    if (R_FAILED(rc)) goto fail;
    note("Card key id=%016llx version=%08x type=%02x install=%u",
        (unsigned long long)s_key.id, s_key.version, s_key.type, s_key.install_type);
    if (s_key.id != s_card_id || s_key.type != NcmContentMetaType_Application ||
        s_key.install_type != 0) {
        snprintf(s_status, sizeof(s_status), "This card's game data format is unsupported. See diagnostics.log.");
        return;
    }
    read_card_title();
    rc = nsIsAnyApplicationEntityInstalled(s_card_id, &s_entity_installed);
    result("NS IsAnyApplicationEntityInstalled", rc);
    if (R_FAILED(rc)) goto fail;
    note("Entity installed=%u", s_entity_installed);
    rc = query_record();
    if (R_FAILED(rc)) goto fail;
    s_marker = marker_matches();
    note("Our marker matches=%u", s_marker);
    s_ready = true;
    if (s_entity_installed)
        snprintf(s_status, sizeof(s_status),
            "Game data is already installed. No placeholder is needed.\nThis app will not change its HOME menu entry.");
    else if (!s_record_exists)
        snprintf(s_status, sizeof(s_status),
            "Ready to add this card to the HOME menu.\nThis adds an entry, but does not install game data.");
    else if (!s_record_matches)
        snprintf(s_status, sizeof(s_status),
            "This game's HOME menu entry has changed, possibly after an update.\nUndo is disabled to protect installed content.");
    else if (s_marker)
        snprintf(s_status, sizeof(s_status),
            "This card is already on the HOME menu.\nYou can undo this entry here until game data is installed.");
    else
        snprintf(s_status, sizeof(s_status),
            "This card is already on the HOME menu.\nThis app did not create its entry, so undo is unavailable.");
    return;
fail:
    snprintf(s_status, sizeof(s_status), "Could not inspect the card (0x%08x). See diagnostics.log.", rc);
}

static void create_record(void) {
    inspect();
    if (!s_ready || s_record_exists || s_entity_installed) {
        note("Create refused: ready=%u record=%u entity=%u", s_ready,
            s_record_exists, s_entity_installed);
        return;
    }
    if (!write_marker()) {
        snprintf(s_status, sizeof(s_status), "Could not save the SD safety file needed for undo. Nothing was added.");
        note("Create refused: marker write failed");
        return;
    }
    ContentStorageRecord rec = { .key = s_key, .storage_id = NcmStorageId_GameCard };
    const struct { u8 event; u8 padding[7]; u64 application_id; } input =
        {3, {0}, s_card_id};
    Result rc = serviceDispatchIn(&s_manager, 16, input,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &rec, sizeof(rec) } });
    result("NS PushApplicationRecord", rc);
    if (R_SUCCEEDED(rc)) {
        const u64 app_id = s_card_id;
        Result cache_rc = serviceDispatchIn(&s_manager, 404, app_id);
        result("NS InvalidateApplicationControlCache", cache_rc);
    } else if (unlink(s_marker_path)) note("Could not remove SD marker after failed push");
    inspect();
    if (R_FAILED(rc)) snprintf(s_status, sizeof(s_status), "Could not add the HOME menu entry (0x%08x). See diagnostics.log.", rc);
    else if (!s_record_exists || !s_record_matches)
        snprintf(s_status, sizeof(s_status), "The HOME menu entry could not be confirmed. See diagnostics.log.");
    else snprintf(s_status, sizeof(s_status),
        "Added to the HOME menu. Open Local Update Tool to receive the update.\nKeep ignoring the game-key card nag.");
}

static void delete_record(void) {
    inspect();
    if (!s_ready || !s_record_exists || !s_record_matches || !s_marker ||
        s_entity_installed) {
        note("Undo refused: ready=%u record=%u match=%u marker=%u entity=%u",
            s_ready, s_record_exists, s_record_matches, s_marker, s_entity_installed);
        return;
    }
    char marker_to_remove[MARKER_PATH_SIZE];
    snprintf(marker_to_remove, sizeof(marker_to_remove), "%s", s_marker_path);
    const u64 app_id = s_card_id;
    Result rc = serviceDispatchIn(&s_manager, 27, app_id);
    result("NS DeleteApplicationRecord", rc);
    if (R_SUCCEEDED(rc)) {
        inspect();
        if (s_ready && !s_record_exists) {
            if (unlink(marker_to_remove)) note("Could not remove SD undo marker");
            else s_marker = false;
            snprintf(s_status, sizeof(s_status), "Removed the HOME menu entry created by this app.");
        } else snprintf(s_status, sizeof(s_status), "The HOME menu entry removal could not be confirmed.");
    } else snprintf(s_status, sizeof(s_status), "Could not remove the HOME menu entry (0x%08x). See diagnostics.log.", rc);
}

static void draw_console(void) {
    printf("\x1b[2J\x1b[HGame-Key Card Placeholder Installer 0.2a\n\n");
    printf("Adds the inserted card to the HOME menu.\n\n");
    if (s_card_count > 1)
        printf("Card app: %d / %d\n", s_selected + 1, s_card_count);
    if (s_title_name[0])
        printf("Title: %s\n", s_title_name);
    printf("Title ID: %016llX\n", (unsigned long long)s_card_id);
    if (s_key.id == s_card_id && s_card_id)
        printf("Card version: %08X\n", s_key.version);
    printf("%s\n\n", s_status);
    if (s_card_count > 1)
        printf("Left/Right Switch app on card\n");
    printf("Y          Refresh\n");
    printf("Hold ZR+A  Add to HOME menu\n");
    printf("Hold ZR+X  Undo entry created by this app\n");
    printf("+          Exit\n\n");
    printf("WILL INSTALL A BLANK GAME ICON ON HOME MENU. THIS IS NORMAL.\n\n");
    printf("(You can also remove it via System Settings > Data Management > Quick Delete/Manage Software)\n\n");
    printf("Log: /switch/game-key-card-placeholder-installer/diagnostics.log\n");
}

static void draw(void) {
    if (!s_gui) {
        draw_console();
        return;
    }
    const uint32_t bg = RGBA8_MAXALPHA(16, 22, 34);
    const uint32_t panel = RGBA8_MAXALPHA(29, 39, 55);
    const uint32_t line = RGBA8_MAXALPHA(59, 76, 97);
    const uint32_t white = RGBA8_MAXALPHA(242, 246, 251);
    const uint32_t muted = RGBA8_MAXALPHA(174, 191, 210);
    const uint32_t accent = RGBA8_MAXALPHA(82, 205, 230);
    const uint32_t warn_bg = RGBA8_MAXALPHA(90, 43, 29);
    const uint32_t warn = RGBA8_MAXALPHA(255, 215, 164);
    if (!labCanvasBegin(bg)) return;
    labCanvasRect(0, 0, 1280, 8, accent);
    labCanvasText(48, 62, "Game-Key Card Placeholder Installer", 34, white);
    labCanvasText(1092, 60, "v0.2a", 19, muted);

    labCanvasRect(40, 90, 1200, 210, panel);
    labCanvasRect(40, 90, 5, 210, accent);
    char card_header[64];
    if (s_card_count > 1)
        snprintf(card_header, sizeof(card_header), "INSERTED GAME CARD (%d / %d)", s_selected + 1, s_card_count);
    else
        snprintf(card_header, sizeof(card_header), "INSERTED GAME CARD");
    labCanvasText(66, 126, card_header, 18, accent);
    labCanvasTextFit(66, 182, s_title_name[0] ? s_title_name :
        (s_card_id ? "Unknown title" : "No accessible game card"), 37, 1146, white);
    char detail[192];
    if (s_card_id)
        snprintf(detail, sizeof(detail), "Title ID %016llX", (unsigned long long)s_card_id);
    else
        snprintf(detail, sizeof(detail), "Insert one game card, then press Y to refresh.");
    labCanvasText(66, 224, detail, 21, muted);
    if (s_key.id == s_card_id && s_card_id) {
        snprintf(detail, sizeof(detail), "Card version %08X", s_key.version);
        labCanvasText(66, 264, detail, 19, muted);
    }

    labCanvasRect(40, 318, 1200, 164, panel);
    labCanvasRect(40, 318, 5, 164, accent);
    labCanvasText(66, 355, "STATUS", 18, accent);
    const char *second_line = strchr(s_status, '\n');
    if (second_line) {
        char first_line[sizeof(s_status)];
        size_t first_len = (size_t)(second_line - s_status);
        memcpy(first_line, s_status, first_len);
        first_line[first_len] = 0;
        labCanvasTextFit(66, 402, first_line, 23, 1144, white);
        labCanvasTextFit(66, 442, second_line + 1, 23, 1144, white);
    } else labCanvasTextFit(66, 413, s_status, 23, 1144, white);

    labCanvasRect(40, 502, 1200, 1, line);
    if (s_card_count > 1) {
        labCanvasText(48, 538, "Y  Refresh", 20, white);
        labCanvasText(220, 538, "ZR + A  Add to HOME menu", 20, warn);
        labCanvasText(575, 538, "ZR + X  Undo entry", 20, muted);
        labCanvasText(845, 538, "Left/Right  Switch app", 20, accent);
    } else {
        labCanvasText(48, 538, "Y  Refresh", 20, white);
        labCanvasText(300, 538, "ZR + A  Add to HOME menu", 20, warn);
        labCanvasText(815, 538, "ZR + X  Undo entry", 20, muted);
    }
    labCanvasText(48, 578, "+  Exit", 18, muted);
    labCanvasText(300, 578, "Undo is available only before game data is installed.", 18, muted);

    labCanvasRect(40, 596, 1200, 108, warn_bg);
    labCanvasRect(40, 596, 7, 108, RGBA8_MAXALPHA(255, 141, 91));
    const char *warning = "WILL INSTALL A BLANK GAME ICON ON HOME MENU. THIS IS NORMAL.";
    int warning_size = 29;
    while (warning_size > 22 && labCanvasMeasure(warning, warning_size) > 1146)
        --warning_size;
    labCanvasText(66, 647, warning, warning_size, white);
    labCanvasText(67, 647, warning, warning_size, white);
    const char *removal = "(You can also remove it via System Settings > Data Management > Quick Delete/Manage Software)";
    int removal_size = 17;
    while (removal_size > 14 && labCanvasMeasure(removal, removal_size) > 1146)
        --removal_size;
    labCanvasTextFit(66, 688, removal, removal_size, 1146, warn);
    labCanvasEnd();
}

int main(void) {
    s_gui = labCanvasInit();
    if (!s_gui) consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    mkdir("sdmc:/switch", 0777);
    mkdir(DIR, 0777);
    s_log = fopen(LOG_PATH, "a");
    note("=== Placeholder Installer 0.2a; GUI=%u ===", s_gui);
    Result lrc = setInitialize();
    if (R_SUCCEEDED(lrc)) {
        u64 code = 0;
        SetLanguage language;
        lrc = setGetSystemLanguage(&code);
        if (R_SUCCEEDED(lrc)) lrc = setMakeLanguage(code, &language);
        static const u8 slots[] = {2, 0, 3, 4, 7, 6, 14, 12, 8, 10, 11, 13, 1, 9, 5, 14, 13, 15};
        if (R_SUCCEEDED(lrc) && (unsigned)language < sizeof(slots))
            s_title_language = slots[language];
        setExit();
    }
    result("Read system title language", lrc);
    Result rc = nsInitialize();
    result("NS Initialize", rc);
    s_ns = R_SUCCEEDED(rc);
    rc = ncmInitialize();
    result("NCM Initialize", rc);
    s_ncm = R_SUCCEEDED(rc);
    if (s_ns) {
        rc = nsGetApplicationManagerInterface(&s_manager);
        result("NS GetApplicationManagerInterface", rc);
        s_manager_open = R_SUCCEEDED(rc);
    }
    inspect();
    draw(); if (!s_gui) consoleUpdate(NULL);
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad), held = padGetButtons(&pad);
        if (down & HidNpadButton_Plus) break;
        if (s_card_count > 1 && (down & (HidNpadButton_Right | HidNpadButton_Left))) {
            if (down & HidNpadButton_Right)
                s_selected = (s_selected + 1) % s_card_count;
            else
                s_selected = (s_selected + s_card_count - 1) % s_card_count;
            s_card_id = s_card_ids[s_selected];
            inspect();
        }
        if (down & HidNpadButton_Y) inspect();
        if ((down & HidNpadButton_A) && (held & HidNpadButton_ZR)) create_record();
        if ((down & HidNpadButton_X) && (held & HidNpadButton_ZR)) delete_record();
        if (down) draw();
        if (!s_gui) consoleUpdate(NULL);
    }
    if (s_manager_open) serviceClose(&s_manager);
    if (s_ncm) ncmExit();
    if (s_ns) nsExit();
    if (s_log) fclose(s_log);
    if (s_gui) labCanvasExit();
    else consoleExit(NULL);
    return 0;
}
