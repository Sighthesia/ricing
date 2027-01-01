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

bool matchText(string_view q, string_view text) {
    return q.empty() || fold(string(text)).contains(q);
}

void drawEmptyFilter(Node &body, Renderer &r, float viewH, Color ink, Color muted) {
    auto *e = label(body, "无匹配项", 15.f, ink, FontWeight::Normal);
    e->setMaxWidth(kContentW - 48.f);
    alignText(r, *e, kContentW * 0.5f, max(72.f, viewH * 0.5f - 10.f), true);
    auto *h = label(body, "尝试其他关键词或切换范围", 12.f, muted, FontWeight::Normal);
    h->setMaxWidth(kContentW - 48.f);
    alignText(r, *h, kContentW * 0.5f, max(92.f, viewH * 0.5f + 12.f), true);
}
} // namespace

// ============================================================================
// 1. AUDIO PAGE (output + ports, input + ports, apps playback+capture, config)
// ============================================================================
float RightSidebar::Impl::buildAudio(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    const bool filtering = !filterQuery.empty();
    if (!host.audio) {
        if (filtering) {
            drawEmptyFilter(body, r, viewH, inkColor, secondary);
            return viewH;
        }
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
        int selTargetIdx = -1;
        for (size_t ti = 0; ti < targets.size(); ++ti) {
            if (targets[ti]->id == d->sinkId) {
                targetLabel = targets[ti]->title.empty() ? targets[ti]->name : targets[ti]->title;
                selTargetIdx = int(ti);
                break;
            }
        }
        const string dropId = "stream:" + to_string(d->id);
        const bool routeOpen = canRoute && audioDropdown.isOpenFor(dropId);
        const float routeW = canRoute ? 104.f : 0.f;
        const string title = d->title.empty() ? d->name : d->title;
        line(parent, r, title, 42.f, cy + 15.f, max(40.f, innerW - 96.f - routeW), 12.f, FontWeight::Bold);
        if (!d->mediaName.empty())
            line(parent, r, d->mediaName, 42.f, cy + 31.f, max(40.f, innerW - 56.f), 10.f, FontWeight::Normal, true);
        if (canRoute) {
            const float chipX = innerW - 46.f - routeW;
            auto *chipBg = box(parent, routeOpen ? selectedFill : look.track, 4.f);
            if (routeOpen)
                chipBg->setBorder(accent, 1.5f);
            place(*chipBg, chipX, cy + 5.f, routeW, 20.f);
            addAction(parent, {chipX, cy + 5.f, routeW, 20.f},
                      {SAction::AudioDropdownToggle, max(0, selTargetIdx), d->kind, d->id, dropId,
                       to_string(targets.size())},
                      4.f);
            line(parent, r, targetLabel.empty() ? "路由" : targetLabel, chipX + 6.f, cy + 15.f, routeW - 22.f, 10.f,
                 FontWeight::SemiBold, !routeOpen);
            svg(parent, r, routeOpen ? "chevron-up.svg" : "chevron-down.svg", 10.f, routeOpen ? accent : secondary)
                ->setPosition(chipX + routeW - 14.f, cy + 10.f);
        }
        monoLine(parent, r, pctText(d->volume), innerW - 8.f, cy + 15.f, 40.f, 11.f, FontWeight::SemiBold, d->muted,
                 nullopt, true);
        const float slY = d->mediaName.empty() ? (cy + 32.f) : (cy + 46.f);
        addAction(parent, {6.f, slY - 4.f, 30.f, 34.f}, {SAction::Mute, 0, d->kind, d->id}, 4.f);
        if (isCapture)
            glyph(parent, r, d->muted ? "microphone-off" : "microphone", 21.f, slY + 13.f, 15.f,
                  d->muted ? secondary : inkColor);
        else
            barSvg(parent, r, d->muted ? "volume-muted.svg" : "volume.svg", 16.f, d->muted ? secondary : inkColor)
                ->setPosition(13.f, round(slY + 5.f));
        const float slW = max(1.f, innerW - 50.f);
        if (d->volumeWritable)
            addAction(parent, {42.f, slY, slW, 26.f}, {SAction::Volume, 0, d->kind, d->id}, 4.f);
        auto tr = ui_controls::buildSliderTrack(parent, 42.f, slY, slW, 26.f, clamp(d->volume / 150.f, 0.f, 1.f), look,
                                                d->muted, d->volumeWritable);
        if (d->volumeWritable)
            regions.back().slider = {tr.track, tr.fill, d->volume};

        float extraH = 0.f;
        if (canRoute && audioDropdown.isVisibleFor(dropId)) {
            vector<ui_controls::DropdownOption> opts;
            opts.reserve(targets.size());
            for (const auto *t : targets)
                opts.push_back({t->title.empty() ? t->name : t->title, pctText(t->volume)});
            const float menuY = cy + rowH + ui_controls::kDropdownGap;
            auto built = ui_controls::buildDropdownMenu(parent, r, 0.f, menuY, innerW, opts, selTargetIdx,
                                                        audioDropdown.firstOption, audioDropdown.reveal.current, look);
            if (routeOpen) {
                audioMenuRect = {originX, originY + menuY, innerW, built.visibleHeight};
                audioMenuCount = int(opts.size());
            }
            if (built.menu && audioDropdown.reveal.current > 0.2f) {
                const float sy = originY;
                originY += menuY;
                for (const auto &it : built.items) {
                    addAction(*built.menu, {it.x, it.y, it.w, it.h},
                              {SAction::RouteSelect, int(targets[size_t(it.index)]->id), d->kind, d->id}, choiceRadius);
                    regions.back().hover->setFill(it.hoverColor);
                }
                originY = sy;
            }
            if (built.visibleHeight > 0.5f)
                extraH = ui_controls::kDropdownGap + built.visibleHeight + 4.f;
        }
        return rowH + extraH + 6.f;
    };

    for (const string &secKey : shell->sectionOrder(1)) {
        if (secKey == "output") {
            const bool wholeSec = !filtering || matchText(filterQuery, "输出 输出音量 静音 音量 音频 output sink volume mute audio");
            vector<const Audio::Device *> matchedSinks;
            for (const auto *d : sinks) {
                if (wholeSec || matchText(filterQuery, d->title + " " + d->name))
                    matchedSinks.push_back(d);
                else if (d == activeSink) {
                    for (const auto &pt : d->ports)
                        if (matchText(filterQuery, pt.description + " " + pt.name)) {
                            matchedSinks.push_back(d);
                            break;
                        }
                }
            }
            if (filtering && !wholeSec && matchedSinks.empty()) {
                shell->setSectionSearchMatched(1, "output", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(1, "output", true);
            const string sum = activeSink ? pctText(activeSink->volume) : "";
            auto sb = beginSection(body, r, y, "output", "输出", "../bar/icons/volume.svg", sum, nullopt, true);
            const float bh = renderDeviceControl(sb, activeSink, wholeSec ? sinks : matchedSinks, "输出音量",
                                                 audio.connected ? "暂无输出设备" : "音频服务未连接");
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "input") {
            const bool wholeSec = !filtering || matchText(filterQuery, "输入 输入音量 麦克风 静音 音量 input source mic microphone mute");
            vector<const Audio::Device *> matchedSources;
            for (const auto *d : sources) {
                if (wholeSec || matchText(filterQuery, d->title + " " + d->name))
                    matchedSources.push_back(d);
                else if (d == activeSource) {
                    for (const auto &pt : d->ports)
                        if (matchText(filterQuery, pt.description + " " + pt.name)) {
                            matchedSources.push_back(d);
                            break;
                        }
                }
            }
            if (filtering && !wholeSec && matchedSources.empty()) {
                shell->setSectionSearchMatched(1, "input", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(1, "input", true);
            const string sum = activeSource ? pctText(activeSource->volume) : "";
            auto sb = beginSection(body, r, y, "input", "输入", "icons/chat.svg", sum, nullopt, true);
            const float bh = renderDeviceControl(sb, activeSource, wholeSec ? sources : matchedSources, "输入音量",
                                                 "暂无输入设备");
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "apps") {
            const bool wholeSec = !filtering || matchText(filterQuery, "应用 应用音量 正在播放 正在录制 apps stream playback capture");
            vector<const Audio::Device *> mStreams, mCaptures;
            for (const auto *d : streams)
                if (wholeSec || matchText(filterQuery, d->title + " " + d->name + " " + d->mediaName))
                    mStreams.push_back(d);
            for (const auto *d : captures)
                if (wholeSec || matchText(filterQuery, d->title + " " + d->name + " " + d->mediaName))
                    mCaptures.push_back(d);
            if (filtering && !wholeSec && mStreams.empty() && mCaptures.empty()) {
                shell->setSectionSearchMatched(1, "apps", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(1, "apps", true);
            const int cnt = int(mStreams.size() + mCaptures.size());
            auto sb = beginSection(body, r, y, "apps", "应用音量", "icons/apps.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            if (mStreams.empty() && mCaptures.empty()) {
                alignText(r, *label(*sb.body, "暂无活跃应用音频流", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                if (!mStreams.empty()) {
                    line(*sb.body, r, "正在播放", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                    cy += 20.f;
                    for (const auto *d : mStreams)
                        cy += renderStreamRow(*sb.body, cy, d, sinks, false);
                }
                if (!mCaptures.empty()) {
                    line(*sb.body, r, "正在录制", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                    cy += 20.f;
                    for (const auto *d : mCaptures)
                        cy += renderStreamRow(*sb.body, cy, d, sources, true);
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "config") {
            const bool wholeSec = !filtering || matchText(filterQuery, "声卡 配置 声卡配置 card profile config");
            vector<const Audio::Card *> mCards;
            for (const auto &card : audio.cards) {
                bool hit = wholeSec || matchText(filterQuery, card.title + " " + card.name);
                if (!hit) {
                    for (const auto &prof : card.profiles)
                        if (matchText(filterQuery, prof.description + " " + prof.name)) {
                            hit = true;
                            break;
                        }
                }
                if (hit)
                    mCards.push_back(&card);
            }
            if (filtering && !wholeSec && mCards.empty()) {
                shell->setSectionSearchMatched(1, "config", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(1, "config", true);
            auto sb = beginSection(body, r, y, "config", "声卡配置", "icons/settings.svg");
            float cy = 0.f;
            if (mCards.empty()) {
                alignText(r, *label(*sb.body, "暂无可配置的声卡", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                for (const auto *card : mCards) {
                    vector<string> availNames;
                    vector<ui_controls::DropdownOption> opts;
                    int selIdx = -1;
                    string curDesc = card->activeProfile;
                    for (const auto &prof : card->profiles) {
                        if (!prof.available && prof.name != card->activeProfile && prof.name != "off")
                            continue;
                        const string &lbl = prof.description.empty() ? prof.name : prof.description;
                        if (prof.name == card->activeProfile) {
                            selIdx = int(availNames.size());
                            curDesc = lbl;
                        }
                        availNames.push_back(prof.name);
                        opts.push_back({lbl, {}});
                    }
                    const string dropId = "card:" + to_string(card->id);
                    const bool isOpen = audioDropdown.isOpenFor(dropId);
                    const string cardTitle = card->title.empty() ? card->name : card->title;
                    auto choice = ui_controls::buildChoiceCard(*sb.body, r, 0.f, cy, innerW, cardTitle, curDesc, isOpen,
                                                               look, !availNames.empty());
                    if (!availNames.empty()) {
                        const float sy = originY;
                        originY += cy;
                        addAction(*choice.row, {0.f, 0.f, innerW, choice.height},
                                  {SAction::AudioDropdownToggle, max(0, selIdx), Audio::Output, card->id, dropId,
                                   to_string(availNames.size())},
                                  choice.radius);
                        regions.back().pressNode = choice.row;
                        originY = sy;
                    }
                    cy += choice.height + 6.f;
                    if (audioDropdown.isVisibleFor(dropId) && !opts.empty()) {
                        const float menuY = cy - 1.f;
                        auto built = ui_controls::buildDropdownMenu(*sb.body, r, 0.f, menuY, innerW, opts, selIdx,
                                                                    audioDropdown.firstOption,
                                                                    audioDropdown.reveal.current, look);
                        if (isOpen) {
                            audioMenuRect = {originX, originY + menuY, innerW, built.visibleHeight};
                            audioMenuCount = int(opts.size());
                        }
                        if (built.menu && audioDropdown.reveal.current > 0.2f) {
                            const float sy = originY;
                            originY += menuY;
                            for (const auto &it : built.items) {
                                addAction(*built.menu, {it.x, it.y, it.w, it.h},
                                          {SAction::CardProfileSelect, 0, Audio::Output, card->id,
                                           availNames[size_t(it.index)]},
                                          choiceRadius);
                                regions.back().hover->setFill(it.hoverColor);
                            }
                            originY = sy;
                        }
                        if (built.visibleHeight > 0.5f)
                            cy = menuY + built.visibleHeight + 8.f;
                    }
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        }
    }
    if (filtering && y <= 0.5f) {
        drawEmptyFilter(body, r, viewH, inkColor, secondary);
        return viewH;
    }
    return y;
}

// ============================================================================
// 2. NETWORK PAGE (Active Link Hero + wifi, wired, profiles + Profile Drawer)
// ============================================================================
float RightSidebar::Impl::buildNetwork(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    const bool filtering = !filterQuery.empty();
    const auto &n = host.devices.network;
    const bool wired = n.known ? n.ethernetConnected : host.status.network == "ethernet";
    const bool wifiOn = n.known ? n.wifiEnabled : host.status.network == "wifi";
    if (!wifiOn && (folds[HiddenNetwork].to > 0.f || !wifiPromptSsid.empty())) {
        resetWifiForms();
        if (activeField == TextField::HiddenSsid || activeField == TextField::HiddenPassword ||
            activeField == TextField::WifiPassword) {
            setActiveField(TextField::None);
        }
    }
    const bool wifiUp = n.known ? n.wifiConnected : host.status.network == "wifi";
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Active Link Hero Card (hidden during single-page search so matches surface immediately)
    if (!filtering && (wired || wifiUp || !n.ip.empty())) {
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

    for (const string &secKey : shell->sectionOrder(2)) {
        if (secKey == "wifi") {
            const bool wholeSec = !filtering || matchText(filterQuery, "wi-fi wifi 无线 扫描网络 加入隐藏网络 hidden ssid");
            vector<const DeviceState::WifiEntry *> mNets;
            for (const auto &net : n.networks)
                if (wholeSec || matchText(filterQuery, net.ssid))
                    mNets.push_back(&net);
            if (filtering && !wholeSec && mNets.empty()) {
                shell->setSectionSearchMatched(2, "wifi", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(2, "wifi", true);
            const string sum = wifiUp ? (to_string(n.signal) + "%") : (wifiOn ? "已开启" : "已关闭");
            auto sb = beginSection(body, r, y, "wifi", "Wi-Fi", "../bar/icons/wifi.svg", sum,
                                   wifiUp ? optional<Color>(accent) : nullopt, true);
            float cy = 0.f;
            if (!filtering || wholeSec) {
                toggleRow(*sb.body, r, 0.f, cy, innerW, "Wi-Fi", wifiOn, {SAction::WifiToggle},
                          n.wifiAvailable || !n.known);
                cy += 50.f;
            }

            // Error banner + Forget saved profile & retry (shared StatusBanner)
            if (!n.wifiError.empty()) {
                const bool canForget = !n.wifiErrorSsid.empty();
                auto ban = ui_controls::buildStatusBanner(*sb.body, r, 0.f, cy, innerW, ui_controls::BannerTone::Error,
                                                          n.wifiError, {}, look, host.config.monoFontFamily, true,
                                                          canForget ? 38.f : 0.f);
                addAction(*sb.body, {ban.closeX, ban.closeY, ban.closeW, ban.closeH}, {SAction::WifiErrorDismiss}, 4.f);
                if (canForget) {
                    actionButton(*sb.body, r, 12.f, cy + ban.contentBottomY, innerW - 24.f, "忘记已保存配置并重试",
                                 "undo.svg", {SAction::WifiErrorForgetRetry, 0, Audio::Output, 0, n.wifiErrorSsid},
                                 false, true, false, true);
                }
                cy += ban.height + 6.f;
            }

            // Inline Password Drawer
            if (!wifiPromptSsid.empty()) {
                const float pwH = 116.f;
                auto *pc = box(*sb.body, cardBg, 6.f);
                place(*pc, 0.f, cy, innerW, pwH);
                line(*sb.body, r, "连接 " + wifiPromptSsid, 10.f, cy + 14.f, innerW - 20.f, 11.f, FontWeight::SemiBold);
                textFieldRow(*sb.body, r, 10.f, cy + 26.f, innerW - 20.f, TextField::WifiPassword, wifiPassword,
                             "输入 Wi-Fi 密码…", true);
                const float hw = (innerW - 26.f) / 2.f;
                actionButton(*sb.body, r, 10.f, cy + 68.f, hw, "取消", "", {SAction::WifiPwCancel});
                actionButton(*sb.body, r, 16.f + hw, cy + 68.f, hw, "连接", "check.svg", {SAction::WifiPwSubmit}, true,
                             !wifiPassword.empty());
                cy += pwH + 6.f;
            }

            if (wifiOn) {
                if (mNets.empty()) {
                    alignText(r, *label(*sb.body, n.scanning ? "正在扫描…" : "暂无可用无线网络", 11.f, secondary),
                              innerW / 2.f, cy + 14.f, true);
                    cy += 30.f;
                } else {
                    for (const auto *netPtr : mNets) {
                        const auto &net = *netPtr;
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
                if (!filtering || wholeSec) {
                    actionRow(*sb.body, r, cy, innerW, n.scanning ? "正在扫描…" : "扫描网络", "search.svg",
                              {SAction::WifiScan}, n.scanning);
                    cy += 48.f;
                    cy += disclosure(*sb.body, r, cy, innerW, HiddenNetwork, "加入隐藏网络", "../bar/icons/wifi.svg",
                                     {SAction::HiddenToggle}, [&](Node &list) {
                        place(*box(list, cardBg, lazer::cardRadius), 0.f, 0.f, innerW, 146.f);
                        textFieldRow(list, r, 12.f, 12.f, innerW - 24.f, TextField::HiddenSsid, hiddenSsid,
                                     "网络名称 (SSID)");
                        textFieldRow(list, r, 12.f, 54.f, innerW - 24.f, TextField::HiddenPassword, hiddenPassword,
                                     "密码（开放网络留空）", true);
                        const float hw = (innerW - 32.f) / 2.f;
                        actionButton(list, r, 12.f, 96.f, hw, "取消", "", {SAction::HiddenCancel});
                        actionButton(list, r, 20.f + hw, 96.f, hw, "加入", "check.svg", {SAction::HiddenSubmit},
                                     true, !hiddenSsid.empty());
                        return 152.f;
                    });
                }
            }
            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        } else if (secKey == "wired") {
            const bool wholeSec = !filtering || matchText(filterQuery, "有线 有线网络 网线 ethernet wired");
            bool anyWired = wholeSec;
            if (!anyWired) {
                for (const auto &port : n.wiredPorts) {
                    if (matchText(filterQuery, port.device + " " + port.ip))
                        anyWired = true;
                    for (const auto &wp : port.profiles)
                        if (matchText(filterQuery, wp.name + " " + wp.addresses))
                            anyWired = true;
                }
            }
            if (filtering && !anyWired) {
                shell->setSectionSearchMatched(2, "wired", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(2, "wired", true);
            const string sum = wired ? "已连接" : (n.ethernetAvailable ? "未插网线" : "");
            auto sb = beginSection(body, r, y, "wired", "有线网络", "../bar/icons/network-wired.svg", sum,
                                   wired ? optional<Color>(accent) : nullopt);
            float cy = 0.f;
            if (n.wiredPorts.empty()) {
                alignText(r, *label(*sb.body, "未检测到有线网卡", 11.f, secondary), innerW / 2.f, 14.f, true);
                cy = 28.f;
            } else {
                for (const auto &port : n.wiredPorts) {
                    bool portHit = wholeSec || matchText(filterQuery, port.device + " " + port.ip);
                    vector<const DeviceState::WiredProfile *> mProfs;
                    for (const auto &wp : port.profiles)
                        if (portHit || matchText(filterQuery, wp.name + " " + wp.addresses))
                            mProfs.push_back(&wp);
                    if (filtering && !portHit && mProfs.empty())
                        continue;
                    sidebarSvg(*sb.body, r, port.carrier ? "icons/ethernet.svg" : "icons/plug-off.svg", 14.f,
                               port.connected ? accent : secondary)
                        ->setPosition(4.f, cy + 5.f);
                    line(*sb.body, r, port.device, 24.f, cy + 12.f, innerW - 120.f, 12.f, FontWeight::Bold);
                    const string pState = port.connected ? (!port.ip.empty() ? port.ip : "已连接")
                                                         : (port.carrier ? "已插网线" : "未插网线");
                    monoLine(*sb.body, r, pState, innerW - 4.f, cy + 12.f, 110.f, 10.f, FontWeight::Normal,
                             !port.connected, port.connected ? optional<Color>(accent) : nullopt, true);
                    cy += 26.f;
                    if (mProfs.empty()) {
                        place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 34.f);
                        line(*sb.body, r, "无已保存的有线配置", 12.f, cy + 17.f, innerW - 24.f, 11.f, FontWeight::Normal,
                             true);
                        cy += 40.f;
                    } else {
                        for (const auto *wp : mProfs) {
                            const string sub = wp->ip4Method == "manual" ? (wp->addresses.empty() ? "静态" : wp->addresses)
                                                                         : "DHCP";
                            selectableRow(*sb.body, r, 0.f, cy, innerW, wp->name, sub, wp->active,
                                          {SAction::WiredProfileToggle, wp->active ? 0 : 1, Audio::Output, 0, wp->uuid});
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
            const bool wholeSec = !filtering || matchText(filterQuery, "网络配置 配置 已保存配置 vpn wireguard profile");
            vector<const DeviceState::SavedProfile *> mVpns, mProfs;
            for (const auto &sp : n.savedProfiles) {
                const bool hit = wholeSec || matchText(filterQuery, sp.name + " " + sp.kind + " " + profileKindLabel(sp.kind));
                if (!hit)
                    continue;
                if (sp.isVpn)
                    mVpns.push_back(&sp);
                mProfs.push_back(&sp);
            }
            if (filtering && !wholeSec && mProfs.empty()) {
                shell->setSectionSearchMatched(2, "profiles", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(2, "profiles", true);
            const int cnt = int(mProfs.size());
            auto sb = beginSection(body, r, y, "profiles", "网络配置", "icons/library.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            if (!mVpns.empty()) {
                line(*sb.body, r, "VPN / WireGuard", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                for (const auto *v : mVpns) {
                    toggleRow(*sb.body, r, 0.f, cy, innerW, v->name, v->active,
                              {SAction::VpnToggle, v->active ? 0 : 1, Audio::Output, 0, v->uuid});
                    cy += 50.f;
                }
            }
            if (mProfs.empty()) {
                alignText(r, *label(*sb.body, "暂无已保存的网络配置", 11.f, secondary), innerW / 2.f, cy + 14.f, true);
                cy += 28.f;
            } else {
                line(*sb.body, r, "已保存配置", 4.f, cy + 8.f, innerW - 8.f, 11.f, FontWeight::SemiBold, true);
                cy += 20.f;
                for (const auto *sp : mProfs) {
                    const string meta = profileKindLabel(sp->kind) + " · " + (sp->ip4Method == "manual" ? "静态" : "DHCP");
                    selectableRow(*sb.body, r, 0.f, cy, innerW, sp->name, meta, sp->active,
                                  {SAction::OpenProfileDrawer, 0, Audio::Output, 0, sp->uuid});
                    cy += 42.f;
                }
                if (cy > 6.f)
                    cy -= 6.f;
            }
            y = finishSection(sb, cy, viewH);
        }
    }
    if (filtering && y <= 0.5f) {
        drawEmptyFilter(body, r, viewH, inkColor, secondary);
        return viewH;
    }
    return y;
}

// ============================================================================
// 3. BLUETOOTH PAGE (Power+Discoverable + paired, nearby + Detail Drawer)
// ============================================================================
float RightSidebar::Impl::buildBluetooth(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    const bool filtering = !filterQuery.empty();
    const auto &bt = host.devices.bluetooth;
    const bool avail = bt.known ? bt.available : host.bluetoothState > 0;
    const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Interactive top controls participate in single-page search filtering.
    const bool showPower = !filtering || matchText(filterQuery, "蓝牙 bluetooth 开关 适配器");
    const bool showDisc = avail && on && (!filtering || matchText(filterQuery, "蓝牙 允许被附近设备发现 可发现 discoverable"));
    if (showPower || showDisc) {
        auto *ctrl = child<Node>(body);
        float ctrlH = 0.f;
        const float sx = originX, sy = originY;
        originX = kSectionX;
        originY = sy + y;
        if (showPower) {
            toggleRow(*ctrl, r, 0.f, ctrlH, kSectionW, avail ? "蓝牙" : (bt.reason.empty() ? "无蓝牙适配器" : bt.reason),
                      avail && on, {SAction::BtToggle}, avail);
            ctrlH += 50.f;
        }
        if (showDisc) {
            toggleRow(*ctrl, r, 0.f, ctrlH, kSectionW, "允许被附近设备发现", bt.discoverable,
                      {SAction::BtDiscoverableToggle}, true);
            ctrlH += 46.f;
        } else if (!filtering && (!avail || !on)) {
            const string msg = bt.blocked ? "蓝牙已被 rfkill 软/硬禁用" : (!avail ? "未检测到蓝牙适配器" : "蓝牙已关闭");
            place(*box(*ctrl, cardBg, 6.f), 0.f, ctrlH, kSectionW, 34.f);
            line(*ctrl, r, msg, 12.f, ctrlH + 17.f, kSectionW - 24.f, 11.f, FontWeight::Normal, true);
            ctrlH += 36.f;
        }
        place(*ctrl, kSectionX, y, kSectionW, ctrlH);
        originX = sx;
        originY = sy;
        registerWave(ctrl, kSectionX, y);
        y += ctrlH + kSectionGap;
    }

    if (!avail || !on) {
        if (filtering && y <= 0.5f) {
            drawEmptyFilter(body, r, viewH, inkColor, secondary);
            return viewH;
        }
        return y;
    }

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

    for (const string &secKey : shell->sectionOrder(3)) {
        if (secKey == "paired") {
            const bool wholeSec = !filtering || matchText(filterQuery, "已配对 已配对设备 蓝牙 paired bluetooth");
            vector<const DeviceState::BtDevice *> matched;
            for (const auto *dev : pairedDevs)
                if (wholeSec || matchText(filterQuery, dev->name + " " + dev->alias + " " + dev->address))
                    matched.push_back(dev);
            if (filtering && !wholeSec && matched.empty()) {
                shell->setSectionSearchMatched(3, "paired", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(3, "paired", true);
            auto sb = beginSection(body, r, y, "paired", "已配对设备", "../bar/icons/bluetooth.svg",
                                   matched.empty() ? "" : to_string(matched.size()), nullopt, true);
            const float bh = renderBtList(sb, matched, "暂无已配对设备", false);
            y = finishSection(sb, bh, viewH);
        } else if (secKey == "nearby") {
            const bool wholeSec = !filtering || matchText(filterQuery, "附近 附近设备 扫描附近设备 nearby scan bluetooth");
            vector<const DeviceState::BtDevice *> matched;
            for (const auto *dev : nearbyDevs)
                if (wholeSec || matchText(filterQuery, dev->name + " " + dev->alias + " " + dev->address))
                    matched.push_back(dev);
            if (filtering && !wholeSec && matched.empty()) {
                shell->setSectionSearchMatched(3, "nearby", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(3, "nearby", true);
            auto sb = beginSection(body, r, y, "nearby", "附近设备", "icons/search.svg",
                                   matched.empty() ? "" : to_string(matched.size()), nullopt, true);
            const float bh = renderBtList(sb, matched, bt.scanning ? "正在扫描…" : "暂无附近设备", true);
            y = finishSection(sb, bh, viewH);
        }
    }

    // Bottom Scan button below sections
    if (!filtering || matchText(filterQuery, "扫描 扫描附近设备 scan bluetooth")) {
        auto *scanWrap = child<Node>(body);
        place(*scanWrap, kSectionX, y, kSectionW, 42.f);
        const float sx = originX, sy = originY;
        originX = kSectionX;
        originY = sy + y;
        actionRow(*scanWrap, r, 0.f, kSectionW, bt.scanning ? "正在扫描…" : "扫描附近设备", "search.svg",
                  {SAction::BtScan}, bt.scanning);
        originX = sx;
        originY = sy;
        registerWave(scanWrap, kSectionX, y);
        y += 42.f + kSectionGap;
    }
    if (filtering && y <= 0.5f) {
        drawEmptyFilter(body, r, viewH, inkColor, secondary);
        return viewH;
    }
    return y;
}

// ============================================================================
// 4. BATTERY PAGE (Hero + health, history RGBA chart, power w/ ChargeLimit)
// ============================================================================
void RightSidebar::Impl::actionRow(Node &parent, Renderer &r, float y, float w, string_view title,
                                   string_view icon, SAction action, bool busy, optional<float> expansion) {
    if (expansion)
        action.origin = SAction::Disclosure;
    auto built = ui_controls::buildActionRow(parent, r, 0.f, y, w, title, icon, look, busy, true, expansion, false);
    if (built.spinner) {
        shell->registerSpinner(built.spinner);
    } else {
        const float sy = originY;
        originY += y;
        addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(action), built.radius);
        originY = sy;
        regions.back().pressNode = built.row;
    }
}

float RightSidebar::Impl::disclosure(Node &parent, Renderer &r, float y, float w, Fold id,
                                     string_view title, string_view icon, SAction action,
                                     const std::function<float(Node &)> &draw) {
    const auto &slide = folds[id];
    const float t = slide.current;
    actionRow(parent, r, y, w, title, icon, std::move(action), false, t);
    if (t <= 0.f)
        return 48.f;

    auto *clip = child<Node>(parent);
    clip->setClipChildren(true);
    const float saved = originY;
    originY += y + 48.f;
    const size_t first = regions.size();
    const float height = draw(*clip) * t;
    place(*clip, 0.f, y + 48.f, w, height);
    // Only exposed rows may intercept clicks. Keep the header live for reversal.
    const float edge = originY + height;
    for (size_t i = first; i < regions.size(); ++i) {
        auto &rect = regions[i].rect;
        rect.h = slide.to > 0.f ? clamp(edge - rect.y, 0.f, rect.h) : 0.f;
    }
    if (slide.to > 0.f && followingFold == id)
        followBottom = edge - shell->topChromeHeight() + shell->scrollY();
    originY = saved;
    return 48.f + height;
}

float RightSidebar::Impl::buildBattery(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    const bool filtering = !filterQuery.empty();
    const auto &b = host.devices.battery;
    const auto sum = power_policy::summarizeBattery(b, host.status);
    const bool avail = sum.avail;
    const bool ready = sum.ready;
    const int pct = sum.percent;
    const Color levelColor = sum.tone == power_policy::BatterySummary::Tone::Charging ? amberCol
                             : sum.tone == power_policy::BatterySummary::Tone::Warning ? errorCol
                                                                                       : accent;
    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    // Top Hero Card (hidden during single-page search so matches surface immediately)
    if (!filtering) {
        const float heroH = 66.f;
        auto *hero = child<Node>(body);
        place(*hero, kSectionX, y, kSectionW, heroH);
        place(*box(*hero, cardBg, 6.f), 0.f, 0.f, kSectionW, heroH);
        monoLine(*hero, r, ready && pct >= 0 ? (to_string(pct) + "%") : "--%", 12.f, 25.f, 120.f, 24.f,
                 FontWeight::Bold);
        auto *st = label(*hero, sum.stateText, 11.f, levelColor, FontWeight::SemiBold);
        st->measure(r);
        st->setPosition(round(kSectionW - 12.f - st->width()), 10.f);

        string sub;
        if (sum.showRate)
            sub += string(sum.charging ? "+" : "-") + sum.rateText;
        if (sum.showTime) {
            if (!sub.empty())
                sub += " · ";
            sub += sum.timeText;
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

    for (const string &secKey : shell->sectionOrder(4)) {
        if (secKey == "health" && avail) {
            const bool hit = !filtering || matchText(filterQuery, "电池健康 健康度 满电 设计容量 循环次数 电压 厂商 电池类型 health battery " + b.vendor + " " + b.model);
            if (filtering && !hit) {
                shell->setSectionSearchMatched(4, "health", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(4, "health", true);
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
            const bool hit = !filtering || matchText(filterQuery, "电量历史 历史 曲线 充电 放电 采样 history chart");
            if (filtering && !hit) {
                shell->setSectionSearchMatched(4, "history", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(4, "history", true);
            auto sb = beginSection(body, r, y, "history", "电量历史", "icons/system-monitor.svg");
            float cy = 0.f;
            // 6h / 24h / 7d canonical SegmentedBar
            static constexpr array<pair<const char *, const char *>, 3> spanOpts = {{
                {"21600", "6 小时"},
                {"86400", "24 小时"},
                {"604800", "7 天"},
            }};
            static constexpr array<int, 3> spanSecs = {21600, 86400, 604800};
            int spanIdx = 0;
            for (int si = 0; si < 3; ++si)
                if (b.historySpanSec == spanSecs[size_t(si)])
                    spanIdx = si;
            if (!historySpanInit) {
                historySpanSlide.jump(float(spanIdx));
                historySpanInit = true;
            } else {
                historySpanSlide.target(float(spanIdx));
            }
            auto spanSeg = ui_controls::buildSegmentedBar(*sb.body, r, 0.f, cy, innerW, spanOpts,
                                                          historySpanSlide.current, look, true, true, false, true,
                                                          host.config.monoFontFamily, 34.f);
            for (size_t si = 0; si < spanSeg.items.size(); ++si) {
                const auto &it = spanSeg.items[si];
                addAction(*sb.body, {it.x, it.y, it.w, it.h}, {SAction::BatterySpan, spanSecs[si]}, it.radius);
                regions.back().hover->setFill(it.hoverColor);
            }
            cy += spanSeg.height + 6.f;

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
            const bool hit = !filtering || matchText(filterQuery, "电源 电源选项 电源模式 省电 均衡 性能 重启保留 界面节能 减弱动效 关闭光晕 关闭频谱 充电保护 固件限充 触发保护电量 定时允许充满 合盖保持运行 熄屏 lid power energy charge");
            if (filtering && !hit) {
                shell->setSectionSearchMatched(4, "power", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(4, "power", true);
            auto sb = beginSection(body, r, y, "power", "电源选项", "../bar/icons/power-bolt.svg");
            float cy = 0.f;
            const bool profileEditable = !host.config.managed && host.standalone != nullptr;
            const bool energyEditable = !host.config.managed;
            auto mode = [&](Node &target, float &cy, string_view current, bool energy, Tween &slide, bool editable) {
                const auto &opts = energy ? power_policy::kEnergyModeOptions : power_policy::kPowerModeOptions;
                const int index = current == opts[0].first ? 0 : current == opts[2].first ? 2 : 1;
                if (!modeInit || (energy && folds[Energy].current < 1.f))
                    slide.jump(float(index));
                slide.target(float(index));
                moving |= slide.current != slide.to;
                auto built = ui_controls::buildSegmentedMode(target, r, 0.f, cy, innerW, opts, slide.current, look,
                                                             editable, false);
                if (editable) {
                    for (int i = 0; i < 3; ++i) {
                        const auto &it = built.items[size_t(i)];
                        addAction(target, {it.x, it.y, it.w, it.h},
                                  {energy ? SAction::EnergyModeSet : SAction::PowerProfileSet, i, Audio::Output, 0,
                                   opts[size_t(i)].first},
                                  it.radius);
                        regions.back().hover->setFill(it.hoverColor);
                    }
                }
                cy += built.height + 6.f;
            };
            line(*sb.body, r, "电源模式", 4.f, cy + 15.f, innerW - 8.f, 13.f, FontWeight::Bold);
            cy += 34.f;
            mode(*sb.body, cy, b.powerGovernorMode, false, profileSlide, profileEditable);
            if (b.powerGovernorMode != "auto") {
                toggleRow(*sb.body, r, 0.f, cy, innerW, "重启后保留选择", b.powerKeepOnReboot,
                          {SAction::PowerKeepOnRebootToggle}, profileEditable);
                cy += 50.f;
            }
            const auto &cfg = host.config;
            const string policy = power_policy::resolveEnergyMode(cfg.energyMode, cfg.reduceEffectsOnBattery);
            cy += 6.f;
            cy += disclosure(*sb.body, r, cy, innerW, Energy, "界面节能", "power.svg",
                             {SAction::ToggleFold, Energy}, [&](Node &list) {
                float offset = 0.f;
                mode(list, offset, policy, true, energySlide, energyEditable);
                const std::array<bool, 3> values{cfg.energyMotion, cfg.energyGlow, cfg.energySpectrum};
                auto chk = ui_controls::buildEnergyChecklistCard(list, r, 0.f, offset, innerW, values, look,
                                                                 energyEditable, false);
                if (energyEditable) {
                    for (int i = 0; i < 3; ++i) {
                        const auto [ry, rh] = chk.rowSpans[size_t(i)];
                        addAction(list, {0.f, ry, innerW, rh},
                                  {SAction::EnergyOptionToggle, i, Audio::Output, 0,
                                   power_policy::kEnergySubOptions[size_t(i)].first},
                                  chk.radius);
                    }
                }
                return offset + chk.height + 6.f;
            });
            modeInit = true;
            if (b.chargeThresholdSupported) {
                cy += disclosure(*sb.body, r, cy, innerW, Charging, "充电保护", "../bar/icons/power-bolt.svg",
                                 {SAction::ToggleFold, Charging}, [&](Node &list) {
                    float cy = 0.f;
                    const bool weekly = b.chargeDays > 0 && b.chargeScheduleEnabled;
                    if (b.chargeWriteFailed) {
                        line(list, r, "切换充电保护失败，正在重试", 4.f, cy + 12.f, innerW, 11.f, FontWeight::Normal, false, errorCol);
                        cy += 28.f;
                    }
                    if (!b.chargeScheduleEnabled && !b.chargeLimitPercent) {
                        toggleRow(list, r, 0.f, cy, innerW, "固件限充", b.chargeThresholdEnabled,
                                  {SAction::ChargeThresholdToggle});
                        cy += 50.f;
                    }
                    if (!(b.chargeThresholdSettingsSupported & 4) && !b.chargeScheduleEnabled &&
                        (!b.chargeThresholdEnabled || b.chargeLimitPercent > 0)) {
                        const int lim = b.chargeLimitPercent > 0 ? b.chargeLimitPercent : 100;
                        splitSliderRow(list, r, 0.f, cy, innerW, "触发保护电量", to_string(lim) + "%",
                                       clamp(float(lim - 60) / 40.f, 0.f, 1.f), {SAction::ChargeLimitSlider}, lim, false, true);
                        cy += 56.f;
                    }
                    if (b.chargeLimitPercent > 0) {
                        actionButton(list, r, 0.f, cy, innerW, "关闭旧版限充策略", "undo.svg", {SAction::ChargeLimitOff});
                        cy += 44.f;
                    }
                    static constexpr const char *days[] = {"一", "二", "三", "四", "五", "六", "日"};
                    string desc = "其余时间使用固件限充";
                    if (b.chargeDays < 0)
                        desc = b.chargeScheduleEnabled ? "旧版限充计划已开启 · 开启后改用每周计划" : "开启后改用每周计划";
                    if (weekly) {
                        g_autoptr(GDateTime) now = g_date_time_new_now_local();
                        const int today = g_date_time_get_day_of_week(now) - 1;
                        const int mins = g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now);
                        const auto minute = [](const string &t) { return atoi(t.c_str()) * 60 + atoi(t.c_str() + 3); };
                        if (b.fullOnce)
                            desc = "本次允许充满 · 拔电后恢复计划";
                        else if (b.chargeScheduleInWindow)
                            desc = (minute(b.chargeScheduleEnd) < mins ? "明天 " : "今天 ") + b.chargeScheduleEnd + " 恢复限充";
                        else for (int i = 0; i <= 7; ++i) {
                            const int day = (today + i) % 7;
                            if ((b.chargeDays & (1 << day)) && (i || mins < minute(b.chargeScheduleStart))) {
                                desc = string(i == 0 ? "今天" : i == 1 ? "明天" : string("周") + days[day]) +
                                       " " + b.chargeScheduleStart + " 允许充满";
                                break;
                            }
                        }
                    }
                    toggleRow(list, r, 0.f, cy, innerW, "定时允许充满", weekly, {SAction::ChargeScheduleToggle}, true,
                              SRegion::Content, desc);
                    cy += 54.f;
                    if (weekly) {
                        if (activeField != TextField::ChargeStart && activeField != TextField::ChargeEnd) {
                            chargeStartInput = b.chargeScheduleStart;
                            chargeEndInput = b.chargeScheduleEnd;
                        }
                        const float cell = (innerW - 24.f) / 7.f;
                        for (int i = 0; i < 7; ++i) {
                            const bool on = b.chargeDays & (1 << i);
                            const float x = i * (cell + 4.f);
                            place(*box(list, on ? accent : cardBg, 5.f), x, cy, cell, 34.f);
                            addAction(list, {x, cy, cell, 34.f}, {SAction::ChargeDay, i}, 5.f);
                            if (on)
                                regions.back().hover->setFill(primaryHover);
                            alignText(r, *label(list, days[i], 12.f, on ? look.onPrimary : secondary,
                                                FontWeight::Bold), x + cell / 2.f, cy + 17.f, true);
                        }
                        cy += 42.f;
                        const float w = (innerW - 8.f) / 2.f;
                        for (int i = 0; i < 2; ++i) {
                            const float x = i * (w + 8.f);
                            const bool overnight = b.chargeScheduleStart > b.chargeScheduleEnd;
                            line(list, r, i ? (overnight ? "次日恢复限充" : "恢复限充") : "允许充满", x + 4.f,
                                 cy + 10.f, w, 11.f, FontWeight::SemiBold, true);
                            place(*box(list, cardBg, 5.f), x, cy + 24.f, w, 34.f);
                            textFieldRow(list, r, x + 36.f, cy + 24.f, w - 72.f, i ? TextField::ChargeEnd : TextField::ChargeStart,
                                         i ? chargeEndInput : chargeStartInput, "HH:MM");
                            for (int dir : {-1, 1}) {
                                const float left = x + (dir < 0 ? 0.f : w - 36.f);
                                addAction(list, {left, cy + 24.f, 36.f, 34.f},
                                          {SAction::ChargeScheduleStep, dir, Audio::Output, 0, i ? "end" : "start"}, 5.f);
                                alignText(r, *label(list, dir < 0 ? "−" : "+", 16.f, inkColor, FontWeight::Bold),
                                          left + 18.f, cy + 41.f, true);
                            }
                        }
                        cy += 66.f;
                        if (b.onAcPower && (!b.chargeScheduleInWindow || b.fullOnce)) {
                            actionButton(list, r, 0.f, cy, innerW, b.fullOnce ? "恢复每周计划" : "仅本次充满",
                                         "../bar/icons/power-bolt.svg", {SAction::ChargeOnce});
                            cy += 44.f;
                        }
                    }
                    return cy;
                });
            }
            if (!powerError.empty()) {
                line(*sb.body, r, powerError, 4.f, cy + 12.f, innerW, 11.f, FontWeight::Normal, false, errorCol);
                cy += 28.f;
            }
            cy += 8.f;
            // LidPolicyRow
            const auto lid = power_policy::lidRowInfo(b);
            const bool lidEditable = lid.available && (host.config.managed || host.standalone != nullptr);
            const float lidH = ui_controls::measureToggleCardHeight(r, innerW, lid.subtitle);
            toggleRow(*sb.body, r, 0.f, cy, innerW, lid.title, lid.active, {SAction::LidToggle}, lidEditable,
                      SRegion::Content, lid.subtitle);
            cy += lidH + 6.f;

            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        }
    }
    if (filtering && y <= 0.5f) {
        drawEmptyFilter(body, r, viewH, inkColor, secondary);
        return viewH;
    }
    return y;
}

// ============================================================================
// 5. CALENDAR PAGE (calendar lunar grid, agenda+stepper, clocks, ticktick)
// ============================================================================
float RightSidebar::Impl::buildCalendar(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    const bool filtering = !filterQuery.empty();
    ensureCalendarNow();
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    lastClockSec = now ? g_date_time_to_unix(now) : 0;
    clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
    const string todayKey = now ? lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                                    g_date_time_get_day_of_month(now))
                                : selectedDate;
    clockDateKey = todayKey;

    const long long nowUs = micros();
    if (host.clockRollover.seq != calEasterSeenSeq && host.clockRollover.withinCatchup(nowUs))
        triggerClockRollover(host.clockRollover.tier);
    const bool celebrating = calEasterActive(nowUs);
    const bool yearCeleb = celebrating && calEasterTier == clock_easter::Tier::Year;

    const float innerW = kSectionW - 20.f;
    float y = 0.f;

    for (const string &secKey : shell->sectionOrder(5)) {
        if (secKey == "calendar") {
            const bool hit = !filtering || matchText(filterQuery, "月历 日历 农历 节假日 今天 calendar lunar " + selectedDate);
            if (filtering && !hit) {
                shell->setSectionSearchMatched(5, "calendar", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(5, "calendar", true);
            auto sb = beginSection(body, r, y, "calendar", "月历", "icons/layout.svg", "", nullopt, true);
            float cy = 0.f;
            auto cells = lunar::buildMonthGrid(viewYear, viewMonth, todayKey, true);
            const float cellW = floor((innerW - 12.f) / 7.f);
            const float cellH = 38.f;
            const float cellGap = 2.f;
            const float gridCardH = 66.f + 6.f * cellH + 5.f * cellGap + 9.f;
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, gridCardH);

            // Month navigation header
            addAction(*sb.body, {8.f, cy + 8.f, 28.f, 28.f}, {SAction::CalPrev}, 6.f);
            svg(*sb.body, r, "chevron-left.svg", 14.f, secondary)->setPosition(15.f, cy + 15.f);
            addAction(*sb.body, {innerW - 36.f, cy + 8.f, 28.f, 28.f}, {SAction::CalNext}, 6.f);
            svg(*sb.body, r, "chevron-right.svg", 14.f, secondary)->setPosition(innerW - 29.f, cy + 15.f);
            addAction(*sb.body, {innerW - 84.f, cy + 8.f, 44.f, 28.f}, {SAction::CalToday}, 6.f);
            alignText(r, *label(*sb.body, "今天", 12.f, accent, FontWeight::Bold), innerW - 62.f, cy + 22.f, true);
            // Rolling YYYY年MM月 header digits (multi-lap flip on Month/Year rollover)
            {
                const string mfam = host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily;
                const float hSize = 13.f, hCellH = 20.f;
                auto *hp = label(*sb.body, "8", hSize, inkColor, FontWeight::Bold);
                hp->setFontFamily(mfam);
                hp->measure(r);
                const float hCellW = max(8.f, ceil(hp->width()));
                const float hLblH = hp->height();
                sb.body->removeChild(hp);
                auto *yrUnit = label(*sb.body, "年", hSize, inkColor, FontWeight::Bold);
                yrUnit->measure(r);
                auto *moUnit = label(*sb.body, "月", hSize, inkColor, FontWeight::Bold);
                moUnit->measure(r);
                const bool twoMonthDigits = viewMonth >= 10 || calHeaderDigits[4].active;
                const float totalW =
                    4.f * hCellW + yrUnit->width() + (twoMonthDigits ? 2.f : 1.f) * hCellW + moUnit->width();
                float hx = round(innerW / 2.f - totalW / 2.f);
                const float hy = round(cy + 22.f - hCellH / 2.f);
                const int hvals[6] = {(viewYear / 1000) % 10, (viewYear / 100) % 10, (viewYear / 10) % 10,
                                      viewYear % 10,          viewMonth / 10,        viewMonth % 10};
                auto buildHdrDigit = [&](int idx) {
                    auto *win = child<Node>(*sb.body);
                    place(*win, hx, hy, hCellW, hCellH);
                    win->setClipChildren(true);
                    auto &hd = calHeaderDigits[idx];
                    hd.clearNodes();
                    hd.cellW = hCellW;
                    hd.cellH = hCellH;
                    hd.labelH = hLblH;
                    for (int n = 0; n < 10; ++n) {
                        auto *dl = label(*win, to_string(n), hSize, inkColor, FontWeight::Bold);
                        dl->setFontFamily(mfam);
                        dl->measure(r);
                        hd.labels[n] = dl;
                        hd.labelW[n] = dl->width();
                    }
                    if (!hd.active)
                        hd.snapTo(hvals[idx]);
                    else
                        hd.applyPositions();
                    hx += hCellW;
                };
                for (int i = 0; i < 4; ++i)
                    buildHdrDigit(i);
                yrUnit->setPosition(round(hx), round(cy + 22.f - yrUnit->height() / 2.f));
                hx += yrUnit->width();
                if (twoMonthDigits)
                    buildHdrDigit(4);
                else {
                    calHeaderDigits[4].clearNodes();
                    calHeaderDigits[4].snapTo(hvals[4]);
                }
                buildHdrDigit(5);
                moUnit->setPosition(round(hx), round(cy + 22.f - moUnit->height() / 2.f));
            }

            const float gx0 = floor((innerW - (cellW * 7.f + cellGap * 6.f)) / 2.f);
            static constexpr const char *wds[7] = {"一", "二", "三", "四", "五", "六", "日"};
            for (int w = 0; w < 7; ++w) {
                alignText(r, *label(*sb.body, wds[w], 10.f, w >= 5 ? accent : secondary, FontWeight::SemiBold),
                          gx0 + float(w) * (cellW + cellGap) + cellW / 2.f, cy + 50.f, true);
            }

            // 6x7 Lunar + Holiday Month Grid (SystemSidebarCalendar.qml)
            const lunar::MonthCell *selCell = nullptr;
            calCellAnims.clear();
            calCellAnims.reserve(42);
            for (int idx = 0; idx < 42 && idx < int(cells.size()); ++idx) {
                const auto &cell = cells[idx];
                const int col = idx % 7, row = idx / 7;
                const float x0 = gx0 + float(col) * (cellW + cellGap);
                const float y0 = cy + 62.f + float(row) * (cellH + cellGap);
                const bool isSel = (cell.dateKey == selectedDate);
                if (isSel)
                    selCell = &cell;
                const bool hasEv = hasEventsOnDate(cell.dateKey);

                auto *wrap = child<Node>(*sb.body);
                place(*wrap, x0, y0, cellW, cellH);
                Box *cellBg = nullptr;
                if (cell.isToday) {
                    cellBg = box(*wrap, isSel ? selectedFill : look.track, 4.f);
                    cellBg->setBorder(accent, 1.f);
                    place(*cellBg, 0.f, 0.f, cellW, cellH);
                } else if (isSel) {
                    cellBg = box(*wrap, selectedFill, 4.f);
                    place(*cellBg, 0.f, 0.f, cellW, cellH);
                } else if (celebrating) {
                    cellBg = box(*wrap, withAlpha(accent, 0.f), 4.f);
                    place(*cellBg, 0.f, 0.f, cellW, cellH);
                }
                addAction(*sb.body, {x0, y0, cellW, cellH},
                          {SAction::CalSelectDay, cell.inMonth ? 0 : (cell.year * 100 + cell.month), Audio::Output, 0,
                           cell.dateKey},
                          4.f);

                const float alpha = cell.inMonth ? 1.f : 0.38f;
                const Color dayBase = isSel ? inkColor : (cell.isToday ? accent : inkColor);
                auto *dayL = label(*wrap, to_string(cell.day), 11.f, withAlpha(dayBase, alpha),
                                   (cell.isToday || isSel) ? FontWeight::Bold : FontWeight::Normal);
                alignText(r, *dayL, cellW / 2.f, 13.f, true);

                const string subTxt = !cell.holidayName.empty() ? cell.holidayName : cell.lunarShort;
                const Color subBase = cell.isStatutory ? accent : (!cell.holidayName.empty() ? amberCol : secondary);
                auto *subL = label(*wrap, subTxt, 8.f, withAlpha(subBase, alpha),
                                   cell.isStatutory ? FontWeight::Bold : FontWeight::Normal);
                subL->setMaxWidth(max(1.f, cellW - 4.f));
                alignText(r, *subL, cellW / 2.f, 27.f, true);

                if (hasEv)
                    place(*box(*wrap, greenCol, 2.f), cellW - 7.f, 3.f, 4.f, 4.f);

                calCellAnims.push_back({wrap, cellBg, dayL, x0, y0, row, col, cell.isToday, cell.inMonth});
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
                const Color badgeBg = isStat ? accent : amberCol;
                auto *badge = box(*sb.body, badgeBg, 3.f);
                auto *hl = label(*sb.body, holBadge, 10.f, readableTextColorForBackground(badgeBg),
                                 FontWeight::Bold);
                hl->measure(r);
                const float bw = hl->width() + 12.f;
                const float bx = round(innerW - 10.f - bw);
                const float by = round(cy + 17.f - 9.f);
                place(*badge, bx, by, bw, 18.f);
                hl->setPosition(round(bx + 6.f), round(cy + 17.f - hl->height() / 2.f));
            }
            cy += 34.f;
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "agenda") {
            const bool wholeSec = !filtering || matchText(filterQuery, "日程 添加日程 待办 agenda events");
            vector<CalendarState::Event> dayEvs;
            if (!filtering || wholeSec) {
                dayEvs = eventsForDate(selectedDate);
            } else {
                const auto &allEvs = host.calendarStore ? host.calendarStore->allEvents : host.calendar.events;
                for (const auto &ev : allEvs)
                    if (matchText(filterQuery, ev.title + " " + ev.date + " " + ev.time))
                        dayEvs.push_back(ev);
            }
            if (filtering && !wholeSec && dayEvs.empty()) {
                shell->setSectionSearchMatched(5, "agenda", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(5, "agenda", true);
            auto sb = beginSection(body, r, y, "agenda", "日程", "icons/playlist.svg",
                                   dayEvs.empty() ? "" : to_string(dayEvs.size()), nullopt, true);
            float cy = 0.f;
            if (!filtering || wholeSec) {
                const string agendaTitle = addEventOpen ? (editingEventId.empty() ? "添加日程" : "编辑日程")
                                                        : "添加日程  ·  " + selectedDate;
                cy += disclosure(*sb.body, r, cy, innerW, Agenda, agendaTitle,
                                 "widget-add.svg", {addEventOpen ? SAction::CalAddEventCancel : SAction::CalToggleAddEvent},
                                 [&](Node &list) {
                    float cy = 0.f;
                    alignText(r, *label(list, editDateKey, 13.f, inkColor, FontWeight::Bold), innerW / 2.f, cy + 17.f, true);
                    for (int dir : {-1, 1}) {
                        const float x = dir < 0 ? 0.f : innerW - 42.f;
                        addAction(list, {x, cy, 42.f, 34.f}, {SAction::CalStepEditDate, dir}, 5.f);
                        svg(list, r, dir < 0 ? "chevron-left.svg" : "chevron-right.svg", 14.f, secondary)
                            ->setPosition(x + 14.f, cy + 10.f);
                    }
                    cy += 40.f;
                    place(*box(list, cardBg, lazer::cardRadius), 0.f, cy, innerW, 146.f);
                    const float hw = (innerW - 32.f) / 2.f;
                    if (remoteEvent)
                        line(list, r, newEventTitle, 16.f, cy + 29.f, innerW - 32.f, 12.f, FontWeight::Bold);
                    else
                        textFieldRow(list, r, 12.f, cy + 12.f, innerW - 24.f, TextField::EventTitle, newEventTitle, "日程标题");
                    line(list, r, "时间", 16.f, cy + 71.f, 44.f, 12.f, FontWeight::SemiBold);
                    textFieldRow(list, r, 64.f, cy + 54.f, innerW - 76.f, TextField::EventTime, newEventTime, "全天 · 可输入 09:30");
                    actionButton(list, r, 12.f, cy + 96.f, hw, "取消", "", {SAction::CalAddEventCancel});
                    actionButton(list, r, 20.f + hw, cy + 96.f, hw, editingEventId.empty() ? "添加" : "保存", "check.svg",
                                 {SAction::CalAddEventSave}, true, canAddEvent());
                    return cy + 152.f;
                });
            }

            for (const auto &ev : dayEvs) {
                if (editingEventId == ev.id)
                    continue;
                place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 38.f);
                // Done checkbox
                auto *chk = box(*sb.body, ev.done ? accent : look.track, 4.f);
                place(*chk, 10.f, cy + 11.f, 16.f, 16.f);
                if (ev.done)
                    svg(*sb.body, r, "check.svg", 10.f, look.onPrimary)->setPosition(13.f, cy + 14.f);
                addAction(*sb.body, {4.f, cy + 2.f, 30.f, 34.f},
                          {SAction::CalToggleEventDone, 0, Audio::Output, 0, ev.id}, 4.f);
                // The title and time open the same editor.
                const string tStr = ev.time.empty() ? "全天" : ev.time;
                const float pillW = ev.time.size() > 5 ? 62.f : 48.f;
                const float delW = ev.readOnly ? 0.f : 28.f;
                const float pillX = innerW - delW - pillW - 6.f;
                place(*box(*sb.body, look.track, 4.f), pillX, cy + 7.f,
                      pillW, 24.f);
                auto *tl = label(*sb.body, tStr, 10.f, secondary,
                                 FontWeight::SemiBold);
                tl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                alignText(r, *tl, pillX + pillW / 2.f, cy + 19.f, true);
                addAction(*sb.body, {34.f, cy, pillX + pillW - 34.f, 38.f},
                          {SAction::CalOpenTimeEdit, 0, Audio::Output, 0, ev.id}, 4.f);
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
            }
            cy -= 6.f;
            y = finishSection(sb, cy, viewH);
        } else if (secKey == "clocks") {
            auto zones = worldClockZones();
            const bool wholeSec = !filtering || matchText(filterQuery, "时钟 世界时钟 时区 添加世界时钟 clock world timezone utc");
            vector<string> mZones;
            for (const string &tz : zones) {
                auto wc = lunar::formatWorldClockNow(tz, true);
                if (wholeSec || matchText(filterQuery, tz + " " + wc.city + " " + wc.metaText))
                    mZones.push_back(tz);
            }
            if (filtering && !wholeSec && mZones.empty()) {
                shell->setSectionSearchMatched(5, "clocks", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(5, "clocks", true);
            auto sb = beginSection(body, r, y, "clocks", "时钟", "icons/globe.svg");
            float cy = 0.f;

            // Local rolling clock card
            if (!filtering || wholeSec) {
            place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 66.f);
            const float dSize = 24.f, dH = 30.f;
            auto *probe = label(*sb.body, "8", dSize, inkColor, FontWeight::Bold);
            probe->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
            probe->measure(r);
            const float dW = max(12.f, ceil(probe->width()));
            const float dLblH = probe->height();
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
                auto &cd = clockDigits[i];
                cd.clearNodes();
                cd.cellW = dW;
                cd.cellH = dH;
                cd.labelH = dLblH;
                for (int n = 0; n < 10; ++n) {
                    auto *dl = label(*win, to_string(n), dSize, inkColor, FontWeight::Bold);
                    dl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
                    dl->measure(r);
                    cd.labels[n] = dl;
                    cd.labelW[n] = dl->width();
                }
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
                calDateLbl = line(*sb.body, r, todayKey + "  " + wkNames[dow], 12.f, cy + 49.f,
                                  innerW - (yearCeleb ? 96.f : 24.f), 11.f, FontWeight::Normal, true);
                if (yearCeleb) {
                    const Color badgeCol = clock_easter::goldAccent(host.light);
                    calYearBadge = box(*sb.body, withAlpha(badgeCol, host.light ? 0.16f : 0.22f), 4.f);
                    calYearBadge->setBorder(badgeCol, 1.f);
                    calYearBadgeLbl = label(*sb.body, "新年快乐", 10.f, badgeCol, FontWeight::Bold);
                    calYearBadgeLbl->measure(r);
                    const float bw = calYearBadgeLbl->width() + 12.f;
                    const float bx = round(innerW - 12.f - bw);
                    const float by = round(cy + 40.f);
                    place(*calYearBadge, bx, by, bw, 18.f);
                    calYearBadgeLbl->setPosition(round(bx + 6.f), round(by + (18.f - calYearBadgeLbl->height()) / 2.f));
                }
            }
            cy += 72.f;
            }

            // World clock rows
            for (const string &tz : mZones) {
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

            const auto available = [&](const auto &city) { return ranges::find(zones, city.tz) == zones.end(); };
            if (ranges::any_of(lunar::kWorldClockPresets, available)) {
                cy += disclosure(*sb.body, r, cy, innerW, Cities, "添加世界时钟", "globe.svg",
                                 {SAction::ToggleFold, Cities}, [&](Node &list) {
                    const float cell = (innerW - 6.f) / 2.f;
                    int n = 0;
                    for (const auto &city : lunar::kWorldClockPresets) {
                        if (!available(city))
                            continue;
                        const auto clock = lunar::formatWorldClockNow(city.tz, true);
                        const float x = (n % 2) * (cell + 6.f), y = (n / 2) * 42.f;
                        place(*box(list, actionBg, 5.f), x, y, cell, 38.f);
                        addAction(list, {x, y, cell, 38.f}, {SAction::CalAddZone, 0, Audio::Output, 0, city.tz}, 5.f);
                        line(list, r, city.zh, x + 12.f, y + 19.f, cell - 80.f, 12.f, FontWeight::SemiBold);
                        monoLine(list, r, clock.timeText, x + cell - 12.f, y + 19.f, 60.f, 12.f,
                                 FontWeight::SemiBold, true, nullopt, true);
                        ++n;
                    }
                    return ((n + 1) / 2) * 42.f + 2.f;
                });
            }
            y = finishSection(sb, cy > 6.f ? cy - 6.f : cy, viewH);
        } else if (secKey == "ticktick") {
            auto *store = host.calendarStore.get();
            const bool wholeSec = !filtering || matchText(filterQuery, "滴答清单 订阅 同步 ics ticktick");
            vector<string> mUrls;
            if (store) {
                for (const auto &u : store->ticktickUrls)
                    if (wholeSec || matchText(filterQuery, u))
                        mUrls.push_back(u);
            }
            if (filtering && !wholeSec && mUrls.empty()) {
                shell->setSectionSearchMatched(5, "ticktick", false);
                continue;
            }
            if (filtering)
                shell->setSectionSearchMatched(5, "ticktick", true);
            const int cnt = store ? store->ticktickEventCount : 0;
            auto sb = beginSection(body, r, y, "ticktick", "滴答清单", "icons/clipboard.svg",
                                   cnt > 0 ? to_string(cnt) : "", nullopt, true);
            float cy = 0.f;
            // Status summary card
            string statusTxt = "等待同步";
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

                line(*sb.body, r, statusTxt, 4.f, cy + 19.f, innerW - 120.f, 11.f, FontWeight::Normal,
                      store->ticktickLastError.empty(), store->ticktickLastError.empty() ? nullopt : optional<Color>(errorCol));
                actionButton(*sb.body, r, innerW - 108.f, cy, 108.f, "同步", "undo.svg", {SAction::TickTickRefresh},
                             false, !store->ticktickLoading, store->ticktickLoading);
                cy += 46.f;
            }

            // Existing URLs
            if (store) {
                for (const auto &u : mUrls) {
                    place(*box(*sb.body, cardBg, 6.f), 0.f, cy, innerW, 34.f);
                    monoLine(*sb.body, r, shortenUrl(u), 10.f, cy + 17.f, innerW - 44.f, 10.f, FontWeight::Normal, true);
                    addAction(*sb.body, {innerW - 30.f, cy + 3.f, 26.f, 28.f},
                              {SAction::TickTickRemoveUrl, 0, Audio::Output, 0, u}, 4.f);
                    svg(*sb.body, r, "close.svg", 12.f, secondary)->setPosition(innerW - 23.f, cy + 11.f);
                    cy += 40.f;
                }
            }

            cy += disclosure(*sb.body, r, cy, innerW, Subscription, "添加订阅", "widget-add.svg",
                             {SAction::TickTickToggle}, [&](Node &list) {
                float cy = 0.f;
                textFieldRow(list, r, 0.f, cy, innerW, TextField::TickTickUrl, ticktickNewUrl, "粘贴 ICS 订阅链接");
                cy += 42.f;
                const bool duplicate = store && ranges::find(store->ticktickUrls, ticktickNewUrl) != store->ticktickUrls.end();
                const float half = (innerW - 8.f) / 2.f;
                actionButton(list, r, 0.f, cy, half, "取消", "", {SAction::TickTickToggle});
                actionButton(list, r, half + 8.f, cy, half, duplicate ? "已订阅" : "添加订阅", "check.svg",
                             {SAction::TickTickAddUrl}, true, !duplicate && validSubscription());
                return cy + 44.f;
            });
            y = finishSection(sb, cy - 6.f, viewH);
        }
    }
    if (filtering && y <= 0.5f) {
        drawEmptyFilter(body, r, viewH, inkColor, secondary);
        return viewH;
    }
    return y;
}

// ============================================================================
// CROSS-PAGE SEARCH PROVIDERS (Audio, Network, Bluetooth, Battery, Calendar)
// ============================================================================
vector<SearchHit> RightSidebar::Impl::searchAudio(string_view q) const {
    vector<SearchHit> out;
    if (!host.audio)
        return out;
    for (const auto &d : host.audio->devices) {
        const string title = d.title.empty() ? d.name : d.title;
        if (d.kind == Audio::Output || d.kind == Audio::Input) {
            const bool isOut = d.kind == Audio::Output;
            const string secKey = isOut ? "output" : "input";
            const string secLbl = isOut ? "输出" : "输入";
            if (matchText(q, title + " " + d.name + " " + secLbl + (isOut ? " output volume 音量 静音" : " input mic 麦克风 静音"))) {
                out.push_back({.pageIdx = 1,
                               .sectionKey = secKey,
                               .itemKey = to_string(d.id),
                               .title = title,
                               .subtitle = secLbl + (d.active ? " · 默认设备" : ""),
                               .stateText = d.muted ? "已静音" : pctText(d.volume),
                               .iconRel = isOut ? "../bar/icons/volume.svg" : "icons/chat.svg",
                               .accentState = d.active && !d.muted});
            }
            for (const auto &pt : d.ports) {
                const string pName = pt.description.empty() ? pt.name : pt.description;
                if (matchText(q, pName + " " + pt.name + " 端口 port")) {
                    out.push_back({.pageIdx = 1,
                                   .sectionKey = secKey,
                                   .itemKey = pt.name,
                                   .title = pName,
                                   .subtitle = secLbl + " · 端口 · " + title,
                                   .stateText = pt.name == d.activePort ? "当前端口" : (pt.available ? "" : "未插入"),
                                   .iconRel = isOut ? "../bar/icons/volume.svg" : "icons/chat.svg",
                                   .accentState = pt.name == d.activePort});
                }
            }
        } else if (d.kind == Audio::Stream || d.kind == Audio::CaptureStream) {
            const bool isCap = d.kind == Audio::CaptureStream;
            if (matchText(q, title + " " + d.name + " " + d.mediaName + " 应用音量 stream")) {
                out.push_back({.pageIdx = 1,
                               .sectionKey = "apps",
                               .itemKey = to_string(d.id),
                               .title = title,
                               .subtitle = string(isCap ? "正在录制" : "正在播放") + (d.mediaName.empty() ? "" : (" · " + d.mediaName)),
                               .stateText = d.muted ? "已静音" : pctText(d.volume),
                               .iconRel = "icons/apps.svg",
                               .accentState = !d.muted});
            }
        }
    }
    for (const auto &card : host.audio->cards) {
        const string cName = card.title.empty() ? card.name : card.title;
        for (const auto &prof : card.profiles) {
            const string pName = prof.description.empty() ? prof.name : prof.description;
            if (matchText(q, cName + " " + pName + " 声卡配置 profile")) {
                out.push_back({.pageIdx = 1,
                               .sectionKey = "config",
                               .itemKey = prof.name,
                               .title = pName,
                               .subtitle = "声卡配置 · " + cName,
                               .stateText = prof.name == card.activeProfile ? "使用中" : "",
                               .iconRel = "icons/settings.svg",
                               .accentState = prof.name == card.activeProfile});
            }
        }
    }
    return out;
}

vector<SearchHit> RightSidebar::Impl::searchNetwork(string_view q) const {
    vector<SearchHit> out;
    const auto &n = host.devices.network;
    if (matchText(q, "wi-fi wifi 无线 开关 加入隐藏网络")) {
        out.push_back({.pageIdx = 2,
                       .sectionKey = "wifi",
                       .itemKey = "wifi-toggle",
                       .title = "Wi-Fi",
                       .subtitle = "网络 · 无线开关",
                       .stateText = n.wifiConnected ? (n.activeSsid.empty() ? "已连接" : n.activeSsid)
                                                    : (n.wifiEnabled ? "已开启" : "已关闭"),
                       .iconRel = "../bar/icons/wifi.svg",
                       .accentState = n.wifiConnected});
    }
    for (const auto &net : n.networks) {
        if (!matchText(q, net.ssid + " wi-fi wifi"))
            continue;
        out.push_back({.pageIdx = 2,
                       .sectionKey = "wifi",
                       .itemKey = net.ssid,
                       .title = net.ssid,
                       .subtitle = net.saved ? "Wi-Fi · 已保存" : (net.secured ? "Wi-Fi · 加密" : "Wi-Fi · 开放"),
                       .stateText = net.connected ? "已连接" : (to_string(net.signal) + "%"),
                       .iconRel = "../bar/icons/wifi.svg",
                       .accentState = net.connected});
    }
    for (const auto &port : n.wiredPorts) {
        if (matchText(q, port.device + " " + port.ip + " 有线网络 ethernet wired")) {
            out.push_back({.pageIdx = 2,
                           .sectionKey = "wired",
                           .itemKey = port.device,
                           .title = port.device,
                           .subtitle = "有线网络",
                           .stateText = port.connected ? (port.ip.empty() ? "已连接" : port.ip)
                                                       : (port.carrier ? "已插网线" : "未插网线"),
                           .iconRel = "../bar/icons/network-wired.svg",
                           .accentState = port.connected});
        }
        for (const auto &wp : port.profiles) {
            if (!matchText(q, wp.name + " " + wp.addresses + " 有线 ethernet"))
                continue;
            out.push_back({.pageIdx = 2,
                           .sectionKey = "wired",
                           .itemKey = wp.uuid,
                           .title = wp.name,
                           .subtitle = "有线配置 · " + port.device,
                           .stateText = wp.active ? "已启用" : (wp.ip4Method == "manual" ? "静态" : "DHCP"),
                           .iconRel = "../bar/icons/network-wired.svg",
                           .accentState = wp.active});
        }
    }
    for (const auto &sp : n.savedProfiles) {
        if (!matchText(q, sp.name + " " + sp.kind + " " + profileKindLabel(sp.kind) + " 网络配置 vpn wireguard"))
            continue;
        out.push_back({.pageIdx = 2,
                       .sectionKey = "profiles",
                       .itemKey = sp.uuid,
                       .title = sp.name,
                       .subtitle = "网络配置 · " + profileKindLabel(sp.kind),
                       .stateText = sp.active ? "已连接" : (sp.ip4Method == "manual" ? "静态" : "DHCP"),
                       .iconRel = "icons/library.svg",
                       .accentState = sp.active});
    }
    return out;
}

vector<SearchHit> RightSidebar::Impl::searchBluetooth(string_view q) const {
    vector<SearchHit> out;
    const auto &bt = host.devices.bluetooth;
    const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
    if (matchText(q, "蓝牙 bluetooth 开关 允许被附近设备发现 discoverable")) {
        out.push_back({.pageIdx = 3,
                       .sectionKey = "paired",
                       .itemKey = "bt-toggle",
                       .title = "蓝牙",
                       .subtitle = bt.discoverable ? "蓝牙 · 可被发现" : "蓝牙开关",
                       .stateText = on ? "已开启" : "已关闭",
                       .iconRel = "../bar/icons/bluetooth.svg",
                       .accentState = on});
    }
    for (const auto &dev : bt.devices) {
        const string name = !dev.name.empty() ? dev.name : dev.address;
        const bool isPaired = dev.connected || dev.paired || dev.trusted || dev.blocked;
        if (!matchText(q, name + " " + dev.alias + " " + dev.address + (isPaired ? " 蓝牙 已配对" : " 蓝牙 附近")))
            continue;
        string st = dev.blocked     ? "已屏蔽"
                    : dev.connected ? (dev.battery >= 0 ? ("已连接 · " + pctText(dev.battery)) : "已连接")
                    : dev.paired    ? "已配对"
                                    : "未配对";
        out.push_back({.pageIdx = 3,
                       .sectionKey = isPaired ? "paired" : "nearby",
                       .itemKey = dev.address,
                       .title = name,
                       .subtitle = string(isPaired ? "已配对设备" : "附近设备") + " · " + dev.address,
                       .stateText = std::move(st),
                       .iconRel = isPaired ? "../bar/icons/bluetooth.svg" : "icons/search.svg",
                       .accentState = dev.connected});
    }
    return out;
}

vector<SearchHit> RightSidebar::Impl::searchBattery(string_view q) const {
    vector<SearchHit> out;
    const auto &b = host.devices.battery;
    const auto sum = power_policy::summarizeBattery(b, host.status);
    if (sum.avail && matchText(q, "电池健康 健康度 满电 设计容量 循环次数 电压 health battery " + b.vendor + " " + b.model)) {
        out.push_back({.pageIdx = 4,
                       .sectionKey = "health",
                       .itemKey = "health",
                       .title = "电池健康",
                       .subtitle = "电池 · 容量与循环",
                       .stateText = b.healthPct > 0.f ? (fmtFixed1(b.healthPct) + "%") : "—",
                       .iconRel = "../bar/icons/battery-100.svg",
                       .accentState = b.healthPct >= 80.f});
    }
    if (sum.avail && matchText(q, "电量历史 历史 曲线 充电 放电 history battery")) {
        out.push_back({.pageIdx = 4,
                       .sectionKey = "history",
                       .itemKey = "history",
                       .title = "电量历史",
                       .subtitle = "电池 · 充放电曲线",
                       .stateText = sum.ready && sum.percent >= 0 ? (to_string(sum.percent) + "%") : "",
                       .iconRel = "icons/system-monitor.svg"});
    }
    struct PowerEntry {
        const char *key;
        const char *title;
        const char *terms;
        string state;
        bool accent;
    };
    const string policy = power_policy::resolveEnergyMode(host.config.energyMode, host.config.reduceEffectsOnBattery);
    const auto lid = power_policy::lidRowInfo(b);
    const array<PowerEntry, 4> items = {{
        {"power-mode", "电源模式", "电源 电源选项 电源模式 省电 均衡 性能 power governor",
         b.powerGovernorMode == "power-saver" ? "省电" : (b.powerGovernorMode == "performance" ? "性能" : "均衡"),
         b.powerGovernorMode != "auto"},
        {"energy", "界面节能", "电源 界面节能 减弱动效 关闭光晕 关闭频谱 省电 energy",
         policy == "on" ? "始终" : (policy == "auto" ? "电池时" : "关闭"), policy != "off"},
        {"charge", "充电保护", "电源 充电保护 固件限充 触发保护电量 定时允许充满 charge limit schedule",
         b.chargeScheduleEnabled ? "定时计划" : (b.chargeThresholdEnabled ? "固件限充" : "已关闭"),
         b.chargeScheduleEnabled || b.chargeThresholdEnabled},
        {"lid", "合盖保持运行", "电源 合盖 熄屏 不休眠 lid", lid.active ? "已开启" : "已关闭", lid.active},
    }};
    for (const auto &it : items) {
        if (it.key == string_view("charge") && !b.chargeThresholdSupported)
            continue;
        if (!matchText(q, string(it.title) + " " + it.terms))
            continue;
        out.push_back({.pageIdx = 4,
                       .sectionKey = "power",
                       .itemKey = it.key,
                       .title = it.title,
                       .subtitle = "电源选项",
                       .stateText = it.state,
                       .iconRel = "../bar/icons/power-bolt.svg",
                       .accentState = it.accent});
    }
    return out;
}

vector<SearchHit> RightSidebar::Impl::searchCalendar(string_view q) const {
    vector<SearchHit> out;
    if (matchText(q, "月历 日历 农历 节假日 calendar lunar")) {
        out.push_back({.pageIdx = 5,
                       .sectionKey = "calendar",
                       .itemKey = "calendar",
                       .title = "月历",
                       .subtitle = "日历 · 农历与节假日",
                       .stateText = selectedDate,
                       .iconRel = "icons/layout.svg"});
    }
    const auto &allEvs = host.calendarStore ? host.calendarStore->allEvents : host.calendar.events;
    for (const auto &ev : allEvs) {
        if (!matchText(q, ev.title + " " + ev.date + " " + ev.time + " 日程 agenda"))
            continue;
        out.push_back({.pageIdx = 5,
                       .sectionKey = "agenda",
                       .itemKey = ev.id,
                       .title = ev.title,
                       .subtitle = "日程 · " + ev.date + (ev.time.empty() ? " 全天" : (" " + ev.time)),
                       .stateText = ev.done ? "已完成" : (ev.time.empty() ? "全天" : ev.time),
                       .iconRel = "icons/playlist.svg",
                       .targetDate = ev.date,
                       .accentState = !ev.done});
    }
    for (const string &tz : worldClockZones()) {
        auto wc = lunar::formatWorldClockNow(tz, true);
        if (!matchText(q, tz + " " + wc.city + " " + wc.metaText + " 时钟 世界时钟 clock"))
            continue;
        out.push_back({.pageIdx = 5,
                       .sectionKey = "clocks",
                       .itemKey = tz,
                       .title = wc.city,
                       .subtitle = "世界时钟 · " + wc.metaText,
                       .stateText = wc.timeText,
                       .iconRel = "icons/globe.svg"});
    }
    if (auto *store = host.calendarStore.get()) {
        for (const auto &u : store->ticktickUrls) {
            if (!matchText(q, u + " 滴答清单 订阅 ticktick"))
                continue;
            out.push_back({.pageIdx = 5,
                           .sectionKey = "ticktick",
                           .itemKey = u,
                           .title = shortenUrl(u),
                           .subtitle = "滴答清单订阅",
                           .stateText = store->ticktickEventCount > 0 ? (to_string(store->ticktickEventCount) + " 条") : "",
                           .iconRel = "icons/clipboard.svg"});
        }
    }
    return out;
}

// ============================================================================
// HORIZONTAL SLIDE-IN SUB-DRAWERS (Audio Route, Network Profile, BT Detail)
// ============================================================================
void RightSidebar::Impl::buildSubDrawer(Node &contentNode, Renderer &r, float topChromeH, float viewH) {
    const SubDrawerKind activeKind = drawerKind != SubDrawerKind::None ? drawerKind : closingDrawerKind;
    if (activeKind == SubDrawerKind::None)
        return;
    drawerClip = child<Node>(contentNode);
    drawerClip->setZIndex(3);
    place(*drawerClip, 0.f, topChromeH, kContentW, viewH);
    drawerClip->setClipChildren(true);

    drawerNode = child<Node>(*drawerClip);
    place(*drawerNode, round(kContentW * (1.f - drawerT.current)), 0.f, kContentW, viewH);
    place(*box(*drawerNode, panelBg), 0.f, 0.f, kContentW, viewH);

    // 44px back bar at top of drawer
    const float backBarH = 44.f;
    place(*box(*drawerNode, panelBg), 0.f, 0.f, kContentW, backBarH);
    place(*box(*drawerNode, dividerCol), 0.f, backBarH - 1.f, kContentW, 1.f);
    const float savedOx = originX, savedOy = originY;
    originX = 0.f;
    originY = topChromeH;
    addAction(*drawerNode, {8.f, 6.f, 32.f, 32.f}, {SAction::DrawerBack}, 6.f, SRegion::Drawer);
    svg(*drawerNode, r, "chevron-left.svg", 16.f, inkColor)->setPosition(16.f, 14.f);
    const string drawerTitle = activeKind == SubDrawerKind::NetworkProfile ? ("编辑配置 · " + editProfileName)
                                                                             : "蓝牙设备详情";
    line(*drawerNode, r, drawerTitle, 44.f, backBarH / 2.f, kContentW - 56.f, 13.f, FontWeight::Bold);

    const float bodyH = max(1.f, viewH - backBarH);
    drawerScrollClip = child<Node>(*drawerNode);
    place(*drawerScrollClip, 0.f, backBarH, kContentW, bodyH);
    drawerScrollClip->setClipChildren(true);
    drawerScrollBody = child<Node>(*drawerScrollClip);
    originX = 12.f;
    originY = topChromeH + backBarH + 12.f - drawerScrollT.current;

    const float w = kContentW - 24.f;
    float totalH = 0.f;
    if (activeKind == SubDrawerKind::NetworkProfile)
        totalH = buildNetProfileDrawer(*drawerScrollBody, r, w);
    else if (activeKind == SubDrawerKind::BluetoothDetail)
        totalH = buildBtDetailDrawer(*drawerScrollBody, r, w);

    drawerMaxScroll = max(0.f, totalH + 24.f - bodyH);
    place(*drawerScrollBody, 12.f, 12.f - drawerScrollT.current, w, max(bodyH, totalH + 24.f));

    originX = savedOx;
    originY = savedOy;
}

float RightSidebar::Impl::buildNetProfileDrawer(Node &body, Renderer &r, float w) {
    float cy = 0.f;
    toggleRow(body, r, 0.f, cy, w, "自动连接", editProfileAuto, {SAction::ProfileAutoToggle}, true, SRegion::Drawer);
    cy += 52.f;

    line(body, r, "IPv4 分配方式", 4.f, cy + 8.f, w - 8.f, 11.f, FontWeight::SemiBold, true);
    cy += 22.f;
    {
        static constexpr array<pair<const char *, const char *>, 2> kMethodOpts = {{
            {"auto", "自动 (DHCP)"},
            {"manual", "手动 (静态)"},
        }};
        const int methodIdx = editProfileMethod == "manual" ? 1 : 0;
        if (!netMethodInit) {
            netMethodSlide.jump(float(methodIdx));
            netMethodInit = true;
        } else {
            netMethodSlide.target(float(methodIdx));
        }
        auto seg = ui_controls::buildSegmentedBar(body, r, 0.f, cy, w, kMethodOpts, netMethodSlide.current, look, true,
                                                  true);
        for (size_t i = 0; i < seg.items.size(); ++i) {
            const auto &it = seg.items[i];
            addAction(body, {it.x, it.y, it.w, it.h},
                      {SAction::ProfileMethodSet, 0, Audio::Output, 0, kMethodOpts[i].first}, it.radius,
                      SRegion::Drawer);
            regions.back().hover->setFill(it.hoverColor);
        }
        cy += seg.height + 8.f;
    }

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

    actionButton(body, r, 0.f, cy, w, "保存配置", "check.svg", {SAction::ProfileSave}, true, profileChanged(), false, false,
                 SRegion::Drawer);
    cy += 54.f;
    actionButton(body, r, 0.f, cy, w, confirmDelete ? "确认删除此配置" : "删除配置", "close.svg",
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
