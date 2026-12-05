// The Wii Remote's MotionPlus setup steps (wiimote_hid.h probe_motion_plus, activate_motion_plus) against simulated
// remotes: the RVL-CNT-01-TR, whose built-in MotionPlus answers nothing at 0xA6 until 0x55 is written to 0xA600F0; the
// MotionPlus attachment, which answers at once; another maker's MotionPlus-inside remote with other leading id bytes; a
// remote with no MotionPlus; a -TR just woken that refuses the first read; and the Nunchuk passed on through it.
#include "galaxy/wiimote_hid.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace wm = galaxy::input::wiimote;

namespace {

int g_failures = 0;

void expect(bool condition, const std::string& what) {
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }
}

// A remote's registers as its hardware answers them.
class SimulatedRemote final : public wm::RegisterBus {
public:
    enum class Kind { Plain, Attachment, BuiltIn, OtherMaker };

    SimulatedRemote(Kind kind, bool nunchuk, int refused_reads = 0)
        : kind_(kind), nunchuk_(nunchuk), refused_reads_(refused_reads) {}

    bool write(std::uint32_t address, std::span<const std::uint8_t> data) override {
        writes.push_back(address);
        if (data.empty()) return false;
        const bool motion_plus = kind_ != Kind::Plain;
        if (address == wm::kMotionPlusInit) {
            if (!motion_plus) return false;  // nothing at 0xA6: the remote answers error 7
            initialised_ = data[0] == 0x55u;
            return true;
        }
        if (address == wm::kMotionPlusMode) {
            if (!motion_plus || !initialised_) return false;
            mode_ = data[0];
            pending_on_ = true;
            return true;
        }
        return true;
    }

    bool read(std::uint32_t address, std::span<std::uint8_t> out) override {
        reads.push_back(address);
        if (out.size() < 6u) return false;
        if (address == wm::kMotionPlusInactiveId) {
            if (kind_ == Kind::Plain || active_) return false;
            // The -TR's built-in MotionPlus: nothing before the init.
            if ((kind_ == Kind::BuiltIn || kind_ == Kind::OtherMaker) && !initialised_) return false;
            if (refused_reads_ > 0) {
                --refused_reads_;
                return false;
            }
            const std::array<std::uint8_t, 6> id =
                kind_ == Kind::OtherMaker ? std::array<std::uint8_t, 6>{0x01, 0x00, 0xa6, 0x20, 0x00, 0x05}
                                          : std::array<std::uint8_t, 6>{0x00, 0x00, 0xa6, 0x20, 0x00, 0x05};
            std::copy(id.begin(), id.end(), out.begin());
            return true;
        }
        if (address == wm::kExtensionId) {
            if (active_) {
                const std::array<std::uint8_t, 6> id{0x00, 0x00, 0xa4, 0x20, mode_, 0x05};
                std::copy(id.begin(), id.end(), out.begin());
                return true;
            }
            if (!nunchuk_) return false;
            const std::array<std::uint8_t, 6> id{0x00, 0x00, 0xa4, 0x20, 0x00, 0x00};
            std::copy(id.begin(), id.end(), out.begin());
            return true;
        }
        return false;
    }

    void settle(std::uint32_t ms) override {
        settled_ms += ms;
        // The MotionPlus takes the extension's place within the wait after its mode is written.
        if (pending_on_ && ms >= 100u) {
            active_ = true;
            pending_on_ = false;
        }
    }

    std::vector<std::uint32_t> writes;
    std::vector<std::uint32_t> reads;
    std::uint32_t settled_ms = 0;

private:
    Kind kind_;
    bool nunchuk_;
    int refused_reads_;
    bool initialised_ = false;
    bool pending_on_ = false;
    bool active_ = false;
    std::uint8_t mode_ = 0;
};

void test_probe() {
    using Kind = SimulatedRemote::Kind;
    {
        SimulatedRemote tr(Kind::BuiltIn, false);
        expect(wm::probe_motion_plus(tr), "RVL-CNT-01-TR: the built-in MotionPlus is found");
        expect(!tr.writes.empty() && tr.writes.front() == wm::kMotionPlusInit && !tr.reads.empty() &&
                   tr.reads.front() == wm::kMotionPlusInactiveId,
               "RVL-CNT-01-TR: 0x55 to 0xA600F0 before the id at 0xA600FA");
    }
    {
        // The order this replaces (the id first) finds nothing on a -TR.
        SimulatedRemote tr(Kind::BuiltIn, false);
        std::array<std::uint8_t, 6> id{};
        expect(!tr.read(wm::kMotionPlusInactiveId, id), "RVL-CNT-01-TR: the id read before the init is refused");
    }
    {
        SimulatedRemote attachment(Kind::Attachment, true);
        expect(wm::probe_motion_plus(attachment), "MotionPlus attachment found");
    }
    {
        SimulatedRemote other(Kind::OtherMaker, false);
        expect(wm::probe_motion_plus(other), "another maker's MotionPlus-inside remote found (other leading id bytes)");
    }
    {
        SimulatedRemote plain(Kind::Plain, true);
        expect(!wm::probe_motion_plus(plain), "RVL-CNT-01: no MotionPlus");
        expect(plain.reads.empty(), "RVL-CNT-01: the refused init ends the probe, nothing read");
    }
    {
        SimulatedRemote waking(Kind::BuiltIn, false, 1);
        expect(wm::probe_motion_plus(waking) && waking.settled_ms == 50u && waking.reads.size() == 2u,
               "a -TR just woken: the refused read tried once more after 50 ms");
    }
    {
        SimulatedRemote asleep(Kind::BuiltIn, false, 2);
        expect(!wm::probe_motion_plus(asleep) && asleep.reads.size() == 2u, "two refused reads: no MotionPlus, no more tries");
    }
}

void test_activate() {
    using Kind = SimulatedRemote::Kind;
    {
        SimulatedRemote tr(Kind::BuiltIn, false);
        expect(wm::probe_motion_plus(tr) && wm::activate_motion_plus(tr, false), "RVL-CNT-01-TR alone: on");
        expect(tr.settled_ms >= 400u, "the MotionPlus is given 400 ms to take the extension's place");
    }
    {
        SimulatedRemote tr(Kind::BuiltIn, true);
        expect(wm::probe_motion_plus(tr) && wm::activate_motion_plus(tr, true), "RVL-CNT-01-TR with a Nunchuk: on");
        std::array<std::uint8_t, 6> id{};
        expect(tr.read(wm::kExtensionId, id) && id[4] == wm::kMotionPlusNunchuk && wm::is_active_motion_plus(id),
               "RVL-CNT-01-TR with a Nunchuk: Nunchuk passthrough mode (a4 20 05 05)");
    }
    {
        SimulatedRemote plain(Kind::Plain, true);
        expect(!wm::activate_motion_plus(plain, true), "RVL-CNT-01: nothing to turn on");
    }
}

void test_ids() {
    using Id = std::array<std::uint8_t, 6>;
    expect(wm::is_inactive_motion_plus(Id{0x00, 0x00, 0xa6, 0x20, 0x00, 0x05}), "inactive id: attachment and -TR");
    expect(wm::is_inactive_motion_plus(Id{0x01, 0x00, 0xa6, 0x20, 0x00, 0x05}), "inactive id: other leading bytes");
    expect(wm::is_inactive_motion_plus(Id{0x00, 0x00, 0xa6, 0x20, 0x05, 0x05}), "inactive id: left in passthrough");
    expect(!wm::is_inactive_motion_plus(Id{0x00, 0x00, 0xa4, 0x20, 0x00, 0x00}), "a Nunchuk is no MotionPlus");
    expect(!wm::is_inactive_motion_plus(Id{0x00, 0x00, 0xa6, 0x20, 0x00, 0x01}), "a Classic Controller is no MotionPlus");
    expect(!wm::is_inactive_motion_plus(Id{0x00, 0x00, 0xa6, 0x20, 0x09, 0x05}), "an unknown mode byte is refused");
    expect(wm::is_active_motion_plus(Id{0x00, 0x00, 0xa4, 0x20, 0x04, 0x05}), "active id: alone");
    expect(wm::is_active_motion_plus(Id{0x00, 0x00, 0xa4, 0x20, 0x05, 0x05}), "active id: Nunchuk passthrough");
    expect(wm::is_active_motion_plus(Id{0x00, 0x00, 0xa4, 0x20, 0x07, 0x05}), "active id: Classic passthrough");
    expect(!wm::is_active_motion_plus(Id{0x00, 0x00, 0xa6, 0x20, 0x00, 0x05}), "an inactive id is not active");
}

}  // namespace

int main() {
    test_probe();
    test_activate();
    test_ids();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("wiimote setup tests passed");
    return 0;
}
