#include "soundcloud.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "defines.h"
#include "api.h"
#include "debug.h"
#include "db.h"
#include "downloader.h"
#include "file_utils.h"
#include "filedb.h"

// The cache folder, relative to the userdata folder of the app
#define CACHE_DIR "soundcloud-cache"
// The most tracks the cache keeps. The tracks that a fetch of this run knows stay as well.
#define CACHE_MAX_FILES 15
// The most fetches the app remembers
#define MAX_JOBS 32

#define LIST_COMMAND_TIMEOUT "15"
#define FETCH_COMMAND_TIMEOUT "30"

// The extensions of the audio that a fetch keeps. The player reads each.
static const char* const AUDIO_EXTENSIONS[] = {"m4a", "mp3", "opus", NULL};

// ============================================================================
// Account
// ============================================================================

static pthread_mutex_t account_mutex = PTHREAD_MUTEX_INITIALIZER;
static SoundCloudAccount account = {0};

bool SoundCloud_loadAccount(void) {
    char path[512];
    userdata_snpath(SOUNDCLOUD_ACCOUNT_FILE, path, sizeof(path));

    char text[1024] = "";
    FILE* f = fopen(path, "r");
    if (f) {
        size_t len = fread(text, 1, sizeof(text) - 1, f);
        text[len] = '\0';
        fclose(f);
    }

    SoundCloudAccount read;
    SoundCloud_parseAccount(text, &read);
    pthread_mutex_lock(&account_mutex);
    account = read;
    pthread_mutex_unlock(&account_mutex);
    return read.token[0] != '\0';
}

bool SoundCloud_isSignedIn(void) {
    pthread_mutex_lock(&account_mutex);
    bool signed_in = account.token[0] != '\0';
    pthread_mutex_unlock(&account_mutex);
    return signed_in;
}

const char* SoundCloud_getUser(void) {
    // Written only by SoundCloud_loadAccount(), which the screens call, thus a screen reads it
    // from its own thread
    return account.user;
}

void SoundCloud_getAccountDisplayPath(char* out, size_t out_size) {
    char path[512];
    userdata_snpath(SOUNDCLOUD_ACCOUNT_FILE, path, sizeof(path));
    if (!get_card_display_path(path, out, out_size)) snprintf(out, out_size, "%s", path);
}

// Writes the arguments of the sign-in of yt-dlp, or "" when there is no token
static void auth_args(char* out, size_t out_size) {
    pthread_mutex_lock(&account_mutex);
    SoundCloudAccount copy = account;
    pthread_mutex_unlock(&account_mutex);

    out[0] = '\0';
    if (!copy.token[0]) return;
    char safe_token[SOUNDCLOUD_MAX_TOKEN * 2];
    shell_escape(copy.token, safe_token, sizeof(safe_token));
    snprintf(out, out_size, "--username oauth --password \"%s\" ", safe_token);
}

// ============================================================================
// Running yt-dlp
// ============================================================================

// A yt-dlp that runs, read line by line. `pid` lets another thread stop it.
typedef struct {
    FILE* pipe;
    volatile pid_t pid;
} Command;

// Starts `args` after the path of yt-dlp, with its output and its errors on one pipe. The shell
// prints its pid first and then becomes yt-dlp, thus the pid is the pid of yt-dlp.
static bool command_start(Command* command, const char* args) {
    command->pipe = NULL;
    command->pid = 0;

    char safe_ytdlp[1024];
    shell_escape(Downloader_getYtdlpPath(), safe_ytdlp, sizeof(safe_ytdlp));
    size_t cmd_size = strlen(args) + sizeof(safe_ytdlp) + 64;
    char* cmd = (char*)malloc(cmd_size);
    if (!cmd) return false;
    snprintf(cmd, cmd_size, "echo $$; exec \"%s\" %s 2>&1", safe_ytdlp, args);
    command->pipe = popen(cmd, "r");
    free(cmd);
    if (!command->pipe) return false;

    char line[32];
    if (fgets(line, sizeof(line), command->pipe)) command->pid = (pid_t)atoi(line);
    return true;
}

static void command_stop(Command* command) {
    pid_t pid = command->pid;
    if (pid > 0) kill(pid, SIGTERM);
}

// Returns: true when yt-dlp exited with 0
static bool command_finish(Command* command) {
    if (!command->pipe) return false;
    int status = pclose(command->pipe);
    command->pipe = NULL;
    command->pid = 0;
    return status == 0;
}

// Turns an error line of yt-dlp into a message for the screen
static void describe_error(const char* line, char* out, size_t out_size) {
    if (strstr(line, "401") || strstr(line, "Unauthorized")) {
        snprintf(out, out_size, "SoundCloud refused the sign-in token");
    } else if (strstr(line, "403")) {
        snprintf(out, out_size, "SoundCloud refused access");
    } else if (strstr(line, "404")) {
        snprintf(out, out_size, "Not found on SoundCloud");
    } else if (strstr(line, "resolv") || strstr(line, "Network") || strstr(line, "network")) {
        snprintf(out, out_size, "Network error - check Wi-Fi");
    } else if (strstr(line, "timed out") || strstr(line, "timeout")) {
        snprintf(out, out_size, "Connection timed out");
    } else if (strstr(line, "Go+") || strstr(line, "preview") || strstr(line, "geo")) {
        snprintf(out, out_size, "This track is not available to play");
    } else {
        snprintf(out, out_size, "SoundCloud failed");
    }
}

// ============================================================================
// Lists
// ============================================================================

struct SoundCloudList {
    pthread_mutex_t mutex;
    // The page and the thread each hold one, and the last one frees the list
    int refs;
    volatile bool cancelled;
    Command command;
    SoundCloudSource source;
    char arg[SOUNDCLOUD_MAX_URL];
    SoundCloudListStatus status;
    SoundCloudItem* items;
};

static void list_release(SoundCloudList* list) {
    pthread_mutex_lock(&list->mutex);
    bool last = --list->refs == 0;
    pthread_mutex_unlock(&list->mutex);
    if (!last) return;
    pthread_mutex_destroy(&list->mutex);
    free(list->items);
    free(list);
}

// Writes the target of yt-dlp for a list. Returns: false when the list needs a profile name the
// account file does not give
static bool list_target(const SoundCloudList* list, char* out, size_t out_size) {
    char safe[SOUNDCLOUD_MAX_URL * 2];
    switch (list->source) {
        case SOUNDCLOUD_SOURCE_SEARCH:
            shell_escape(list->arg, safe, sizeof(safe));
            snprintf(out, out_size, "\"scsearch%d:%s\"", 50, safe);
            return true;
        case SOUNDCLOUD_SOURCE_LIKES:
        case SOUNDCLOUD_SOURCE_PLAYLISTS: {
            // A screen can read the account file again while the list loads
            char user[SOUNDCLOUD_MAX_USER];
            pthread_mutex_lock(&account_mutex);
            snprintf(user, sizeof(user), "%s", account.user);
            pthread_mutex_unlock(&account_mutex);
            if (!user[0]) return false;
            shell_escape(user, safe, sizeof(safe));
            snprintf(out, out_size, "\"https://soundcloud.com/%s/%s\"", safe,
                     list->source == SOUNDCLOUD_SOURCE_LIKES ? "likes" : "sets");
            return true;
        }
        case SOUNDCLOUD_SOURCE_URL:
            shell_escape(list->arg, safe, sizeof(safe));
            snprintf(out, out_size, "\"%s\"", safe);
            return true;
    }
    return false;
}

static void list_finish(SoundCloudList* list, SoundCloudItem* items, int count, const char* error) {
    pthread_mutex_lock(&list->mutex);
    list->items = items;
    list->status.count = count;
    snprintf(list->status.error, sizeof(list->status.error), "%s", error ? error : "");
    list->status.loading = false;
    pthread_mutex_unlock(&list->mutex);
}

static void* list_thread(void* arg) {
    SoundCloudList* list = (SoundCloudList*)arg;
    PWR_pinToCores(CPU_CORE_EFFICIENCY);

    char target[SOUNDCLOUD_MAX_URL * 2 + 64];
    if (!list_target(list, target, sizeof(target))) {
        list_finish(list, NULL, 0, "Add your profile name to the account file");
        list_release(list);
        return NULL;
    }

    char auth[SOUNDCLOUD_MAX_TOKEN * 2 + 64];
    auth_args(auth, sizeof(auth));

    char args[2048];
    snprintf(args, sizeof(args),
             "%s --flat-playlist -I :%d --no-warnings --socket-timeout " LIST_COMMAND_TIMEOUT " "
             "%s--print \"%s\"",
             target, SOUNDCLOUD_MAX_ITEMS, auth, SOUNDCLOUD_PRINT_FORMAT);

    SoundCloudItem* items = (SoundCloudItem*)calloc(SOUNDCLOUD_MAX_ITEMS, sizeof(SoundCloudItem));
    if (!items || !command_start(&list->command, args)) {
        free(items);
        list_finish(list, NULL, 0, "Could not start yt-dlp");
        list_release(list);
        return NULL;
    }
    if (list->cancelled) command_stop(&list->command);

    int count = 0;
    char error[128] = "";
    char line[2048];
    while (fgets(line, sizeof(line), list->command.pipe)) {
        if (strncmp(line, "ERROR", 5) == 0) {
            LOG_error("SoundCloud list: %s", line);
            if (!error[0]) describe_error(line, error, sizeof(error));
            continue;
        }
        if (count < SOUNDCLOUD_MAX_ITEMS && strchr(line, '\t') &&
            SoundCloud_parseEntry(line, &items[count])) {
            count++;
        }
    }
    bool ok = command_finish(&list->command);

    if (list->cancelled) {
        list_finish(list, items, 0, "");
    } else if (count == 0 && !ok) {
        list_finish(list, items, 0, error[0] ? error : "SoundCloud failed");
    } else {
        list_finish(list, items, count, "");
    }
    list_release(list);
    return NULL;
}

SoundCloudList* SoundCloud_openList(SoundCloudSource source, const char* arg) {
    SoundCloudList* list = (SoundCloudList*)calloc(1, sizeof(SoundCloudList));
    if (!list) return NULL;
    pthread_mutex_init(&list->mutex, NULL);
    list->refs = 2;
    list->source = source;
    snprintf(list->arg, sizeof(list->arg), "%s", arg ? arg : "");
    list->status.loading = true;

    pthread_t thread;
    if (pthread_create(&thread, NULL, list_thread, list) != 0) {
        pthread_mutex_destroy(&list->mutex);
        free(list);
        return NULL;
    }
    pthread_detach(thread);
    return list;
}

SoundCloudListStatus SoundCloud_getListStatus(SoundCloudList* list) {
    SoundCloudListStatus status = {0};
    if (!list) return status;
    pthread_mutex_lock(&list->mutex);
    status = list->status;
    pthread_mutex_unlock(&list->mutex);
    return status;
}

bool SoundCloud_getListItem(SoundCloudList* list, int index, SoundCloudItem* out) {
    if (!list || !out) return false;
    pthread_mutex_lock(&list->mutex);
    bool found = !list->status.loading && list->items && index >= 0 && index < list->status.count;
    if (found) *out = list->items[index];
    pthread_mutex_unlock(&list->mutex);
    return found;
}

void SoundCloud_closeList(SoundCloudList* list) {
    if (!list) return;
    list->cancelled = true;
    command_stop(&list->command);
    list_release(list);
}

// ============================================================================
// Fetches
// ============================================================================

typedef struct {
    bool used;
    char key[SOUNDCLOUD_MAX_ID + 8];
    SoundCloudItem item;
    SoundCloudFetchStatus status;
    bool urgent;
    unsigned seq;
} Job;

static pthread_mutex_t jobs_mutex = PTHREAD_MUTEX_INITIALIZER;
static Job jobs[MAX_JOBS];
static unsigned next_seq = 1;
static bool worker_running = false;
static volatile bool quitting = false;
static Command fetch_command;

static void cache_dir(char* out, size_t out_size) {
    userdata_snpath(CACHE_DIR, out, out_size);
}

// Returns: true when `name` is "<key>.<audio extension>"
static bool is_cache_file_of(const char* name, const char* key) {
    size_t key_len = strlen(key);
    if (strncmp(name, key, key_len) != 0 || name[key_len] != '.') return false;
    for (int i = 0; AUDIO_EXTENSIONS[i]; i++) {
        if (strcmp(name + key_len + 1, AUDIO_EXTENSIONS[i]) == 0) return true;
    }
    return false;
}

// Finds the cached file of `key` and writes its path. Returns: false when the cache has none
static bool find_cached(const char* key, char* out, size_t out_size) {
    char dir[512];
    cache_dir(dir, sizeof(dir));
    for (int i = 0; AUDIO_EXTENSIONS[i]; i++) {
        snprintf(out, out_size, "%s/%s.%s", dir, key, AUDIO_EXTENSIONS[i]);
        struct stat st;
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) return true;
    }
    out[0] = '\0';
    return false;
}

// Returns the job of `key`, or NULL. The caller holds jobs_mutex.
static Job* find_job(const char* key) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].used && strcmp(jobs[i].key, key) == 0) return &jobs[i];
    }
    return NULL;
}

// Returns a free job, or the oldest finished one. The caller holds jobs_mutex.
static Job* take_job_slot(void) {
    Job* oldest = NULL;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].used) return &jobs[i];
        SoundCloudFetchState state = jobs[i].status.state;
        bool finished = (state == SOUNDCLOUD_FETCH_READY && !jobs[i].status.save_pending) ||
                        state == SOUNDCLOUD_FETCH_FAILED;
        if (finished && (!oldest || jobs[i].seq < oldest->seq)) oldest = &jobs[i];
    }
    return oldest;
}

// Removes the files of `key` that are not finished audio: parts, thumbnails, fragments
static void remove_leftovers(const char* key) {
    char dir[512];
    cache_dir(dir, sizeof(dir));
    DIR* d = opendir(dir);
    if (!d) return;
    size_t key_len = strlen(key);
    struct dirent* entry;
    while ((entry = readdir(d)) != NULL) {
        if (strncmp(entry->d_name, key, key_len) != 0 || entry->d_name[key_len] != '.') continue;
        if (is_cache_file_of(entry->d_name, key)) continue;
        char path[800];
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        unlink(path);
    }
    closedir(d);
}

// Returns: true when a job of this run knows the file `name`. The caller holds jobs_mutex.
static bool is_known_file(const char* name) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (jobs[i].used && is_cache_file_of(name, jobs[i].key)) return true;
    }
    return false;
}

// Deletes the oldest tracks of the cache past CACHE_MAX_FILES. A file the player has open stays
// readable until it closes, thus the delete is safe while it plays.
static void prune_cache(void) {
    char dir[512];
    cache_dir(dir, sizeof(dir));
    for (;;) {
        DIR* d = opendir(dir);
        if (!d) return;
        int count = 0;
        time_t oldest_time = 0;
        char oldest[800] = "";
        struct dirent* entry;
        pthread_mutex_lock(&jobs_mutex);
        while ((entry = readdir(d)) != NULL) {
            const char* dot = strrchr(entry->d_name, '.');
            bool audio = false;
            for (int i = 0; dot && AUDIO_EXTENSIONS[i]; i++) {
                if (strcmp(dot + 1, AUDIO_EXTENSIONS[i]) == 0) audio = true;
            }
            if (!audio) continue;
            count++;
            if (is_known_file(entry->d_name)) continue;
            char path[800];
            snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
            struct stat st;
            if (stat(path, &st) == 0 && (!oldest[0] || st.st_mtime < oldest_time)) {
                oldest_time = st.st_mtime;
                snprintf(oldest, sizeof(oldest), "%s", path);
            }
        }
        pthread_mutex_unlock(&jobs_mutex);
        closedir(d);
        if (count <= CACHE_MAX_FILES || !oldest[0]) return;
        unlink(oldest);
    }
}

static void set_progress(Job* job, int percent) {
    pthread_mutex_lock(&jobs_mutex);
    // The download is most of the work. Tagging takes the rest.
    job->status.percent = percent * 9 / 10;
    pthread_mutex_unlock(&jobs_mutex);
}

// Fetches the track of `job` into the cache. Runs on the worker without jobs_mutex. Writes the
// cache path into `path`, or an error into `error`.
static bool run_fetch(Job* job, const SoundCloudItem* item, const char* key, char* path,
                      size_t path_size, char* error, size_t error_size) {
    char dir[512];
    cache_dir(dir, sizeof(dir));
    if (!mkdir_p(dir)) {
        snprintf(error, error_size, "Cannot write to the card");
        return false;
    }
    remove_leftovers(key);

    char safe_dir[1024], safe_url[SOUNDCLOUD_MAX_URL * 2], safe_ffmpeg[1024];
    shell_escape(dir, safe_dir, sizeof(safe_dir));
    shell_escape(item->url, safe_url, sizeof(safe_url));
    shell_escape(Downloader_getFfmpegPath(), safe_ffmpeg, sizeof(safe_ffmpeg));
    char auth[SOUNDCLOUD_MAX_TOKEN * 2 + 64];
    auth_args(auth, sizeof(auth));

    // AAC first, which a signed-in Go+ account gets at a higher rate, then MP3, then Opus. Each
    // plays here. The metadata names the uploader as the artist, unless the title reads
    // "Artist - Title". The artwork goes into the file for the playing screen.
    char args[4096];
    snprintf(args, sizeof(args),
             "-f \"bestaudio[ext=m4a]/bestaudio[ext=mp3]/bestaudio[ext=opus]/bestaudio\" "
             "--ffmpeg-location \"%s\" "
             "--embed-metadata --embed-thumbnail "
             "--parse-metadata \"uploader:%%(artist)s\" "
             "--parse-metadata \"title:(?P<artist>.+?) - (?P<title>.+)\" "
             "--socket-timeout " FETCH_COMMAND_TIMEOUT " --newline --progress --no-playlist --no-warnings "
             "%s-o \"%s/%s.%%(ext)s\" \"%s\"",
             safe_ffmpeg, auth, safe_dir, key, safe_url);

    if (!command_start(&fetch_command, args)) {
        snprintf(error, error_size, "Could not start yt-dlp");
        return false;
    }
    if (quitting) command_stop(&fetch_command);

    char line[1024];
    char first_error[256] = "";
    while (fgets(line, sizeof(line), fetch_command.pipe)) {
        int percent = SoundCloud_parseProgress(line);
        if (percent >= 0) {
            set_progress(job, percent);
        } else if (strncmp(line, "ERROR", 5) == 0) {
            LOG_error("SoundCloud fetch %s: %s", key, line);
            if (!first_error[0]) snprintf(first_error, sizeof(first_error), "%s", line);
        }
    }
    command_finish(&fetch_command);
    remove_leftovers(key);

    // The tagging can fail where the audio came through, thus the file decides and not the exit
    // code. Its first bytes decide the extension, which the player reads the format from.
    if (find_cached(key, path, path_size)) {
        FILE* f = fopen(path, "rb");
        unsigned char head[12] = {0};
        size_t len = f ? fread(head, 1, sizeof(head), f) : 0;
        if (f) fclose(f);
        const char* ext = SoundCloud_sniffExtension(head, len);
        if (ext) {
            const char* dot = strrchr(path, '.');
            if (dot && strcmp(dot + 1, ext) != 0) {
                char renamed[512];
                snprintf(renamed, sizeof(renamed), "%s/%s.%s", dir, key, ext);
                if (rename(path, renamed) == 0) snprintf(path, path_size, "%s", renamed);
            }
            return true;
        }
        unlink(path);
        path[0] = '\0';
        snprintf(error, error_size, "SoundCloud sent no playable audio");
        return false;
    }

    if (quitting) {
        snprintf(error, error_size, "Stopped");
    } else if (first_error[0]) {
        describe_error(first_error, error, error_size);
    } else {
        snprintf(error, error_size, "SoundCloud failed");
    }
    return false;
}

// Scans the save folder in the file index, thus the library lists the new track
static void index_saved(void) {
    DbDirResult* result = Db_getDirByPath(SOUNDCLOUD_SAVE_DIR);
    int dir_id = result ? result->dir.id : 0;
    Db_freeResult(result);
    if (dir_id <= 0) {
        if (!FileDb_waitBlocking(FileDb_scanDir(Db_getRootDirId(), false))) return;
        result = Db_getDirByPath(SOUNDCLOUD_SAVE_DIR);
        dir_id = result ? result->dir.id : 0;
        Db_freeResult(result);
        if (dir_id <= 0) return;
    }
    FileDb_waitBlocking(FileDb_scanDir(dir_id, false));
}

static bool copy_file(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    if (!in) return false;
    char temp[600];
    snprintf(temp, sizeof(temp), "%s.part", to);
    FILE* out = fopen(temp, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[64 * 1024];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fflush(out) != 0) ok = false;
    fsync(fileno(out));
    if (fclose(out) != 0) ok = false;
    if (ok && rename(temp, to) != 0) ok = false;
    if (!ok) unlink(temp);
    return ok;
}

// Copies the cached track into the save folder. Writes the library path into `saved_path`.
static bool save_track(const SoundCloudItem* item, const char* cached, char* saved_path,
                       size_t saved_size) {
    char dir[512];
    if (!get_music_abspath(SOUNDCLOUD_SAVE_DIR, dir, sizeof(dir)) || !mkdir_p(dir)) return false;

    char name[200];
    SoundCloud_saveName(item->artist, item->title, name, sizeof(name));
    const char* dot = strrchr(cached, '.');
    snprintf(saved_path, saved_size, "%s/%s%s", dir, name, dot ? dot : "");
    if (access(saved_path, F_OK) == 0) return true;
    if (!copy_file(cached, saved_path)) return false;
    index_saved();
    return true;
}

// Returns the next job to run: the urgent ones first, then the oldest. The caller holds
// jobs_mutex.
static Job* next_job(void) {
    Job* best = NULL;
    for (int i = 0; i < MAX_JOBS; i++) {
        Job* job = &jobs[i];
        bool runnable = job->used && (job->status.state == SOUNDCLOUD_FETCH_QUEUED ||
                                      (job->status.state == SOUNDCLOUD_FETCH_READY && job->status.save_pending));
        if (!runnable) continue;
        if (!best || (job->urgent && !best->urgent) ||
            (job->urgent == best->urgent && job->seq < best->seq)) {
            best = job;
        }
    }
    return best;
}

static void* worker_thread(void* arg) {
    (void)arg;
    PWR_pinToCores(CPU_CORE_EFFICIENCY);
    PWR_disableAutosleep();

    for (;;) {
        pthread_mutex_lock(&jobs_mutex);
        Job* job = quitting ? NULL : next_job();
        if (!job) {
            worker_running = false;
            pthread_mutex_unlock(&jobs_mutex);
            break;
        }
        SoundCloudItem item = job->item;
        char key[sizeof(job->key)];
        snprintf(key, sizeof(key), "%s", job->key);
        bool need_fetch = job->status.state == SOUNDCLOUD_FETCH_QUEUED;
        char path[512];
        snprintf(path, sizeof(path), "%s", job->status.path);
        if (need_fetch) {
            job->status.state = SOUNDCLOUD_FETCH_RUNNING;
            job->status.percent = 0;
        }
        pthread_mutex_unlock(&jobs_mutex);

        char error[128] = "";
        bool ready = !need_fetch;
        if (need_fetch) {
            prune_cache();
            ready = run_fetch(job, &item, key, path, sizeof(path), error, sizeof(error));
        }

        // The job can be taken for another key only once it is finished, which it is not yet
        pthread_mutex_lock(&jobs_mutex);
        bool save = ready && job->status.save_pending;
        if (need_fetch) {
            job->status.state = ready ? SOUNDCLOUD_FETCH_READY : SOUNDCLOUD_FETCH_FAILED;
            job->status.percent = ready ? 100 : 0;
            snprintf(job->status.path, sizeof(job->status.path), "%s", ready ? path : "");
            snprintf(job->status.error, sizeof(job->status.error), "%s", error);
            if (!ready) job->status.save_pending = false;
        }
        pthread_mutex_unlock(&jobs_mutex);

        if (save) {
            char saved_path[512] = "";
            bool saved = save_track(&item, path, saved_path, sizeof(saved_path));
            pthread_mutex_lock(&jobs_mutex);
            job->status.save_pending = false;
            job->status.saved = saved;
            snprintf(job->status.saved_path, sizeof(job->status.saved_path), "%s", saved ? saved_path : "");
            if (!saved) snprintf(job->status.error, sizeof(job->status.error), "Could not save to the library");
            pthread_mutex_unlock(&jobs_mutex);
        }
    }

    PWR_enableAutosleep();
    return NULL;
}

// Starts the worker when it is not running. The caller holds jobs_mutex.
static void wake_worker(void) {
    if (worker_running || quitting) return;
    pthread_t thread;
    worker_running = true;
    if (pthread_create(&thread, NULL, worker_thread, NULL) != 0) {
        worker_running = false;
        return;
    }
    pthread_detach(thread);
}

bool SoundCloud_fetch(const SoundCloudItem* item, bool urgent, bool save) {
    if (!item || item->kind != SOUNDCLOUD_ITEM_TRACK || !item->url[0] || quitting) return false;
    char key[SOUNDCLOUD_MAX_ID + 8];
    SoundCloud_cacheKey(item, key, sizeof(key));

    pthread_mutex_lock(&jobs_mutex);
    Job* job = find_job(key);
    if (job && job->status.state == SOUNDCLOUD_FETCH_FAILED) {
        // Asked again: try again
        job->status.state = SOUNDCLOUD_FETCH_QUEUED;
        job->status.error[0] = '\0';
        job->seq = next_seq++;
    }
    if (!job) {
        job = take_job_slot();
        if (!job) {
            pthread_mutex_unlock(&jobs_mutex);
            return false;
        }
        memset(job, 0, sizeof(*job));
        job->used = true;
        snprintf(job->key, sizeof(job->key), "%s", key);
        job->item = *item;
        job->seq = next_seq++;
        job->status.state = SOUNDCLOUD_FETCH_QUEUED;
        if (find_cached(key, job->status.path, sizeof(job->status.path))) {
            job->status.state = SOUNDCLOUD_FETCH_READY;
            job->status.percent = 100;
        }
    }
    if (urgent) job->urgent = true;
    if (save && !job->status.saved) job->status.save_pending = true;
    bool work = job->status.state == SOUNDCLOUD_FETCH_QUEUED || job->status.save_pending;
    if (work) wake_worker();
    pthread_mutex_unlock(&jobs_mutex);
    return true;
}

SoundCloudFetchStatus SoundCloud_getFetchStatus(const SoundCloudItem* item) {
    SoundCloudFetchStatus status;
    memset(&status, 0, sizeof(status));
    if (!item) return status;
    char key[SOUNDCLOUD_MAX_ID + 8];
    SoundCloud_cacheKey(item, key, sizeof(key));

    pthread_mutex_lock(&jobs_mutex);
    Job* job = find_job(key);
    if (job) status = job->status;
    pthread_mutex_unlock(&jobs_mutex);
    return status;
}

void SoundCloud_dropPrefetches(void) {
    pthread_mutex_lock(&jobs_mutex);
    for (int i = 0; i < MAX_JOBS; i++) {
        Job* job = &jobs[i];
        if (job->used && job->status.state == SOUNDCLOUD_FETCH_QUEUED && !job->urgent &&
            !job->status.save_pending) {
            job->used = false;
        }
    }
    pthread_mutex_unlock(&jobs_mutex);
}

void SoundCloud_quit(void) {
    quitting = true;
    command_stop(&fetch_command);
    // The worker ends with the command. A save it copies finishes first, thus the library gets no
    // half file.
    for (int i = 0; i < 30; i++) {
        pthread_mutex_lock(&jobs_mutex);
        bool running = worker_running;
        pthread_mutex_unlock(&jobs_mutex);
        if (!running) break;
        usleep(100000);
    }
}
