#ifndef __SOUNDCLOUD_PARSE_H__
#define __SOUNDCLOUD_PARSE_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

// The text of SoundCloud that yt-dlp gives, and the names that the app gives the tracks. Plain C
// with no platform include, thus the host tests reach it.

#define SOUNDCLOUD_MAX_ID 32
#define SOUNDCLOUD_MAX_URL 512
#define SOUNDCLOUD_MAX_TITLE 256
#define SOUNDCLOUD_MAX_ARTIST 128
#define SOUNDCLOUD_MAX_TOKEN 128
#define SOUNDCLOUD_MAX_USER 128

typedef enum {
    SOUNDCLOUD_ITEM_TRACK = 0,
    SOUNDCLOUD_ITEM_PLAYLIST,
} SoundCloudItemKind;

// A track or a playlist of a list
typedef struct {
    char id[SOUNDCLOUD_MAX_ID];
    char url[SOUNDCLOUD_MAX_URL];
    char title[SOUNDCLOUD_MAX_TITLE];
    char artist[SOUNDCLOUD_MAX_ARTIST];
    int duration_sec;
    SoundCloudItemKind kind;
} SoundCloudItem;

// The sign-in of the user: the OAuth token of the browser, and the name of the profile in its URL
typedef struct {
    char token[SOUNDCLOUD_MAX_TOKEN];
    char user[SOUNDCLOUD_MAX_USER];
} SoundCloudAccount;

// The fields that the list command of yt-dlp prints for each entry, apart by tabs
#define SOUNDCLOUD_PRINT_FORMAT "%(id)s\t%(url)s\t%(duration|0)s\t%(uploader|)s\t%(title|)s"

// Reads a line of SOUNDCLOUD_PRINT_FORMAT into `out`. A field that yt-dlp has no value for reads
// "NA". The title falls back to the end of the URL.
// Returns: false for a line with no URL
bool SoundCloud_parseEntry(const char* line, SoundCloudItem* out);

// Returns: true when `url` names a playlist (a set) and not a track
bool SoundCloud_isPlaylistUrl(const char* url);

// Reads the account file: a line "token=..." and a line "user=...". A line that starts with #, and
// a key it does not know, are left out. Spaces and a CR at either end of a value go.
void SoundCloud_parseAccount(const char* text, SoundCloudAccount* out);

// Writes the name of the cache file of an item, with no extension: the id when it is a plain
// number or word, else a hash of the URL.
void SoundCloud_cacheKey(const SoundCloudItem* item, char* out, size_t out_size);

// Writes the name that a saved track takes in the library, with no extension: "Artist - Title",
// or the title alone when it names the artist already. A character that a FAT32 name cannot hold
// becomes "_".
void SoundCloud_saveName(const char* artist, const char* title, char* out, size_t out_size);

// Returns the extension of the audio in `head`, the first bytes of a file: "m4a", "mp3" or "opus".
// Returns: NULL for anything else
const char* SoundCloud_sniffExtension(const unsigned char* head, size_t len);

// Reads the percent of a line of the progress of yt-dlp, "[download]  55.3% of ...".
// Returns: the percent 0-100, or -1 for another line
int SoundCloud_parseProgress(const char* line);

#ifdef __cplusplus
}
#endif

#endif
