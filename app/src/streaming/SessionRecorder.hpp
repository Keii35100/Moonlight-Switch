#pragma once

// Selene: records one streaming session for troubleshooting.
// Recording is switched on in Helios: the PC then names a recording in its
// answer to the launch request, and hands both files to the user afterwards.
//
// A recording holds measurements and a short list of events. Moonlight's own
// log is not used, because it holds the stream key and pairing data.
//
// Plain C++ without Switch or FFmpeg types, so it can be tested on any
// computer (see tests/session_recorder_test.cpp).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace selene {

struct RecordedSettings {
    std::string version;
    bool automatic = false;
    int width = 0;
    int height = 0;
    int fps = 0;
    int bitrate = 0; // kbps
};

// What the drawing thread knows, taken a few times per second.
// The counters may restart at zero when the stream restarts.
struct RecordedSample {
    float decodedFps = 0;
    float drawnFps = 0;
    float receiveMs = 0;
    float decodeMs = 0;
    float drawMs = 0;
    size_t queue = 0;
    double averageLeftBehind = 0;
    size_t dropped = 0;
    size_t skipped = 0;
    size_t repeated = 0;
    bool hasRoundTrip = false;
    uint32_t roundTripMs = 0;
    uint32_t roundTripVarianceMs = 0;
};

class SessionRecorder {
  public:
    static constexpr size_t MAX_FILES = 10;
    static constexpr size_t MAX_BYTES = 4 * 1024 * 1024; // The PC takes 5 MB

    static SessionRecorder& instance();
    ~SessionRecorder() { end(); }

    // The PC answered the launch request. Second 0 is now, as on the PC.
    // An empty or unexpected name means: do not record.
    void prepare(const std::string& name);

    // Starts the file, if the PC asked for one.
    void begin(const std::string& folder, const RecordedSettings& settings);
    void end();

    [[nodiscard]] bool active() const { return m_active; }

    // These only add numbers in memory. Another thread writes the file, so a
    // slow SD card can't delay the picture.
    void frame(int number, int bytes, int pcTenthsOfMs);
    void sample(const RecordedSample& sample);
    void event(const std::string& text);

    // Gives each finished recording to send(name, content), and deletes it
    // when that returns true. The others are kept for the next time.
    static void handOver(
        const std::string& folder,
        const std::function<bool(const std::string&, const std::string&)>& send);

    static bool isName(const std::string& name);

  private:
    using Clock = std::chrono::steady_clock;

    struct Second {
        int frames = 0;
        int lost = 0;
        long long bytes = 0;
        int timedByPc = 0;
        long long pcTenths = 0;
        int samples = 0;
        size_t queueTotal = 0;
        size_t dropped = 0;
        size_t skipped = 0;
        size_t repeated = 0;
    };

    struct Event {
        Clock::time_point time;
        std::string text;
    };

    void write(std::string path, std::string head);

    std::mutex m_control; // Guards starting and ending.
    std::string m_name;
    std::thread m_writer;

    std::mutex m_data; // Guards everything below. Held for a few additions only.
    std::condition_variable m_wake;
    Clock::time_point m_zero;
    bool m_stopping = false;
    int m_lastFrame = 0;
    Second m_second;
    RecordedSample m_sample;
    std::vector<Event> m_events;

    std::atomic<bool> m_active{false};
};

} // namespace selene
