// Tests for galaxy/launch_args.h: the names --diagnostics takes, and the folders found wherever they stand.
#include "galaxy/launch_args.h"

#include <cstdint>
#include <iostream>
#include <string_view>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

// The list parses to `expected` in the Diagnostic word and `rt_expected` in the ray tracer's.
bool parses_both(std::string_view list, std::uint64_t expected, std::uint32_t rt_expected,
                 unsigned share = galaxy::kHintShareDefault) {
    std::uint64_t what = ~std::uint64_t{0};
    std::uint32_t rt_what = ~std::uint32_t{0};
    unsigned hint_share = galaxy::kHintShareDefault;
    std::string_view unknown;
    return galaxy::diagnostics_from_text(list, what, rt_what, hint_share, unknown) && what == expected &&
           rt_what == rt_expected && hint_share == share;
}

bool parses(std::string_view list, std::uint64_t expected, unsigned share = galaxy::kHintShareDefault) {
    return parses_both(list, expected, 0u, share);
}

bool parses_rt(std::string_view list, std::uint32_t rt_expected) {
    return parses_both(list, 0u, rt_expected);
}

bool refuses(std::string_view list, std::string_view named) {
    std::uint64_t what = 0u;
    std::uint32_t rt_what = 0u;
    unsigned hint_share = galaxy::kHintShareDefault;
    std::string_view unknown;
    return !galaxy::diagnostics_from_text(list, what, rt_what, hint_share, unknown) && unknown == named;
}

}  // namespace

int main() {
    using namespace galaxy;
    bool ok = true;
    ok &= expect(parses("present-stats,thread-cpu", kDiagnosePresentStats | kDiagnoseThreadCpu), "two names");
    ok &= expect(parses("1", kDiagnoseTimeline | kDiagnoseFrameTails | kDiagnosePointerLatency | kDiagnosePresentStats |
                                 kDiagnoseGpuPasses),
                 "the launcher's recording");
    ok &= expect(parses("0", 0u), "nothing");
    {
        // The folders after an option the game does not know: the pairs no longer line up, the folder is still found.
        const char* const unknown_first[] = {"nebula", "--print-defaults", "--data", "/d", "--settings", "/s"};
        ok &= expect(option_value_at(6, unknown_first, "--data") == 3, "--data after an option with no value");
        ok &= expect(option_value_at(6, unknown_first, "--settings") == 5, "--settings after an option with no value");
        const char* const paired[] = {"nebula", "--pak", "game.pak", "--crash-dumps", "/c"};
        ok &= expect(option_value_at(5, paired, "--crash-dumps") == 4, "a folder in its pair");
        ok &= expect(option_value_at(5, paired, "--data") == -1, "no --data given");
        const char* const no_value[] = {"nebula", "--pak", "game.pak", "--data"};
        ok &= expect(option_value_at(4, no_value, "--data") == -1, "--data with no value after it");
    }
    ok &= expect(parses("", 0u), "an empty list");
    ok &= expect(parses("frames", kDiagnoseFrames), "a set");
    ok &= expect(parses("heaps", kDiagnoseMemory | kDiagnoseHeaps), "heaps include memory");
    ok &= expect(parses("loads,profile", kDiagnoseSceneLoads | kDiagnoseFileReads | kDiagnoseProfile), "a set and a name");
    ok &= expect(parses("loads,cold-store", kDiagnoseSceneLoads | kDiagnoseFileReads | kDiagnoseColdStore), "the cold store");
    ok &= expect(refuses("timeline,frame", "frame"), "a prefix is not a name");
    ok &= expect(refuses("Timeline", "Timeline"), "names are lower case");
    ok &= expect(refuses("memory,", ""), "an empty name after a comma");
    std::uint64_t every = 0u;
    for (const DiagnosticName& entry : kDiagnosticNames) {
        every |= entry.what;
    }
    ok &= expect(parses("first-start,tight-whole,frame-pass-split",
                        kDiagnoseFirstStart | kDiagnoseTightWhole | kDiagnoseFramePassSplit),
                 "G10.14's A/B names");
    ok &= expect(parses("material-rows", kDiagnoseMaterialRows), "the constant rows' load check has its name");
    ok &= expect(parses("kept-steps", kDiagnoseKeptSteps), "the kept steps' check has its name");
    ok &= expect(parses("store-check", kDiagnoseStoreCheck), "the unstored depth's check has its name");
    ok &= expect(parses("record-all", kDiagnoseRecordAll), "the recorded path's check has its name");
    ok &= expect(parses("walk-every-picture", kDiagnoseWalkEveryPicture), "the replay's before measure has its name");
    ok &= expect(parses("replay-check", kDiagnoseReplayCheck), "the replay's check has its name");
    ok &= expect(parses_rt("rt-reference", kRtDiagnoseReference), "the tracer's reference has its name");
    ok &= expect(parses_rt("rt-paths", kRtDiagnosePaths), "the path-traced reference has its name");
    ok &= expect(parses_rt("rt-view-source", 1u << kRtDiagnoseViewShift) && parses_rt("rt-view-bounce-own", kRtDiagnoseView) &&
                     parses_rt("rt-view-light,rt-paths", (3u << kRtDiagnoseViewShift) | kRtDiagnosePaths),
                 "each developer view names its number in the view's bits");
    ok &= expect(parses_rt("rt-toggle", kRtDiagnoseToggle) && (kRtDiagnoseToggle & kRtDiagnoseView) == 0u,
                 "the tracer's off-and-on run has its name, apart from the views' bits");
    ok &= expect(parses_rt("rt-no-history", kRtDiagnoseNoHistory), "the tracer's history-free run has its name");
    ok &= expect(parses_rt("rt-items", kRtDiagnoseItems) && (kRtDiagnoseItems & (kRtDiagnoseView | kRtDiagnoseToggle)) == 0u,
                 "the tracer's census of items has its name, apart from the views' bits");
    ok &= expect(parses_both("timeline,rt-items,memory", kDiagnoseTimeline | kDiagnoseMemory, kRtDiagnoseItems),
                 "a list names both words' items");
    ok &= expect(LaunchArgs{}.rt_diagnostics == 0u, "none of the tracer's runs is on by default");
    std::uint32_t rt_every = 0u;
    for (const RtDiagnosticName& entry : kRtDiagnosticNames) {
        rt_every |= entry.what;
    }
    ok &= expect(rt_every == (kRtDiagnoseDroppedPictures << 1u) - 1u, "every bit of the tracer's word has a name");
    ok &= expect(parses_rt("rt-frame-counts", kRtDiagnoseFrameCounts) && (kRtDiagnoseFrameCounts & (kRtDiagnoseSignal | kRtDiagnoseSignalStage)) == 0u,
                 "the water's frame-by-frame counts have their name, apart from the signals' bits");
    ok &= expect(parses_rt("rt-dropped-pictures", kRtDiagnoseDroppedPictures), "the planted drops have their name");
    ok &= expect(parses_rt("rt-signals", kRtDiagnoseSignals) &&
                     parses_rt("rt-signal-air,rt-signal-lost", (8u << kRtDiagnoseSignalShift) | (4u << kRtDiagnoseSignalStageShift)) &&
                     (kRtDiagnoseSignals & (kRtDiagnoseSignal | kRtDiagnoseSignalStage)) == 0u && (kRtDiagnoseSignal & kRtDiagnoseSignalStage) == 0u,
                 "the signals' measure and each signal shown alone have their names, in bits of their own");
    ok &= expect(parses_rt("rt-cold-pipelines", kRtDiagnoseColdPipelines), "the cold start's measure has its name");
    ok &= expect(parses_rt("rt-from-zero", kRtDiagnoseFromZero), "the tracer's start at a test's frame 0 has its name");
    ok &= expect(parses_rt("rt-no-glow", kRtDiagnoseNoGlow) && (kRtDiagnoseNoGlow & (kRtDiagnoseView | kRtDiagnosePathsHeld)) == 0u,
                 "rt-no-glow is a bit of its own");
    ok &= expect(parses_rt("rt-paths,rt-paths-held", kRtDiagnosePaths | kRtDiagnosePathsHeld) && (kRtDiagnosePathsHeld & kRtDiagnosePaths) == 0u,
                 "the held reference has its name, a word of its own beside rt-paths");
    ok &= expect(parses_rt("rt-pass-times", kRtDiagnosePassTimes) && (kRtDiagnosePassTimes & (kRtDiagnoseView | kRtDiagnoseItems)) == 0u,
                 "the tracer's pass times have their name, apart from the views' bits and the census");
    ok &= expect(parses("distance-models", kDiagnoseDistanceModels) && (LaunchArgs{}.diagnostics & kDiagnoseDistanceModels) == 0u,
                 "distance-models is a run of its own, off by default");
    ok &= expect(parses("detail-steps", kDiagnoseDetailSteps) && (LaunchArgs{}.diagnostics & kDiagnoseDetailSteps) == 0u,
                 "the detail levels' walk has its name and is off by default");
    ok &= expect(parses("no-dxgi14,fail-swap-create,fail-swap-query",
                        kDiagnoseNoDxgi14 | kDiagnoseFailSwapCreate | kDiagnoseFailSwapQuery),
                 "P-367's planted failures have their names");
    ok &= expect(parses("cold-store", kDiagnoseColdStore), "N-1083's cold store has its name");
    ok &= expect(parses("no-dxgi14,d3d11-0", kDiagnoseNoDxgi14 | kDiagnoseD3D11Level0) &&
                     (LaunchArgs{}.diagnostics & kDiagnoseD3D11Level0) == 0u,
                 "Windows 7's Direct3D 11 path has its name and is off by default");
    ok &= expect(parses("vk10-min", kDiagnoseVulkan10Min) && (LaunchArgs{}.diagnostics & kDiagnoseVulkan10Min) == 0u,
                 "the Vulkan 1.0 path's test has its name and is off by default");
    // Bits 38-41 are G10.14's (its first-start probe and pass split), written on its own branch; once both have landed the
    // line is every == (kDiagnoseDistanceModels << 1u) - 1u.
    ok &= expect(parses("texture-refuse", kDiagnoseTextureRefuse) && (LaunchArgs{}.diagnostics & kDiagnoseTextureRefuse) == 0u,
                 "the out-of-memory degrade's planted refusal has its name and is off by default");
    ok &= expect((every | (std::uint64_t{15} << 38u)) == (kDiagnoseDistanceModels << 1u) - 1u, "every diagnostic has a name");
    ok &= expect(parses("overlay-probe", kDiagnoseOverlayProbe) && (LaunchArgs{}.diagnostics & kDiagnoseOverlayProbe) == 0u,
                 "the touch controls' probe has its name and is off by default");
    // G10.12's A/B of what the game asks of SurfaceFlinger (Android): its three names, none on by default.
    ok &= expect(parses("sf-window-above,present-plain,vote-fixed", kDiagnoseWindowAbove | kDiagnosePresentPlain | kDiagnoseVoteFixed) &&
                     kDiagnoseWindowAbove == (std::uint64_t{1} << 42u) &&
                     (LaunchArgs{}.diagnostics & (kDiagnoseWindowAbove | kDiagnosePresentPlain | kDiagnoseVoteFixed)) == 0u,
                 "the SurfaceFlinger variants have their names and are off by default");
    // The hint's target as a share of its cycle (G10.4): a whole per cent from 10 to 100, 100 when not given.
    ok &= expect(LaunchArgs{}.hint_share == 100u && kHintShareDefault == 100u, "the hint's share is 100 by default");
    ok &= expect(parses("timeline", kDiagnoseTimeline, 100u), "a list without the share leaves it at 100");
    ok &= expect(parses("hint-share-80", 0u, 80u), "the share 80");
    ok &= expect(parses("hint-share-10", 0u, 10u) && parses("hint-share-100", 0u, 100u) && parses("hint-share-67", 0u, 67u),
                 "the share's ends, 10 and 100, and 67");
    ok &= expect(parses("hint-share-20,timeline", kDiagnoseTimeline, 20u), "the share beside a name");
    ok &= expect(refuses("hint-share-0", "hint-share-0"), "the share 0 is refused");
    ok &= expect(refuses("hint-share-101", "hint-share-101"), "the share 101 is refused");
    ok &= expect(refuses("hint-share-9", "hint-share-9"), "a share under 10 is refused");
    ok &= expect(refuses("hint-share-eighty", "hint-share-eighty"), "a share in words is refused");
    ok &= expect(refuses("hint-share-8x", "hint-share-8x") && refuses("hint-share--80", "hint-share--80") &&
                     refuses("hint-share-080", "hint-share-080") && refuses("hint-share-", "hint-share-") &&
                     refuses("hint-share-1000", "hint-share-1000"),
                 "a share that is not a plain whole number is refused");
    ok &= expect(refuses("hint-share", "hint-share"), "the share's name alone is refused");
    ok &= expect(refuses("hint-per-step", "hint-per-step") && refuses("hint-pipeline", "hint-pipeline"),
                 "the two variants G10.4m deleted have no name");
    ok &= expect(parses("hint-share-90,pace-fault", kDiagnosePaceFault, 90u), "a share and a name together");
    ok &= expect(parses("old-governors", kDiagnoseOldGovernors), "the old governors have their name");
    ok &= expect(parses("pace-fault", kDiagnosePaceFault), "the planted pacing fault has its name");
    ok &= expect(parses("pace-depth", kDiagnosePaceDepth), "the planted deeper queue has its name");
    ok &= expect(parses("pace-fault,pace-depth", kDiagnosePaceFault | kDiagnosePaceDepth), "both planted faults at once");
    ok &= expect(refuses("pace", "pace"), "a prefix of pace-fault is not a name");
    ok &= expect(parses("gpu-ramp", kDiagnoseGpuRamp), "the planted GPU ramp has its name");
    ok &= expect(parses("arbiter-late", kDiagnoseArbiterLate), "the arbiter of lates alone has its name");
    ok &= expect(parses("gpu-ramp,arbiter-late", kDiagnoseGpuRamp | kDiagnoseArbiterLate), "the ramp with the old arbiter");
    ok &= expect(LaunchArgs{}.diagnostics == 0u, "neither is on by default");
    ok &= expect(kGpuRampMostMs > 1000.0 / 60.0 && kGpuRampSeconds >= 10.0, "the ramp passes a game step, over seconds");
    // G10.7's queue variants (Android's swap chain), each alone and together, off by default; the bits past 32 hold.
    ok &= expect(parses("images-min", kDiagnoseImagesMin), "the least images has its name");
    ok &= expect(parses("queue-two", kDiagnoseQueueTwo), "the queue of two has its name");
    ok &= expect(parses("queue-past", kDiagnoseQueuePast), "the planted bound by past timings has its name");
    ok &= expect(parses("images-min,queue-two,queue-past", kDiagnoseImagesMin | kDiagnoseQueueTwo | kDiagnoseQueuePast),
                 "the three at once");
    ok &= expect((LaunchArgs{}.diagnostics & (kDiagnoseImagesMin | kDiagnoseQueueTwo | kDiagnoseQueuePast)) == 0u,
                 "none of the three is on by default");
    ok &= expect(sizeof(LaunchArgs{}.diagnostics) * 8u == 64u && sizeof(DiagnosticName{}.what) * 8u == 64u,
                 "the bits are sixty-four wide where they are kept");
    // G10.8's vote variants (Android) and its planted late vote, past bit 31.
    ok &= expect(parses("vote-default", kDiagnoseVoteDefault) && parses("vote-always", kDiagnoseVoteAlways) &&
                     parses("vote-late", kDiagnoseVoteLate),
                 "the three votes have their names");
    ok &= expect(parses("vote-default,vote-always,timeline", kDiagnoseVoteDefault | kDiagnoseVoteAlways | kDiagnoseTimeline),
                 "two votes beside a name");
    ok &= expect(kDiagnoseVoteLate == (std::uint64_t{1} << 32u) && parses("vote-late", std::uint64_t{1} << 32u),
                 "the bit past 32 is kept whole");
    ok &= expect((LaunchArgs{}.diagnostics & (kDiagnoseVoteDefault | kDiagnoseVoteAlways | kDiagnoseVoteLate)) == 0u,
                 "no vote variant is on by default");
    // G10.9's planted battery-ignored fault; the sustained-performance switch is deleted (G10.5m).
    ok &= expect(parses("battery-ignored", kDiagnoseBatteryIgnored) && parses("battery-ignored,frames", kDiagnoseBatteryIgnored | kDiagnoseFrames),
                 "the planted battery fault has its name");
    ok &= expect(refuses("sustained-performance", "sustained-performance"), "the deleted switch is no name");
    ok &= expect((LaunchArgs{}.diagnostics & kDiagnoseBatteryIgnored) == 0u, "it is not on by default");
    ok &= expect(parses("constants-watch", kDiagnoseConstantsWatch), "the constants watch has its name");
    ok &= expect(parses("slot-spin", kDiagnoseSlotSpin), "the slot spin has its name");
    std::cout << (ok ? "launch args tests passed\n" : "launch args tests failed\n");
    return ok ? 0 : 1;
}
