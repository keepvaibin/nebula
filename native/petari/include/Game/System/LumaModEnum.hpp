#pragma once

// A value of an SDK enum as a mod gave it (an argument, or a field of a struct the mod filled): its 4 bytes as they came. The C
// side passes any int, and a C++ enum with no fixed type holds only its enumerators' values, so reading a wrong one as the enum
// (the very value a range check is there for) is undefined, and the sanitizer build stops at it (ui/3802-ui-args). Read as
// the integer it is, a value outside the enum is the mod's mistake to report.
#include <nebula_types.h>

namespace luma {
    template <typename E>
    inline u32 modEnum(const E& rGiven) {
        static_assert(sizeof(E) == sizeof(u32), "an SDK enum is 4 bytes");
        u32 value;
        __builtin_memcpy(&value, &rGiven, sizeof(value));
        return value;
    }
}  // namespace luma
