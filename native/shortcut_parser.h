#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shortcut {

struct ShortcutEntry {
    std::string id;
    std::string sequence;
    std::string overlayTitle;
    std::string detail;
    std::string category;
    std::vector<std::string> arguments;
};

inline bool isAsciiSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

inline std::string asciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text)
        out.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch);
    return out;
}

inline std::string normalizeWhitespace(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool pendingSpace = false;
    for (const char ch : text) {
        if (isAsciiSpace(ch)) {
            if (!out.empty())
                pendingSpace = true;
            continue;
        }
        if (pendingSpace) {
            out.push_back(' ');
            pendingSpace = false;
        }
        out.push_back(ch);
    }
    return out;
}

// Replaces `-` and `_` with spaces only outside quoted strings, matching
// services/nirishortcuts/NiriShortcutParser.js _prettyActionLabel.
inline std::string prettyActionLabel(std::string_view actionSummary) {
    if (actionSummary.empty())
        return {};
    std::string result;
    result.reserve(actionSummary.size());
    bool inString = false;
    bool escapeNext = false;
    for (const char ch : actionSummary) {
        if (inString) {
            result.push_back(ch);
            if (escapeNext)
                escapeNext = false;
            else if (ch == '\\')
                escapeNext = true;
            else if (ch == '"')
                inString = false;
            continue;
        }
        if (ch == '"') {
            inString = true;
            result.push_back(ch);
            continue;
        }
        result.push_back((ch == '-' || ch == '_') ? ' ' : ch);
    }
    return result;
}

namespace detail {

inline bool isIdentChar(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
}

inline bool skipSpaces(std::string_view text, std::size_t &pos) {
    const std::size_t start = pos;
    while (pos < text.size() && isAsciiSpace(text[pos]))
        ++pos;
    return pos > start;
}

inline bool readQuotedIdent(std::string_view text, std::size_t &pos) {
    if (pos < text.size() && text[pos] == '"')
        ++pos;
    const std::size_t start = pos;
    while (pos < text.size() && isIdentChar(text[pos]))
        ++pos;
    if (pos == start)
        return false;
    if (pos < text.size() && text[pos] == '"')
        ++pos;
    return true;
}

// Mirrors services/nirishortcuts/NiriShortcutParser.js _actionIdForBody's
// "shell.*" detection so category classification matches Quick exactly.
inline bool isShellAction(std::string_view lower) {
    for (std::size_t pos = lower.find("ipc"); pos != std::string_view::npos; pos = lower.find("ipc", pos + 3)) {
        std::size_t cur = pos + 3;
        if (!skipSpaces(lower, cur))
            continue;
        if (!lower.substr(cur).starts_with("call"))
            continue;
        cur += 4;
        if (!skipSpaces(lower, cur))
            continue;
        if (!readQuotedIdent(lower, cur))
            continue;
        if (!skipSpaces(lower, cur))
            continue;
        if (!readQuotedIdent(lower, cur))
            continue;
        return true;
    }

    for (std::size_t pos = lower.find("afloat-ipc"); pos != std::string_view::npos;
         pos = lower.find("afloat-ipc", pos + 10)) {
        std::size_t cur = pos + 10;
        if (cur < lower.size() && lower[cur] == '"')
            ++cur;
        if (!skipSpaces(lower, cur))
            continue;
        if (readQuotedIdent(lower, cur))
            return true;
    }

    return lower.contains("launcher.toggle") || lower.contains("launcher.openclipboard");
}

inline void appendUtf8(std::string &out, std::uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        out += "\xEF\xBF\xBD";
        return;
    }
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline int hexValue(char ch) {
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

inline std::string unescapeKdlString(std::string_view inner) {
    std::string out;
    out.reserve(inner.size());
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char ch = inner[i];
        if (ch != '\\' || i + 1 >= inner.size()) {
            out.push_back(ch);
            continue;
        }
        const char esc = inner[++i];
        switch (esc) {
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case '"': out.push_back('"'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 's': out.push_back(' '); break;
        case 'u': {
            if (i + 1 < inner.size() && inner[i + 1] == '{') {
                std::size_t j = i + 2;
                std::uint32_t cp = 0;
                std::size_t digits = 0;
                while (j < inner.size() && inner[j] != '}' && digits < 6) {
                    const int v = hexValue(inner[j]);
                    if (v < 0)
                        break;
                    cp = (cp << 4) | static_cast<std::uint32_t>(v);
                    ++j;
                    ++digits;
                }
                if (digits > 0 && j < inner.size() && inner[j] == '}') {
                    appendUtf8(out, cp);
                    i = j;
                    break;
                }
            }
            out.push_back('u');
            break;
        }
        case ' ':
        case '\t':
        case '\r':
        case '\n':
            while (i + 1 < inner.size() && isAsciiSpace(inner[i + 1]))
                ++i;
            break;
        default:
            out.push_back(esc);
            break;
        }
    }
    return out;
}

inline std::string quoteKdlString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char ch : value) {
        switch (ch) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out.push_back(ch); break;
        }
    }
    out.push_back('"');
    return out;
}

} // namespace detail

// Mirrors services/nirishortcuts/NiriShortcutParser.js _categoryForAction.
inline std::string categoryForAction(std::string_view actionSummary) {
    const auto lower = asciiLower(actionSummary);
    if (detail::isShellAction(lower))
        return "shell";
    if (lower.contains("workspace"))
        return "workspaces";
    if (lower.contains("monitor") || lower.contains("output"))
        return "display";
    if (lower.starts_with("spawn"))
        return "apps";
    if (lower.starts_with("focus-") || lower.starts_with("move-") || lower.starts_with("toggle-window") ||
        lower.starts_with("switch-focus-between-floating-and-tiling") || lower.starts_with("consume-") ||
        lower.starts_with("expel-") || lower.starts_with("maximize-") || lower.starts_with("center-") ||
        lower.starts_with("set-column-width") || lower.starts_with("set-window-height") ||
        lower.starts_with("switch-preset-") || lower.starts_with("reset-window-height"))
        return "windows";
    if (lower.starts_with("screenshot") || lower.starts_with("power-off-monitors") ||
        lower.starts_with("toggle-keyboard-shortcuts-inhibit") || lower.starts_with("show-hotkey-overlay") ||
        lower.starts_with("quit"))
        return "system";
    return "other";
}

// Walks KDL `binds { ... }` blocks across Niri config sources, mirroring
// services/nirishortcuts/NiriShortcutParser.js while preserving KDL v1/v2
// comments, raw strings, slashdash (`/-`) disables, and line continuations.
class KdlBindsParser {
  public:
    explicit KdlBindsParser(std::string_view source)
        : base(source.data()), sourceLen(source.size()), remaining(source) {
        if (remaining.starts_with("\xEF\xBB\xBF"))
            remaining.remove_prefix(3);
        token = next();
    }

    template <typename Cancelled>
    void append(std::size_t fileIndex, std::vector<ShortcutEntry> &entries, Cancelled &&cancelled) {
        std::size_t localIndex = 0;
        while (token.kind != Kind::End && !cancelled()) {
            const bool enabled = !takeDisabled(cancelled);
            if (token.kind == Kind::Open) {
                pop();
                skipBody(cancelled);
                continue;
            }
            const auto name = pop();
            if (name.kind != Kind::Word && name.kind != Kind::String && name.kind != Kind::RawString)
                continue;
            header(nullptr, cancelled);
            if (!take(Kind::Open))
                continue;
            if (enabled && decodeToken(name) == "binds")
                block(fileIndex, localIndex, entries, cancelled);
            else
                skipBody(cancelled);
        }
    }

  private:
    enum class Kind { End, Word, String, RawString, Open, Close, Divider, Equals, Disabled };

    struct Token {
        Kind kind = Kind::End;
        std::string_view raw;
        std::string_view text;
        bool multiline = false;
    };

    const char *base = nullptr;
    std::size_t sourceLen = 0;
    std::string_view remaining;
    Token token;

    Token scan(Kind kind, std::size_t length, std::size_t trim = 0, bool multiline = false) {
        length = std::min(length, remaining.size());
        const auto raw = remaining.substr(0, length);
        remaining.remove_prefix(length);
        const std::size_t safeTrim = (length >= 2 * trim) ? trim : 0;
        return {kind, raw, raw.substr(safeTrim, length - 2 * safeTrim), multiline};
    }

    Token next() {
        while (!remaining.empty()) {
            const char ch = remaining.front();
            if (ch == ' ' || ch == '\t' || ch == '\r') {
                remaining.remove_prefix(1);
            } else if (remaining.starts_with("//")) {
                const auto end = remaining.find('\n');
                remaining.remove_prefix(std::min(end, remaining.size()));
            } else if (remaining.starts_with("/*")) {
                remaining.remove_prefix(2);
                int depth = 1;
                while (depth > 0 && !remaining.empty()) {
                    if (remaining.starts_with("/*")) {
                        ++depth;
                        remaining.remove_prefix(2);
                    } else if (remaining.starts_with("*/")) {
                        --depth;
                        remaining.remove_prefix(2);
                    } else {
                        remaining.remove_prefix(1);
                    }
                }
            } else if (ch == '\\') {
                const auto end = remaining.find('\n');
                remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
            } else {
                break;
            }
        }

        if (remaining.empty())
            return {Kind::End, {}, {}, false};

        switch (remaining.front()) {
        case '{': return scan(Kind::Open, 1);
        case '}': return scan(Kind::Close, 1);
        case ';':
        case '\n': return scan(Kind::Divider, 1);
        case '=': return scan(Kind::Equals, 1);
        default: break;
        }

        if (remaining.starts_with("/-"))
            return scan(Kind::Disabled, 2);

        // KDL v2 multiline quoted string: """..."""
        if (remaining.starts_with("\"\"\"")) {
            for (std::size_t i = 3; remaining.size() >= 3 && i <= remaining.size() - 3; ++i) {
                if (remaining[i] == '\\') {
                    ++i;
                    continue;
                }
                if (remaining.substr(i, 3) == "\"\"\"")
                    return scan(Kind::String, i + 3, 3, true);
            }
            auto tok = scan(Kind::String, remaining.size(), 0, true);
            tok.text = tok.raw.substr(3);
            return tok;
        }

        // Standard quoted string: "..."
        if (remaining.front() == '"') {
            for (std::size_t i = 1; i < remaining.size(); ++i) {
                if (remaining[i] == '"')
                    return scan(Kind::String, i + 1, 1);
                if (remaining[i] == '\\')
                    ++i;
            }
            auto tok = scan(Kind::String, remaining.size());
            tok.text = tok.raw.substr(1);
            return tok;
        }

        // KDL v1 (`r#*"..."#*`) and KDL v2 (`#+"..."#+`) raw strings.
        const std::size_t rawPrefix = remaining.starts_with('r') ? 1u : 0u;
        std::size_t quote = rawPrefix;
        while (quote < remaining.size() && remaining[quote] == '#')
            ++quote;
        if (quote > 0 && quote < remaining.size() && remaining[quote] == '"') {
            const auto delimiters = remaining.substr(rawPrefix, quote - rawPrefix);
            const bool multi = remaining.substr(quote).starts_with("\"\"\"");
            const std::size_t quoteLen = multi ? 3u : 1u;
            const std::string_view closeQuote = multi ? std::string_view("\"\"\"") : std::string_view("\"");
            const std::size_t bodyStart = quote + quoteLen;
            for (auto end = remaining.find(closeQuote, bodyStart); end != remaining.npos;
                 end = remaining.find(closeQuote, end + 1)) {
                if (remaining.substr(end + quoteLen).starts_with(delimiters)) {
                    auto tok = scan(Kind::RawString, end + quoteLen + delimiters.size(), 0, multi);
                    tok.text = tok.raw.substr(bodyStart, end - bodyStart);
                    return tok;
                }
            }
            auto tok = scan(Kind::RawString, remaining.size(), 0, multi);
            tok.text = tok.raw.substr(bodyStart);
            return tok;
        }

        std::size_t end = 1;
        while (end < remaining.size() &&
               std::string_view(" \t\r\n{};=\"\\").find(remaining[end]) == std::string_view::npos &&
               !remaining.substr(end).starts_with("//") && !remaining.substr(end).starts_with("/*") &&
               !remaining.substr(end).starts_with("/-")) {
            ++end;
        }
        return scan(Kind::Word, end);
    }

    Token pop() { return std::exchange(token, next()); }

    bool take(Kind kind) {
        if (token.kind != kind)
            return false;
        pop();
        return true;
    }

    template <typename Cancelled>
    bool takeDisabled(Cancelled &&cancelled) {
        if (!take(Kind::Disabled))
            return false;
        while (token.kind == Kind::Divider && token.raw == "\n" && !cancelled())
            pop();
        return true;
    }

    bool headerToken() const {
        return token.kind != Kind::End && token.kind != Kind::Divider && token.kind != Kind::Open &&
               token.kind != Kind::Close;
    }

    static std::string decodeToken(const Token &tok) {
        if (tok.kind == Kind::String)
            return detail::unescapeKdlString(tok.text);
        return std::string(tok.text);
    }

    static std::string formatDetailToken(const Token &tok, const std::string &decoded) {
        if (tok.kind == Kind::RawString || (tok.kind == Kind::String && tok.multiline))
            return detail::quoteKdlString(decoded);
        if (tok.kind == Kind::String) {
            if (!tok.raw.contains('\n') && !tok.raw.contains('\r'))
                return std::string(tok.raw);
            return detail::quoteKdlString(decoded);
        }
        return std::string(tok.raw);
    }

    template <typename Cancelled>
    void skipBody(Cancelled &&cancelled) {
        unsigned depth = 1;
        while (depth > 0 && token.kind != Kind::End && !cancelled()) {
            if (token.kind == Kind::Open)
                ++depth;
            else if (token.kind == Kind::Close)
                --depth;
            pop();
        }
    }

    template <typename Cancelled>
    void header(std::string *title, Cancelled &&cancelled) {
        while (headerToken() && !cancelled()) {
            if (takeDisabled(cancelled)) {
                if (take(Kind::Open)) {
                    skipBody(cancelled);
                    continue;
                }
                if (!headerToken())
                    return;
                pop();
                if (take(Kind::Equals) && headerToken())
                    pop();
                continue;
            }
            const auto nameTok = pop();
            const auto name = decodeToken(nameTok);
            if (take(Kind::Equals) && headerToken()) {
                const auto valueTok = pop();
                if (title && name == "hotkey-overlay-title") {
                    if (valueTok.kind == Kind::String || valueTok.kind == Kind::RawString) {
                        *title = decodeToken(valueTok);
                    } else if (valueTok.kind == Kind::Word &&
                               (valueTok.text == "null" || valueTok.text == "#null")) {
                        title->clear();
                    }
                }
            }
        }
    }

    template <typename Cancelled>
    std::string parseAction(std::vector<std::string> &arguments, Cancelled &&cancelled) {
        std::string detailOut;

        while (take(Kind::Divider) && !cancelled()) {}
        while (takeDisabled(cancelled) && !cancelled()) {
            if (take(Kind::Open)) {
                skipBody(cancelled);
            } else {
                header(nullptr, cancelled);
                if (take(Kind::Open))
                    skipBody(cancelled);
            }
            while (take(Kind::Divider) && !cancelled()) {}
        }
        if (!headerToken() || cancelled())
            return {};

        while (headerToken() && !cancelled()) {
            if (takeDisabled(cancelled)) {
                if (take(Kind::Open)) {
                    skipBody(cancelled);
                    continue;
                }
                if (!headerToken())
                    break;
                pop();
                if (take(Kind::Equals) && headerToken())
                    pop();
                continue;
            }

            const auto itemTok = pop();
            auto decoded = decodeToken(itemTok);
            const auto itemDisplay = formatDetailToken(itemTok, decoded);

            if (take(Kind::Equals) && headerToken()) {
                const auto valTok = pop();
                const auto value = decodeToken(valTok);
                const auto valDisplay = formatDetailToken(valTok, value);
                decoded += "=" + value;
                if (!detailOut.empty())
                    detailOut.push_back(' ');
                detailOut += itemDisplay;
                detailOut.push_back('=');
                detailOut += valDisplay;
            } else {
                if (!detailOut.empty())
                    detailOut.push_back(' ');
                detailOut += itemDisplay;
            }
            // Keep the KDL argument boundaries, including empty strings.
            // The formatted summary is for display and must never be run.
            arguments.push_back(std::move(decoded));
        }
        return detailOut;
    }

    template <typename Cancelled>
    void block(std::size_t fileIndex, std::size_t &localIndex, std::vector<ShortcutEntry> &entries,
               Cancelled &&cancelled) {
        while (token.kind != Kind::End && token.kind != Kind::Close && !cancelled()) {
            if (take(Kind::Divider))
                continue;
            const bool enabled = !takeDisabled(cancelled);
            if (token.kind != Kind::Word && token.kind != Kind::String && token.kind != Kind::RawString) {
                if (take(Kind::Open))
                    skipBody(cancelled);
                else if (token.kind != Kind::End && token.kind != Kind::Close)
                    pop();
                continue;
            }

            const auto keyTok = pop();
            const std::size_t hotkeyOffset =
                (base && keyTok.raw.data() >= base && keyTok.raw.data() <= base + sourceLen)
                    ? static_cast<std::size_t>(keyTok.raw.data() - base)
                    : 0u;
            std::string sequence = normalizeWhitespace(decodeToken(keyTok));
            std::string overlayTitle;
            header(&overlayTitle, cancelled);
            if (!take(Kind::Open))
                continue;

            std::string actionDetail;
            ShortcutEntry entry;
            if (enabled)
                actionDetail = parseAction(entry.arguments, cancelled);
            skipBody(cancelled);

            if (!enabled || sequence.empty() || actionDetail.empty())
                continue;

            entry.id = "s" + std::to_string(fileIndex) + "-shortcut-" + std::to_string(localIndex++) + "-" +
                       std::to_string(hotkeyOffset);
            entry.sequence = std::move(sequence);
            entry.overlayTitle = normalizeWhitespace(overlayTitle);
            entry.detail = std::move(actionDetail);
            entry.category = categoryForAction(entry.detail);
            entries.push_back(std::move(entry));
        }
        take(Kind::Close);
    }
};

} // namespace shortcut
