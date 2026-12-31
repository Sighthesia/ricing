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

bool matchFolded(string_view q, string_view text) {
    if (q.empty())
        return true;
    return fold(string(text)).contains(q);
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
    Node *overlay = nullptr;
    float radius = 0.f;
    Tween level{};
    Pulse pulse{};
    Node *pressNode = nullptr;
    Tween pressT{};
    ui_controls::SwitchHandles toggleSw{};
    float toggleX = 0.f, toggleY = 0.f;
    bool toggleChecked = false;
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
    string pendingFocusSection;

    // Animated immediate-mode regions (mirrors RightSidebar::Impl::SRegion)
    vector<HitRegion> regions;
    vector<HitRegion> previousRegions;
    optional<HitAction> pressed;
    optional<HitAction> flash;
    long long flashStart = 0;
    float px = -1.f, py = -1.f;
    float originX = 0.f;
    float originY = 0.f;
    float buildOriginY = 0.f;

    Impl(SidebarShell &s, Controls &c, int idx) : shell(s), controls(c), pageIdx(idx) {
        col = shell.colors();
    }

    SystemControlService *svc() const { return controls.systemControl; }

    string monoFamily() const {
        return controls.config.monoFontFamily.empty() ? string("monospace") : controls.config.monoFontFamily;
    }

    void addAction(Node &n, SRect localRect, HitAction action, float radius, optional<Color> hoverColor = nullopt,
                   Node *pressTarget = nullptr) {
        auto *hover = box(n, hoverColor.value_or(col.actionHover), radius);
        place(*hover, localRect.x, localRect.y, localRect.w, localRect.h);
        hover->setOpacity(0.f);
        hover->setZIndex(4);
        hover->setHitTestVisible(false);
        SRect world{originX + localRect.x, originY + localRect.y, localRect.w, localRect.h};
        HitRegion reg{world, std::move(action), hover, &n, radius};
        reg.pressNode = pressTarget;
        reg.pressT.jump(1.f);
        regions.push_back(std::move(reg));
    }

    void drawActionBtn(Node &parent, Renderer &r, float x, float y, float w, string_view text, string_view icon,
                       HitAction action, bool primary = false, bool enabled = true, bool busy = false,
                       bool danger = false, bool selected = false) {
        auto built = ui_controls::buildActionButton(parent, r, x, y, w, text, icon, col.look, primary, enabled, busy,
                                                    danger, selected, true);
        if (built.spinner)
            shell.registerSpinner(built.spinner);
        if (enabled && !busy) {
            const float sx = originX, sy = originY;
            originX += x;
            originY += y;
            addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(action), built.radius, built.hoverColor,
                      built.row);
            originX = sx;
            originY = sy;
        }
    }

    void drawCompactBtn(Node &parent, Renderer &r, float x, float y, float w, float h, string_view text,
                        HitAction action, bool primary = false, bool enabled = true, bool mono = false) {
        const Color base = primary ? col.accent : inlineActionSurface(col.look);
        const Color fg = primary ? col.look.onPrimary : (enabled ? col.inkColor : col.secondary);
        auto *row = child<Node>(parent);
        place(*row, x, y, w, h);
        row->setTransformOrigin(w * 0.5f, h * 0.5f);
        if (!enabled)
            row->setOpacity(kDisabledButtonOpacity);
        place(*box(*row, base, choiceRadius), 0.f, 0.f, w, h);
        auto *lbl = label(*row, text, 11.f, fg, FontWeight::Bold);
        if (mono)
            lbl->setFontFamily(monoFamily());
        lbl->setMaxWidth(max(8.f, w - 8.f));
        alignText(r, *lbl, w * 0.5f, h * 0.5f, true);
        if (enabled) {
            const float sx = originX, sy = originY;
            originX += x;
            originY += y;
            addAction(*row, {0.f, 0.f, w, h}, std::move(action), choiceRadius,
                      primary ? col.primaryHover : col.actionHover, row);
            originX = sx;
            originY = sy;
        }
    }

    void drawPillChoice(Node &parent, Renderer &r, float x, float y, float w, float h, string_view text, bool active,
                        HitAction action, bool mono = false) {
        const Color base = active ? col.accent : col.actionBg;
        const Color fg = active ? col.look.onPrimary : col.inkColor;
        auto *row = child<Node>(parent);
        place(*row, x, y, w, h);
        row->setTransformOrigin(w * 0.5f, h * 0.5f);
        place(*box(*row, base, choiceRadius), 0.f, 0.f, w, h);
        auto *lbl = label(*row, text, 11.f, fg, active ? FontWeight::Bold : FontWeight::SemiBold);
        if (mono)
            lbl->setFontFamily(monoFamily());
        lbl->setMaxWidth(max(8.f, w - 8.f));
        alignText(r, *lbl, w * 0.5f, h * 0.5f, true);
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*row, {0.f, 0.f, w, h}, std::move(action), choiceRadius,
                  active ? col.primaryHover : col.actionHover, row);
        originX = sx;
        originY = sy;
    }

    float drawToggleRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view subtitle,
                        bool checked, HitAction action, bool enabled = true) {
        auto built =
            ui_controls::buildToggleCard(parent, r, 0.f, y, w, title, subtitle, checked, col.look, enabled, false);
        if (enabled) {
            const float sy = originY;
            originY += y;
            addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(action), built.radius, col.actionHover,
                      built.row);
            originY = sy;
            auto &reg = regions.back();
            reg.toggleSw = built.sw;
            reg.toggleX = w - 12.f - ui_controls::kSwitchTrackW;
            reg.toggleY = round((built.height - ui_controls::kSwitchTrackH) * 0.5f);
            reg.toggleChecked = checked;
        }
        return y + built.height + 6.f;
    }

    float drawSelectableRow(Node &parent, Renderer &r, float y, float w, string_view labelTxt, string_view stateTxt,
                            bool selected, HitAction action, bool mono = false) {
        auto built = ui_controls::buildSelectableRow(parent, r, 0.f, y, w, labelTxt, stateTxt, selected, col.look,
                                                     nullopt, false);
        if (mono) {
            for (const auto &ch : built.row->children()) {
                if (auto *lbl = dynamic_cast<Label *>(ch.get()))
                    lbl->setFontFamily(monoFamily());
            }
        }
        const float sy = originY;
        originY += y;
        addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(action), built.radius, col.actionHover, built.row);
        originY = sy;
        return y + built.height + 4.f;
    }

    float drawStepperRow(Node &parent, Renderer &r, float y, float w, string_view title, string_view valueText,
                         HitAction minusAct, HitAction plusAct) {
        constexpr float h = 44.f;
        place(*box(parent, col.cardBg, cardRadius), 0.f, y, w, h);
        shell.drawLine(parent, r, title, 12.f, y + h * 0.5f, w - 156.f, 13.f, FontWeight::Normal, false);

        constexpr float btnW = 28.f, btnH = 28.f;
        const float btnY = y + round((h - btnH) * 0.5f);
        const float plusX = w - btnW - 10.f;
        const float minusX = plusX - btnW - 64.f;

        drawCompactBtn(parent, r, minusX, btnY, btnW, btnH, "−", std::move(minusAct));
        auto *valLbl = label(parent, valueText, 12.f, col.inkColor, FontWeight::SemiBold);
        valLbl->setFontFamily(monoFamily());
        valLbl->setMaxWidth(58.f);
        alignText(r, *valLbl, minusX + btnW + 32.f, y + h * 0.5f, true);
        drawCompactBtn(parent, r, plusX, btnY, btnW, btnH, "+", std::move(plusAct));
        return y + h + 6.f;
    }

    float drawDisclosureCard(Node &parent, Renderer &r, float y, float w, string_view title, string_view subtitle,
                             string_view badgeTxt, bool expanded, HitAction action, bool subtitleMono = true) {
        constexpr float h = 48.f;
        auto *row = child<Node>(parent);
        place(*row, 0.f, y, w, h);
        row->setTransformOrigin(w * 0.5f, h * 0.5f);
        place(*box(*row, col.cardBg, cardRadius), 0.f, 0.f, w, h);

        float rightEdge = w - 12.f;
        auto *arrow = child<Node>(*row);
        place(*arrow, rightEdge - 14.f, round((h - 14.f) * 0.5f), 14.f, 14.f);
        arrow->setTransformOrigin(7.f, 7.f);
        arrow->setRotation(expanded ? 0.f : -1.5707963f);
        svg(*arrow, r, "chevron-down.svg", 14.f, expanded ? col.accent : col.secondary)->setPosition(0.f, 0.f);
        rightEdge -= 22.f;

        if (!badgeTxt.empty()) {
            auto *pl = label(*row, badgeTxt, 11.f, expanded ? col.inkColor : col.secondary, FontWeight::SemiBold);
            pl->setMaxWidth(104.f);
            pl->measure(r);
            const float pillW = clamp(pl->width() + 16.f, 52.f, 116.f);
            const float pillX = rightEdge - pillW;
            auto *pill = box(*row, expanded ? col.selectedFill : col.look.track, choiceRadius);
            place(*pill, pillX, round((h - 24.f) * 0.5f), pillW, 24.f);
            pl->setPosition(round(pillX + (pillW - pl->width()) * 0.5f), round((h - pl->height()) * 0.5f));
            pl->setZIndex(2);
            rightEdge = pillX - 8.f;
        }

        const float textMaxW = max(24.f, rightEdge - 12.f);
        shell.drawLine(*row, r, title, 12.f, 16.f, textMaxW, 13.f, FontWeight::Normal, false);
        if (subtitleMono)
            shell.drawMonoLine(*row, r, subtitle, 12.f, 33.f, textMaxW, 10.f, FontWeight::Normal, true);
        else
            shell.drawLine(*row, r, subtitle, 12.f, 33.f, textMaxW, 10.f, FontWeight::Normal, true);

        const float sy = originY;
        originY += y;
        addAction(*row, {0.f, 0.f, w, h}, std::move(action), cardRadius, col.actionHover, row);
        originY = sy;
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
        if (filtering)
            shell.setSectionSearchMatched(pageIdx, "portals", anyMatch);
        if (filtering && !anyMatch)
            return y;

        string summary = to_string(snap.portalBackends.size()) + " 后端";
        auto sb = shell.beginSection(parent, r, y, "portals", "Portal 与服务", "icons/globe.svg", summary, nullopt,
                                     true, true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        if (!snap.loaded) {
            shell.addSpinner(*sb.body, 8.f, 9.f, 14.f);
            shell.drawLine(*sb.body, r, "正在读取 Portal 与服务状态…", 30.f, 16.f, w - 38.f, 12.f, FontWeight::Normal,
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
                const string val = rt.currentChain.empty() ? "跟随默认" : rt.currentChain;
                const string iface = rt.interfaceKey == "default" ? "[preferred] default" : rt.interfaceKey;
                cy = drawDisclosureCard(*sb.body, r, cy, w, rt.label, iface, val, expanded,
                                        {HitAction::PortalExpand, rt.interfaceKey});

                if (expanded) {
                    const float chipGap = 6.f;
                    const int cols = 3;
                    const float chipW = (w - chipGap * float(cols - 1)) / float(cols);
                    const float chipH = 30.f;
                    int idx = 0;
                    for (const auto &cand : rt.candidates) {
                        const int colIdx = idx % cols;
                        const int rowIdx = idx / cols;
                        const float cx = float(colIdx) * (chipW + chipGap);
                        const float ccy = cy + float(rowIdx) * (chipH + 6.f);
                        const string labelTxt = cand.empty() ? "跟随默认" : cand;
                        const bool active = (cand == rt.currentChain);
                        drawPillChoice(*sb.body, r, cx, ccy, chipW, chipH, labelTxt, active,
                                       {HitAction::PortalSelect, rt.interfaceKey, cand});
                        ++idx;
                    }
                    const int rows = (idx + cols - 1) / cols;
                    cy += float(rows) * (chipH + 6.f) + 2.f;
                }
            }

            if (snap.portalBackupExists) {
                cy += 2.f;
                drawActionBtn(*sb.body, r, 0.f, cy, w, "恢复 Portal 上次备份并重启", "icons/undo.svg",
                              {HitAction::PortalRestoreBackup}, false, !snap.busy, snap.busy);
                cy += 42.f;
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
                constexpr float rowH = 48.f;
                place(*box(*sb.body, col.cardBg, cardRadius), 0.f, cy, w, rowH);

                const bool running = (u.activeState == "active");
                const Color dotC = u.masked ? col.amberCol : (running ? col.greenCol : col.secondary);
                place(*box(*sb.body, dotC, 4.f), 12.f, cy + 20.f, 8.f, 8.f);

                shell.drawLine(*sb.body, r, u.label, 28.f, cy + 16.f, w - 112.f, 13.f, FontWeight::Normal, false);
                const string sub = u.masked ? "已屏蔽 (masked)" : (running ? "运行中" : u.activeState);
                shell.drawMonoLine(*sb.body, r, sub + " · " + u.unit, 28.f, cy + 33.f, w - 112.f, 10.f,
                                   FontWeight::Normal, true);

                if (u.masked) {
                    drawCompactBtn(*sb.body, r, w - 76.f, cy + 10.f, 66.f, 28.f, "解除屏蔽",
                                   {HitAction::ServiceUnmask, u.unit}, false, !snap.busy);
                } else {
                    drawCompactBtn(*sb.body, r, w - 64.f, cy + 10.f, 54.f, 28.f, "重启",
                                   {HitAction::ServiceRestart, u.unit}, false, !snap.busy);
                }
                cy += rowH + 6.f;
            }
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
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
        if (filtering)
            shell.setSectionSearchMatched(pageIdx, "displays", anyMatch);
        if (filtering && !anyMatch)
            return y;

        const string summary = snap.outputs.empty() ? "未检测到" : (to_string(snap.outputs.size()) + " 台");
        auto sb = shell.beginSection(parent, r, y, "displays", "显示器", "icons/desktop.svg", summary, nullopt, true,
                                     true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        // 10-second anti-blackscreen confirmation banner
        if (snap.pendingDisplayConfirm) {
            constexpr float bh = 86.f;
            const Color banBg = blendColor(col.cardBg, col.amberCol, 0.14f);
            auto *banner = box(*sb.body, banBg, cardRadius);
            place(*banner, 0.f, cy, w, bh);
            place(*box(*sb.body, col.amberCol, 1.f), 0.f, cy + 8.f, 3.f, bh - 16.f);

            shell.drawLine(*sb.body, r,
                           "临时显示已生效（" + to_string(snap.pendingSecondsLeft) + " 秒后自动恢复）", 12.f,
                           cy + 16.f, w - 20.f, 12.f, FontWeight::SemiBold, false, col.amberCol);
            shell.drawMonoLine(*sb.body, r, snap.pendingSummary, 12.f, cy + 33.f, w - 20.f, 10.f, FontWeight::Normal,
                               true);

            const float bw = (w - 30.f) * 0.5f;
            drawActionBtn(*sb.body, r, 12.f, cy + 44.f, bw, "保留更改", "icons/check.svg", {HitAction::DisplayConfirm},
                          true);
            drawActionBtn(*sb.body, r, 18.f + bw, cy + 44.f, bw, "立即恢复", "icons/undo.svg",
                          {HitAction::DisplayRevert}, false);
            cy += bh + 8.f;
        }

        if (snap.outputs.empty()) {
            shell.drawLine(*sb.body, r, "未能从 Niri 读取输出信息", 8.f, cy + 16.f, w - 16.f, 12.f, FontWeight::Normal,
                           true);
            cy += 34.f;
        } else {
            const NiriOutputInfo *cur = &snap.outputs.front();
            for (const auto &o : snap.outputs) {
                if (o.name == selectedOutput) {
                    cur = &o;
                    break;
                }
            }
            selectedOutput = cur->name;

            if (snap.outputs.size() > 1) {
                const float gap = 6.f;
                const float cw = (w - gap * float(snap.outputs.size() - 1)) / float(snap.outputs.size());
                for (size_t i = 0; i < snap.outputs.size(); ++i) {
                    const auto &o = snap.outputs[i];
                    drawPillChoice(*sb.body, r, float(i) * (cw + gap), cy, cw, 30.f, o.name, o.name == selectedOutput,
                                   {HitAction::OutputSelect, o.name}, true);
                }
                cy += 36.f;
            }

            // Output summary card
            {
                place(*box(*sb.body, col.cardBg, cardRadius), 0.f, cy, w, 48.f);
                string title = cur->name;
                if (!cur->make.empty() || !cur->model.empty())
                    title += " · " + cur->make + (cur->model.empty() ? "" : " " + cur->model);
                shell.drawLine(*sb.body, r, title, 12.f, cy + 16.f, w - 24.f, 13.f, FontWeight::SemiBold, false);
                const string meta = cur->enabled ? ("逻辑 " + to_string(cur->logicalW) + "×" + to_string(cur->logicalH) +
                                                    " · 位置 (" + to_string(cur->logicalX) + ", " +
                                                    to_string(cur->logicalY) + ") · " + fmtDouble(cur->scale) + "x")
                                                 : "已关闭";
                shell.drawMonoLine(*sb.body, r, meta, 12.f, cy + 33.f, w - 24.f, 10.f, FontWeight::Normal, true);
                cy += 54.f;
            }

            // Resolution & Refresh picker
            {
                const string curModeStr =
                    (cur->currentMode >= 0 && cur->currentMode < int(cur->modes.size()))
                        ? cur->modes[size_t(cur->currentMode)].label()
                        : "自动";
                cy = drawDisclosureCard(*sb.body, r, cy, w, "分辨率与刷新率", curModeStr, "", modePickerOpen,
                                        {HitAction::OutputModeToggle, cur->name}, true);

                if (modePickerOpen) {
                    const int maxShow = min<int>(int(cur->modes.size()), 12);
                    for (int i = 0; i < maxShow; ++i) {
                        const bool active = (i == cur->currentMode);
                        const string state = cur->modes[size_t(i)].preferred ? "推荐" : "";
                        cy = drawSelectableRow(*sb.body, r, cy, w, cur->modes[size_t(i)].label(), state, active,
                                               {HitAction::OutputModePick, cur->name, {}, i}, true);
                    }
                    cy += 2.f;
                }
            }

            // Scale presets + stepper
            {
                shell.drawLine(*sb.body, r, "缩放比例", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                static constexpr array<double, 5> kScales = {1.0, 1.25, 1.5, 1.75, 2.0};
                const float gap = 6.f;
                const float cw = (w - gap * 4.f) / 5.f;
                for (size_t i = 0; i < kScales.size(); ++i) {
                    const bool active = fabs(cur->scale - kScales[i]) < 0.02;
                    drawPillChoice(*sb.body, r, float(i) * (cw + gap), cy, cw, 30.f, fmtDouble(kScales[i]) + "x",
                                   active, {HitAction::OutputScaleSet, cur->name, {}, 0, kScales[i]}, true);
                }
                cy += 36.f;
                cy = drawStepperRow(*sb.body, r, cy, w, "精细缩放 (±0.05)", fmtDouble(cur->scale) + "x",
                                    {HitAction::OutputScaleStep, cur->name, {}, -1, cur->scale - 0.05},
                                    {HitAction::OutputScaleStep, cur->name, {}, 1, cur->scale + 0.05});
            }

            // Transform selector
            {
                shell.drawLine(*sb.body, r, "旋转与翻转", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                static constexpr array<const char *, 5> kTransforms = {"normal", "90", "180", "270", "flipped"};
                const float gap = 6.f;
                const float cw = (w - gap * 4.f) / 5.f;
                for (size_t i = 0; i < kTransforms.size(); ++i) {
                    const bool active = (cur->transform == kTransforms[i]);
                    drawPillChoice(*sb.body, r, float(i) * (cw + gap), cy, cw, 30.f, transformLabel(kTransforms[i]),
                                   active, {HitAction::OutputTransformSet, cur->name, kTransforms[i]});
                }
                cy += 36.f;
            }

            // Position X / Y steppers
            cy = drawStepperRow(*sb.body, r, cy, w, "水平位置 X", to_string(cur->logicalX) + " px",
                                {HitAction::OutputPosStep, cur->name, "x", cur->logicalX - 100},
                                {HitAction::OutputPosStep, cur->name, "x", cur->logicalX + 100});
            cy = drawStepperRow(*sb.body, r, cy, w, "垂直位置 Y", to_string(cur->logicalY) + " px",
                                {HitAction::OutputPosStep, cur->name, "y", cur->logicalY - 100},
                                {HitAction::OutputPosStep, cur->name, "y", cur->logicalY + 100});
            if (cur->logicalX != 0 || cur->logicalY != 0) {
                drawActionBtn(*sb.body, r, 0.f, cy, w, "重置位置到 (0, 0)", "icons/undo.svg",
                              {HitAction::OutputPosReset, cur->name});
                cy += 42.f;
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
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildInputSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                            const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        const bool match = !filtering ||
                           matchFolded(foldedQ, "输入 键盘 触控板 鼠标 光标 速度 自然滚动 重复率 cursor input touchpad mouse");
        if (filtering)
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
            drawPillChoice(*sb.body, r, 0.f, cy, cw, 32.f, "自适应加速 (Adaptive)", in.touchpadAccelProfile != "flat",
                           {HitAction::InputAccelProfile, "touchpad", "adaptive"});
            drawPillChoice(*sb.body, r, cw + 6.f, cy, cw, 32.f, "线性无加速 (Flat)", in.touchpadAccelProfile == "flat",
                           {HitAction::InputAccelProfile, "touchpad", "flat"});
            cy += 38.f;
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
            drawPillChoice(*sb.body, r, 0.f, cy, cw, 32.f, "自适应加速 (Adaptive)", in.mouseAccelProfile != "flat",
                           {HitAction::InputAccelProfile, "mouse", "adaptive"});
            drawPillChoice(*sb.body, r, cw + 6.f, cy, cw, 32.f, "线性无加速 (Flat)", in.mouseAccelProfile == "flat",
                           {HitAction::InputAccelProfile, "mouse", "flat"});
            cy += 38.f;
        }

        cy += 4.f;
        shell.drawLine(*sb.body, r, "光标主题与大小", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 20.f;
        {
            cy = drawDisclosureCard(*sb.body, r, cy, w, "光标主题", in.cursorTheme, "", cursorPickerOpen,
                                    {HitAction::CursorThemeToggle}, true);

            if (cursorPickerOpen) {
                for (const auto &theme : in.availableCursorThemes) {
                    cy = drawSelectableRow(*sb.body, r, cy, w, theme, "", theme == in.cursorTheme,
                                           {HitAction::CursorThemePick, theme}, true);
                }
                cy += 2.f;
            }
        }
        {
            static constexpr array<int, 4> kSizes = {20, 24, 32, 48};
            const float gap = 6.f;
            const float cw = (w - gap * 3.f) / 4.f;
            for (size_t i = 0; i < kSizes.size(); ++i) {
                drawPillChoice(*sb.body, r, float(i) * (cw + gap), cy, cw, 30.f, to_string(kSizes[i]) + " px",
                               in.cursorSize == kSizes[i], {HitAction::CursorSizeSet, {}, {}, kSizes[i]}, true);
            }
            cy += 36.f;
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildLayoutSection(Node &parent, Renderer &r, float y, float viewH, string_view foldedQ,
                             const SystemSnapshot &snap) {
        const bool filtering = !foldedQ.empty();
        const bool match = !filtering || matchFolded(foldedQ, "布局 间隙 焦点环 边框 居中 layout gaps focus-ring border");
        if (filtering)
            shell.setSectionSearchMatched(pageIdx, "layout", match);
        if (filtering && !match)
            return y;

        auto sb = shell.beginSection(parent, r, y, "layout", "Niri 布局", "icons/layout.svg",
                                     "间隙 " + to_string(snap.layout.gaps) + "px", nullopt, true, true, originX,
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
            static constexpr array<pair<const char *, const char *>, 3> kModes = {{
                {"never", "从不居中"},
                {"on-overflow", "溢出居中"},
                {"always", "始终居中"},
            }};
            float slidePos = 0.f;
            if (lay.centerFocusedColumn == "on-overflow")
                slidePos = 1.f;
            else if (lay.centerFocusedColumn == "always")
                slidePos = 2.f;
            auto seg = ui_controls::buildSegmentedMode(*sb.body, r, 0.f, cy, w, kModes, slidePos, col.look, true, true);
            for (size_t i = 0; i < 3; ++i) {
                const auto &item = seg.items[i];
                addAction(*sb.body, {item.x, item.y, item.w, item.h}, {HitAction::LayoutCenterSet, kModes[i].first},
                          item.radius, item.hoverColor);
            }
            cy += seg.height + 8.f;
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
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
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
        if (filtering)
            shell.setSectionSearchMatched(pageIdx, "shortcuts", anyMatch);
        if (filtering && !anyMatch)
            return y;

        const string summary = snap.niriConfigValid ? (to_string(snap.shortcuts.size()) + " 项") : "配置有误";
        const optional<Color> sumCol = snap.niriConfigValid ? nullopt : optional<Color>(col.errorCol);
        auto sb = shell.beginSection(parent, r, y, "shortcuts", "快捷键与校验", "icons/niri.svg", summary, sumCol,
                                     snap.niriConfigValid, true, originX, originY);
        const float w = kSectionW - 20.f;
        float cy = 0.f;

        // Niri validate status card
        {
            const Color accentC = snap.niriConfigValid ? col.greenCol : col.errorCol;
            const Color cardFill = snap.niriConfigValid ? col.cardBg : dangerSurface(col.look);
            auto *msg = child<Label>(*sb.body);
            msg->setFontSize(10.f);
            msg->setFontFamily(monoFamily());
            msg->setColor(col.secondary);
            msg->setMaxWidth(w - 24.f);
            msg->setMaxLines(snap.niriConfigValid ? 1 : 3);
            msg->setText(snap.niriValidateOutput.empty() ? (snap.niriConfigValid ? "niri validate OK" : "配置校验失败")
                                                         : snap.niriValidateOutput);
            msg->setHitTestVisible(false);
            msg->measure(r);

            const float msgH = max(14.f, ceil(msg->height()));
            const float cardH = 30.f + msgH + 46.f;
            auto *card = box(*sb.body, cardFill, cardRadius);
            place(*card, 0.f, cy, w, cardH);
            card->setZIndex(0);
            auto *bar = box(*sb.body, accentC, 1.f);
            place(*bar, 0.f, cy + 8.f, 3.f, max(1.f, cardH - 16.f));
            bar->setZIndex(1);

            shell.drawLine(*sb.body, r, snap.niriConfigValid ? "Niri 配置校验通过" : "Niri 配置存在错误", 12.f,
                           cy + 16.f, w - 24.f, 13.f, FontWeight::SemiBold, false, accentC);
            msg->setPosition(12.f, round(cy + 28.f));
            msg->setZIndex(1);

            const float bw = (w - 30.f) * 0.5f;
            const float by = cy + cardH - 42.f;
            drawActionBtn(*sb.body, r, 12.f, by, bw, "重新校验", "icons/check.svg", {HitAction::NiriValidate}, false,
                          !snap.busy, snap.busy);
            drawActionBtn(*sb.body, r, 18.f + bw, by, bw, "重载配置", "icons/refresh.svg", {HitAction::NiriReload},
                          false, !snap.busy);
            cy += cardH + 8.f;
        }

        // Conflict filter bar
        if (snap.shortcutConflictCount > 0) {
            drawActionBtn(*sb.body, r, 0.f, cy, w,
                          "发现 " + to_string(snap.shortcutConflictCount) + " 条重复绑定 · " +
                              (conflictsOnly ? "显示全部" : "仅看冲突"),
                          "", {HitAction::ShortcutsConflictFilter}, false, true, false, false, conflictsOnly);
            cy += 42.f;
        }

        const size_t limit = (filtering || showAllShortcuts) ? visible.size() : min<size_t>(visible.size(), 30);
        for (size_t i = 0; i < limit; ++i) {
            const auto &sc = *visible[i];
            constexpr float rowH = 46.f;
            place(*box(*sb.body, col.cardBg, cardRadius), 0.f, cy, w, rowH);
            if (sc.conflict)
                place(*box(*sb.body, col.amberCol, 1.f), 0.f, cy + 7.f, 3.f, rowH - 14.f);
            shell.drawLine(*sb.body, r, sc.title, 12.f, cy + 16.f, w - 134.f, 12.f, FontWeight::Normal, false);
            shell.drawMonoLine(*sb.body, r, sc.source + (sc.conflict ? " · 冲突" : ""), 12.f, cy + 32.f, w - 134.f,
                               10.f, FontWeight::Normal, !sc.conflict,
                               sc.conflict ? optional<Color>(col.amberCol) : nullopt);

            const float pillW = 110.f;
            const Color pillFill =
                sc.conflict ? blendColor(col.cardBg, col.amberCol, 0.18f) : col.look.track;
            place(*box(*sb.body, pillFill, choiceRadius), w - pillW - 10.f, cy + 10.f, pillW, 26.f);
            auto *pl = label(*sb.body, sc.sequence, 10.f, sc.conflict ? col.amberCol : col.inkColor,
                             FontWeight::SemiBold);
            pl->setFontFamily(monoFamily());
            pl->setMaxWidth(pillW - 10.f);
            alignText(r, *pl, w - pillW * 0.5f - 10.f, cy + 23.f, true);
            cy += rowH + 6.f;
        }

        if (!filtering && !showAllShortcuts && visible.size() > limit) {
            drawActionBtn(*sb.body, r, 0.f, cy, w, "展开全部快捷键（共 " + to_string(visible.size()) + " 条）",
                          "icons/chevron-down.svg", {HitAction::ShortcutsShowAll});
            cy += 42.f;
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float build(Node &body, Renderer &r, float viewH, string_view foldedQ) {
        col = shell.colors();
        originX = 0.f;
        buildOriginY = shell.topChromeHeight() - shell.scrollY();
        originY = buildOriginY;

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
            constexpr float bh = 34.f;
            const Color c = snap.lastError ? col.errorCol : col.accent;
            const Color banBg = snap.lastError ? dangerSurface(col.look) : blendColor(col.cardBg, col.accent, 0.14f);
            auto *wrap = child<Node>(body);
            place(*wrap, kSectionX, y, kSectionW, bh);
            place(*box(*wrap, banBg, cardRadius), 0.f, 0.f, kSectionW, bh);
            place(*box(*wrap, c, 1.f), 0.f, 6.f, 3.f, bh - 12.f);
            shell.drawLine(*wrap, r, snap.lastStatus, 12.f, bh * 0.5f, kSectionW - 24.f, 12.f, FontWeight::Normal,
                           false, c);
            shell.registerWave(wrap, kSectionX, y);
            y += bh + 8.f;
        }

        const float beforeSectionsY = y;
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

        if (!foldedQ.empty() && y == beforeSectionsY) {
            auto *el1 = label(body, "无匹配项", 14.f, col.inkColor, FontWeight::SemiBold);
            alignText(r, *el1, kContentW * 0.5f, y + 64.f, true);
            auto *el2 = label(body, "尝试其他关键词或切换范围", 12.f, col.secondary, FontWeight::Normal);
            alignText(r, *el2, kContentW * 0.5f, y + 88.f, true);
            return max(y + 120.f, viewH);
        }

        return max(y, 0.f);
    }

    void clearOverlayNodes() {
        previousRegions = std::move(regions);
        regions.clear();
    }

    void onAfterRebuild() {
        const float nextOy = shell.topChromeHeight() - shell.scrollY();
        const float deltaY = nextOy - buildOriginY;
        if (fabsf(deltaY) > 0.01f) {
            for (auto &reg : regions)
                reg.rect.y += deltaY;
        }
        for (auto &old : previousRegions) {
            if (!old.level.current && !old.level.to)
                continue;
            auto it = ranges::find(regions, old.action, &HitRegion::action);
            if (it != regions.end())
                it->level = old.level;
        }
        previousRegions.clear();

        if (!pendingFocusSection.empty()) {
            const string sec = exchange(pendingFocusSection, {});
            shell.scrollToSection(sec, true);
        }
    }

    const HitRegion *hitAt(float contentX, float topChromeH) const {
        if (px < contentX || px >= contentX + kContentW || py < topChromeH || py >= float(shell.height()))
            return nullptr;
        const float lx = px - contentX;
        const float ly = py;
        for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
            if (it->rect.contains(lx, ly))
                return &(*it);
        }
        return nullptr;
    }

    void updateOverlays(float topChromeH, float /*viewH*/, bool &movingOut) {
        if (shell.activePageIndex() != pageIdx)
            return;
        const float cx = shell.contentNode() ? shell.contentNode()->x() : 0.f;
        const auto *hovered = shell.inCrossPageSearch() ? nullptr : hitAt(cx, topChromeH);
        const bool closing = shell.isClosing();
        const bool red = col.reduce;

        for (auto &reg : regions) {
            reg.level.target(hovered == &reg ? 1.f : 0.f);
            movingOut |= reg.level.advance(fast, red);
            if (reg.hover)
                reg.hover->setOpacity(reg.level.current);
            if (reg.pressNode) {
                reg.pressT.target(!red && pressed == reg.action ? .985f : 1.f);
                movingOut |= reg.pressT.advance(fast, red);
                reg.pressNode->setScale(reg.pressT.current);
            }
            if (reg.toggleSw.track && !reg.toggleChecked)
                ui_controls::syncSwitch(reg.toggleSw, reg.toggleX, reg.toggleY, false, col.look, reg.level.current);
            if (!red && !closing && flash == reg.action && elapsed(flashStart) < clickFlashDuration) {
                if (!reg.pulse.wash && reg.overlay) {
                    reg.pulse.mount(*reg.overlay, col.look, reg.radius);
                    if (reg.pulse.bleed)
                        reg.pulse.bleed->setZIndex(5);
                    if (reg.pulse.wash)
                        reg.pulse.wash->setZIndex(5);
                }
                reg.pulse.start = flashStart;
                movingOut |= reg.pulse.draw(reg.hover->x(), reg.hover->y(), reg.rect.w, reg.rect.h);
            } else if (reg.pulse.start) {
                reg.pulse.cancel();
            }
        }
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
                    const int nx = (a.extra == "x") ? a.intVal : o.logicalX;
                    const int ny = (a.extra == "y") ? a.intVal : o.logicalY;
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
    auto *s = d->svc();
    const bool busy = s && s->snapshot().busy;
    const bool invalid = s && !s->snapshot().niriConfigValid;
    return {
        {"refresh", "icons/refresh.svg", busy ? "正在刷新…" : "刷新状态", busy, busy,
         [this] {
             if (auto *svcPtr = d->svc())
                 svcPtr->refresh();
         }},
        {"validate", "icons/check.svg", "校验 Niri", invalid, false,
         [this] {
             if (auto *svcPtr = d->svc())
                 svcPtr->validateNiriConfig();
         }},
    };
}

float SystemPage::build(Node &body, Renderer &r, float viewH, string_view foldedQuery) {
    return d->build(body, r, viewH, foldedQuery);
}

void SystemPage::clearOverlayNodes() { d->clearOverlayNodes(); }
void SystemPage::onAfterRebuild() { d->onAfterRebuild(); }
void SystemPage::updateOverlays(float topChromeH, float viewH, bool &moving) {
    d->updateOverlays(topChromeH, viewH, moving);
}

void SystemPage::onSectionCollapsed(string_view secKey) {
    if (secKey == "portals")
        d->expandedPortalIface.clear();
    else if (secKey == "displays")
        d->modePickerOpen = false;
    else if (secKey == "input")
        d->cursorPickerOpen = false;
}

bool SystemPage::hasDropdownOpen() const {
    return d->modePickerOpen || d->cursorPickerOpen || !d->expandedPortalIface.empty();
}

void SystemPage::dismissDropdown() {
    if (!hasDropdownOpen())
        return;
    d->modePickerOpen = false;
    d->cursorPickerOpen = false;
    d->expandedPortalIface.clear();
    d->shell.markDirty();
}

void SystemPage::onOpen() {
    if (auto *s = d->svc())
        s->refresh();
}

void SystemPage::onClose() {
    d->px = d->py = -1.f;
    d->pressed.reset();
    d->flash.reset();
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
    d->pendingFocusSection = string(sectionKey);
    d->shell.markDirty();
}

bool SystemPage::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float /*viewH*/) {
    using P = PointerEvent::Type;
    d->px = e.sx;
    d->py = e.sy;

    if (e.type == P::Motion || e.type == P::Enter) {
        d->shell.requestUpdate();
        return d->hitAt(contentX, topChromeH) != nullptr;
    }

    if (e.type == P::Button && e.button == BTN_LEFT) {
        const auto *h = d->hitAt(contentX, topChromeH);
        if (e.pressed) {
            d->pressed = h ? optional<HitAction>(h->action) : nullopt;
            d->shell.requestUpdate();
            return h != nullptr;
        }
        const bool match = (h && d->pressed && *d->pressed == h->action);
        d->pressed.reset();
        if (match) {
            const HitAction act = h->action;
            d->flash = act;
            d->flashStart = micros();
            d->shell.requestUpdate();
            d->invokeAction(act);
            return true;
        }
        d->shell.requestUpdate();
    }
    return false;
}

bool SystemPage::handleKey(const KeyboardEvent &) {
    return false;
}

void SystemPage::onPointerLeave() {
    d->px = d->py = -1.f;
    d->pressed.reset();
    d->shell.requestUpdate();
}

} // namespace sidebar
