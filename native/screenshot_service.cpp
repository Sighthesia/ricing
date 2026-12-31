#include "screenshot_service.h"

#include "render/codecs/image_encoder.h"
#include "render/core/image_decoder.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <glib.h>
#include <mutex>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace fs = std::filesystem;
using namespace std;

namespace capture {
namespace {

constexpr int kHideSettleMs = 50;

void shotTrace(const char *event, const char *fmt = nullptr, ...) {
    std::fprintf(stderr, "mono_us=%lld event=%s", micros(), event);
    if (fmt && *fmt) {
        std::fputc(' ', stderr);
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(stderr, fmt, ap);
        va_end(ap);
    }
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

string expandHome(string path) {
    if (path.empty())
        return path;
    if (path == "~" || path.starts_with("~/")) {
        const char *home = g_getenv("HOME");
        if (!home || !*home)
            home = g_get_home_dir();
        if (home)
            path = string(home) + path.substr(1);
    }
    return path;
}

fs::path resolveOutputDirectory(const ScreenshotSettings &cfg) {
    if (!cfg.directory.empty())
        return fs::path(expandHome(cfg.directory));
    const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    fs::path base;
    if (pics && *pics)
        base = fs::path(pics);
    else if (const char *home = g_get_home_dir())
        base = fs::path(home) / "Pictures";
    else
        base = fs::path("/tmp");
    return base / "Screenshots";
}

string extensionForFormat(string_view fmt) {
    if (fmt == "jpeg" || fmt == "jpg")
        return ".jpg";
    if (fmt == "webp")
        return ".webp";
    if (fmt == "jxl")
        return ".jxl";
    return ".png";
}

fs::path buildUniquePath(const ScreenshotSettings &cfg, const string &modeSuffix) {
    const fs::path dir = resolveOutputDirectory(cfg);
    error_code ec;
    fs::create_directories(dir, ec);

    const time_t now = time(nullptr);
    tm localTm{};
    localtime_r(&now, &localTm);
    const string pattern = cfg.filenamePattern.empty() ? string("screenshot_%Y%m%d_%H%M%S") : cfg.filenamePattern;
    char stemBuf[256];
    const size_t n = strftime(stemBuf, sizeof(stemBuf), pattern.c_str(), &localTm);
    string stem = n > 0 ? string(stemBuf, n) : string("screenshot");
    // Strip any path separators inside pattern stem for safety.
    for (char &c : stem)
        if (c == '/' || c == '\0')
            c = '_';

    const string ext = extensionForFormat(cfg.format);
    const string suffix = (cfg.appendModeSuffix && !modeSuffix.empty()) ? ("-" + modeSuffix) : string{};
    for (int i = 0; i < 1000; ++i) {
        const string num = i == 0 ? string{} : ("-" + to_string(i));
        fs::path cand = dir / (stem + num + suffix + ext);
        if (!fs::exists(cand, ec))
            return cand;
    }
    return dir / (stem + suffix + ext);
}

vector<uint8_t> encodeForFormat(const PixelImage &img, string_view fmt, int quality, string *errOut) {
    const int q = clamp(quality, 1, 100);
    if (fmt == "jpeg" || fmt == "jpg")
        return encodeJpeg(img.rgba.data(), img.width, img.height, q, errOut);
    if (fmt == "webp")
        return encodeWebp(img.rgba.data(), img.width, img.height, q, errOut);
    if (fmt == "jxl")
        return encodeJxl(img.rgba.data(), img.width, img.height, q, errOut);
    return encodePng(img.rgba.data(), img.width, img.height, errOut);
}

bool writeAllFd(int fd, const uint8_t *data, size_t size) {
    size_t off = 0;
    while (off < size) {
        const ssize_t w = write(fd, data + off, size - off);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (w == 0)
            return false;
        off += static_cast<size_t>(w);
    }
    return true;
}

bool copyBytesToClipboard(const uint8_t *data, size_t size, const char *mime) {
    if (!data || size == 0)
        return false;
    g_autofree gchar *wlCopy = g_find_program_in_path("wl-copy");
    if (!wlCopy)
        return false;
    // Write payload into a memfd and let wl-copy take it on stdin so wl-copy
    // can immediately fork/background to serve Wayland selections without blocking.
    const int mfd = memfd_create("afloat-copy", MFD_CLOEXEC);
    if (mfd < 0)
        return false;
    if (!writeAllFd(mfd, data, size) || lseek(mfd, 0, SEEK_SET) < 0) {
        close(mfd);
        return false;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        close(mfd);
        return false;
    }
    if (pid == 0) {
        if (dup2(mfd, STDIN_FILENO) < 0)
            _exit(126);
        close(mfd);
        const int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }
        const char *argv[] = {wlCopy, "--type", mime, nullptr};
        execv(wlCopy, const_cast<char *const *>(argv));
        _exit(127);
    }
    close(mfd);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool copyTextToClipboard(const string &text) {
    return copyBytesToClipboard(reinterpret_cast<const uint8_t *>(text.data()), text.size(),
                                "text/plain;charset=utf-8");
}

bool pipePngToCommand(const string &cmd, const vector<uint8_t> &png, const string &screenshotPath) {
    if (cmd.empty() || png.empty())
        return false;
    int pfd[2] = {-1, -1};
    if (pipe2(pfd, O_CLOEXEC) != 0)
        return false;
    const pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return false;
    }
    if (pid == 0) {
        close(pfd[1]);
        if (dup2(pfd[0], STDIN_FILENO) < 0)
            _exit(126);
        close(pfd[0]);
        const int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }
        if (!screenshotPath.empty()) {
            setenv("AFLOAT_SCREENSHOT_PATH", screenshotPath.c_str(), 1);
            setenv("NOCTALIA_SCREENSHOT_PATH", screenshotPath.c_str(), 1);
        }
        const char *argv[] = {"/bin/sh", "-lc", cmd.c_str(), nullptr};
        execv("/bin/sh", const_cast<char *const *>(argv));
        _exit(127);
    }
    close(pfd[0]);
    const bool wrote = writeAllFd(pfd[1], png.data(), png.size());
    close(pfd[1]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return wrote && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void spawnDetached(const vector<string> &argv) {
    if (argv.empty())
        return;
    const pid_t pid = fork();
    if (pid < 0)
        return;
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            const int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > STDERR_FILENO)
                    close(devnull);
            }
            vector<char *> cargv;
            cargv.reserve(argv.size() + 1);
            for (const auto &a : argv)
                cargv.push_back(const_cast<char *>(a.c_str()));
            cargv.push_back(nullptr);
            execvp(cargv[0], cargv.data());
            _exit(127);
        }
        _exit(0);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
}

shared_ptr<const Notices::Image> makeColorDiscNoticeImage(uint8_t r, uint8_t g, uint8_t b) {
    constexpr int kSize = 64;
    constexpr float kCenter = kSize * 0.5f;
    constexpr float kRadius = kCenter - 1.f;
    auto img = make_shared<Notices::Image>();
    img->width = kSize;
    img->height = kSize;
    img->rgba.resize(static_cast<size_t>(kSize) * kSize * 4U);
    const float luma = (0.299f * r + 0.587f * g + 0.114f * b) / 255.f;
    const float ringTarget = luma > 0.55f ? 0.f : 255.f;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float dx = x + 0.5f - kCenter;
            const float dy = y + 0.5f - kCenter;
            const float dist = hypot(dx, dy);
            const float cov = clamp(kRadius - dist + 0.5f, 0.f, 1.f);
            const float ring = clamp(dist - (kRadius - 2.f) + 0.5f, 0.f, 1.f) * 0.35f;
            auto *out = img->rgba.data() + (static_cast<size_t>(y) * kSize + x) * 4U;
            out[0] = static_cast<uint8_t>(lround(r + (ringTarget - r) * ring));
            out[1] = static_cast<uint8_t>(lround(g + (ringTarget - g) * ring));
            out[2] = static_cast<uint8_t>(lround(b + (ringTarget - b) * ring));
            out[3] = static_cast<uint8_t>(lround(cov * 255.f));
        }
    }
    return img;
}

shared_ptr<const Notices::Image> toNoticeImage(const PixelImage &thumb) {
    if (thumb.empty())
        return {};
    auto img = make_shared<Notices::Image>();
    img->width = thumb.width;
    img->height = thumb.height;
    img->rgba = thumb.rgba;
    return img;
}

} // namespace

struct ScreenshotService::Impl {
    enum class TaskKind : uint8_t {
        DeliverImage,
        CopyText,
        CopyFileImage,
        TrashFile,
    };

    struct DeliveryJob {
        TaskKind kind = TaskKind::DeliverImage;
        PixelImage image;
        ScreenshotSettings settings;
        string modeSuffix;
        bool forceCopy = false;
        bool forceSave = false;
        string textOrPath;
    };

    struct DeliveryReport {
        TaskKind kind = TaskKind::DeliverImage;
        bool ok = false;
        bool saved = false;
        bool copied = false;
        bool piped = false;
        int width = 0, height = 0;
        string savedPath;
        string error;
        PixelImage thumb;
    };

    WaylandConnection &wayland;
    RenderContext &rc;
    Niri &niri;
    Notices *notices = nullptr;
    ScreenshotSettings cfg;
    lazer::Look look;

    MultiOutputCapture capture;
    ScreenshotOverlay overlay;
    OcrResultOverlay ocrOverlay;
    OcrService ocr;
    Timer delayTimer;

    function<vector<OutputInsets>()> insetsProvider;
    function<void()> beforeCaptureHook;
    function<void()> onOcrCapsChanged;

    bool capturing = false;
    bool pendingDelay = false;
    optional<LogicalRect> lastRegion;

    // Retained OCR source pixels so PSM / language retries & "Save image" work without recapturing.
    PixelImage activeOcrImage;
    wl_output *activeOcrOutput = nullptr;
    uint64_t activeOcrReqId = 0;
    string activeOcrPsm = "auto";
    string activeOcrLang = "auto";

    // Maps local notification key -> saved file path for post-notification actions.
    unordered_map<string, string> noticePaths;
    uint64_t noticeSeq = 0;

    // Background worker for image encoding, saving, clipboard, pipe.
    int deliveryFd = -1;
    mutex deliveryMutex;
    condition_variable_any deliveryCv;
    deque<DeliveryJob> deliveryQueue;
    deque<DeliveryReport> deliveryDone;
    jthread deliveryWorker;

    Impl(WaylandConnection &w, RenderContext &r, Niri &n)
        : wayland(w), rc(r), niri(n), capture(w), overlay(w, r), ocrOverlay(w, r),
          deliveryFd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
        overlay.setCompleteCallback([this](OverlayCompletion comp) { onOverlayComplete(std::move(comp)); });
        overlay.setRedetectCallback([this](bool sensitive) -> DetectedScene {
            const auto &frames = overlay.frozenOutputs();
            if (!frames.empty())
                return detectSmartRegions(frames, &niri, currentInsets(), sensitive);
            vector<FrozenOutput> stubs;
            for (const auto &wo : wayland.outputs()) {
                if (!wo.output || wo.effectiveLogicalWidth() <= 0 || wo.effectiveLogicalHeight() <= 0)
                    continue;
                stubs.push_back({.output = wo.output,
                                 .connectorName = wo.connectorName,
                                 .logicalX = wo.logicalX,
                                 .logicalY = wo.logicalY,
                                 .logicalWidth = wo.effectiveLogicalWidth(),
                                 .logicalHeight = wo.effectiveLogicalHeight()});
            }
            return detectSmartRegions(stubs, &niri, currentInsets(), sensitive);
        });
        OcrResultOverlay::Callbacks ocb;
        ocb.onCopyText = [this](const string &text) { queueCopyText(text); };
        ocb.onSaveImage = [this] {
            if (!activeOcrImage.empty())
                queueDeliver(activeOcrImage, "ocr", false, true);
        };
        ocb.onOpenUrl = [](const string &url) { spawnDetached({"xdg-open", url}); };
        ocb.onRetry = [this](const string &psm, const string &lang) { retryOcr(psm, lang); };
        ocb.onRecapture = [this] { startOcrRegionImpl(activeOcrOutput, true); };
        ocb.onClose = [this] { ocr.cancel(); };
        ocrOverlay.setCallbacks(std::move(ocb));

        deliveryWorker = jthread([this](stop_token stop) { deliveryLoop(stop); });
    }

    ~Impl() {
        delayTimer.stop();
        capture.cancel();
        overlay.cancel();
        ocrOverlay.close();
        ocr.cancel();
        if (deliveryWorker.joinable()) {
            deliveryWorker.request_stop();
            deliveryCv.notify_all();
            deliveryWorker.join();
        }
        if (deliveryFd >= 0)
            close(deliveryFd);
    }

    void wakeMainDelivery() {
        if (deliveryFd >= 0) {
            const uint64_t one = 1;
            while (write(deliveryFd, &one, sizeof(one)) < 0 && errno == EINTR) {
            }
        }
    }

    void deliveryLoop(stop_token stop) {
        sigset_t pipeMask;
        sigemptyset(&pipeMask);
        sigaddset(&pipeMask, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &pipeMask, nullptr);

        while (!stop.stop_requested()) {
            DeliveryJob job;
            {
                unique_lock lock(deliveryMutex);
                deliveryCv.wait(lock, stop, [&] { return !deliveryQueue.empty(); });
                if (stop.stop_requested())
                    break;
                job = std::move(deliveryQueue.front());
                deliveryQueue.pop_front();
            }

            DeliveryReport rep;
            rep.kind = job.kind;

            if (job.kind == TaskKind::CopyText) {
                rep.ok = copyTextToClipboard(job.textOrPath);
                if (!rep.ok)
                    rep.error = "复制到剪贴板失败（请检查 wl-copy）";
            } else if (job.kind == TaskKind::CopyFileImage) {
                ifstream in(job.textOrPath, ios::binary);
                vector<uint8_t> bytes((istreambuf_iterator<char>(in)), istreambuf_iterator<char>());
                if (!bytes.empty()) {
                    const auto ext = fs::path(job.textOrPath).extension().string();
                    const char *mime = ext == ".jpg" || ext == ".jpeg" ? "image/jpeg"
                                     : ext == ".webp"                  ? "image/webp"
                                                                       : "image/png";
                    rep.ok = copyBytesToClipboard(bytes.data(), bytes.size(), mime);
                    rep.copied = rep.ok;
                }
                if (!rep.ok)
                    rep.error = "复制截图文件失败";
            } else if (job.kind == TaskKind::TrashFile) {
                g_autoptr(GFile) gf = g_file_new_for_path(job.textOrPath.c_str());
                GError *err = nullptr;
                rep.ok = gf && g_file_trash(gf, nullptr, &err);
                if (err) {
                    rep.error = err->message ? err->message : "删除失败";
                    g_error_free(err);
                }
                rep.savedPath = job.textOrPath;
            } else if (job.kind == TaskKind::DeliverImage) {
                rep.width = job.image.width;
                rep.height = job.image.height;
                const bool doSave = job.forceSave || (!job.forceCopy && job.settings.saveToFile);
                const bool doCopy = job.forceCopy || (!job.forceSave && job.settings.copyToClipboard);
                const bool doPipe = !job.forceCopy && !job.forceSave && job.settings.pipeToCommand &&
                                    !job.settings.pipeCommand.empty();

                if (!doSave && !doCopy && !doPipe) {
                    rep.error = "未启用任何截图输出方式（请在设置中开启保存或复制）";
                } else {
                    vector<uint8_t> pngCache;
                    auto ensurePng = [&](string *errOut) -> const vector<uint8_t> & {
                        if (pngCache.empty())
                            pngCache = encodePng(job.image.rgba.data(), job.image.width, job.image.height, errOut);
                        return pngCache;
                    };

                    string targetPathStr;
                    if (doSave || doPipe)
                        targetPathStr = buildUniquePath(job.settings, job.modeSuffix).string();

                    if (doSave) {
                        string encErr;
                        const bool isPng = job.settings.format.empty() || job.settings.format == "png";
                        vector<uint8_t> fileBytes;
                        const vector<uint8_t> *buf = nullptr;
                        if (isPng) {
                            buf = &ensurePng(&encErr);
                        } else {
                            fileBytes = encodeForFormat(job.image, job.settings.format, job.settings.quality, &encErr);
                            buf = &fileBytes;
                        }
                        if (!buf || buf->empty()) {
                            rep.error = "编码截图失败" + (encErr.empty() ? string{} : (": " + encErr));
                        } else {
                            const int fd = open(targetPathStr.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
                            if (fd < 0 || !writeAllFd(fd, buf->data(), buf->size())) {
                                if (fd >= 0)
                                    close(fd);
                                rep.error = "写入截图文件失败: " + targetPathStr;
                            } else {
                                close(fd);
                                rep.saved = true;
                                rep.savedPath = targetPathStr;
                            }
                        }
                    }

                    if (doCopy) {
                        string encErr;
                        const auto &png = ensurePng(&encErr);
                        if (!png.empty())
                            rep.copied = copyBytesToClipboard(png.data(), png.size(), "image/png");
                        if (!rep.copied && rep.error.empty())
                            rep.error = "复制到剪贴板失败（请检查 wl-copy）";
                    }

                    if (doPipe) {
                        string encErr;
                        const auto &png = ensurePng(&encErr);
                        if (!png.empty())
                            rep.piped = pipePngToCommand(job.settings.pipeCommand, png, targetPathStr);
                        if (!rep.piped && rep.error.empty())
                            rep.error = "外部管道命令执行失败";
                    }

                    rep.ok = rep.saved || rep.copied || rep.piped;
                    if (rep.ok)
                        rep.thumb = makeThumbnailRgba(job.image, 220);
                }
            }

            {
                lock_guard lock(deliveryMutex);
                deliveryDone.push_back(std::move(rep));
            }
            wakeMainDelivery();
        }
    }

    void queueDeliver(PixelImage img, string modeSuffix, bool forceCopy, bool forceSave) {
        if (img.empty())
            return;
        DeliveryJob job;
        job.kind = TaskKind::DeliverImage;
        job.image = std::move(img);
        job.settings = cfg;
        job.modeSuffix = std::move(modeSuffix);
        job.forceCopy = forceCopy;
        job.forceSave = forceSave;
        {
            lock_guard lock(deliveryMutex);
            deliveryQueue.push_back(std::move(job));
        }
        deliveryCv.notify_one();
    }

    void queueCopyText(const string &text) {
        DeliveryJob job;
        job.kind = TaskKind::CopyText;
        job.textOrPath = text;
        {
            lock_guard lock(deliveryMutex);
            deliveryQueue.push_back(std::move(job));
        }
        deliveryCv.notify_one();
    }

    void notifyInfo(const string &summary, const string &body, shared_ptr<const Notices::Image> img = {},
                    vector<pair<string, string>> actions = {}, string key = {}) {
        if (!notices)
            return;
        Notices::LocalRequest req;
        req.key = std::move(key);
        req.app = "截图";
        req.summary = summary;
        req.body = body;
        req.icon = "camera-photo";
        req.urgency = 1;
        req.timeoutMs = 5500;
        req.actions = std::move(actions);
        req.image = std::move(img);
        notices->postLocal(std::move(req));
    }

    void notifyError(const string &message) {
        if (!notices)
            return;
        Notices::LocalRequest req;
        req.app = "截图";
        req.summary = "截图失败";
        req.body = message;
        req.icon = "dialog-error";
        req.urgency = 2;
        req.timeoutMs = 6000;
        notices->postLocal(std::move(req));
    }

    wl_output *resolveOutput(wl_output *preferred) const {
        if (preferred && wayland.findOutputByWl(preferred))
            return preferred;
        if (niri.connected) {
            for (const auto &ws : niri.workspaces) {
                if (ws.focused && !ws.output.empty()) {
                    for (const auto &o : wayland.outputs())
                        if (o.output && o.connectorName == ws.output)
                            return o.output;
                }
            }
        }
        if (auto *last = wayland.lastPointerOutput(); last && wayland.findOutputByWl(last))
            return last;
        for (const auto &o : wayland.outputs())
            if (o.output)
                return o.output;
        return nullptr;
    }

    vector<OutputInsets> currentInsets() const { return insetsProvider ? insetsProvider() : vector<OutputInsets>{}; }

    void runAfterOptionalDelay(bool delay, function<void()> fn) {
        wayland.stopKeyRepeat();
        if (!delay) {
            if (beforeCaptureHook)
                beforeCaptureHook();
            fn();
            return;
        }
        // Mark pendingDelay before beforeCaptureHook so hintSuppressed() blocks re-opening popups.
        pendingDelay = true;
        if (beforeCaptureHook)
            beforeCaptureHook();
        delayTimer.start(chrono::milliseconds(kHideSettleMs), [this, fn = std::move(fn)]() mutable {
            pendingDelay = false;
            fn();
        });
    }

    void beginOcrOnImage(PixelImage img, wl_output *targetOut, optional<LogicalRect> anchorRegion = nullopt) {
        if (!cfg.ocrEnabled) {
            notifyError("OCR 文字识别功能已在设置中关闭");
            return;
        }
        if (img.empty()) {
            notifyError("选区图像为空，无法执行 OCR");
            return;
        }
        activeOcrImage = img;
        activeOcrOutput = resolveOutput(targetOut);
        activeOcrPsm = cfg.ocrPsm.empty() ? "auto" : cfg.ocrPsm;
        activeOcrLang = cfg.ocrLanguage.empty() ? "auto" : cfg.ocrLanguage;

        OcrOptions opts;
        opts.backend = cfg.ocrBackend;
        opts.language = activeOcrLang;
        opts.psm = activeOcrPsm;
        opts.customCommand = cfg.ocrCommand;
        activeOcrReqId = ocr.submit(img, std::move(opts));
        shotTrace("screenshot_ocr_submit", "w=%d h=%d psm=%s lang=%s", img.width, img.height, activeOcrPsm.c_str(),
                  activeOcrLang.c_str());

        if (cfg.ocrShowResult) {
            auto caps = ocr.capabilities();
            ocrOverlay.openLoading(activeOcrOutput, makeThumbnailRgba(img, 180), img.width, img.height, activeOcrPsm,
                                   activeOcrLang, caps.tesseractLangs, anchorRegion);
        }
    }

    void retryOcr(const string &psm, const string &lang) {
        if (activeOcrImage.empty())
            return;
        activeOcrPsm = psm;
        activeOcrLang = lang;
        OcrOptions opts;
        opts.backend = cfg.ocrBackend;
        opts.language = lang;
        opts.psm = psm;
        opts.customCommand = cfg.ocrCommand;
        activeOcrReqId = ocr.submit(activeOcrImage, std::move(opts));
    }

    void startInteractiveOverlay(OverlayMode mode, wl_output *preferred, bool delayAfterHide) {
        if (!capture.available()) {
            notifyError("当前合成器不支持 wlr-screencopy 截图协议");
            return;
        }
        if (overlay.isClosing())
            overlay.cancel();
        if (capturing || pendingDelay || overlay.isActive())
            return;
        shotTrace("screenshot_start", "mode=%d delay=%d freeze=%d", int(mode), delayAfterHide ? 1 : 0,
                  cfg.freezeScreen ? 1 : 0);

        runAfterOptionalDelay(delayAfterHide, [this, mode, preferred] {
            if (!cfg.freezeScreen && mode != OverlayMode::ColorPick) {
                OverlayConfig ocfg{
                    .freezeScreen = false,
                    .smartDetect = cfg.smartDetect,
                    .confirmRegion = cfg.confirmRegion,
                    .showMagnifier = false,
                    .showDimensions = cfg.showDimensions,
                    .hintTop = cfg.hintTop,
                    .ocrEnabled = cfg.ocrEnabled,
                    .dimOpacity = cfg.dimOpacity,
                };
                // Build lightweight output/Niri-only region hints even in non-frozen mode.
                vector<FrozenOutput> stubs;
                for (const auto &wo : wayland.outputs()) {
                    if (!wo.output || wo.effectiveLogicalWidth() <= 0 || wo.effectiveLogicalHeight() <= 0)
                        continue;
                    stubs.push_back({.output = wo.output,
                                     .connectorName = wo.connectorName,
                                     .logicalX = wo.logicalX,
                                     .logicalY = wo.logicalY,
                                     .logicalWidth = wo.effectiveLogicalWidth(),
                                     .logicalHeight = wo.effectiveLogicalHeight()});
                }
                auto detected = detectSmartRegions(stubs, &niri, currentInsets(), false);
                optional<LogicalRect> init =
                    (mode == OverlayMode::Region && cfg.rememberLastRegion) ? lastRegion : nullopt;
                overlay.begin(mode, ocfg, {}, std::move(detected), init, resolveOutput(preferred));
                shotTrace("screenshot_overlay_open", "frozen=0 outputs=%zu", stubs.size());
                return;
            }

            capturing = true;
            const bool includeCursor = mode == OverlayMode::Region && cfg.showCursor;
            capture.captureAll(includeCursor, [this, mode, preferred](vector<FrozenOutput> frames, string err) {
                capturing = false;
                if (frames.empty()) {
                    shotTrace("screenshot_capture_fail", "error=%s", err.c_str());
                    notifyError(err.empty() ? "屏幕画面捕获失败" : err);
                    return;
                }
                DetectedScene detected;
                if (mode != OverlayMode::ColorPick) {
                    detected = detectSmartRegions(frames, &niri, currentInsets(), false);
                    const bool hasDetailed = ranges::any_of(detected.regions, [](const DetectedRegion &r) {
                        return r.kind == DetectedKind::Window || r.kind == DetectedKind::Element;
                    });
                    if (!hasDetailed)
                        detected = detectSmartRegions(frames, &niri, currentInsets(), true);
                }
                OverlayConfig ocfg{
                    .freezeScreen = true,
                    .smartDetect = cfg.smartDetect,
                    .confirmRegion = cfg.confirmRegion,
                    .showMagnifier = cfg.showMagnifier,
                    .showDimensions = cfg.showDimensions,
                    .hintTop = cfg.hintTop,
                    .ocrEnabled = cfg.ocrEnabled,
                    .dimOpacity = cfg.dimOpacity,
                };
                optional<LogicalRect> init =
                    (mode == OverlayMode::Region && cfg.rememberLastRegion) ? lastRegion : nullopt;
                const size_t nFrames = frames.size();
                overlay.begin(mode, ocfg, std::move(frames), std::move(detected), init, resolveOutput(preferred));
                shotTrace("screenshot_overlay_open", "frozen=1 outputs=%zu active=%d", nFrames,
                          overlay.isActive() ? 1 : 0);
            });
        });
    }

    bool startOcrRegionImpl(wl_output *preferred, bool delayAfterHide) {
        if (!cfg.ocrEnabled) {
            notifyError("OCR 文字识别功能已在设置中关闭");
            return false;
        }
        startInteractiveOverlay(OverlayMode::OcrRegion, preferred, delayAfterHide);
        return true;
    }

    void onOverlayComplete(OverlayCompletion comp) {
        auto frames = overlay.takeFrozenOutputs();
        shotTrace("screenshot_overlay_done", "action=%d", int(comp.action));

        if (comp.action == OverlayAction::Cancel)
            return;

        if (comp.action == OverlayAction::PickColor) {
            char hexBuf[16];
            snprintf(hexBuf, sizeof(hexBuf), "#%02X%02X%02X", comp.pickedR, comp.pickedG, comp.pickedB);
            queueCopyText(hexBuf);
            char bodyBuf[64];
            snprintf(bodyBuf, sizeof(bodyBuf), "%s  ·  RGB(%u, %u, %u)  已复制到剪贴板", hexBuf, comp.pickedR,
                     comp.pickedG, comp.pickedB);
            notifyInfo("取色成功", bodyBuf, makeColorDiscNoticeImage(comp.pickedR, comp.pickedG, comp.pickedB));
            return;
        }

        if (!comp.region || !comp.region->valid())
            return;

        lastRegion = *comp.region;
        const LogicalRect region = *comp.region;
        const bool hadAnnotations = !comp.annotations.empty();

        auto deliverCropped = [this, action = comp.action, region, doc = std::move(comp.annotations),
                               hadAnnotations](PixelImage cropped) {
            if (cropped.empty()) {
                notifyError("裁剪截图区域失败");
                return;
            }
            if (action == OverlayAction::RunOcr) {
                // Run OCR on clean un-annotated cropped pixels, anchoring the floating OCR card beside the region.
                beginOcrOnImage(std::move(cropped), resolveOutput(nullptr), region);
                return;
            }
            if (hadAnnotations)
                compositeAnnotationsOntoImage(cropped, doc, region.width, region.height);
            const string suffix = hadAnnotations ? "annotated" : "region";
            queueDeliver(std::move(cropped), suffix, action == OverlayAction::ForceCopy,
                         action == OverlayAction::ForceSave);
        };

        if (!frames.empty()) {
            auto cropped = composeGlobalRegion(frames, region);
            if (cropped)
                deliverCropped(std::move(*cropped));
            else
                notifyError("裁剪截图区域失败");
            return;
        }

        // Non-frozen live mode: capture after overlay unmapped, then crop!
        capturing = true;
        delayTimer.start(chrono::milliseconds(40), [this, region, deliverCropped = std::move(deliverCropped)]() mutable {
            capture.captureAll(cfg.showCursor, [this, region, deliverCropped = std::move(deliverCropped)](
                                                   vector<FrozenOutput> liveFrames, string err) mutable {
                capturing = false;
                if (liveFrames.empty()) {
                    notifyError(err.empty() ? "实时捕获失败" : err);
                    return;
                }
                auto cropped = composeGlobalRegion(liveFrames, region);
                if (cropped)
                    deliverCropped(std::move(*cropped));
                else
                    notifyError("裁剪截图区域失败");
            });
        });
    }

    void handleDeliveryReport(DeliveryReport rep) {
        if (rep.kind == TaskKind::CopyText) {
            if (!rep.ok && !rep.error.empty())
                notifyError(rep.error);
            return;
        }
        if (rep.kind == TaskKind::CopyFileImage) {
            if (rep.ok)
                notifyInfo("已复制到剪贴板", "截图已写入剪贴板");
            else if (!rep.error.empty())
                notifyError(rep.error);
            return;
        }
        if (rep.kind == TaskKind::TrashFile) {
            if (rep.ok)
                notifyInfo("已移至回收站", fs::path(rep.savedPath).filename().string());
            else if (!rep.error.empty())
                notifyError(rep.error);
            return;
        }

        // DeliverImage
        if (!rep.ok) {
            notifyError(rep.error.empty() ? "截图输出失败" : rep.error);
            return;
        }
        char dimBuf[48];
        snprintf(dimBuf, sizeof(dimBuf), "%d × %d", rep.width, rep.height);
        string summary;
        string body;
        vector<pair<string, string>> actions;
        string key;
        if (rep.saved && rep.copied)
            summary = string("截图已保存并复制 · ") + dimBuf;
        else if (rep.saved)
            summary = string("截图已保存 · ") + dimBuf;
        else if (rep.copied)
            summary = string("截图已复制到剪贴板 · ") + dimBuf;
        else
            summary = string("截图已发送至外部命令 · ") + dimBuf;

        if (rep.saved) {
            body = rep.savedPath;
            key = "local:screenshot:" + to_string(++noticeSeq);
            if (noticePaths.size() > 64)
                noticePaths.clear();
            noticePaths[key] = rep.savedPath;
            actions.emplace_back("open", "打开");
            actions.emplace_back("folder", "目录");
            if (!rep.copied)
                actions.emplace_back("copy", "复制");
            if (cfg.ocrEnabled)
                actions.emplace_back("ocr", "OCR");
            actions.emplace_back("trash", "删除");
        } else {
            body = "可直接粘贴使用";
        }
        notifyInfo(summary, body, toNoticeImage(rep.thumb), std::move(actions), std::move(key));
    }

    void handleOcrResult(OcrResult res) {
        if (res.requestId != activeOcrReqId)
            return;
        bool autoCopied = false;
        if (res.ok && !res.text.empty() && cfg.ocrAutoCopy) {
            queueCopyText(res.text);
            autoCopied = true;
        }
        if (ocrOverlay.isActive()) {
            ocrOverlay.applyResult(res, autoCopied);
            return;
        }
        // Silent/notification-only OCR mode.
        if (!res.ok) {
            notifyError(res.error.empty() ? "OCR 识别失败" : res.error);
        } else if (res.text.empty()) {
            notifyInfo("OCR 文字识别", res.hint.empty() ? "未在选区中检测到文字" : res.hint);
        } else {
            string preview = res.text;
            for (char &c : preview)
                if (c == '\n' || c == '\r')
                    c = ' ';
            if (preview.size() > 160) {
                size_t cut = 156;
                while (cut > 0 && (static_cast<unsigned char>(preview[cut]) & 0xC0) == 0x80)
                    --cut;
                preview.resize(cut);
                preview += "…";
            }
            notifyInfo(autoCopied ? "OCR 识别完成 · 已复制" : "OCR 识别完成", preview);
        }
    }
};

ScreenshotService::ScreenshotService(WaylandConnection &wayland, RenderContext &renderContext, Niri &niri)
    : d(make_unique<Impl>(wayland, renderContext, niri)) {}

ScreenshotService::~ScreenshotService() = default;

void ScreenshotService::setSettings(const ScreenshotSettings &settings) { d->cfg = settings; }

const ScreenshotSettings &ScreenshotService::settings() const noexcept { return d->cfg; }

void ScreenshotService::setLook(const lazer::Look &look) {
    d->look = look;
    d->overlay.setLook(look);
    d->ocrOverlay.setLook(look);
}

void ScreenshotService::setNotices(Notices *notices) { d->notices = notices; }

void ScreenshotService::setInsetsProvider(function<vector<OutputInsets>()> provider) {
    d->insetsProvider = std::move(provider);
}

void ScreenshotService::setBeforeCaptureHook(function<void()> hook) { d->beforeCaptureHook = std::move(hook); }

void ScreenshotService::setOnOcrCapabilitiesChanged(function<void()> hook) { d->onOcrCapsChanged = std::move(hook); }

bool ScreenshotService::available() const noexcept { return d->capture.available(); }

bool ScreenshotService::busy() const noexcept {
    return d->capturing || d->pendingDelay || (d->overlay.isActive() && !d->overlay.isClosing());
}

bool ScreenshotService::overlayActive() const noexcept { return d->overlay.isActive(); }

string ScreenshotService::statusString() const {
    if (d->overlay.isActive() && !d->overlay.isClosing())
        return "region";
    if (d->capturing || d->pendingDelay)
        return "capturing";
    if (d->ocrOverlay.isActive())
        return "ocr";
    return "idle";
}

OcrCapabilities ScreenshotService::ocrCapabilities() const { return d->ocr.capabilities(); }

void ScreenshotService::probeOcrAsync() { d->ocr.probeAsync(); }

bool ScreenshotService::startRegion(wl_output *preferred, bool delayAfterHide) {
    if (!available() || busy())
        return false;
    d->startInteractiveOverlay(OverlayMode::Region, preferred, delayAfterHide);
    return true;
}

bool ScreenshotService::startFullscreen(wl_output *target, bool delayAfterHide) {
    if (!available() || busy())
        return false;
    if (d->overlay.isClosing())
        d->overlay.cancel();
    wl_output *out = d->resolveOutput(target);
    if (!out)
        return false;
    d->runAfterOptionalDelay(delayAfterHide, [this, out] {
        d->capturing = true;
        d->capture.captureOutputs({out}, d->cfg.showCursor, [this](vector<FrozenOutput> frames, string err) {
            d->capturing = false;
            if (frames.empty() || frames.front().image.empty()) {
                d->notifyError(err.empty() ? "全屏截图失败" : err);
                return;
            }
            d->queueDeliver(std::move(frames.front().image), "fullscreen", false, false);
        });
    });
    return true;
}

bool ScreenshotService::startAllOutputs(bool delayAfterHide) {
    if (!available() || busy())
        return false;
    if (d->overlay.isClosing())
        d->overlay.cancel();
    d->runAfterOptionalDelay(delayAfterHide, [this] {
        d->capturing = true;
        d->capture.captureAll(d->cfg.showCursor, [this](vector<FrozenOutput> frames, string err) {
            d->capturing = false;
            auto stitched = stitchFrozenOutputs(frames);
            if (!stitched) {
                d->notifyError(err.empty() ? "多屏拼接截图失败" : err);
                return;
            }
            d->queueDeliver(std::move(*stitched), "desktop", false, false);
        });
    });
    return true;
}

bool ScreenshotService::startWindow(wl_output *preferred, bool delayAfterHide) {
    if (!available() || busy())
        return false;
    if (d->overlay.isClosing())
        d->overlay.cancel();
    d->runAfterOptionalDelay(delayAfterHide, [this, preferred] {
        d->capturing = true;
        d->capture.captureAll(d->cfg.showCursor, [this, preferred](vector<FrozenOutput> frames, string err) {
            d->capturing = false;
            if (frames.empty()) {
                d->notifyError(err.empty() ? "窗口截图失败" : err);
                return;
            }
            auto winRect = resolveFocusedWindowRect(frames, d->niri, d->currentInsets());
            if (!winRect) {
                // Fallback to focused output if no window is focused.
                wl_output *out = d->resolveOutput(preferred);
                for (auto &f : frames) {
                    if (f.output == out) {
                        d->queueDeliver(std::move(f.image), "window", false, false);
                        return;
                    }
                }
                d->queueDeliver(std::move(frames.front().image), "window", false, false);
                return;
            }
            auto cropped = composeGlobalRegion(frames, *winRect);
            if (!cropped) {
                d->notifyError("窗口区域裁剪失败");
                return;
            }
            d->queueDeliver(std::move(*cropped), "window", false, false);
        });
    });
    return true;
}

bool ScreenshotService::startOcrRegion(wl_output *preferred, bool delayAfterHide) {
    if (!available() || busy())
        return false;
    return d->startOcrRegionImpl(preferred, delayAfterHide);
}

bool ScreenshotService::startOcrFullscreen(wl_output *target, bool delayAfterHide) {
    if (!d->cfg.ocrEnabled) {
        d->notifyError("OCR 文字识别功能已在设置中关闭");
        return false;
    }
    if (!available() || busy())
        return false;
    if (d->overlay.isClosing())
        d->overlay.cancel();
    wl_output *out = d->resolveOutput(target);
    if (!out)
        return false;
    d->runAfterOptionalDelay(delayAfterHide, [this, out] {
        d->capturing = true;
        d->capture.captureOutputs({out}, false, [this, out](vector<FrozenOutput> frames, string err) {
            d->capturing = false;
            if (frames.empty() || frames.front().image.empty()) {
                d->notifyError(err.empty() ? "屏幕 OCR 捕获失败" : err);
                return;
            }
            d->beginOcrOnImage(std::move(frames.front().image), out);
        });
    });
    return true;
}

bool ScreenshotService::startColorPick(wl_output *preferred, bool delayAfterHide) {
    if (!available() || busy())
        return false;
    d->startInteractiveOverlay(OverlayMode::ColorPick, preferred, delayAfterHide);
    return true;
}

void ScreenshotService::cancel() {
    d->delayTimer.stop();
    d->pendingDelay = false;
    d->capturing = false;
    d->capture.cancel();
    d->overlay.cancel();
    d->ocrOverlay.close();
    d->ocr.cancel();
}

void ScreenshotService::handleNotificationAction(const string &key, const string &action) {
    auto it = d->noticePaths.find(key);
    if (it == d->noticePaths.end())
        return;
    const string path = it->second;
    if (action == "open") {
        spawnDetached({"xdg-open", path});
    } else if (action == "folder") {
        spawnDetached({"xdg-open", fs::path(path).parent_path().string()});
    } else if (action == "copy") {
        Impl::DeliveryJob job;
        job.kind = Impl::TaskKind::CopyFileImage;
        job.textOrPath = path;
        {
            lock_guard lock(d->deliveryMutex);
            d->deliveryQueue.push_back(std::move(job));
        }
        d->deliveryCv.notify_one();
    } else if (action == "ocr") {
        auto loaded = loadImageFile(path);
        if (!loaded || loaded->width <= 0 || loaded->height <= 0) {
            d->notifyError("无法读取截图文件用于 OCR");
            return;
        }
        PixelImage img{loaded->width, loaded->height, false, std::move(loaded->rgba)};
        d->beginOcrOnImage(std::move(img), nullptr);
    } else if (action == "trash") {
        Impl::DeliveryJob job;
        job.kind = Impl::TaskKind::TrashFile;
        job.textOrPath = path;
        {
            lock_guard lock(d->deliveryMutex);
            d->deliveryQueue.push_back(std::move(job));
        }
        d->deliveryCv.notify_one();
    }
}

void ScreenshotService::addPoll(vector<pollfd> &fds) const {
    if (d->deliveryFd >= 0)
        fds.push_back({d->deliveryFd, POLLIN, 0});
    if (d->ocr.fd() >= 0)
        fds.push_back({d->ocr.fd(), POLLIN, 0});
}

void ScreenshotService::dispatch(const vector<pollfd> &fds) {
    auto ready = [&](int fd) {
        if (fd < 0)
            return false;
        for (const auto &p : fds)
            if (p.fd == fd && (p.revents & POLLIN))
                return true;
        return false;
    };

    if (ready(d->deliveryFd)) {
        uint64_t cnt = 0;
        while (read(d->deliveryFd, &cnt, sizeof(cnt)) > 0) {
        }
        deque<Impl::DeliveryReport> reports;
        {
            lock_guard lock(d->deliveryMutex);
            reports.swap(d->deliveryDone);
        }
        for (auto &rep : reports)
            d->handleDeliveryReport(std::move(rep));
    }

    if (ready(d->ocr.fd())) {
        bool capsUpdated = false;
        auto res = d->ocr.drain(&capsUpdated);
        if (capsUpdated && d->onOcrCapsChanged)
            d->onOcrCapsChanged();
        if (res)
            d->handleOcrResult(std::move(*res));
    }
}

bool ScreenshotService::onPointerEvent(const PointerEvent &event) {
    if (d->overlay.isActive())
        return d->overlay.onPointerEvent(event);
    if (d->ocrOverlay.isActive())
        return d->ocrOverlay.onPointerEvent(event);
    return false;
}

bool ScreenshotService::onKeyboardEvent(const KeyboardEvent &event) {
    if (d->overlay.isActive())
        return d->overlay.onKeyboardEvent(event);
    if (d->ocrOverlay.isActive() && d->ocrOverlay.onKeyboardEvent(event))
        return true;
    if (d->capturing || d->pendingDelay) {
        // Ignore stale synthetic repeats (e.g. Esc held during prior overlay teardown).
        if (!event.repeat && event.pressed && event.sym == XKB_KEY_Escape) {
            shotTrace("screenshot_cancel_pending", "capturing=%d delay=%d", d->capturing ? 1 : 0,
                      d->pendingDelay ? 1 : 0);
            cancel();
        }
        return true;
    }
    return false;
}

void ScreenshotService::onKeyboardFocus(wl_surface *surface, bool entered) {
    d->ocrOverlay.onKeyboardFocus(surface, entered);
}

void ScreenshotService::onOutputRemoved(wl_output *output) {
    d->overlay.onOutputRemoved(output);
    d->ocrOverlay.onOutputRemoved(output);
}

void ScreenshotService::tick() {
    d->overlay.tick();
    d->ocrOverlay.tick();
}

int ScreenshotService::timeoutMs() const {
    int t = d->overlay.timeoutMs();
    const int o = d->ocrOverlay.timeoutMs();
    if (o >= 0 && (t < 0 || o < t))
        t = o;
    return t;
}

} // namespace capture
