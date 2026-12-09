#pragma once
#include "core/Document.h"
#include <functional>
#include <optional>
#include <vector>

namespace compositor::graphics {
struct EffectSample {
    Pixel content{};
    Pixel under{};
    Blend underBlend{Blend::Multiply};
    bool hasUnder{};
    Pixel glow{};
    Blend glowBlend{Blend::Screen};
    bool hasGlow{};
};
// Stroke ring coverage for every pixel of a levels grid (alpha 0..1, row-major). Reach is the true distance from the
// alpha edge in pixels, so it is the same in every direction. position: 0 outside, 1 center (half the reach each side), 2 inside.
// Pixels past the grid count as transparent; the grid must extend at least ceil(radius)+2 pixels beyond what is read.
std::vector<float> strokeRing(const std::vector<float>& levels,int width,int height,double radius,int position);
// `shaped` is the layer silhouette with its mask and without layer opacity.
// `coverage` already includes layer opacity and any folder or clipping factor.
// `strokeEdge` is the ring coverage of this pixel from strokeRing; a stroke without one is skipped.
EffectSample shadeLayer(const Layer& layer,Point documentPoint,Pixel content,double coverage,const std::function<Pixel(Point)>& shaped,std::optional<double> strokeEdge={});
}
