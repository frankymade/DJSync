#pragma once
#include "app/app.hpp"
#include "core/engine.hpp"
#include "core/update.hpp"
#include "core/watch.hpp"
#include "ui/window.hpp"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

namespace app {

// Runs the engine on a thread of its own. Only that thread touches files and databases; the window only sees finished results.
class Worker : public Backend {
public:
    Worker(App& app, std::filesystem::path data, std::filesystem::path rekordbox, std::filesystem::path serato, std::string releases = djsync::kReleases, bool counts = false);
    ~Worker() override;
    ui::Place place;                  // of the window, kept with the settings

    void pump() override;
    void check(int64_t folder) override;
    void sync(int64_t folder, bool allow_deletes, const std::string& only_file, bool quiet) override;
    void stop(int64_t folder) override;
    void preview(const std::string& folder) override;
    void stop_preview() override;
    void add_folder(const std::string& folder) override;
    void remove_folder(int64_t folder) override;
    void choose(const std::string& file, uint8_t pads, Program winner) override;
    void switch_conflict(int64_t id) override;
    void clear_conflicts() override;
    void restore(const std::string& id) override;
    void start_fresh(const std::string& file) override;
    void export_missing(int64_t folder) override;
    void pick_folder() override;
    void find_music() override;
    void pick_library(Program p) override;
    void forget_library(Program p) override;
    void open_folder(int64_t folder) override;
    void open_backups() override;
    void open_licenses() override;
    void open_project() override;
    void report_problem() override;
    void look_again() override;
    void start_with_windows(bool on) override;
    void desktop_shortcut(bool on) override;
    void settings_changed() override;
    void look_for_update() override;
    void fetch_update() override;
    void stop_update() override;
    void finish_update() override;
    void open_release(const std::string& version) override;
    enum class Restart { no, window, tray };
    Restart restart = Restart::no;    // after the end: the new exe is in place
    void drives_changed();            // window thread
    void shut_down();                 // finishes the file being written and stops; safe to call twice

private:
    enum class Kind { quick, check, look, sync, preview };
    struct Job { Kind kind = Kind::quick; int64_t folder = 0; std::shared_ptr<std::atomic<bool>> cancel; std::function<void(const Job&)> run; };
    struct Progress { Kind kind = Kind::quick; int64_t folder = 0; const char* stage = nullptr; size_t done = 0, total = 0; float part = 0; };

    void add(Job j);                  // window thread
    void loop();
    void tell(std::function<void()> f); // worker: runs on the window thread
    // The rest is for the worker thread.
    void start();
    void check_now(const Job& j, int64_t folder, bool synced = false);
    void sync_now(const Job& j, int64_t folder, djsync::SyncOptions o, bool synced_all, bool quiet);
    djsync::SyncOptions options(const Job& j);
    std::optional<djsync::SyncedFolder> folder_now(int64_t id);
    Library library(const djsync::SyncedFolder& f, const djsync::SyncReport& r, bool after_sync);
    int64_t folder_of(const std::string& file) const;
    void show_lists();
    void show_programs();
    void look_for_music();            // counts the tracks of both libraries and finds the folders they are in
    struct Watch { std::thread thread; std::atomic<bool> on = false; };
    void watch(Watch& w, const wchar_t* exe, std::function<void()> closed);
    void wait_for_rekordbox();
    void watch_folders();
    void auto_sync(int64_t folder);   // window thread: after a check that a change called for
    void changed(int64_t folder);     // window thread; 0: the rekordbox library
    // Updates have a thread of their own: a slow connection must never hold up a sync.
    enum class Task { none, look, fetch, swap };
    void update_loop();
    void update_now(Task t, const std::string& version, bool asked);
    void give(Task t);
    std::string saved() const;        // the settings as text; window thread
    void load();

    App& app_;
    const std::filesystem::path data_, given_, given_serato_; // `given_`: the rekordbox library named on the command line
    std::string chosen_, chosen_serato_; // the ones the user picked; window thread
    std::filesystem::path start_with_, serato_library_;
    bool own_rekordbox_ = false;      // the library in use was picked or named, not found; worker thread
    std::atomic<Program> primary_ = Program::serato;

    std::mutex lock_;                 // guards the next five
    std::condition_variable more_;
    std::deque<Job> jobs_;
    Job now_;
    std::vector<std::function<void()>> out_;
    Progress progress_;
    bool progress_new_ = false, quit_ = false;

    std::unique_ptr<djsync::Engine> engine_;
    std::map<int64_t, std::vector<djsync::TrackView>> views_;
    std::map<int64_t, std::vector<ConflictRow>> open_;
    std::set<int64_t> queued_;        // folders whose cues wait for rekordbox to close
    djsync::SyncReport previewed_;
    void* leave_ = nullptr;           // a Win32 event
    Watch rekordbox_, serato_;        // each sleeps until that program closes
    std::thread thread_;
    uint64_t checked_ = 0;            // when the folders were last looked at; window thread
    std::set<int64_t> due_;           // folders to sync after their next check; window thread
    std::map<int64_t, std::string> tried_; // what the last automatic sync of a folder set out to do; window thread
    bool made_shortcut_ = false;      // on the desktop, in this run; engine thread
    std::atomic<bool> auto_ = false;
    std::unique_ptr<djsync::Watcher> watcher_; // worker thread

    const std::string releases_;
    std::string was_;                 // the version that ran here before
    const bool may_count_;            // not in tests, which have a data folder of their own
    std::atomic<bool> looks_ = true, counts_ = true;
    std::mutex update_lock_;          // guards the next three
    std::condition_variable update_more_;
    Task task_ = Task::none;
    std::string task_version_;
    bool update_quit_ = false;
    void* stop_update_ = nullptr;     // a Win32 event: give up the connection
    void count();
    std::thread updates_;
};

} // namespace app
