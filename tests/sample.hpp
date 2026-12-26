#pragma once
#include "app/app.hpp"

// Made-up tracks and a stand-in for the engine, for drawing the screens in every state.
void fill_sample(app::Library& lib, int tracks);

class SampleBackend : public app::Backend {
public:
    explicit SampleBackend(app::App& a);
    app::LibraryView& add(const char* name, const char* folder, int tracks);
    void fill_lists();
    void fill_preview(app::App& a);
    void step(float dt);

    void pump() override {}
    void check(int64_t) override {}
    void sync(int64_t folder, bool, const std::string&, bool = false) override;
    void stop(int64_t folder) override;
    void preview(const std::string&) override { app_.setup.step = app::Preview::reading; }
    void stop_preview() override {}
    void add_folder(const std::string&) override {}
    void remove_folder(int64_t folder) override { std::erase_if(app_.folders, [&](auto& f) { return f->lib.id == folder; }); }
    void choose(const std::string& file, uint8_t pads, app::Program winner) override;
    void switch_conflict(int64_t id) override { for (auto& c : app_.conflicts) if (c.id == id) { c.winner = app::Program(1 - int(c.winner)); c.kind = app::ConflictRow::chosen; } }
    void clear_conflicts() override { std::erase_if(app_.conflicts, [](auto& c) { return c.kind == app::ConflictRow::settled; }); }
    void restore(const std::string&) override { app_.toast("Restored 12 music files and rekordbox."); }
    void start_fresh(const std::string&) override {}
    void export_missing(int64_t) override {}
    void pick_folder() override { app_.setup.folder = "D:\\Music\\House"; app_.setup.chosen = true; }
    void find_music() override {}
    void pick_library(app::Program) override {}
    void forget_library(app::Program) override {}
    void open_folder(int64_t) override {}
    void open_backups() override {}
    void open_licenses() override {}
    void open_project() override {}
    void report_problem() override {}
    void look_again() override {}
    void start_with_windows(bool on) override { app_.starts_with_windows = on; }
    void desktop_shortcut(bool on) override { app_.on_desktop = on; }
    void settings_changed() override {}
    void look_for_update() override {}
    void fetch_update() override {}
    void stop_update() override {}
    void finish_update() override {}
    void open_release(const std::string&) override {}

private:
    app::App& app_;
    struct Run { int64_t folder; std::vector<app::Track> queue; int total; float wait; };
    std::vector<Run> runs_;
};
