#include "SessionRecorder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace selene {

namespace {

constexpr size_t MAX_EVENTS = 20; // Per second

// Averages over no frames at all come out as "not a number".
double number(double value) { return std::isfinite(value) ? value : 0; }

// A counter that restarted at zero has counted "now" since then.
size_t growth(size_t before, size_t now) {
    return now >= before ? now - before : now;
}

std::vector<fs::path> recordings(const std::string& folder) {
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        if (it->path().extension() == ".csv" &&
            SessionRecorder::isName(it->path().stem().string()))
            files.push_back(it->path());
    }
    // The names start with the date, so the oldest comes first.
    std::sort(files.begin(), files.end());
    return files;
}

} // namespace

SessionRecorder& SessionRecorder::instance() {
    static SessionRecorder recorder;
    return recorder;
}

bool SessionRecorder::isName(const std::string& name) {
    return name.size() == 24 &&
           std::all_of(name.begin(), name.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                      c == '-' || c == '_';
           });
}

void SessionRecorder::prepare(const std::string& name) {
    end();
    std::lock_guard<std::mutex> control(m_control);
    std::lock_guard<std::mutex> data(m_data);
    m_name = isName(name) ? name : "";
    m_zero = Clock::now();
}

void SessionRecorder::begin(const std::string& folder,
                            const RecordedSettings& settings) {
    std::lock_guard<std::mutex> control(m_control);
    if (m_name.empty() || m_writer.joinable())
        return;

    std::error_code error;
    fs::create_directories(folder, error);
    auto files = recordings(folder);
    for (size_t i = 0; i + MAX_FILES <= files.size(); i++)
        fs::remove(files[i], error);

    char stream[160];
    std::snprintf(stream, sizeof(stream),
                  "# Selene %s, settings: %s, asked for: %dx%d, %d FPS, %d kbps\n",
                  settings.version.c_str(),
                  settings.automatic ? "automatic" : "manual", settings.width,
                  settings.height, settings.fps, settings.bitrate);
    const std::string head =
        "# Selene recording 1, side: device, session: " + m_name + "\n" +
        stream +
        "# Second 0 and the frame numbers are the same in both files of a "
        "session\n"
        "seconds,frame,received_fps,lost_frames,decoded_fps,drawn_fps,mbps,"
        "pc_ms,receive_ms,decode_ms,draw_ms,round_trip_ms,"
        "round_trip_variance_ms,queue,average_spare_frames,dropped,skipped,"
        "repeated,event\n";

    {
        std::lock_guard<std::mutex> data(m_data);
        m_stopping = false;
        m_lastFrame = 0;
        m_second = {};
        m_sample = {};
        m_events.clear();
    }
    m_writer = std::thread(&SessionRecorder::write, this,
                           (fs::path(folder) / (m_name + ".csv")).string(),
                           head);
    m_name.clear();
    m_active = true;
}

void SessionRecorder::end() {
    std::lock_guard<std::mutex> control(m_control);
    m_name.clear();
    if (!m_writer.joinable())
        return;

    m_active = false;
    {
        std::lock_guard<std::mutex> data(m_data);
        m_stopping = true;
    }
    m_wake.notify_all();
    m_writer.join();
}

void SessionRecorder::frame(int number, int bytes, int pcTenthsOfMs) {
    if (!m_active)
        return;

    std::lock_guard<std::mutex> data(m_data);
    if (m_lastFrame > 0 && number > m_lastFrame + 1)
        m_second.lost += number - m_lastFrame - 1;
    m_lastFrame = number;
    m_second.frames++;
    m_second.bytes += bytes;
    if (pcTenthsOfMs > 0) {
        m_second.timedByPc++;
        m_second.pcTenths += pcTenthsOfMs;
    }
}

void SessionRecorder::sample(const RecordedSample& sample) {
    if (!m_active)
        return;

    std::lock_guard<std::mutex> data(m_data);
    m_second.samples++;
    m_second.queueTotal += sample.queue;
    m_second.dropped += growth(m_sample.dropped, sample.dropped);
    m_second.skipped += growth(m_sample.skipped, sample.skipped);
    m_second.repeated += growth(m_sample.repeated, sample.repeated);
    m_sample = sample;
}

void SessionRecorder::event(const std::string& text) {
    if (!m_active)
        return;

    std::lock_guard<std::mutex> data(m_data);
    if (m_events.size() < MAX_EVENTS)
        m_events.push_back({Clock::now(), text});
}

void SessionRecorder::write(std::string path, std::string head) {
    std::ofstream file(path, std::ios::binary);
    file << head;
    size_t written = head.size();
    const auto line = [&](const std::string& text) {
        if (written + text.size() < MAX_BYTES) {
            file << text;
            written += text.size();
        }
    };

    std::unique_lock<std::mutex> data(m_data);
    const auto zero = m_zero;
    const auto seconds = [zero](Clock::time_point time) {
        return std::chrono::duration<double>(time - zero).count();
    };
    auto last = Clock::now();
    auto next = last;
    bool stopping = false;
    while (!stopping) {
        next += std::chrono::seconds(1);
        stopping = m_wake.wait_until(data, next, [this] { return m_stopping; });

        const Second second = m_second;
        const RecordedSample sample = m_sample;
        const int lastFrame = m_lastFrame;
        std::vector<Event> events;
        events.swap(m_events);
        m_second = {};
        data.unlock();

        char text[400];
        for (const Event& event : events) {
            std::snprintf(text, sizeof(text), "%.3f,,,,,,,,,,,,,,,,,,\"%.200s\"\n",
                          seconds(event.time), event.text.c_str());
            line(text);
        }

        const auto now = Clock::now();
        const double length = std::chrono::duration<double>(now - last).count();
        if (length >= 0.1) {
            last = now;
            char frame[16] = "";
            char pcMs[24] = "";
            if (second.frames > 0)
                std::snprintf(frame, sizeof(frame), "%d", lastFrame);
            char roundTrip[32] = ",";
            if (second.timedByPc > 0)
                std::snprintf(pcMs, sizeof(pcMs), "%.2f",
                              second.pcTenths / 10. / second.timedByPc);
            if (sample.hasRoundTrip)
                std::snprintf(roundTrip, sizeof(roundTrip), "%u,%u",
                              unsigned(sample.roundTripMs),
                              unsigned(sample.roundTripVarianceMs));
            std::snprintf(
                text, sizeof(text),
                "%.3f,%s,%.1f,%d,%.1f,%.1f,%.2f,%s,%.2f,%.2f,%.2f,%s,%.2f,%.2f,"
                "%zu,%zu,%zu,\n",
                seconds(now), frame, second.frames / length, second.lost,
                number(sample.decodedFps), number(sample.drawnFps),
                second.bytes * 8 / 1e6 / length, pcMs,
                number(sample.receiveMs), number(sample.decodeMs),
                number(sample.drawMs), roundTrip,
                second.samples ? double(second.queueTotal) / second.samples : 0.,
                sample.averageLeftBehind, second.dropped, second.skipped,
                second.repeated);
            line(text);
        }
        file.flush();
        data.lock();
    }
    data.unlock();
    char text[80];
    std::snprintf(text, sizeof(text), "%.3f,,,,,,,,,,,,,,,,,,\"Session ended\"\n",
                  seconds(Clock::now()));
    file << text;
}

void SessionRecorder::handOver(
    const std::string& folder,
    const std::function<bool(const std::string&, const std::string&)>& send) {
    for (const auto& path : recordings(folder)) {
        std::string content;
        {
            std::ifstream file(path, std::ios::binary);
            content.assign(std::istreambuf_iterator<char>(file), {});
        }
        std::error_code error;
        if (send(path.stem().string(), content))
            fs::remove(path, error);
    }
}

} // namespace selene
