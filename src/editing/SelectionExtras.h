#pragma once
#include "Selection.h"
#include <memory>

namespace compositor::editing {
// Largest total feather a selection keeps; a Feather past it only reaches it.
inline constexpr double maxFeather=250;
// Softens the selection by amount (0..500 px) more, up to maxFeather in total; at the limit it returns the selection unchanged.
Selection featherSelection(const Selection& selection,double amount);
std::shared_ptr<const GrayRaster> colorRangeMask(const Raster& source,int x,int y,int tolerance);
std::shared_ptr<const GrayRaster> connectedComponent(const GrayRaster& mask,int x,int y,int threshold=1);
}
