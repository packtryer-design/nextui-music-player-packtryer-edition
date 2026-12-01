#ifndef __UI_SOUNDCLOUD_LIST_PAGE_HPP__
#define __UI_SOUNDCLOUD_LIST_PAGE_HPP__

#include <memory>
#include <string>
#include <variant>

#include "soundcloud.h"
#include "ui/page/ui_page.hpp"

/**
 * A list of SoundCloud: the results of a search, the likes or the playlists of the account, or the
 * tracks of a playlist. A plays a track, and the next one after it ends. Y saves a track to the
 * library. A on a playlist opens it.
 */
class SoundCloudListPage final : public UiPage {
public:
    using Result = std::monostate;

    SoundCloudListPage(SoundCloudSource source, std::string arg, std::string title)
        : source(source), arg(std::move(arg)), title(std::move(title)) {}

    std::unique_ptr<UiPageImplBase> createPageImpl() const override;

private:
    SoundCloudSource source;
    std::string arg;
    std::string title;
};

#endif
