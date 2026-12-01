#ifndef __UI_SOUNDCLOUD_PAGE_HPP__
#define __UI_SOUNDCLOUD_PAGE_HPP__

#include <memory>
#include <variant>

#include "ui/page/ui_page.hpp"

/** The SoundCloud menu: Search, and the likes and playlists of a signed-in account. */
class SoundCloudPage final : public UiPage {
public:
    using Result = std::monostate;
    std::unique_ptr<UiPageImplBase> createPageImpl() const override;
};

#endif
