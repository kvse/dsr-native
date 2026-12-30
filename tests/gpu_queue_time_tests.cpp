// How long the GPU's queue had work, by our own clock (hle/nvn/gpu_queue_time.h).
#include <cmath>
#include <cstdio>

#include "hle/nvn/gpu_queue_time.h"

using dsr::hle::nvn::GpuQueueTime;

static int g_failed = 0;
#define EXPECT_NEAR(a, b) \
    do { \
        const double x = (a), y = (b); \
        if (std::fabs(x - y) > 1e-9) { \
            printf("gpu_queue_time: line %d: %s is %f, not %f\n", __LINE__, #a, x, y); \
            g_failed++; \
        } \
    } while (0)

int RunGpuQueueTimeTests() {
    g_failed = 0;
    GpuQueueTime q;
    // One submission: handed over from 10 to 11, last seen unfinished at 15, seen done at 18.
    q.Add({10, 11, 15, 18});
    GpuQueueTime::Result r = q.Take();
    EXPECT_NEAR(r.at_least, 4);
    EXPECT_NEAR(r.at_most, 8);
    EXPECT_NEAR(r.latency, 8);
    EXPECT_NEAR(double(r.count), 1);
    // Taking starts over.
    r = q.Take();
    EXPECT_NEAR(r.at_least, 0);
    EXPECT_NEAR(r.at_most, 0);
    EXPECT_NEAR(r.latency, 0);
    EXPECT_NEAR(double(r.count), 0);
    // Overlapping submissions count once, a gap between them not at all.
    q.Add({20, 20, 30, 30});
    q.Add({25, 25, 40, 40});
    q.Add({50, 50, 60, 60});
    r = q.Take();
    EXPECT_NEAR(r.at_least, 30);
    EXPECT_NEAR(r.at_most, 30);
    EXPECT_NEAR(r.latency, 35.0 / 3);
    // Overlap with one counted before the last Take still counts once.
    q.Add({55, 55, 65, 65});
    r = q.Take();
    EXPECT_NEAR(r.at_least, 5);
    EXPECT_NEAR(r.at_most, 5);
    // Done by the time of the first look: nothing is certain but the upper end.
    q.Add({70, 71, 0, 75});
    r = q.Take();
    EXPECT_NEAR(r.at_least, 0);
    EXPECT_NEAR(r.at_most, 5);
    // One that ends inside an earlier one's time adds nothing and does not move the end back.
    q.Add({80, 80, 100, 100});
    q.Add({85, 85, 90, 90});
    q.Add({95, 95, 110, 110});
    r = q.Take();
    EXPECT_NEAR(r.at_least, 30);
    EXPECT_NEAR(r.at_most, 30);
    return g_failed;
}
