#pragma once
#include "core/Document.h"
#include "graphics/StackRenderer.h"
#include "effects/Adjustments.h"

// Reduce Noise estimates the noise of everything it is given, so a layer of it cannot be evaluated tile
// by tile. Its picture of the whole document is made once at document pixels and kept here, then placed
// into every render. The store is shared by all renderers and safe to use from any thread.
namespace compositor::noise {
// What a Reduce Noise layer's picture is made from. Layers above it and its own opacity, blend and
// mask are not part of it, so changing them reuses the picture.
struct Key {
    std::string documentId,layerId;
    int width{},height{};
    // The layers that feed the adjustment, without their names.
    std::vector<Layer> inputs;
    effects::ReduceNoiseAdjustment settings;
    bool sameInputs(const Key& other)const{
        return documentId==other.documentId&&layerId==other.layerId&&width==other.width&&height==other.height&&inputs==other.inputs;
    }
    bool operator==(const Key& other)const{return sameInputs(other)&&settings==other.settings;}
};
// The visible Reduce Noise layers that change pixels, in render order.
std::vector<Key> keys(const Document&);
// The keys whose pictures are not made yet.
std::vector<Key> missing(const Document&);
// The pictures already made, without making any. A picture made with other settings from the same
// content stands in. previewLayer names a layer whose pixels a gesture is replacing.
ReduceNoiseFrames cached(const Document&,const std::string* previewLayer=nullptr,const std::string& draftLayer={});
// Every picture, making the missing ones from a render of the document at its own pixels. A picture that
// another call is already making is awaited, not made again.
ReduceNoiseFrames compute(const Document&,const std::function<bool()>& cancelled={},const std::string* previewLayer=nullptr);
// The part of a picture shown by a render region: its own pixels at one unit per pixel or closer, and
// the average of the covered pixels further out. Outside the document the input is kept.
std::shared_ptr<const Raster> place(const Raster& picture,std::shared_ptr<const Raster> input,graphics::RenderRegion,const Layer* draft=nullptr);
void forget(const std::string& documentId);
void clear();
// Pictures computed since the process started.
uint64_t computations();
}
