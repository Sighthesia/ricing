#include "window_hint_service.h"
#include "panel.h"
#include "resources.h"
#include "shortcut_parser.h"
#include "style.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glob.h>
#include <limits.h>
#include <linux/input.h>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <spawn.h>
#include <sstream>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <xkbcommon/xkbcommon.h>

extern char **environ;

namespace {
using namespace std;
using Json = nlohmann::json;

// Modifier bit layout matching scripts/window_hint_trigger.py and NiriKeybindMatch.js.
constexpr uint32_t kModShift = 1u << 0;
constexpr uint32_t kModCtrl = 1u << 1;
constexpr uint32_t kModAlt = 1u << 2;
constexpr uint32_t kModSuper = 1u << 3;
constexpr uint32_t kModIso3 = 1u << 4;
constexpr uint32_t kModIso5 = 1u << 5;
constexpr uint32_t kModCompositor = 1u << 6;

constexpr long long kHoldDelayUs = 140'000;      // MotionTokens.windowHintEnter
constexpr long long kRefreshCoalesceUs = 40'000; // WindowHintService._hintRefreshCoalesceTimer

static string lowerAscii(string_view s) { return shortcut::asciiLower(s); }

static string trimAscii(string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && shortcut::isAsciiSpace(s[a]))
        ++a;
    while (b > a && shortcut::isAsciiSpace(s[b - 1]))
        --b;
    return string(s.substr(a, b - a));
}

// Convert trigger worker's 5-bit mask (shift, ctrl, alt, super, iso5) into
// NiriKeybindMatch's modifier bitset (where ISO5 is bit 5).
static uint32_t decodeTriggerMask(uint32_t raw) {
    uint32_t bits = 0;
    if (raw & 1u)
        bits |= kModShift;
    if (raw & 2u)
        bits |= kModCtrl;
    if (raw & 4u)
        bits |= kModAlt;
    if (raw & 8u)
        bits |= kModSuper;
    if (raw & 16u)
        bits |= kModIso5;
    return bits;
}

// Fallback evdev -> level-0 XKB keysym name table (us layout) when libxkbcommon
// keymap construction is unavailable.
static const unordered_map<uint16_t, const char *> &fallbackKeycodes() {
    static const unordered_map<uint16_t, const char *> table = {
        {1, "Escape"},        {2, "1"},
        {3, "2"},             {4, "3"},
        {5, "4"},             {6, "5"},
        {7, "6"},             {8, "7"},
        {9, "8"},             {10, "9"},
        {11, "0"},            {12, "minus"},
        {13, "equal"},        {14, "BackSpace"},
        {15, "Tab"},          {16, "q"},
        {17, "w"},            {18, "e"},
        {19, "r"},            {20, "t"},
        {21, "y"},            {22, "u"},
        {23, "i"},            {24, "o"},
        {25, "p"},            {26, "bracketleft"},
        {27, "bracketright"}, {28, "Return"},
        {29, "Control_L"},    {30, "a"},
        {31, "s"},            {32, "d"},
        {33, "f"},            {34, "g"},
        {35, "h"},            {36, "j"},
        {37, "k"},            {38, "l"},
        {39, "semicolon"},    {40, "apostrophe"},
        {41, "grave"},        {42, "Shift_L"},
        {43, "backslash"},    {44, "z"},
        {45, "x"},            {46, "c"},
        {47, "v"},            {48, "b"},
        {49, "n"},            {50, "m"},
        {51, "comma"},        {52, "period"},
        {53, "slash"},        {54, "Shift_R"},
        {55, "KP_Multiply"},  {56, "Alt_L"},
        {57, "space"},        {58, "Caps_Lock"},
        {59, "F1"},           {60, "F2"},
        {61, "F3"},           {62, "F4"},
        {63, "F5"},           {64, "F6"},
        {65, "F7"},           {66, "F8"},
        {67, "F9"},           {68, "F10"},
        {69, "Num_Lock"},     {70, "Scroll_Lock"},
        {71, "KP_Home"},      {72, "KP_Up"},
        {73, "KP_Prior"},     {74, "KP_Subtract"},
        {75, "KP_Left"},      {76, "KP_Begin"},
        {77, "KP_Right"},     {78, "KP_Add"},
        {79, "KP_End"},       {80, "KP_Down"},
        {81, "KP_Next"},      {82, "KP_Insert"},
        {83, "KP_Delete"},    {84, "ISO_Level3_Shift"},
        {86, "less"},         {87, "F11"},
        {88, "F12"},          {96, "KP_Enter"},
        {97, "Control_R"},    {98, "KP_Divide"},
        {99, "Print"},        {100, "Alt_R"},
        {102, "Home"},        {103, "Up"},
        {104, "Prior"},       {105, "Left"},
        {106, "Right"},       {107, "End"},
        {108, "Down"},        {109, "Next"},
        {110, "Insert"},      {111, "Delete"},
        {113, "XF86AudioMute"},
        {114, "XF86AudioLowerVolume"},
        {115, "XF86AudioRaiseVolume"},
        {116, "XF86PowerOff"},
        {119, "Pause"},
        {125, "Super_L"},     {126, "Super_R"},
        {127, "Menu"},        {163, "XF86AudioNext"},
        {164, "XF86AudioPlay"},
        {165, "XF86AudioPrev"},
        {166, "XF86AudioStop"},
        {190, "XF86AudioMicMute"},
        {195, "ISO_Level5_Shift"},
        {201, "XF86AudioPause"},
        {224, "XF86MonBrightnessDown"},
        {225, "XF86MonBrightnessUp"},
    };
    return table;
}

class KeysymLookup {
    xkb_context *ctx = nullptr;
    xkb_keymap *keymap = nullptr;
    string activeLayout;

  public:
    KeysymLookup() { rebuild("us"); }
    ~KeysymLookup() {
        if (keymap)
            xkb_keymap_unref(keymap);
        if (ctx)
            xkb_context_unref(ctx);
    }

    void rebuild(const string &layout) {
        const string want = layout.empty() ? "us" : layout;
        if (want == activeLayout && keymap)
            return;
        activeLayout = want;
        if (keymap) {
            xkb_keymap_unref(keymap);
            keymap = nullptr;
        }
        if (!ctx)
            ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        if (!ctx)
            return;
        xkb_rule_names names{};
        names.layout = activeLayout.c_str();
        keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!keymap && activeLayout != "us") {
            names.layout = "us";
            keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
    }

    string forEvdev(uint16_t evdev) const {
        if (keymap) {
            const xkb_keysym_t *syms = nullptr;
            const int n = xkb_keymap_key_get_syms_by_level(keymap, xkb_keycode_t(evdev) + 8u, 0, 0, &syms);
            if (n > 0 && syms && syms[0] != XKB_KEY_NoSymbol) {
                char buf[64]{};
                if (xkb_keysym_get_name(syms[0], buf, sizeof(buf)) > 0)
                    return string(buf);
            }
        }
        const auto &fb = fallbackKeycodes();
        auto it = fb.find(evdev);
        return it == fb.end() ? string{} : string(it->second);
    }
};

// ---- NiriKeybindMatch port ----

enum class TriggerKind { Keysym, Compositor, Modifier, Pointer, Scroll, Tablet };

struct ParsedBind {
    shortcut::ShortcutEntry entry;
    TriggerKind kind = TriggerKind::Keysym;
    string triggerKeysym;
    uint32_t triggerModifier = 0;
    uint32_t modifiers = 0;
    bool valid = false;
};

static bool isModKeyKeysym(string_view lower) {
    return lower == "super_l" || lower == "super_r" || lower == "super";
}

static bool isModifierKeysym(string_view keysym) {
    const string name = lowerAscii(keysym);
    return name == "super_l" || name == "super_r" || name == "control_l" || name == "control_r" ||
           name == "shift_l" || name == "shift_r" || name == "alt_l" || name == "alt_r" ||
           name == "iso_level3_shift" || name == "iso_level5_shift" || name == "caps_lock" || name == "num_lock";
}

static uint32_t impliedModifier(string_view lower) {
    if (lower == "shift_l" || lower == "shift_r" || lower == "shift")
        return kModShift;
    if (lower == "control_l" || lower == "control_r" || lower == "ctrl" || lower == "control")
        return kModCtrl;
    if (lower == "alt_l" || lower == "alt_r" || lower == "alt")
        return kModAlt;
    if (lower == "super_l" || lower == "super_r" || lower == "super")
        return kModSuper;
    if (lower == "iso_level3_shift")
        return kModIso3;
    if (lower == "iso_level5_shift")
        return kModIso5;
    return 0;
}

static uint32_t modifierWord(string_view word) {
    if (word == "mod")
        return kModCompositor;
    if (word == "ctrl" || word == "control")
        return kModCtrl;
    if (word == "shift")
        return kModShift;
    if (word == "alt")
        return kModAlt;
    if (word == "super" || word == "win")
        return kModSuper;
    if (word == "iso_level3_shift" || word == "mod5")
        return kModIso3;
    if (word == "iso_level5_shift" || word == "mod3")
        return kModIso5;
    return 0;
}

static ParsedBind parseBind(shortcut::ShortcutEntry entry) {
    ParsedBind out;
    out.entry = std::move(entry);
    const string &seq = out.entry.sequence;
    if (seq.empty() || seq.find('\0') != string::npos)
        return out;
    vector<string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = seq.find('+', start);
        if (pos == string::npos) {
            parts.push_back(seq.substr(start));
            break;
        }
        parts.push_back(seq.substr(start, pos - start));
        start = pos + 1;
    }
    if (parts.empty())
        return out;
    uint32_t mods = 0;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        const string word = lowerAscii(trimAscii(parts[i]));
        const uint32_t bit = modifierWord(word);
        if (!bit)
            return out;
        mods |= bit;
    }
    const string key = lowerAscii(trimAscii(parts.back()));
    if (key.empty())
        return out;
    out.modifiers = mods;
    if (key == "mouseleft" || key == "mouseright" || key == "mousemiddle" || key == "mouseback" ||
        key == "mouseforward") {
        out.kind = TriggerKind::Pointer;
    } else if (key.starts_with("wheelscroll") || key.starts_with("touchpadscroll")) {
        out.kind = TriggerKind::Scroll;
    } else if (key.starts_with("tabletstylusbutton")) {
        out.kind = TriggerKind::Tablet;
    } else if (key == "mod") {
        out.kind = TriggerKind::Compositor;
    } else if (uint32_t g = modifierWord(key); g && g != kModCompositor) {
        out.kind = TriggerKind::Modifier;
        out.triggerModifier = g;
    } else {
        out.kind = TriggerKind::Keysym;
        out.triggerKeysym = key;
    }
    out.valid = true;
    return out;
}

static bool matchesBind(const ParsedBind &parsed, string_view keysym, uint32_t held) {
    if (!parsed.valid)
        return false;
    const string pressed = lowerAscii(keysym);
    uint32_t heldMods = held;
    uint32_t required = parsed.modifiers;

    bool triggerIsMod = false;
    if (parsed.kind == TriggerKind::Compositor)
        triggerIsMod = true;
    else if (parsed.kind == TriggerKind::Modifier)
        triggerIsMod = (parsed.triggerModifier == kModSuper);
    else if (parsed.kind == TriggerKind::Keysym)
        triggerIsMod = isModKeyKeysym(parsed.triggerKeysym);

    if (triggerIsMod) {
        heldMods &= ~kModSuper;
        required &= ~(kModCompositor | kModSuper);
    } else {
        if (heldMods & kModSuper)
            heldMods |= kModCompositor;
        if (required & kModCompositor)
            required |= kModSuper;
        else if (required & kModSuper)
            required |= kModCompositor;
    }

    if (required != heldMods)
        return false;

    if (parsed.kind == TriggerKind::Keysym)
        return parsed.triggerKeysym == pressed;
    if (parsed.kind == TriggerKind::Compositor)
        return isModKeyKeysym(pressed);
    if (parsed.kind == TriggerKind::Modifier)
        return impliedModifier(pressed) == parsed.triggerModifier;
    return false;
}

static string keysymDisplayLabel(string_view keysym) {
    if (keysym.empty())
        return {};
    const string low = lowerAscii(keysym);
    static const unordered_map<string, const char *> kSpecial = {
        {"space", "Space"},          {"grave", "`"},        {"minus", "-"},       {"equal", "="},
        {"slash", "/"},              {"backslash", "\\"},   {"bracketleft", "["}, {"bracketright", "]"},
        {"semicolon", ";"},          {"apostrophe", "'"},   {"comma", ","},       {"period", "."},
        {"tab", "Tab"},              {"return", "Enter"},   {"escape", "Esc"},    {"backspace", "Backspace"},
        {"prior", "PageUp"},         {"next", "PageDown"},  {"delete", "Delete"}, {"insert", "Insert"},
        {"home", "Home"},            {"end", "End"},        {"left", "\u2190"},   {"right", "\u2192"},
        {"up", "\u2191"},            {"down", "\u2193"},
    };
    if (auto it = kSpecial.find(low); it != kSpecial.end())
        return it->second;
    if (keysym.size() == 1) {
        char c = keysym[0];
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
        return string(1, c);
    }
    string out(keysym);
    if (out[0] >= 'a' && out[0] <= 'z')
        out[0] = char(out[0] - 'a' + 'A');
    return out;
}

static string sequenceDisplayLabel(uint32_t mods, string_view keysym) {
    vector<string> parts;
    if (mods & kModSuper)
        parts.emplace_back("Super");
    if (mods & kModCtrl)
        parts.emplace_back("Ctrl");
    if (mods & kModAlt)
        parts.emplace_back("Alt");
    if (mods & kModShift)
        parts.emplace_back("Shift");
    if (mods & kModIso5)
        parts.emplace_back("Level5");
    if (string k = keysymDisplayLabel(keysym); !k.empty())
        parts.push_back(std::move(k));
    string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i)
            out.push_back('+');
        out += parts[i];
    }
    return out;
}

// ---- NiriActionLabel + HintTitle port (Chinese labels from Strings.js) ----

static vector<string> tokenizeDetail(string_view text) {
    vector<string> tokens;
    string cur;
    bool started = false, quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size()) {
            cur.push_back(text[++i]);
            started = true;
            continue;
        }
        if (c == '"') {
            quoted = !quoted;
            started = true;
            continue;
        }
        if (!quoted && shortcut::isAsciiSpace(c)) {
            if (started) {
                tokens.push_back(std::move(cur));
                cur.clear();
                started = false;
            }
            continue;
        }
        cur.push_back(c);
        started = true;
    }
    if (started)
        tokens.push_back(std::move(cur));
    return tokens;
}

static string spawnProgram(const vector<string> &tokens) {
    for (const auto &tok : tokens) {
        if (tok == "spawn" || tok == "spawn-sh" || tok == "sh" || tok == "-c" || tok == "env")
            continue;
        if (tok.starts_with('-') || tok.find('=') != string::npos)
            continue;
        string base = tok;
        if (auto slash = base.rfind('/'); slash != string::npos && slash + 1 < base.size())
            base = base.substr(slash + 1);
        return lowerAscii(base);
    }
    return {};
}

static string actionLabelForEntry(const shortcut::ShortcutEntry &entry) {
    // 0. Explicit hotkey-overlay-title wins outright.
    if (!entry.overlayTitle.empty())
        return entry.overlayTitle;

    const string detailLower = lowerAscii(entry.detail);
    const auto tokens = tokenizeDetail(entry.detail);

    // 1. Shell IPC routes (afloat-native-ipc, afloat-ipc, qs ipc -c afloat).
    static const unordered_map<string, const char *> kShellFuncs = {
        {"openclipboard", "剪贴板"},
        {"openshortcuts", "快捷键列表"},
        {"togglehistory", "通知历史"},
        {"togglednd", "免打扰"},
        {"playpause", "播放/暂停"},
        {"previous", "上一首"},
        {"next", "下一首"},
        {"setsinkvolume", "音量"},
        {"stepvolumeup", "音量"},
        {"stepvolumedown", "音量"},
        {"togglesinkmute", "音量"},
        {"togglesourcemute", "音量"},
        {"setbrightness", "亮度"},
        {"stepbrightnessup", "亮度"},
        {"stepbrightnessdown", "亮度"},
    };
    static const unordered_map<string, const char *> kShellTargets = {
        {"launcher", "启动器"},         {"island", "启动器"},
        {"settings", "设置"},           {"mediaservice", "媒体"},
        {"volumeservice", "音量"},      {"brightnessservice", "亮度"},
    };
    const bool isShell = detailLower.contains("afloat-native-ipc") || detailLower.contains("afloat-ipc") ||
                         detailLower.contains("quickshell/afloat") || detailLower.contains("\"launcher\"") ||
                         detailLower.contains("\"island\"") || entry.category == "shell";
    if (isShell) {
        string foundTarget;
        for (auto it = tokens.rbegin(); it != tokens.rend(); ++it) {
            const string low = lowerAscii(*it);
            if (auto f = kShellFuncs.find(low); f != kShellFuncs.end())
                return f->second;
            if (kShellTargets.contains(low))
                foundTarget = low;
        }
        if (!foundTarget.empty())
            return kShellTargets.at(foundTarget);
    }

    // 2. Niri built-in actions.
    if (!tokens.empty()) {
        const string head = lowerAscii(tokens[0]);
        if (tokens.size() > 1) {
            if (head == "focus-workspace")
                return "工作区 " + tokens[1];
            if (head == "move-column-to-workspace")
                return "列移到工作区 " + tokens[1];
            if (head == "move-window-to-workspace")
                return "窗口移到工作区 " + tokens[1];
        }
        static const unordered_map<string, const char *> kNiriActions = {
            {"focus-column-left", "聚焦左侧"},
            {"focus-column-right", "聚焦右侧"},
            {"focus-column-first", "聚焦首列"},
            {"focus-column-last", "聚焦末列"},
            {"focus-window-up", "聚焦上方窗口"},
            {"focus-window-down", "聚焦下方窗口"},
            {"focus-workspace-up", "上一个工作区"},
            {"focus-workspace-down", "下一个工作区"},
            {"focus-workspace", "工作区"},
            {"focus-monitor-left", "聚焦左侧显示器"},
            {"focus-monitor-right", "聚焦右侧显示器"},
            {"focus-monitor-up", "聚焦上方显示器"},
            {"focus-monitor-down", "聚焦下方显示器"},
            {"move-column-left", "列左移"},
            {"move-column-right", "列右移"},
            {"move-window-up", "窗口上移"},
            {"move-window-down", "窗口下移"},
            {"move-column-to-workspace-up", "列移到上一工作区"},
            {"move-column-to-workspace-down", "列移到下一工作区"},
            {"move-window-to-workspace-up", "窗口移到上一工作区"},
            {"move-window-to-workspace-down", "窗口移到下一工作区"},
            {"move-column-to-monitor-left", "列移到左显示器"},
            {"move-column-to-monitor-right", "列移到右显示器"},
            {"move-column-to-monitor-up", "列移到上显示器"},
            {"move-column-to-monitor-down", "列移到下显示器"},
            {"close-window", "关闭窗口"},
            {"toggle-window-floating", "切换浮动/平铺"},
            {"switch-focus-between-floating-and-tiling", "浮动/平铺间切换焦点"},
            {"toggle-column-tabbed-display", "切换标签列"},
            {"toggle-overview", "概览"},
            {"show-hotkey-overlay", "快捷键帮助"},
            {"maximize-column", "最大化列"},
            {"fullscreen-window", "全屏窗口"},
            {"center-column", "居中列"},
            {"center-visible-columns", "居中所有列"},
            {"switch-preset-column-width", "切换列宽预设"},
            {"switch-preset-window-height", "切换窗口高预设"},
            {"reset-window-height", "重置窗口高度"},
            {"set-column-width", "调整列宽"},
            {"set-window-height", "调整窗口高度"},
            {"consume-or-expel-window-left", "并入/拆出左列"},
            {"consume-or-expel-window-right", "并入/拆出右列"},
            {"consume-window-into-column", "并入列"},
            {"expel-window-from-column", "从列拆出"},
            {"screenshot", "区域截图"},
            {"screenshot-screen", "全屏截图"},
            {"screenshot-window", "窗口截图"},
            {"power-off-monitors", "关闭显示器"},
            {"toggle-keyboard-shortcuts-inhibit", "锁定快捷键"},
            {"quit", "退出 niri"},
            {"switch-layout", "切换键盘布局"},
        };
        if (auto it = kNiriActions.find(head); it != kNiriActions.end())
            return it->second;

        if (head == "spawn" || head == "spawn-sh") {
            const string prog = spawnProgram(tokens);
            static const vector<pair<vector<const char *>, const char *>> kSpawnGroups = {
                {{"kitty", "alacritty", "foot", "wezterm", "konsole", "gnome-terminal", "xterm"}, "终端"},
                {{"firefox", "chromium", "google-chrome", "brave", "qutebrowser"}, "浏览器"},
                {{"code", "code-oss", "codium", "zed", "nvim", "vim", "emacs"}, "编辑器"},
                {{"dolphin", "nautilus", "thunar", "yazi", "ranger", "nemo"}, "文件管理器"},
                {{"rofi", "wofi", "fuzzel"}, "运行命令"},
                {{"pavucontrol", "pavucontrol-qt"}, "音量控制"},
                {{"btop", "htop", "btm"}, "系统监视器"},
                {{"pamixer", "wpctl"}, "音量"},
                {{"brightnessctl"}, "亮度"},
            };
            for (const auto &[names, label] : kSpawnGroups)
                for (const char *n : names)
                    if (prog == n)
                        return label;
            if (!prog.empty())
                return "运行 " + prog;
        }
    }

    string pretty = shortcut::prettyActionLabel(entry.detail);
    return pretty.empty() ? entry.detail : pretty;
}

static string formatHintTitle(const string &bindLabel, bool isNavigational, int workspaceIndex) {
    const bool known = workspaceIndex > 0;
    if (bindLabel.empty())
        return known ? ("概览 | 工作区 " + to_string(workspaceIndex)) : "概览";
    if (isNavigational && known) {
        const string own = "工作区 " + to_string(workspaceIndex);
        if (bindLabel.find(own) == string::npos)
            return bindLabel + " | " + own;
    }
    return bindLabel;
}

// ---- Evdev helpers ----

static set<uint16_t> parseMetaKeys() {
    const char *env = getenv("AFLOAT_WINDOW_HINT_META_KEYS");
    string raw = env ? lowerAscii(trimAscii(env)) : string{};
    if (raw.empty())
        return {KEY_LEFTMETA, KEY_RIGHTMETA};
    set<uint16_t> out;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find_first_of(",;", start);
        string tok = trimAscii(end == string::npos ? string_view(raw).substr(start)
                                                   : string_view(raw).substr(start, end - start));
        if (!tok.empty()) {
            if (tok == "leftmeta" || tok == "meta" || tok == "super" || tok == "leftsuper")
                out.insert(KEY_LEFTMETA);
            else if (tok == "rightmeta" || tok == "rightsuper")
                out.insert(KEY_RIGHTMETA);
            else {
                char *ep = nullptr;
                long v = strtol(tok.c_str(), &ep, 10);
                if (ep && *ep == '\0' && v > 0 && v < 0xFFFF)
                    out.insert(uint16_t(v));
            }
        }
        if (end == string::npos)
            break;
        start = end + 1;
    }
    return out.empty() ? set<uint16_t>{KEY_LEFTMETA, KEY_RIGHTMETA} : out;
}

static vector<string> candidateKeyboardDevices() {
    vector<string> rawPaths;
    if (const char *env = getenv("AFLOAT_WINDOW_HINT_INPUT"); env && *env) {
        string s(env);
        size_t start = 0;
        while (start <= s.size()) {
            size_t end = s.find_first_of(":,", start);
            string tok = trimAscii(end == string::npos ? string_view(s).substr(start)
                                                       : string_view(s).substr(start, end - start));
            if (!tok.empty())
                rawPaths.push_back(std::move(tok));
            if (end == string::npos)
                break;
            start = end + 1;
        }
    } else {
        for (const char *pat : {"/dev/input/by-path/*-kbd", "/dev/input/by-id/*-kbd"}) {
            glob_t g{};
            if (glob(pat, 0, nullptr, &g) == 0) {
                for (size_t i = 0; i < g.gl_pathc; ++i)
                    rawPaths.emplace_back(g.gl_pathv[i]);
            }
            globfree(&g);
        }
        sort(rawPaths.begin(), rawPaths.end());
    }
    vector<string> dedup;
    unordered_set<string> seen;
    for (const auto &p : rawPaths) {
        char real[PATH_MAX]{};
        string resolved = realpath(p.c_str(), real) ? string(real) : p;
        if (seen.insert(resolved).second)
            dedup.push_back(std::move(resolved));
    }
    return dedup;
}

static uint32_t modifierMaskFromHeld(const set<uint16_t> &held) {
    uint32_t mask = 0;
    auto hasAny = [&](initializer_list<uint16_t> codes) {
        for (uint16_t c : codes)
            if (held.contains(c))
                return true;
        return false;
    };
    if (hasAny({KEY_LEFTSHIFT, KEY_RIGHTSHIFT}))
        mask |= 1u << 0;
    if (hasAny({KEY_LEFTCTRL, KEY_RIGHTCTRL}))
        mask |= 1u << 1;
    if (hasAny({KEY_LEFTALT, KEY_RIGHTALT, 84 /* ISO_Level3_Shift */}))
        mask |= 1u << 2;
    if (hasAny({KEY_LEFTMETA, KEY_RIGHTMETA}))
        mask |= 1u << 3;
    if (hasAny({195 /* ISO_Level5_Shift */}))
        mask |= 1u << 4;
    return mask;
}

static bool runConfigDump(string &outJson) {
    outJson.clear();
    const string &helper = resources::shortcutsHelper();
    if (helper.empty())
        return false;
    int pipefd[2]{-1, -1};
    if (pipe2(pipefd, O_CLOEXEC) != 0)
        return false;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (devnull >= 0) {
        posix_spawn_file_actions_adddup2(&actions, devnull, STDERR_FILENO);
        posix_spawn_file_actions_addclose(&actions, devnull);
    }
    string py = "python3", flag = "-B", script = helper;
    char *argv[] = {py.data(), flag.data(), script.data(), nullptr};
    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, "python3", &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[1]);
    if (devnull >= 0)
        close(devnull);
    if (rc != 0) {
        close(pipefd[0]);
        return false;
    }
    char buf[8192];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        outJson.append(buf, size_t(n));
        if (outJson.size() > 4 * 1024 * 1024)
            break;
    }
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 && !outJson.empty();
}

} // namespace

struct WindowHintService::Impl {
    struct WorkerEvent {
        enum Kind { Hold, Key, Syn, Binds } kind = Hold;
        bool holdActive = false;
        uint16_t code = 0;
        int32_t value = 0;
        uint32_t rawMask = 0;
        string xkbLayout;
        vector<ParsedBind> binds;
    };

    int wakeFd = -1;
    int stopFd = -1;
    mutex mu;
    deque<WorkerEvent> queue;
    thread triggerThread;
    thread configThread;
    atomic<bool> stopping{false};

    // Trigger & keybind state (main thread only).
    bool triggerDisabled = false;
    bool holdActive = false;
    bool presentedState = false;
    long long holdOpenDueUs = 0;
    long long refreshDueUs = 0;
    uint32_t liveModifiers = 0;
    vector<ParsedBind> binds;
    KeysymLookup keysyms;

    // Latched bind state (cleared silently on release).
    optional<shortcut::ShortcutEntry> liveBind;
    string liveSequence;
    string liveLabel;
    bool liveNavigational = false;
    int triggerToken = 0;

    // Snapshot & workspace tracking (main thread only).
    WindowHintState current;
    string targetOutput;
    uint64_t nextRevision = 0;
    int lastActivePos = -1;
    int wsTransitionRev = 0;

    // Icon cache (appId -> resolved path, cleared on AppIndex change).
    unordered_map<string, string> iconCache;

    Impl() {
        wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        stopFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (const char *dis = getenv("AFLOAT_WINDOW_HINT_TRIGGER_DISABLE"); dis && trimAscii(dis) == "1") {
            triggerDisabled = true;
            return;
        }
        triggerThread = thread([this] { runTriggerWorker(); });
        configThread = thread([this] { runConfigWorker(); });
    }

    ~Impl() {
        stopping.store(true, memory_order_release);
        if (stopFd >= 0) {
            uint64_t one = 1;
            (void)::write(stopFd, &one, sizeof(one));
        }
        if (triggerThread.joinable())
            triggerThread.join();
        if (configThread.joinable())
            configThread.join();
        if (wakeFd >= 0)
            close(wakeFd);
        if (stopFd >= 0)
            close(stopFd);
    }

    void pushEvent(WorkerEvent ev) {
        {
            lock_guard lock(mu);
            if (queue.size() >= 512)
                queue.pop_front();
            queue.push_back(std::move(ev));
        }
        if (wakeFd >= 0) {
            uint64_t one = 1;
            (void)::write(wakeFd, &one, sizeof(one));
        }
    }

    void runExternalTrigger(const string &cmd) {
        while (!stopping.load(memory_order_acquire)) {
            int pipefd[2]{-1, -1};
            if (pipe2(pipefd, O_NONBLOCK | O_CLOEXEC) != 0)
                break;
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
            posix_spawn_file_actions_addclose(&actions, pipefd[0]);
            posix_spawn_file_actions_addclose(&actions, pipefd[1]);
            string sh = "sh", flag = "-c", body = cmd;
            char *argv[] = {sh.data(), flag.data(), body.data(), nullptr};
            pid_t pid = -1;
            const int rc = posix_spawnp(&pid, "sh", &actions, nullptr, argv, environ);
            posix_spawn_file_actions_destroy(&actions);
            close(pipefd[1]);
            if (rc != 0) {
                close(pipefd[0]);
                pollfd p{stopFd, POLLIN, 0};
                poll(&p, 1, 1000);
                continue;
            }
            string buf;
            bool localHold = false;
            auto parseLine = [&](string_view line) {
                string t = trimAscii(line);
                if (t.empty())
                    return;
                string low = lowerAscii(t);
                if (low.starts_with("key ")) {
                    uint32_t c = 0, m = 0;
                    int32_t v = 0;
                    if (sscanf(t.c_str() + 4, "%u %d %u", &c, &v, &m) == 3)
                        pushEvent({WorkerEvent::Key, false, uint16_t(c), v, m, {}, {}});
                    return;
                }
                if (low == "syn") {
                    pushEvent({WorkerEvent::Syn});
                    return;
                }
                if (low == "mod-down" || low == "down" || low == "show" || low == "hold" || low == "1" ||
                    low == "true") {
                    localHold = true;
                    pushEvent({WorkerEvent::Hold, true});
                } else if (low == "mod-up" || low == "up" || low == "hide" || low == "release" || low == "0" ||
                           low == "false") {
                    localHold = false;
                    pushEvent({WorkerEvent::Hold, false});
                } else if (low == "toggle") {
                    localHold = !localHold;
                    pushEvent({WorkerEvent::Hold, localHold});
                }
            };
            while (!stopping.load(memory_order_acquire)) {
                pollfd fds[2]{{stopFd, POLLIN, 0}, {pipefd[0], POLLIN, 0}};
                int r = poll(fds, 2, 250);
                if (r < 0 && errno == EINTR)
                    continue;
                if (fds[0].revents)
                    break;
                if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
                    char tmp[2048];
                    ssize_t n = read(pipefd[0], tmp, sizeof(tmp));
                    if (n > 0) {
                        buf.append(tmp, size_t(n));
                        size_t nl = 0;
                        while ((nl = buf.find('\n')) != string::npos) {
                            parseLine(string_view(buf).substr(0, nl));
                            buf.erase(0, nl + 1);
                        }
                    } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                        break;
                    }
                }
            }
            close(pipefd[0]);
            if (stopping.load(memory_order_acquire))
                kill(pid, SIGTERM);
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if (localHold)
                pushEvent({WorkerEvent::Hold, false});
            if (!stopping.load(memory_order_acquire)) {
                pollfd p{stopFd, POLLIN, 0};
                poll(&p, 1, 1000);
            }
        }
    }

    void runTriggerWorker() {
        if (const char *overrideCmd = getenv("AFLOAT_WINDOW_HINT_TRIGGER_CMD");
            overrideCmd && !trimAscii(overrideCmd).empty()) {
            runExternalTrigger(trimAscii(overrideCmd));
            return;
        }
        const auto metaKeys = parseMetaKeys();
        struct Dev {
            string path;
            int fd = -1;
            set<uint16_t> held;
        };
        unordered_map<string, Dev> openDevs;
        set<pair<string, uint16_t>> pressedMeta;
        bool localHold = false;
        bool loggedOpen = false;

        auto syncHold = [&] {
            const bool next = !pressedMeta.empty();
            if (next == localHold)
                return;
            localHold = next;
            pushEvent({WorkerEvent::Hold, localHold});
        };

        auto removeDev = [&](const string &path) {
            auto it = openDevs.find(path);
            if (it == openDevs.end())
                return;
            if (it->second.fd >= 0)
                close(it->second.fd);
            openDevs.erase(it);
            for (auto pit = pressedMeta.begin(); pit != pressedMeta.end();) {
                if (pit->first == path)
                    pit = pressedMeta.erase(pit);
                else
                    ++pit;
            }
            syncHold();
        };

        while (!stopping.load(memory_order_acquire)) {
            const auto candidates = candidateKeyboardDevices();
            unordered_set<string> candSet(candidates.begin(), candidates.end());
            for (const auto &path : candidates) {
                if (openDevs.contains(path))
                    continue;
                int dfd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
                if (dfd >= 0)
                    openDevs.emplace(path, Dev{path, dfd, {}});
            }
            vector<string> stale;
            for (const auto &[path, _] : openDevs)
                if (!candSet.contains(path))
                    stale.push_back(path);
            for (const auto &p : stale)
                removeDev(p);

            if (!loggedOpen && !openDevs.empty()) {
                loggedOpen = true;
                trace("window_hint_trigger", "mode=evdev devices=%zu", openDevs.size());
            }

            vector<pollfd> fds;
            fds.reserve(1 + openDevs.size());
            fds.push_back({stopFd, POLLIN, 0});
            vector<string> fdPaths;
            fdPaths.reserve(openDevs.size());
            for (const auto &[path, dev] : openDevs) {
                fds.push_back({dev.fd, POLLIN, 0});
                fdPaths.push_back(path);
            }
            int r = poll(fds.data(), fds.size(), 1000);
            if (r < 0 && errno == EINTR)
                continue;
            if (fds[0].revents)
                break;
            for (size_t i = 0; i < fdPaths.size(); ++i) {
                const short rev = fds[i + 1].revents;
                if (!rev)
                    continue;
                if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
                    removeDev(fdPaths[i]);
                    continue;
                }
                auto it = openDevs.find(fdPaths[i]);
                if (it == openDevs.end())
                    continue;
                input_event evs[32];
                while (true) {
                    ssize_t n = read(it->second.fd, evs, sizeof(evs));
                    if (n < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK)
                            break;
                        removeDev(fdPaths[i]);
                        break;
                    }
                    if (n == 0) {
                        removeDev(fdPaths[i]);
                        break;
                    }
                    const size_t count = size_t(n) / sizeof(input_event);
                    for (size_t k = 0; k < count; ++k) {
                        const auto &ev = evs[k];
                        if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                            syncHold();
                            pushEvent({WorkerEvent::Syn});
                            continue;
                        }
                        if (ev.type != EV_KEY)
                            continue;
                        if (ev.value == 0)
                            it->second.held.erase(ev.code);
                        else if (ev.value == 1)
                            it->second.held.insert(ev.code);
                        const uint32_t mask = modifierMaskFromHeld(it->second.held);
                        pushEvent({WorkerEvent::Key, false, ev.code, ev.value, mask, {}, {}});
                        if (metaKeys.contains(ev.code)) {
                            const pair<string, uint16_t> marker{it->first, ev.code};
                            if (ev.value == 0) {
                                if (pressedMeta.erase(marker))
                                    syncHold();
                            } else if (ev.value == 1) {
                                if (pressedMeta.insert(marker).second)
                                    syncHold();
                            }
                        }
                    }
                }
            }
        }
        for (auto &[_, dev] : openDevs)
            if (dev.fd >= 0)
                close(dev.fd);
    }

    void runConfigWorker() {
        int inotFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        vector<int> watchFds;
        auto clearWatches = [&] {
            if (inotFd >= 0)
                for (int wd : watchFds)
                    inotify_rm_watch(inotFd, wd);
            watchFds.clear();
        };
        auto loadOnce = [&] {
            string raw;
            if (!runConfigDump(raw))
                return;
            auto dump = Json::parse(raw, nullptr, false);
            if (!dump.is_object())
                return;
            string layout = "us";
            if (auto x = dump.find("xkb"); x != dump.end() && x->is_object()) {
                if (auto l = x->find("layout"); l != x->end() && l->is_string() && !l->get<string>().empty())
                    layout = l->get<string>();
            }
            vector<shortcut::ShortcutEntry> rawEntries;
            vector<string> dirsToWatch;
            unordered_set<string> seenDirs;
            if (auto files = dump.find("files"); files != dump.end() && files->is_array()) {
                size_t fileIdx = 0;
                for (const auto &f : *files) {
                    if (!f.is_object())
                        continue;
                    if (auto p = f.find("path"); p != f.end() && p->is_string()) {
                        filesystem::path fp(p->get<string>());
                        string dir = fp.parent_path().string();
                        if (!dir.empty() && seenDirs.insert(dir).second)
                            dirsToWatch.push_back(std::move(dir));
                    }
                    if (auto c = f.find("text"); c != f.end() && c->is_string()) {
                        shortcut::KdlBindsParser(c->get<string>()).append(fileIdx, rawEntries, [&] {
                            return stopping.load(memory_order_acquire);
                        });
                    }
                    ++fileIdx;
                }
            }
            vector<ParsedBind> parsed;
            parsed.reserve(rawEntries.size());
            for (auto &e : rawEntries)
                if (auto p = parseBind(std::move(e)); p.valid)
                    parsed.push_back(std::move(p));
            clearWatches();
            if (inotFd >= 0) {
                for (const auto &d : dirsToWatch) {
                    int wd = inotify_add_watch(inotFd, d.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
                    if (wd >= 0)
                        watchFds.push_back(wd);
                }
            }
            WorkerEvent ev;
            ev.kind = WorkerEvent::Binds;
            ev.xkbLayout = std::move(layout);
            ev.binds = std::move(parsed);
            pushEvent(std::move(ev));
        };

        loadOnce();
        while (!stopping.load(memory_order_acquire)) {
            if (inotFd < 0)
                break;
            pollfd fds[2]{{stopFd, POLLIN, 0}, {inotFd, POLLIN, 0}};
            int r = poll(fds, 2, -1);
            if (r < 0 && errno == EINTR)
                continue;
            if (fds[0].revents)
                break;
            if (fds[1].revents & POLLIN) {
                char buf[4096];
                while (read(inotFd, buf, sizeof(buf)) > 0) {}
                // Debounce rapid atomic editor writes (120ms).
                pollfd waitStop{stopFd, POLLIN, 0};
                if (poll(&waitStop, 1, 120) > 0)
                    break;
                while (read(inotFd, buf, sizeof(buf)) > 0) {}
                loadOnce();
            }
        }
        clearWatches();
        if (inotFd >= 0)
            close(inotFd);
    }

    string resolveIcon(const string &appId, const AppIndex &index) {
        if (appId.empty())
            return {};
        if (auto it = iconCache.find(appId); it != iconCache.end())
            return it->second;

        const string low = lowerAscii(appId);
        vector<string> candidates;
        auto pushCand = [&](const string &c) {
            if (!c.empty() && ranges::find(candidates, c) == candidates.end())
                candidates.push_back(c);
        };
        if (low != appId)
            pushCand(low);
        if (low == "jlceda-pro" || low == "lceda-pro") {
            pushCand("lceda-pro");
            pushCand("jlceda-pro");
            pushCand("easyeda");
            pushCand("easyeda-pro");
        } else if (low == "linuxqq" || low == "qq") {
            pushCand("qq");
            pushCand("linuxqq");
        }
        pushCand(appId);

        // 1. Match against AppIndex desktop entries (identical to bar.cpp):
        //    exact desktop id first, then StartupWMClass.
        for (const auto &cand : candidates) {
            const string folded = fold(cand);
            for (const auto &a : index.apps) {
                if (a.icon.empty())
                    continue;
                string stripped = a.id.ends_with(".desktop") ? a.id.substr(0, a.id.size() - 8) : a.id;
                if (fold(stripped) == folded || fold(a.id) == folded) {
                    iconCache[appId] = a.icon;
                    return a.icon;
                }
            }
            for (const auto &a : index.apps) {
                if (a.icon.empty() || a.wmClass.empty())
                    continue;
                if (fold(a.wmClass) == folded) {
                    iconCache[appId] = a.icon;
                    return a.icon;
                }
            }
        }
        // 2. Direct icon theme lookup via AppIndex.
        for (const auto &cand : candidates) {
            string path = index.iconPath(cand);
            if (!path.empty()) {
                iconCache[appId] = path;
                return path;
            }
        }
        return {};
    }

    string holdSequence() const {
        if (!liveSequence.empty())
            return liveSequence;
        if (liveModifiers & kModSuper)
            return "Super";
        return {};
    }

    void handleKeyPress(uint16_t code, int32_t value, uint32_t rawMask) {
        liveModifiers = decodeTriggerMask(rawMask);
        if (value != 1)
            return;
        const string keysym = keysyms.forEvdev(code);
        if (keysym.empty() || isModifierKeysym(keysym))
            return;
        for (const auto &b : binds) {
            if (!matchesBind(b, keysym, liveModifiers))
                continue;
            liveBind = b.entry;
            liveSequence = sequenceDisplayLabel(liveModifiers, keysym);
            liveLabel = actionLabelForEntry(b.entry);
            liveNavigational = (b.entry.category == "workspaces") || b.entry.detail.starts_with("focus-");
            ++triggerToken;
            return;
        }
    }

    void clearLatchSilently() {
        liveBind.reset();
        liveSequence.clear();
        liveLabel.clear();
        liveNavigational = false;
    }

    vector<WindowHintState::Win> buildWorkspaceWindows(uint64_t wsId, const Niri &niri, const AppIndex &index) {
        vector<WindowHintState::Win> items;
        for (const auto &w : niri.windows) {
            if (w.workspace != wsId)
                continue;
            WindowHintState::Win item;
            item.id = w.id;
            item.title = !w.title.empty() ? w.title : (!w.appId.empty() ? w.appId : "Window");
            item.appId = w.appId;
            item.icon = resolveIcon(w.appId, index);
            item.focused = w.focused;
            item.colIdx = w.position.first;
            item.rowIdx = w.position.second;
            items.push_back(std::move(item));
        }
        sort(items.begin(), items.end(), [](const auto &a, const auto &b) {
            if (a.colIdx != b.colIdx)
                return a.colIdx < b.colIdx;
            if (a.rowIdx != b.rowIdx)
                return a.rowIdx < b.rowIdx;
            return a.id < b.id;
        });
        return items;
    }

    bool rebuildSnapshot(const Niri &niri, const AppIndex &index) {
        // Select active workspace and the ordered workspaces on its output.
        const Niri::Workspace *activeWs = nullptr;
        for (const auto &ws : niri.workspaces) {
            if (ws.focused) {
                activeWs = &ws;
                break;
            }
        }
        if (!activeWs) {
            for (const auto &ws : niri.workspaces) {
                if (ws.active) {
                    activeWs = &ws;
                    break;
                }
            }
        }
        if (!activeWs) {
            // Cold-start guard: retain previous valid snapshot if any.
            if (!current.ready) {
                current.held = presentedState;
                current.title = formatHintTitle(liveLabel, liveNavigational, -1);
                current.summary = holdSequence();
                current.bindToken = triggerToken;
                return true;
            }
            return false;
        }

        targetOutput = activeWs->output;
        vector<const Niri::Workspace *> wsList;
        for (const auto &ws : niri.workspaces) {
            if (targetOutput.empty() || ws.output == targetOutput)
                wsList.push_back(&ws);
        }
        sort(wsList.begin(), wsList.end(), [](const auto *a, const auto *b) {
            return a->index != b->index ? a->index < b->index : a->id < b->id;
        });

        int activePos = -1;
        for (int i = 0; i < int(wsList.size()); ++i) {
            if (wsList[size_t(i)]->id == activeWs->id) {
                activePos = i;
                break;
            }
        }
        if (activePos < 0)
            return false;

        const int prevPos = lastActivePos;
        if (activePos != prevPos)
            ++wsTransitionRev;
        lastActivePos = activePos;

        WindowHintState next;
        next.held = presentedState;
        next.ready = true;
        next.revision = ++nextRevision;
        next.workspaceId = activeWs->id;
        next.workspaceIndex = activeWs->index;
        next.activeWorkspacePosition = activePos;
        next.previousActiveWorkspacePosition = prevPos;
        next.workspaceTransitionRevision = wsTransitionRev;
        next.bindToken = triggerToken;
        next.bindIsNavigational = liveNavigational;
        next.bindLabel = liveLabel;
        next.title = formatHintTitle(liveLabel, liveNavigational, activeWs->index);
        next.summary = holdSequence();

        next.workspaceIndices.reserve(wsList.size());
        for (const auto *ws : wsList)
            next.workspaceIndices.push_back(ws->index);

        next.windows = buildWorkspaceWindows(activeWs->id, niri, index);
        if (activePos - 1 >= 0) {
            next.previousWindows = buildWorkspaceWindows(wsList[size_t(activePos - 1)]->id, niri, index);
            next.prevCount = int(next.previousWindows.size());
            if (next.previousWindows.size() > 5)
                next.previousWindows.resize(5);
        }
        if (activePos + 1 < int(wsList.size())) {
            next.nextWindows = buildWorkspaceWindows(wsList[size_t(activePos + 1)]->id, niri, index);
            next.nextCount = int(next.nextWindows.size());
            if (next.nextWindows.size() > 5)
                next.nextWindows.resize(5);
        }

        current = std::move(next);
        return true;
    }

    bool processEvents(const Niri &niri, const AppIndex &index, bool suppressed) {
        deque<WorkerEvent> batch;
        {
            lock_guard lock(mu);
            batch.swap(queue);
        }
        bool changed = false;
        bool needImmediateRefresh = false;
        const int prevToken = triggerToken;

        for (auto &ev : batch) {
            if (ev.kind == WorkerEvent::Binds) {
                keysyms.rebuild(ev.xkbLayout);
                binds = std::move(ev.binds);
                trace("window_hint_binds", "count=%zu layout=%s", binds.size(), ev.xkbLayout.c_str());
                continue;
            }
            if (ev.kind == WorkerEvent::Key) {
                handleKeyPress(ev.code, ev.value, ev.rawMask);
                if (triggerToken != prevToken && presentedState)
                    needImmediateRefresh = true;
                continue;
            }
            if (ev.kind == WorkerEvent::Syn)
                continue;
            if (ev.kind == WorkerEvent::Hold) {
                if (ev.holdActive == holdActive)
                    continue;
                holdActive = ev.holdActive;
                if (holdActive) {
                    refreshDueUs = 0;
                    holdOpenDueUs = micros() + kHoldDelayUs;
                } else {
                    holdOpenDueUs = 0;
                    refreshDueUs = 0;
                    clearLatchSilently();
                    // Keep lastActivePos reset so next fresh hold starts cleanly (direction 0).
                    lastActivePos = -1;
                    if (presentedState) {
                        presentedState = false;
                        current.held = false;
                        changed = true;
                    }
                }
            }
        }

        if (suppressed && presentedState) {
            presentedState = false;
            holdOpenDueUs = 0;
            refreshDueUs = 0;
            current.held = false;
            changed = true;
        }
        if (needImmediateRefresh && presentedState && !suppressed) {
            refreshDueUs = 0;
            if (rebuildSnapshot(niri, index))
                changed = true;
        }
        return changed;
    }

    bool advanceTimers(const Niri &niri, const AppIndex &index, bool suppressed) {
        if (suppressed) {
            if (presentedState) {
                presentedState = false;
                holdOpenDueUs = 0;
                refreshDueUs = 0;
                current.held = false;
                return true;
            }
            return false;
        }
        const long long now = micros();
        bool changed = false;
        if (holdActive && !presentedState && holdOpenDueUs > 0 && now >= holdOpenDueUs) {
            holdOpenDueUs = 0;
            presentedState = true;
            lastActivePos = -1;
            rebuildSnapshot(niri, index);
            changed = true;
        }
        if (presentedState && refreshDueUs > 0 && now >= refreshDueUs) {
            refreshDueUs = 0;
            if (rebuildSnapshot(niri, index))
                changed = true;
        }
        return changed;
    }
};

WindowHintService::WindowHintService() : impl(make_unique<Impl>()) {}
WindowHintService::~WindowHintService() = default;

int WindowHintService::fd() const { return impl->wakeFd; }

void WindowHintService::addPoll(vector<pollfd> &fds) const {
    if (impl->wakeFd >= 0)
        fds.push_back({impl->wakeFd, POLLIN, 0});
}

int WindowHintService::timeoutMs() const {
    const long long now = micros();
    long long due = 0;
    if (impl->holdActive && !impl->presentedState && impl->holdOpenDueUs > 0)
        due = impl->holdOpenDueUs;
    if (impl->presentedState && impl->refreshDueUs > 0 && (!due || impl->refreshDueUs < due))
        due = impl->refreshDueUs;
    if (!due)
        return -1;
    return due <= now ? 0 : int((due - now + 999) / 1000);
}

bool WindowHintService::dispatch(const vector<pollfd> &fds, const Niri &niri, const AppIndex &index, bool suppressed) {
    bool woke = false;
    if (impl->wakeFd >= 0) {
        for (const auto &p : fds) {
            if (p.fd == impl->wakeFd && (p.revents & POLLIN)) {
                uint64_t v = 0;
                (void)eventfd_read(impl->wakeFd, &v);
                woke = true;
                break;
            }
        }
    }
    bool changed = woke ? impl->processEvents(niri, index, suppressed) : false;
    changed |= impl->advanceTimers(niri, index, suppressed);
    return changed;
}

bool WindowHintService::tick(const Niri &niri, const AppIndex &index, bool suppressed) {
    return impl->advanceTimers(niri, index, suppressed);
}

bool WindowHintService::onNiriChanged(const Niri &niri, const AppIndex &index, bool suppressed) {
    if (!impl->presentedState || suppressed)
        return false;
    // Check if the active workspace position changed -> immediate refresh;
    // otherwise coalesce window updates over 40ms.
    const Niri::Workspace *activeWs = nullptr;
    for (const auto &ws : niri.workspaces) {
        if (ws.focused) {
            activeWs = &ws;
            break;
        }
    }
    if (!activeWs) {
        for (const auto &ws : niri.workspaces) {
            if (ws.active) {
                activeWs = &ws;
                break;
            }
        }
    }
    if (activeWs && activeWs->id != impl->current.workspaceId) {
        impl->refreshDueUs = 0;
        return impl->rebuildSnapshot(niri, index);
    }
    impl->refreshDueUs = micros() + kRefreshCoalesceUs;
    return false;
}

void WindowHintService::onAppsChanged() { impl->iconCache.clear(); }
bool WindowHintService::held() const { return impl->holdActive; }
bool WindowHintService::presented() const { return impl->presentedState; }
const string &WindowHintService::targetOutputName() const { return impl->targetOutput; }
const WindowHintState &WindowHintService::snapshot() const { return impl->current; }
