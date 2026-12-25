#pragma once

// Where the air and flight gauges stand (SubMeterLayout): beside Mario on the picture. His place there is his feet's, divided by how far they
// are before the camera, so with the camera at his eyes (a first person view) they are beside or behind it: that place ran over the whole
// picture, 36 pixels from one picture to the next as he swam, and so did the gauge. From that near it stands by the picture's middle.
namespace SubMeterPlace {
    // Units before the camera: by the middle up to the first, wholly beside him from the second on. The game's own cameras stay past it.
    inline constexpr float cBesideFrom = 160.0f;
    inline constexpr float cBesideTo = 240.0f;

    // The share of his own place, for his feet `depth` units before the camera (under 0: behind it).
    constexpr float besideShare(float depth) {
        const float x = (depth - cBesideFrom) / (cBesideTo - cBesideFrom);
        // Not a number is by the middle too.
        return !(x > 0.0f) ? 0.0f : x >= 1.0f ? 1.0f : x * x * (3.0f - 2.0f * x);
    }

    // One coordinate of the gauge's place, `middle` the picture's and `own` his. Wholly by the middle his is not read: it may be no number.
    constexpr float at(float depth, float middle, float own) {
        const float share = besideShare(depth);
        return share <= 0.0f ? middle : share >= 1.0f ? own : middle + (own - middle) * share;
    }
}  // namespace SubMeterPlace
