// Tests for src/soundcloud_parse.c.

#include <string.h>

#include "test.h"
#include "soundcloud_parse.h"

TEST(entry_with_every_field) {
    SoundCloudItem item;
    CHECK(SoundCloud_parseEntry("123456\thttps://api.soundcloud.com/tracks/123456\t213.6\tNightloop\t"
                                "Rain Stopped\n",
                                &item));
    CHECK(strcmp(item.id, "123456") == 0);
    CHECK(strcmp(item.url, "https://api.soundcloud.com/tracks/123456") == 0);
    CHECK(item.duration_sec == 214);
    CHECK(strcmp(item.artist, "Nightloop") == 0);
    CHECK(strcmp(item.title, "Rain Stopped") == 0);
    CHECK(item.kind == SOUNDCLOUD_ITEM_TRACK);
}

TEST(entry_with_missing_fields_reads_the_url) {
    SoundCloudItem item;
    CHECK(SoundCloud_parseEntry("NA\thttps://soundcloud.com/monster-dnb/liquid-focus?in=x\tNA\tNA\tNA", &item));
    CHECK(item.id[0] == '\0');
    CHECK(item.duration_sec == 0);
    CHECK(strcmp(item.artist, "monster-dnb") == 0);
    CHECK(strcmp(item.title, "liquid-focus") == 0);
}

TEST(entry_without_url_is_refused) {
    SoundCloudItem item;
    CHECK(!SoundCloud_parseEntry("123\tNA\t10\tA\tB", &item));
    CHECK(!SoundCloud_parseEntry("", &item));
    CHECK(!SoundCloud_parseEntry("[download] 10% of 4MiB", &item));
}

TEST(playlist_urls) {
    SoundCloudItem item;
    CHECK(SoundCloud_parseEntry("9\thttps://soundcloud.com/user/sets/dnb-mix\t0\tuser\tDnB Mix", &item));
    CHECK(item.kind == SOUNDCLOUD_ITEM_PLAYLIST);
    CHECK(SoundCloud_isPlaylistUrl("https://api.soundcloud.com/playlists/42"));
    CHECK(!SoundCloud_isPlaylistUrl("https://soundcloud.com/user/track"));
    CHECK(!SoundCloud_isPlaylistUrl(NULL));
}

TEST(account_file) {
    SoundCloudAccount account;
    SoundCloud_parseAccount("# comment token=nope\r\n token = 2-123-abc \r\nuser=dnb-fan\r\nother=x\n", &account);
    CHECK(strcmp(account.token, "2-123-abc") == 0);
    CHECK(strcmp(account.user, "dnb-fan") == 0);

    SoundCloud_parseAccount("token=\nuser=https://soundcloud.com/dnb-fan/likes", &account);
    CHECK(account.token[0] == '\0');
    CHECK(strcmp(account.user, "dnb-fan") == 0);

    SoundCloud_parseAccount(NULL, &account);
    CHECK(account.token[0] == '\0' && account.user[0] == '\0');
}

TEST(cache_key) {
    SoundCloudItem item;
    memset(&item, 0, sizeof(item));
    char key[40];

    strcpy(item.id, "123456");
    SoundCloud_cacheKey(&item, key, sizeof(key));
    CHECK(strcmp(key, "123456") == 0);

    // An id that could leave the cache folder is not used
    strcpy(item.id, "../x");
    strcpy(item.url, "https://soundcloud.com/a/b");
    SoundCloud_cacheKey(&item, key, sizeof(key));
    CHECK(key[0] == 'u' && strlen(key) == 9);

    char other[40];
    strcpy(item.url, "https://soundcloud.com/a/c");
    SoundCloud_cacheKey(&item, other, sizeof(other));
    CHECK(strcmp(key, other) != 0);
}

TEST(save_name) {
    char name[64];
    SoundCloud_saveName("Nightloop", "Rain Stopped", name, sizeof(name));
    CHECK(strcmp(name, "Nightloop - Rain Stopped") == 0);

    // The title names the artist already
    SoundCloud_saveName("monster_DNB", "monster_DNB - Liquid", name, sizeof(name));
    CHECK(strcmp(name, "monster_DNB - Liquid") == 0);
    SoundCloud_saveName("SP25", "Other - Track", name, sizeof(name));
    CHECK(strcmp(name, "Other - Track") == 0);

    SoundCloud_saveName("", "a/b: c?", name, sizeof(name));
    CHECK(strcmp(name, "a_b_ c_") == 0);

    SoundCloud_saveName(NULL, "...hidden. ", name, sizeof(name));
    CHECK(strcmp(name, "hidden") == 0);

    SoundCloud_saveName("", "", name, sizeof(name));
    CHECK(strcmp(name, "SoundCloud track") == 0);

    // Cut to "Artist ", whose space FAT32 would drop
    char small[8];
    SoundCloud_saveName("Artist", "Title", small, sizeof(small));
    CHECK(strcmp(small, "Artist") == 0);
}

TEST(sniff_extension) {
    const unsigned char m4a[] = {0, 0, 0, 0x20, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '};
    const unsigned char ogg[] = {'O', 'g', 'g', 'S', 0};
    const unsigned char id3[] = {'I', 'D', '3', 4};
    const unsigned char frame[] = {0xFF, 0xFB, 0x90};
    const unsigned char html[] = {'<', 'h', 't', 'm'};
    CHECK(strcmp(SoundCloud_sniffExtension(m4a, sizeof(m4a)), "m4a") == 0);
    CHECK(strcmp(SoundCloud_sniffExtension(ogg, sizeof(ogg)), "opus") == 0);
    CHECK(strcmp(SoundCloud_sniffExtension(id3, sizeof(id3)), "mp3") == 0);
    CHECK(strcmp(SoundCloud_sniffExtension(frame, sizeof(frame)), "mp3") == 0);
    CHECK(SoundCloud_sniffExtension(html, sizeof(html)) == NULL);
    CHECK(SoundCloud_sniffExtension(m4a, 3) == NULL);
}

TEST(progress_lines) {
    CHECK(SoundCloud_parseProgress("[download]  55.3% of ~  5.21MiB at  1.23MiB/s ETA 00:03") == 55);
    CHECK(SoundCloud_parseProgress("[download] 100% of 4.00MiB") == 100);
    CHECK(SoundCloud_parseProgress("[download] Destination: x.m4a") == -1);
    CHECK(SoundCloud_parseProgress("[hlsnative] Total fragments: 30") == -1);
    CHECK(SoundCloud_parseProgress(NULL) == -1);
}

int main(void) {
    RUN(entry_with_every_field);
    RUN(entry_with_missing_fields_reads_the_url);
    RUN(entry_without_url_is_refused);
    RUN(playlist_urls);
    RUN(account_file);
    RUN(cache_key);
    RUN(save_name);
    RUN(sniff_extension);
    RUN(progress_lines);
    return test_summary();
}
