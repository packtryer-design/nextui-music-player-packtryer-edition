#include "ui/soundcloud_page.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "file_utils.h"
#include "soundcloud.h"
#include "toast.h"
#include "ui/confirm_dialog_page.hpp"
#include "ui/keyboard_page.hpp"
#include "ui/page/menu_page.hpp"
#include "ui/soundcloud_list_page.hpp"

using namespace input;

namespace {

/** The account file that "Sign in" writes when there is none, for the user to fill on a computer */
constexpr const char* kAccountTemplate =
    "# SoundCloud sign-in of the Music Player\n"
    "# token: the value of the oauth_token cookie of soundcloud.com in your browser\n"
    "# user: your profile name, as in soundcloud.com/<name>\n"
    "token=\n"
    "user=\n";

enum RowId : long { kSearch, kLikes, kPlaylists, kAccount };

/** Writes the template of the account file when the file does not exist */
void writeAccountTemplate() {
    char path[512];
    userdata_snpath(SOUNDCLOUD_ACCOUNT_FILE, path, sizeof(path));
    FILE* existing = fopen(path, "r");
    if (existing) {
        fclose(existing);
        return;
    }
    FILE* f = fopen(path, "w");
    if (!f) return;
    fputs(kAccountTemplate, f);
    fclose(f);
}

class SoundCloudPageImpl final : public MenuPageImpl<SoundCloudPage> {
public:
    SoundCloudPageImpl() : MenuPageImpl("SoundCloud", HELP_SOUNDCLOUD_MENU) {}

    void onEnter() override {
        SoundCloud_loadAccount();
        buildRows();
        start(rows);
    }

    /** The account file can change while the card is in a computer, but not while the app runs */
    void resume() override { buildRows(); }

    void onExit() override { SoundCloud_dropPrefetches(); }

private:
    void buildRows() {
        std::vector<MenuRow> list;
        list.push_back({.id = kSearch, .label = "Search", .onSelect = [this] { openSearch(); }});
        if (SoundCloud_isSignedIn()) {
            list.push_back({.id = kLikes, .label = "My Likes", .onSelect = [this] {
                                getNavigator().open(SoundCloudListPage(SOUNDCLOUD_SOURCE_LIKES, {}, "My Likes"));
                            }});
            list.push_back({.id = kPlaylists, .label = "My Playlists", .onSelect = [this] {
                                getNavigator().open(
                                    SoundCloudListPage(SOUNDCLOUD_SOURCE_PLAYLISTS, {}, "My Playlists"));
                            }});
        }
        const char* user = SoundCloud_getUser();
        std::string account = SoundCloud_isSignedIn()
                                  ? std::string("Account: ") + (user[0] ? user : "signed in")
                                  : std::string("Sign in");
        list.push_back({.id = kAccount, .label = account, .onSelect = [this] { openAccount(); }});
        rows.setRows(std::move(list));
    }

    void openSearch() {
        getNavigator().openForResult(KeyboardPage("Search SoundCloud", 200, lastQuery),
                                     [this](const std::string& query) {
                                         if (query.empty()) return;
                                         lastQuery = query;
                                         getNavigator().open(
                                             SoundCloudListPage(SOUNDCLOUD_SOURCE_SEARCH, query, "Search Results"));
                                     });
    }

    /**
     * The token cannot be typed here, thus the sign-in is a file on the card. The dialog says where,
     * and A reads the file again.
     */
    void openAccount() {
        writeAccountTemplate();
        char path[512];
        SoundCloud_getAccountDisplayPath(path, sizeof(path));
        const std::string message = std::string("Fill in token= and user= in ") + path +
                                    " on a computer. Read the file again now?";
        getNavigator().openForResult(ConfirmDialogPage("SoundCloud account", message), [this](const bool& yes) {
            if (!yes) return;
            const bool signedIn = SoundCloud_loadAccount();
            if (signedIn) {
                const char* user = SoundCloud_getUser();
                Toast_show(user[0] ? "Signed in" : "Signed in - add user= for your likes", TOAST_DURATION);
            } else {
                Toast_show("No token in the account file", TOAST_DURATION);
            }
            buildRows();
        });
    }

    ArrayMenuAdapter rows;
    std::string lastQuery;
};

}  // namespace

std::unique_ptr<UiPageImplBase> SoundCloudPage::createPageImpl() const {
    return std::make_unique<SoundCloudPageImpl>();
}
