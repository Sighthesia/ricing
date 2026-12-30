#include "ocr_service.h"

#include "render/codecs/image_encoder.h"
#include "render/core/image_resize.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <glib.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace capture {
namespace {

using Clock = std::chrono::steady_clock;

std::string trimWhitespace(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n' || s[a] == '\f'))
        ++a;
    std::size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n' || s[b - 1] == '\f'))
        --b;
    return std::string(s.substr(a, b - a));
}

bool isCjkCodepoint(gunichar ch) {
    return (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x3000 && ch <= 0x303F) ||
           (ch >= 0xFF00 && ch <= 0xFFEF) || (ch >= 0x3040 && ch <= 0x30FF);
}

// Removes artificial single spaces inserted by Tesseract between CJK characters
// while keeping spaces around Latin letters, numbers, and line breaks intact.
std::string cleanCjkSpacing(const std::string &input) {
    if (input.empty() || !g_utf8_validate(input.c_str(), -1, nullptr))
        return input;
    std::vector<std::pair<const char *, gunichar>> chars;
    for (const char *p = input.c_str(); *p; p = g_utf8_next_char(p))
        chars.emplace_back(p, g_utf8_get_char(p));
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < chars.size(); ++i) {
        const gunichar ch = chars[i].second;
        if (ch == ' ' && i > 0 && i + 1 < chars.size() && isCjkCodepoint(chars[i - 1].second) &&
            isCjkCodepoint(chars[i + 1].second)) {
            continue;
        }
        const char *start = chars[i].first;
        const char *end = g_utf8_next_char(start);
        out.append(start, static_cast<std::size_t>(end - start));
    }
    return out;
}

std::string findFirstUrl(const std::string &text) {
    for (const char *prefix : {"https://", "http://"}) {
        const auto pos = text.find(prefix);
        if (pos == std::string::npos)
            continue;
        std::size_t end = pos;
        while (end < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[end]);
            if (c <= 0x20 || c == '"' || c == '\'' || c == '<' || c == '>' || c == ')' || c == ']')
                break;
            ++end;
        }
        while (end > pos && (text[end - 1] == '.' || text[end - 1] == ',' || text[end - 1] == ';' ||
                             text[end - 1] == ':' || text[end - 1] == '!'))
            --end;
        if (end - pos > std::strlen(prefix) + 3)
            return text.substr(pos, end - pos);
    }
    return {};
}

std::size_t nonSpaceCount(std::string_view s) {
    std::size_t n = 0;
    for (unsigned char c : s)
        if (c > 0x20)
            ++n;
    return n;
}

// Preprocess cropped RGBA image into a clean high-contrast binary PGM (P5) buffer:
//   - Upscale tiny regions (<= 4096 max dim)
//   - Convert to grayscale luminance
//   - Invert dark-mode captures (mean < 0.43) so text is dark-on-light
//   - Percentile contrast stretch (2%..99%) + subtle 3x3 sharpening
//   - Add a 16px white margin border so edge glyphs aren't clipped by Tesseract
std::vector<std::uint8_t> buildPreprocessedPgm(const PixelImage &src, int &outW, int &outH) {
    if (src.empty())
        return {};
    int w = src.width;
    int h = src.height;
    const long long area = static_cast<long long>(w) * h;
    int scale = 1;
    if (h < 32)
        scale = 4;
    else if (h < 48 || w < 180)
        scale = 3;
    else if (area < 70000 || w < 260)
        scale = 2;
    while (scale > 1 && (w * scale > 4096 || h * scale > 4096))
        --scale;

    std::vector<std::uint8_t> scaledRgba;
    const std::uint8_t *rgba = src.rgba.data();
    if (scale > 1) {
        const int nw = w * scale;
        const int nh = h * scale;
        scaledRgba = resizeToRgba(src.rgba.data(), w, h, ResizeSourceLayout::Rgba, nw, nh);
        if (!scaledRgba.empty()) {
            w = nw;
            h = nh;
            rgba = scaledRgba.data();
        }
    }

    const std::size_t n = static_cast<std::size_t>(w) * h;
    std::vector<std::uint8_t> gray(n);
    std::array<std::uint32_t, 256> hist{};
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto *px = rgba + i * 4U;
        // Blend alpha over white if semi-transparent
        const unsigned a = px[3];
        const unsigned r = (px[0] * a + 255U * (255U - a)) / 255U;
        const unsigned g = (px[1] * a + 255U * (255U - a)) / 255U;
        const unsigned b = (px[2] * a + 255U * (255U - a)) / 255U;
        const auto luma = static_cast<std::uint8_t>((77U * r + 150U * g + 29U * b) >> 8);
        gray[i] = luma;
        sum += luma;
        ++hist[luma];
    }

    // Auto-invert dark-theme captures (dark background, light text).
    const double mean = static_cast<double>(sum) / static_cast<double>(std::max<std::size_t>(1, n));
    if (mean < 112.0) {
        hist.fill(0);
        for (auto &v : gray) {
            v = static_cast<std::uint8_t>(255 - v);
            ++hist[v];
        }
    }

    // 2%..99% percentile contrast stretch.
    const std::uint64_t loTarget = static_cast<std::uint64_t>(n * 0.02);
    const std::uint64_t hiTarget = static_cast<std::uint64_t>(n * 0.99);
    int lo = 0, hi = 255;
    std::uint64_t acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= loTarget) {
            lo = i;
            break;
        }
    }
    acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= hiTarget) {
            hi = i;
            break;
        }
    }
    if (hi > lo + 12) {
        const float inv = 255.f / static_cast<float>(hi - lo);
        for (auto &v : gray) {
            const float stretched = (static_cast<float>(v) - static_cast<float>(lo)) * inv;
            v = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(stretched)), 0, 255));
        }
    }

    // Subtle 3x3 unsharp mask to crisp thin UI fonts.
    std::vector<std::uint8_t> sharp = gray;
    for (int y = 1; y < h - 1; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            const int c = gray[static_cast<std::size_t>(y) * w + x];
            const int blur = (gray[static_cast<std::size_t>(y - 1) * w + x] +
                              gray[static_cast<std::size_t>(y + 1) * w + x] +
                              gray[static_cast<std::size_t>(y) * w + x - 1] +
                              gray[static_cast<std::size_t>(y) * w + x + 1]) >>
                             2;
            const int v = c + ((c - blur) * 3) / 5;
            sharp[static_cast<std::size_t>(y) * w + x] = static_cast<std::uint8_t>(std::clamp(v, 0, 255));
        }
    }

    // Pad with 16px clean white border.
    constexpr int kPad = 16;
    const int pw = w + kPad * 2;
    const int ph = h + kPad * 2;
    outW = pw;
    outH = ph;
    const std::string header = "P5\n" + std::to_string(pw) + " " + std::to_string(ph) + "\n255\n";
    std::vector<std::uint8_t> pgm(header.size() + static_cast<std::size_t>(pw) * ph, 255);
    std::memcpy(pgm.data(), header.data(), header.size());
    auto *pixels = pgm.data() + header.size();
    for (int y = 0; y < h; ++y) {
        std::memcpy(pixels + (static_cast<std::size_t>(y + kPad) * pw + kPad),
                    sharp.data() + static_cast<std::size_t>(y) * w, static_cast<std::size_t>(w));
    }
    return pgm;
}

struct SubprocessResult {
    bool launched = false;
    bool timedOut = false;
    bool cancelled = false;
    int exitCode = -1;
    std::string stdoutText;
};

SubprocessResult runSubprocess(const std::vector<std::string> &argv, const std::uint8_t *stdinData,
                               std::size_t stdinSize, const std::vector<std::pair<std::string, std::string>> &extraEnv,
                               int timeoutMs, const std::function<bool()> &isCancelled) {
    SubprocessResult res;
    if (argv.empty())
        return res;

    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    if (pipe2(inPipe, O_CLOEXEC) != 0)
        return res;
    if (pipe2(outPipe, O_CLOEXEC) != 0) {
        close(inPipe[0]);
        close(inPipe[1]);
        return res;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        close(inPipe[0]);
        close(inPipe[1]);
        close(outPipe[0]);
        close(outPipe[1]);
        return res;
    }

    if (pid == 0) {
        close(inPipe[1]);
        close(outPipe[0]);
        if (dup2(inPipe[0], STDIN_FILENO) < 0 || dup2(outPipe[1], STDOUT_FILENO) < 0)
            _exit(126);
        close(inPipe[0]);
        close(outPipe[1]);
        const int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }
        for (const auto &[k, v] : extraEnv)
            setenv(k.c_str(), v.c_str(), 1);
        std::vector<char *> cargv;
        cargv.reserve(argv.size() + 1);
        for (const auto &a : argv)
            cargv.push_back(const_cast<char *>(a.c_str()));
        cargv.push_back(nullptr);
        execvp(cargv[0], cargv.data());
        _exit(127);
    }

    res.launched = true;
    close(inPipe[0]);
    close(outPipe[1]);

    // Non-blocking pipes so we can feed stdin, read stdout, and check cancel/timeout concurrently.
    fcntl(inPipe[1], F_SETFL, fcntl(inPipe[1], F_GETFL) | O_NONBLOCK);
    fcntl(outPipe[0], F_SETFL, fcntl(outPipe[0], F_GETFL) | O_NONBLOCK);

    std::size_t inOffset = 0;
    if (!stdinData || stdinSize == 0) {
        close(inPipe[1]);
        inPipe[1] = -1;
    }

    constexpr std::size_t kMaxStdout = 2u * 1024u * 1024u;
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);

    while (inPipe[1] >= 0 || outPipe[0] >= 0) {
        if (isCancelled && isCancelled()) {
            res.cancelled = true;
            kill(pid, SIGKILL);
            break;
        }
        const auto now = Clock::now();
        if (now >= deadline) {
            res.timedOut = true;
            kill(pid, SIGKILL);
            break;
        }
        const int remain =
            static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        pollfd pfds[2];
        int nfds = 0;
        int inIdx = -1, outIdx = -1;
        if (inPipe[1] >= 0) {
            inIdx = nfds;
            pfds[nfds++] = {inPipe[1], POLLOUT, 0};
        }
        if (outPipe[0] >= 0) {
            outIdx = nfds;
            pfds[nfds++] = {outPipe[0], POLLIN, 0};
        }
        const int pr = poll(pfds, nfds, std::min(remain, 50));
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (inIdx >= 0 && (pfds[inIdx].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const ssize_t w = write(inPipe[1], stdinData + inOffset, stdinSize - inOffset);
            if (w > 0) {
                inOffset += static_cast<std::size_t>(w);
                if (inOffset >= stdinSize) {
                    close(inPipe[1]);
                    inPipe[1] = -1;
                }
            } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                close(inPipe[1]);
                inPipe[1] = -1;
            }
        }
        if (outIdx >= 0 && (pfds[outIdx].revents & (POLLIN | POLLHUP | POLLERR))) {
            char buf[8192];
            const ssize_t r = read(outPipe[0], buf, sizeof(buf));
            if (r > 0) {
                const std::size_t avail = kMaxStdout > res.stdoutText.size() ? kMaxStdout - res.stdoutText.size() : 0;
                if (avail > 0)
                    res.stdoutText.append(buf, std::min<std::size_t>(static_cast<std::size_t>(r), avail));
            } else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(outPipe[0]);
                outPipe[0] = -1;
            }
        }
    }

    if (inPipe[1] >= 0)
        close(inPipe[1]);
    if (outPipe[0] >= 0)
        close(outPipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status))
        res.exitCode = WEXITSTATUS(status);
    return res;
}

bool hasLang(const std::vector<std::string> &langs, std::string_view code) {
    return std::ranges::find(langs, code) != langs.end();
}

struct ResolvedLang {
    std::string lang;
    std::string hint;
};

ResolvedLang resolveTesseractLanguage(const std::string &requested, const std::vector<std::string> &available) {
    if (available.empty())
        return {"eng", {}};
    if (requested.empty() || requested == "auto") {
        if (hasLang(available, "chi_sim") && hasLang(available, "eng"))
            return {"chi_sim+eng", {}};
        if (hasLang(available, "chi_sim"))
            return {"chi_sim", {}};
        if (hasLang(available, "chi_tra") && hasLang(available, "eng"))
            return {"chi_tra+eng", {}};
        if (hasLang(available, "eng"))
            return {"eng", "未检测到中文语言包 chi_sim，安装 tesseract-data-chi_sim 可识别中文"};
        return {available.front(), {}};
    }

    std::vector<std::string> valid;
    std::vector<std::string> missing;
    std::size_t start = 0;
    while (start <= requested.size()) {
        const auto plus = requested.find('+', start);
        const auto part =
            trimWhitespace(requested.substr(start, plus == std::string::npos ? requested.size() - start : plus - start));
        if (!part.empty() && part != "osd") {
            if (hasLang(available, part))
                valid.push_back(part);
            else
                missing.push_back(part);
        }
        if (plus == std::string::npos)
            break;
        start = plus + 1;
    }

    std::string lang;
    for (std::size_t i = 0; i < valid.size(); ++i) {
        if (i > 0)
            lang += '+';
        lang += valid[i];
    }
    if (lang.empty())
        lang = hasLang(available, "eng") ? "eng" : available.front();

    std::string hint;
    if (!missing.empty()) {
        hint = "缺少语言包 ";
        for (std::size_t i = 0; i < missing.size(); ++i) {
            if (i > 0)
                hint += "、";
            hint += missing[i];
        }
        hint += "，已回退使用 " + lang;
    }
    return {lang, hint};
}

} // namespace

OcrService::OcrService() : wakeFd_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    worker_ = std::jthread([this](std::stop_token stop) { workerLoop(stop); });
}

OcrService::~OcrService() {
    if (worker_.joinable()) {
        worker_.request_stop();
        cv_.notify_all();
        worker_.join();
    }
    if (wakeFd_ >= 0)
        close(wakeFd_);
}

void OcrService::notifyMain() {
    if (wakeFd_ >= 0) {
        const std::uint64_t one = 1;
        while (write(wakeFd_, &one, sizeof(one)) < 0 && errno == EINTR) {
        }
    }
}

void OcrService::probeAsync() {
    {
        std::lock_guard lock(mutex_);
        probeRequested_ = true;
    }
    cv_.notify_one();
}

OcrCapabilities OcrService::capabilities() const {
    std::lock_guard lock(mutex_);
    return caps_;
}

std::uint64_t OcrService::submit(PixelImage image, OcrOptions options) {
    const std::uint64_t id = activeGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    busy_.store(true, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        pendingJob_ = Job{id, std::move(image), std::move(options)};
        finishedResult_.reset();
    }
    cv_.notify_one();
    return id;
}

void OcrService::cancel() {
    activeGeneration_.fetch_add(1, std::memory_order_acq_rel);
    busy_.store(false, std::memory_order_release);
    std::lock_guard lock(mutex_);
    pendingJob_.reset();
    finishedResult_.reset();
}

std::optional<OcrResult> OcrService::drain(bool *capsUpdatedOut) {
    if (wakeFd_ >= 0) {
        std::uint64_t count = 0;
        while (read(wakeFd_, &count, sizeof(count)) > 0) {
        }
    }
    std::lock_guard lock(mutex_);
    if (capsUpdatedOut)
        *capsUpdatedOut = capsDirty_;
    capsDirty_ = false;
    auto out = std::move(finishedResult_);
    finishedResult_.reset();
    return out;
}

OcrCapabilities OcrService::probeNow() {
    OcrCapabilities caps;
    caps.probed = true;
    g_autofree gchar *path = g_find_program_in_path("tesseract");
    if (!path)
        return caps;
    caps.hasTesseract = true;
    caps.tesseractPath = path;

    const auto r = runSubprocess({caps.tesseractPath, "--list-langs"}, nullptr, 0, {}, 3000, {});
    if (r.launched && r.exitCode == 0) {
        std::size_t start = 0;
        bool firstLine = true;
        while (start <= r.stdoutText.size()) {
            const auto nl = r.stdoutText.find('\n', start);
            const auto line = trimWhitespace(
                r.stdoutText.substr(start, nl == std::string::npos ? r.stdoutText.size() - start : nl - start));
            if (firstLine) {
                firstLine = false; // Header: "List of available languages ..."
            } else if (!line.empty() && line != "osd") {
                caps.tesseractLangs.push_back(line);
            }
            if (nl == std::string::npos)
                break;
            start = nl + 1;
        }
    }
    return caps;
}

OcrResult OcrService::runJob(const Job &job, const OcrCapabilities &caps, std::stop_token stop) {
    const auto t0 = Clock::now();
    OcrResult out;
    out.requestId = job.id;

    auto cancelled = [&] {
        return stop.stop_requested() || activeGeneration_.load(std::memory_order_acquire) != job.id;
    };

    if (job.image.empty()) {
        out.error = "截图区域为空，无法识别";
        return out;
    }

    const bool wantCustom =
        job.options.backend == "command" ||
        (job.options.backend == "auto" && !caps.hasTesseract && !job.options.customCommand.empty());

    if (wantCustom) {
        if (job.options.customCommand.empty()) {
            out.error = "未配置自定义 OCR 命令";
            return out;
        }
        std::string encErr;
        auto png = encodePng(job.image.rgba.data(), job.image.width, job.image.height, &encErr);
        if (png.empty()) {
            out.error = "PNG 编码失败: " + encErr;
            return out;
        }
        const char *rt = std::getenv("XDG_RUNTIME_DIR");
        const std::string baseDir = (rt && rt[0] == '/') ? std::string(rt) : std::string("/tmp");
        std::string tmpPath = baseDir + "/afloat-ocr-" + std::to_string(getpid()) + "-" + std::to_string(job.id) + ".png";
        {
            const int fd = open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            if (fd >= 0) {
                std::size_t off = 0;
                while (off < png.size()) {
                    const ssize_t w = write(fd, png.data() + off, png.size() - off);
                    if (w <= 0)
                        break;
                    off += static_cast<std::size_t>(w);
                }
                close(fd);
            }
        }
        const auto res = runSubprocess(
            {"/bin/sh", "-lc", job.options.customCommand}, png.data(), png.size(),
            {{"AFLOAT_OCR_IMAGE", tmpPath},
             {"AFLOAT_OCR_LANG", job.options.language},
             {"AFLOAT_OCR_PSM", job.options.psm}},
            25000, cancelled);
        unlink(tmpPath.c_str());

        out.elapsedMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
        out.engineLabel = "自定义 OCR";
        if (res.cancelled) {
            out.error = "已取消";
            return out;
        }
        if (res.timedOut) {
            out.error = "自定义 OCR 命令执行超时";
            return out;
        }
        if (!res.launched || res.exitCode != 0) {
            out.error = "自定义 OCR 命令失败 (exit " + std::to_string(res.exitCode) + ")";
            return out;
        }
        out.ok = true;
        out.text = trimWhitespace(res.stdoutText);
        out.detectedUrl = findFirstUrl(out.text);
        return out;
    }

    if (!caps.hasTesseract) {
        out.error = "未检测到 OCR 引擎（请安装 tesseract 或在设置中配置自定义 OCR 命令）";
        return out;
    }

    const auto langInfo = resolveTesseractLanguage(job.options.language, caps.tesseractLangs);
    out.resolvedLang = langInfo.lang;
    out.hint = langInfo.hint;
    out.engineLabel = "Tesseract · " + langInfo.lang;

    int pgmW = 0, pgmH = 0;
    const auto pgm = buildPreprocessedPgm(job.image, pgmW, pgmH);
    if (pgm.empty()) {
        out.error = "图像预处理失败";
        return out;
    }

    auto runTesseractPsm = [&](const std::string &psm) -> SubprocessResult {
        return runSubprocess({caps.tesseractPath, "stdin", "stdout", "-l", langInfo.lang, "--psm", psm, "--oem", "1"},
                             pgm.data(), pgm.size(), {}, 18000, cancelled);
    };

    const bool forcedPsm =
        job.options.psm == "3" || job.options.psm == "4" || job.options.psm == "6" || job.options.psm == "7" ||
        job.options.psm == "11";

    std::string chosenPsm;
    std::string bestText;
    if (forcedPsm) {
        chosenPsm = job.options.psm;
        const auto r = runTesseractPsm(chosenPsm);
        if (r.cancelled) {
            out.error = "已取消";
            return out;
        }
        if (r.timedOut) {
            out.error = "Tesseract 识别超时";
            return out;
        }
        if (!r.launched || r.exitCode != 0) {
            out.error = "Tesseract 执行失败 (exit " + std::to_string(r.exitCode) + ")";
            return out;
        }
        bestText = trimWhitespace(r.stdoutText);
    } else {
        // Heuristic initial PSM from original region aspect ratio & size.
        const double ratio = static_cast<double>(job.image.width) / std::max(1, job.image.height);
        const long long area = static_cast<long long>(job.image.width) * job.image.height;
        std::string initialPsm = "3";
        if (ratio > 7.5 || job.image.height < 42)
            initialPsm = "7";
        else if (area < 65000)
            initialPsm = "6";

        chosenPsm = initialPsm;
        const auto r1 = runTesseractPsm(initialPsm);
        if (r1.cancelled) {
            out.error = "已取消";
            return out;
        }
        if (r1.timedOut) {
            out.error = "Tesseract 识别超时";
            return out;
        }
        if (!r1.launched || r1.exitCode != 0) {
            out.error = "Tesseract 执行失败 (exit " + std::to_string(r1.exitCode) + ")";
            return out;
        }
        bestText = trimWhitespace(r1.stdoutText);
        std::size_t bestLen = nonSpaceCount(bestText);

        // If initial guess yielded sparse/empty text, try block (6) and sparse (11).
        for (const char *fallback : {"6", "11"}) {
            if (cancelled()) {
                out.error = "已取消";
                return out;
            }
            if (bestLen >= 4 || initialPsm == fallback)
                continue;
            const auto r2 = runTesseractPsm(fallback);
            if (r2.launched && r2.exitCode == 0 && !r2.cancelled && !r2.timedOut) {
                const auto candidate = trimWhitespace(r2.stdoutText);
                const auto len = nonSpaceCount(candidate);
                if (len > bestLen) {
                    bestLen = len;
                    bestText = candidate;
                    chosenPsm = fallback;
                }
            }
        }
    }

    if (job.options.cleanCjkSpaces && !bestText.empty())
        bestText = cleanCjkSpacing(bestText);

    out.ok = true;
    out.text = std::move(bestText);
    out.usedPsm = chosenPsm;
    out.detectedUrl = findFirstUrl(out.text);
    out.elapsedMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
    return out;
}

void OcrService::workerLoop(std::stop_token stop) {
    // Ignore SIGPIPE on this worker when writing stdin to a subprocess that exits early.
    sigset_t pipeMask;
    sigemptyset(&pipeMask);
    sigaddset(&pipeMask, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipeMask, nullptr);

    while (!stop.stop_requested()) {
        bool doProbe = false;
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [&] { return probeRequested_ || pendingJob_.has_value(); });
            if (stop.stop_requested())
                break;
            if (probeRequested_) {
                probeRequested_ = false;
                doProbe = true;
            }
            if (pendingJob_) {
                job = std::move(pendingJob_);
                pendingJob_.reset();
            }
        }

        if (doProbe || (job && !capabilities().probed)) {
            auto fresh = probeNow();
            {
                std::lock_guard lock(mutex_);
                caps_ = std::move(fresh);
                capsDirty_ = true;
            }
            notifyMain();
        }

        if (job) {
            const auto caps = capabilities();
            auto res = runJob(*job, caps, stop);
            const bool stillCurrent = activeGeneration_.load(std::memory_order_acquire) == job->id;
            if (stillCurrent) {
                {
                    std::lock_guard lock(mutex_);
                    finishedResult_ = std::move(res);
                }
                busy_.store(false, std::memory_order_release);
                notifyMain();
            }
        }
    }
}

} // namespace capture
