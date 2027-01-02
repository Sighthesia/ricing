#include <chrono>
#include <cstdlib>
#include "system_control.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>

using namespace std;
using namespace std::chrono_literals;

string readf(string p) {
    ifstream f(p);
    return {istreambuf_iterator<char>(f), {}};
}
int main() {
    if (!getenv("PATH") || filesystem::path(getenv("PATH")) != filesystem::current_path() / "bin" ||
        !filesystem::exists("fake.sock") || !filesystem::exists("bin/niri") ||
        !filesystem::exists("bin/systemctl"))
        return 2;
    SystemControlService s;
    auto wait = [&](string label) {
        pollfd f{s.fd(), POLLIN, 0};
        assert(poll(&f, 1, 7000) > 0);
        assert(s.drain());
        auto x = s.snapshot();
        cout << label << ": " << x.lastError << " " << x.lastStatus << " pending=" << x.pendingSecondsLeft;
        for (auto &o : x.outputs)
            cout << " " << o.name << ":" << o.enabled << "@" << o.scale;
        cout << endl;
        assert(x.outputs.size() == 2);
        return x;
    };
    string c = "cfg/xdg-desktop-portal/niri-portals.conf", bak = c + ".afloat-bak";
    string key = "org.freedesktop.impl.portal.FileChooser", key2 = "org.freedesktop.impl.portal.ScreenCast";
    string original =
        "# comment\n[preferred]\ndefault=gtk\n" + key + "=foo\nunknown=ok\n[other]\nkey=value\n";
    ofstream(c) << original;
    s.applyPortalRoutes({{"default", "gnome;kde"}, {key, ""}, {key2, "gnome"}});
    auto first = wait("batch");
    assert(!first.lastError && readf(bak) == original &&
           readf(c) == "# comment\n[preferred]\ndefault=gnome;kde\nunknown=ok\n" + key2 +
                           "=gnome\n[other]\nkey=value\n");
    string restarts = readf("restarts");
    assert(count(restarts.begin(), restarts.end(), '\n') == 1);
    s.applyPortalRoutes({{"default", "gnome;kde"}});
    wait("noop");
    assert(readf("restarts") == restarts);
    s.restorePortalBackup();
    assert(!wait("restore").lastError && readf(c) == original);
    ofstream("fail-restart") << "1";
    s.applyPortalRoutes({{"default", "gtk;gnome"}});
    assert(wait("failed-restart").lastError && readf(c).contains("gtk;gnome"));
    filesystem::remove("fail-restart");
    ofstream(c) << "[preferred]\ndefault=foo\ndefault=bar\n";
    s.applyPortalRoutes({{"default", "gnome"}});
    assert(!wait("duplicate").lastError);
    assert(readf(c) == "[preferred]\ndefault=gnome\n");
    s.applyPortalRoutes({{"default", ""}});
    assert(!wait("clear").lastError && !readf(c).contains("default="));
    auto a = first.outputs.at(0), b = first.outputs.at(1);
    a.enabled = false;
    b.enabled = true;
    b.scale = 2;
    auto check = [&](SystemSnapshot x) { assert(!x.pendingDisplayConfirm && x.outputs == first.outputs); };
    s.applyDisplayChanges({a});
    assert(wait("last-screen").lastError);
    ofstream("fail") << "A off";
    s.applyDisplayChanges({a, b});
    auto x = wait("partial");
    assert(x.lastError);
    check(x);
    ofstream("fail") << "";
    auto start = chrono::steady_clock::now();
    s.applyDisplayChanges({a, b});
    x = wait("swap");
    assert(x.pendingDisplayConfirm && !x.outputs[0].enabled && x.outputs[1].enabled &&
           x.outputs[1].scale == 2);
    while (s.due()) {
        this_thread::sleep_for(100ms);
        s.tick();
    }
    check(wait("timeout"));
    cout << chrono::duration<double>(chrono::steady_clock::now() - start).count() << " s" << endl;
    s.applyDisplayChanges({a, b});
    wait("swap2");
    ofstream("fail-validate") << "1";
    s.confirmDisplayChange();
    x = wait("kdl-failure");
    assert(x.lastError);
    check(x);
    filesystem::remove("fail-validate");
    s.applyDisplayChanges({a, b});
    wait("swap3");
    ofstream("fail") << "A on";
    s.revertDisplayChange();
    x = wait("fallback");
    assert(x.lastError && x.outputs[1].enabled);
    ofstream("fail") << "";
    ofstream("ignore") << "B scale 1";
    b = x.outputs[1];
    b.scale = 1;
    s.applyDisplayChanges({b});
    x = wait("ignored-scale");
    assert(x.lastError && !x.pendingDisplayConfirm);
    ofstream("ignore") << "";
    s.applyDisplayChanges({b});
    assert(wait("scale").pendingDisplayConfirm);
    s.confirmDisplayChange();
    x = wait("confirm");
    assert(!x.lastError && !x.pendingDisplayConfirm && x.outputs[1].scale == 1);
    assert(readf("cfg/niri/afloat-system.kdl").contains("output \"B\" {"));
    assert(readf("cfg/niri/config.kdl").contains("include \"./afloat-system.kdl\""));
}
