// When mailbox loses frames because the GPU is full: FIFO for a while (hle/nvn/mailbox_fallback.h).
#include <cstdio>

#include "hle/nvn/mailbox_fallback.h"

using dsr::hle::nvn::MailboxFallback;

static int g_failed = 0;
#define EXPECT(c) \
    do { \
        if (!(c)) { \
            printf("mailbox_fallback: line %d: %s is false\n", __LINE__, #c); \
            g_failed++; \
        } \
    } while (0)

namespace {
// Plays seconds of 60 frames, `lost` of every 60 never shown. Returns the seconds until fifo() changed, 0 if it did not.
struct Player {
    MailboxFallback f;
    int64_t now = 1'000'000'000;
    uint64_t shown = 0, missing = 0;
    int Play(int seconds, int lost, double load) {
        const bool before = f.fifo();
        for (int s = 0; s < seconds; s++)
            for (int i = 0; i < 60; i++) {
                now += 16'700'000;
                (i < lost ? missing : shown)++;
                if (f.Frame(now, shown, missing, load) || f.fifo() != before) return s + 1;
            }
        return 0;
    }
};
}  // namespace

int RunMailboxFallbackTests() {
    g_failed = 0;
    {
        // The Docked run: every second frame lost, GPU 99 % busy. FIFO within four seconds.
        Player p;
        const int s = p.Play(20, 30, 0.99);
        EXPECT(p.f.fifo());
        EXPECT(s >= 2 && s <= 4);
        // It stays while the GPU is full, however long.
        EXPECT(p.Play(300, 0, 0.95) == 0);
        // The GPU has room again: back to mailbox after a few seconds.
        const int back = p.Play(20, 0, 0.60);
        EXPECT(!p.f.fifo());
        EXPECT(back >= 3 && back <= 5);
    }
    {
        // Handheld: a few lost frames, or many without a full GPU (loading, shaders): mailbox stays.
        Player p;
        EXPECT(p.Play(60, 7, 0.95) == 0);
        EXPECT(p.Play(60, 30, 0.50) == 0);
        // One bad second is a hitch.
        EXPECT(p.Play(1, 30, 0.99) == 0);
        EXPECT(p.Play(30, 0, 0.99) == 0);
        EXPECT(!p.f.fifo());
    }
    {
        // FIFO lasts at least 15 s, and twice as long when mailbox failed again soon after.
        Player p;
        p.Play(20, 30, 0.99);
        const int first = p.Play(60, 0, 0.60);
        EXPECT(first >= 14 && first <= 17);
        p.Play(20, 30, 0.99);
        EXPECT(p.f.fifo());
        const int second = p.Play(90, 0, 0.60);
        EXPECT(second >= 29 && second <= 32);
        // Not soon after: 15 s again.
        p.Play(60, 0, 0.60);
        p.Play(20, 30, 0.99);
        const int third = p.Play(60, 0, 0.60);
        EXPECT(third >= 14 && third <= 17);
    }
    {
        // A pause (hardly any frames) proves nothing.
        Player p;
        for (int i = 0; i < 20; i++) {
            p.now += 1'000'000'000;
            p.missing++;
            EXPECT(!p.f.Frame(p.now, p.shown, p.missing, 0.99));
        }
        EXPECT(!p.f.fifo());
        // Reset (another frame rate, another present mode): mailbox again.
        p.Play(20, 30, 0.99);
        EXPECT(p.f.fifo());
        p.f.Reset();
        EXPECT(!p.f.fifo());
    }
    return g_failed;
}
