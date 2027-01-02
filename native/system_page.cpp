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
#include <xkbcommon/xkbcommon-keysyms.h>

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
    if (s == "-0")
        s = "0";
    return s;
}

struct TransformSpec {
    const char *id;
    const char *label;
};

constexpr array<TransformSpec, 8> kAllTransforms = {{
    {"normal", "0° (正常)"},
    {"90", "90°"},
    {"180", "180°"},
    {"270", "270°"},
    {"flipped", "水平翻转"},
    {"flipped-90", "翻转 90°"},
    {"flipped-180", "垂直翻转"},
    {"flipped-270", "翻转 270°"},
}};

string transformLabel(string_view t) {
    for (const auto &sp : kAllTransforms)
        if (sp.id == t)
            return sp.label;
    return string(t);
}

int transformIndex(string_view t) {
    for (size_t i = 0; i < kAllTransforms.size(); ++i)
        if (kAllTransforms[i].id == t)
            return int(i);
    return 0;
}

string portalLabel(string_view key, const string &chain) {
    if (chain.empty())
        return key == "default" ? "系统默认" : "跟随默认";
    string result;
    istringstream parts(chain);
    string id;
    while (getline(parts, id, ';')) {
        if (id.empty())
            continue;
        if (!result.empty())
            result += " → ";
        result += id == "gnome" ? "GNOME" : id == "kde" ? "KDE" : id == "gtk" ? "GTK" : id;
    }
    return result.empty() ? chain : result;
}

bool matchFolded(string_view q, string_view text) {
    if (q.empty())
        return true;
    return fold(string(text)).contains(q);
}

struct SliderSpec {
    double minVal = 0.0;
    double maxVal = 1.0;
    double step = 1.0;
};

SliderSpec sliderSpecFor(string_view key) {
    if (key == "outputScale") return {0.50, 3.00, 0.05};
    if (key == "repeatDelay") return {100.0, 1000.0, 25.0};
    if (key == "repeatRate") return {10.0, 100.0, 5.0};
    if (key == "touchpadAccel" || key == "mouseAccel") return {-1.0, 1.0, 0.1};
    if (key == "cursorSize") return {16.0, 64.0, 4.0};
    if (key == "gaps") return {0.0, 48.0, 2.0};
    if (key == "focusRingWidth" || key == "borderWidth") return {1.0, 12.0, 1.0};
    return {0.0, 1.0, 1.0};
}

double quantizeSlider(string_view key, float frac) {
    const auto sp = sliderSpecFor(key);
    const double raw = sp.minVal + double(unit(frac)) * (sp.maxVal - sp.minVal);
    const double snapped = sp.minVal + round((raw - sp.minVal) / sp.step) * sp.step;
    return clamp(snapped, sp.minVal, sp.maxVal);
}

int sliderTickIndex(string_view key, double val) {
    const auto sp = sliderSpecFor(key);
    return int(llround((val - sp.minVal) / max(1e-6, sp.step)));
}

float sliderFrac(string_view key, double val) {
    const auto sp = sliderSpecFor(key);
    return sp.maxVal > sp.minVal ? unit(float((val - sp.minVal) / (sp.maxVal - sp.minVal))) : 0.f;
}

struct HitAction {
    enum Kind {
        None,
        DropdownToggle,
        PortalPick,
        PortalRestoreBackup,
        ToggleOverrides,
        ServiceRestart,
        ServiceUnmask,
        OutputSelect,
        OutputModePick,
        OutputTransformPick,
        OutputPosStep,
        OutputPosReset,
        OutputVrrToggle,
        OutputPowerToggle,
        DisplayConfirm,
        DisplayRevert,
        Slider,
        InputToggle,
        InputAccelProfile,
        CursorThemePick,
        LayoutToggle,
        LayoutCenterSet,
        Refresh,
        ReloadNiri,
        OpenShortcuts,
        ConfigErrorDetails,
        ApplyPortals,
        CancelPortals,
        ApplyDisplays,
        CancelDisplays,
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
    SliderTick slider{};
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
    int pageIdx = 0;
    SidebarColors col{};

    // Interactive UI state
    ui_controls::InlineDropdownState dropdown{};
    SRect activeMenuRect{};
    int activeMenuCount = 0;
    int portalFocus = -1;

    string selectedOutput;
    bool showConfigError = false;
    bool showingDisplayConfirm = false;
    bool showOverrides = false;
    map<string, string> portalDraft;
    map<string, NiriOutputInfo> displayDraft;

    const string &portalValue(const PortalRoute &route) const {
        auto it = portalDraft.find(route.interfaceKey);
        return it == portalDraft.end() ? route.currentChain : it->second;
    }

    const NiriOutputInfo &displayValue(const NiriOutputInfo &out) const {
        auto it = displayDraft.find(out.name);
        return it == displayDraft.end() ? out : it->second;
    }

    void editDisplay(const string &name, const auto &change) {
        const auto &snap = svc()->snapshot();
        const auto it = ranges::find(snap.outputs, name, &NiriOutputInfo::name);
        if (it == snap.outputs.end() || snap.pendingDisplayConfirm)
            return;
        auto next = displayValue(*it);
        change(next);
        if (next == *it)
            displayDraft.erase(name);
        else
            displayDraft[name] = std::move(next);
        shell.markDirty();
    }

    string pendingFocusSection;

    // Smooth segmented-bar slide tweens
    Tween outputSlide{}, tpAccelSlide{}, mouseAccelSlide{}, centerSlide{};
    bool outputSlideInit = false, tpAccelSlideInit = false, mouseAccelSlideInit = false, centerSlideInit = false;

    // Slider drag state (commits once on release so we never spam niri/KDL writes mid-drag)
    optional<HitAction> dragSlider;
    SRect dragRect{};
    double dragDraft = 0.0;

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
        return ui_controls::resolvedMonoFont(controls.config.monoFontFamily);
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
                       bool danger = false, bool selected = false, bool inlineNested = false,
                       float heightOverride = 0.f) {
        auto built = ui_controls::buildActionButton(parent, r, x, y, w, text, icon, col.look, primary, enabled, busy,
                                                    danger, selected, true, inlineNested, heightOverride);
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

    float drawSliderRow(Node &parent, Renderer &r, float y, float w, string_view sliderKey, string_view extraKey,
                        string_view title, double currentVal, string_view valueTxt, bool enabled = true) {
        const bool isDragging = dragSlider && dragSlider->kind == HitAction::Slider && dragSlider->key == sliderKey &&
                                dragSlider->extra == extraKey;
        const double shownVal = isDragging ? dragDraft : currentVal;
        const float frac = sliderFrac(sliderKey, shownVal);

        string displayTxt(valueTxt);
        if (isDragging) {
            if (sliderKey == "outputScale")
                displayTxt = fmtDouble(shownVal) + "x";
            else if (sliderKey == "repeatDelay")
                displayTxt = to_string(int(llround(shownVal))) + " ms";
            else if (sliderKey == "repeatRate")
                displayTxt = to_string(int(llround(shownVal))) + " /s";
            else if (sliderKey == "touchpadAccel" || sliderKey == "mouseAccel")
                displayTxt = fmtDouble(shownVal, 1);
            else
                displayTxt = to_string(int(llround(shownVal))) + " px";
        }

        auto built = ui_controls::buildSplitSliderRow(parent, r, 0.f, y, w, title, displayTxt, frac, col.look,
                                                      monoFamily(), false, enabled);
        if (enabled) {
            addAction(parent,
                      {built.layout.trackX, built.layout.trackY, built.layout.trackW, built.layout.trackH},
                      {HitAction::Slider, string(sliderKey), string(extraKey)}, built.radius, col.actionHover);
            regions.back().slider = {built.track, built.fill, sliderTickIndex(sliderKey, shownVal)};
        }
        return y + built.layout.cardH + 6.f;
    }

    float drawStepper(Node &parent, Renderer &r, float y, float w, string_view title, string_view valueText,
                      HitAction minusAct, HitAction plusAct) {
        auto st = ui_controls::buildStepperRow(parent, r, 0.f, y, w, title, valueText, col.look, monoFamily());
        const float sx = originX, sy = originY;
        originX = sx + st.minusX;
        originY = sy + st.btnY;
        addAction(*st.minusNode, {0.f, 0.f, st.btnW, st.btnH}, std::move(minusAct), choiceRadius, col.actionHover,
                  st.minusNode);
        originX = sx + st.plusX;
        originY = sy + st.btnY;
        addAction(*st.plusNode, {0.f, 0.f, st.btnW, st.btnH}, std::move(plusAct), choiceRadius, col.actionHover,
                  st.plusNode);
        originX = sx;
        originY = sy;
        return y + st.height + 6.f;
    }

    float drawSegmented(Node &parent, Renderer &r, float y, float w,
                        span<const pair<const char *, const char *>> opts, int activeIdx, Tween &slide,
                        bool &slideInit, const function<HitAction(size_t)> &makeAct, string_view title) {
        if (!slideInit) {
            slide.jump(float(activeIdx));
            slideInit = true;
        } else {
            slide.target(float(activeIdx));
        }
        const float inset = title.empty() ? 0.f : 112.f;
        if (!title.empty()) {
            place(*box(parent, col.cardBg, cardRadius), 0.f, y, w, 42.f);
            shell.drawLine(parent, r, title, 12.f, y + 21.f, inset - 16.f, 13.f, FontWeight::Normal, false);
        }
        auto seg = ui_controls::buildSegmentedBar(parent, r, inset, y + (title.empty() ? 0.f : 5.f),
                                                  w - inset - (title.empty() ? 0.f : 6.f), opts, slide.current,
                                                  col.look, true, true, !title.empty(), title.empty(), monoFamily(),
                                                  title.empty() ? 38.f : 32.f);
        for (size_t i = 0; i < seg.items.size(); ++i) {
            const auto &item = seg.items[i];
            addAction(parent, {item.x, item.y, item.w, item.h}, makeAct(i), item.radius, item.hoverColor);
        }
        return y + (title.empty() ? seg.height : 42.f) + 6.f;
    }

    // Canonical Choice card + inline animated Dropdown menu (identical to SettingsPage).
    float drawChoiceDropdown(Node &parent, Renderer &r, float y, float w, string_view dropId, string_view title,
                             string_view valueTxt, span<const ui_controls::DropdownOption> opts, int selectedIdx,
                             const function<HitAction(int)> &makePickAct, bool enabled = true) {
        const bool isOpen = dropdown.isOpenFor(dropId);
        const bool portal = dropId.starts_with("portal:");
        const bool selectable = enabled && opts.size() > 1;
        const auto card = ui_controls::buildChoiceRow(parent, r, 0.f, y, w, title, valueTxt, isOpen, col.look,
                                                       selectable);
        if (!selectable)
            return y + card.height + 6.f;
        const float sy = originY;
        originY += y;
        addAction(*card.row, {0.f, 0.f, w, card.height},
                  {HitAction::DropdownToggle, string(dropId), {}, max(0, selectedIdx), double(opts.size())},
                  card.radius, col.actionHover, card.row);
        originY = sy;
        y += card.height + 6.f;

        if (dropdown.isVisibleFor(dropId) && !opts.empty()) {
            const float menuY = y - 1.f;
            auto built = ui_controls::buildDropdownMenu(parent, r, 0.f, menuY, w, opts, selectedIdx,
                                                        dropdown.firstOption, dropdown.reveal.current, col.look,
                                                        false, monoFamily(), 30,
                                                        {},
                                                        portal ? portalFocus : -1);
            if (isOpen) {
                activeMenuRect = {originX, originY + menuY, w, built.visibleHeight};
                activeMenuCount = int(opts.size());
            }
            if (isOpen && built.menu) {
                const float msx = originX, msy = originY;
                originY += menuY;
                for (const auto &it : built.items) {
                    if (it.y + it.h > built.visibleHeight + 0.5f)
                        continue;
                    addAction(*built.menu, {it.x, it.y, it.w, it.h}, makePickAct(it.index), choiceRadius,
                              it.hoverColor);
                }
                originX = msx;
                originY = msy;
            }
            if (built.visibleHeight > 0.5f)
                y = menuY + built.visibleHeight + 8.f;
        }
        return y;
    }

    float draftActions(Node &parent, Renderer &r, float y, float w, bool portal) {
        const float bw = (w - 6.f) * .5f;
        drawActionBtn(parent, r, 0.f, y, bw, "取消", "",
                      {portal ? HitAction::CancelPortals : HitAction::CancelDisplays});
        drawActionBtn(parent, r, bw + 6.f, y, bw, portal ? "应用并重启 Portal" : "应用显示设置", "",
                      {portal ? HitAction::ApplyPortals : HitAction::ApplyDisplays}, true);
        return y + 42.f;
    }

    float buildPortalsSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "portals", "Portal", "icons/globe.svg", {}, nullopt,
                                     false, true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;

        if (!snap.loaded) {
            shell.addSpinner(*sb.body, 8.f, 9.f, 14.f);
            shell.drawLine(*sb.body, r, "正在读取 Portal…", 30.f, 16.f, w - 38.f, 12.f, FontWeight::Normal,
                           true);
            cy = 34.f;
        } else {
            const bool listAll = showOverrides || shell.hasQuery();
            for (const auto &rt : snap.portalRoutes) {
                if (!listAll && rt.interfaceKey != "default" && rt.currentChain.empty() &&
                    !portalDraft.contains(rt.interfaceKey))
                    continue;
                string val = portalLabel(rt.interfaceKey, portalValue(rt));
                if (rt.candidates.size() <= 1)
                    val += "（无其他后端）";
                vector<ui_controls::DropdownOption> opts;
                opts.reserve(rt.candidates.size());
                int selIdx = -1;
                for (size_t i = 0; i < rt.candidates.size(); ++i) {
                    const auto &cand = rt.candidates[i];
                    opts.push_back({portalLabel(rt.interfaceKey, cand), {}});
                    if (cand == portalValue(rt))
                        selIdx = int(i);
                }
                const string dropId = "portal:" + rt.interfaceKey;
                cy = drawChoiceDropdown(
                    *sb.body, r, cy, w, dropId, rt.label, val, opts, selIdx,
                    [&rt](int idx) -> HitAction {
                        const string chosen =
                            (idx >= 0 && idx < int(rt.candidates.size())) ? rt.candidates[size_t(idx)] : string{};
                        return {HitAction::PortalPick, rt.interfaceKey, chosen, idx};
                    },
                    !snap.busy);
            }

            if (!shell.hasQuery()) {
                shell.drawLine(*sb.body, r, showOverrides ? "收起默认接口" : "显示全部接口", 12.f, cy + 17.f,
                               w - 48.f, 13.f, FontWeight::Normal, true);
                svg(*sb.body, r, showOverrides ? "chevron-up.svg" : "chevron-down.svg", 16.f, col.secondary)
                    ->setPosition(w - 28.f, cy + 9.f);
                addAction(*sb.body, {0.f, cy, w, 34.f}, {HitAction::ToggleOverrides}, cardRadius);
                cy += 40.f;
            }
            if (!portalDraft.empty()) {
                cy = draftActions(*sb.body, r, cy, w, true);
            } else if (snap.portalBackupExists) {
                cy += 2.f;
                drawActionBtn(*sb.body, r, 0.f, cy, w, "恢复 Portal 上次备份并重启", "icons/undo.svg",
                              {HitAction::PortalRestoreBackup}, false, !snap.busy, snap.busy);
                cy += 42.f;
            }
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildServicesSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "services", "会话服务", "icons/control-center.svg",
                                     {}, nullopt, false, true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;
        if (snap.services.empty()) {
            shell.drawLine(*sb.body, r, snap.loaded ? "未检测到会话服务" : "正在读取会话服务…", 12.f,
                           16.f, w - 24.f, 12.f, FontWeight::Normal, true);
            cy += 36.f;
        }
        for (const auto &u : snap.services) {
            constexpr float rowH = 34.f;
            const string sub = u.masked ? "已屏蔽" : u.activeState == "active" ? "" :
                               u.activeState == "inactive" ? "未运行" : u.activeState == "failed" ? "启动失败" : u.activeState;
            shell.drawLine(*sb.body, r, u.label, 12.f, cy + 17.f, w - 166.f, 13.f, FontWeight::Normal, false);
            if (!sub.empty())
                shell.drawLine(*sb.body, r, sub, w - 144.f, cy + 17.f, 64.f, 12.f, FontWeight::Normal, true);
            if (u.masked) {
                drawActionBtn(*sb.body, r, w - 76.f, cy + 3.f, 66.f, "解除屏蔽", "",
                              {HitAction::ServiceUnmask, u.unit}, false, !snap.busy, false, false, false, true,
                              28.f);
            } else {
                drawActionBtn(*sb.body, r, w - 76.f, cy + 3.f, 66.f, "重启", "",
                              {HitAction::ServiceRestart, u.unit}, false, !snap.busy, false, false, false, true,
                              28.f);
            }
            cy += rowH + 6.f;
        }
        drawActionBtn(*sb.body, r, 0.f, cy, w, "刷新状态", "icons/refresh.svg",
                      {HitAction::Refresh}, false, !snap.busy, snap.busy);
        cy += 42.f;
        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildDisplaysSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "displays", "显示器", "icons/desktop.svg", {}, nullopt, false,
                                     true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;

        // 10-second anti-blackscreen confirmation banner (shared StatusBanner)
        if (snap.pendingDisplayConfirm) {
            auto ban = ui_controls::buildStatusBanner(
                *sb.body, r, 0.f, cy, w, ui_controls::BannerTone::Warning,
                "临时显示已生效（" + to_string(snap.pendingSecondsLeft) + " 秒后自动恢复）", snap.pendingSummary,
                col.look, monoFamily(), false, 36.f, 2);
            const float bw = (w - 30.f) * 0.5f;
            const float by = cy + ban.contentBottomY;
            drawActionBtn(*sb.body, r, 12.f, by, bw, "保留更改", "icons/check.svg", {HitAction::DisplayConfirm}, true);
            drawActionBtn(*sb.body, r, 18.f + bw, by, bw, "立即恢复", "icons/undo.svg", {HitAction::DisplayRevert},
                          false, true, false, false, false, true);
            cy += ban.height + 8.f;
        } else if (snap.outputs.empty()) {
            shell.drawLine(*sb.body, r, "未能从 Niri 读取输出信息", 8.f, cy + 16.f, w - 16.f, 12.f, FontWeight::Normal,
                           true);
            cy += 34.f;
        } else {
            int curIdx = 0;
            for (size_t i = 0; i < snap.outputs.size(); ++i) {
                if (snap.outputs[i].name == selectedOutput) {
                    curIdx = int(i);
                    break;
                }
            }
            const NiriOutputInfo *cur = &displayValue(snap.outputs[size_t(curIdx)]);
            selectedOutput = cur->name;

            if (snap.outputs.size() > 1) {
                vector<pair<const char *, const char *>> outOpts;
                outOpts.reserve(snap.outputs.size());
                for (const auto &o : snap.outputs)
                    outOpts.push_back({o.name.c_str(), o.name.c_str()});
                cy = drawSegmented(
                    *sb.body, r, cy, w, outOpts, curIdx, outputSlide, outputSlideInit,
                    [&](size_t i) -> HitAction { return {HitAction::OutputSelect, snap.outputs[i].name}; }, {});
            }

            string title = cur->make;
            if (!cur->model.empty() && cur->model != title)
                title += (title.empty() ? "" : " ") + cur->model;
            if (snap.outputs.size() == 1)
                title = title.empty() ? cur->name : title + " · " + cur->name;
            if (!title.empty()) {
                shell.drawLine(*sb.body, r, title, 4.f, cy + 12.f, w - 8.f, 12.f, FontWeight::SemiBold, true);
                cy += 28.f;
            }

            // Resolution & Refresh canonical dropdown
            {
                auto fmtMode = [](const NiriOutputMode &m) {
                    char buf[64];
                    snprintf(buf, sizeof(buf), "%d×%d @ %.2f Hz", m.width, m.height, double(m.refreshMHz) / 1000.0);
                    return string(buf);
                };
                const string curModeStr =
                    (cur->currentMode >= 0 && cur->currentMode < int(cur->modes.size()))
                        ? fmtMode(cur->modes[size_t(cur->currentMode)])
                        : "自动";
                vector<ui_controls::DropdownOption> modeOpts;
                modeOpts.reserve(cur->modes.size());
                for (const auto &m : cur->modes)
                    modeOpts.push_back({fmtMode(m), m.preferred ? "推荐" : ""});
                const string outName = cur->name;
                cy = drawChoiceDropdown(
                    *sb.body, r, cy, w, "display:mode", "分辨率与刷新率", curModeStr, modeOpts, cur->currentMode,
                    [outName](int idx) -> HitAction { return {HitAction::OutputModePick, outName, {}, idx}; });
            }

            // Unified Scale canonical SplitSlider (replaces 5-chip row + fine stepper)
            cy = drawSliderRow(*sb.body, r, cy, w, "outputScale", cur->name, "缩放比例", cur->scale,
                               fmtDouble(cur->scale) + "x");

            // Rotation & Flip canonical dropdown (supports all 8 Niri transforms)
            {
                vector<ui_controls::DropdownOption> tOpts;
                tOpts.reserve(kAllTransforms.size());
                for (const auto &sp : kAllTransforms)
                    tOpts.push_back({sp.label, {}});
                const string outName = cur->name;
                cy = drawChoiceDropdown(
                    *sb.body, r, cy, w, "display:transform", "旋转与翻转", transformLabel(cur->transform), tOpts,
                    transformIndex(cur->transform),
                    [outName](int idx) -> HitAction {
                        const char *tid = (idx >= 0 && idx < int(kAllTransforms.size()))
                                              ? kAllTransforms[size_t(idx)].id
                                              : "normal";
                        return {HitAction::OutputTransformPick, outName, tid, idx};
                    });
            }

            // Position X / Y steppers (shown for multi-monitor setups or non-zero offsets)
            if (snap.outputs.size() > 1 || cur->logicalX != 0 || cur->logicalY != 0) {
                cy = drawStepper(*sb.body, r, cy, w, "水平位置 X", to_string(cur->logicalX) + " px",
                                 {HitAction::OutputPosStep, cur->name, "x", cur->logicalX - 100},
                                 {HitAction::OutputPosStep, cur->name, "x", cur->logicalX + 100});
                cy = drawStepper(*sb.body, r, cy, w, "垂直位置 Y", to_string(cur->logicalY) + " px",
                                 {HitAction::OutputPosStep, cur->name, "y", cur->logicalY - 100},
                                 {HitAction::OutputPosStep, cur->name, "y", cur->logicalY + 100});
                if (cur->logicalX != 0 || cur->logicalY != 0) {
                    drawActionBtn(*sb.body, r, 0.f, cy, w, "重置位置到 (0, 0)", "icons/undo.svg",
                                  {HitAction::OutputPosReset, cur->name});
                    cy += 42.f;
                }
            }

            // VRR toggle
            cy = drawToggleRow(*sb.body, r, cy, w, "可变刷新率 (VRR)",
                               cur->vrrSupported ? "减少画面撕裂与卡顿" : "当前显示器硬件不支持", cur->vrrEnabled,
                               {HitAction::OutputVrrToggle, cur->name, {}, cur->vrrEnabled ? 0 : 1}, cur->vrrSupported);

            // Output power toggle (disabled if only 1 enabled output)
            int enabledCount = 0;
            for (const auto &o : snap.outputs)
                if (displayValue(o).enabled)
                    ++enabledCount;
            const bool canTogglePower = !cur->enabled || enabledCount > 1;
            cy = drawToggleRow(*sb.body, r, cy, w, "启用该显示器",
                               canTogglePower ? "关闭后可在 10 秒内自动恢复" : "唯一的活动显示器不可关闭",
                               cur->enabled, {HitAction::OutputPowerToggle, cur->name, {}, cur->enabled ? 0 : 1},
                               canTogglePower);
            if (!displayDraft.empty())
                cy = draftActions(*sb.body, r, cy, w, false);
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    static constexpr array<string_view, 4> inputKeywords = {
        "输入与光标 input 键盘与焦点 按键重复速率 按键重复延迟 启动时开启 numlock 鼠标悬停聚焦窗口 keyboard repeat",
        "输入与光标 input 触控板 自然滚动 灵敏度 加速方式 线性 自适应 轻点点击 打字时禁用触控板 插入鼠标时禁用触控板 touchpad dwt",
        "输入与光标 input 鼠标 自然滚动 灵敏度 加速方式 线性 自适应 mouse",
        "输入与光标 input 光标主题与大小 cursor"
    };

    static bool matchesInput(string_view query, string_view keywords, string_view cursorTheme) {
        istringstream words{string(query)};
        string term;
        while (words >> term)
            if (!matchFolded(term, keywords) && !(keywords == inputKeywords.back() && matchFolded(term, cursorTheme)))
                return false;
        return true;
    }

    float buildInputSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "input", "输入与光标", "icons/keyboard.svg",
                                     {}, nullopt, false, true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;
        const auto &in = snap.input;

        auto showGroup = [&](size_t idx) {
            return matchesInput(shell.foldedQuery(), inputKeywords[idx], in.cursorTheme);
        };
        if (showGroup(0)) {
            if (cy > 0.f)
                cy += 4.f;
            shell.drawLine(*sb.body, r, "键盘与焦点", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
            cy += 20.f;
            cy = drawSliderRow(*sb.body, r, cy, w, "repeatDelay", {}, "按键重复延迟", double(in.repeatDelay),
                               to_string(in.repeatDelay) + " ms");
            cy = drawSliderRow(*sb.body, r, cy, w, "repeatRate", {}, "按键重复速率", double(in.repeatRate),
                               to_string(in.repeatRate) + " /s");
            cy = drawToggleRow(*sb.body, r, cy, w, "启动时开启 NumLock", "", in.numlock,
                               {HitAction::InputToggle, "numlock"});
            cy = drawToggleRow(*sb.body, r, cy, w, "鼠标悬停聚焦窗口", "", in.focusFollowsMouse,
                               {HitAction::InputToggle, "focusFollowsMouse"});
        }
        if (showGroup(1)) {
            if (cy > 0.f)
                cy += 4.f;
            shell.drawLine(*sb.body, r, "触控板", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
            cy += 20.f;
            cy = drawToggleRow(*sb.body, r, cy, w, "轻点点击", "", in.touchpadTap,
                               {HitAction::InputToggle, "touchpadTap"});
            cy = drawToggleRow(*sb.body, r, cy, w, "触控板自然滚动", "", in.touchpadNaturalScroll,
                               {HitAction::InputToggle, "touchpadNaturalScroll"});
            cy = drawToggleRow(*sb.body, r, cy, w, "打字时禁用触控板", "", in.touchpadDwt,
                               {HitAction::InputToggle, "touchpadDwt"});
            cy = drawToggleRow(*sb.body, r, cy, w, "插入鼠标时禁用触控板", "", in.touchpadDisabledOnExternalMouse,
                               {HitAction::InputToggle, "touchpadDisabledOnExternalMouse"});
            cy = drawSliderRow(*sb.body, r, cy, w, "touchpadAccel", {}, "触控板灵敏度", in.touchpadAccelSpeed,
                               fmtDouble(in.touchpadAccelSpeed, 1));
            {
                static constexpr array<pair<const char *, const char *>, 2> kAccelOpts = {{
                    {"adaptive", "自适应"},
                    {"flat", "线性"},
                }};
                cy = drawSegmented(*sb.body, r, cy, w, kAccelOpts, in.touchpadAccelProfile == "flat" ? 1 : 0, tpAccelSlide,
                                   tpAccelSlideInit, [](size_t i) -> HitAction {
                                       return {HitAction::InputAccelProfile, "touchpad", kAccelOpts[i].first};
                                   }, "加速方式");
            }
        }
        if (showGroup(2)) {
            if (cy > 0.f)
                cy += 4.f;
            shell.drawLine(*sb.body, r, "鼠标", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
            cy += 20.f;
            cy = drawToggleRow(*sb.body, r, cy, w, "鼠标自然滚动", "", in.mouseNaturalScroll,
                               {HitAction::InputToggle, "mouseNaturalScroll"});
            cy = drawSliderRow(*sb.body, r, cy, w, "mouseAccel", {}, "鼠标灵敏度", in.mouseAccelSpeed,
                               fmtDouble(in.mouseAccelSpeed, 1));
            {
                static constexpr array<pair<const char *, const char *>, 2> kAccelOpts = {{
                    {"adaptive", "自适应"},
                    {"flat", "线性"},
                }};
                cy = drawSegmented(*sb.body, r, cy, w, kAccelOpts, in.mouseAccelProfile == "flat" ? 1 : 0, mouseAccelSlide,
                                   mouseAccelSlideInit, [](size_t i) -> HitAction {
                                       return {HitAction::InputAccelProfile, "mouse", kAccelOpts[i].first};
                                   }, "加速方式");
            }
        }
        if (showGroup(3)) {
            if (cy > 0.f)
                cy += 4.f;
            shell.drawLine(*sb.body, r, "光标主题与大小", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
            cy += 20.f;
            {
                vector<ui_controls::DropdownOption> themeOpts;
                themeOpts.reserve(in.availableCursorThemes.size());
                int curThemeIdx = 0;
                for (size_t i = 0; i < in.availableCursorThemes.size(); ++i) {
                    themeOpts.push_back({in.availableCursorThemes[i], {}});
                    if (in.availableCursorThemes[i] == in.cursorTheme)
                        curThemeIdx = int(i);
                }
                cy = drawChoiceDropdown(
                    *sb.body, r, cy, w, "input:cursorTheme", "光标主题", in.cursorTheme, themeOpts, curThemeIdx,
                    [&in](int idx) -> HitAction {
                        const string th = (idx >= 0 && idx < int(in.availableCursorThemes.size()))
                                              ? in.availableCursorThemes[size_t(idx)]
                                              : in.cursorTheme;
                        return {HitAction::CursorThemePick, th, {}, idx};
                    });
            }
            cy = drawSliderRow(*sb.body, r, cy, w, "cursorSize", {}, "光标大小", double(in.cursorSize),
                               to_string(in.cursorSize) + " px");
        }

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildLayoutSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "layout", "Niri 布局", "icons/layout.svg",
                                     {}, nullopt, false, true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;
        const auto &lay = snap.layout;

        cy = drawSliderRow(*sb.body, r, cy, w, "gaps", {}, "窗口间隙", double(lay.gaps),
                           to_string(lay.gaps) + " px");

        {
            static constexpr array<pair<const char *, const char *>, 3> kModes = {{
                {"never", "从不"},
                {"on-overflow", "溢出时"},
                {"always", "始终"},
            }};
            int modeIdx = 0;
            if (lay.centerFocusedColumn == "on-overflow")
                modeIdx = 1;
            else if (lay.centerFocusedColumn == "always")
                modeIdx = 2;
            cy = drawSegmented(*sb.body, r, cy, w, kModes, modeIdx, centerSlide, centerSlideInit,
                               [](size_t i) -> HitAction { return {HitAction::LayoutCenterSet, kModes[i].first}; }, "聚焦列居中");
        }

        cy = drawToggleRow(*sb.body, r, cy, w, "高亮当前窗口边框", "", lay.focusRingEnabled,
                           {HitAction::LayoutToggle, "focusRing"});
        if (lay.focusRingEnabled) {
            cy = drawSliderRow(*sb.body, r, cy, w, "focusRingWidth", {}, "焦点环宽度", double(lay.focusRingWidth),
                               to_string(lay.focusRingWidth) + " px");
        }

        cy = drawToggleRow(*sb.body, r, cy, w, "所有窗口显示边框", "", lay.borderEnabled,
                           {HitAction::LayoutToggle, "border"});
        if (lay.borderEnabled) {
            cy = drawSliderRow(*sb.body, r, cy, w, "borderWidth", {}, "边框宽度", double(lay.borderWidth),
                               to_string(lay.borderWidth) + " px");
        }

        drawActionBtn(*sb.body, r, 0.f, cy, w, "重载 Niri 配置", "icons/niri.svg",
                      {HitAction::ReloadNiri}, false, !snap.pendingDisplayConfirm && !snap.busy);
        cy += 42.f;

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    float buildShortcutsSection(Node &parent, Renderer &r, float y, float viewH, const SystemSnapshot &snap) {
        auto sb = shell.beginSection(parent, r, y, "shortcuts", "快捷键", "icons/niri.svg", {}, nullopt,
                                     false, true, originX, originY);
        const float w = kContentW - 16.f;
        float cy = 0.f;

        if (!snap.niriConfigValid) {
            shell.drawLine(*sb.body, r, "Niri 配置有误，列表可能不完整", 12.f, cy + 17.f, w - 48.f,
                           12.f, FontWeight::Normal, false, col.errorCol);
            svg(*sb.body, r, showConfigError ? "chevron-up.svg" : "chevron-down.svg", 14.f, col.secondary)
                ->setPosition(w - 26.f, cy + 10.f);
            addAction(*sb.body, {0.f, cy, w, 34.f}, {HitAction::ConfigErrorDetails}, cardRadius);
            cy += 38.f;
            if (showConfigError) {
                auto *detail = label(*sb.body, snap.niriValidateOutput, 12.f, col.errorCol);
                detail->setMaxWidth(w - 24.f);
                detail->setMaxLines(0);
                detail->measure(r);
                detail->setPosition(12.f, cy);
                cy += detail->height() + 8.f;
            }
        }
        drawActionBtn(*sb.body, r, 0.f, cy, w, "打开快捷键速查", "icons/keyboard.svg",
                      {HitAction::OpenShortcuts}, false, bool(controls.onOpenShortcuts));
        cy += 42.f;

        auto prune = [&](float cutY) {
            erase_if(regions, [&](const HitRegion &hr) { return hr.rect.y >= originY && hr.rect.y >= cutY; });
        };
        return shell.finishSection(sb, cy > 0.f ? max(0.f, cy - 6.f) : 0.f, viewH, prune, originX, originY);
    }

    bool matches(string_view key, string_view q, const SystemSnapshot &snap) const {
        if (key == "displays" && snap.pendingDisplayConfirm)
            return true;
        if (key == "input")
            return ranges::any_of(inputKeywords, [&](const auto &terms) {
                return matchesInput(q, terms, snap.input.cursorTheme);
            });
        if (q.contains(' ')) {
            istringstream words{string(q)};
            string term;
            while (words >> term)
                if (!matches(key, term, snap))
                    return false;
            return true;
        }
        if (q == "@modified")
            return false;
        auto has = [&](string_view text) { return matchFolded(q, text); };
        if (key == "portals")
            return has("portal 路由 xdg-desktop-portal 恢复备份 重启 默认后端 接口") ||
                ranges::any_of(snap.portalRoutes, [&](const auto &rt) {
                    return has(rt.label) || has(rt.interfaceKey) || has(portalValue(rt));
                });
        if (key == "services")
            return has("会话服务 polkit 重启 刷新状态 systemd service") || ranges::any_of(snap.services, [&](const auto &u) { return has(u.label) || has(u.unit); });
        if (key == "displays")
            return has("显示器 输出 分辨率与刷新率 缩放比例 旋转与翻转 位置 可变刷新率 vrr display output") ||
                ranges::any_of(snap.outputs, [&](const auto &o) { return has(o.name) || has(o.make) || has(o.model); });
        if (key == "layout")
            return has("重载 niri 配置 布局 窗口间隙 焦点环宽度 边框宽度 高亮当前窗口边框 所有窗口显示边框 聚焦列居中 layout gaps focus-ring border");
        if (key == "shortcuts")
            return has("快捷键速查 binds shortcuts niri") || ranges::any_of(snap.shortcuts, [&](const auto &sc) {
                return has(sc.sequence) || has(sc.title) || has(sc.detail);
            });
        return false;
    }

    float build(Node &body, Renderer &r, float viewH, string_view foldedQ, float startY) {
        col = shell.colors();
        originX = 0.f;
        buildOriginY = shell.topChromeHeight() - shell.scrollY();
        originY = buildOriginY;
        activeMenuRect = {};
        activeMenuCount = 0;

        auto *s = svc();
        if (!s) {
            shell.drawLine(body, r, "系统控制服务未初始化", 20.f, startY + 40.f, kContentW - 40.f, 13.f, FontWeight::Normal,
                           true);
            return startY + 64.f;
        }

        const auto &snap = s->snapshot();
        float y = startY;

        if (snap.pendingDisplayConfirm) {
            if (!shell.isSectionExpanded(pageIdx, "displays"))
                shell.setSectionExpanded(pageIdx, "displays", true, false);
            if (!showingDisplayConfirm)
                pendingFocusSection = "displays";
        }
        showingDisplayConfirm = snap.pendingDisplayConfirm;

        if (snap.lastError && !snap.lastStatus.empty() && !foldedQ.contains("@modified")) {
            auto *message = label(body, snap.lastStatus, 12.f, col.errorCol);
            message->setMaxWidth(kContentW - 16.f);
            message->setMaxLines(0);
            message->measure(r);
            message->setPosition(8.f, y + 10.f);
            shell.registerWave(message, 8.f, y + 10.f);
            y += message->height() + 20.f;
        }

        const auto &order = shell.sectionOrder(pageIdx);
        for (const auto &secKey : order) {
            if (secKey != "portals" && secKey != "displays" && secKey != "input" &&
                secKey != "layout" && secKey != "shortcuts" && secKey != "services")
                continue;
            if (!foldedQ.empty()) {
                const bool found = matches(secKey, foldedQ, snap);
                shell.setSectionSearchMatched(pageIdx, secKey, found);
                if (!found)
                    continue;
            }
            if (secKey == "portals")
                y = buildPortalsSection(body, r, y, viewH, snap);
            else if (secKey == "services")
                y = buildServicesSection(body, r, y, viewH, snap);
            else if (secKey == "displays")
                y = buildDisplaysSection(body, r, y, viewH, snap);
            else if (secKey == "input")
                y = buildInputSection(body, r, y, viewH, snap);
            else if (secKey == "layout")
                y = buildLayoutSection(body, r, y, viewH, snap);
            else if (secKey == "shortcuts")
                y = buildShortcutsSection(body, r, y, viewH, snap);
        }

        return y == startY ? 0.f : y;
    }

    void clearOverlayNodes() {
        previousRegions = std::move(regions);
        regions.clear();
    }

    void onPrepareBegin(bool &movingOut, bool &needRebuild) {
        if (dropdown.advance(col.reduce)) {
            movingOut = true;
            needRebuild = true;
        }
        for (Tween *sl : {&outputSlide, &tpAccelSlide, &mouseAccelSlide, &centerSlide}) {
            if (sl->current != sl->to) {
                movingOut |= sl->advance(barFillSettle, col.reduce);
                needRebuild = true;
            }
        }
    }

    void onAfterRebuild() {
        const float nextOy = shell.topChromeHeight() - shell.scrollY();
        const float deltaY = nextOy - buildOriginY;
        if (fabsf(deltaY) > 0.01f) {
            for (auto &reg : regions)
                reg.rect.y += deltaY;
            if (activeMenuRect.w > 0.f)
                activeMenuRect.y += deltaY;
        }
        for (auto &old : previousRegions) {
            if (!old.level.current && !old.level.to && !old.slider.track)
                continue;
            auto it = ranges::find(regions, old.action, &HitRegion::action);
            if (it != regions.end()) {
                it->level = old.level;
                if (it->slider.track)
                    it->slider.follow(old.slider, col.reduce);
            }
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
            if (reg.slider.track) {
                movingOut |= reg.slider.draw(reg.pulse, col.look, red || closing);
                continue;
            }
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

    void updateSliderDraft(const HitAction &a, const SRect &r) {
        auto *cn = shell.contentNode();
        if (!cn)
            return;
        const float localX = px - cn->x();
        constexpr float rangePad = 8.f;
        const float frac = unit((localX - (r.x + rangePad)) / max(1.f, r.w - 2.f * rangePad));
        const double nextVal = quantizeSlider(a.key, frac);
        if (!dragSlider || fabs(nextVal - dragDraft) > 1e-6) {
            dragDraft = nextVal;
            shell.markDirty();
        }
    }

    void commitSliderValue(const HitAction &a, double val) {
        auto *s = svc();
        if (!s)
            return;
        const auto &snap = s->snapshot();
        if (a.key == "outputScale") {
            editDisplay(a.extra, [&](auto &out) { out.scale = round(val * 100.0) / 100.0; });
        } else if (a.key == "repeatDelay" || a.key == "repeatRate" || a.key == "touchpadAccel" ||
                   a.key == "mouseAccel" || a.key == "cursorSize") {
            auto next = snap.input;
            if (a.key == "repeatDelay")
                next.repeatDelay = int(llround(val));
            else if (a.key == "repeatRate")
                next.repeatRate = int(llround(val));
            else if (a.key == "touchpadAccel")
                next.touchpadAccelSpeed = round(val * 10.0) / 10.0;
            else if (a.key == "mouseAccel")
                next.mouseAccelSpeed = round(val * 10.0) / 10.0;
            else if (a.key == "cursorSize")
                next.cursorSize = int(llround(val));
            s->updateInput(next);
        } else if (a.key == "gaps" || a.key == "focusRingWidth" || a.key == "borderWidth") {
            auto next = snap.layout;
            if (a.key == "gaps")
                next.gaps = int(llround(val));
            else if (a.key == "focusRingWidth")
                next.focusRingWidth = int(llround(val));
            else if (a.key == "borderWidth")
                next.borderWidth = int(llround(val));
            s->updateLayout(next);
        }
    }

    void invokeAction(const HitAction &a) {
        auto *s = svc();
        if (!s)
            return;
        const auto &snap = s->snapshot();

        switch (a.kind) {
        case HitAction::DropdownToggle:
            portalFocus = -1;
            dropdown.toggle(a.key, a.intVal, int(llround(a.dblVal)), col.reduce);
            shell.markDirty();
            break;
        case HitAction::PortalPick:
            dropdown.close(col.reduce);
            shell.markDirty();
            for (const auto &route : snap.portalRoutes) {
                if (route.interfaceKey == a.key && !snap.busy &&
                    find(route.candidates.begin(), route.candidates.end(), a.extra) != route.candidates.end()) {
                    if (route.currentChain == a.extra)
                        portalDraft.erase(a.key);
                    else
                        portalDraft[a.key] = a.extra;
                    break;
                }
            }
            break;
        case HitAction::ApplyPortals:
            s->applyPortalRoutes(exchange(portalDraft, {}));
            shell.markDirty();
            break;
        case HitAction::CancelPortals:
            portalDraft.clear();
            shell.markDirty();
            break;
        case HitAction::ToggleOverrides:
            showOverrides = !showOverrides;
            dropdown.jumpClosed();
            shell.markDirty();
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
            if (dropdown.isOpen() && dropdown.openId.starts_with("display:"))
                dropdown.close(col.reduce);
            shell.markDirty();
            break;
        case HitAction::OutputModePick:
            dropdown.close(col.reduce);
            editDisplay(a.key, [&](auto &out) { out.currentMode = a.intVal; });
            break;
        case HitAction::OutputTransformPick:
            dropdown.close(col.reduce);
            editDisplay(a.key, [&](auto &out) { out.transform = a.extra; });
            break;
        case HitAction::OutputPosStep:
            editDisplay(a.key, [&](auto &out) { (a.extra == "x" ? out.logicalX : out.logicalY) = a.intVal; });
            break;
        case HitAction::OutputPosReset:
            editDisplay(a.key, [](auto &out) { out.logicalX = out.logicalY = 0; });
            break;
        case HitAction::OutputVrrToggle:
            editDisplay(a.key, [&](auto &out) { out.vrrEnabled = a.intVal != 0; });
            break;
        case HitAction::OutputPowerToggle:
            editDisplay(a.key, [&](auto &out) { out.enabled = a.intVal != 0; });
            break;
        case HitAction::ApplyDisplays: {
            vector<NiriOutputInfo> targets;
            for (auto &[_, out] : displayDraft)
                targets.push_back(std::move(out));
            displayDraft.clear();
            s->applyDisplayChanges(std::move(targets));
            shell.markDirty();
            break;
        }
        case HitAction::CancelDisplays:
            displayDraft.clear();
            shell.markDirty();
            break;
        case HitAction::DisplayConfirm:
            s->confirmDisplayChange();
            break;
        case HitAction::DisplayRevert:
            s->revertDisplayChange();
            break;
        case HitAction::Slider:
            break;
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
            else if (a.key == "touchpadDisabledOnExternalMouse")
                next.touchpadDisabledOnExternalMouse = !next.touchpadDisabledOnExternalMouse;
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
        case HitAction::CursorThemePick: {
            dropdown.close(col.reduce);
            auto next = snap.input;
            next.cursorTheme = a.key;
            s->updateInput(next);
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
        case HitAction::Refresh:
            s->refresh();
            break;
        case HitAction::ReloadNiri:
            if (!snap.pendingDisplayConfirm)
                s->reloadNiriConfig();
            break;
        case HitAction::OpenShortcuts:
            if (controls.onOpenShortcuts)
                controls.onOpenShortcuts();
            break;
        case HitAction::ConfigErrorDetails:
            showConfigError = !showConfigError;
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
        {"displays", "显示器", "icons/desktop.svg"},
        {"input", "输入与光标", "icons/keyboard.svg"},
        {"layout", "Niri 布局", "icons/layout.svg"},
        {"shortcuts", "快捷键", "icons/niri.svg"},
        {"portals", "Portal", "icons/globe.svg"},
        {"services", "会话服务", "icons/control-center.svg"},
    };
}

string SystemPage::badge() const {
    auto *s = d->svc();
    if (!s)
        return {};
    const auto &snap = s->snapshot();
    if (snap.pendingDisplayConfirm)
        return to_string(snap.pendingSecondsLeft) + "s";
    return {};
}

float SystemPage::build(Node &body, Renderer &r, float viewH, string_view foldedQuery, float startY) {
    return d->build(body, r, viewH, foldedQuery, startY);
}

void SystemPage::clearOverlayNodes() { d->clearOverlayNodes(); }
void SystemPage::onPrepareBegin(bool &moving, bool &needRebuild) { d->onPrepareBegin(moving, needRebuild); }
void SystemPage::onAfterRebuild() { d->onAfterRebuild(); }
void SystemPage::updateOverlays(float topChromeH, float viewH, bool &moving) {
    d->updateOverlays(topChromeH, viewH, moving);
}

void SystemPage::onSectionCollapsed(string_view secKey) {
    if (!d->dropdown.isOpen())
        return;
    if ((secKey == "portals" && d->dropdown.openId.starts_with("portal:")) ||
        (secKey == "displays" && d->dropdown.openId.starts_with("display:")) ||
        (secKey == "input" && d->dropdown.openId.starts_with("input:"))) {
        d->dropdown.close(d->col.reduce);
        d->shell.markDirty();
    }
}

bool SystemPage::hasDropdownOpen() const { return d->dropdown.isOpen(); }

void SystemPage::dismissDropdown() {
    if (!d->dropdown.isOpen())
        return;
    d->dropdown.close(d->col.reduce);
    d->shell.markDirty();
}

void SystemPage::onOpen() {
    d->outputSlideInit = d->tpAccelSlideInit = d->mouseAccelSlideInit = d->centerSlideInit = false;
    d->dropdown.jumpClosed();
    d->dragSlider.reset();
    if (auto *s = d->svc())
        s->refresh();
}

void SystemPage::onClose() {
    d->showingDisplayConfirm = false;
    d->portalDraft.clear();
    d->displayDraft.clear();
    d->px = d->py = -1.f;
    d->pressed.reset();
    d->dragSlider.reset();
    d->flash.reset();
    d->dropdown.jumpClosed();
}

void SystemPage::onLookChanged(const SidebarColors &colors) {
    d->col = colors;
}

void SystemPage::onDataChanged() {
    d->shell.markDirty();
}

bool SystemPage::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float /*viewH*/) {
    using P = PointerEvent::Type;
    d->px = e.sx;
    d->py = e.sy;

    if (e.type == P::Motion || e.type == P::Enter) {
        if (d->dragSlider) {
            d->updateSliderDraft(*d->dragSlider, d->dragRect);
            return true;
        }
        d->shell.requestUpdate();
        return d->hitAt(contentX, topChromeH) != nullptr;
    }

    if (e.type == P::Button && e.button == BTN_LEFT) {
        const auto *h = d->hitAt(contentX, topChromeH);
        if (e.pressed) {
            if (d->dropdown.isOpen()) {
                const bool onPick = h && (h->action.kind == HitAction::PortalPick ||
                                          h->action.kind == HitAction::OutputModePick ||
                                          h->action.kind == HitAction::OutputTransformPick ||
                                          h->action.kind == HitAction::CursorThemePick);
                const bool onToggle = h && h->action.kind == HitAction::DropdownToggle;
                const bool inMenu = d->activeMenuRect.contains(e.sx - contentX, e.sy);
                if (!onPick && !onToggle && !inMenu) {
                    d->dropdown.close(d->col.reduce);
                    d->pressed.reset();
                    d->shell.markDirty();
                    return true;
                }
            }
            d->pressed = h ? optional<HitAction>(h->action) : nullopt;
            if (h && h->action.kind == HitAction::Slider) {
                d->dragSlider = h->action;
                d->dragRect = h->rect;
                d->updateSliderDraft(h->action, h->rect);
                return true;
            }
            d->shell.requestUpdate();
            return h != nullptr;
        }
        if (d->dragSlider) {
            d->updateSliderDraft(*d->dragSlider, d->dragRect);
            const HitAction act = *d->dragSlider;
            const double finalVal = d->dragDraft;
            d->dragSlider.reset();
            d->pressed.reset();
            d->commitSliderValue(act, finalVal);
            return true;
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

bool SystemPage::handleWheel(float delta, float sx, float sy, float contentX, float /*topChromeH*/) {
    if (!d->dropdown.isOpen())
        return false;
    const float lx = sx - contentX;
    if (d->activeMenuRect.contains(lx, sy) && d->activeMenuCount > ui_controls::kDropdownMaxVisible) {
        if (d->dropdown.scrollWheel(delta, d->activeMenuCount))
            d->shell.markDirty();
        return true;
    }
    d->dropdown.close(d->col.reduce);
    d->shell.markDirty();
    return false;
}

bool SystemPage::handleKey(const KeyboardEvent &e) {
    if (!e.pressed || !d->dropdown.openId.starts_with("portal:") || !d->svc() || !d->activeMenuCount)
        return false;
    const auto &snap = d->svc()->snapshot();
    for (const auto &route : snap.portalRoutes) {
        if (d->dropdown.openId != "portal:" + route.interfaceKey || snap.busy)
            continue;
        const auto &opts = route.candidates;
        const int count = int(opts.size());
        if (count < 2)
            return false;
        int &focus = d->portalFocus;
        if (e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Down) {
            if (focus < 0) {
                const auto current = find(opts.begin(), opts.end(), d->portalValue(route));
                focus = current == opts.end() ? -1 : int(current - opts.begin());
            }
            focus = clamp(focus + (e.sym == XKB_KEY_Up ? -1 : 1), 0, count - 1);
            d->dropdown.firstOption = clamp(d->dropdown.firstOption, max(0, focus + 1 - ui_controls::kDropdownMaxVisible), focus);
            d->shell.markDirty();
            return true;
        }
        if ((e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) && focus >= 0 && focus < count) {
            d->invokeAction({HitAction::PortalPick, route.interfaceKey, opts[size_t(focus)], focus});
            return true;
        }
    }
    return false;
}

void SystemPage::onPointerLeave() {
    d->px = d->py = -1.f;
    d->pressed.reset();
    if (d->dragSlider) {
        const HitAction act = *d->dragSlider;
        const double finalVal = d->dragDraft;
        d->dragSlider.reset();
        d->commitSliderValue(act, finalVal);
    }
    d->shell.requestUpdate();
}

} // namespace sidebar
