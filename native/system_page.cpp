#include "system_page.h"
#include "system_control.h"
#include "ui_controls.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <linux/input-event-codes.h>
#include <optional>
#include <sstream>

namespace sidebar {
using namespace std;
using namespace lazer;

namespace {

string fmtDouble(double v, int prec = 2) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.*f", prec, v);
    string s(buf);
    while (s.size() > 1 && s.find('.') != string::npos && s.back() == '0')
        s.pop_back();
    if (!s.empty() && s.back() == '.')
        s.pop_back();
    return s;
}

string transformLabel(string_view t) {
    if (t == "normal") return "0°";
    if (t == "90") return "90°";
    if (t == "180") return "180°";
    if (t == "270") return "270°";
    if (t == "flipped") return "水平翻转";
    if (t == "flipped-90") return "翻转 90°";
    if (t == "flipped-180") return "垂直翻转";
    if (t == "flipped-270") return "翻转 270°";
    return string(t);
}

string centerModeLabel(string_view m) {
    if (m == "always") return "始终居中";
    if (m == "on-overflow") return "溢出居中";
    return "从不居中";
}

bool matchFolded(string_view q, string_view text) {
    if (q.empty())
        return true;
    return fold(string(text)).contains(q);
}

Color contrastOn(Color bg) {
    const float lum = 0.2126f * bg.r + 0.7152f * bg.g + 0.0722f * bg.b;
    return lum > 0.55f ? rgba(0.08f, 0.08f, 0.10f, 1.f) : rgba(1.f, 1.f, 1.f, 1.f);
}

struct HitAction {
    enum Kind {
        None,
        PortalExpand,
        PortalSelect,
        PortalRestoreBackup,
        ServiceRestart,
        ServiceUnmask,
        OutputSelect,
        OutputModeToggle,
        OutputModePick,
        OutputScaleSet,
        OutputScaleStep,
        OutputTransformSet,
        OutputPosStep,
        OutputPosReset,
        OutputVrrToggle,
        OutputPowerToggle,
        DisplayConfirm,
        DisplayRevert,
        InputStep,
        InputToggle,
        InputAccelProfile,
        CursorThemeToggle,
        CursorThemePick,
        CursorSizeSet,
        LayoutStep,
        LayoutToggle,
        LayoutCenterSet,
        NiriValidate,
        NiriReload,
        ShortcutsConflictFilter,
        ShortcutsShowAll,
    } kind = None;
    string key;
    string extra;
    int intVal = 0;
    double dblVal = 0.0;
    bool operator==(const HitAction &) const = default;
};

struct HitRegion {
    SRect rect{};
    HitAction action{};
    Box *hover = nullptr;
    Color baseColor{};
    Color hoverColor{};
};

} // namespace

struct SystemPage::Impl {
    SidebarShell &shell;
    Controls &controls;
    int pageIdx = 2;
    SidebarColors col{};

    // Interactive UI state
    string expandedPortalIface;
    string selectedOutput;
    bool modePickerOpen = false;
    bool cursorPickerOpen = false;
    bool conflictsOnly = false;
    bool showAllShortcuts = false;

    vector<HitRegion> hits;
    optional<HitAction> hoveredAction;
    optional<HitAction> pressedAction;
    float originX = 0.f;
    float originY = 0.f;

    Impl(SidebarShell &s, Controls &c, int idx) : shell(s), controls(c), pageIdx(idx) {
        col = shell.colors();
    }

    SystemControlService *svc() const { return controls.systemControl; }

    void addHit(SRect localRect, HitAction action, Box *hoverBox = nullptr, Color baseC = {}, Color hoverC = {}) {
        hits.push_back({{originX + localRect.x, originY + localRect.y, localRect.w, localRect.h},
                        std::move(action),
                        hoverBox,
                        baseC,
                        hoverC});
    }

    void drawCardButton(Node &parent, Renderer &r, float x, float y, float w, float h, string_view text,
                        HitAction action, bool primary = false, bool enabled = true, optional<Color> customBg = nullopt) {
        const Color base = !enabled ? withAlpha(col.actionBg, 0.45f)
                                    : (customBg ? *customBg : (primary ? col.accent : col.actionBg));
        const Color hov = !enabled ? base : (primary ? col.primaryHover : col.actionHover);
        const bool isHov = enabled && hoveredAction && *hoveredAction == action;
        auto *bg = box(parent, isHov ? hov : base, 6.f);
        place(*bg, x, y, w, h);
        const Color fg = !enabled ? col.secondary : (primary ? contrastOn(base) : col.inkColor);
        auto *lbl = label(parent, string(text), 11.5f, fg, primary ? FontWeight::SemiBold : FontWeight::Normal);
        lbl->setMaxWidth(max(12.f, w - 12.f));
        alignText(r, *lbl, x + w * 0.5f, y + h * 0.5f, true);
        if (enabled)
            addHit({x, y, w, h}, std::move(action), bg, base, hov);
    }

    void drawChip(Node &parent, Renderer &r, float x, float y, float w, float h, string_view text, bool active,
                  HitAction action) {
        const Color base = active ? col.selectedFill : col.actionBg;
        const Color hov = active ? blendColor(col.selectedFill, col.accent, 0.14f) : col.actionHover;
        const bool isHov = hoveredAction && *hoveredAction == action;
        auto *bg = box(parent, isHov ? hov : base, 5.f);
        place(*bg, x, y, w, h);
        if (active) {
            auto *bar = box(parent, col.accent, 1.5f);
            place(*bar, x + 6.f, y + h - 3.f, max(6.f, w - 12.f), 2.5f);
        }
        auto *lbl = label(parent, string(text), 11.f, active ? col.inkColor : col.secondary,
                          active ? FontWeight::SemiBold : FontWeight::Normal);
        lbl->setMaxWidth(max(10.f, w - 8.f));
        alignText(r, *lbl, x + w * 0.5f, y + h * 0.5f - (active ? 1.f : 0.f), true);
        addHit({x, y, w, h}, std::move(action), bg, base, hov);
    }

    float drawToggleRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view subtitle,
                        bool checked, HitAction action, bool enabled = true) {
        const float h = subtitle.empty() ? 40.f : 48.f;
        const Color base = col.cardBg;
        const Color hov = enabled ? col.actionHover : base;
        const bool isHov = enabled && hoveredAction && *hoveredAction == action;
        auto *card = box(parent, isHov ? hov : base, 6.f);
        place(*card, 0.f, y, w, h);

        if (subtitle.empty()) {
            shell.drawLine(parent, r, title, 12.f, y + h * 0.5f, w - 68.f, 12.5f, FontWeight::Normal, !enabled);
        } else {
            shell.drawLine(parent, r, title, 12.f, y + 16.f, w - 68.f, 12.5f, FontWeight::Normal, !enabled);
            shell.drawLine(parent, r, subtitle, 12.f, y + 34.f, w - 68.f, 10.5f, FontWeight::Normal, true);
        }

        // Lazer toggle pill
        const float swW = 36.f, swH = 20.f;
        const float swX = w - swW - 12.f;
        const float swY = y + (h - swH) * 0.5f;
        const Color trackC = checked ? col.accent : col.actionBg;
        auto *track = box(parent, enabled ? trackC : withAlpha(trackC, 0.45f), 5.f);
        place(*track, swX, swY, swW, swH);
        const float thumbW = 14.f, thumbH = 14.f;
        const float thumbX = checked ? (swX + swW - thumbW - 3.f) : (swX + 3.f);
        auto *thumb = box(parent, checked ? contrastOn(col.accent) : col.inkColor, 4.f);
        place(*thumb, thumbX, swY + 3.f, thumbW, thumbH);

        if (enabled)
            addHit({0.f, y, w, h}, std::move(action), card, base, hov);
        return y + h + 6.f;
    }

    float drawStepperRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view valueText,
                         HitAction minusAct, HitAction plusAct) {
        const float h = 40.f;
        auto *card = box(parent, col.cardBg, 6.f);
        place(*card, 0.f, y, w, h);
        shell.drawLine(parent, r, title, 12.f, y + h * 0.5f, w - 150.f, 12.5f, FontWeight::Normal, false);

        const float btnW = 26.f, btnH = 26.f;
        const float btnY = y + (h - btnH) * 0.5f;
        const float plusX = w - btnW - 10.f;
        const float minusX = plusX - btnW - 62.f;

        drawCardButton(parent, r, minusX, btnY, btnW, btnH, "−", std::move(minusAct));
        auto *valLbl = label(parent, string(valueText), 11.5f, col.inkColor, FontWeight::SemiBold);
        valLbl->setMaxWidth(54.f);
        alignText(r, *valLbl, minusX + btnW + 31.f, y + h * 0.5f, true);
        drawCardButton(parent, r, plusX, btnY, btnW, btnH, "+", std::move(plusAct));
        return y + h + 6.f;
    }

    float buildPortalsSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                              const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        bool anyMatch = !filtering || matchFolded(foldedQ, "portal 路由 服务 polkit xdg-desktop-portal");
        if (!anyMatch) {
            for (const auto &rt : snap.portalRoutes) {
                if (matchFolded(foldedQ, rt.label) || matchFolded(foldedQ, rt.interfaceKey) ||
                    matchFolded(foldedQ, rt.currentChain)) {
                    anyMatch = true;
                    break;
                }
            }
            for (const auto &u : snap.services) {
                if (matchFolded(foldedQ, u.label) || matchFolded(foldedQ, u.unit)) {
                    anyMatch = true;
                    break;
                }
            }
        }
        shell.setSectionSearchMatched(pageIdx, "portals", anyMatch);
        if (filtering && !anyMatch)
            return y;

        string summary = to_string(snap.portalBackends.size()) + " 后端";
        auto sb = shell.beginSection(parent, r, y, "portals", "Portal 与服务", "icons/globe.svg", summary, nullopt,
                                     false, true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        if (!snap.loaded) {
            shell.drawLine(*sb.body, r, "正在读取 Portal 与服务状态…", 8.f, 16.f, w - 16.f, 12.f, FontWeight::Normal,
                           true);
            cy = 34.f;
        } else {
            shell.drawLine(*sb.body, r, "接口路由（niri-portals.conf）", 4.f, cy + 8.f, w - 8.f, 11.f,
                           FontWeight::SemiBold, true);
            cy += 20.f;

            for (const auto &rt : snap.portalRoutes) {
                if (filtering && !matchFolded(foldedQ, "portal 路由") && !matchFolded(foldedQ, rt.label) &&
                    !matchFolded(foldedQ, rt.interfaceKey) && !matchFolded(foldedQ, rt.currentChain))
                    continue;
                const bool expanded = (expandedPortalIface == rt.interfaceKey);
                const float rowH = 42.f;
                const HitAction expandAct{HitAction::PortalExpand, rt.interfaceKey};
                const bool isHov = hoveredAction && *hoveredAction == expandAct;
                auto *card = box(*sb.body, isHov ? col.actionHover : col.cardBg, 6.f);
                place(*card, 0.f, cy, w, rowH);

                shell.drawLine(*sb.body, r, rt.label, 12.f, cy + 14.f, w - 120.f, 12.5f, FontWeight::Normal, false);
                shell.drawMonoLine(*sb.body, r, rt.interfaceKey == "default" ? "[preferred] default" : rt.interfaceKey,
                                   12.f, cy + 30.f, w - 120.f, 9.5f, FontWeight::Normal, true);

                const string val = rt.currentChain.empty() ? "跟随默认" : rt.currentChain;
                const float pillW = 88.f;
                auto *pill = box(*sb.body, expanded ? col.selectedFill : col.actionBg, 5.f);
                place(*pill, w - pillW - 10.f, cy + 8.f, pillW, 26.f);
                auto *pl = label(*sb.body, val, 11.f, expanded ? col.inkColor : col.secondary, FontWeight::SemiBold);
                pl->setMaxWidth(pillW - 10.f);
                alignText(r, *pl, w - pillW * 0.5f - 10.f, cy + 21.f, true);

                addHit({0.f, cy, w, rowH}, expandAct, card, col.cardBg, col.actionHover);
                cy += rowH + 4.f;

                if (expanded) {
                    const float chipGap = 6.f;
                    const int cols = 3;
                    const float chipW = (w - chipGap * float(cols - 1)) / float(cols);
                    const float chipH = 28.f;
                    int idx = 0;
                    for (const auto &cand : rt.candidates) {
                        const int colIdx = idx % cols;
                        const int rowIdx = idx / cols;
                        const float cx = float(colIdx) * (chipW + chipGap);
                        const float ccy = cy + float(rowIdx) * (chipH + 5.f);
                        const string labelTxt = cand.empty() ? "跟随默认" : cand;
                        const bool active = (cand == rt.currentChain);
                        drawChip(*sb.body, r, cx, ccy, chipW, chipH, labelTxt, active,
                                 {HitAction::PortalSelect, rt.interfaceKey, cand});
                        ++idx;
                    }
                    const int rows = (idx + cols - 1) / cols;
                    cy += float(rows) * (chipH + 5.f) + 4.f;
                }
            }

            if (snap.portalBackupExists) {
                cy += 2.f;
                drawCardButton(*sb.body, r, 0.f, cy, w, 32.f, "恢复 Portal 上次备份并重启",
                               {HitAction::PortalRestoreBackup});
                cy += 38.f;
            }

            cy += 4.f;
            shell.drawLine(*sb.body, r, "会话服务（systemd --user）", 4.f, cy + 8.f, w - 8.f, 11.f,
                           FontWeight::SemiBold, true);
            cy += 20.f;

            if (snap.services.empty()) {
                shell.drawLine(*sb.body, r, "当前会话未检测到 systemd 用户服务", 8.f, cy + 12.f, w - 16.f, 11.f,
                               FontWeight::Normal, true);
                cy += 26.f;
            }

            for (const auto &u : snap.services) {
                if (filtering && !matchFolded(foldedQ, "portal 服务 polkit") && !matchFolded(foldedQ, u.label) &&
                    !matchFolded(foldedQ, u.unit))
                    continue;
                const float rowH = 44.f;
                auto *card = box(*sb.body, col.cardBg, 6.f);
                place(*card, 0.f, cy, w, rowH);

                const bool running = (u.activeState == "active");
                const Color dotC = u.masked ? col.amberCol : (running ? col.greenCol : col.secondary);
                auto *dot = box(*sb.body, dotC, 4.f);
                place(*dot, 12.f, cy + 18.f, 8.f, 8.f);

                shell.drawLine(*sb.body, r, u.label, 28.f, cy + 15.f, w - 110.f, 12.5f, FontWeight::Normal, false);
                string sub = u.masked ? "已屏蔽 (masked)" : (running ? "运行中" : u.activeState);
                shell.drawMonoLine(*sb.body, r, sub + " · " + u.unit, 28.f, cy + 31.f, w - 110.f, 9.5f,
                                   FontWeight::Normal, true);

                if (u.masked) {
                    drawCardButton(*sb.body, r, w - 76.f, cy + 9.f, 66.f, 26.f, "解除屏蔽",
                                   {HitAction::ServiceUnmask, u.unit});
                } else {
                    drawCardButton(*sb.body, r, w - 64.f, cy + 9.f, 54.f, 26.f, "重启",
                                   {HitAction::ServiceRestart, u.unit});
                }
                cy += rowH + 6.f;
            }
        }

        auto prune = [&](float cutY) {
            erase_if(hits, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? cy - 2.f : 0.f, viewH, prune, originX, originY);
    }

    float buildDisplaysSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                               const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        bool anyMatch = !filtering || matchFolded(foldedQ, "显示器 输出 分辨率 刷新率 缩放 旋转 vrr display output");
        if (!anyMatch) {
            for (const auto &o : snap.outputs) {
                if (matchFolded(foldedQ, o.name) || matchFolded(foldedQ, o.model)) {
                    anyMatch = true;
                    break;
                }
            }
        }
        shell.setSectionSearchMatched(pageIdx, "displays", anyMatch);
        if (filtering && !anyMatch)
            return y;

        string summary = snap.outputs.empty() ? "未检测到" : (to_string(snap.outputs.size()) + " 台");
        auto sb = shell.beginSection(parent, r, y, "displays", "显示器", "icons/desktop.svg", summary, nullopt, false,
                                     true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        // 10-second anti-blackscreen confirmation banner
        if (snap.pendingDisplayConfirm) {
            const float bh = 74.f;
            auto *banner = box(*sb.body, withAlpha(col.amberCol, 0.16f), 6.f);
            place(*banner, 0.f, cy, w, bh);
            auto *stripe = box(*sb.body, col.amberCol, 2.f);
            place(*stripe, 0.f, cy, 4.f, bh);

            shell.drawLine(*sb.body, r,
                           "临时显示已生效（" + to_string(snap.pendingSecondsLeft) + " 秒后自动恢复）", 12.f,
                           cy + 16.f, w - 20.f, 12.f, FontWeight::SemiBold, false, col.amberCol);
            shell.drawLine(*sb.body, r, snap.pendingSummary, 12.f, cy + 33.f, w - 20.f, 10.5f, FontWeight::Normal,
                           true);

            const float bw = (w - 28.f) * 0.5f;
            drawCardButton(*sb.body, r, 12.f, cy + 43.f, bw, 24.f, "保留更改", {HitAction::DisplayConfirm}, true);
            drawCardButton(*sb.body, r, 16.f + bw, cy + 43.f, bw, 24.f, "立即恢复", {HitAction::DisplayRevert}, false);
            cy += bh + 8.f;
        }

        if (snap.outputs.empty()) {
            shell.drawLine(*sb.body, r, "未能从 Niri 读取输出信息", 8.f, cy + 16.f, w - 16.f, 12.f, FontWeight::Normal,
                           true);
            cy += 34.f;
        } else {
            // Ensure selectedOutput is valid
            const NiriOutputInfo *cur = &snap.outputs.front();
            for (const auto &o : snap.outputs) {
                if (o.name == selectedOutput) {
                    cur = &o;
                    break;
                }
            }
            selectedOutput = cur->name;

            // Output selector tabs if > 1 output
            if (snap.outputs.size() > 1) {
                const float gap = 6.f;
                const float cw = (w - gap * float(snap.outputs.size() - 1)) / float(snap.outputs.size());
                for (size_t i = 0; i < snap.outputs.size(); ++i) {
                    const auto &o = snap.outputs[i];
                    drawChip(*sb.body, r, float(i) * (cw + gap), cy, cw, 28.f, o.name, o.name == selectedOutput,
                             {HitAction::OutputSelect, o.name});
                }
                cy += 34.f;
            }

            // Output summary card
            {
                auto *hdr = box(*sb.body, col.cardBg, 6.f);
                place(*hdr, 0.f, cy, w, 46.f);
                string title = cur->name;
                if (!cur->make.empty() || !cur->model.empty())
                    title += " · " + cur->make + (cur->model.empty() ? "" : " " + cur->model);
                shell.drawLine(*sb.body, r, title, 12.f, cy + 15.f, w - 24.f, 12.f, FontWeight::SemiBold, false);
                string meta = cur->enabled ? ("逻辑 " + to_string(cur->logicalW) + "×" + to_string(cur->logicalH) +
                                              " · 位置 (" + to_string(cur->logicalX) + ", " + to_string(cur->logicalY) +
                                              ") · " + fmtDouble(cur->scale) + "x")
                                           : "已关闭";
                shell.drawMonoLine(*sb.body, r, meta, 12.f, cy + 32.f, w - 24.f, 10.f, FontWeight::Normal, true);
                cy += 52.f;
            }

            // Resolution & Refresh picker
            {
                const string curModeStr =
                    (cur->currentMode >= 0 && cur->currentMode < int(cur->modes.size()))
                        ? cur->modes[size_t(cur->currentMode)].label()
                        : "自动";
                const HitAction toggleMode{HitAction::OutputModeToggle, cur->name};
                const bool isHov = hoveredAction && *hoveredAction == toggleMode;
                auto *card = box(*sb.body, isHov ? col.actionHover : col.cardBg, 6.f);
                place(*card, 0.f, cy, w, 42.f);
                shell.drawLine(*sb.body, r, "分辨率与刷新率", 12.f, cy + 14.f, w - 110.f, 12.f, FontWeight::Normal,
                               false);
                shell.drawMonoLine(*sb.body, r, curModeStr, 12.f, cy + 30.f, w - 50.f, 10.f, FontWeight::Normal, true);
                shell.drawLine(*sb.body, r, modePickerOpen ? "收起" : "切换", w - 42.f, cy + 21.f, 36.f, 11.f,
                               FontWeight::SemiBold, false, col.accent);
                addHit({0.f, cy, w, 42.f}, toggleMode, card, col.cardBg, col.actionHover);
                cy += 46.f;

                if (modePickerOpen) {
                    const int maxShow = min<int>(int(cur->modes.size()), 12);
                    for (int i = 0; i < maxShow; ++i) {
                        const bool active = (i == cur->currentMode);
                        drawChip(*sb.body, r, 0.f, cy, w, 28.f, cur->modes[size_t(i)].label(), active,
                                 {HitAction::OutputModePick, cur->name, {}, i});
                        cy += 32.f;
                    }
                    cy += 2.f;
                }
            }

            // Scale presets + stepper
            {
                shell.drawLine(*sb.body, r, "缩放比例", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                static constexpr array<double, 5> kScales = {1.0, 1.25, 1.5, 1.75, 2.0};
                const float gap = 5.f;
                const float cw = (w - gap * 4.f) / 5.f;
                for (size_t i = 0; i < kScales.size(); ++i) {
                    const bool active = fabs(cur->scale - kScales[i]) < 0.02;
                    drawChip(*sb.body, r, float(i) * (cw + gap), cy, cw, 28.f, fmtDouble(kScales[i]) + "x", active,
                             {HitAction::OutputScaleSet, cur->name, {}, 0, kScales[i]});
                }
                cy += 34.f;
                cy = drawStepperRow(*sb.body, r, cy, w, "精细缩放 (±0.05)", fmtDouble(cur->scale) + "x",
                                    {HitAction::OutputScaleStep, cur->name, {}, -1, cur->scale - 0.05},
                                    {HitAction::OutputScaleStep, cur->name, {}, 1, cur->scale + 0.05});
            }

            // Transform selector
            {
                shell.drawLine(*sb.body, r, "旋转与翻转", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                static constexpr array<const char *, 5> kTransforms = {"normal", "90", "180", "270", "flipped"};
                const float gap = 5.f;
                const float cw = (w - gap * 4.f) / 5.f;
                for (size_t i = 0; i < kTransforms.size(); ++i) {
                    const bool active = (cur->transform == kTransforms[i]);
                    drawChip(*sb.body, r, float(i) * (cw + gap), cy, cw, 28.f, transformLabel(kTransforms[i]), active,
                             {HitAction::OutputTransformSet, cur->name, kTransforms[i]});
                }
                cy += 34.f;
            }

            // Position X / Y steppers
            cy = drawStepperRow(*sb.body, r, cy, w, "水平位置 X", to_string(cur->logicalX) + " px",
                                {HitAction::OutputPosStep, cur->name, "x", cur->logicalX - 100},
                                {HitAction::OutputPosStep, cur->name, "x", cur->logicalX + 100});
            cy = drawStepperRow(*sb.body, r, cy, w, "垂直位置 Y", to_string(cur->logicalY) + " px",
                                {HitAction::OutputPosStep, cur->name, "y", cur->logicalY - 100},
                                {HitAction::OutputPosStep, cur->name, "y", cur->logicalY + 100});
            if (cur->logicalX != 0 || cur->logicalY != 0) {
                drawCardButton(*sb.body, r, 0.f, cy, w, 28.f, "重置位置到 (0, 0)",
                               {HitAction::OutputPosReset, cur->name});
                cy += 34.f;
            }

            // VRR toggle
            cy = drawToggleRow(*sb.body, r, cy, w, "可变刷新率 (VRR)",
                               cur->vrrSupported ? "减少画面撕裂与卡顿" : "当前显示器硬件不支持", cur->vrrEnabled,
                               {HitAction::OutputVrrToggle, cur->name, {}, cur->vrrEnabled ? 0 : 1}, cur->vrrSupported);

            // Output power toggle (disabled if only 1 enabled output)
            int enabledCount = 0;
            for (const auto &o : snap.outputs)
                if (o.enabled)
                    ++enabledCount;
            const bool canTogglePower = !cur->enabled || enabledCount > 1;
            cy = drawToggleRow(*sb.body, r, cy, w, "启用该显示器",
                               canTogglePower ? "关闭后可在 10 秒内自动恢复" : "唯一的活动显示器不可关闭",
                               cur->enabled, {HitAction::OutputPowerToggle, cur->name, {}, cur->enabled ? 0 : 1},
                               canTogglePower);
        }

        auto prune = [&](float cutY) {
            erase_if(hits, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? cy - 2.f : 0.f, viewH, prune, originX, originY);
    }

    float buildInputSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                            const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        const bool match = !filtering || matchFolded(foldedQ, "输入 键盘 触控板 鼠标 光标 速度 自然滚动 重复率 cursor input touchpad mouse");
        shell.setSectionSearchMatched(pageIdx, "input", match);
        if (filtering && !match)
            return y;

        auto sb = shell.beginSection(parent, r, y, "input", "输入与光标", "icons/keyboard.svg",
                                     snap.input.cursorTheme, nullopt, false, true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;
        const auto &in = snap.input;

        shell.drawLine(*sb.body, r, "键盘与焦点", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 20.f;
        cy = drawStepperRow(*sb.body, r, cy, w, "按键重复延迟", to_string(in.repeatDelay) + " ms",
                            {HitAction::InputStep, "repeatDelay", {}, max(100, in.repeatDelay - 25)},
                            {HitAction::InputStep, "repeatDelay", {}, min(1000, in.repeatDelay + 25)});
        cy = drawStepperRow(*sb.body, r, cy, w, "按键重复速率", to_string(in.repeatRate) + " /s",
                            {HitAction::InputStep, "repeatRate", {}, max(10, in.repeatRate - 5)},
                            {HitAction::InputStep, "repeatRate", {}, min(100, in.repeatRate + 5)});
        cy = drawToggleRow(*sb.body, r, cy, w, "启动时开启 NumLock", "", in.numlock,
                           {HitAction::InputToggle, "numlock"});
        cy = drawToggleRow(*sb.body, r, cy, w, "鼠标悬停聚焦窗口", "focus-follows-mouse", in.focusFollowsMouse,
                           {HitAction::InputToggle, "focusFollowsMouse"});

        cy += 4.f;
        shell.drawLine(*sb.body, r, "触控板", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 20.f;
        cy = drawToggleRow(*sb.body, r, cy, w, "轻点点击 (Tap)", "", in.touchpadTap,
                           {HitAction::InputToggle, "touchpadTap"});
        cy = drawToggleRow(*sb.body, r, cy, w, "触控板自然滚动", "", in.touchpadNaturalScroll,
                           {HitAction::InputToggle, "touchpadNaturalScroll"});
        cy = drawToggleRow(*sb.body, r, cy, w, "打字时禁用触控板 (DWT)", "", in.touchpadDwt,
                           {HitAction::InputToggle, "touchpadDwt"});
        cy = drawStepperRow(*sb.body, r, cy, w, "触控板灵敏度", fmtDouble(in.touchpadAccelSpeed),
                            {HitAction::InputStep, "touchpadAccel", {}, 0, max(-1.0, in.touchpadAccelSpeed - 0.1)},
                            {HitAction::InputStep, "touchpadAccel", {}, 0, min(1.0, in.touchpadAccelSpeed + 0.1)});
        {
            const float cw = (w - 6.f) * 0.5f;
            drawChip(*sb.body, r, 0.f, cy, cw, 28.f, "自适应加速 (Adaptive)", in.touchpadAccelProfile != "flat",
                     {HitAction::InputAccelProfile, "touchpad", "adaptive"});
            drawChip(*sb.body, r, cw + 6.f, cy, cw, 28.f, "线性无加速 (Flat)", in.touchpadAccelProfile == "flat",
                     {HitAction::InputAccelProfile, "touchpad", "flat"});
            cy += 34.f;
        }

        cy += 4.f;
        shell.drawLine(*sb.body, r, "鼠标", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 20.f;
        cy = drawToggleRow(*sb.body, r, cy, w, "鼠标自然滚动", "", in.mouseNaturalScroll,
                           {HitAction::InputToggle, "mouseNaturalScroll"});
        cy = drawStepperRow(*sb.body, r, cy, w, "鼠标灵敏度", fmtDouble(in.mouseAccelSpeed),
                            {HitAction::InputStep, "mouseAccel", {}, 0, max(-1.0, in.mouseAccelSpeed - 0.1)},
                            {HitAction::InputStep, "mouseAccel", {}, 0, min(1.0, in.mouseAccelSpeed + 0.1)});
        {
            const float cw = (w - 6.f) * 0.5f;
            drawChip(*sb.body, r, 0.f, cy, cw, 28.f, "自适应加速 (Adaptive)", in.mouseAccelProfile != "flat",
                     {HitAction::InputAccelProfile, "mouse", "adaptive"});
            drawChip(*sb.body, r, cw + 6.f, cy, cw, 28.f, "线性无加速 (Flat)", in.mouseAccelProfile == "flat",
                     {HitAction::InputAccelProfile, "mouse", "flat"});
            cy += 34.f;
        }

        cy += 4.f;
        shell.drawLine(*sb.body, r, "光标主题与大小", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 20.f;
        {
            const HitAction toggleCur{HitAction::CursorThemeToggle};
            const bool isHov = hoveredAction && *hoveredAction == toggleCur;
            auto *card = box(*sb.body, isHov ? col.actionHover : col.cardBg, 6.f);
            place(*card, 0.f, cy, w, 40.f);
            shell.drawLine(*sb.body, r, "光标主题", 12.f, cy + 20.f, 80.f, 12.5f, FontWeight::Normal, false);
            shell.drawMonoLine(*sb.body, r, in.cursorTheme, 96.f, cy + 20.f, w - 146.f, 11.f, FontWeight::Normal, true);
            shell.drawLine(*sb.body, r, cursorPickerOpen ? "收起" : "选择", w - 42.f, cy + 20.f, 36.f, 11.f,
                           FontWeight::SemiBold, false, col.accent);
            addHit({0.f, cy, w, 40.f}, toggleCur, card, col.cardBg, col.actionHover);
            cy += 46.f;

            if (cursorPickerOpen) {
                for (const auto &theme : in.availableCursorThemes) {
                    drawChip(*sb.body, r, 0.f, cy, w, 28.f, theme, theme == in.cursorTheme,
                             {HitAction::CursorThemePick, theme});
                    cy += 32.f;
                }
                cy += 2.f;
            }
        }
        {
            static constexpr array<int, 4> kSizes = {20, 24, 32, 48};
            const float gap = 6.f;
            const float cw = (w - gap * 3.f) / 4.f;
            for (size_t i = 0; i < kSizes.size(); ++i) {
                drawChip(*sb.body, r, float(i) * (cw + gap), cy, cw, 28.f, to_string(kSizes[i]) + " px",
                         in.cursorSize == kSizes[i], {HitAction::CursorSizeSet, {}, {}, kSizes[i]});
            }
            cy += 34.f;
        }

        auto prune = [&](float cutY) {
            erase_if(hits, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? cy - 2.f : 0.f, viewH, prune, originX, originY);
    }

    float buildLayoutSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                             const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        const bool match = !filtering || matchFolded(foldedQ, "布局 间隙 焦点环 边框 居中 layout gaps focus-ring border");
        shell.setSectionSearchMatched(pageIdx, "layout", match);
        if (filtering && !match)
            return y;

        auto sb = shell.beginSection(parent, r, y, "layout", "Niri 布局", "icons/layout.svg",
                                     "间隙 " + to_string(snap.layout.gaps) + "px", nullopt, false, true, originX,
                                     originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;
        const auto &lay = snap.layout;

        cy = drawStepperRow(*sb.body, r, cy, w, "窗口间隙 (gaps)", to_string(lay.gaps) + " px",
                            {HitAction::LayoutStep, "gaps", {}, max(0, lay.gaps - 2)},
                            {HitAction::LayoutStep, "gaps", {}, min(48, lay.gaps + 2)});

        shell.drawLine(*sb.body, r, "居中聚焦列 (center-focused-column)", 4.f, cy + 8.f, w - 8.f, 11.f,
                       FontWeight::SemiBold, true);
        cy += 20.f;
        {
            static constexpr array<const char *, 3> kModes = {"never", "on-overflow", "always"};
            const float gap = 6.f;
            const float cw = (w - gap * 2.f) / 3.f;
            for (size_t i = 0; i < kModes.size(); ++i) {
                drawChip(*sb.body, r, float(i) * (cw + gap), cy, cw, 28.f, centerModeLabel(kModes[i]),
                         lay.centerFocusedColumn == kModes[i], {HitAction::LayoutCenterSet, kModes[i]});
            }
            cy += 36.f;
        }

        cy = drawToggleRow(*sb.body, r, cy, w, "焦点环 (focus-ring)", "高亮当前活动窗口外框", lay.focusRingEnabled,
                           {HitAction::LayoutToggle, "focusRing"});
        if (lay.focusRingEnabled) {
            cy = drawStepperRow(*sb.body, r, cy, w, "焦点环宽度", to_string(lay.focusRingWidth) + " px",
                                {HitAction::LayoutStep, "focusRingWidth", {}, max(1, lay.focusRingWidth - 1)},
                                {HitAction::LayoutStep, "focusRingWidth", {}, min(12, lay.focusRingWidth + 1)});
        }

        cy = drawToggleRow(*sb.body, r, cy, w, "常驻边框 (border)", "所有窗口保持可见边框", lay.borderEnabled,
                           {HitAction::LayoutToggle, "border"});
        if (lay.borderEnabled) {
            cy = drawStepperRow(*sb.body, r, cy, w, "边框宽度", to_string(lay.borderWidth) + " px",
                                {HitAction::LayoutStep, "borderWidth", {}, max(1, lay.borderWidth - 1)},
                                {HitAction::LayoutStep, "borderWidth", {}, min(12, lay.borderWidth + 1)});
        }

        auto prune = [&](float cutY) {
            erase_if(hits, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? cy - 2.f : 0.f, viewH, prune, originX, originY);
    }

    float buildShortcutsSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                                const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        vector<const NiriShortcutRow *> visible;
        for (const auto &sc : snap.shortcuts) {
            if (conflictsOnly && !sc.conflict)
                continue;
            if (!filtering || matchFolded(foldedQ, "快捷键 校验 binds validate niri") ||
                matchFolded(foldedQ, sc.sequence) || matchFolded(foldedQ, sc.title) ||
                matchFolded(foldedQ, sc.detail) || matchFolded(foldedQ, sc.source)) {
                visible.push_back(&sc);
            }
        }
        const bool anyMatch = !filtering || matchFolded(foldedQ, "快捷键 校验 binds validate niri") || !visible.empty();
        shell.setSectionSearchMatched(pageIdx, "shortcuts", anyMatch);
        if (filtering && !anyMatch)
            return y;

        string summary = snap.niriConfigValid ? (to_string(snap.shortcuts.size()) + " 项") : "配置有误";
        optional<Color> sumCol = snap.niriConfigValid ? nullopt : optional<Color>(col.errorCol);
        auto sb = shell.beginSection(parent, r, y, "shortcuts", "快捷键与校验", "icons/niri.svg", summary, sumCol,
                                     false, true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        // Niri validate status card
        {
            const Color accentC = snap.niriConfigValid ? col.greenCol : col.errorCol;
            const float cardH = snap.niriConfigValid ? 72.f : 96.f;
            auto *card = box(*sb.body, col.cardBg, 6.f);
            place(*card, 0.f, cy, w, cardH);
            auto *bar = box(*sb.body, accentC, 2.f);
            place(*bar, 0.f, cy, 4.f, cardH);

            shell.drawLine(*sb.body, r, snap.niriConfigValid ? "Niri 配置校验通过" : "Niri 配置存在错误", 12.f,
                           cy + 15.f, w - 24.f, 12.5f, FontWeight::SemiBold, false, accentC);
            shell.drawMonoLine(*sb.body, r, snap.niriValidateOutput, 12.f, cy + 32.f, w - 24.f, 9.5f,
                               FontWeight::Normal, true);

            const float bw = (w - 28.f) * 0.5f;
            const float by = cy + cardH - 32.f;
            drawCardButton(*sb.body, r, 12.f, by, bw, 24.f, "重新校验", {HitAction::NiriValidate});
            drawCardButton(*sb.body, r, 16.f + bw, by, bw, 24.f, "重载配置", {HitAction::NiriReload});
            cy += cardH + 8.f;
        }

        // Conflict filter bar
        if (snap.shortcutConflictCount > 0) {
            drawChip(*sb.body, r, 0.f, cy, w, 28.f,
                     "发现 " + to_string(snap.shortcutConflictCount) + " 条重复绑定 · " +
                         (conflictsOnly ? "显示全部" : "仅看冲突"),
                     conflictsOnly, {HitAction::ShortcutsConflictFilter});
            cy += 34.f;
        }

        const size_t limit = (filtering || showAllShortcuts) ? visible.size() : min<size_t>(visible.size(), 30);
        for (size_t i = 0; i < limit; ++i) {
            const auto &sc = *visible[i];
            const float rowH = 44.f;
            auto *card = box(*sb.body, col.cardBg, 6.f);
            place(*card, 0.f, cy, w, rowH);
            if (sc.conflict) {
                auto *mark = box(*sb.body, col.amberCol, 2.f);
                place(*mark, 0.f, cy, 3.f, rowH);
            }
            shell.drawLine(*sb.body, r, sc.title, 12.f, cy + 15.f, w - 132.f, 12.f, FontWeight::Normal, false);
            shell.drawMonoLine(*sb.body, r, sc.source + (sc.conflict ? " · 冲突" : ""), 12.f, cy + 31.f, w - 132.f,
                               9.5f, FontWeight::Normal, !sc.conflict,
                               sc.conflict ? optional<Color>(col.amberCol) : nullopt);

            const float pillW = 108.f;
            auto *pill = box(*sb.body, sc.conflict ? withAlpha(col.amberCol, 0.2f) : col.actionBg, 5.f);
            place(*pill, w - pillW - 10.f, cy + 9.f, pillW, 26.f);
            auto *pl = label(*sb.body, sc.sequence, 10.f, sc.conflict ? col.amberCol : col.inkColor,
                             FontWeight::SemiBold);
            pl->setMaxWidth(pillW - 8.f);
            alignText(r, *pl, w - pillW * 0.5f - 10.f, cy + 22.f, true);
            cy += rowH + 5.f;
        }

        if (!filtering && !showAllShortcuts && visible.size() > limit) {
            drawCardButton(*sb.body, r, 0.f, cy, w, 30.f,
                           "展开全部快捷键（共 " + to_string(visible.size()) + " 条）",
                           {HitAction::ShortcutsShowAll});
            cy += 36.f;
        }

        auto prune = [&](float cutY) {
            erase_if(hits, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? cy - 2.f : 0.f, viewH, prune, originX, originY);
    }

    float build(Node &body, Renderer &r, float viewH, string_view foldedQ) {
        hits.clear();
        col = shell.colors();

        auto *s = svc();
        if (!s) {
            shell.drawLine(body, r, "系统控制服务未初始化", 20.f, 40.f, kContentW - 40.f, 13.f, FontWeight::Normal,
                           true);
            return viewH;
        }

        const auto &snap = s->snapshot();
        float y = 0.f;

        // Status feedback banner at top of page
        if (!snap.lastStatus.empty()) {
            const float bh = 32.f;
            const Color c = snap.lastError ? col.errorCol : col.accent;
            auto *banner = box(body, withAlpha(c, 0.14f), 6.f);
            place(*banner, kSectionX, y, kSectionW, bh);
            auto *bar = box(body, c, 2.f);
            place(*bar, kSectionX, y, 3.f, bh);
            shell.drawLine(body, r, snap.lastStatus, kSectionX + 12.f, y + bh * 0.5f, kSectionW - 24.f, 11.5f,
                           FontWeight::Normal, false, c);
            y += bh + 8.f;
        }

        const auto &order = shell.sectionOrder(pageIdx);
        for (const auto &secKey : order) {
            if (secKey == "portals")
                y = buildPortalsSection(body, r, y, viewH, foldedQ, snap);
            else if (secKey == "displays")
                y = buildDisplaysSection(body, r, y, viewH, foldedQ, snap);
            else if (secKey == "input")
                y = buildInputSection(body, r, y, viewH, foldedQ, snap);
            else if (secKey == "layout")
                y = buildLayoutSection(body, r, y, viewH, foldedQ, snap);
            else if (secKey == "shortcuts")
                y = buildShortcutsSection(body, r, y, viewH, foldedQ, snap);
        }

        return max(y, 0.f);
    }

    void invokeAction(const HitAction &a) {
        auto *s = svc();
        if (!s)
            return;
        const auto &snap = s->snapshot();

        switch (a.kind) {
        case HitAction::PortalExpand:
            expandedPortalIface = (expandedPortalIface == a.key) ? string{} : a.key;
            shell.markDirty();
            break;
        case HitAction::PortalSelect:
            expandedPortalIface.clear();
            s->setPortalRoute(a.key, a.extra, true);
            break;
        case HitAction::PortalRestoreBackup:
            s->restorePortalBackup();
            break;
        case HitAction::ServiceRestart:
            s->restartService(a.key);
            break;
        case HitAction::ServiceUnmask:
            s->unmaskService(a.key);
            break;
        case HitAction::OutputSelect:
            selectedOutput = a.key;
            modePickerOpen = false;
            shell.markDirty();
            break;
        case HitAction::OutputModeToggle:
            modePickerOpen = !modePickerOpen;
            shell.markDirty();
            break;
        case HitAction::OutputModePick:
            modePickerOpen = false;
            s->applyOutputMode(a.key, a.intVal);
            break;
        case HitAction::OutputScaleSet:
        case HitAction::OutputScaleStep:
            s->applyOutputScale(a.key, a.dblVal);
            break;
        case HitAction::OutputTransformSet:
            s->applyOutputTransform(a.key, a.extra);
            break;
        case HitAction::OutputPosStep: {
            for (const auto &o : snap.outputs) {
                if (o.name == a.key) {
                    int nx = (a.extra == "x") ? a.intVal : o.logicalX;
                    int ny = (a.extra == "y") ? a.intVal : o.logicalY;
                    s->applyOutputPosition(a.key, nx, ny);
                    break;
                }
            }
            break;
        }
        case HitAction::OutputPosReset:
            s->applyOutputPosition(a.key, 0, 0);
            break;
        case HitAction::OutputVrrToggle:
            s->applyOutputVrr(a.key, a.intVal != 0);
            break;
        case HitAction::OutputPowerToggle:
            s->applyOutputPower(a.key, a.intVal != 0);
            break;
        case HitAction::DisplayConfirm:
            s->confirmDisplayChange();
            break;
        case HitAction::DisplayRevert:
            s->revertDisplayChange();
            break;
        case HitAction::InputStep: {
            auto next = snap.input;
            if (a.key == "repeatDelay")
                next.repeatDelay = a.intVal;
            else if (a.key == "repeatRate")
                next.repeatRate = a.intVal;
            else if (a.key == "touchpadAccel")
                next.touchpadAccelSpeed = round(a.dblVal * 10.0) / 10.0;
            else if (a.key == "mouseAccel")
                next.mouseAccelSpeed = round(a.dblVal * 10.0) / 10.0;
            s->updateInput(next);
            break;
        }
        case HitAction::InputToggle: {
            auto next = snap.input;
            if (a.key == "numlock")
                next.numlock = !next.numlock;
            else if (a.key == "focusFollowsMouse")
                next.focusFollowsMouse = !next.focusFollowsMouse;
            else if (a.key == "touchpadTap")
                next.touchpadTap = !next.touchpadTap;
            else if (a.key == "touchpadNaturalScroll")
                next.touchpadNaturalScroll = !next.touchpadNaturalScroll;
            else if (a.key == "touchpadDwt")
                next.touchpadDwt = !next.touchpadDwt;
            else if (a.key == "mouseNaturalScroll")
                next.mouseNaturalScroll = !next.mouseNaturalScroll;
            s->updateInput(next);
            break;
        }
        case HitAction::InputAccelProfile: {
            auto next = snap.input;
            if (a.key == "touchpad")
                next.touchpadAccelProfile = a.extra;
            else if (a.key == "mouse")
                next.mouseAccelProfile = a.extra;
            s->updateInput(next);
            break;
        }
        case HitAction::CursorThemeToggle:
            cursorPickerOpen = !cursorPickerOpen;
            shell.markDirty();
            break;
        case HitAction::CursorThemePick: {
            cursorPickerOpen = false;
            auto next = snap.input;
            next.cursorTheme = a.key;
            s->updateInput(next);
            break;
        }
        case HitAction::CursorSizeSet: {
            auto next = snap.input;
            next.cursorSize = a.intVal;
            s->updateInput(next);
            break;
        }
        case HitAction::LayoutStep: {
            auto next = snap.layout;
            if (a.key == "gaps")
                next.gaps = a.intVal;
            else if (a.key == "focusRingWidth")
                next.focusRingWidth = a.intVal;
            else if (a.key == "borderWidth")
                next.borderWidth = a.intVal;
            s->updateLayout(next);
            break;
        }
        case HitAction::LayoutToggle: {
            auto next = snap.layout;
            if (a.key == "focusRing")
                next.focusRingEnabled = !next.focusRingEnabled;
            else if (a.key == "border")
                next.borderEnabled = !next.borderEnabled;
            s->updateLayout(next);
            break;
        }
        case HitAction::LayoutCenterSet: {
            auto next = snap.layout;
            next.centerFocusedColumn = a.key;
            s->updateLayout(next);
            break;
        }
        case HitAction::NiriValidate:
            s->validateNiriConfig();
            break;
        case HitAction::NiriReload:
            s->reloadNiriConfig();
            break;
        case HitAction::ShortcutsConflictFilter:
            conflictsOnly = !conflictsOnly;
            shell.markDirty();
            break;
        case HitAction::ShortcutsShowAll:
            showAllShortcuts = true;
            shell.markDirty();
            break;
        case HitAction::None:
            break;
        }
    }
};

SystemPage::SystemPage(SidebarShell &shell, Controls &controls, int pageIndex)
    : d(make_unique<Impl>(shell, controls, pageIndex)) {}

SystemPage::~SystemPage() = default;

vector<SubSectionDef> SystemPage::defaultSubSections() const {
    return {
        {"portals", "Portal 与服务", "icons/globe.svg"},
        {"displays", "显示器", "icons/desktop.svg"},
        {"input", "输入与光标", "icons/keyboard.svg"},
        {"layout", "Niri 布局", "icons/layout.svg"},
        {"shortcuts", "快捷键与校验", "icons/niri.svg"},
    };
}

string SystemPage::badge() const {
    auto *s = d->svc();
    if (!s)
        return {};
    const auto &snap = s->snapshot();
    if (snap.pendingDisplayConfirm)
        return to_string(snap.pendingSecondsLeft) + "s";
    if (!snap.niriConfigValid)
        return "!";
    return {};
}

vector<BottomAction> SystemPage::bottomActions() const {
    return {
        {"refresh", "icons/reboot.svg", "刷新状态", false, false,
         [this] {
             if (auto *s = d->svc())
                 s->refresh();
         }},
        {"validate", "icons/check.svg", "校验 Niri", false, false,
         [this] {
             if (auto *s = d->svc())
                 s->validateNiriConfig();
         }},
    };
}

float SystemPage::build(Node &body, Renderer &r, float viewH, string_view foldedQuery) {
    return d->build(body, r, viewH, foldedQuery);
}

void SystemPage::onOpen() {
    if (auto *s = d->svc())
        s->refresh();
}

void SystemPage::onClose() {
    d->hoveredAction.reset();
    d->pressedAction.reset();
}

void SystemPage::onLookChanged(const SidebarColors &colors) {
    d->col = colors;
}

void SystemPage::onDataChanged() {
    d->shell.markDirty();
}

vector<SearchHit> SystemPage::searchHits(string_view foldedQuery) const {
    vector<SearchHit> out;
    auto *s = d->svc();
    if (!s || foldedQuery.empty())
        return out;
    const auto &snap = s->snapshot();

    for (const auto &rt : snap.portalRoutes) {
        if (matchFolded(foldedQuery, rt.label) || matchFolded(foldedQuery, rt.interfaceKey) ||
            matchFolded(foldedQuery, rt.currentChain)) {
            out.push_back({.pageIdx = d->pageIdx,
                           .sectionKey = "portals",
                           .itemKey = rt.interfaceKey,
                           .title = rt.label,
                           .subtitle = rt.currentChain.empty() ? "跟随默认" : rt.currentChain,
                           .iconRel = "icons/globe.svg"});
        }
    }
    for (const auto &u : snap.services) {
        if (matchFolded(foldedQuery, u.label) || matchFolded(foldedQuery, u.unit)) {
            out.push_back({.pageIdx = d->pageIdx,
                           .sectionKey = "portals",
                           .itemKey = u.unit,
                           .title = u.label,
                           .subtitle = u.activeState,
                           .iconRel = "icons/globe.svg"});
        }
    }
    for (const auto &o : snap.outputs) {
        if (matchFolded(foldedQuery, o.name) || matchFolded(foldedQuery, "显示器 分辨率 缩放 旋转 vrr")) {
            out.push_back({.pageIdx = d->pageIdx,
                           .sectionKey = "displays",
                           .itemKey = o.name,
                           .title = "显示器 " + o.name,
                           .subtitle = to_string(o.logicalW) + "×" + to_string(o.logicalH) + " · " +
                                       fmtDouble(o.scale) + "x",
                           .iconRel = "icons/desktop.svg"});
        }
    }
    if (matchFolded(foldedQuery, "触控板 鼠标 键盘 光标 自然滚动 repeat touchpad mouse cursor")) {
        out.push_back({.pageIdx = d->pageIdx,
                       .sectionKey = "input",
                       .itemKey = "input",
                       .title = "输入与光标设置",
                       .subtitle = snap.input.cursorTheme,
                       .iconRel = "icons/keyboard.svg"});
    }
    if (matchFolded(foldedQuery, "布局 间隙 焦点环 边框 gaps focus-ring border")) {
        out.push_back({.pageIdx = d->pageIdx,
                       .sectionKey = "layout",
                       .itemKey = "layout",
                       .title = "Niri 布局设置",
                       .subtitle = "间隙 " + to_string(snap.layout.gaps) + "px",
                       .iconRel = "icons/layout.svg"});
    }
    int scAdded = 0;
    for (const auto &sc : snap.shortcuts) {
        if (scAdded >= 8)
            break;
        if (matchFolded(foldedQuery, sc.sequence) || matchFolded(foldedQuery, sc.title) ||
            matchFolded(foldedQuery, sc.detail)) {
            out.push_back({.pageIdx = d->pageIdx,
                           .sectionKey = "shortcuts",
                           .itemKey = sc.sequence,
                           .title = sc.title,
                           .subtitle = sc.sequence,
                           .iconRel = "icons/niri.svg"});
            ++scAdded;
        }
    }
    return out;
}

void SystemPage::focusSection(string_view sectionKey) {
    d->shell.ensureSectionExpanded(d->pageIdx, sectionKey, true);
    d->shell.scrollToSection(sectionKey, true);
}

bool SystemPage::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) {
    using P = PointerEvent::Type;
    const float lx = e.sx - contentX;
    const float ly = e.sy - topChromeH + d->shell.scrollY();
    const bool inView = (lx >= 0.f && lx <= kContentW && e.sy >= topChromeH && e.sy <= topChromeH + viewH);

    auto hitAt = [&]() -> const HitRegion * {
        if (!inView)
            return nullptr;
        for (auto it = d->hits.rbegin(); it != d->hits.rend(); ++it) {
            if (it->rect.contains(lx, ly))
                return &(*it);
        }
        return nullptr;
    };

    if (e.type == P::Motion || e.type == P::Enter) {
        const auto *h = hitAt();
        optional<HitAction> nextHov = h ? optional<HitAction>(h->action) : nullopt;
        if (nextHov != d->hoveredAction) {
            d->hoveredAction = nextHov;
            for (auto &hr : d->hits) {
                if (hr.hover) {
                    const bool active = (d->hoveredAction && *d->hoveredAction == hr.action);
                    hr.hover->setFill(active ? hr.hoverColor : hr.baseColor);
                }
            }
        }
        return h != nullptr;
    }

    if (e.type == P::Button && e.button == BTN_LEFT) {
        const auto *h = hitAt();
        if (e.pressed) {
            d->pressedAction = h ? optional<HitAction>(h->action) : nullopt;
            return h != nullptr;
        }
        const bool match = (h && d->pressedAction && *d->pressedAction == h->action);
        d->pressedAction.reset();
        if (match) {
            d->invokeAction(h->action);
            return true;
        }
    }
    return false;
}

bool SystemPage::handleKey(const KeyboardEvent &) {
    return false;
}

void SystemPage::onPointerLeave() {
    d->hoveredAction.reset();
    d->pressedAction.reset();
    for (auto &hr : d->hits) {
        if (hr.hover)
            hr.hover->setFill(hr.baseColor);
    }
}

} // namespace sidebar
