/**
 *
 *  Copyright (C) 2026 mxvisor
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a copy of
 *  this software and associated documentation files (the "Software"), to deal in
 *  the Software without restriction, including without limitation the rights to
 *  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 *  of the Software, and to permit persons to whom the Software is furnished to do
 *  so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice shall be included in all
 *  copies or substantial portions of the Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *  SOFTWARE.
 *
 */

/* The game's CD as drive D:: for its CD check, the data files it reads from
 * the disc and the music (Red Book audio).
 *
 * The disc is one of:
 *  1. an image: a cue sheet with the disc's data track, the way DOSBox's
 *     IMGMOUNT takes it, in the directory CD inside the game directory, or
 *     $<GAME>_CD_IMAGE (GAME_ENV in Game_hooks.h);
 *  2. without an image, the game directory itself, when it holds the disc's
 *     files (a distrib copy: the game's install with what the install
 *     leaves on the disc): the file or directory GAME_CD_MARKER
 *     (Game_hooks.h), one of those the game reads from the disc, tells it.
 *     The audio tracks are then files of their own, listed by a cue sheet in
 *     the directory AUDIO -- the disc's AUDIO\, when it has one; with no cue
 *     sheet there is no music.  GAME_CD_INSTALLED_DIR (Game_hooks.h) names a
 *     directory of the disc that the install moved to the game directory's
 *     root.
 *
 * An image's data track is an ISO9660 volume.  Its sectors are raw in the
 * image (MODE2/2352: 24 bytes of sync, header and subheader, then the 2048
 * data bytes), so files are read sector by sector (Game_file.c), not through
 * a host FILE.  Audio tracks are raw CDDA in a BINARY/MOTOROLA file, or
 * files of their own (ogg, wav, ... -- how DOSBox takes a soundtrack in
 * another format); Game_music.c plays them. */

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "Game_hooks.h"
#include "Game_cdrom.h"
#include "Game_file.h"
#include "Game_music.h"

extern "C" {

#define CD_RAW_SECTOR 2352
#define ISO_PVD_LBA 16

typedef struct {
    int present;
    int audio;
    int compressed;
    int swap;
    char path[PATH_MAX];
    int64_t offset;         /* raw files: byte offset of INDEX 01 */
    int32_t start_frames;   /* compressed files: INDEX 01 */
    int32_t index1;         /* INDEX 01, frames from the start of the disc */
    int sector_bytes;
    int data_header;        /* bytes before the 2048 data bytes of a sector */
} cd_track;

static char cue_path[PATH_MAX];
static char disc_dir[PATH_MAX];     /* the disc's files as a directory, or "" */
static cd_track tracks[GAME_CD_MAX_TRACKS + 1];
static int32_t toc_leadout;
static FILE *data_file;
static int64_t data_offset;
static int data_sector_bytes;
static int data_header;
static uint32_t root_lba;
static uint32_t root_size;

static int trace_cd(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_FILE")) != NULL || getenv(GAME_ENV("TRACE_SOUND")) != NULL;
    return enabled;
}

static int64_t file_size(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (int64_t)st.st_size;
}

/* `name` in `dir`, any case: copies of a disc often change the case. */
/* want_dir: 1 a directory, 0 a regular file, -1 either. */
static int find_in_dir(const char *dir, const char *name, char *out, size_t out_size, int want_dir)
{
    DIR *handle = opendir(dir);
    if (handle == NULL) return 0;
    int found = 0;
    for (struct dirent *entry = readdir(handle); entry != NULL && !found; entry = readdir(handle)) {
        if (strcasecmp(entry->d_name, name) != 0) continue;
        int length = snprintf(out, out_size, "%s/%s", dir, entry->d_name);
        struct stat st;
        found = length > 0 && (size_t)length < out_size && stat(out, &st) == 0 &&
                (want_dir < 0 ? (S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)) :
                 want_dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode));
    }
    closedir(handle);
    return found;
}

/* The directory of a file's path, into out ("." for a bare name). */
static void directory_of(const char *path, char *out, size_t out_size)
{
    snprintf(out, out_size, "%s", path);
    char *slash = strrchr(out, '/');
#if defined(_WIN32)
    /* "C:\CD\GAME.cue" as well as "C:/CD/GAME.cue" */
    char *backslash = strrchr(out, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash)) slash = backslash;
#endif
    if (slash != NULL) *slash = 0; else snprintf(out, out_size, ".");
}

/* ---- cue sheet ---- */

static int parse_msf(const char *text, int32_t *frames)
{
    int m, s, f;
    if (sscanf(text, "%d:%d:%d", &m, &s, &f) != 3) return 0;
    *frames = (m * 60 + s) * 75 + f;
    return 1;
}

typedef struct {
    int number;
    int file;
    int sector_bytes;
    int data_header;
    int audio;
    int32_t index0;
    int32_t index1;
    int32_t disc;           /* REM DISC: where the track is on the disc (a file of its own has INDEX 01 0), or -1 */
} cue_track;

typedef struct {
    char path[PATH_MAX];
    int swap;               /* MOTOROLA: big-endian samples */
    int compressed;         /* WAVE, MP3, OGG, FLAC, AIFF: decoded by SDL_mixer */
} cue_file;

static int load_cue(const char *path)
{
    FILE *cue = fopen(path, "rt");
    if (cue == NULL) return -1;

    char cue_dir[PATH_MAX];
    directory_of(path, cue_dir, sizeof(cue_dir));

    static cue_file files[GAME_CD_MAX_TRACKS];
    static cue_track parsed[GAME_CD_MAX_TRACKS];
    int file_count = 0, track_count = 0;
    int32_t rem_leadout = -1;
    char line[1024];

    while (fgets(line, sizeof(line), cue) != NULL) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (strncasecmp(p, "FILE", 4) == 0) {
            char *open = strchr(p, '"');
            char *close = open != NULL ? strchr(open + 1, '"') : NULL;
            if (close == NULL || file_count == GAME_CD_MAX_TRACKS) continue;
            *close = 0;
            const char *name = open + 1;
            const char *base = strrchr(name, '\\');
            if (base == NULL) base = strrchr(name, '/');
            base = base != NULL ? base + 1 : name;
            cue_file *file = &files[file_count++];
            if (!find_in_dir(cue_dir, base, file->path, sizeof(file->path), 0)) {
                int n = snprintf(file->path, sizeof(file->path), "%s/%s", cue_dir, base);
                if (n < 0 || (size_t)n >= sizeof(file->path)) {
                    fclose(cue);
                    return -1;
                }
            }
            char type[32] = "";
            sscanf(close + 1, "%31s", type);
            file->swap = strcasecmp(type, "MOTOROLA") == 0;
            file->compressed = strcasecmp(type, "BINARY") != 0 && !file->swap;
        } else if (strncasecmp(p, "TRACK", 5) == 0 && file_count > 0 && track_count < GAME_CD_MAX_TRACKS) {
            cue_track *track = &parsed[track_count++];
            char type[32] = "";
            track->number = 0;
            sscanf(p + 5, "%d %31s", &track->number, type);
            track->file = file_count - 1;
            track->audio = strcasecmp(type, "AUDIO") == 0;
            track->sector_bytes = strstr(type, "/2048") != NULL ? 2048 :
                                  strstr(type, "/2336") != NULL ? 2336 : CD_RAW_SECTOR;
            track->data_header = track->sector_bytes == 2048 ? 0 :
                                 track->sector_bytes == 2336 ? 8 :
                                 strncasecmp(type, "MODE2", 5) == 0 ? 24 : 16;
            track->index0 = -1;
            track->index1 = -1;
            track->disc = -1;
        } else if (strncasecmp(p, "REM", 3) == 0) {
            /* the table of contents of a disc whose tracks are files of their own (distrib_cd.py) */
            char what[16] = "", msf[32] = "";
            int32_t frames;
            if (sscanf(p + 3, "%15s %31s", what, msf) == 2 && parse_msf(msf, &frames)) {
                if (strcasecmp(what, "DISC") == 0 && track_count > 0) parsed[track_count - 1].disc = frames;
                else if (strcasecmp(what, "LEADOUT") == 0) rem_leadout = frames;
            }
        } else if (strncasecmp(p, "INDEX", 5) == 0 && track_count > 0) {
            int index = -1;
            char msf[32] = "";
            int32_t frames;
            if (sscanf(p + 5, "%d %31s", &index, msf) == 2 && parse_msf(msf, &frames)) {
                if (index == 0) parsed[track_count - 1].index0 = frames;
                else if (index == 1) parsed[track_count - 1].index1 = frames;
            }
        }
    }
    fclose(cue);

    /* Walk each raw file's tracks in order: a track's sectors run from its
     * INDEX 00 (or 01) to the next track's, at its own sector size. */
    int64_t base = 0;
    int32_t start = 0;
    int size = CD_RAW_SECTOR;
    for (int index = 0; index < track_count; index++) {
        cue_track *track = &parsed[index];
        const cue_file *file = &files[track->file];
        if (track->index1 < 0) continue;
        int32_t track_start = track->index0 >= 0 ? track->index0 : track->index1;
        if (index == 0 || parsed[index - 1].file != track->file) {
            base = (int64_t)track_start * track->sector_bytes;
        } else {
            base += (int64_t)(track_start - start) * size;
        }
        start = track_start;
        size = track->sector_bytes;
        if (track->number < 1 || track->number > GAME_CD_MAX_TRACKS) continue;
        cd_track *out = &tracks[track->number];
        out->present = 1;
        out->audio = track->audio;
        out->compressed = file->compressed;
        out->swap = file->swap;
        out->offset = file->compressed ? 0 : base + (int64_t)(track->index1 - track_start) * track->sector_bytes;
        out->start_frames = file->compressed ? track->index1 : 0;
        out->index1 = (file->compressed && track->disc >= 0) ? track->disc : track->index1;
        toc_leadout = file->compressed ? out->index1 + 60 * 75
                                       : (int32_t)(file_size(file->path) / CD_RAW_SECTOR);
        out->sector_bytes = track->sector_bytes;
        out->data_header = track->data_header;
        snprintf(out->path, sizeof(out->path), "%s", file->path);
    }
    if (rem_leadout >= 0) toc_leadout = rem_leadout;

    /* A disc's tracks start at 1.  A copy that lists only its audio tracks
     * (distrib_cd.py) left the data track out: it is put back, with no
     * file, so that a game that numbers the tracks from the first one of
     * the table of contents sees them as on the disc. */
    if (!tracks[1].present && Game_CdLastTrack() > 1) {
        tracks[1].present = 1;
        tracks[1].index1 = 0;
    }
    return 0;
}

/* ---- ISO9660 ---- */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int Game_CdReadSector(uint32_t lba, uint8_t *data)
{
    if (data_file == NULL) return -1;
    int64_t at = data_offset + (int64_t)lba * data_sector_bytes + data_header;
    if (fseeko(data_file, (off_t)at, SEEK_SET) != 0) return -1;
    return fread(data, 1, GAME_CD_SECTOR_DATA, data_file) == GAME_CD_SECTOR_DATA ? 0 : -1;
}

/* A directory record's name as DOS sees it: no ";1", no trailing '.', upper
 * case, 8.3 or it is skipped. */
static int record_name(const uint8_t *record, char *name)
{
    int length = record[32];
    const uint8_t *text = record + 33;
    if (length == 1 && (text[0] == 0 || text[0] == 1)) return -1;   /* '.' and '..' */
    int out = 0;
    for (int index = 0; index < length && text[index] != ';'; index++) {
        if (out == 12) return -1;
        name[out++] = (char)toupper(text[index]);
    }
    while (out > 0 && name[out - 1] == '.') out--;
    name[out] = 0;
    return out > 0 ? 0 : -1;
}

/* The names the ISO9660 tree could not hold: a disc copied by a program that
 * keeps to ISO9660 (Nero writes '-' as '_') has the original's DOS names only in
 * its Joliet tree.  open_volume fills it (restore_names), walk_directory takes
 * a name from it; cdimage.py of the SDK's tools does the same. */
typedef struct {
    uint32_t directory;     /* the lba of the ISO9660 directory */
    char iso_name[13];
    char dos_name[13];
} restored_name;
static restored_name *restored;
static size_t restored_count;

static const char *restored_lookup(uint32_t directory, const char *name)
{
    for (size_t index = 0; index < restored_count; index++)
        if (restored[index].directory == directory && strcmp(restored[index].iso_name, name) == 0)
            return restored[index].dos_name;
    return NULL;
}

typedef int (*record_visitor)(const game_cd_entry *entry, void *arg);   /* nonzero stops */

static int walk_directory(uint32_t lba, uint32_t size, record_visitor visit, void *arg)
{
    uint8_t sector[GAME_CD_SECTOR_DATA];
    for (uint32_t done = 0; done < size; done += GAME_CD_SECTOR_DATA) {
        if (Game_CdReadSector(lba + done / GAME_CD_SECTOR_DATA, sector) != 0) return -1;
        for (uint32_t at = 0; at + 34 <= GAME_CD_SECTOR_DATA;) {
            const uint8_t *record = sector + at;
            if (record[0] == 0) break;          /* the rest of the sector is padding */
            if (at + record[0] > GAME_CD_SECTOR_DATA || record[0] < 34) break;
            game_cd_entry entry;
            if (record_name(record, entry.dos_name) == 0) {
                const char *name = restored_count != 0 ? restored_lookup(lba, entry.dos_name) : NULL;
                if (name != NULL) memcpy(entry.dos_name, name, sizeof(entry.dos_name));
                entry.lba = le32(record + 2);
                entry.size = le32(record + 10);
                entry.directory = (record[25] & 0x02) != 0;
                if (visit(&entry, arg)) return 1;
            }
            at += record[0];
        }
    }
    return 0;
}

typedef struct {
    const char *name;
    game_cd_entry *found;
} name_search;

static int match_name(const game_cd_entry *entry, void *arg)
{
    name_search *search = (name_search *)arg;
    if (strcasecmp(entry->dos_name, search->name) != 0) return 0;
    *search->found = *entry;
    return 1;
}

static int image_find(const char *path, game_cd_entry *entry)
{
    game_cd_entry current;
    memset(&current, 0, sizeof(current));
    current.lba = root_lba;
    current.size = root_size;
    current.directory = 1;
    const char *p = path;
    while (*p != 0) {
        while (*p == '\\' || *p == '/') p++;
        if (*p == 0) break;
        char component[16];
        size_t length = 0;
        while (p[length] != 0 && p[length] != '\\' && p[length] != '/') length++;
        if (length >= sizeof(component)) return -1;
        memcpy(component, p, length);
        component[length] = 0;
        p += length;
        if (strcmp(component, ".") == 0) continue;   /* `DATA\.\MAP1`: the game builds such names */
        if (!current.directory) return -1;
        game_cd_entry next;
        name_search search = { component, &next };
        if (walk_directory(current.lba, current.size, match_name, &search) != 1) return -1;
        current = next;
    }
    *entry = current;
    return 0;
}

/* ---- the disc as a directory ---- */

/* A DOS name as the disc has it: 8.3, upper case. */
static int dos_name_of(const char *host_name, char *dos_name)
{
    size_t length = strlen(host_name);
    const char *dot = strchr(host_name, '.');
    if (length == 0 || length > 12 || host_name[0] == '.') return -1;
    if (dot == NULL ? length > 8 : (dot - host_name > 8 || strchr(dot + 1, '.') != NULL || strlen(dot + 1) > 3)) return -1;
    for (size_t index = 0; index <= length; index++) dos_name[index] = (char)toupper((unsigned char)host_name[index]);
    return 0;
}

/* `path` under disc_dir, each component matched in any case.  With
 * GAME_CD_INSTALLED_DIR (Game_hooks.h) the game's install moved that directory
 * of the disc to the game directory's root: a path under it is looked up
 * without it. */
static int folder_resolve(const char *path, char *out, size_t out_size)
{
    char current[PATH_MAX];
    snprintf(current, sizeof(current), "%s", disc_dir);
    const char *p = path;
    const char *installed = Game_CdInstalledPath(path);
    if (installed != NULL) p = installed;
    while (*p != 0) {
        while (*p == '\\' || *p == '/') p++;
        if (*p == 0) break;
        char component[16];
        size_t length = 0;
        while (p[length] != 0 && p[length] != '\\' && p[length] != '/') length++;
        if (length >= sizeof(component)) return -1;
        memcpy(component, p, length);
        component[length] = 0;
        p += length;
        if (strcmp(component, ".") == 0) continue;
        char next[PATH_MAX];
        if (!find_in_dir(current, component, next, sizeof(next), -1)) return -1;
        snprintf(current, sizeof(current), "%s", next);
    }
    if (strlen(current) >= out_size) return -1;
    snprintf(out, out_size, "%s", current);
    return 0;
}

static int folder_entry(const char *host_path, const char *dos_name, game_cd_entry *entry)
{
    struct stat st;
    if (stat(host_path, &st) != 0 || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) return -1;
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->dos_name, sizeof(entry->dos_name), "%s", dos_name);
    entry->size = S_ISREG(st.st_mode) ? (uint32_t)st.st_size : 0;
    entry->directory = S_ISDIR(st.st_mode);
    return 0;
}

/* ---- either ---- */

int Game_CdFind(const char *path, game_cd_entry *entry)
{
    if (data_file != NULL) return image_find(path, entry);
    if (disc_dir[0] == 0) return -1;
    char host[PATH_MAX];
    if (folder_resolve(path, host, sizeof(host)) != 0) return -1;
    const char *base = strrchr(host, '/');
    char dos_name[13] = "";
    if (base != NULL && dos_name_of(base + 1, dos_name) != 0) dos_name[0] = 0;
    return folder_entry(host, dos_name, entry);
}

game_file *Game_CdOpen(const char *path)
{
    game_cd_entry entry;
    if (Game_CdFind(path, &entry) != 0 || entry.directory) return NULL;
    if (data_file != NULL) return game_file_cd(entry.lba, entry.size);
    char host[PATH_MAX];
    if (folder_resolve(path, host, sizeof(host)) != 0) return NULL;
    return game_file_host(fopen(host, "rb"));
}

typedef struct {
    void (*visit)(const game_cd_entry *entry, void *arg);
    void *arg;
} list_state;

static int list_entry(const game_cd_entry *entry, void *arg)
{
    list_state *state = (list_state *)arg;
    state->visit(entry, state->arg);
    return 0;
}

int Game_CdList(const char *path, void (*visit)(const game_cd_entry *entry, void *arg), void *arg)
{
    game_cd_entry dir;
    if (Game_CdFind(path, &dir) != 0 || !dir.directory) return -1;
    if (data_file != NULL) {
        list_state state = { visit, arg };
        return walk_directory(dir.lba, dir.size, list_entry, &state) < 0 ? -1 : 0;
    }
    char host[PATH_MAX];
    if (folder_resolve(path, host, sizeof(host)) != 0) return -1;
    DIR *handle = opendir(host);
    if (handle == NULL) return -1;
    for (struct dirent *item = readdir(handle); item != NULL; item = readdir(handle)) {
        char dos_name[13], child[PATH_MAX];
        game_cd_entry entry;
        if (dos_name_of(item->d_name, dos_name) != 0) continue;
        int length = snprintf(child, sizeof(child), "%s/%s", host, item->d_name);
        if (length < 0 || length >= (int)sizeof(child) || folder_entry(child, dos_name, &entry) != 0) continue;
        visit(&entry, arg);
    }
    closedir(handle);
    return 0;
}

/* One entry of a directory of either tree: the name as it is (Joliet's UCS-2
 * in ASCII, else it is skipped), no ";1", no trailing '.'. */
typedef struct {
    char name[64];
    uint32_t lba;
    uint32_t size;
    int directory;
} raw_entry;

/* At most `max` entries of the directory at lba; the number read. */
static size_t raw_directory(uint32_t lba, uint32_t size, int joliet, raw_entry *entries, size_t max)
{
    uint8_t sector[GAME_CD_SECTOR_DATA];
    size_t count = 0;
    for (uint32_t done = 0; done < size && count < max; done += GAME_CD_SECTOR_DATA) {
        if (Game_CdReadSector(lba + done / GAME_CD_SECTOR_DATA, sector) != 0) break;
        for (uint32_t at = 0; at + 34 <= GAME_CD_SECTOR_DATA && count < max;) {
            const uint8_t *record = sector + at;
            if (record[0] == 0) break;
            if (at + record[0] > GAME_CD_SECTOR_DATA || record[0] < 34) break;
            at += record[0];
            const int length = record[32];
            const uint8_t *text = record + 33;
            if (length == 1 && (text[0] == 0 || text[0] == 1)) continue;
            raw_entry *entry = &entries[count];
            int out = 0, ok = 1;
            for (int index = 0; index < length && ok; index += joliet ? 2 : 1) {
                unsigned int c = joliet ? (index + 1 < length ? ((unsigned int)text[index] << 8) | text[index + 1] : 0) : text[index];
                if (c == ';') break;
                if (c == 0 || c > 0x7e || out + 1 >= (int)sizeof(entry->name)) ok = 0;
                else entry->name[out++] = (char)c;
            }
            while (out > 0 && entry->name[out - 1] == '.') out--;
            if (!ok || out == 0) continue;
            entry->name[out] = 0;
            entry->lba = le32(record + 2);
            entry->size = le32(record + 10);
            entry->directory = (record[25] & 0x02) != 0;
            count++;
        }
    }
    return count;
}

/* The Joliet name in upper case when the ISO9660 name is it with the characters
 * outside ISO9660's d-characters written as '_', and it is a DOS 8.3 name. */
static int restore_name(const char *iso_name, const char *joliet, char *dos_name)
{
    static const char dos_only[] = "!#$%&'()-@^`{}~";
    const size_t length = strlen(iso_name);
    int dot = -1;
    if (strlen(joliet) != length || length > 12) return 0;
    for (size_t index = 0; index < length; index++) {
        const char c = (char)toupper((unsigned char)joliet[index]);
        const int d_character = isupper((unsigned char)c) || isdigit((unsigned char)c) || c == '_';
        if (c == '.') {
            if (dot >= 0 || iso_name[index] != '.') return 0;
            dot = (int)index;
        } else if (!d_character && strchr(dos_only, c) == NULL) {
            return 0;
        } else if (c != iso_name[index] && !(iso_name[index] == '_' && !d_character)) {
            return 0;
        }
        dos_name[index] = c;
    }
    dos_name[length] = 0;
    if (dot < 0 ? length > 8 : (dot == 0 || dot > 8 || length - (size_t)dot - 1 > 3 || length - (size_t)dot - 1 == 0)) return 0;
    return strcmp(dos_name, iso_name) != 0;
}

/* The two trees walked together: a file of the Joliet directory is the one at
 * the same extent, a directory the one of the same name. */
static void restore_names(uint32_t iso_lba, uint32_t iso_size, uint32_t joliet_lba, uint32_t joliet_size, int depth)
{
    enum { MAX_ENTRIES = 1024 };
    raw_entry *iso = (raw_entry *)malloc(sizeof(raw_entry) * MAX_ENTRIES * 2);
    if (iso == NULL) return;
    raw_entry *joliet = iso + MAX_ENTRIES;
    const size_t iso_count = raw_directory(iso_lba, iso_size, 0, iso, MAX_ENTRIES);
    const size_t joliet_count = raw_directory(joliet_lba, joliet_size, 1, joliet, MAX_ENTRIES);
    for (size_t index = 0; index < iso_count; index++) {
        const raw_entry *entry = &iso[index];
        const raw_entry *match = NULL;
        int matches = 0;
        char dos_name[13];
        for (size_t other = 0; other < joliet_count; other++) {
            const raw_entry *candidate = &joliet[other];
            if (candidate->directory != entry->directory) continue;
            if (!entry->directory && candidate->lba != entry->lba) continue;
            if (strcasecmp(candidate->name, entry->name) != 0 && !restore_name(entry->name, candidate->name, dos_name)) continue;
            match = candidate;
            matches++;
        }
        if (matches != 1) continue;
        if (restore_name(entry->name, match->name, dos_name)) {
            restored_name *grown = (restored_name *)realloc(restored, sizeof(restored_name) * (restored_count + 1));
            if (grown == NULL) break;
            restored = grown;
            restored[restored_count].directory = iso_lba;
            snprintf(restored[restored_count].iso_name, sizeof(restored[restored_count].iso_name), "%s", entry->name);
            memcpy(restored[restored_count].dos_name, dos_name, sizeof(dos_name));
            restored_count++;
        }
        if (entry->directory && depth < 32) restore_names(entry->lba, entry->size, match->lba, match->size, depth + 1);
    }
    free(iso);
}

static int open_volume(void)
{
    const cd_track *data = NULL;
    for (int number = 1; number <= GAME_CD_MAX_TRACKS && data == NULL; number++) {
        if (tracks[number].present && !tracks[number].audio && !tracks[number].compressed &&
            tracks[number].path[0] != 0) {
            data = &tracks[number];
        }
    }
    if (data == NULL) return -1;
    data_file = fopen(data->path, "rb");
    if (data_file == NULL) return -1;
    data_offset = data->offset;
    data_sector_bytes = data->sector_bytes;
    data_header = data->data_header;

    uint8_t sector[GAME_CD_SECTOR_DATA];
    int primary = 0;
    for (uint32_t lba = ISO_PVD_LBA; lba < ISO_PVD_LBA + 16; lba++) {
        if (Game_CdReadSector(lba, sector) != 0 || memcmp(sector + 1, "CD001", 5) != 0) break;
        if (sector[0] == 1 && !primary) {
            root_lba = le32(sector + 156 + 2);
            root_size = le32(sector + 156 + 10);
            primary = 1;
        } else if (sector[0] == 2 && primary && sector[88] == '%' && sector[89] == '/' &&
                   (sector[90] == '@' || sector[90] == 'C' || sector[90] == 'E')) {
            /* Joliet */
            restore_names(root_lba, root_size, le32(sector + 156 + 2), le32(sector + 156 + 10), 0);
            if (trace_cd() && restored_count != 0)
                fprintf(stderr, GAME_NAME ": CD: %u names from the Joliet tree\n", (unsigned int)restored_count);
            break;
        }
        if (sector[0] == 255) break;
    }
    if (primary) return 0;
    fclose(data_file);
    data_file = NULL;
    return -1;
}

/* The first *.cue in `dir`, into cue_path. */
static int find_cue(const char *dir)
{
    DIR *handle = opendir(dir);
    if (handle == NULL) return 0;
    for (struct dirent *entry = readdir(handle); entry != NULL; entry = readdir(handle)) {
        size_t length = strlen(entry->d_name);
        if (length > 4 && strcasecmp(entry->d_name + length - 4, ".cue") == 0) {
            int written = snprintf(cue_path, sizeof(cue_path), "%s/%s", dir, entry->d_name);
            if (written < 0 || written >= (int)sizeof(cue_path)) cue_path[0] = 0;
            break;
        }
    }
    closedir(handle);
    return cue_path[0] != 0;
}

int Game_CdInit(const char *game_dir)
{
    Game_CdDeinit();
    const char *configured = getenv(GAME_ENV("CD_IMAGE"));
    char dir[PATH_MAX];
    const char *data = NULL;
    if (configured != NULL && configured[0] != 0) {
        snprintf(cue_path, sizeof(cue_path), "%s", configured);
    } else if (find_in_dir(game_dir, "CD", dir, sizeof(dir), 1)) {
        find_cue(dir);
    }
    if (cue_path[0] != 0) {
        if (load_cue(cue_path) != 0) {
            fprintf(stderr, GAME_NAME ": cannot read %s\n", cue_path);
        } else if (open_volume() == 0) {
            data = "an ISO9660 image";
        } else {
            fprintf(stderr, GAME_NAME ": no readable data track in %s\n", cue_path);
        }
#ifdef GAME_CD_MARKER
    } else if (find_in_dir(game_dir, GAME_CD_MARKER, dir, sizeof(dir), -1)) {
        /* the disc's root: game_dir, as found */
        directory_of(dir, disc_dir, sizeof(disc_dir));
        game_dir = disc_dir;
        data = "the disc's files";
        if (find_in_dir(game_dir, "AUDIO", dir, sizeof(dir), 1) && find_cue(dir) && load_cue(cue_path) != 0) {
            fprintf(stderr, GAME_NAME ": cannot read %s\n", cue_path);
            cue_path[0] = 0;
        }
#endif
    }
    int audio = 0;
    for (int number = 1; number <= GAME_CD_MAX_TRACKS; number++) {
        if (tracks[number].present && tracks[number].audio &&
            (tracks[number].compressed || file_size(tracks[number].path) > tracks[number].offset)) {
            audio++;
        }
    }
    if (data == NULL) {
#ifdef GAME_CD_OPTIONAL
        /* a game that works without its disc: not finding it is not news */
        if (trace_cd())
#endif
        {
#ifdef GAME_CD_MARKER
            fprintf(stderr, GAME_NAME ": no CD: no image in %s/CD or $" GAME_ENV("CD_IMAGE") ", and no copy of the disc (" GAME_CD_MARKER ") in %s\n",
                    game_dir, game_dir);
#else
            fprintf(stderr, GAME_NAME ": no CD: no image in %s/CD or $" GAME_ENV("CD_IMAGE") "\n", game_dir);
#endif
        }
    } else if (trace_cd()) {
        fprintf(stderr, GAME_NAME ": CD: %s from %s, %d audio tracks%s%s\n", data,
                disc_dir[0] != 0 ? disc_dir : cue_path, audio, cue_path[0] != 0 ? " in " : "",
                cue_path);
    }
    return data != NULL ? 0 : -1;
}

void Game_CdDeinit(void)
{
    if (data_file != NULL) fclose(data_file);
    data_file = NULL;
    free(restored);
    restored = NULL;
    restored_count = 0;
    memset(tracks, 0, sizeof(tracks));
    cue_path[0] = 0;
    disc_dir[0] = 0;
}

int Game_CdPresent(void)
{
    return data_file != NULL || disc_dir[0] != 0;
}

int Game_CdTrackInfo(int track, int32_t *start_frames, int *audio)
{
    if (track < 1 || track > GAME_CD_MAX_TRACKS || !tracks[track].present) return -1;
    *start_frames = tracks[track].index1;
    *audio = tracks[track].audio;
    return 0;
}

int Game_CdTocRange(int *first, int *last, int32_t *leadout)
{
    *first = *last = 0;
    for (int track = 1; track <= GAME_CD_MAX_TRACKS; track++) {
        if (!tracks[track].present) continue;
        if (*first == 0) *first = track;
        *last = track;
    }
    *leadout = toc_leadout;
    return *first != 0 ? 0 : -1;
}

int Game_CdAudioTrack(int track, game_cd_audio *audio)
{
    if (track < 1 || track > GAME_CD_MAX_TRACKS || !tracks[track].present || !tracks[track].audio) return -1;
    const cd_track *source = &tracks[track];
    audio->path = source->path;
    audio->compressed = source->compressed;
    audio->swap = source->swap;
    audio->offset = source->offset;
    audio->start_frames = source->start_frames;
    return 0;
}

}

int Game_CdLastTrack(void)
{
    for (int number = GAME_CD_MAX_TRACKS; number >= 1; number--) {
        if (tracks[number].present) return number;
    }
    return 0;
}

int Game_CdTrackIsAudio(int track)
{
    return track >= 1 && track <= GAME_CD_MAX_TRACKS && tracks[track].present && tracks[track].audio;
}

int32_t Game_CdTrackSectors(int track)
{
    if (track < 1 || track > GAME_CD_MAX_TRACKS || !tracks[track].present) return 0;
    const cd_track *source = &tracks[track];
    /* A copy that says where its tracks are on the disc (REM DISC of distrib_cd.py)
     * has them as long as on the disc: up to the next track's INDEX 01, its pregap
     * included, where the file of a track ends at the pregap (a game may check the
     * lengths, as MCI gives them, against those of its disc); the data track it
     * left out goes up to the first audio track. */
    if ((source->compressed || source->path[0] == 0) && track < GAME_CD_MAX_TRACKS && tracks[track + 1].present &&
        (source->index1 > 0 || track == 1) && tracks[track + 1].index1 > source->index1) {
        return tracks[track + 1].index1 - source->index1;
    }
    if (source->compressed) {
        /* a file of its own: as long as the decoder says, from INDEX 01 */
        static int32_t frames[GAME_CD_MAX_TRACKS + 1];
        if (frames[track] == 0) frames[track] = Game_MusicFileFrames(source->path) - source->start_frames;
        return frames[track] > 0 ? frames[track] : 0;
    }
    int64_t end = file_size(source->path);
    for (int next = track + 1; next <= GAME_CD_MAX_TRACKS; next++) {
        if (tracks[next].present && strcmp(tracks[next].path, source->path) == 0 &&
            tracks[next].offset > source->offset) {
            end = tracks[next].offset;
            break;
        }
    }
    return end > source->offset ? (int32_t)((end - source->offset) / source->sector_bytes) : 0;
}

const char *Game_CdDiscDir(void)
{
    return disc_dir;
}

const char *Game_CdInstalledPath(const char *path)
{
#ifdef GAME_CD_INSTALLED_DIR
    if (disc_dir[0] == 0) return NULL;
    while (*path == '\\' || *path == '/') path++;
    size_t length = strlen(GAME_CD_INSTALLED_DIR);
    if (strncasecmp(path, GAME_CD_INSTALLED_DIR, length) != 0) return NULL;
    if (path[length] != 0 && path[length] != '\\' && path[length] != '/') return NULL;
    return path + length;
#else
    (void)path;
    return NULL;
#endif
}
