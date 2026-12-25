#pragma once

// Selene: automatic stream settings.
// Plain logic without Switch or FFmpeg types, so it can be tested on any
// computer (see tests/auto_stream_test.cpp).

#include <cmath>
#include <cstddef>

namespace selene {

struct StreamProfile {
    int width;
    int height;
    int fps;
    int bitrate; // kbps
};

// Same scale as Moonlight's own PC client: 10 Mbps for 720p60, 20 for 1080p60.
inline int recommendedBitrate(int width, int height, int fps) {
    struct Step {
        double pixels;
        double mbpsAt30;
    };
    static constexpr Step steps[] = {
        {640. * 360., 1},    {854. * 480., 2},    {1280. * 720., 5},
        {1920. * 1080., 10}, {2560. * 1440., 20}, {3840. * 2160., 40},
    };
    constexpr int count = sizeof(steps) / sizeof(steps[0]);

    const double pixels = double(width) * height;
    double base = steps[count - 1].mbpsAt30;
    if (pixels <= steps[0].pixels) {
        base = steps[0].mbpsAt30;
    } else {
        for (int i = 1; i < count; i++) {
            if (pixels <= steps[i].pixels) {
                const Step& low = steps[i - 1];
                const Step& high = steps[i];
                base = low.mbpsAt30 + (high.mbpsAt30 - low.mbpsAt30) *
                                          (pixels - low.pixels) /
                                          (high.pixels - low.pixels);
                break;
            }
        }
    }

    const double rate = fps <= 60 ? fps / 30. : 2. * std::sqrt(fps / 60.);
    return int(std::lround(base * rate * 1000));
}

// The stream matches the pixels the device really shows: 720p on a handheld
// Switch, 1080p when docked, the window size on a PC.
inline StreamProfile chooseProfile(int displayWidth, int displayHeight) {
    StreamProfile profile{1280, 720, 60, 0};
    if (displayWidth >= 320 && displayHeight >= 180) {
        // Video encoders need even sizes
        profile.width = displayWidth & ~1;
        profile.height = displayHeight & ~1;
    }
    profile.bitrate =
        recommendedBitrate(profile.width, profile.height, profile.fps);
    return profile;
}

// Watches how many decoded frames stay behind each time one is drawn.
// A frame that stays behind on every draw protects nothing and only adds
// delay, so it can be skipped. If the queue runs dry within 32 seconds of a
// skip, the reserve was useful after all: wait twice as long before the next
// skip. 32 seconds without that, and the wait gets shorter again.
class DelayTrimmer {
  public:
    static constexpr int MIN_WINDOW = 120;  // draws, 2 seconds at 60 Hz
    static constexpr int MAX_WINDOW = 1920; // draws, 32 seconds at 60 Hz

    void reset() { *this = DelayTrimmer(); }

    // Call once per draw with the number of decoded frames waiting.
    // Returns true when the oldest one should be skipped.
    bool onDraw(size_t waiting) {
        if (waiting > 0) {
            m_drawn++;
            m_left_behind += waiting - 1;
        }

        if (m_since_skip >= 0) {
            m_since_skip++;
            if (waiting == 0) {
                m_window = m_window * 2 > MAX_WINDOW ? MAX_WINDOW : m_window * 2;
                m_since_skip = -1;
            } else if (m_since_skip >= MAX_WINDOW) {
                m_window = m_window / 2 < MIN_WINDOW ? MIN_WINDOW : m_window / 2;
                m_since_skip = -1;
            }
        }

        if (waiting < 2) {
            m_spare_draws = 0;
            return false;
        }

        if (++m_spare_draws < m_window)
            return false;

        m_spare_draws = 0;
        m_since_skip = 0;
        return true;
    }

    [[nodiscard]] double averageLeftBehind() const {
        return m_drawn == 0 ? 0 : double(m_left_behind) / double(m_drawn);
    }
    [[nodiscard]] int window() const { return m_window; }

  private:
    int m_window = MIN_WINDOW;
    int m_spare_draws = 0;
    int m_since_skip = -1;
    size_t m_drawn = 0;
    size_t m_left_behind = 0;
};

} // namespace selene
