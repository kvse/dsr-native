// When a mailbox frame is handed to Android (hle/nvn/mailbox_handover.h), played against a model of Android's queue.
#include <algorithm>
#include <cstdio>
#include <vector>

#include "hle/nvn/mailbox_handover.h"

using dsr::hle::nvn::HandOverAt;

static int g_failed = 0;
#define EXPECT(c) \
    do { \
        if (!(c)) { \
            printf("mailbox_handover: line %d: %s is false\n", __LINE__, #c); \
            g_failed++; \
        } \
    } while (0)

namespace {
constexpr int64_t kUs = 1000, kRefresh = 16'720 * kUs;
struct Result {
    int lost = 0;
    int64_t latest = 0;     // the most a frame was handed over after the GPU finished it
    int64_t age_sum = 0;    // how old the picture on screen is (since its submission), over all refreshes
    int looks = 0;
    int64_t Age() const { return age_sum / std::max(1, looks); }
};
// 600 frames, one per refresh, each finished `backlog` after its submission, every second one `uneven` later.
// `phase`: when the compositor looks, against the refresh times the app is told. `at_once`: handed over at submission.
// Android: a frame on screen, one taken and waiting for the GPU, one in the mailbox (a newer one replaces it).
Result Play(int64_t backlog, int64_t uneven, int64_t phase, bool at_once) {
    constexpr int kFrames = 600;
    std::vector<int64_t> done(kFrames), given(kFrames), submitted(kFrames);
    const int64_t t0 = 1'000'000 * kUs;
    for (int i = 0; i < kFrames; i++) {
        submitted[i] = t0 + i * kRefresh + 5000 * kUs;
        done[i] = submitted[i] + backlog + (i & 1 ? uneven : 0);
        given[i] = submitted[i];
        if (!at_once && i) {
            const int64_t prev = done[i - 1];
            const int64_t at = HandOverAt(prev, t0 + (prev - t0) / kRefresh * kRefresh, kRefresh);
            given[i] = std::max({submitted[i], given[i - 1], std::min(std::max(prev, at), done[i])});
        }
    }
    Result r;
    int waiting = -1, mailbox = -1, next = 0, on_screen = -1;
    for (int64_t look = t0 + phase; next < kFrames; look += kRefresh) {
        for (; next < kFrames && given[next] <= look; next++) {
            r.latest = std::max(r.latest, given[next] - done[next]);
            if (waiting < 0) {
                waiting = next;
                continue;
            }
            if (mailbox >= 0) r.lost++;
            mailbox = next;
        }
        if (waiting >= 0 && done[waiting] <= look) {
            on_screen = waiting;
            waiting = mailbox;
            mailbox = -1;
        }
        if (on_screen >= 0) {
            r.age_sum += look - submitted[on_screen];
            r.looks++;
        }
    }
    return r;
}
}  // namespace

int RunMailboxHandoverTests() {
    g_failed = 0;
    // The Docked run: finished about 37 ms after the submission, 17.7 and 15.4 ms apart. At once: half is lost.
    EXPECT(Play(37'000 * kUs, 1100 * kUs, 0, true).lost > 250);
    // However deep the GPU is and wherever the compositor's moment falls: hardly any lost (the odd one where two
    // frames finish within one refresh, which mailbox may drop), none handed over after it was finished.
    int worst_now = 0, worst_held = 0;
    for (int64_t backlog : {8'000, 13'000, 20'000, 27'000, 33'000, 37'000, 45'000})
        for (int64_t phase = 0; phase < kRefresh; phase += 1000 * kUs) {
            const Result held = Play(backlog * kUs, 1100 * kUs, phase, false);
            const Result now = Play(backlog * kUs, 1100 * kUs, phase, true);
            if (held.lost > 3) printf("  backlog %d us, phase %d us: %d lost\n", int(backlog), int(phase / kUs), held.lost);
            EXPECT(held.lost <= 3);
            EXPECT(held.latest <= 0);
            // Never an older picture on screen than at once. Except where at once shows only every second frame because
            // two finish within each refresh: showing both costs half a refresh.
            const bool halved = now.lost > 250;
            EXPECT(held.Age() <= now.Age() + 100 * kUs + (halved ? kRefresh / 2 : 0));
            worst_now = std::max(worst_now, now.lost), worst_held = std::max(worst_held, held.lost);
            if (backlog == 37'000 && phase == 0)
                printf("  the Docked run: at once %d of 600 lost, picture %.1f ms old; held %d lost, %.1f ms old\n",
                       now.lost, now.Age() / 1e6, held.lost, held.Age() / 1e6);
        }
    printf("  most lost at any backlog: at once %d, held %d\n", worst_now, worst_held);
    // The refresh after the previous frame was finished, and a quarter more for the compositor to take it.
    EXPECT(HandOverAt(100 * kRefresh - 1, 99 * kRefresh, kRefresh) == 100 * kRefresh + kRefresh / 4);
    EXPECT(HandOverAt(100 * kRefresh + 1, 100 * kRefresh, kRefresh) == 101 * kRefresh + kRefresh / 4);
    // A refresh time from after it, or from a few refreshes before.
    EXPECT(HandOverAt(100 * kRefresh - 1, 102 * kRefresh, kRefresh) == 100 * kRefresh + kRefresh / 4);
    EXPECT(HandOverAt(100 * kRefresh + 1, 97 * kRefresh, kRefresh) == 101 * kRefresh + kRefresh / 4);
    // No usable refresh times: as soon as the previous frame is finished.
    EXPECT(HandOverAt(5000, 0, 0) == 5000);
    EXPECT(HandOverAt(100 * kRefresh, 50 * kRefresh, kRefresh) == 100 * kRefresh);
    return g_failed;
}
