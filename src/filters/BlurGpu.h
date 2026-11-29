#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>
// Motion Blur and Gaussian Blur on the high-performance GPU through Direct3D 11, for premultiplied
// RGBA8. Each call returns nothing when no hardware device is usable, the GPU is busy with another
// call, the image exceeds a texture or the device fails; callers then run the CPU kernel. A call
// throws when cancelled. Pixels outside the image are transparent, except on clamped sides (left,
// right, top, bottom), which repeat the edge pixel.
namespace compositor::filters {
// One term of a Motion Blur kernel: the source pixel at (x+dx, y+dy) times weight. The bilinear
// taps along the motion line are merged into these integer offsets, which every pixel shares.
struct MotionCell {std::int32_t dx{},dy{};float weight{},unused{};};
// The cells of a Motion Blur with this Gaussian sigma along the line (in pixels) and angle (degrees).
std::vector<MotionCell> motionCells(double sigma,double angle);
std::optional<std::vector<std::uint8_t>> motionBlurGpu(const std::vector<std::uint8_t>& rgba,int width,int height,
    const std::vector<MotionCell>& cells,const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled);
// Output pixels kept by a Gaussian Blur: columns [left, right) and rows [top, bottom). Others are zero.
struct BlurRegion {int left{},top{},right{},bottom{};};
// Separable Gaussian Blur with 2r+1 normalized weights: rows, then columns.
std::optional<std::vector<std::uint8_t>> gaussianBlurGpu(const std::vector<std::uint8_t>& rgba,int width,int height,
    const std::vector<float>& weights,BlurRegion region,const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled);
}
