#include "core/watch.hpp"
#include "core/engine.hpp"
#include <Windows.h>
#include <cfgmgr32.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <thread>

namespace djsync {
namespace fs = std::filesystem;

namespace {
enum Key : ULONG_PTR { kChange, kCommand };
constexpr DWORD kWhat = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;

// One watched folder. Windows writes into it, so it lives until its last answer has arrived.
struct Eye {
    OVERLAPPED ov{};
    Watcher::Place place;
    HANDLE dir = INVALID_HANDLE_VALUE;
    HCMNOTIFICATION eject = nullptr;
    void* owner = nullptr;
    alignas(DWORD) char buf[32 * 1024];

    bool ask() { return ReadDirectoryChangesW(dir, buf, sizeof buf, place.music, kWhat, nullptr, &ov, nullptr) != 0; }
    void close() { if (dir != INVALID_HANDLE_VALUE) CloseHandle(std::exchange(dir, INVALID_HANDLE_VALUE)); } // also ends a running `ask`
    ~Eye() { close(); if (eject) CM_Unregister_Notification(eject); }
};
}

struct Watcher::Inside {
    std::function<void(int64_t)> changed;
    DWORD quiet;
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    std::mutex lock;                         // guards the next four
    std::vector<Place> want;
    std::vector<Eye*> let_go;                // on a drive that is about to be ejected
    std::vector<int64_t> look;               // the drive stayed after all
    bool fresh = false, quit = false;
    HANDLE gone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<std::unique_ptr<Eye>> eyes, closing;
    std::map<int64_t, ULONGLONG> due;
    std::thread thread;

    void poke() { PostQueuedCompletionStatus(port, 0, kCommand, nullptr); }

    static DWORD CALLBACK on_eject(HCMNOTIFICATION, void* p, CM_NOTIFY_ACTION a, PCM_NOTIFY_EVENT_DATA, DWORD) {
        Eye* e = static_cast<Eye*>(p);
        auto* in = static_cast<Inside*>(e->owner);
        if (a == CM_NOTIFY_ACTION_DEVICEQUERYREMOVE) {
            { std::lock_guard g(in->lock); in->let_go.push_back(e); ResetEvent(in->gone); }
            in->poke();
            WaitForSingleObject(in->gone, 2000); // the handle has to be closed before Windows goes on
        } else if (a == CM_NOTIFY_ACTION_DEVICEQUERYREMOVEFAILED) {
            { std::lock_guard g(in->lock); in->look.push_back(e->place.id); }
            in->poke();
        }
        return ERROR_SUCCESS;
    }
    void open(const Place& p) {
        auto e = std::make_unique<Eye>();
        e->place = p;
        e->owner = this;
        e->dir = CreateFileW(long_path(p.folder).c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (e->dir == INVALID_HANDLE_VALUE || !CreateIoCompletionPort(e->dir, port, kChange, 0) || !e->ask()) return;
        CM_NOTIFY_FILTER f{sizeof f};
        f.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
        f.u.DeviceHandle.hTarget = e->dir;
        if (CM_Register_Notification(&f, e.get(), on_eject, &e->eject) != CR_SUCCESS) e->eject = nullptr; // network folders have no device
        eyes.push_back(std::move(e));
    }
    // Its answer is still on the way, so it is only put aside.
    void drop(std::unique_ptr<Eye>& e) { e->close(); closing.push_back(std::move(e)); }

    void commands() {
        std::vector<Place> places;
        std::vector<Eye*> eject;
        std::vector<int64_t> again;
        bool set;
        {
            std::lock_guard g(lock);
            eject.swap(let_go);
            again.swap(look);
            if ((set = std::exchange(fresh, false))) places = want;
        }
        for (Eye* x : eject) for (auto& e : eyes) if (e.get() == x) drop(e);
        if (!eject.empty()) SetEvent(gone);
        std::erase(eyes, nullptr);
        for (int64_t id : again) changed(id);
        if (!set) return;
        for (auto& e : eyes) if (std::find(places.begin(), places.end(), e->place) == places.end()) { due.erase(e->place.id); drop(e); }
        std::erase(eyes, nullptr);
        for (auto& p : places) if (std::none_of(eyes.begin(), eyes.end(), [&](auto& e) { return e->place == p; })) open(p);
    }
    static bool counts(const Eye& e, DWORD n) {
        if (!n) return true; // more happened than fits
        for (const char* at = e.buf;;) {
            auto& i = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
            const std::wstring_view name(i.FileName, i.FileNameLength / sizeof(wchar_t));
            if (!e.place.music) { if (name == L"master.db" || name == L"master.db-wal") return true; }
            // A folder that was renamed or removed has no music extension. DJSync's own temporary files never count.
            else if (name.find(L".djsync-") == name.npos && (i.Action != FILE_ACTION_MODIFIED || is_music(fs::path(name)))) return true;
            if (!i.NextEntryOffset) return false;
            at += i.NextEntryOffset;
        }
    }
    void run() {
        for (;;) {
            DWORD wait = INFINITE;
            const ULONGLONG now = GetTickCount64();
            for (auto it = due.begin(); it != due.end();) {
                if (it->second <= now) { const int64_t id = it->first; it = due.erase(it); changed(id); continue; }
                wait = std::min(wait, DWORD(it->second - now));
                ++it;
            }
            DWORD n = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* ov = nullptr;
            const bool ok = GetQueuedCompletionStatus(port, &n, &key, &ov, wait) != 0;
            if (!ov) {
                if (ok && key == kCommand) commands();
                std::lock_guard g(lock);
                if (quit) break;
                continue;
            }
            Eye* e = CONTAINING_RECORD(ov, Eye, ov);
            if (std::erase_if(closing, [&](auto& c) { return c.get() == e; })) continue;
            const int64_t id = e->place.id;
            if (ok && !counts(*e, n)) { if (e->ask()) continue; }
            else if (ok && e->ask()) { due[id] = GetTickCount64() + quiet; continue; }
            // The folder or its drive is gone.
            std::erase_if(eyes, [&](auto& x) { return x.get() == e; });
            due[id] = GetTickCount64() + quiet;
        }
        for (auto& e : eyes) drop(e);
        while (!closing.empty()) {
            DWORD n; ULONG_PTR key; OVERLAPPED* ov = nullptr;
            GetQueuedCompletionStatus(port, &n, &key, &ov, 2000);
            if (!ov && GetLastError() == WAIT_TIMEOUT) { for (auto& c : closing) c.release(); break; } // Windows may still write there
            if (ov) std::erase_if(closing, [&](auto& c) { return &c->ov == ov; });
        }
    }
};

Watcher::Watcher(std::function<void(int64_t)> changed, int quiet_ms) : in_(std::make_unique<Inside>()) {
    in_->changed = std::move(changed);
    in_->quiet = DWORD(quiet_ms);
    in_->thread = std::thread([p = in_.get()] { p->run(); });
}
Watcher::~Watcher() {
    { std::lock_guard g(in_->lock); in_->quit = true; }
    in_->poke();
    in_->thread.join();
    CloseHandle(in_->port);
    CloseHandle(in_->gone);
}
void Watcher::set(std::vector<Place> places) {
    { std::lock_guard g(in_->lock); in_->want = std::move(places); in_->fresh = true; }
    in_->poke();
}

} // namespace djsync
