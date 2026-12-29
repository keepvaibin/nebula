#pragma once

// Nintendo Switch Pro Controller and Joy-Con (HID, USB + Bluetooth) and Switch 2 Pro
// Controller (USB) report decoding, calibration parsing, motion helpers.
// Protocol facts follow dekuNukem/Nintendo_Switch_Reverse_Engineering and
// SDL's zlib-licensed SDL_hidapi_switch.c / SDL_hidapi_switch2.c (see
// docs/using-nebula/keyboard-and-controller-controls.md); this file is an independent implementation.

#include "galaxy/input_bindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace galaxy::input::switch_hid {

inline constexpr std::uint16_t kNintendoVendorId = 0x057e;
inline constexpr std::uint16_t kProControllerProductId = 0x2009;
inline constexpr std::uint16_t kPro2ControllerProductId = 0x2069;
inline constexpr std::uint16_t kJoyConLeftProductId = 0x2006;
inline constexpr std::uint16_t kJoyConRightProductId = 0x2007;
inline constexpr std::uint16_t kChargingGripProductId = 0x200e;  // a Joy-Con per HID interface
inline constexpr std::uint16_t kJoyCon2LeftProductId = 0x2067;
inline constexpr std::uint16_t kJoyCon2RightProductId = 0x2066;
inline constexpr std::uint16_t kJoyCon2GripProductId = 0x2068;
inline constexpr std::uint16_t kGameCubeProductId = 0x2073;
inline constexpr std::uint16_t kN64ProductId = 0x2019;

// Input report ids (Switch Pro Controller).
inline constexpr std::uint8_t kReportSubcommandReply = 0x21;
inline constexpr std::uint8_t kReportFullState = 0x30;
inline constexpr std::uint8_t kReportSimpleState = 0x3f;
inline constexpr std::uint8_t kReportUsbAck = 0x81;
// Output report ids.
inline constexpr std::uint8_t kOutputSubcommand = 0x01;
inline constexpr std::uint8_t kOutputUsbCommand = 0x80;
// Subcommands.
inline constexpr std::uint8_t kSubcommandDeviceInfo = 0x02;
inline constexpr std::uint8_t kSubcommandSetReportMode = 0x03;
inline constexpr std::uint8_t kSubcommandSpiRead = 0x10;
inline constexpr std::uint8_t kSubcommandPlayerLights = 0x30;
inline constexpr std::uint8_t kSubcommandEnableImu = 0x40;
inline constexpr std::uint8_t kSubcommandEnableVibration = 0x48;
// USB (0x80) commands.
inline constexpr std::uint8_t kUsbStatus = 0x01;
inline constexpr std::uint8_t kUsbHandshake = 0x02;
inline constexpr std::uint8_t kUsbHighSpeed = 0x03;
inline constexpr std::uint8_t kUsbForceHid = 0x04;
// SPI flash addresses.
inline constexpr std::uint32_t kSpiFactoryStickCal = 0x603d;  // 18 bytes: left 9, right 9
inline constexpr std::uint32_t kSpiUserStickCal = 0x8010;     // 22 bytes: magic+9 per stick
inline constexpr std::uint32_t kSpiFactoryImuCal = 0x6020;    // 24 bytes
inline constexpr std::uint32_t kSpiUserImuCal = 0x8026;       // 26 bytes: magic + 24

struct StickAxisCal {
    int center = 2048;
    int below = 1400;  // raw counts from center to full negative deflection
    int above = 1400;  // raw counts from center to full positive deflection
};
struct StickCal {
    StickAxisCal x{};
    StickAxisCal y{};
};

// Switch Pro factory/user 9-byte blocks. The two sticks pack their fields in
// different orders.
[[nodiscard]] StickCal parse_left_stick_cal(std::span<const std::uint8_t, 9> data) noexcept;
[[nodiscard]] StickCal parse_right_stick_cal(std::span<const std::uint8_t, 9> data) noexcept;
// Switch 2 flash blocks: neutral, max, min (12-bit packed pairs).
[[nodiscard]] StickCal parse_switch2_stick_cal(std::span<const std::uint8_t, 9> data) noexcept;
// -1..1, up/right positive for raw values that grow up/right.
[[nodiscard]] float normalize_stick(int raw, const StickAxisCal& cal) noexcept;

// IMU sample in the SDL sensor frame: +X right, +Y up, +Z toward the player.
// Acceleration in g, rotation rate in rad/s (pitch = gyro[0], yaw = gyro[1]).
struct ImuSample {
    std::array<float, 3> accel{};
    std::array<float, 3> gyro{};
};

struct ImuCal {
    std::array<float, 3> accel_scale{1.0f / 4096.0f, 1.0f / 4096.0f, 1.0f / 4096.0f};  // g per count
    std::array<float, 3> gyro_scale{};   // rad/s per count
    std::array<std::int16_t, 3> gyro_offset{};
    ImuCal() noexcept;
};
// 24 factory bytes (accel origin, accel sensitivity, gyro origin, gyro
// sensitivity; little-endian int16 x/y/z each). Degenerate values keep the
// defaults (+-8 g, +-2000 dps).
[[nodiscard]] ImuCal parse_imu_cal(std::span<const std::uint8_t, 24> data) noexcept;

struct DecodedState {
    std::uint32_t buttons = 0;  // unified pad bits (input_bindings.h)
    std::array<int, 4> stick_raw{};  // LX, LY, RX, RY raw 12-bit (simple: 16-bit)
    bool simple = false;             // 0x3F report: 16-bit sticks, Y grows down
    bool left_trigger = false;
    bool right_trigger = false;
    // PlayStation and Steam decoders: `axes` (PadAxis order, sticks up positive,
    // triggers 0..1, no dead zone) replace stick_raw and the trigger flags.
    bool normalized = false;
    std::array<float, kPadAxisCount> axes{};
    std::size_t imu_count = 0;
    std::array<ImuSample, 3> imu{};
    // Seconds from the previous IMU sample to imu[0] by the controller's own
    // clock (0: unknown, the host clock applies). One sample per report.
    float imu_dt = 0.0f;
    // A touch surface's finger (the PlayStation touchpad's first, the Steam controllers' right pad): whether one is
    // down, and where, 0..1 across the surface left to right and top to bottom. `touch_surface`: the report has one.
    bool touch_surface = false;
    bool touch_down = false;
    float touch_x = 0.0f;
    float touch_y = 0.0f;
};

// Switch Pro Controller input report (byte 0 = report id). Full state (0x30)
// and subcommand replies (0x21) carry buttons and sticks; 0x30 also three IMU
// samples. 0x3F is the Bluetooth default before the mode is set. Returns
// false for other ids or short reports.
[[nodiscard]] bool decode_pro_report(std::span<const std::uint8_t> report, const ImuCal& imu_cal,
                                     DecodedState& out) noexcept;

// Converts decoded raw sticks into a PadSample with calibration and the
// scheme deadzones (per axis, like XInput).
[[nodiscard]] PadSample pad_sample_from(const DecodedState& state, ControlScheme scheme,
                                        const StickCal& left, const StickCal& right,
                                        float stick_deadzone, float pointer_deadzone) noexcept;

// Subcommand output report (0x01): packet number, neutral rumble, subcommand
// id and data. Returns the number of meaningful bytes (pad to the device's
// output report length).
std::size_t build_subcommand(std::uint8_t packet_number, std::uint8_t subcommand,
                             std::span<const std::uint8_t> data, std::span<std::uint8_t> out) noexcept;
std::size_t build_spi_read(std::uint8_t packet_number, std::uint32_t address, std::uint8_t length,
                           std::span<std::uint8_t> out) noexcept;
std::size_t build_usb_command(std::uint8_t command, std::span<std::uint8_t> out) noexcept;

// The Joy-Con a controller is. A controller names its type in the device info reply (subcommand 0x02, data byte 2)
// over Bluetooth and in the USB status reply (0x81 0x01, byte 3): 1 Joy-Con (L), 2 Joy-Con (R), 3 Pro Controller.
enum class JoyConSide : std::uint8_t { None, Left, Right };
[[nodiscard]] JoyConSide joycon_side_of_type(std::uint8_t type) noexcept;
[[nodiscard]] JoyConSide joycon_side_of_product(std::uint16_t product) noexcept;
// The device info types of the Bluetooth Famicom (7, 8) and NES (9, 10) pads, which also use a Joy-Con's product id.
[[nodiscard]] constexpr bool is_famicom_type(std::uint8_t type) noexcept { return type == 7u || type == 8u; }
[[nodiscard]] constexpr bool is_nes_type(std::uint8_t type) noexcept { return type == 9u || type == 10u; }
// A subcommand report's neutral vibration at zero amplitude: pads with an N64 pad's id buzz on the standard one.
void silence_neutral_rumble(std::span<std::uint8_t> subcommand_report) noexcept;

// A right Joy-Con's sensor sits turned half a turn from the left one's and the Pro Controller's: its first two axes
// (decode_pro_report's frame) are negated, so both halves read alike.
void turn_right_joycon_imu(DecodedState& state) noexcept;

// A Joy-Con pair as one controller, both halves decoded with decode_pro_report: the left half's D-pad, L, ZL, Minus,
// Capture and stick (and its click), the right half's face buttons, R, ZR, Plus, Home and stick; the motion is the
// right half's, the hand that points as a Wii Remote's does.
[[nodiscard]] DecodedState combine_joycons(const DecodedState& left, const DecodedState& right) noexcept;

// Which Joy-Con halves pair. Each half: its side, its partner's index (-1 none) and whether its shoulder (L on a left
// half, R on a right one) is held. Halves already paired stay paired. While the Pair Joy-Con screen is open, a left
// and a right whose shoulders are both held pair: two unpaired ones first, then a pair holding both (it stays as it
// is), then any two (leaving the partners they had), so a held shoulder of another pair alone never splits it.
// Otherwise the only unpaired left and the only unpaired right pair by themselves. Fills `partner` (one entry per
// half): `changed` when a partner changed, `made` when the screen made a pair or a pair held both.
struct JoyConHalf {
    JoyConSide side = JoyConSide::None;
    int partner = -1;
    bool shoulder = false;
};
struct JoyConPairing {
    bool changed = false;
    bool made = false;
};
JoyConPairing pair_joycons(std::span<JoyConHalf> halves, bool pairing_screen) noexcept;

// A 0x21 reply to `subcommand` (ack bit set). For SPI reads also checks the
// echoed address and returns the data bytes.
struct SubcommandReply {
    bool matched = false;
    std::span<const std::uint8_t> data{};
};
[[nodiscard]] SubcommandReply match_subcommand_reply(std::span<const std::uint8_t> report,
                                                     std::uint8_t subcommand,
                                                     std::uint32_t spi_address = 0) noexcept;

// Switch 2 Pro Controller (USB): the HID interface streams input reports only after the
// controller receives the init sequence on its vendor bulk interface (interface 1).
inline constexpr std::uint8_t kSwitch2InputReport = 0x05;
inline constexpr std::size_t kSwitch2ReportBytes = 64;

// Commands are an 8-byte header {command, 0x91, arg1 LE16, length LE16, 0, 0}
// followed by `length` payload bytes.
struct Switch2Command {
    std::array<std::uint8_t, 32> bytes{};
    std::size_t size = 0;
};
// The init sequence SDL sends (enable features incl. IMU, report format 5,
// start output), followed by the player-1 LED command.
[[nodiscard]] std::span<const Switch2Command> switch2_init_sequence() noexcept;
[[nodiscard]] Switch2Command switch2_flash_read(std::uint32_t address) noexcept;
[[nodiscard]] Switch2Command switch2_player_led(std::uint8_t pattern) noexcept;

struct Switch2ImuState {
    std::array<float, 3> gyro_bias{};  // rad/s (flash 0x13040)
    std::uint32_t first_timestamp = 0;
    int sample_count = 0;
    bool ready = false;
    float gyro_full_scale = 34.8f;  // rad/s at int16 max; 40.0 on some units (SDL)
    // CT2: the controller's clock: seconds a timestamp tick (microseconds on most units; on the others, from the 100
    // samples the full scale was found over), and the last sample's timestamp (0: none yet).
    float seconds_per_tick = 1e-6f;
    std::uint32_t last_timestamp = 0;
};

// Decodes a report-id-5 packet. IMU fills `out.imu[0]` once the timestamp
// rate has been identified (100 samples), and `out.imu_dt` from the controller's timestamps (CT2: reports that arrive
// in a burst over Bluetooth LE keep their own spacing; 0 for the first, or past a quarter second's gap).
// The GameCube pad's analog triggers past half way read as its triggers. `zero`: its resting values.
void apply_gamecube_triggers(std::span<const std::uint8_t> report, std::array<std::uint8_t, 2> zero,
                             DecodedState& state) noexcept;
[[nodiscard]] bool decode_switch2_report(std::span<const std::uint8_t> report, Switch2ImuState& imu,
                                         DecodedState& out) noexcept;

// One controller's motion state, fed one IMU sample at a time (Pro: three
// samples 5 ms apart per report; Pro Controller 2: one per report).
//
// Gravity: the accelerometer direction, carried through rotations by the gyro
// and pulled toward the measured direction while |a| is near 1 g
// (complementary filter, 0.5 s).
//
// Gyro bias: starts at the controller's stored calibration origin (already
// removed by the decoder) and is refined from every 0.5 s window in which the
// controller rests (gyro standard deviation under kRestGyroSd and |a| steady).
//
// Pointer: rotation about the world vertical (yaw) moves it sideways and
// rotation about the horizontal right axis (pitch) moves it up and down, so the
// controller points the same way held flat or upright (JoyShockMapper's
// "world space"). A device the player looks at while it turns (`by_screen`: a phone, a handheld) points by its
// screen's own axes instead, however the device is held: tilted to the right (its right edge goes down and away) it aims
// right, and with its top edge raised toward the player it aims up.
// About gravity, a phone held flat would answer to turning on the spot alone and never to a tilt to the side. A picture width is 40 degrees of yaw at sensitivity 1;
// vertical gain keeps equal pixels per degree on the picture's shape as the
// game draws it (display_aspect.h latched_content_aspect, on every host).
// Rates under kGyroNoiseGate are scaled down toward zero so resting noise
// does not drift the pointer.
//
// Shake: the linear acceleration |a - gravity| averaged over two looks
// crossing the sensitivity threshold, or a wrist flick faster than the gyro
// threshold, starts a shake; it is held kShakeHoldUs and another cannot start
// for kShakeCooldownUs. A look is one sample, or the mean of the samples of
// kShakeLookSeconds from a controller that reports faster (up to 8000 a
// second): two samples in a row there are a quarter millisecond, and a stick
// meeting its stop would pass for a hand's shake.
struct MotionSettings {
    bool shake = true;
    std::uint8_t shake_sensitivity = 3;  // 1 (hard) .. 5 (light)
    bool gyro_pointer = true;
    float gyro_sensitivity = 1.0f;       // multiplier on 40 degrees per picture width
    bool by_screen = false;              // the sensors sit behind the screen itself (input/device_motion.h)
    std::array<float, 4> sticks{};       // the controller's sticks with this sample (StickFlick)
};

// Another program holding the same controller can change its report mode or turn its sensors off: Steam does, 1 to 3 s
// after the controller connects. update() takes each state report and is true when the mode, sensors and motor should
// be asked for again: after kLostUs without full reports with motion, at most once per kAskUs. A controller that has
// never answered is asked kMostUnanswered times, so a pad without the mode or the sensors is left alone.
struct ReportModeWatch {
    static constexpr std::uint64_t kLostUs = 250'000;
    static constexpr std::uint64_t kAskUs = 1'000'000;
    static constexpr std::uint8_t kMostUnanswered = 8;
    std::uint64_t lost_since_us = 0;
    std::uint64_t asked_us = 0;
    std::uint8_t unanswered = 0;
    bool answered = false;
    bool update(std::uint8_t report_id, std::size_t imu_count, bool wants_motion, std::uint64_t now_us) noexcept;
};

// Whether a stick is thrown fast. With the pointer on a stick (MotionSettings::gyro_pointer off) the thumbs move the
// controller itself, and its accelerometer reads that as a shake; so none starts from a throw until kQuietUs after it.
// `sticks`: left x, y, right x, y, -1..1.
class StickFlick {
public:
    static constexpr std::uint64_t kLookUs = 4'000;    // how far apart the kept positions are
    static constexpr std::size_t kLooks = 8;           // and how many: 32 ms
    static constexpr float kTravel = 0.35f;            // of the way from the middle to the edge, within them
    static constexpr std::uint64_t kQuietUs = 150'000;
    bool update(const std::array<float, 4>& sticks, std::uint64_t now_us) noexcept;

private:
    std::array<std::array<float, 4>, kLooks> kept_{};
    std::array<std::uint64_t, kLooks> at_{};  // 0: none
    std::size_t next_ = 0;
    std::uint64_t quiet_until_us_ = 0;
};

class SwitchMotion {
public:
    static constexpr std::uint64_t kShakeHoldUs = 60'000;
    static constexpr std::uint64_t kShakeCooldownUs = 280'000;
    // Under the 4 ms of the slowest-reporting pads (250 a second) and the 5 ms of a Pro Controller: each of their
    // samples is a look of its own.
    static constexpr float kShakeLookSeconds = 0.0035f;
    static constexpr float kDegreesPerPictureWidth = 40.0f;
    static constexpr float kRestGyroSd = 0.0175f;    // rad/s (1 deg/s)
    static constexpr float kGyroNoiseGate = 0.026f;  // rad/s (1.5 deg/s)
    static constexpr float kRestWindowSeconds = 0.5f;

    struct Output {
        float pointer_x = 0.0f;
        float pointer_y = 0.0f;  // up positive
        bool shake_started = false;
    };
    Output feed(const ImuSample& sample, float dt_seconds, std::uint64_t time_us,
                const MotionSettings& settings) noexcept;
    [[nodiscard]] bool shake_pressed(std::uint64_t now_us) const noexcept {
        return shake_active_ && now_us < shake_hold_until_us_;
    }
    [[nodiscard]] const std::array<float, 3>& gravity() const noexcept { return gravity_; }
    [[nodiscard]] bool gravity_ready() const noexcept { return gravity_ready_; }
    [[nodiscard]] const std::array<float, 3>& gyro_bias() const noexcept { return bias_; }
    [[nodiscard]] unsigned rest_windows() const noexcept { return rest_windows_; }
    [[nodiscard]] static float shake_accel_threshold_g(std::uint8_t sensitivity) noexcept;
    [[nodiscard]] static float shake_gyro_threshold(std::uint8_t sensitivity) noexcept;  // rad/s

private:
    std::array<float, 3> gravity_{0.0f, 1.0f, 0.0f};
    bool gravity_ready_ = false;
    std::array<float, 3> bias_{};
    // Rest window accumulators.
    std::array<double, 3> sum_{};
    std::array<double, 3> sum_sq_{};
    float accel_min_ = 1e9f;
    float accel_max_ = -1e9f;
    float window_time_ = 0.0f;
    unsigned window_samples_ = 0;
    unsigned rest_windows_ = 0;
    StickFlick flick_{};
    // Shake: the look being gathered, and the last one's size.
    std::array<float, 3> look_linear_{};
    std::array<float, 3> look_rate_{};
    float look_time_ = 0.0f;
    unsigned look_samples_ = 0;
    float previous_linear_ = 0.0f;
    float previous_rate_ = 0.0f;
    std::uint64_t shake_hold_until_us_ = 0;
    std::uint64_t shake_cooldown_until_us_ = 0;
    bool shake_active_ = false;
};

}  // namespace galaxy::input::switch_hid
