// Runs on any computer:
//   g++ -std=c++17 -Wall -Wextra -Iapp/src/streaming tests/auto_stream_test.cpp -o /tmp/auto_stream_test && /tmp/auto_stream_test

#include "AutoStream.hpp"
#include <cstdio>
#include <cstdlib>
#include <functional>

using namespace selene;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);         \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

struct Result {
    double averageLeft = 0; // spare frames left behind per draw
    int skipped = 0;
    int repeated = 0; // draws with no new frame
    int overflowed = 0;
};

// Same rules as AVFrameQueue: at most 3 frames wait, one is taken per draw.
Result play(bool trim, int draws, size_t waiting,
            const std::function<int(int)>& arrivals, int countFrom = 0) {
    DelayTrimmer trimmer;
    Result result;
    double left = 0;
    for (int draw = 0; draw < draws; draw++) {
        for (int i = arrivals(draw); i > 0; i--) {
            if (++waiting > 3) {
                waiting--;
                result.overflowed++;
            }
        }
        if (trimmer.onDraw(waiting) && trim) {
            waiting--;
            result.skipped++;
        }
        if (waiting > 0)
            waiting--;
        else
            result.repeated++;
        if (draw >= countFrom)
            left += double(waiting);
    }
    result.averageLeft = left / (draws - countFrom);
    return result;
}

int main() {
    // Settings per device
    CHECK(recommendedBitrate(1280, 720, 60) == 10000);
    CHECK(recommendedBitrate(1920, 1080, 60) == 20000);
    CHECK(recommendedBitrate(1920, 1080, 30) == 10000);
    CHECK(recommendedBitrate(7680, 4320, 60) == 80000);
    CHECK(recommendedBitrate(1600, 900, 60) > 10000);
    CHECK(recommendedBitrate(1600, 900, 60) < 20000);

    StreamProfile lite = chooseProfile(1280, 720);
    CHECK(lite.width == 1280 && lite.height == 720);
    CHECK(lite.fps == 60 && lite.bitrate == 10000);
    CHECK(chooseProfile(1920, 1080).bitrate == 20000);
    CHECK(chooseProfile(1367, 769).width == 1366);
    CHECK(chooseProfile(1367, 769).height == 768);
    CHECK(chooseProfile(0, 0).width == 1280); // size not known yet

    // Even network, but two frames got stuck at the start
    auto steady = [](int) { return 1; };
    Result before = play(false, 3600, 2, steady, 600);
    Result after = play(true, 3600, 2, steady, 600);
    CHECK(before.averageLeft == 2);
    CHECK(after.averageLeft == 0);
    CHECK(after.skipped == 2 && after.repeated == 0);

    // PC slightly faster than the screen: an extra frame every 10 seconds
    auto drift = [](int draw) { return draw % 600 == 599 ? 2 : 1; };
    before = play(false, 36000, 0, drift, 3600);
    after = play(true, 36000, 0, drift, 3600);
    CHECK(before.averageLeft > 1.9);
    CHECK(after.averageLeft < 0.3);
    CHECK(after.repeated == 0);

    // Wi-Fi pause of two frames every second: the reserve is needed, keep it
    auto shortPauses = [](int draw) {
        int step = draw % 60;
        return step == 30 || step == 31 ? 0 : step == 32 ? 3 : 1;
    };
    after = play(true, 36000, 2, shortPauses);
    CHECK(after.skipped == 0 && after.repeated == 0);

    // A pause every 10 seconds: skips must back off instead of repeating
    // the same mistake after every pause
    auto rarePauses = [](int draw) {
        int step = draw % 600;
        return step == 300 || step == 301 ? 0 : step == 302 ? 3 : 1;
    };
    before = play(false, 36000, 2, rarePauses);
    after = play(true, 36000, 2, rarePauses);
    CHECK(before.repeated == 0);
    std::printf("rare pauses: %d skipped, %d repeated in 10 minutes, "
                "%.2f spare instead of %.2f\n",
                after.skipped, after.repeated, after.averageLeft,
                before.averageLeft);
    CHECK(after.repeated <= 20);

    // Game at 30 FPS on a 60 Hz screen: nothing spare, nothing to skip
    after = play(true, 3600, 0, [](int draw) { return draw % 2; });
    CHECK(after.skipped == 0);

    std::printf("All automatic stream tests passed\n");
}
