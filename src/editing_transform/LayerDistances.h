#pragma once
// Adapted from Compositor, copyright (c) 2026 Wonder Assembly LLC.
// Distributed under the MIT license in LICENSE in this directory.
#include "TransformGeometry.h"
#include <vector>

namespace compositor::editing_transform {
// A gap shown on the canvas, in document pixels: along x (`horizontal`) or y from `from` to `to`, at `across` on the other axis.
struct DistanceLine {
    bool horizontal{};
    double from{},to{},across{};
    double length() const { return to-from; }
    bool operator==(const DistanceLine&) const=default;
};
// While `box` moves: from each of its sides to the nearest edge facing it, of a box level with it or of the canvas.
std::vector<DistanceLine> movingDistances(const Rect& box,std::span<const Rect> others,Point canvasSize);
// Between two boxes: the gap on each axis that separates them. Without a gap, from each side of one to the same side of the other.
std::vector<DistanceLine> distancesBetween(const Rect& box,const Rect& other);
}
