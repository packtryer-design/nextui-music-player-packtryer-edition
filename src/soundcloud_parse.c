#include "soundcloud_parse.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Copies the field of `line` that ends at a tab, the end of the line or a newline into `out`, and
// returns the start of the next field, or NULL after the last one.
static const char* take_field(const char* line, char* out, size_t out_size) {
    size_t len = strcspn(line, "\t\r\n");
    if (out_size > 0) {
        size_t copy = len < out_size - 1 ? len : out_size - 1;
        memcpy(out, line, copy);
        out[copy] = '\0';
    }
    return line[len] == '\t' ? line + len + 1 : NULL;
}

// yt-dlp prints "NA" for a field it has no value for
static bool is_missing(const char* field) {
    return field[0] == '\0' || strcmp(field, "NA") == 0;
}

bool SoundCloud_isPlaylistUrl(const char* url) {
    if (!url) return false;
    return strstr(url, "/sets/") != NULL || strstr(url, "/playlists/") != NULL;
}

bool SoundCloud_parseEntry(const char* line, SoundCloudItem* out) {
    if (!line || !out) return false;
    memset(out, 0, sizeof(*out));

    char duration[32];
    const char* next = take_field(line, out->id, sizeof(out->id));
    if (next) next = take_field(next, out->url, sizeof(out->url));
    if (next) next = take_field(next, duration, sizeof(duration));
    if (next) next = take_field(next, out->artist, sizeof(out->artist));
    if (next) take_field(next, out->title, sizeof(out->title));

    if (is_missing(out->url)) return false;
    if (is_missing(out->id)) out->id[0] = '\0';
    if (is_missing(out->artist)) {
        // A page URL, soundcloud.com/<artist>/<track>, names the profile of the artist
        out->artist[0] = '\0';
        const char* host = strstr(out->url, "://soundcloud.com/");
        if (!host) host = strstr(out->url, "://m.soundcloud.com/");
        if (host) {
            const char* name = strchr(host + 3, '/') + 1;
            size_t len = strcspn(name, "/?#");
            if (len > 0 && name[len] == '/') {
                size_t copy = len < sizeof(out->artist) - 1 ? len : sizeof(out->artist) - 1;
                memcpy(out->artist, name, copy);
                out->artist[copy] = '\0';
            }
        }
    }
    if (is_missing(out->title)) {
        // The last part of the URL names the track, with "-" for each space
        const char* slash = strrchr(out->url, '/');
        snprintf(out->title, sizeof(out->title), "%.*s", (int)sizeof(out->title) - 1,
                 slash && slash[1] ? slash + 1 : out->url);
        char* query = strchr(out->title, '?');
        if (query) *query = '\0';
    }
    out->duration_sec = (int)(atof(duration) + 0.5);
    if (out->duration_sec < 0) out->duration_sec = 0;
    out->kind = SoundCloud_isPlaylistUrl(out->url) ? SOUNDCLOUD_ITEM_PLAYLIST : SOUNDCLOUD_ITEM_TRACK;
    return true;
}

// Copies `value` of `len` bytes into `out` with the spaces at either end left out
static void copy_trimmed(const char* value, size_t len, char* out, size_t out_size) {
    while (len > 0 && isspace((unsigned char)value[0])) {
        value++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)value[len - 1])) len--;
    if (out_size == 0) return;
    size_t copy = len < out_size - 1 ? len : out_size - 1;
    memcpy(out, value, copy);
    out[copy] = '\0';
}

void SoundCloud_parseAccount(const char* text, SoundCloudAccount* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!text) return;

    const char* line = text;
    while (*line) {
        size_t len = strcspn(line, "\n");
        const char* eq = (const char*)memchr(line, '=', len);
        char key[16] = "";
        if (eq && line[0] != '#') {
            copy_trimmed(line, (size_t)(eq - line), key, sizeof(key));
            const char* value = eq + 1;
            size_t value_len = len - (size_t)(value - line);
            if (strcmp(key, "token") == 0) {
                copy_trimmed(value, value_len, out->token, sizeof(out->token));
            } else if (strcmp(key, "user") == 0) {
                copy_trimmed(value, value_len, out->user, sizeof(out->user));
            }
        }
        line += len;
        if (*line == '\n') line++;
    }

    // A profile URL works as well as its name
    const char* host = strstr(out->user, "soundcloud.com/");
    if (host) {
        char name[SOUNDCLOUD_MAX_USER];
        snprintf(name, sizeof(name), "%s", host + strlen("soundcloud.com/"));
        name[strcspn(name, "/?#")] = '\0';
        snprintf(out->user, sizeof(out->user), "%s", name);
    }
}

void SoundCloud_cacheKey(const SoundCloudItem* item, char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!item) return;

    bool plain = item->id[0] != '\0';
    for (const char* c = item->id; *c && plain; c++) {
        plain = isalnum((unsigned char)*c) || *c == '_' || *c == '-';
    }
    if (plain) {
        snprintf(out, out_size, "%s", item->id);
        return;
    }

    // FNV-1a of the URL
    uint32_t hash = 2166136261u;
    for (const char* c = item->url; *c; c++) {
        hash ^= (unsigned char)*c;
        hash *= 16777619u;
    }
    snprintf(out, out_size, "u%08x", (unsigned)hash);
}

// Returns: true when `haystack` holds `needle`, with no regard to case
static bool contains_nocase(const char* haystack, const char* needle) {
    size_t len = strlen(needle);
    if (len == 0) return false;
    for (const char* h = haystack; *h; h++) {
        size_t i = 0;
        while (i < len && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == len) return true;
    }
    return false;
}

void SoundCloud_saveName(const char* artist, const char* title, char* out, size_t out_size) {
    if (!out || out_size == 0) return;
    if (!artist) artist = "";
    if (!title || !title[0]) title = "SoundCloud track";

    char name[SOUNDCLOUD_MAX_ARTIST + SOUNDCLOUD_MAX_TITLE + 4];
    if (artist[0] && !contains_nocase(title, artist) && !strstr(title, " - ")) {
        snprintf(name, sizeof(name), "%s - %s", artist, title);
    } else {
        snprintf(name, sizeof(name), "%s", title);
    }

    size_t j = 0;
    for (size_t i = 0; name[i] && j + 1 < out_size; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || strchr("/\\:*?\"<>|", c)) c = '_';
        out[j++] = (char)c;
    }
    out[j] = '\0';

    // FAT32 drops a dot or a space at the end of a name
    while (j > 0 && (out[j - 1] == '.' || out[j - 1] == ' ')) out[--j] = '\0';
    // A leading dot would hide the file from the library
    size_t lead = 0;
    while (out[lead] == '.' || out[lead] == ' ') lead++;
    if (lead > 0) memmove(out, out + lead, j - lead + 1);
    if (out[0] == '\0') snprintf(out, out_size, "SoundCloud track");
}

const char* SoundCloud_sniffExtension(const unsigned char* head, size_t len) {
    if (!head) return NULL;
    if (len >= 8 && memcmp(head + 4, "ftyp", 4) == 0) return "m4a";
    if (len >= 4 && memcmp(head, "OggS", 4) == 0) return "opus";
    if (len >= 3 && memcmp(head, "ID3", 3) == 0) return "mp3";
    if (len >= 2 && head[0] == 0xFF && (head[1] & 0xE0) == 0xE0) return "mp3";
    return NULL;
}

int SoundCloud_parseProgress(const char* line) {
    if (!line) return -1;
    const char* tag = strstr(line, "[download]");
    if (!tag) return -1;
    const char* pct = strchr(tag, '%');
    if (!pct) return -1;

    const char* start = pct;
    while (start > tag && (isdigit((unsigned char)start[-1]) || start[-1] == '.')) start--;
    if (start == pct) return -1;
    double percent = atof(start);
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    return (int)percent;
}
