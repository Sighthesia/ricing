#include "right_sidebar_impl.h"

using namespace std;
using namespace lazer;
using namespace sidebar;

namespace {
string shortenUrl(string_view url) {
    string s(url);
    if (s.starts_with("https://"))
        s.erase(0, 8);
    else if (s.starts_with("http://"))
        s.erase(0, 7);
    if (s.size() > 34)
        s = s.substr(0, 18) + "…" + s.substr(s.size() - 12);
    return s;
}

string profileKindLabel(string_view kind) {
    if (kind == "wifi") return "Wi-Fi";
    if (kind == "ethernet") return "有线";
    if (kind == "wireguard") return "WireGuard";
    if (kind == "vpn") return "VPN";
    return string(kind);
}
} // namespace

// ============================================================================
// 1. AUDIO PAGE (output + ports, input + ports, apps playback+capture, config)
// ============================================================================
float RightSidebar::Impl::buildAudio(Node &body, Renderer &r, float viewH) {
    if (!host.audio) {
        auto sb = beginSection(body, r, 0.f, "output", "输出", "../bar/icons/volume.svg");
        alignText(r, *label(*sb.body, "音频服务未启用", 12.f, secondary), (kSectionW - 20.f) / 2.f, 20.f, true);
        return finishSection(sb, 40.f, viewH);
    }
    auto &audio = *host.audio;
    vector<const Audio::Device *> sinks, sources, streams, captures;
    const Audio::Device *activeSink = nullptr, *activeSource = nullptr;
    for (const auto &d : audio.devices) {
        if (d.kind == Audio::Output) {
            sinks.push_back(&d);
            if (d.active)
                activeSink = &d;
        } else if (d.kind == Audio::Input) {
            sources.push_back(&d);
            if (d.active)
                activeSource = &d;
        } else if (d.kind == Audio::Stream) {
            streams.push_back(&d);
        } else if (d.kind == Audio::CaptureStream) {
            captures.push_back(&d);
        }
    }
    if (!activeSink && !sinks.empty())
        activeSink = sinks.front();
    if (!activeSource && !sources.empty())
        activeSource = sources.front();

    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    auto renderDeviceControl = [&](SectionBuild &sb, const Audio::Device *activeDev,
                                   const vector<const Audio::Device *> &list, string_view volLabel,
                                   string_view emptyMsg) -> float {
        float cy = 0.f;
        const int vol = activeDev ? activeDev->volume : 0;
        const bool muted = activeDev ? activeDev->muted : false;
        splitSliderRow(*sb.body, r, 0.f, cy, innerW, volLabel, pctText(vol), clamp(vol / 150.f, 0.f, 1.f),
                       activeDev ? SAction{SAction::Volume, 0, activeDev->kind, activeDev->id} : SAction{SAction::Volume},
                       vol, muted, activeDev && activeDev->volumeWritable);
        cy += 58.f;
        toggleRow(*sb.body, r, 0.f, cy, innerW, "静音", muted,
                  activeDev ? SAction{SAction::Mute, 0, activeDev->kind, activeDev->id} : SAction{SAction::Mute},
                  activeDev != nullptr);
        cy += 50.f;
        if (list.empty()) {
            alignText(r, *label(*sb.body, emptyMsg, 11.f, secondary), innerW / 2.f, cy + 12.f, true);
            cy += 26.f;
        } else {
            for (const auto *d : list) {
                selectableRow(*sb.body, r, 0.f, cy, innerW, d->title.empty() ? d->name : d->title, pctText(d->volume),
                              d->active, {SAction::Device, 0, d->kind, d->id});
                cy += 42.f;
            }
        }
        // Hardware port switcher when active device exposes multiple ports
        if (activeDev && activeDev->ports.size() > 1) {
            line(*sb.body, r, "音频端口", 4.f, cy + 10.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
            cy += 22.f;
            for (const auto &port : activeDev->ports) {
                const bool sel = (port.name == activeDev->activePort);
                const string meta = port.available ? "" : "未插入";
                selectableRow(*sb.body, r, 0.f, cy, innerW, port.description.empty() ? port.name : port.description,
                              meta, sel, {SAction::PortSelect, 0, activeDev->kind, activeDev->id, port.name},
                              port.available ? optional<Color>(sel ? accent : secondary) : optional<Color>(secondary));
                cy += 42.f;
            }
        }
        return cy > 0.f ? cy - 6.f : 0.f;
    };

    auto renderStreamRow = [&](Node &parent, float cy, const Audio::Device *d,
                               const vector<const Audio::Device *> &targets, bool isCapture) -> float {
        const float rowH = d->mediaName.empty() ? 66.f : 80.f;
        place(*box(parent, cardBg, 6.f), 0.f, cy, innerW, rowH);
        const bool canRoute = targets.size() > 1;
        string targetLabel;
        for (const auto *t : targets) {
            if (t->id == d->sinkId) {
                targetLabel = t->title.empty() ? t->name : t->title;
                break;
            }
        }
        const float routeW = canRoute ? 96.f : 0.f;
        const string title = d->title.empty() ? d->name : d->title;
        line(parent, r, title, 42.f, cy + 15.f, max(40.f, innerW - 96.f - routeW), 12.f, FontWeight::Bold);
        if (!d->mediaName.empty())
            line(parent, r, d->mediaName, 42.f, cy + 31.f, max(40.f, innerW - 56.f), 10.f, FontWeight::Normal, true);
        if (canRoute) {
            const float chipX = innerW - 46.f - routeW;
            place(*box(parent, look.track, 4.f), chipX, cy + 5.f, routeW, 20.f);
            addAction(parent, {chipX, cy + 5.f, routeW, 20.f},
                      {SAction::OpenRouteDrawer, isCapture ? 1 : 0, d->kind, d->id, title}, 4.f);
            line(parent, r, targetLabel.empty() ? "路由" : targetLabel, chipX + 6.f, cy + 15.f, routeW - 12.f, 10.f,
                 FontWeight::SemiBold, true);
        }
        monoLine(parent, r, pctText(d->volume), innerW - 8.f, cy + 15.f, 40.f, 11.f, FontWeight::SemiBold, d->muted,
                 nullopt, true);
        const float slY = d->mediaName.empty() ? (cy + 32.f) : (cy + 46.f);
        addAction(parent, {6.f, slY - 4.f, 30.f, 34.f}, {SAction::Mute, 0, d->kind, d->id}, 4.f);
        glyph(parent, r, isCapture ? (d->muted ? "microphone-off" : "microphone") : volGlyph(d->muted, d->volume),
              21.f, slY + 13.f, 15.f, d->muted ? secondary : inkColor);
        const float slW = max(1.f, innerW - 50.f);
        const float fillW = 8.f + clamp(d->volume / 150.f, 0.f, 1.f) * max(0.f, slW - 16.f);
        if (d->volumeWritable)
            addAction(parent, {42.f, slY, slW, 26.f}, {SAction::Volume, 0, d->kind, d->id}, 4.f);
        auto *track = child<Node>(parent);
        place(*track, 42.f, slY, slW, 26.f);
        track->setTransformOrigin(slW / 2.f, 13.f);
        place(*box(*track, look.track, 4.f), 0.f, 0.f, slW, 26.f);
        auto *fill = box(*track, d->muted ? secondary : accent, 4.f);
        place(*fill, 0.f, 0.f, fillW, 26.f);
        place(*box(*track, d->muted ? secondary : look.sliderThumb, 5.f),
              clamp(fillW - 5.f, 0.f, max(0.f, slW - 10.f)), 0.f, 10.f, 26.f);
        if (d->volumeWritable)
            regions.back().slider = {track, fill, d->volume};
        return rowH + 6.f;
    };

    for (const string &secKey : sectionOrders[1]) {
        if (secKey == "output") {
            const string sum = activeSink ? pctText(activeSink->volume) : "";
            auto sb = beginSection(body, r, y, "output", "输出", "../bar/icons/volume.svg", sum, nullopt, true);
            const float bh = renderDeviceControl(sb, activeSink, sinks, "输出音量",
                                                 audio.connected ? "暂无输出设备" : "音频服务未连接");
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "input") {
            const string sum = activeSource ? pctText(activeSource->volume) : "";
            auto sb = beginSection(body, r, y, "input", "输入", "icons/chat.svg", sum, nullopt, true);
            const float bh = renderDeviceControl(sb, activeSource, sources, "输入音量", "暂无输入设备");
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "apps") {
            const int cnt = int(streams.size() + captures.size());
            auto sb = beginSection(body, r, y, "apps", "应用音量", "icons/apps.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            if (streams.empty() && captures.empty()) {
                alignText(r, *label(*sb.body, "暂无活跃应用音频流", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                if (!streams.empty()) {
                    line(*sb.body, r, "正在播放", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                    cy += 20.f;
                    for (const auto *d : streams)
                        cy += renderStreamRow(*sb.body, cy, d, sinks, false);
                }
                if (!captures.empty()) {
                    line(*sb.body, r, "正在录制", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                    cy += 20.f;
                    for (const auto *d : captures)
                        cy += renderStreamRow(*sb.body, cy, d, sources, true);
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "config") {
            auto sb = beginSection(body, r, y, "config", "声卡配置", "icons/settings.svg");
            float cy = 0.f;
            if (audio.cards.empty()) {
                alignText(r, *label(*sb.body, "暂无可配置的声卡", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                for (const auto &card : audio.cards) {
                    line(*sb.body, r, card.title.empty() ? card.name : card.title, 4.f, cy + 10.f, innerW - 8.f, 12.f,
                         FontWeight::SemiBold);
                    cy += 22.f;
                    for (const auto &prof : card.profiles) {
                        if (!prof.available && prof.name != card.activeProfile && prof.name != "off")
                            continue;
                        const bool sel = (prof.name == card.activeProfile);
                        selectableRow(*sb.body, r, 0.f, cy, innerW,
                                      prof.description.empty() ? prof.name : prof.description, "", sel,
                                      {SAction::CardProfileSelect, 0, Audio::Output, card.id, prof.name});
                        cy += 40.f;
                    }
                    cy += 4.f;
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        }
    }
    return y;
}

// ============================================================================
// 2. NETWORK PAGE (Active Link Hero + wifi, wired, profiles + Profile Drawer)
// ============================================================================
float RightSidebar::Impl::buildNetwork(Node &body, Renderer &r, float viewH) {
    const auto &n = host.devices.network;
    const bool wired = n.known ? n.ethernetConnected : host.status.network == "ethernet";
    const bool wifiOn = n.known ? n.wifiEnabled : host.status.network == "wifi";
    const bool wifiUp = n.known ? n.wifiConnected : host.status.network == "wifi";
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Active Link Hero Card (pinned at top of Network page)
    if (wired || wifiUp || !n.ip.empty()) {
        string dnsJoined;
        for (size_t i = 0; i < min<size_t>(n.dns.size(), 2); ++i) {
            if (i)
                dnsJoined += ", ";
            dnsJoined += n.dns[i];
        }
        const float heroH = 44.f + (!n.ip.empty() ? 18.f : 0.f) + (!n.gateway.empty() ? 18.f : 0.f) +
                            (!dnsJoined.empty() ? 18.f : 0.f) + 10.f;
        auto *hero = child<Node>(body);
        place(*hero, kSectionX, y, kSectionW, heroH);
        place(*box(*hero, cardBg, 6.f), 0.f, 0.f, kSectionW, heroH);
        const string title = wired          ? (n.ethernetName.empty() ? "有线已连接" : n.ethernetName)
                             : n.connecting ? ("正在连接 " + n.connectingTo)
                                            : (n.activeSsid.empty() ? "Wi-Fi 已连接" : n.activeSsid);
        sidebarSvg(*hero, r, wired ? "../bar/icons/network-wired.svg" : "../bar/icons/wifi.svg", 16.f, accent)
            ->setPosition(12.f, 12.f);
        line(*hero, r, title, 36.f, 20.f, kSectionW - 110.f, 13.f, FontWeight::Bold);
        if (!n.activeDevice.empty())
            monoLine(*hero, r, n.activeDevice, kSectionW - 12.f, 20.f, 80.f, 10.f, FontWeight::Normal, true, nullopt,
                     true);
        float hy = 38.f;
        if (!n.ip.empty()) {
            kvRow(*hero, r, 12.f, hy, kSectionW - 24.f, "IPv4", n.ip, true);
            hy += 18.f;
        }
        if (!n.gateway.empty()) {
            kvRow(*hero, r, 12.f, hy, kSectionW - 24.f, "网关", n.gateway, true);
            hy += 18.f;
        }
        if (!dnsJoined.empty()) {
            kvRow(*hero, r, 12.f, hy, kSectionW - 24.f, "DNS", dnsJoined, true);
        }
        registerWave(hero, kSectionX, y);
        y += heroH + kSectionGap;
    }

    for (const string &secKey : sectionOrders[2]) {
        if (secKey == "wifi") {
            const string sum = wifiUp ? (to_string(n.signal) + "%") : (wifiOn ? "已开启" : "已关闭");
            auto sb = beginSection(body, r, y, "wifi", "Wi-Fi", "../bar/icons/wifi.svg", sum,
                                   wifiUp ? optional<Color>(accent) : nullopt, true);
            float cy = 0.f;
            toggleRow(*sb.body, r, 0.f, cy, innerW, "Wi-Fi", wifiOn, {SAction::WifiToggle},
                      n.wifiAvailable || !n.known);
            cy += 50.f;

            // Error banner + Forget saved profile & retry
            if (!n.wifiError.empty()) {
                const bool canForget = !n.wifiErrorSsid.empty();
                const float errH = canForget ? 82.f : 42.f;
                auto *eb = box(*sb.body, withAlpha(errorCol, 0.14f), 6.f);
                eb->setBorder(withAlpha(errorCol, 0.45f), 1.f);
                place(*eb, 0.f, cy, innerW, errH);
                line(*sb.body, r, n.wifiError, 10.f, cy + 19.f, innerW - 44.f, 11.f, FontWeight::SemiBold, false,
                     errorCol);
                addAction(*sb.body, {innerW - 30.f, cy + 4.f, 26.f, 28.f}, {SAction::WifiErrorDismiss}, 4.f);
                svg(*sb.body, r, "close.svg", 12.f, errorCol)->setPosition(innerW - 23.f, cy + 12.f);
                if (canForget) {
                    actionButton(*sb.body, r, 8.f, cy + 38.f, innerW - 16.f, "忘记已保存配置并重试", "undo.svg",
                                 {SAction::WifiErrorForgetRetry, 0, Audio::Output, 0, n.wifiErrorSsid}, false, true,
                                 false, true);
                }
                cy += errH + 6.f;
            }

            // Inline Password Drawer
            if (!wifiPromptSsid.empty()) {
                const float pwH = 104.f;
                auto *pc = box(*sb.body, cardBg, 6.f);
                pc->setBorder(accent, 1.f);
                place(*pc, 0.f, cy, innerW, pwH);
                line(*sb.body, r, "连接 " + wifiPromptSsid, 10.f, cy + 14.f, innerW - 20.f, 11.f, FontWeight::SemiBold);
                textFieldRow(*sb.body, r, 10.f, cy + 26.f, innerW - 20.f, TextField::WifiPassword, wifiPassword,
                             "输入 Wi-Fi 密码…", true);
                const float hw = (innerW - 26.f) / 2.f;
                actionButton(*sb.body, r, 10.f, cy + 64.f, hw, "连接", "check.svg", {SAction::WifiPwSubmit}, true,
                             !wifiPassword.empty());
                actionButton(*sb.body, r, 16.f + hw, cy + 64.f, hw, "取消", "close.svg", {SAction::WifiPwCancel});
                cy += pwH + 6.f;
            }

            // Inline Hidden Wi-Fi Form Drawer
            if (hiddenWifiOpen) {
                const float hh = 144.f;
                auto *hc = box(*sb.body, cardBg, 6.f);
                hc->setBorder(accent, 1.f);
                place(*hc, 0.f, cy, innerW, hh);
                line(*sb.body, r, "加入隐藏无线网络", 10.f, cy + 14.f, innerW - 20.f, 11.f, FontWeight::SemiBold);
                textFieldRow(*sb.body, r, 10.f, cy + 26.f, innerW - 20.f, TextField::HiddenSsid, hiddenSsid,
                             "网络名称 (SSID)");
                textFieldRow(*sb.body, r, 10.f, cy + 66.f, innerW - 20.f, TextField::HiddenPassword, hiddenPassword,
                             "密码（开放网络留空）", true);
                const float hw = (innerW - 26.f) / 2.f;
                actionButton(*sb.body, r, 10.f, cy + 104.f, hw, "加入", "check.svg", {SAction::HiddenSubmit}, true,
                             !hiddenSsid.empty());
                actionButton(*sb.body, r, 16.f + hw, cy + 104.f, hw, "取消", "close.svg", {SAction::HiddenCancel});
                cy += hh + 6.f;
            }

            if (wifiOn) {
                if (n.networks.empty()) {
                    alignText(r, *label(*sb.body, n.scanning ? "正在扫描…" : "暂无可用无线网络", 11.f, secondary),
                              innerW / 2.f, cy + 14.f, true);
                    cy += 30.f;
                } else {
                    for (const auto &net : n.networks) {
                        const bool showForget = net.saved;
                        const float mainW = showForget ? (innerW - 40.f) : innerW;
                        string meta = (n.connecting && n.connectingTo == net.ssid) ? "连接中…"
                                                                                   : (to_string(net.signal) + "%");
                        if (!net.rate.empty() && !(n.connecting && n.connectingTo == net.ssid))
                            meta += " · " + net.rate;
                        if (net.secured && !net.saved)
                            meta += " · 加密";
                        selectableRow(*sb.body, r, 0.f, cy, mainW, net.ssid, meta, net.connected,
                                      {net.connected ? SAction::WifiDisconnect : SAction::WifiConnect,
                                       (net.secured && !net.saved) ? 1 : 0, Audio::Output, 0, net.ssid});
                        if (showForget) {
                            place(*box(*sb.body, cardBg, 6.f), innerW - 36.f, cy, 36.f, 36.f);
                            addAction(*sb.body, {innerW - 36.f, cy, 36.f, 36.f},
                                      {SAction::WifiForget, 0, Audio::Output, 0, net.ssid}, 6.f);
                            svg(*sb.body, r, "close.svg", 13.f, secondary)->setPosition(innerW - 24.f, cy + 11.f);
                        }
                        cy += 42.f;
                    }
                }
                const float halfW = (innerW - 6.f) / 2.f;
                actionButton(*sb.body, r, 0.f, cy, halfW, n.scanning ? "正在扫描…" : "扫描设备", "search.svg",
                             {SAction::WifiScan}, n.scanning, true, n.scanning);
                actionButton(*sb.body, r, halfW + 6.f, cy, halfW, "加入隐藏网络", "widget-add.svg",
                             {SAction::HiddenToggle}, hiddenWifiOpen);
                cy += 44.f;
            }
            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        } else if (secKey == "wired") {
            const string sum = wired ? "已连接" : (n.ethernetAvailable ? "未插网线" : "");
            auto sb = beginSection(body, r, y, "wired", "有线网络", "../bar/icons/network-wired.svg", sum,
                                   wired ? optional<Color>(accent) : nullopt);
            float cy = 0.f;
            if (n.wiredPorts.empty()) {
                alignText(r, *label(*sb.body, "未检测到有线网卡", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                for (const auto &port : n.wiredPorts) {
                    // Clean port header strip + distinct cardBg profile rows beneath
                    sidebarSvg(*sb.body, r, port.carrier ? "icons/ethernet.svg" : "icons/plug-off.svg", 14.f,
                               port.connected ? accent : secondary)
                        ->setPosition(4.f, cy + 5.f);
                    line(*sb.body, r, port.device, 24.f, cy + 12.f, innerW - 120.f, 12.f, FontWeight::Bold);
                    const string pState = port.connected ? (!port.ip.empty() ? port.ip : "已连接")
                                                         : (port.carrier ? "已插网线" : "未插网线");
                    monoLine(*sb.body, r, pState, innerW - 4.f, cy + 12.f, 110.f, 10.f, FontWeight::Normal,
                             !port.connected, port.connected ? optional<Color>(accent) : nullopt, true);
                    cy += 26.f;
                    if (port.profiles.empty()) {
                        place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 34.f);
                        line(*sb.body, r, "无已保存的有线配置", 12.f, cy + 17.f, innerW - 24.f, 11.f, FontWeight::Normal,
                             true);
                        cy += 40.f;
                    } else {
                        for (const auto &wp : port.profiles) {
                            const string sub = wp.ip4Method == "manual" ? (wp.addresses.empty() ? "静态" : wp.addresses)
                                                                        : "DHCP";
                            selectableRow(*sb.body, r, 0.f, cy, innerW, wp.name, sub, wp.active,
                                          {SAction::WiredProfileToggle, wp.active ? 0 : 1, Audio::Output, 0, wp.uuid});
                            cy += 40.f;
                        }
                    }
                    cy += 4.f;
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "profiles") {
            const int cnt = int(n.savedProfiles.size());
            auto sb = beginSection(body, r, y, "profiles", "网络配置", "icons/library.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            // VPN / WireGuard quick toggles
            vector<const DeviceState::SavedProfile *> vpns;
            for (const auto &sp : n.savedProfiles)
                if (sp.isVpn)
                    vpns.push_back(&sp);
            if (!vpns.empty()) {
                line(*sb.body, r, "VPN / WireGuard", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                for (const auto *v : vpns) {
                    toggleRow(*sb.body, r, 0.f, cy, innerW, v->name, v->active,
                              {SAction::VpnToggle, v->active ? 0 : 1, Audio::Output, 0, v->uuid});
                    cy += 50.f;
                }
            }
            if (n.savedProfiles.empty()) {
                alignText(r, *label(*sb.body, "暂无已保存的网络配置", 11.f, secondary), innerW / 2.f, cy + 14.f, true);
                cy += 28.f;
            } else {
                line(*sb.body, r, "已保存配置", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                for (const auto &sp : n.savedProfiles) {
                    const string meta = profileKindLabel(sp.kind) + " · " + (sp.ip4Method == "manual" ? "静态" : "DHCP");
                    selectableRow(*sb.body, r, 0.f, cy, innerW - 40.f, sp.name, meta, sp.active,
                                  {SAction::OpenProfileDrawer, 0, Audio::Output, 0, sp.uuid});
                    place(*box(*sb.body, cardBg, 6.f), innerW - 36.f, cy, 36.f, 36.f);
                    addAction(*sb.body, {innerW - 36.f, cy, 36.f, 36.f},
                              {SAction::ProfileDelete, 0, Audio::Output, 0, sp.uuid}, 6.f);
                    svg(*sb.body, r, "close.svg", 13.f, secondary)->setPosition(innerW - 24.f, cy + 11.f);
                    cy += 42.f;
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        }
    }
    return y;
}

// ============================================================================
// 3. BLUETOOTH PAGE (Power+Discoverable + paired, nearby + Detail Drawer)
// ============================================================================
float RightSidebar::Impl::buildBluetooth(Node &body, Renderer &r, float viewH) {
    const auto &bt = host.devices.bluetooth;
    const bool avail = bt.known ? bt.available : host.bluetoothState > 0;
    const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Top controls block (Power + Discoverable + Notice)
    {
        auto *ctrl = child<Node>(body);
        const float ctrlH = avail && on ? 96.f : 86.f;
        place(*ctrl, kSectionX, y, kSectionW, ctrlH);
        const float sx = originX, sy = originY;
        originX = kSectionX;
        originY = sy + y;
        toggleRow(*ctrl, r, 0.f, 0.f, kSectionW, avail ? "蓝牙" : (bt.reason.empty() ? "无蓝牙适配器" : bt.reason),
                  avail && on, {SAction::BtToggle}, avail);
        if (avail && on) {
            toggleRow(*ctrl, r, 0.f, 50.f, kSectionW, "允许被附近设备发现", bt.discoverable,
                      {SAction::BtDiscoverableToggle}, true);
        } else {
            const string msg = bt.blocked ? "蓝牙已被 rfkill 软/硬禁用" : (!avail ? "未检测到蓝牙适配器" : "蓝牙已关闭");
            place(*box(*ctrl, cardBg, 6.f), 0.f, 50.f, kSectionW, 34.f);
            line(*ctrl, r, msg, 12.f, 67.f, kSectionW - 24.f, 11.f, FontWeight::Normal, true);
        }
        originX = sx;
        originY = sy;
        registerWave(ctrl, kSectionX, y);
        y += ctrlH + kSectionGap;
    }

    if (!avail || !on)
        return y;

    vector<const DeviceState::BtDevice *> pairedDevs, nearbyDevs;
    for (const auto &dev : bt.devices) {
        if (dev.connected || dev.paired || dev.trusted || dev.blocked)
            pairedDevs.push_back(&dev);
        else
            nearbyDevs.push_back(&dev);
    }

    auto renderBtList = [&](SectionBuild &sb, const vector<const DeviceState::BtDevice *> &list, string_view emptyMsg,
                            bool isNearby) -> float {
        float cy = 0.f;
        if (list.empty()) {
            alignText(r, *label(*sb.body, emptyMsg, 11.f, secondary), innerW / 2.f, 14.f, true);
            return 28.f;
        }
        for (const auto *dev : list) {
            string meta;
            if (dev->busy)
                meta = "处理中…";
            else if (dev->blocked)
                meta = "已屏蔽";
            else if (dev->connected)
                meta = dev->battery >= 0 ? ("已连接 · " + pctText(dev->battery)) : "已连接";
            else if (dev->paired)
                meta = "已配对";
            else if (int sig = rssiToPercent(dev->rssi); sig >= 0)
                meta = to_string(sig) + "%";
            const string labelTxt = !dev->name.empty() ? dev->name : dev->address;
            selectableRow(*sb.body, r, 0.f, cy, innerW - 40.f, labelTxt, meta, dev->connected,
                          {isNearby ? SAction::BtDevicePair : SAction::BtDeviceConnect, 0, Audio::Output, 0,
                           dev->address});
            // Right chevron button -> opens Bluetooth Device Detail Drawer
            place(*box(*sb.body, cardBg, 6.f), innerW - 36.f, cy, 36.f, 36.f);
            addAction(*sb.body, {innerW - 36.f, cy, 36.f, 36.f},
                      {SAction::OpenBtDrawer, 0, Audio::Output, 0, dev->address}, 6.f);
            svg(*sb.body, r, "chevron-right.svg", 14.f, secondary)->setPosition(innerW - 25.f, cy + 11.f);
            cy += 42.f;
        }
        return cy - 6.f;
    };

    for (const string &secKey : sectionOrders[3]) {
        if (secKey == "paired") {
            auto sb = beginSection(body, r, y, "paired", "已配对设备", "../bar/icons/bluetooth.svg",
                                   pairedDevs.empty() ? "" : to_string(pairedDevs.size()), nullopt, true);
            const float bh = renderBtList(sb, pairedDevs, "暂无已配对设备", false);
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "nearby") {
            auto sb = beginSection(body, r, y, "nearby", "附近设备", "icons/search.svg",
                                   nearbyDevs.empty() ? "" : to_string(nearbyDevs.size()), nullopt, true);
            const float bh = renderBtList(sb, nearbyDevs, bt.scanning ? "正在扫描…" : "暂无附近设备", true);
            y = finishSection(sb, bh, viewH);
        }
    }

    // Bottom Scan button below sections
    {
        auto *scanWrap = child<Node>(body);
        place(*scanWrap, kSectionX, y, kSectionW, 38.f);
        const float sx = originX, sy = originY;
        originX = kSectionX;
        originY = sy + y;
        actionButton(*scanWrap, r, 0.f, 0.f, kSectionW, bt.scanning ? "正在扫描…" : "扫描附近设备", "search.svg",
                     {SAction::BtScan}, bt.scanning, true, bt.scanning);
        originX = sx;
        originY = sy;
        registerWave(scanWrap, kSectionX, y);
        y += 38.f + kSectionGap;
    }
    return y;
}

// ============================================================================
// 4. BATTERY PAGE (Hero + health, history RGBA chart, power w/ ChargeLimit)
// ============================================================================
float RightSidebar::Impl::buildBattery(Node &body, Renderer &r, float viewH) {
    const auto &b = host.devices.battery;
    const bool useHost = b.known && b.available;
    const bool avail = useHost || host.status.battery >= 0;
    const bool ready = useHost ? b.ready : host.status.battery >= 0;
    const int pct = useHost ? b.percent : host.status.battery;
    const bool charging = useHost ? b.charging : host.status.charging;
    const bool full = useHost && b.full;
    const bool plugged = useHost && b.pluggedIn;
    const bool warn = useHost ? (b.low || b.critical) : (pct >= 0 && pct <= 20 && !charging);
    const Color levelColor = (charging || plugged) ? amberCol : warn ? errorCol : accent;
    const string stateText = !avail       ? "无电池"
                             : !ready     ? "读取中"
                             : charging   ? "充电中"
                             : full       ? "已充满"
                             : plugged    ? "已接电源"
                             : b.critical ? "电量极低"
                             : b.low      ? "电量低"
                                          : "放电中";
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Top Hero Card (SystemSidebarBattery.qml: 24px mono %, right state + ±W · dur, 6px bar)
    {
        const float heroH = 66.f;
        auto *hero = child<Node>(body);
        place(*hero, kSectionX, y, kSectionW, heroH);
        place(*box(*hero, cardBg, 6.f), 0.f, 0.f, kSectionW, heroH);
        monoLine(*hero, r, ready && pct >= 0 ? (to_string(pct) + "%") : "--%", 12.f, 25.f, 120.f, 24.f,
                 FontWeight::Bold);
        auto *st = label(*hero, stateText, 11.f, levelColor, FontWeight::SemiBold);
        st->measure(r);
        st->setPosition(round(kSectionW - 12.f - st->width()), 10.f);

        string sub;
        if (avail && ready && !(full && b.rateW <= 0.05) && b.rateW > 0.05)
            sub += string(charging ? "+" : "-") + fmtFixed1(b.rateW) + " W";
        if (avail && ready && !full && b.timeSec > 0) {
            if (!sub.empty())
                sub += " · ";
            sub += fmtDuration(b.timeSec);
        }
        if (!sub.empty())
            monoLine(*hero, r, sub, kSectionW - 12.f, 34.f, 180.f, 10.f, FontWeight::Normal, true, nullopt, true);

        place(*box(*hero, look.track, 3.f), 12.f, 48.f, kSectionW - 24.f, 6.f);
        const float fillW = ready && pct >= 0 ? (kSectionW - 24.f) * clamp(float(pct) / 100.f, 0.f, 1.f) : 0.f;
        if (fillW > 0.f)
            place(*box(*hero, levelColor, 3.f), 12.f, 48.f, fillW, 6.f);
        registerWave(hero, kSectionX, y);
        y += heroH + kSectionGap;
    }

    for (const string &secKey : sectionOrders[4]) {
        if (secKey == "health" && avail) {
            auto sb = beginSection(body, r, y, "health", "电池健康", "../bar/icons/battery-100.svg");
            const float hPct = clamp(float(b.healthPct), 0.f, 100.f);
            const Color hCol = hPct >= 80.f ? greenCol : (hPct >= 60.f ? amberCol : errorCol);
            const float cardH = 162.f;
            place(*box(*sb.body, cardBg, 6.f), 0.f, 0.f, innerW, cardH);
            place(*box(*sb.body, look.track, 2.5f), 10.f, 10.f, innerW - 20.f, 5.f);
            if (hPct > 0.f)
                place(*box(*sb.body, hCol, 2.5f), 10.f, 10.f, (innerW - 20.f) * hPct / 100.f, 5.f);
            float ry = 23.f;
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "健康度", hPct > 0.f ? (fmtFixed1(hPct) + "%") : "—", true,
                  hPct > 0.f ? optional<Color>(hCol) : nullopt);
            ry += 22.f;
            const string capStr = (b.energyFull > 0.0 && b.energyFullDesign > 0.0)
                                      ? (fmtFixed1(b.energyFull) + " / " + fmtFixed1(b.energyFullDesign) + " Wh")
                                      : "—";
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "满电 / 设计容量", capStr, true);
            ry += 22.f;
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "循环次数", b.cycles >= 0 ? to_string(b.cycles) : "—", true);
            ry += 22.f;
            string voltStr = "—";
            if (b.voltage > 0.0) {
                voltStr = fmtFixed2(b.voltage) + " V";
                if (b.voltageMinDesign > 0.0)
                    voltStr += " (" + fmtFixed2(b.voltageMinDesign) + " V)";
            }
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "当前电压", voltStr, true);
            ry += 22.f;
            string vm = b.vendor + ((!b.vendor.empty() && !b.model.empty()) ? " " : "") + b.model;
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "厂商型号", vm.empty() ? "—" : vm, false);
            ry += 22.f;
            kvRow(*sb.body, r, 10.f, ry, innerW - 20.f, "电池类型", b.technology.empty() ? "—" : b.technology, false);
            y = finishSection(sb, cardH, viewH);
        } else if (secKey == "history" && avail) {
            auto sb = beginSection(body, r, y, "history", "电量历史", "icons/system-monitor.svg");
            float cy = 0.f;
            // 6h / 24h / 7d segmented span selector
            static constexpr pair<int, const char *> spans[3] = {{21600, "6 小时"}, {86400, "24 小时"}, {604800, "7 天"}};
            const float btnW = (innerW - 12.f) / 3.f;
            for (int si = 0; si < 3; ++si) {
                const bool sel = (b.historySpanSec == spans[si].first);
                const float bx = float(si) * (btnW + 6.f);
                place(*box(*sb.body, sel ? selectedFill : cardBg, 4.f), bx, cy, btnW, 28.f);
                addAction(*sb.body, {bx, cy, btnW, 28.f}, {SAction::BatterySpan, spans[si].first}, 4.f);
                auto *sl = label(*sb.body, spans[si].second, 11.f, sel ? inkColor : secondary,
                                 sel ? FontWeight::Bold : FontWeight::Normal);
                sl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                alignText(r, *sl, bx + btnW / 2.f, cy + 14.f, true);
            }
            cy += 34.f;

            // Chart card
            const bool hasPts = !b.history.empty();
            const float chartCardH = 192.f + (hasPts ? 34.f : 0.f);
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, chartCardH);
            // Legend row
            place(*box(*sb.body, amberCol, 1.5f), 10.f, cy + 15.f, 8.f, 3.f);
            line(*sb.body, r, "充电中", 22.f, cy + 16.f, 54.f, 10.f, FontWeight::Normal, true);
            place(*box(*sb.body, accent, 1.5f), 74.f, cy + 15.f, 8.f, 3.f);
            line(*sb.body, r, "放电中", 86.f, cy + 16.f, 54.f, 10.f, FontWeight::Normal, true);
            if (hasPts)
                monoLine(*sb.body, r, to_string(b.history.size()) + " 个采样", innerW - 10.f, cy + 16.f, 100.f, 10.f,
                         FontWeight::Normal, true, nullopt, true);

            // Y-axis + Anti-aliased RGBA curve
            const float plotTop = cy + 30.f;
            const float plotH = 148.f;
            const float yAxisW = 32.f;
            const float plotW = max(120.f, innerW - 20.f - yAxisW);
            monoLine(*sb.body, r, "100%", 10.f, plotTop + 8.f, yAxisW, 9.f, FontWeight::Normal, true);
            monoLine(*sb.body, r, "50%", 10.f, plotTop + plotH / 2.f, yAxisW, 9.f, FontWeight::Normal, true);
            monoLine(*sb.body, r, "0%", 10.f, plotTop + plotH - 8.f, yAxisW, 9.f, FontWeight::Normal, true);
            if (hasPts) {
                auto bmp = sidebar_chart::renderBatteryChartRgba(b.history, int(round(plotW)), int(round(plotH)),
                                                                 dividerCol, amberCol, accent);
                auto *img = child<Image>(*sb.body);
                place(*img, 10.f + yAxisW, plotTop, plotW, plotH);
                img->setSourceRaw(r, bmp.rgba.data(), bmp.rgba.size(), bmp.width, bmp.height, bmp.width * 4,
                                  PixmapFormat::RGBA);

                // X-axis timestamps & Min/Max
                double lo = 100.0, hi = 0.0;
                for (const auto &pt : b.history) {
                    lo = min(lo, pt.value);
                    hi = max(hi, pt.value);
                }
                const int64_t t0 = b.history.front().ts;
                const int64_t t1 = b.history.back().ts;
                const int64_t tm = (t0 + t1) / 2;
                const float axY = plotTop + plotH + 10.f;
                monoLine(*sb.body, r, fmtHistoryTime(t0, b.historySpanSec), 10.f + yAxisW, axY, 60.f, 9.f,
                         FontWeight::Normal, true);
                auto *midL = label(*sb.body, fmtHistoryTime(tm, b.historySpanSec), 9.f, secondary);
                midL->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                alignText(r, *midL, 10.f + yAxisW + plotW / 2.f, axY, true);
                monoLine(*sb.body, r, fmtHistoryTime(t1, b.historySpanSec), innerW - 10.f, axY, 60.f, 9.f,
                         FontWeight::Normal, true, nullopt, true);
                const string mm = "最低 " + to_string(int(lround(lo))) + "% · 最高 " + to_string(int(lround(hi))) + "%";
                monoLine(*sb.body, r, mm, 10.f, axY + 18.f, innerW - 20.f, 10.f, FontWeight::Normal, true);
            } else {
                alignText(r, *label(*sb.body, b.historyLoading ? "正在读取历史记录…" : "暂无电量历史记录", 11.f, secondary),
                          10.f + yAxisW + plotW / 2.f, plotTop + plotH / 2.f, true);
            }
            cy += chartCardH + 6.f;
            actionButton(*sb.body, r, 0.f, cy, innerW, "刷新历史数据", "undo.svg", {SAction::BatteryRefresh}, false,
                         true, b.historyLoading);
            cy += 38.f;
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "power") {
            auto sb = beginSection(body, r, y, "power", "电源选项", "../bar/icons/power-bolt.svg");
            float cy = 0.f;
            // LidPolicyRow
            twoLineToggleRow(*sb.body, r, 0.f, cy, innerW, "合盖保持运行",
                             b.lidAvailable ? (b.lidReason.empty() ? "合盖仅关闭屏幕，不进入休眠" : b.lidReason)
                                            : "未检测到合盖开关",
                             b.lidAvailable && b.lidEnabled, {SAction::LidToggle}, b.lidAvailable);
            cy += 54.f;

            // Visual power-saving (reduced motion) mode selector + battery effect suppression
            {
                const float modeH = 66.f;
                place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, modeH);
                const string &rm = host.config.reducedMotionMode;
                const string rmStatus = (rm == "on")     ? "已开启"
                                        : (rm == "auto") ? (reduce ? "电池省电中" : "插电待命")
                                                         : "已关闭";
                line(*sb.body, r, "省电模式 · 减弱动效", 12.f, cy + 16.f, innerW - 96.f, 12.f, FontWeight::Normal);
                auto *st = label(*sb.body, rmStatus, 10.f, reduce ? accent : secondary, FontWeight::SemiBold);
                st->measure(r);
                st->setPosition(round(innerW - 12.f - st->width()), round(cy + 16.f - st->height() / 2.f));
                static constexpr pair<const char *, const char *> rmOpts[3] = {
                    {"off", "关闭"}, {"auto", "电池自动"}, {"on", "始终开启"}};
                const float gap = 6.f;
                const float pillW = (innerW - 24.f - 2.f * gap) / 3.f;
                for (int i = 0; i < 3; ++i) {
                    const bool sel = (rm == rmOpts[i].first);
                    const float px0 = 12.f + float(i) * (pillW + gap);
                    const float py0 = cy + 30.f;
                    place(*box(*sb.body, sel ? selectedFill : look.track, 4.f), px0, py0, pillW, 26.f);
                    addAction(*sb.body, {px0, py0, pillW, 26.f},
                              {SAction::ReducedMotionSet, i, Audio::Output, 0, rmOpts[i].first}, 4.f);
                    auto *pl = label(*sb.body, rmOpts[i].second, 11.f, sel ? inkColor : secondary,
                                     sel ? FontWeight::Bold : FontWeight::Normal);
                    alignText(r, *pl, px0 + pillW / 2.f, py0 + 13.f, true);
                }
                cy += modeH + 6.f;

                twoLineToggleRow(*sb.body, r, 0.f, cy, innerW, "电池时减弱特效",
                                 "使用电池时自动关闭光晕与音频频谱", host.config.reduceEffectsOnBattery,
                                 {SAction::ReduceEffectsToggle}, true);
                cy += 54.f;
            }

            // apu-ac-cap governor mode: auto follows AC state, forced modes pin the profile
            {
                const float profH = 66.f;
                place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, profH);
                const string profLabel = !b.powerProfileAvailable              ? "未知"
                                         : b.powerProfile == "power-saver"    ? "节能"
                                         : b.powerProfile == "performance"    ? "性能"
                                                                               : "平衡";
                const string statusLabel =
                    b.powerGovernorMode == "auto" ? profLabel + "·跟随电源" : profLabel;
                line(*sb.body, r, "电源模式", 12.f, cy + 16.f, innerW - 96.f, 12.f, FontWeight::Normal);
                auto *st = label(*sb.body, statusLabel, 10.f,
                                 b.powerProfile == "power-saver" ? accent : secondary, FontWeight::SemiBold);
                st->measure(r);
                st->setPosition(round(innerW - 12.f - st->width()), round(cy + 16.f - st->height() / 2.f));
                static constexpr pair<const char *, const char *> modes[3] = {
                    {"power-saver", "省电"}, {"auto", "自动"}, {"performance", "高性能"}};
                const float gap = 6.f;
                const float pillW = (innerW - 24.f - 2.f * gap) / 3.f;
                for (int i = 0; i < 3; ++i) {
                    const bool sel = (b.powerGovernorMode == modes[i].first);
                    const float px0 = 12.f + float(i) * (pillW + gap);
                    const float py0 = cy + 30.f;
                    place(*box(*sb.body, sel ? selectedFill : look.track, 4.f), px0, py0, pillW, 26.f);
                    addAction(*sb.body, {px0, py0, pillW, 26.f},
                              {SAction::PowerProfileSet, i, Audio::Output, 0, modes[i].first}, 4.f);
                    auto *pl = label(*sb.body, modes[i].second, 11.f, sel ? inkColor : secondary,
                                     sel ? FontWeight::Bold : FontWeight::Normal);
                    alignText(r, *pl, px0 + pillW / 2.f, py0 + 13.f, true);
                }
                cy += profH + 6.f;
            }

            twoLineToggleRow(*sb.body, r, 0.f, cy, innerW, "重启保留电源模式",
                             "关闭时每次开机回到自动（插电性能 / 电池节能）", b.powerKeepOnReboot,
                             {SAction::PowerKeepOnRebootToggle}, true);
            cy += 54.f;

            // ChargeLimitRow + Custom Charge Limit Slider + Scheduled Smart Charging
            if (b.chargeThresholdSupported) {
                string sub = (b.chargeThresholdSettingsSupported & 4)
                                 ? "由固件管理保护阈值"
                                 : (b.chargeEndThreshold > 0 ? ("充至 " + to_string(b.chargeEndThreshold) + "% 停止")
                                                             : "限制充满电量以延缓电池老化");
                twoLineToggleRow(*sb.body, r, 0.f, cy, innerW, "智能充电保护", sub, b.chargeThresholdEnabled,
                                 {SAction::ChargeThresholdToggle}, !b.chargeScheduleEnabled);
                cy += 54.f;

                const int lim = b.chargeLimitPercent > 0 ? b.chargeLimitPercent : 100;
                const bool customEnabled = !(b.chargeThresholdEnabled && b.chargeLimitPercent <= 0 && !b.chargeScheduleEnabled);
                const string limLabel =
                    b.chargeLimitPercent > 0 ? ("自定义上限 (" + to_string(b.chargeLimitPercent) + "%)") : "自定义充电上限";
                splitSliderRow(*sb.body, r, 0.f, cy, innerW, limLabel, to_string(lim) + "%",
                               clamp(float(lim - 60) / 40.f, 0.f, 1.f), {SAction::ChargeLimitSlider}, lim, false,
                               customEnabled);
                cy += 56.f;
                if (!customEnabled) {
                    line(*sb.body, r, "开启智能充电保护时，自定义充电上限暂不生效", 4.f, cy + 6.f, innerW - 8.f, 10.f,
                         FontWeight::Normal, true);
                    cy += 18.f;
                }
                if (b.chargeLimitPercent > 0) {
                    actionButton(*sb.body, r, 0.f, cy, innerW, "关闭自定义充电上限", "undo.svg",
                                 {SAction::ChargeLimitOff});
                    cy += 44.f;
                }

                // Scheduled smart charging window
                if (!chargeScheduleDraftInit || (activeField != TextField::ChargeStart && activeField != TextField::ChargeEnd)) {
                    chargeStartInput = b.chargeScheduleStart;
                    chargeEndInput = b.chargeScheduleEnd;
                    chargeScheduleDraftInit = true;
                }
                const bool sameEdge = b.chargeScheduleStart == b.chargeScheduleEnd;
                const string schedSub = !b.chargeScheduleEnabled
                                            ? "在设定时段内自动限充，时段外放开充满"
                                            : sameEdge
                                                  ? "开始与结束时间相同，时段未生效"
                                                  : (b.chargeScheduleInWindow
                                                         ? ("时段内 · 限充保护中（" + b.chargeScheduleStart + "–" +
                                                            b.chargeScheduleEnd + "）")
                                                         : ("时段外 · 允许充满（" + b.chargeScheduleStart + "–" +
                                                            b.chargeScheduleEnd + "）"));
                twoLineToggleRow(*sb.body, r, 0.f, cy, innerW, "定时智能限充", schedSub, b.chargeScheduleEnabled,
                                 {SAction::ChargeScheduleToggle}, true);
                cy += 54.f;

                if (b.chargeScheduleEnabled) {
                    const float schedCardH = 92.f;
                    place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, schedCardH);
                    const float colGap = 10.f;
                    const float colW = (innerW - 24.f - colGap) / 2.f;
                    struct SchedCol {
                        const char *title;
                        const char *key;
                        TextField field;
                        const string *buf;
                    } cols[2] = {
                        {"开始时间", "start", TextField::ChargeStart, &chargeStartInput},
                        {"结束时间", "end", TextField::ChargeEnd, &chargeEndInput},
                    };
                    for (int ci = 0; ci < 2; ++ci) {
                        const float cx0 = 12.f + float(ci) * (colW + colGap);
                        line(*sb.body, r, cols[ci].title, cx0, cy + 14.f, colW, 10.f, FontWeight::Normal, true);
                        textFieldRow(*sb.body, r, cx0, cy + 24.f, colW, cols[ci].field, *cols[ci].buf, "22:00");
                        const float btnGap = 4.f;
                        const float stepW = (colW - btnGap) / 2.f;
                        const float btnY = cy + 62.f;
                        for (int si = 0; si < 2; ++si) {
                            const int dir = si == 0 ? -1 : 1;
                            const float bx = cx0 + float(si) * (stepW + btnGap);
                            place(*box(*sb.body, look.track, 4.f), bx, btnY, stepW, 22.f);
                            addAction(*sb.body, {bx, btnY, stepW, 22.f},
                                      {SAction::ChargeScheduleStep, dir, Audio::Output, 0, cols[ci].key}, 4.f);
                            auto *sl = label(*sb.body, dir < 0 ? "-30m" : "+30m", 10.f, secondary, FontWeight::SemiBold);
                            sl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace"
                                                                                 : host.config.monoFontFamily);
                            alignText(r, *sl, bx + stepW / 2.f, btnY + 11.f, true);
                        }
                    }
                    cy += schedCardH + 6.f;
                }
            }
            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        }
    }
    return y;
}

// ============================================================================
// 5. CALENDAR PAGE (calendar lunar grid, agenda+stepper, clocks, ticktick)
// ============================================================================
float RightSidebar::Impl::buildCalendar(Node &body, Renderer &r, float viewH) {
    ensureCalendarNow();
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    lastClockSec = now ? g_date_time_to_unix(now) : 0;
    clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
    const string todayKey = now ? lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                                    g_date_time_get_day_of_month(now))
                                : selectedDate;
    clockDateKey = todayKey;

    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    for (const string &secKey : sectionOrders[5]) {
        if (secKey == "calendar") {
            auto sb = beginSection(body, r, y, "calendar", "月历", "icons/layout.svg",
                                   to_string(viewYear) + "-" + (viewMonth < 10 ? "0" : "") + to_string(viewMonth),
                                   nullopt, true);
            float cy = 0.f;
            auto cells = lunar::buildMonthGrid(viewYear, viewMonth, todayKey, true);
            const float cellW = floor((innerW - 12.f) / 7.f);
            const float cellH = 40.f;
            const float gridCardH = 66.f + 6.f * cellH + 8.f;
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, gridCardH);

            // Month navigation header
            addAction(*sb.body, {8.f, cy + 8.f, 28.f, 28.f}, {SAction::CalPrev}, 6.f);
            svg(*sb.body, r, "chevron-left.svg", 14.f, secondary)->setPosition(15.f, cy + 15.f);
            addAction(*sb.body, {innerW - 36.f, cy + 8.f, 28.f, 28.f}, {SAction::CalNext}, 6.f);
            svg(*sb.body, r, "chevron-right.svg", 14.f, secondary)->setPosition(innerW - 29.f, cy + 15.f);
            addAction(*sb.body, {innerW - 84.f, cy + 8.f, 44.f, 28.f}, {SAction::CalToday}, 6.f);
            alignText(r, *label(*sb.body, "今天", 12.f, accent, FontWeight::Bold), innerW - 62.f, cy + 22.f, true);
            auto *monLbl = label(*sb.body, to_string(viewYear) + " 年 " + to_string(viewMonth) + " 月", 13.f, inkColor,
                                 FontWeight::Bold);
            monLbl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
            alignText(r, *monLbl, 128.f, cy + 22.f, true);

            const float gx0 = floor((innerW - cellW * 7.f) / 2.f);
            static constexpr const char *wds[7] = {"一", "二", "三", "四", "五", "六", "日"};
            for (int w = 0; w < 7; ++w) {
                alignText(r, *label(*sb.body, wds[w], 10.f, w >= 5 ? accent : secondary, FontWeight::SemiBold),
                          gx0 + cellW * (float(w) + 0.5f), cy + 50.f, true);
            }

            // 6x7 Lunar + Holiday Month Grid
            const lunar::MonthCell *selCell = nullptr;
            for (int idx = 0; idx < 42 && idx < int(cells.size()); ++idx) {
                const auto &cell = cells[idx];
                const int col = idx % 7, row = idx / 7;
                const float x0 = gx0 + float(col) * cellW;
                const float y0 = cy + 62.f + float(row) * cellH;
                const float cx = x0 + cellW / 2.f;
                const bool isSel = (cell.dateKey == selectedDate);
                if (isSel)
                    selCell = &cell;
                const bool hasEv = hasEventsOnDate(cell.dateKey);

                if (cell.isToday) {
                    place(*box(*sb.body, selectedFill, 4.f), x0 + 2.f, y0 + 1.f, cellW - 4.f, cellH - 2.f);
                    place(*box(*sb.body, accent), x0 + 2.f, y0 + cellH - 3.f, cellW - 4.f, 2.f);
                } else if (isSel) {
                    place(*box(*sb.body, withAlpha(accent, 0.20f), 4.f), x0 + 2.f, y0 + 1.f, cellW - 4.f, cellH - 2.f);
                }
                addAction(*sb.body, {x0 + 2.f, y0 + 1.f, cellW - 4.f, cellH - 2.f},
                          {SAction::CalSelectDay, cell.inMonth ? 0 : (cell.year * 100 + cell.month), Audio::Output, 0,
                           cell.dateKey},
                          4.f);

                const Color dayCol = !cell.inMonth  ? withAlpha(secondary, 0.45f)
                                     : cell.isToday ? inkColor
                                     : cell.isWeekend ? accent
                                                      : inkColor;
                alignText(r, *label(*sb.body, to_string(cell.day), 12.f, dayCol,
                                    (cell.isToday || isSel) ? FontWeight::Bold : FontWeight::Normal),
                          cx, y0 + 12.f, true);

                const string subTxt = !cell.holidayName.empty() ? cell.holidayName : cell.lunarShort;
                const Color subCol = !cell.inMonth        ? withAlpha(secondary, 0.35f)
                                     : cell.isStatutory   ? errorCol
                                     : !cell.holidayName.empty() ? accent
                                                                 : secondary;
                auto *subL = label(*sb.body, subTxt, 9.f, subCol,
                                   cell.isStatutory ? FontWeight::SemiBold : FontWeight::Normal);
                subL->setMaxWidth(max(1.f, cellW - 4.f));
                alignText(r, *subL, cx, y0 + 27.f, true);

                if (hasEv)
                    place(*box(*sb.body, greenCol, 2.f), round(cx - 2.f), round(y0 + cellH - 6.f), 4.f, 4.f);
            }
            cy += gridCardH + 6.f;

            // Selected Day Lunar & Holiday Info Card
            string lunarSummary = selectedDate;
            string holBadge;
            bool isStat = false;
            if (selCell) {
                if (!selCell->lunarFull.empty())
                    lunarSummary += " · 农历" + selCell->lunarFull;
                holBadge = selCell->holidayName;
                isStat = selCell->isStatutory;
            } else {
                int sy = 0, sm = 0, sd = 0;
                if (sscanf(selectedDate.c_str(), "%d-%d-%d", &sy, &sm, &sd) == 3) {
                    lunar::LunarDate ld;
                    if (lunar::solarToLunar(sy, sm, sd, ld))
                        lunarSummary += " · 农历" + ld.fullLabel;
                    lunar::Holiday hol;
                    if (lunar::holidayForDate(sy, sm, sd, hol, true)) {
                        holBadge = hol.name;
                        isStat = hol.statutory;
                    }
                }
            }
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 34.f);
            line(*sb.body, r, lunarSummary, 10.f, cy + 17.f, innerW - (holBadge.empty() ? 20.f : 86.f), 11.f,
                 FontWeight::Normal);
            if (!holBadge.empty()) {
                auto *hl = label(*sb.body, holBadge, 10.f, isStat ? errorCol : accent, FontWeight::SemiBold);
                hl->measure(r);
                hl->setPosition(round(innerW - 10.f - hl->width()), round(cy + 17.f - hl->height() / 2.f));
            }
            cy += 34.f;
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "agenda") {
            auto dayEvs = eventsForDate(selectedDate);
            auto sb = beginSection(body, r, y, "agenda", "日程", "icons/playlist.svg",
                                   dayEvs.empty() ? "" : to_string(dayEvs.size()), nullopt, true);
            float cy = 0.f;
            // Selected day header + Add Event toggle button
            line(*sb.body, r, selectedDate, 4.f, cy + 14.f, innerW - 108.f, 12.f, FontWeight::SemiBold);
            place(*box(*sb.body, addEventOpen ? selectedFill : cardBg, 6.f), innerW - 92.f, cy, 92.f, 28.f);
            addAction(*sb.body, {innerW - 92.f, cy, 92.f, 28.f}, {SAction::CalToggleAddEvent}, 6.f);
            alignText(r, *label(*sb.body, addEventOpen ? "收起" : "+ 添加日程", 11.f, inkColor, FontWeight::SemiBold),
                      innerW - 46.f, cy + 14.f, true);
            cy += 34.f;

            // Add Event Drawer
            if (addEventOpen) {
                const float formH = 122.f;
                auto *fc = box(*sb.body, cardBg, 6.f);
                fc->setBorder(accent, 1.f);
                place(*fc, 0.f, cy, innerW, formH);
                textFieldRow(*sb.body, r, 10.f, cy + 10.f, innerW - 20.f, TextField::EventTitle, newEventTitle,
                             "日程标题");
                textFieldRow(*sb.body, r, 10.f, cy + 50.f, innerW - 20.f, TextField::EventTime, newEventTime,
                             "时间（可选，如 09:30）");
                const float hw = (innerW - 26.f) / 2.f;
                actionButton(*sb.body, r, 10.f, cy + 80.f, hw, "添加", "check.svg", {SAction::CalAddEventSave}, true,
                             !newEventTitle.empty());
                actionButton(*sb.body, r, 16.f + hw, cy + 80.f, hw, "取消", "close.svg", {SAction::CalAddEventCancel});
                cy += formH + 6.f;
            }

            if (dayEvs.empty()) {
                place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 42.f);
                line(*sb.body, r, "当日暂无日程", 12.f, cy + 21.f, innerW - 24.f, 12.f, FontWeight::Normal, true);
                cy += 42.f;
            } else {
                for (const auto &ev : dayEvs) {
                    place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 38.f);
                    // Done checkbox
                    auto *chk = box(*sb.body, ev.done ? accent : look.track, 4.f);
                    place(*chk, 10.f, cy + 11.f, 16.f, 16.f);
                    if (ev.done)
                        svg(*sb.body, r, "check.svg", 10.f, inkColor)->setPosition(13.f, cy + 14.f);
                    addAction(*sb.body, {4.f, cy + 2.f, 30.f, 34.f},
                              {SAction::CalToggleEventDone, 0, Audio::Output, 0, ev.id}, 4.f);

                    // Time pill -> opens inline Date & H:M:S stepper editor
                    const string tStr = ev.time.empty() ? "全天" : ev.time;
                    const float pillW = ev.time.size() > 5 ? 62.f : 48.f;
                    const float delW = ev.readOnly ? 0.f : 28.f;
                    const float pillX = innerW - delW - pillW - 6.f;
                    place(*box(*sb.body, editingEventId == ev.id ? selectedFill : look.track, 4.f), pillX, cy + 7.f,
                          pillW, 24.f);
                    addAction(*sb.body, {pillX, cy + 7.f, pillW, 24.f},
                              {SAction::CalOpenTimeEdit, 0, Audio::Output, 0, ev.id}, 4.f);
                    auto *tl = label(*sb.body, tStr, 10.f, editingEventId == ev.id ? inkColor : secondary,
                                     FontWeight::SemiBold);
                    tl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    alignText(r, *tl, pillX + pillW / 2.f, cy + 19.f, true);

                    // Title (with strikethrough bar when done)
                    auto *titleL = line(*sb.body, r, ev.title, 34.f, cy + 19.f, max(1.f, pillX - 40.f), 12.f,
                                        FontWeight::Normal, ev.done);
                    if (ev.done)
                        place(*box(*sb.body, withAlpha(secondary, 0.7f)), 34.f, cy + 19.f,
                              min(titleL->width(), max(1.f, pillX - 40.f)), 1.f);

                    // Delete button for local events
                    if (!ev.readOnly) {
                        addAction(*sb.body, {innerW - 28.f, cy + 5.f, 24.f, 28.f},
                                  {SAction::CalDeleteEvent, 0, Audio::Output, 0, ev.id}, 4.f);
                        svg(*sb.body, r, "close.svg", 12.f, secondary)->setPosition(innerW - 22.f, cy + 13.f);
                    }
                    cy += 42.f;

                    // Inline Date & HH:MM:SS Stepper Editor Drawer
                    if (editingEventId == ev.id) {
                        const float edH = 148.f;
                        auto *ec = box(*sb.body, look.light ? hex("#E5E0EE") : hex("#1D1A26"), 6.f);
                        ec->setBorder(accent, 1.f);
                        place(*ec, 0.f, cy, innerW, edH);
                        // Date row: < YYYY-MM-DD >
                        addAction(*sb.body, {10.f, cy + 8.f, 28.f, 24.f}, {SAction::CalStepEditDate, -1}, 4.f);
                        svg(*sb.body, r, "chevron-left.svg", 12.f, secondary)->setPosition(18.f, cy + 14.f);
                        auto *dl = label(*sb.body, editDateKey, 12.f, inkColor, FontWeight::SemiBold);
                        dl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                        alignText(r, *dl, innerW / 2.f, cy + 20.f, true);
                        addAction(*sb.body, {innerW - 38.f, cy + 8.f, 28.f, 24.f}, {SAction::CalStepEditDate, 1}, 4.f);
                        svg(*sb.body, r, "chevron-right.svg", 12.f, secondary)->setPosition(innerW - 30.f, cy + 14.f);

                        // H : M : S steppers
                        const float colW = 64.f;
                        const float startX = floor((innerW - (colW * 3.f + 24.f)) / 2.f);
                        struct UnitCol {
                            const char *key;
                            TextField field;
                            string *val;
                        } units[3] = {
                            {"hour", TextField::EditHour, &editHourText},
                            {"min", TextField::EditMinute, &editMinText},
                            {"sec", TextField::EditSecond, &editSecText},
                        };
                        for (int ui = 0; ui < 3; ++ui) {
                            const float ux = startX + float(ui) * (colW + 12.f);
                            // Up chevron
                            addAction(*sb.body, {ux, cy + 36.f, colW, 18.f},
                                      {SAction::CalStepEditTime, 1, Audio::Output, 0, units[ui].key}, 4.f);
                            svg(*sb.body, r, "chevron-up.svg", 12.f, secondary)->setPosition(ux + colW / 2.f - 6.f, cy + 39.f);
                            // Value field
                            textFieldRow(*sb.body, r, ux, cy + 54.f, colW, units[ui].field, *units[ui].val, "00");
                            // Down chevron
                            addAction(*sb.body, {ux, cy + 88.f, colW, 18.f},
                                      {SAction::CalStepEditTime, -1, Audio::Output, 0, units[ui].key}, 4.f);
                            svg(*sb.body, r, "chevron-down.svg", 12.f, secondary)->setPosition(ux + colW / 2.f - 6.f, cy + 91.f);
                            if (ui < 2) {
                                auto *cl = label(*sb.body, ":", 14.f, secondary, FontWeight::Bold);
                                alignText(r, *cl, ux + colW + 6.f, cy + 71.f, true);
                            }
                        }
                        const float hw = (innerW - 26.f) / 2.f;
                        actionButton(*sb.body, r, 10.f, cy + 108.f, hw, "保存时间", "check.svg",
                                     {SAction::CalSaveTimeEdit}, true);
                        actionButton(*sb.body, r, 16.f + hw, cy + 108.f, hw, "取消", "close.svg",
                                     {SAction::CalCancelTimeEdit});
                        cy += edH + 6.f;
                    }
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "clocks") {
            auto zones = worldClockZones();
            auto sb = beginSection(body, r, y, "clocks", "时钟", "icons/globe.svg");
            float cy = 0.f;

            // Local rolling clock card
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 66.f);
            const float dSize = 24.f, dH = 30.f;
            auto *probe = label(*sb.body, "8", dSize, inkColor, FontWeight::Bold);
            probe->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
            probe->measure(r);
            const float dW = max(12.f, ceil(probe->width()));
            sb.body->removeChild(probe);
            float dx = 12.f;
            for (int i = 0; i < 6; ++i) {
                if (i == 2 || i == 4) {
                    auto *col = label(*sb.body, ":", dSize, inkColor, FontWeight::Bold);
                    col->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    alignText(r, *col, dx + 4.f, cy + 22.f, true);
                    dx += 10.f;
                }
                auto *win = child<Node>(*sb.body);
                place(*win, dx, cy + 7.f, dW, dH);
                win->setClipChildren(true);
                auto *strip = child<Node>(*win);
                place(*strip, 0.f, 0.f, dW, dH * 10.f);
                for (int n = 0; n < 10; ++n) {
                    auto *dl = label(*strip, to_string(n), dSize, inkColor, FontWeight::Bold);
                    dl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    alignText(r, *dl, dW / 2.f, float(n) * dH + dH / 2.f, true);
                }
                clockDigits[i].strip = strip;
                clockDigits[i].digitH = dH;
                dx += dW;
            }
            syncClockDigits(!clockInit);
            if (now) {
                const gint64 offMin = g_date_time_get_utc_offset(now) / (60LL * G_USEC_PER_SEC);
                char utcBuf[32];
                if (offMin % 60 == 0)
                    snprintf(utcBuf, sizeof(utcBuf), "UTC%+lld", (long long)(offMin / 60));
                else
                    snprintf(utcBuf, sizeof(utcBuf), "UTC%+.1f", double(offMin) / 60.0);
                monoLine(*sb.body, r, utcBuf, innerW - 12.f, cy + 22.f, 80.f, 11.f, FontWeight::Bold, false, accent,
                         true);
                static constexpr const char *wkNames[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六",
                                                          "星期日"};
                int dow = clamp(g_date_time_get_day_of_week(now) - 1, 0, 6);
                line(*sb.body, r, todayKey + "  " + wkNames[dow], 12.f, cy + 49.f, innerW - 24.f, 11.f,
                     FontWeight::Normal, true);
            }
            cy += 72.f;

            // World clock rows
            for (const string &tz : zones) {
                auto wc = lunar::formatWorldClockNow(tz, true);
                place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 48.f);
                line(*sb.body, r, wc.city, 12.f, cy + 16.f, innerW - 110.f, 12.f, FontWeight::Bold);
                line(*sb.body, r, wc.metaText, 12.f, cy + 33.f, innerW - 110.f, 10.f, FontWeight::Normal, true);
                monoLine(*sb.body, r, wc.timeText, innerW - 36.f, cy + 24.f, 64.f, 15.f, FontWeight::Bold, false,
                         nullopt, true);
                addAction(*sb.body, {innerW - 30.f, cy + 10.f, 24.f, 28.f},
                          {SAction::CalRemoveZone, 0, Audio::Output, 0, tz}, 4.f);
                svg(*sb.body, r, "close.svg", 12.f, secondary)->setPosition(innerW - 24.f, cy + 18.f);
                cy += 54.f;
            }

            // Add Timezone Drawer
            actionButton(*sb.body, r, 0.f, cy, innerW, addZoneOpen ? "收起时区列表" : "添加世界时钟", "widget-add.svg",
                         {SAction::CalToggleAddZone}, addZoneOpen);
            cy += 44.f;
            if (addZoneOpen) {
                for (const auto &preset : lunar::kWorldClockPresets) {
                    if (ranges::find(zones, string(preset.tz)) != zones.end())
                        continue;
                    selectableRow(*sb.body, r, 0.f, cy, innerW, preset.zh, preset.tz, false,
                                  {SAction::CalAddZone, 0, Audio::Output, 0, preset.tz});
                    cy += 40.f;
                }
            }
            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        } else if (secKey == "ticktick") {
            auto *store = host.calendarStore.get();
            const int cnt = store ? store->ticktickEventCount : 0;
            auto sb = beginSection(body, r, y, "ticktick", "滴答清单", "icons/clipboard.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            // Status summary card
            string statusTxt = "未配置 ICS 订阅链接";
            if (store && !store->ticktickUrls.empty()) {
                if (store->ticktickLoading) {
                    statusTxt = "正在同步订阅…";
                } else if (!store->ticktickLastError.empty()) {
                    statusTxt = "同步失败：" + store->ticktickLastError;
                } else if (store->ticktickUpdatedAt > 0) {
                    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(store->ticktickUpdatedAt / 1000);
                    g_autofree char *tm = dt ? g_date_time_format(dt, "%H:%M") : nullptr;
                    statusTxt = "已同步 " + to_string(store->ticktickEventCount) + " 条 · " + (tm ? tm : "");
                }
            }
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 36.f);
            line(*sb.body, r, statusTxt, 10.f, cy + 18.f, innerW - 20.f, 11.f, FontWeight::Normal,
                 !(store && !store->ticktickLastError.empty()),
                 (store && !store->ticktickLastError.empty()) ? optional<Color>(errorCol) : nullopt);
            cy += 42.f;

            // Existing URLs
            if (store) {
                for (const auto &u : store->ticktickUrls) {
                    place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 34.f);
                    monoLine(*sb.body, r, shortenUrl(u), 10.f, cy + 17.f, innerW - 44.f, 10.f, FontWeight::Normal, true);
                    addAction(*sb.body, {innerW - 30.f, cy + 3.f, 26.f, 28.f},
                              {SAction::TickTickRemoveUrl, 0, Audio::Output, 0, u}, 4.f);
                    svg(*sb.body, r, "close.svg", 12.f, secondary)->setPosition(innerW - 23.f, cy + 11.f);
                    cy += 40.f;
                }
            }

            // Add URL input + button
            textFieldRow(*sb.body, r, 0.f, cy, innerW, TextField::TickTickUrl, ticktickNewUrl,
                         "粘贴 https://... 滴答清单 ICS 链接");
            cy += 40.f;
            const bool validUrl = ticktickNewUrl.starts_with("http://") || ticktickNewUrl.starts_with("https://");
            const float hw = (innerW - 6.f) / 2.f;
            actionButton(*sb.body, r, 0.f, cy, hw, "添加订阅", "widget-add.svg", {SAction::TickTickAddUrl}, validUrl,
                         validUrl);
            actionButton(*sb.body, r, hw + 6.f, cy, hw, "立即同步", "undo.svg", {SAction::TickTickRefresh}, false,
                         store && !store->ticktickUrls.empty(), store && store->ticktickLoading);
            cy += 44.f;
            y = finishSection(sb, cy - 6.f, viewH);
        }
    }
    return y;
}

// ============================================================================
// HORIZONTAL SLIDE-IN SUB-DRAWERS (Audio Route, Network Profile, BT Detail)
// ============================================================================
void RightSidebar::Impl::buildSubDrawer(Renderer &r, float viewH) {
    const SubDrawerKind activeKind = drawerKind != SubDrawerKind::None ? drawerKind : closingDrawerKind;
    if (activeKind == SubDrawerKind::None)
        return;
    drawerClip = child<Node>(*contentNode);
    drawerClip->setZIndex(3);
    place(*drawerClip, 0.f, kTitleBandH, kContentW, viewH);
    drawerClip->setClipChildren(true);

    drawerNode = child<Node>(*drawerClip);
    place(*drawerNode, round(kContentW * (1.f - drawerT.current)), 0.f, kContentW, viewH);
    place(*box(*drawerNode, sectionBg), 0.f, 0.f, kContentW, viewH);

    // 44px back bar at top of drawer
    const float backBarH = 44.f;
    place(*box(*drawerNode, panelBg), 0.f, 0.f, kContentW, backBarH);
    place(*box(*drawerNode, dividerCol), 0.f, backBarH - 1.f, kContentW, 1.f);
    const float savedOx = originX, savedOy = originY;
    originX = 0.f;
    originY = kTitleBandH;
    addAction(*drawerNode, {8.f, 6.f, 32.f, 32.f}, {SAction::DrawerBack}, 6.f, SRegion::Drawer);
    svg(*drawerNode, r, "chevron-left.svg", 16.f, inkColor)->setPosition(16.f, 14.f);
    const string drawerTitle = activeKind == SubDrawerKind::AudioRoute      ? ("选择路由 · " + routeStreamTitle)
                               : activeKind == SubDrawerKind::NetworkProfile ? ("编辑配置 · " + editProfileName)
                                                                             : "蓝牙设备详情";
    line(*drawerNode, r, drawerTitle, 44.f, backBarH / 2.f, kContentW - 56.f, 13.f, FontWeight::Bold);

    const float bodyH = max(1.f, viewH - backBarH);
    drawerScrollClip = child<Node>(*drawerNode);
    place(*drawerScrollClip, 0.f, backBarH, kContentW, bodyH);
    drawerScrollClip->setClipChildren(true);
    drawerScrollBody = child<Node>(*drawerScrollClip);
    originX = 12.f;
    originY = kTitleBandH + backBarH + 12.f - drawerScrollT.current;

    const float w = kContentW - 24.f;
    float totalH = 0.f;
    if (activeKind == SubDrawerKind::AudioRoute)
        totalH = buildAudioRouteDrawer(*drawerScrollBody, r, w);
    else if (activeKind == SubDrawerKind::NetworkProfile)
        totalH = buildNetProfileDrawer(*drawerScrollBody, r, w);
    else if (activeKind == SubDrawerKind::BluetoothDetail)
        totalH = buildBtDetailDrawer(*drawerScrollBody, r, w);

    drawerMaxScroll = max(0.f, totalH + 24.f - bodyH);
    if (drawerScrollT.to > drawerMaxScroll || drawerScrollT.current > drawerMaxScroll)
        drawerScrollT.jump(drawerMaxScroll);
    place(*drawerScrollBody, 12.f, 12.f - drawerScrollT.current, w, max(bodyH, totalH + 24.f));

    originX = savedOx;
    originY = savedOy;
}

float RightSidebar::Impl::buildAudioRouteDrawer(Node &body, Renderer &r, float w) {
    float cy = 0.f;
    if (!host.audio)
        return 0.f;
    const Audio::Kind targetKind = routeStreamKind == Audio::CaptureStream ? Audio::Input : Audio::Output;
    uint32_t currentTargetId = 0;
    if (const auto *stream = findAudio(routeStreamKind, routeStreamId))
        currentTargetId = stream->sinkId;

    line(body, r, routeStreamKind == Audio::CaptureStream ? "选择输入设备" : "选择输出设备", 4.f, 10.f, w - 8.f, 11.f,
         FontWeight::SemiBold, true);
    cy = 24.f;
    for (const auto &d : host.audio->devices) {
        if (d.kind != targetKind)
            continue;
        selectableRow(body, r, 0.f, cy, w, d.title.empty() ? d.name : d.title, pctText(d.volume),
                      d.id == currentTargetId, {SAction::RouteSelect, 0, targetKind, d.id}, nullopt, SRegion::Drawer);
        cy += 42.f;
    }
    return cy;
}

float RightSidebar::Impl::buildNetProfileDrawer(Node &body, Renderer &r, float w) {
    float cy = 0.f;
    toggleRow(body, r, 0.f, cy, w, "自动连接", editProfileAuto, {SAction::ProfileAutoToggle}, true, SRegion::Drawer);
    cy += 52.f;

    line(body, r, "IPv4 分配方式", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
    cy += 22.f;
    const float hw = (w - 6.f) / 2.f;
    actionButton(body, r, 0.f, cy, hw, "自动 (DHCP)", "", {SAction::ProfileMethodSet, 0, Audio::Output, 0, "auto"},
                 editProfileMethod != "manual", true, false, false, SRegion::Drawer);
    actionButton(body, r, hw + 6.f, cy, hw, "手动 (静态)", "", {SAction::ProfileMethodSet, 0, Audio::Output, 0, "manual"},
                 editProfileMethod == "manual", true, false, false, SRegion::Drawer);
    cy += 46.f;

    if (editProfileMethod == "manual") {
        line(body, r, "IPv4 地址 (CIDR)", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::Normal, true);
        cy += 20.f;
        textFieldRow(body, r, 0.f, cy, w, TextField::ProfileAddresses, editProfileAddrs, "例如 192.168.1.50/24", false,
                     SRegion::Drawer);
        cy += 42.f;

        line(body, r, "网关", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::Normal, true);
        cy += 20.f;
        textFieldRow(body, r, 0.f, cy, w, TextField::ProfileGateway, editProfileGateway, "例如 192.168.1.1", false,
                     SRegion::Drawer);
        cy += 42.f;
    }

    line(body, r, "DNS 服务器", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::Normal, true);
    cy += 20.f;
    textFieldRow(body, r, 0.f, cy, w, TextField::ProfileDns, editProfileDns, "例如 223.5.5.5,8.8.8.8", false,
                 SRegion::Drawer);
    cy += 48.f;

    actionButton(body, r, 0.f, cy, w, "保存配置", "check.svg", {SAction::ProfileSave}, true, true, false, false,
                 SRegion::Drawer);
    cy += 46.f;
    actionButton(body, r, 0.f, cy, w, "删除此配置", "close.svg",
                 {SAction::ProfileDelete, 0, Audio::Output, 0, editProfileUuid}, false, true, false, true,
                 SRegion::Drawer);
    cy += 44.f;
    return cy;
}

float RightSidebar::Impl::buildBtDetailDrawer(Node &body, Renderer &r, float w) {
    const DeviceState::BtDevice *dev = nullptr;
    for (const auto &d : host.devices.bluetooth.devices)
        if (d.address == btDetailAddr) {
            dev = &d;
            break;
        }
    if (!dev) {
        line(body, r, "设备已离线或被移除", 8.f, 20.f, w - 16.f, 12.f, FontWeight::Normal, true);
        return 40.f;
    }

    float cy = 0.f;
    // Device Info Summary Card
    const int sigPct = rssiToPercent(dev->rssi);
    const float infoH = 88.f + (dev->battery >= 0 ? 20.f : 0.f) + (sigPct >= 0 ? 20.f : 0.f);
    place(*box(body, cardBg, 6.f), 0.f, cy, w, infoH);
    line(body, r, dev->name.empty() ? dev->address : dev->name, 12.f, cy + 18.f, w - 24.f, 14.f, FontWeight::Bold);
    float iy = cy + 38.f;
    kvRow(body, r, 12.f, iy, w - 24.f, "MAC 地址", dev->address, true);
    iy += 20.f;
    const string st = dev->blocked ? "已屏蔽" : dev->connected ? "已连接" : dev->paired ? "已配对" : "未配对";
    kvRow(body, r, 12.f, iy, w - 24.f, "状态", st, false, dev->connected ? optional<Color>(accent) : nullopt);
    iy += 20.f;
    if (dev->battery >= 0) {
        kvRow(body, r, 12.f, iy, w - 24.f, "电量", pctText(dev->battery), true);
        iy += 20.f;
    }
    if (sigPct >= 0) {
        kvRow(body, r, 12.f, iy, w - 24.f, "信号强度", to_string(sigPct) + "% (" + to_string(dev->rssi) + " dBm)",
              true);
    }
    cy += infoH + 10.f;

    // Primary Connect / Disconnect / Pair button
    const bool needPair = !dev->connected && !dev->paired && !dev->trusted;
    actionButton(body, r, 0.f, cy, w,
                 dev->busy ? "处理中…" : (dev->connected ? "断开连接" : (needPair ? "配对并连接" : "连接设备")),
                 "../bar/icons/bluetooth.svg",
                 {needPair ? SAction::BtDevicePair : SAction::BtDeviceConnect, 0, Audio::Output, 0, dev->address},
                 dev->connected, !dev->busy && !dev->blocked, dev->busy, false, SRegion::Drawer);
    cy += 48.f;

    // Device Alias Editor
    line(body, r, "设备别名", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
    cy += 20.f;
    textFieldRow(body, r, 0.f, cy, w - 76.f, TextField::BtAlias, btAliasInput, "自定义名称", false, SRegion::Drawer);
    actionButton(body, r, w - 70.f, cy - 2.f, 70.f, "保存", "", {SAction::BtAliasSave}, true, !btAliasInput.empty(),
                 false, false, SRegion::Drawer);
    cy += 46.f;

    // Trusted & Blocked toggles
    toggleRow(body, r, 0.f, cy, w, "信任此设备", dev->trusted,
              {SAction::BtTrustedToggle, dev->trusted ? 0 : 1, Audio::Output, 0, dev->address}, true, SRegion::Drawer);
    cy += 50.f;
    toggleRow(body, r, 0.f, cy, w, "屏蔽此设备", dev->blocked,
              {SAction::BtBlockedToggle, dev->blocked ? 0 : 1, Audio::Output, 0, dev->address}, true, SRegion::Drawer);
    cy += 52.f;

    // Cross-linked Bluetooth Audio Profile Switcher (matched to PipeWire/Pulse bluez_card)
    if (const auto *card = findBtCard(dev->address); card && !card->profiles.empty()) {
        line(body, r, "蓝牙音频配置文件", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
        cy += 22.f;
        for (const auto &prof : card->profiles) {
            if (!prof.available && prof.name != card->activeProfile && prof.name != "off")
                continue;
            const bool sel = (prof.name == card->activeProfile);
            selectableRow(body, r, 0.f, cy, w, prof.description.empty() ? prof.name : prof.description, "", sel,
                          {SAction::CardProfileSelect, 0, Audio::Output, card->id, prof.name}, nullopt,
                          SRegion::Drawer);
            cy += 40.f;
        }
        cy += 8.f;
    }

    // Forget / Remove danger button
    actionButton(body, r, 0.f, cy, w, "移除此设备", "close.svg",
                 {SAction::BtForget, 0, Audio::Output, 0, dev->address}, false, true, false, true, SRegion::Drawer);
    cy += 44.f;
    return cy;
}
