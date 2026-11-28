#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
// Non-local means on a brightness plane (0-1): each pixel is averaged with the others within `search`
// pixels whose `patch`-radius surroundings look like its own, so grain averages away while edges and
// textures are kept. `h` is how alike patches must be to count, and `sigma` the noise, whose share of
// every distance is taken off first. `coverage` (0-1) keeps clear pixels from lending anything.
// `out` may not alias `luma`. The rows run in parallel in bands of a fixed height, so the result does
// not depend on the thread count; `cancelled` is called from those threads. Returns 0 on cancellation
// or an allocation failure, and the partial output must then be discarded.
int nonlocal_means(const float *luma, const float *coverage, float *out, size_t width, size_t height,
                   int search, int patch, double h, double sigma, int (*cancelled)(void *), void *context);
#ifdef __cplusplus
}
#endif
