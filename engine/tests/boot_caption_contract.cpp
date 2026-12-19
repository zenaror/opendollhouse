/* SPDX-License-Identifier: MPL-2.0 */
// Boot captions follow progress in a fixed order, never loop, and never run backwards.
#include "app/front/IntroScreen.h"
#include <cstdio>
#include <cstdlib>
using simapp::front::LoadingScreen;
static void need(bool ok, const char* why) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); } }
int main() {
    LoadingScreen s;
    s.LoadBootLabels();
    const int n = s.CaptionCount();
    need(n >= 3, "has captions");
    need(s.CaptionIndex() == 0, "starts on the first caption");
    // Time alone never advances the caption (the old timer looped after n*2.9 s).
    for (int i = 0; i < 20000; i++) s.AdvanceBootCaption(16.0);
    need(s.CaptionIndex() == 0 && !s.CaptionSliding(), "no change without progress");
    // Progress moves it forward one slide (1000 ms) per caption, in order.
    int last = 0;
    for (int i = 1; i <= 100; i++) {
        s.SetProgress(i / 100.0f);
        for (int k = 0; k < 200; k++) s.AdvanceBootCaption(16.0);
        need(s.CaptionIndex() >= last, "never goes backwards");
        last = s.CaptionIndex();
    }
    need(s.CaptionIndex() == n - 1, "ends on the last caption");
    s.SetProgress(0.1f); // progress never regresses
    for (int k = 0; k < 1000; k++) s.AdvanceBootCaption(16.0);
    need(s.CaptionIndex() == n - 1, "stays on the last caption (no loop)");
    // A jump slides through every caption instead of skipping any.
    LoadingScreen j; j.LoadBootLabels();
    j.SetProgress(1.0f);
    int seen = 0, prev = -1;
    for (int k = 0; k < 20000 && j.CaptionIndex() < n - 1; k++) { j.AdvanceBootCaption(16.0); if (j.CaptionIndex() != prev) { seen++; prev = j.CaptionIndex(); } }
    need(seen == n, "a jump passes through every caption in order");
    std::puts("boot-caption-contract OK");
    return 0;
}
