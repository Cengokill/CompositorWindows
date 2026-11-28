// Translated from the Mac Compositor AdjustPixels.c at c1c5356c0ede00c6a5f99574e9a970c59b50f742.
// Copyright (c) 2026 Wonder Assembly LLC. MIT license.
#include "NonLocalMeans.h"
#include "ParallelBatch.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace {
constexpr size_t bandRows = 64;
// exp(-d) for d from 0 to 6 in 1024 steps; past 6 a match counts for nothing.
constexpr int steps = 1024;
size_t clampedIndex(long long index, size_t limit) {
    return index < 0 ? 0 : std::min(size_t(index), limit - 1);
}
}

extern "C" int nonlocal_means(const float *luma, const float *coverage, float *out, size_t width, size_t height,
                              int search, int patch, double h, double sigma, int (*cancelled)(void *), void *context) {
    if (width == 0 || height == 0) return 1;
    // No exception may cross into the C caller.
    try {
        static const auto table = [] {
            std::array<float, steps + 1> values{};
            for (int i = 0; i <= steps; ++i) values[size_t(i)] = float(std::exp(-6.0 * i / steps));
            return values;
        }();
        const float allowance = float(2 * sigma * sigma), toStep = float(steps / (6.0 * h * h));
        const float area = float((2 * patch + 1) * (2 * patch + 1));
        std::atomic_bool stopped{false};
        auto stop = [&] {
            if (!stopped && cancelled && cancelled(context)) stopped = true;
            return stopped.load();
        };
        compositor::graphics::runParallelBatch((height + bandRows - 1) / bandRows, 0, [&](size_t band) {
            const size_t first = band * bandRows, rows = std::min(bandRows, height - first), span = rows + 2 * size_t(patch);
            if (stop()) return;
            std::vector<float> difference(span * width), column(width), total(rows * width), weights(rows * width), strongest(rows * width);
            for (int dy = -search; dy <= search; ++dy) {
                for (int dx = -search; dx <= search; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    if (stop()) return;
                    // Squared differences from this offset, over the band and a patch's height either side.
                    for (size_t i = 0; i < span; ++i) {
                        const size_t y = clampedIndex((long long)(first + i) - patch, height), shifted = clampedIndex((long long)y + dy, height);
                        const float *row = luma + y * width, *other = luma + shifted * width;
                        float *into = difference.data() + i * width;
                        for (size_t x = 0; x < width; ++x) {
                            const float d = row[x] - other[clampedIndex((long long)x + dx, width)];
                            into[x] = d * d;
                        }
                    }
                    std::fill(column.begin(), column.end(), 0.f);
                    for (size_t i = 0; i < 2 * size_t(patch); ++i)
                        for (size_t x = 0; x < width; ++x) column[x] += difference[i * width + x];
                    for (size_t i = 0; i < rows; ++i) {
                        // The column sums down the patch, then across it.
                        const float *entering = difference.data() + (i + 2 * size_t(patch)) * width;
                        for (size_t x = 0; x < width; ++x) column[x] += entering[x];
                        const size_t y = first + i, shifted = clampedIndex((long long)y + dy, height);
                        float across = 0;
                        for (int k = -patch; k < patch; ++k) across += column[clampedIndex(k, width)];
                        for (size_t x = 0; x < width; ++x) {
                            across += column[clampedIndex((long long)x + patch, width)];
                            const float distance = across / area - allowance;
                            across -= column[clampedIndex((long long)x - patch, width)];
                            const int step = distance <= 0 ? 0 : int(std::min(distance * toStep, float(steps)));
                            if (step >= steps) continue;
                            const size_t neighbor = shifted * width + clampedIndex((long long)x + dx, width);
                            const float weight = table[size_t(step)] * coverage[neighbor];
                            const size_t index = i * width + x;
                            total[index] += weight * luma[neighbor];
                            weights[index] += weight;
                            strongest[index] = std::max(strongest[index], weight);
                        }
                        const float *leaving = difference.data() + i * width;
                        for (size_t x = 0; x < width; ++x) column[x] -= leaving[x];
                    }
                }
            }
            // The pixel itself counts as much as its best match: as itself it would always count fully, and keep its grain.
            for (size_t i = 0; i < rows; ++i) {
                for (size_t x = 0; x < width; ++x) {
                    const size_t index = i * width + x, pixel = (first + i) * width + x;
                    const float own = strongest[index] > 0 ? strongest[index] : 1;
                    out[pixel] = (total[index] + own * luma[pixel]) / (weights[index] + own);
                }
            }
        });
        return stopped ? 0 : 1;
    } catch (...) {
        return 0;
    }
}
