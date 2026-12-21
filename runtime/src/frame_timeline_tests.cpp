// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// frame_timeline.h on every platform: nothing recorded without --diagnostics timeline; with it, events keep their
// order, values, clock (galaxy::qpc_now) and thread, and the exit's file is what tools/perf/timeline_digest.py reads
// (the NBTL0001 header: version, ticks a second, records written and kept, process). Before 11-18 the timeline's
// clock read 0 and it wrote no file outside Windows.
#include "galaxy/frame_timeline.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_paths.h"
#include "galaxy/platform_time.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool value, const char* text) {
    if (!value) throw std::runtime_error(text);
}
}  // namespace

int main() {
    namespace tl = galaxy::timeline;
    try {
        const std::filesystem::path file =
            std::filesystem::temp_directory_path() /
            ("frame_timeline_tests-" + std::to_string(galaxy::current_process_id()) + ".bin");

        tl::initialize();
        check(!tl::enabled(), "no timeline without --diagnostics timeline");
        tl::record(tl::Event::GameFrame, 1u);
        check(tl::g_state.next.load() == 0u, "a timeline that is off records nothing in it");

        // The rolling trace: on without the timeline, the last kRollingRecords events, written oldest first.
        check(tl::recording() && tl::g_rolling.next.load() == 1u, "the rolling trace keeps the event instead");
        for (std::uint64_t i = 0u; i < 20000u; ++i) {
            tl::record(tl::Event::GameFrame, i);
        }
        const std::filesystem::path folder =
            std::filesystem::temp_directory_path() / ("frame_timeline_tests-" + std::to_string(galaxy::current_process_id()));
        std::filesystem::create_directories(folder);
        tl::g_rolling.folder = folder;
        // A Present in play 2 s after the one before: a slow frame, the trace written.
        tl::note_present(true);
        tl::g_last_present_in_play.store(tl::now() - 2u * static_cast<std::uint64_t>(galaxy::qpc_frequency()));
        tl::note_present(true);
        const std::filesystem::path rolled = folder / ("slow-frame-" + std::to_string(galaxy::current_process_id()) + "-1.bin");
        std::FILE* roll = galaxy::open_path(rolled, "rb");
        check(roll != nullptr, "a slow frame in play writes the rolling trace");
        std::uint64_t roll_header[8]{};
        std::vector<tl::Record> rolled_records(tl::kRollingRecords + 1u);
        const bool roll_header_read = std::fread(roll_header, sizeof(roll_header), 1u, roll) == 1u;
        const std::size_t rolled_read = std::fread(rolled_records.data(), sizeof(tl::Record), rolled_records.size(), roll);
        std::fclose(roll);
        const std::uint64_t written = 1u + 20000u + 1u;  // the first event, the 20,000, the slow frame
        check(roll_header_read && roll_header[1] == 2u && roll_header[3] == tl::kRollingRecords && roll_header[4] == written &&
                  rolled_read == tl::kRollingRecords,
              "version 2, the last 16,384 of the events written");
        const tl::Record& last = rolled_records[tl::kRollingRecords - 1u];
        check(rolled_records[0].a == written - tl::kRollingRecords - 1u && rolled_records[0].valid == 1u &&
                  rolled_records[tl::kRollingRecords - 2u].a == 19999u,
              "oldest first, none lost between");
        check(last.event == static_cast<std::uint16_t>(tl::Event::SlowFrame) && last.a >= 1'900'000u && last.a <= 2'100'000u,
              "the slow frame is the last event, its gap in microseconds");
        tl::note_present(false);
        tl::note_present(true);
        check(tl::g_rolling.next.load() == written, "out of play, and the first Present back in play, count no gap");
        for (unsigned d = 0u; d < tl::kRollingDumps + 2u; ++d) {
            (void)tl::dump_rolling("a test");
        }
        unsigned files = 0u;
        for (const auto& entry : std::filesystem::directory_iterator(folder)) {
            files += entry.path().filename().string().rfind("slow-frame-", 0u) == 0u ? 1u : 0u;
        }
        check(files == tl::kRollingDumps, "at most four dumps a run");
        // A run of slow frames leaves the last for the watchdog: what led to a hang is always written.
        tl::g_rolling.dumps.store(0u);
        for (unsigned d = 0u; d < tl::kRollingDumps + 2u; ++d) {
            tl::g_last_present_in_play.store(tl::now() - 2u * static_cast<std::uint64_t>(galaxy::qpc_frequency()));
            tl::note_present(true);
        }
        check(tl::g_rolling.dumps.load() == tl::kRollingDumps - 1u, "slow frames leave one of a run's dumps");
        check(tl::dump_rolling("the watchdog") && !tl::dump_rolling("the watchdog"), "which the watchdog takes");
        // Earlier runs' files: the folder keeps the newest, and nothing that is not its own goes.
        const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
        for (unsigned d = 0u; d < tl::kRollingKept + 3u; ++d) {
            const std::filesystem::path earlier = folder / ("slow-frame-1-" + std::to_string(d) + ".bin");
            std::FILE* const made = galaxy::open_path(earlier, "wb");
            check(made != nullptr && std::fclose(made) == 0, "an earlier run's file");
            std::filesystem::last_write_time(earlier, old - std::chrono::minutes(d));
        }
        std::FILE* const other = galaxy::open_path(folder / "timeline-1.bin", "wb");
        check(other != nullptr && std::fclose(other) == 0, "a file of another kind");
        std::filesystem::last_write_time(folder / "timeline-1.bin", old - std::chrono::hours(9));
        for (unsigned d = 1u; d <= tl::kRollingDumps; ++d) {  // this run's go: the next takes the first one's name
            std::filesystem::remove(folder / ("slow-frame-" + std::to_string(galaxy::current_process_id()) + "-" + std::to_string(d) + ".bin"));
        }
        tl::g_rolling.dumps.store(0u);
        check(tl::dump_rolling("a test"), "a later run's dump");
        unsigned kept = 0u;
        for (const auto& entry : std::filesystem::directory_iterator(folder)) {
            kept += entry.path().filename().string().rfind("slow-frame-", 0u) == 0u ? 1u : 0u;
        }
        check(kept == tl::kRollingKept, "the folder keeps the newest eight");
        check(std::filesystem::exists(rolled) && std::filesystem::exists(folder / "slow-frame-1-6.bin") &&
                  !std::filesystem::exists(folder / "slow-frame-1-7.bin") && std::filesystem::exists(folder / "timeline-1.bin"),
              "the oldest go, and only its own");
        std::error_code removed;
        std::filesystem::remove_all(folder, removed);

        galaxy::g_launch_args.diagnostics = galaxy::kDiagnoseTimeline;
        galaxy::g_launch_args.timeline = file;
        tl::initialize();
        check(tl::enabled(), "--diagnostics timeline turns it on");
        const std::uint64_t before = tl::now();
        tl::record(tl::Event::SlotWaitBegin, 7u);
        tl::record(tl::Event::SlotWaitEnd, 7u);
        tl::record(tl::Event::ContentTime, 2u, 1u);
        // A Direct3D present drawn for a refresh (dxgi_pacing.h): the refresh's moment, the present's count, when it was ready.
        tl::record_at(tl::Event::DisplayModel, tl::now(), 5u, 9u);
        const std::uint64_t after = tl::now();
        check(before != 0u && after >= before, "the clock reads the platform's");
        tl::dump();
        check(!tl::enabled(), "the exit's dump ends recording");

        std::FILE* in = galaxy::open_path(file, "rb");
        check(in != nullptr, "the dump writes the file --timeline names");
        std::uint64_t header[8]{};
        std::vector<tl::Record> records(5u);
        const bool header_read = std::fread(header, sizeof(header), 1u, in) == 1u;
        const std::size_t read = std::fread(records.data(), sizeof(tl::Record), records.size(), in);
        std::fclose(in);
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        check(header_read && read == 4u, "a header and the four records, nothing more");
        check(std::memcmp(&header[0], "NBTL0001", 8u) == 0 && header[1] == 1u, "format NBTL0001, version 1");
        check(header[2] == static_cast<std::uint64_t>(galaxy::qpc_frequency()) && header[2] != 0u,
              "the header gives the clock's ticks a second");
        check(header[3] == 4u && header[4] == 4u, "four records kept of four written");
        check(header[5] == galaxy::current_process_id(), "the header names the process");
        check(records[0].event == static_cast<std::uint16_t>(tl::Event::SlotWaitBegin) &&
                  records[1].event == static_cast<std::uint16_t>(tl::Event::SlotWaitEnd) &&
                  records[2].event == static_cast<std::uint16_t>(tl::Event::ContentTime) &&
                  records[3].event == static_cast<std::uint16_t>(tl::Event::DisplayModel) && records[3].event == 39u,
              "the events in their order");
        check(records[0].a == 7u && records[1].a == 7u && records[2].a == 2u && records[2].b == 1u && records[3].a == 5u &&
                  records[3].b == 9u,
              "each event's values");
        for (std::size_t i = 0u; i < 4u; ++i) {
            check(records[i].valid == 1u, "every record is marked written");
            check(records[i].qpc >= before && records[i].qpc <= after, "every record's moment is on the clock");
            check(records[i].thread != 0u && records[i].thread == records[0].thread,
                  "every record names this thread");
        }
        check(records[0].qpc <= records[1].qpc && records[1].qpc <= records[2].qpc && records[2].qpc <= records[3].qpc,
              "moments in order");
    } catch (const std::exception& error) {
        std::cerr << "frame_timeline_tests: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "frame_timeline_tests: pass\n";
    return 0;
}
