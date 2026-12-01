#ifndef __SOUNDCLOUD_H__
#define __SOUNDCLOUD_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

#include "soundcloud_parse.h"

// SoundCloud through yt-dlp: lists of tracks, and the fetch of a track into a cache on the card, from
// where the music player plays it, or into the library, where it stays. Needs the helpers of the
// Downloader (Downloader_isAvailable()).

// The most items a list holds
#define SOUNDCLOUD_MAX_ITEMS 200

// The folder in the Music root that saved tracks go to
#define SOUNDCLOUD_SAVE_DIR "SoundCloud"

// The account file, relative to the userdata folder of the app
#define SOUNDCLOUD_ACCOUNT_FILE "soundcloud.txt"

// Reads the account file again. Returns: true when it names a token
bool SoundCloud_loadAccount(void);

// Returns: true when the last read of the account file found a token
bool SoundCloud_isSignedIn(void);

// Returns the profile name of the account, or "" when the file names none
const char* SoundCloud_getUser(void);

// Writes where the account file is, as the user sees the card on a computer
void SoundCloud_getAccountDisplayPath(char* out, size_t out_size);

// What a list shows
typedef enum {
    SOUNDCLOUD_SOURCE_SEARCH = 0,  // arg: the words of the search
    SOUNDCLOUD_SOURCE_LIKES,       // the likes of the account
    SOUNDCLOUD_SOURCE_PLAYLISTS,   // the playlists of the account
    SOUNDCLOUD_SOURCE_URL,         // arg: the URL of a playlist
} SoundCloudSource;

typedef struct SoundCloudList SoundCloudList;

typedef struct {
    bool loading;
    int count;
    char error[128];  // empty unless the load failed
} SoundCloudListStatus;

// Starts the load of a list in the background. The caller closes it with SoundCloud_closeList().
// Returns: NULL when the list cannot start
SoundCloudList* SoundCloud_openList(SoundCloudSource source, const char* arg);

SoundCloudListStatus SoundCloud_getListStatus(SoundCloudList* list);

// Copies the item at `index` of a loaded list into `out`. Returns: false for no such item
bool SoundCloud_getListItem(SoundCloudList* list, int index, SoundCloudItem* out);

// Stops the load and frees the list. NULL does nothing.
void SoundCloud_closeList(SoundCloudList* list);

typedef enum {
    SOUNDCLOUD_FETCH_NONE = 0,  // never asked for
    SOUNDCLOUD_FETCH_QUEUED,
    SOUNDCLOUD_FETCH_RUNNING,
    SOUNDCLOUD_FETCH_READY,     // `path` holds the track
    SOUNDCLOUD_FETCH_FAILED,
} SoundCloudFetchState;

typedef struct {
    SoundCloudFetchState state;
    int percent;           // 0-100 while it runs
    bool save_pending;     // asked to go to the library, and not there yet
    bool saved;            // in the library: `saved_path`
    char path[512];        // the cache file, once ready
    char saved_path[512];
    char error[128];
} SoundCloudFetchStatus;

// Asks for the track of `item` in the cache. `urgent` puts it before the tracks that are only
// fetched ahead. `save` also copies it into the library once it is there. A track that the cache
// holds is ready at once.
// Returns: false when the fetch cannot start
bool SoundCloud_fetch(const SoundCloudItem* item, bool urgent, bool save);

SoundCloudFetchStatus SoundCloud_getFetchStatus(const SoundCloudItem* item);

// Drops the queued fetches that no one waits for: the ones that are not urgent and not saved
void SoundCloud_dropPrefetches(void);

// Stops the fetches at the exit of the app
void SoundCloud_quit(void);

#ifdef __cplusplus
}
#endif

#endif
