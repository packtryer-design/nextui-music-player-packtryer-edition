#include "ui/soundcloud_list_page.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "music_session.h"
#include "player.h"
#include "playlist.h"
#include "resume.h"
#include "soundcloud.h"
#include "toast.h"
#include "ui/music_playing_page.hpp"
#include "ui/page/list_screen_controller.hpp"
#include "ui/page/screen_page.hpp"
#include "ui/view/empty_state_view.hpp"
#include "ui/view/list_adapter.hpp"
#include "ui/view/list_screen_view.hpp"
#include "ui/view/rich_list_row_view.hpp"
#include "ui_fonts.h"

using namespace input;

namespace {

constexpr const char* kLeftHints[]     = {"START", "CONTROLS", nullptr};
constexpr const char* kTrackHints[]    = {"Y", "SAVE", "B", "BACK", "A", "PLAY", nullptr};
constexpr const char* kPlaylistHints[] = {"B", "BACK", "A", "OPEN", nullptr};
constexpr const char* kBackHints[]     = {"B", "BACK", nullptr};

/** How often the rows read the state of the fetches again, while one runs */
constexpr uint32_t kFetchRefreshMs = 500;

std::string formatDuration(int seconds) {
    if (seconds <= 0) return {};
    char text[16];
    if (seconds >= 3600) {
        snprintf(text, sizeof(text), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
    } else {
        snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
    }
    return text;
}

/** The second line of a row: what the fetch of the track does, or its artist and length */
std::string getSubtitle(const SoundCloudItem& item) {
    if (item.kind == SOUNDCLOUD_ITEM_PLAYLIST) {
        return item.artist[0] ? std::string("Playlist - ") + item.artist : std::string("Playlist");
    }
    const SoundCloudFetchStatus status = SoundCloud_getFetchStatus(&item);
    if (status.state == SOUNDCLOUD_FETCH_RUNNING) return "Downloading " + std::to_string(status.percent) + "%";
    if (status.save_pending) return "Saving...";
    if (status.saved) return "Saved to library";
    if (status.state == SOUNDCLOUD_FETCH_FAILED && status.error[0]) return status.error;

    std::string text           = item.artist;
    const std::string duration = formatDuration(item.duration_sec);
    if (!duration.empty()) text += text.empty() ? duration : "  " + duration;
    return text;
}

class ItemAdapter final : public ListAdapter {
public:
    explicit ItemAdapter(const std::vector<SoundCloudItem>& items) : items(items) {}

    int getCount() const override { return static_cast<int>(items.size()); }

    long getItemId(int index) const override { return index + 1; }

    std::shared_ptr<ListItemView> getView(int index) override {
        auto row = std::make_shared<RichListRowView>(Fonts_getMedium(), Fonts_getSmall());
        syncRow(*row, index);
        return row;
    }

    void syncRow(RichListRowView& row, int index) const {
        if (index < 0 || index >= getCount()) return;
        const SoundCloudItem& item = items[static_cast<size_t>(index)];
        row.setTitle(item.title);
        row.setSubtitle(getSubtitle(item));
    }

private:
    const std::vector<SoundCloudItem>& items;
};

class SoundCloudListPageImpl final : public ScreenPageImpl<SoundCloudListPage, ListScreenView>,
                                     private ListScreenListener {
public:
    SoundCloudListPageImpl(SoundCloudSource source, std::string arg, const std::string& title)
        : ScreenPageImpl(title), source(source), arg(std::move(arg)) {
        getScreenView().setEmptyState(&emptyState);
    }

    ~SoundCloudListPageImpl() override { SoundCloud_closeList(list); }

    std::span<const ButtonRequest> getButtonRequests() const override {
        return ListScreenController::getButtonRequests();
    }

    HelpId getHelpId() const override { return HELP_SOUNDCLOUD_LIST; }

    void onEnter() override {
        getScreenView().setAdapter(adapter);
        list = SoundCloud_openList(source, arg.c_str());
        controller.start();
        updateState();
        getScheduler().postRepeating([this] { refreshRows(); }, kFetchRefreshMs);
    }

    void onTick() override {
        if (loading) {
            const SoundCloudListStatus status = SoundCloud_getListStatus(list);
            if (!list || !status.loading) finishLoad(status);
        }
        if (pendingPlay >= 0) checkPendingPlay();
        checkSaves();
    }

    bool onButtonEvent(const ButtonEvent& event) override {
        if (event.isSingleButton(Button::B)) {
            if (pendingPlay >= 0) {
                cancelPendingPlay();
            } else {
                SoundCloud_dropPrefetches();
                close();
            }
            return true;
        }
        if (controller.onButtonEvent(event)) return true;
        if (loading || pendingPlay >= 0) return false;
        const SoundCloudItem* item = getSelectedItem();
        if (!item) return false;
        if (event.isSingleButton(Button::A)) {
            if (item->kind == SOUNDCLOUD_ITEM_PLAYLIST) {
                getNavigator().open(SoundCloudListPage(SOUNDCLOUD_SOURCE_URL, item->url, item->title));
            } else {
                requestPlay(controller.getSelectedIndex());
            }
            return true;
        }
        if (event.isSingleButton(Button::Y) && item->kind == SOUNDCLOUD_ITEM_TRACK) {
            save(controller.getSelectedIndex());
            return true;
        }
        return false;
    }

private:
    void onSelectionChanged(int) override { updateHints(); }

    const SoundCloudItem* getItem(int index) const {
        if (index < 0 || index >= static_cast<int>(items.size())) return nullptr;
        return &items[static_cast<size_t>(index)];
    }

    const SoundCloudItem* getSelectedItem() const { return getItem(controller.getSelectedIndex()); }

    void finishLoad(const SoundCloudListStatus& status) {
        loading = false;
        items.clear();
        for (int i = 0; i < status.count; i++) {
            SoundCloudItem item;
            if (SoundCloud_getListItem(list, i, &item)) items.push_back(item);
        }
        error = status.error;
        if (!list) error = "Could not start the list";
        controller.notifyDataChanged();
        updateState();
    }

    void updateState() {
        if (loading) {
            emptyState.setMessage(source == SOUNDCLOUD_SOURCE_SEARCH ? "Searching..." : "Loading...");
            getScreenView().setEmptyStateForced(true);
        } else {
            getScreenView().setEmptyStateForced(false);
            emptyState.setMessage(!error.empty() ? error : "Nothing here");
        }
        emptyState.setLine("");
        updateHints();
    }

    void updateHints() {
        const SoundCloudItem* item = loading ? nullptr : getSelectedItem();
        const char* const* right   = kBackHints;
        if (item) right = item->kind == SOUNDCLOUD_ITEM_PLAYLIST ? kPlaylistHints : kTrackHints;
        getScreenView().getButtonHintsView().setHints(kLeftHints, right);
    }

    /** The rows show the progress of the fetches, which run on their own */
    void refreshRows() {
        if (loading) return;
        const int count = controller.getItemCount();
        for (int i = 0; i < count; i++) {
            adapter.syncRow(static_cast<RichListRowView&>(controller.getItemView(i)), i);
        }
    }

    void requestPlay(int index) {
        const SoundCloudItem* item = getItem(index);
        if (!item || !SoundCloud_fetch(item, true, false)) {
            Toast_show("Could not fetch the track", TOAST_DURATION);
            return;
        }
        pendingPlay = index;
        playToast   = Toast_showScreenBound("Loading track...", TOAST_DURATION_FOREVER);
        checkPendingPlay();
    }

    void cancelPendingPlay() {
        pendingPlay = -1;
        Toast_dismiss(playToast);
        playToast = TOAST_TOKEN_NONE;
    }

    void checkPendingPlay() {
        const SoundCloudItem* item = getItem(pendingPlay);
        if (!item) {
            cancelPendingPlay();
            return;
        }
        const SoundCloudFetchStatus status = SoundCloud_getFetchStatus(item);
        if (status.state == SOUNDCLOUD_FETCH_READY) {
            const int index = pendingPlay;
            cancelPendingPlay();
            startPlay(index, status.path);
        } else if (status.state == SOUNDCLOUD_FETCH_FAILED || status.state == SOUNDCLOUD_FETCH_NONE) {
            cancelPendingPlay();
            Toast_show(status.error[0] ? status.error : "Could not fetch the track", TOAST_DURATION);
        }
    }

    /** Plays the cached track at `index`, fetches the next one ahead, and plays that one after it */
    void startPlay(int index, const char* path) {
        const SoundCloudItem* item = getItem(index);
        if (!item) return;
        PlaylistTrack track{};
        track.file_id = 0;
        snprintf(track.path, sizeof(track.path), "%s", path);
        snprintf(track.name, sizeof(track.name), "%s", item->title);
        track.format = Player_detectFormat(path);
        if (!MusicSession_startPlaylist(&track, 1, 0, 0)) {
            Toast_show("Could not play the track", TOAST_DURATION);
            return;
        }
        // The cache file is not part of the library, thus Resume could not find it again
        Resume_clear();

        playingIndex = index;
        controller.setSelectedIndex(index, true);
        const int next = findNextTrack(index);
        if (next >= 0) SoundCloud_fetch(getItem(next), false, false);

        getNavigator().openForResult(MusicPlayingPage{}, [this](const MusicPlayingPage::Result& result) {
            if (!result.queueEnded) return;
            const int following = findNextTrack(playingIndex);
            if (following >= 0) requestPlay(following);
        });
    }

    int findNextTrack(int index) const {
        for (int i = index + 1; i < static_cast<int>(items.size()); i++) {
            if (items[static_cast<size_t>(i)].kind == SOUNDCLOUD_ITEM_TRACK) return i;
        }
        return -1;
    }

    void save(int index) {
        const SoundCloudItem* item = getItem(index);
        if (!item) return;
        const SoundCloudFetchStatus status = SoundCloud_getFetchStatus(item);
        if (status.saved) {
            Toast_show("Already in the library", TOAST_DURATION);
            return;
        }
        if (!SoundCloud_fetch(item, false, true)) {
            Toast_show("Could not save the track", TOAST_DURATION);
            return;
        }
        for (int pending : pendingSaves) {
            if (pending == index) return;
        }
        pendingSaves.push_back(index);
        Toast_show("Saving to the library...", TOAST_DURATION);
        refreshRows();
    }

    /** Tells the end of each save that this page asked for */
    void checkSaves() {
        for (size_t i = 0; i < pendingSaves.size();) {
            const SoundCloudItem* item         = getItem(pendingSaves[i]);
            const SoundCloudFetchStatus status = item ? SoundCloud_getFetchStatus(item) : SoundCloudFetchStatus{};
            if (item && status.save_pending) {
                i++;
                continue;
            }
            if (status.saved) {
                Toast_show("Saved to Music/" SOUNDCLOUD_SAVE_DIR, TOAST_DURATION);
            } else if (item) {
                Toast_show(status.error[0] ? status.error : "Could not save the track", TOAST_DURATION);
            }
            pendingSaves.erase(pendingSaves.begin() + static_cast<long>(i));
            refreshRows();
        }
    }

    SoundCloudSource source;
    std::string arg;
    SoundCloudList* list = nullptr;
    bool loading         = true;
    std::string error;
    std::vector<SoundCloudItem> items;
    ItemAdapter adapter{items};
    EmptyStateView emptyState;
    ListScreenController controller{getScreenView(), getScheduler(), *this};
    int pendingPlay      = -1;
    int playingIndex     = -1;
    ToastToken playToast = TOAST_TOKEN_NONE;
    std::vector<int> pendingSaves;
};

}  // namespace

std::unique_ptr<UiPageImplBase> SoundCloudListPage::createPageImpl() const {
    return std::make_unique<SoundCloudListPageImpl>(source, arg, title);
}
