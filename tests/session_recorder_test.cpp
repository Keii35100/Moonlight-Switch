// Runs on any computer:
//   g++ -std=c++17 -Wall -Wextra -pthread -Iapp/src/streaming tests/session_recorder_test.cpp app/src/streaming/SessionRecorder.cpp -o /tmp/session_recorder_test && /tmp/session_recorder_test

#include "SessionRecorder.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

using namespace selene;
namespace fs = std::filesystem;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);         \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

static bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

int main() {
    const std::string folder =
        (fs::temp_directory_path() / "selene-recorder-test").string();
    fs::remove_all(folder);
    const std::string name = "2026-12-25_10-02-43_ab12";
    auto& recorder = SessionRecorder::instance();

    // Without a proper name from the PC, nothing is recorded.
    for (const char* wrong : {"", "../../../../switch/a.nro", "2026"}) {
        recorder.prepare(wrong);
        recorder.begin(folder, {});
        CHECK(!recorder.active());
    }
    recorder.frame(1, 1, 1);
    recorder.event("ignored");
    CHECK(!fs::exists(folder));

    recorder.prepare(name);
    RecordedSettings settings;
    settings.version = "0.1.0";
    settings.automatic = true;
    settings.width = 1280;
    settings.height = 720;
    settings.fps = 60;
    settings.bitrate = 10000;
    recorder.begin(folder, settings);
    CHECK(recorder.active());
    recorder.event("Connection started");

    std::thread network([&] {
        for (int i = 1; i <= 120; i++) {
            if (i % 40 != 0) // 40, 80 and 120 get lost; only the first two show
                recorder.frame(i, 20000, i % 3 ? 52 : 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
    for (int i = 0; i < 8; i++) {
        RecordedSample sample;
        sample.decodedFps = 60;
        sample.receiveMs = std::numeric_limits<float>::quiet_NaN();
        sample.queue = 2;
        sample.skipped = i < 4 ? 5 : 1; // The counter restarts in between
        sample.hasRoundTrip = i > 2;
        sample.roundTripMs = 3;
        recorder.sample(sample);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    network.join();
    recorder.end();
    recorder.end();
    CHECK(!recorder.active());

    int sent = 0;
    std::string content;
    SessionRecorder::handOver(folder, [&](const std::string& given, const std::string& text) {
        sent++;
        content = text;
        CHECK(given == name);
        return false;
    });
    CHECK(sent == 1);
    std::printf("%s", content.c_str());
    CHECK(content.rfind("# Selene recording 1, side: device, session: " + name + "\n", 0) == 0);
    CHECK(contains(content, "settings: automatic, asked for: 1280x720, 60 FPS, 10000 kbps"));
    CHECK(contains(content, "\"Connection started\"\n"));
    CHECK(contains(content, "\"Session ended\"\n"));
    CHECK(!contains(content, "nan"));

    // Every line has the same columns, and the counters add up.
    std::istringstream lines(content);
    std::string line;
    long columns = 0;
    int lost = 0, skipped = 0;
    while (std::getline(lines, line)) {
        if (line[0] == '#')
            continue;
        const long commas = std::count(line.begin(), line.end(), ',');
        if (columns == 0) {
            columns = commas;
            continue;
        }
        CHECK(commas == columns);
        std::vector<std::string> cells;
        std::istringstream row(line);
        for (std::string cell; std::getline(row, cell, ',');)
            cells.push_back(cell);
        lost += std::atoi(cells[3].c_str());
        skipped += std::atoi(cells[16].c_str());
    }
    CHECK(lost == 2);
    CHECK(skipped == 6);

    // A recording is deleted once the PC has it.
    SessionRecorder::handOver(folder, [](const std::string&, const std::string&) { return true; });
    CHECK(fs::is_empty(folder));

    // Only the newest are kept when the PC can't be reached.
    for (int i = 10; i < 25; i++)
        std::ofstream(folder + "/2020-01-01_00-00-" + std::to_string(i) + "_ab12.csv") << "old";
    recorder.prepare(name);
    recorder.begin(folder, settings);
    recorder.end();
    CHECK(std::distance(fs::directory_iterator(folder), {}) == long(SessionRecorder::MAX_FILES));
    CHECK(!fs::exists(folder + "/2020-01-01_00-00-15_ab12.csv"));
    CHECK(fs::exists(folder + "/2020-01-01_00-00-16_ab12.csv"));

    fs::remove_all(folder);
    std::printf("All recording tests passed\n");
}
