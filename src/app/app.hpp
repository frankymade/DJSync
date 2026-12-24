#pragma once
#include "app/library_view.hpp"

namespace app {

void fill_sample(Library& lib, int tracks); // made-up tracks, for building and checking the screens

// Plays the part of the engine for the sample library.
class SampleSync {
public:
    explicit SampleSync(LibraryView& v);
    void step(float dt);
private:
    LibraryView& view_;
    std::vector<size_t> queue_;
    float wait_ = 0;
};

void title_bar(ImRect r, int page, int conflicts);
void frame(LibraryView& view); // the whole window

} // namespace app
