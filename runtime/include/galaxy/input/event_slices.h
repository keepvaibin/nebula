// The events of one pump of a window's queue, applied a slice at a time. The game's reads of the input wait on the lock a slice is
// applied under, so it is held for one slice and never while the queue is asked; and a pump ends after kMostEventsAPump, so a
// flood (a 1000 Hz controller's sensors and sticks, a wait long enough to fill the queue) cannot keep the thread from the rest
// of its work: what is left is the next pump's, which begins at once.
#pragma once

#include <array>
#include <cstddef>
#include <span>

namespace galaxy::input {

inline constexpr std::size_t kEventSlice = 64;
inline constexpr std::size_t kMostEventsAPump = 1024;

// `first` and the events after it, in their order. `next(event)`: the next one waiting, false when there is none. `alone(event)`:
// it holds memory the queue frees when it is asked again (a text, a dropped file's name), so its slice ends with it.
// `apply(events)`: takes the lock and applies them. True when the pump ended at its most, with events perhaps left.
template <class Event, class Next, class Alone, class Apply>
[[nodiscard]] bool drain_events(const Event& first, Next&& next, Alone&& alone, Apply&& apply) {
    std::array<Event, kEventSlice> slice;
    slice[0] = first;
    std::size_t count = 1;
    for (std::size_t applied = 0;;) {
        bool more = true;
        while (more && count < kEventSlice && (count == 0 || !alone(slice[count - 1]))) {
            more = next(slice[count]);
            count += more ? 1u : 0u;
        }
        if (count != 0) apply(std::span<const Event>(slice.data(), count));
        applied += count;
        count = 0;
        if (!more) return false;
        if (applied >= kMostEventsAPump) return true;
    }
}

}  // namespace galaxy::input
