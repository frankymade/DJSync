#pragma once
#include "app/library_view.hpp"
#include "ui/window.hpp"
#include <map>
#include <memory>

// The whole window: which screen is open, what it shows, and what the user asks for.
namespace app {

enum class Page { libraries, library, setup, conflicts, history, settings };

struct ConflictRow {
    enum Kind { open, chosen, settled } kind = open; // open: nobody has decided; chosen: from the next sync on
    int64_t id = 0, folder = 0;
    std::string title, artist, file, when;
    int slot = 0;
    std::optional<Cue> serato, rekordbox;
    Program winner = Program::serato;
};
struct HistoryRow {
    std::string id, folder, when;     // `id`: its backup
    int to_serato = 0, to_rekordbox = 0, conflicts = 0, problems = 0;
    bool was_restore = false, can_restore = false;
    int comments = 0;
};
struct ProgramLibrary {
    std::string file;                 // the library in use, or empty
    bool chosen = false;              // by the user
    int tracks = -1;                  // -1: not counted yet
    std::string problem;              // DJSync cannot use it
    std::string limit;                // DJSync can only read it
};
struct Programs { ProgramLibrary serato, rekordbox; bool serato_installed = false; };
struct MusicFolder { std::string name, folder; int serato = 0, rekordbox = 0; }; // tracks each library has in it
struct Preview {
    enum Step { form, reading, ready, failed } step = form;
    std::string folder, stage, problem;
    std::string own;                  // a folder the user picked that DJSync did not suggest
    bool chosen = false;              // the user picked the folder, not DJSync
    int done = 0, total = 0, tracks = 0, to_serato = 0, to_rekordbox = 0, comments = 0;
    float part = 0;
    struct Item { std::string title, text; bool last = false; };
    std::vector<Item> lists[4];       // will sync, conflicts, not in rekordbox, not supported
    void add(const std::string& name, const Track& t, Program primary);
    void sort();                      // of the tracks rekordbox does not have, those with cues come first
};
struct Update {
    enum Step { none, looking, newest, offered, fetching, ready, swapping, failed } step = none; // newest: the user asked, and there is nothing newer
    std::string version, problem;
    bool by_hand = false;             // it did not work and will not: the user has to download it
    uint64_t done = 0, total = 0;     // bytes
};
enum class Motion { windows, full, reduced };
struct Settings {
    Program primary = Program::serato;
    Motion motion = Motion::windows;
    bool frame_times = false;
    bool auto_sync = false;
    bool keep_in_tray = true;         // when the window is closed
    bool knows_tray = false;          // has been told about that
    bool look_for_updates = true;
    bool count_copy = true;           // adds one to a download counter on GitHub
    bool set_up_later = false;        // no music folder yet, and that is fine
};
struct Dialog {
    std::string title, body, confirm, cancel = "Cancel";
    std::vector<std::string> items;
    std::function<void()> yes, no;    // `no`: only for its button, not for Escape
    bool prefer_yes = false;          // Enter gives this answer
    int64_t folder = 0;               // a newer question about the same folder replaces this one
};

// Does the work. Nothing here may take time: the answers arrive in the App later.
class Backend {
public:
    virtual ~Backend() = default;
    virtual void pump() = 0;          // on every frame: hand over what is finished
    virtual void check(int64_t folder) = 0;
    virtual void sync(int64_t folder, bool allow_deletes, const std::string& only_file, bool quiet = false) = 0; // `quiet`: from the tray, so it must not open a question
    virtual void stop(int64_t folder) = 0;
    virtual void preview(const std::string& folder) = 0;
    virtual void stop_preview() = 0;
    virtual void add_folder(const std::string& folder) = 0;
    virtual void remove_folder(int64_t folder) = 0;
    virtual void choose(const std::string& file, uint8_t pads, Program winner) = 0;
    virtual void switch_conflict(int64_t id) = 0;
    virtual void clear_conflicts() = 0;
    virtual void restore(const std::string& id) = 0;
    virtual void start_fresh(const std::string& file) = 0;
    virtual void export_missing(int64_t folder) = 0;
    virtual void pick_folder() = 0;   // for the setup
    virtual void find_music() = 0;    // both libraries, and folders to suggest
    virtual void pick_library(Program p) = 0;
    virtual void forget_library(Program p) = 0; // use the one DJSync finds by itself
    virtual void open_folder(int64_t folder) = 0;
    virtual void open_backups() = 0;
    virtual void open_licenses() = 0;
    virtual void open_project() = 0;  // its page on GitHub
    virtual void report_problem() = 0; // the form for it, in the browser
    virtual void look_again() = 0;    // the user is back: see what changed in all folders
    virtual void start_with_windows(bool on) = 0;
    virtual void desktop_shortcut(bool on) = 0; // off: takes away only one that was made in this run
    virtual void settings_changed() = 0;
    virtual void look_for_update() = 0; // the user asked
    virtual void fetch_update() = 0;
    virtual void stop_update() = 0;
    virtual void finish_update() = 0; // puts the new exe in place and starts it
    virtual void open_release(const std::string& version) = 0; // its page, in the browser
};

class App {
public:
    Backend* backend = nullptr;
    std::vector<std::unique_ptr<LibraryView>> folders;
    std::vector<ConflictRow> conflicts;
    std::vector<HistoryRow> history;
    Programs programs;
    std::vector<MusicFolder> music;   // suggestions, the best one first
    bool music_known = false;
    Preview setup;
    Settings settings;
    bool started = false;             // the first answer has arrived
    bool restoring = false;
    std::string fatal;                // DJSync cannot work at all
    std::string note;                 // shown above the libraries until it is closed
    bool starts_with_windows = false;
    bool on_desktop = false;          // DJSync is there, or a shortcut to it
    bool offer_desktop = false;       // it was not when DJSync started, so the first screen asks
    bool want_desktop = true;         // the answer
    std::string version;              // of this DJSync
    Update fresh;                     // the newest version, if there is one

    void frame();                     // draws the window
    void update(bool visible);        // takes over finished work; part of `frame`, and all there is while the window is hidden
    // The small window above the tray icon.
    void popup(ui::Popup p, ImRect area, bool from_top);
    ImVec2 popup_size(ui::Popup p) const;
    void popup_opened(ui::Popup p, bool keyboard);
    std::string tray_text() const;
    bool needs_user() const;          // only they can decide what happens next
    void closing();                   // the window's close button
    void sync_libraries();            // the tray's one click: every library, no questions
    void go(Page p, bool animate = true);
    void open(int64_t folder, bool animate = true);
    void ask(Dialog d);
    void ask_held(LibraryView& f);   // about a sync that would delete many cues
    void offer_update(const std::string& version);
    void show_setup_list(int i) { setup_list_ = i; } // for the pictures
    void show_update() { update_open_ = focus_update_ = true; about_ = false; }
    bool newer_version() const { return !fresh.version.empty() && (fresh.step == Update::offered || fresh.step == Update::failed); }
    bool shown() const { return visible_; } // the window, not only the icon next to the clock
    void toast(const std::string& text, const char* action = nullptr, std::function<void()> run = {});
    void drop_toast() { toast_until_ = 0; }
    LibraryView* find(int64_t folder);
    LibraryView& add_view(int64_t folder);
    Page page() const { return page_; }
    bool syncing() const;

private:
    void libraries(ImRect r);
    void setup_page(ImRect r);
    void setup_form(ImRect r);
    void setup_result(ImRect r);
    void conflicts_page(ImRect r);
    void history_page(ImRect r);
    void settings_page(ImRect r);
    void title_bar(ImRect r);
    void dialog(ImRect r);
    void about(ImRect r);             // what DJSync is and who makes it, behind the logo
    void toasts(ImRect r);
    void update_card(ImRect r);
    void start_update();
    void overlay();
    void start(ImRect r);             // until the first folder is added
    bool first_time() const { return folders.empty() && history.empty(); }
    // The user left the setup without a folder. Without a rekordbox library the setup is still the place to be.
    bool put_off() const { return folders.empty() && settings.set_up_later && !programs.rekordbox.file.empty() && programs.rekordbox.problem.empty(); }
    void sync_all();
    void flyout(ImRect area, bool from_top);
    void show(Page p, int64_t folder = 0); // brings the window up at this screen
    struct Point { const char* glyph; bool warns; std::string title, text; const char* action = nullptr; std::function<void()> run; };
    std::vector<Point> points() const; // what the flyout has to say, the most important first
    Work waiting_work() const;        // that a click on Sync would write

    Page page_ = Page::libraries, last_ = Page::libraries;
    int64_t open_ = 0, menu_for_ = 0;
    double entered_ = -1;
    float from_ = 0;                  // the side a screen comes from
    Dialog dialog_;
    bool visible_ = false;            // can the user see the window
    std::deque<Dialog> questions_;    // after this one
    bool asking_ = false, focus_dialog_ = false, focus_page_ = false;
    std::string toast_;
    const char* toast_action_ = nullptr;
    std::function<void()> toast_run_;
    double toast_until_ = 0;
    bool update_open_ = false, focus_update_ = false, update_focused_ = false; // the card about the new version
    float update_h_ = 0;              // how much of the lower edge it takes
    bool about_ = false, focus_about_ = false;
    ui::Spring about_apart_;          // the two halves of its mark come together
    int setup_list_ = 0;
    std::vector<int64_t> batch_;      // the folders of the sync that runs now
    float batch_part_ = 0;
    struct { Work work; bool stopped = false; } last_sync_;
    int new_conflicts_ = 0;           // settled by a sync, and not looked at yet
    struct { std::string text; const char* action = nullptr; std::function<void()> run; } unseen_; // a message that came while the window was hidden
    bool popup_focus_ = false;
    ui::Scroller scroll_libraries_, scroll_setup_, scroll_conflicts_, scroll_history_, scroll_settings_;
};

} // namespace app
