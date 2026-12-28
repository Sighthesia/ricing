// Run: c++ -std=c++23 scripts/native-lab/charge-week.cpp -o /tmp/charge-week && /tmp/charge-week
#include "../../native/charge_week.h"
#include <array>
#include <cstdio>
#include <utility>

int main() {
    constexpr int week = 7 * 1440;
    int checks = 0, allowed = 0;
    for (auto [start, end] : {std::pair{1320, 330}, std::pair{330, 1320}, std::pair{1320, 0}, std::pair{0, 0}}) {
        for (int mask = 1; mask <= 127; ++mask) {
            // Independent oracle: enumerate the minutes following each selected start.
            std::array<bool, week> expected{};
            for (int day = 0; day < 7; ++day) {
                if (!(mask & (1 << day)))
                    continue;
                for (int i = 0; i < (end - start + 1440) % 1440; ++i)
                    expected[(day * 1440 + start + i) % week] = true;
            }
            for (int m = 0; m < week; ++m) {
                bool result = charge::contains(mask, m / 1440, m % 1440, start, end);
                if (result != expected[m]) {
                    std::fprintf(stderr, "mask=%d start=%d end=%d minute=%d\n", mask, start, end, m);
                    return 1;
                }
                ++checks;
                if (start == 1320 && end == 330 && mask == 79 && result)
                    ++allowed;
            }
        }
    }
    std::printf("%d minute checks passed; Sun-Thu 22:00–05:30: %d minutes/week\n", checks, allowed);
    return allowed != 2250;
}
