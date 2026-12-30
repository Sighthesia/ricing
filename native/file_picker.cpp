#include "file_picker.h"
#include "wallpaper_catalog.h"
#include <atomic>
#include <cstring>
#include <filesystem>
#include <gio/gio.h>
#include <glib.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace std;

namespace {

void writeWake(int fd) {
    if (fd >= 0) {
        const uint64_t one = 1;
        [[maybe_unused]] const auto r = write(fd, &one, sizeof(one));
    }
}

void drainWake(int fd) {
    if (fd >= 0) {
        uint64_t v = 0;
        while (read(fd, &v, sizeof(v)) > 0) {
        }
    }
}

string resolveStartDir(const string &dir) {
    error_code ec;
    const string norm = wallpaper_util::normalizeUserPath(dir);
    if (!norm.empty()) {
        if (fs::is_directory(norm, ec))
            return norm;
        const fs::path parent = fs::path(norm).parent_path();
        if (!parent.empty() && fs::is_directory(parent, ec))
            return parent.string();
    }
    const char *home = g_getenv("HOME");
    if (!home || !*home)
        home = g_get_home_dir();
    return home ? string(home) : string("/");
}

string trimNewlines(const char *raw) {
    if (!raw)
        return {};
    string out(raw);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
        out.pop_back();
    return out;
}

bool runHelperCommand(const vector<const gchar *> &argv, string &stdoutOut, int &exitCode) {
    gchar *out = nullptr;
    gchar *err = nullptr;
    gint status = 0;
    GError *error = nullptr;
    const gboolean ok = g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr,
                                     GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out, &err, &status, &error);
    g_free(err);
    if (error) {
        g_error_free(error);
        g_free(out);
        return false;
    }
    if (!ok) {
        g_free(out);
        return false;
    }
    stdoutOut = trimNewlines(out);
    g_free(out);
    exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

GVariant *buildImageFilters() {
    GVariantBuilder filtersBuilder;
    g_variant_builder_init(&filtersBuilder, G_VARIANT_TYPE("a(sa(us))"));

    // Filter 1: Supported wallpaper image formats
    {
        GVariantBuilder rules;
        g_variant_builder_init(&rules, G_VARIANT_TYPE("a(us)"));
        for (const char *glob : {"*.png", "*.jpg", "*.jpeg", "*.webp", "*.bmp", "*.gif", "*.jxl", "*.avif", "*.heic",
                                 "*.heif", "*.PNG", "*.JPG", "*.JPEG", "*.WEBP"}) {
            g_variant_builder_add(&rules, "(us)", uint32_t(0), glob);
        }
        g_variant_builder_add(&filtersBuilder, "(sa(us))", "图片文件", &rules);
    }

    // Filter 2: All files
    {
        GVariantBuilder rules;
        g_variant_builder_init(&rules, G_VARIANT_TYPE("a(us)"));
        g_variant_builder_add(&rules, "(us)", uint32_t(0), "*");
        g_variant_builder_add(&filtersBuilder, "(sa(us))", "所有文件", &rules);
    }

    return g_variant_builder_end(&filtersBuilder);
}

struct PortalWaitState {
    GMainLoop *loop = nullptr;
    bool gotResponse = false;
    uint32_t responseCode = 2;
    string uri;
};

void onPortalResponse(GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *,
                      GVariant *parameters, gpointer userData) {
    auto *state = static_cast<PortalWaitState *>(userData);
    if (!state || !parameters)
        return;
    guint32 code = 2;
    g_autoptr(GVariant) results = nullptr;
    g_variant_get(parameters, "(u@a{sv})", &code, &results);
    state->responseCode = code;
    state->gotResponse = true;
    if (code == 0 && results) {
        g_autoptr(GVariant) uris = g_variant_lookup_value(results, "uris", G_VARIANT_TYPE_STRING_ARRAY);
        if (uris && g_variant_n_children(uris) > 0) {
            const gchar *first = nullptr;
            g_variant_get_child(uris, 0, "&s", &first);
            if (first)
                state->uri = first;
        }
    }
    if (state->loop)
        g_main_loop_quit(state->loop);
}

bool tryXdgPortal(FilePicker::Kind kind, const string &startDir, mutex &cancelMutex, void *&activeLoop,
                  const atomic<bool> &stopping, FilePicker::Result &out) {
    g_autoptr(GError) err = nullptr;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!bus || err)
        return false;

    const char *uniqueName = g_dbus_connection_get_unique_name(bus);
    if (!uniqueName || !*uniqueName)
        return false;
    string sender(uniqueName);
    if (!sender.empty() && sender[0] == ':')
        sender.erase(0, 1);
    for (char &c : sender)
        if (c == '.')
            c = '_';

    static atomic<uint64_t> tokenSeq{1};
    const string token = "afloat_" + to_string(getpid()) + "_" + to_string(tokenSeq++);
    const string expectedPath = "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;

    g_autoptr(GMainContext) ctx = g_main_context_new();
    g_main_context_push_thread_default(ctx);
    g_autoptr(GMainLoop) loop = g_main_loop_new(ctx, FALSE);

    PortalWaitState state{loop, false, 2, {}};
    const guint subId = g_dbus_connection_signal_subscribe(
        bus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request", "Response", expectedPath.c_str(),
        nullptr, G_DBUS_SIGNAL_FLAGS_NONE, onPortalResponse, &state, nullptr);

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&opts, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    g_variant_builder_add(&opts, "{sv}", "modal", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&opts, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    const bool isDirectory =
        kind == FilePicker::Kind::WallpaperDirectory || kind == FilePicker::Kind::ScreenshotDirectory;
    if (isDirectory) {
        g_variant_builder_add(&opts, "{sv}", "directory", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&opts, "{sv}", "accept_label", g_variant_new_string("选择目录"));
    } else {
        g_variant_builder_add(&opts, "{sv}", "directory", g_variant_new_boolean(FALSE));
        g_variant_builder_add(&opts, "{sv}", "accept_label", g_variant_new_string("设为壁纸"));
        g_variant_builder_add(&opts, "{sv}", "filters", buildImageFilters());
    }
    if (!startDir.empty()) {
        // current_folder is a NUL-terminated byte array per xdg-desktop-portal spec.
        GVariant *folderBytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, startDir.c_str(), startDir.size() + 1, 1);
        g_variant_builder_add(&opts, "{sv}", "current_folder", folderBytes);
    }

    const char *title = kind == FilePicker::Kind::ScreenshotDirectory ? "选择截图保存目录"
                      : kind == FilePicker::Kind::WallpaperDirectory  ? "选择壁纸目录"
                                                                      : "选择壁纸图片";
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser",
        "OpenFile", g_variant_new("(ss@a{sv})", "", title, g_variant_builder_end(&opts)),
        G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 4000, nullptr, &err);

    if (!reply || err) {
        if (subId)
            g_dbus_connection_signal_unsubscribe(bus, subId);
        g_main_context_pop_thread_default(ctx);
        return false;
    }

    const gchar *actualPath = nullptr;
    g_variant_get(reply, "(&o)", &actualPath);
    guint altSubId = 0;
    if (actualPath && expectedPath != actualPath) {
        altSubId = g_dbus_connection_signal_subscribe(
            bus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request", "Response", actualPath, nullptr,
            G_DBUS_SIGNAL_FLAGS_NONE, onPortalResponse, &state, nullptr);
    }

    {
        lock_guard lock(cancelMutex);
        if (!stopping.load())
            activeLoop = loop;
    }
    if (!stopping.load() && !state.gotResponse)
        g_main_loop_run(loop);
    {
        lock_guard lock(cancelMutex);
        activeLoop = nullptr;
    }

    if (subId)
        g_dbus_connection_signal_unsubscribe(bus, subId);
    if (altSubId)
        g_dbus_connection_signal_unsubscribe(bus, altSubId);
    g_main_context_pop_thread_default(ctx);

    out.kind = kind;
    if (!state.gotResponse || state.responseCode == 1) {
        out.cancelled = true;
        return true;
    }
    if (state.responseCode != 0 || state.uri.empty()) {
        out.error = "文件选择未返回路径";
        return true;
    }
    g_autofree gchar *decoded = g_filename_from_uri(state.uri.c_str(), nullptr, nullptr);
    if (!decoded || !*decoded) {
        out.error = "无法解析所选路径";
        return true;
    }
    out.ok = true;
    out.path = wallpaper_util::normalizeUserPath(decoded);
    return true;
}

} // namespace

FilePicker::FilePicker() {
    wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker_ = thread([this] { workerLoop(); });
}

FilePicker::~FilePicker() {
    stopping_.store(true);
    {
        lock_guard lock(cancelMutex_);
        if (activeLoop_)
            g_main_loop_quit(static_cast<GMainLoop *>(activeLoop_));
    }
    {
        lock_guard lock(jobMutex_);
        job_.reset();
    }
    jobCv_.notify_all();
    if (worker_.joinable())
        worker_.join();
    if (wakeFd_ >= 0)
        close(wakeFd_);
}

bool FilePicker::request(Kind kind, const string &startDir) {
    if (busy_.exchange(true))
        return false;
    activeKind_.store(kind);
    {
        lock_guard lock(jobMutex_);
        if (stopping_.load()) {
            busy_.store(false);
            return false;
        }
        job_ = Job{kind, startDir};
    }
    jobCv_.notify_all();
    return true;
}

FilePicker::Result FilePicker::runPortalOrFallback(const Job &job) {
    Result result;
    result.kind = job.kind;

    // Optional headless test override so automated tests can exercise picker flows deterministically.
    if (const char *mock = g_getenv("AFLOAT_TEST_FILE_PICKER"); mock && *mock) {
        result.ok = true;
        result.path = wallpaper_util::normalizeUserPath(mock);
        return result;
    }

    const string startDir = resolveStartDir(job.startDir);
    if (tryXdgPortal(job.kind, startDir, cancelMutex_, activeLoop_, stopping_, result))
        return result;

    // Fallback 1: kdialog
    string out;
    int code = -1;
    const bool isDirectory = job.kind == Kind::WallpaperDirectory || job.kind == Kind::ScreenshotDirectory;
    const char *dirTitle = job.kind == Kind::ScreenshotDirectory ? "选择截图保存目录" : "选择壁纸目录";
    if (isDirectory) {
        if (runHelperCommand({"kdialog", "--title", dirTitle, "--getexistingdirectory", startDir.c_str(), nullptr},
                             out, code)) {
            if (code == 0 && !out.empty()) {
                result.ok = true;
                result.path = wallpaper_util::normalizeUserPath(out);
            } else {
                result.cancelled = true;
            }
            return result;
        }
    } else {
        const string filter = "图片文件 (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.jxl *.avif *.heic *.heif);;所有文件 (*)";
        if (runHelperCommand(
                {"kdialog", "--title", "选择壁纸图片", "--getopenfilename", startDir.c_str(), filter.c_str(), nullptr},
                out, code)) {
            if (code == 0 && !out.empty()) {
                result.ok = true;
                result.path = wallpaper_util::normalizeUserPath(out);
            } else {
                result.cancelled = true;
            }
            return result;
        }
    }

    // Fallback 2: zenity
    const string zenDir = startDir.empty() ? string{} : (startDir + "/");
    if (isDirectory) {
        const string titleArg = string("--title=") + dirTitle;
        if (runHelperCommand({"zenity", "--file-selection", "--directory", titleArg.c_str(),
                              ("--filename=" + zenDir).c_str(), nullptr},
                             out, code)) {
            if (code == 0 && !out.empty()) {
                result.ok = true;
                result.path = wallpaper_util::normalizeUserPath(out);
            } else {
                result.cancelled = true;
            }
            return result;
        }
    } else {
        if (runHelperCommand({"zenity", "--file-selection", "--title=选择壁纸图片", ("--filename=" + zenDir).c_str(),
                              "--file-filter=图片文件 | *.png *.jpg *.jpeg *.webp *.bmp *.gif *.jxl *.avif *.heic *.heif",
                              "--file-filter=所有文件 | *", nullptr},
                             out, code)) {
            if (code == 0 && !out.empty()) {
                result.ok = true;
                result.path = wallpaper_util::normalizeUserPath(out);
            } else {
                result.cancelled = true;
            }
            return result;
        }
    }

    result.error = "系统文件选择器不可用，请直接输入路径";
    return result;
}

void FilePicker::workerLoop() {
    for (;;) {
        Job current;
        {
            unique_lock lock(jobMutex_);
            jobCv_.wait(lock, [&] { return stopping_.load() || job_.has_value(); });
            if (stopping_.load())
                return;
            current = std::move(*job_);
            job_.reset();
        }

        Result res = runPortalOrFallback(current);
        {
            lock_guard lock(publishMutex_);
            pendingResult_ = std::move(res);
        }
        busy_.store(false);
        writeWake(wakeFd_);
    }
}

optional<FilePicker::Result> FilePicker::drain() {
    drainWake(wakeFd_);
    lock_guard lock(publishMutex_);
    if (!pendingResult_)
        return nullopt;
    Result out = std::move(*pendingResult_);
    pendingResult_.reset();
    return out;
}
