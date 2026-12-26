#include "core/Document.h"
#include "graphics/StackRenderer.h"
#include "effects/Adjustments.h"
#include "ReduceNoiseFrames.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace compositor {
namespace {
constexpr uint64_t lensViewportPixelBudget=5000000;
// A 2240x3360 SDR photo exceeds the viewport budget but fits the full-render
// working memory bound; keep viewport and deep renders at the smaller cap.
constexpr uint64_t lensFullSdrPixelBudget=8000000;
bool lensFrameFits(int width,int height,uint64_t budget=lensViewportPixelBudget){
    return width<=30000&&height<=30000&&uint64_t(width)*height<=budget;
}
// A Reduce Noise layer shows its prepared picture of the whole document: evaluating it on a tile would seam.
std::shared_ptr<const Raster> adjusted(const Layer& layer,std::shared_ptr<const Raster> current,graphics::RenderRegion region,const ReduceNoiseFrames& noise,const effects::AdjustmentRegion& adjustment,const std::function<bool()>& cancelled){
    if(effects::reduceNoiseAdjustment(layer.adjustmentJson)){
        const auto frame=std::find_if(noise.begin(),noise.end(),[&](const auto& value){return value.first==layer.id;});
        return frame!=noise.end()&&frame->second?noise::place(*frame->second,std::move(current),region,frame->draft.get()):current;
    }
    return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,adjustment,cancelled);
}
// tileMargin is the padding, in pixels, that the caller crops from every side of each render.
// The highest spatial adjustment then needs only the pixels inside it.
graphics::StackRenderer stack(const Document& document,const std::shared_ptr<const LayerRenderPreview>& preview,const ReduceNoiseFrames& noise,int lensPreviewMaxEdge,const std::function<bool()>& cancelled={},int tileMargin=0){
    return graphics::StackRenderer([&document,&noise,lensPreviewMaxEdge,cancelled,tileMargin](const Layer& layer,std::shared_ptr<const Raster> current,graphics::RenderRegion region){
        effects::AdjustmentRegion adjustment{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height),lensPreviewMaxEdge};
        if(tileMargin>0&&effects::adjustmentPaddingAbove(document,layer.id)==0){adjustment.neededLeft=adjustment.neededTop=tileMargin;adjustment.neededRight=region.width-tileMargin;adjustment.neededBottom=region.height-tileMargin;}
        return adjusted(layer,std::move(current),region,noise,adjustment,cancelled);
    },preview,[&document,cancelled,lensPreviewMaxEdge](const Layer& layer,std::shared_ptr<const DeepImage> current,graphics::RenderRegion region){return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height),lensPreviewMaxEdge},cancelled);});
}
std::shared_ptr<const Raster> cropRaster(const Raster& source,int ox,int oy,int width,int height){
    if(ox%256==0&&oy%256==0&&width==256&&height==256){
        auto tile=std::make_shared<Raster>();
        tile->width=width;tile->height=height;
        tile->tiles.push_back(source.tiles[size_t(oy/256)*((source.width+255)/256)+ox/256]);
        return tile;
    }
    std::vector<Pixel> pixels(std::size_t(width)*height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)pixels[std::size_t(y)*width+x]=source.pixel(ox+x,oy+y);
    return Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),std::size_t(width)*4);
}
}

const ReduceNoiseFrames& SoftwareRenderer::reduceNoiseFrames(const Document& document,const std::function<bool()>& cancelled)const {
    static const ReduceNoiseFrames none;
    if(std::none_of(document.layers.begin(),document.layers.end(),[](const Layer& layer){return layer.adjustmentJson.find("Reduce Noise")!=std::string::npos;}))return none;
    if(noiseDocument_&&*noiseDocument_==document)return noiseFrames_;
    const std::string* previewLayer=preview_?&preview_->layer.id:nullptr;
    auto frames=deferReduceNoise_?noise::cached(document,previewLayer,noiseDraft_):noise::compute(document,cancelled,previewLayer);
    noiseFrames_=std::move(frames);noiseDocument_=document;
    return noiseFrames_;
}

bool SoftwareRenderer::lensViewportFits(const Document& document,int pixelWidth,int pixelHeight,double unitsPerPixel){
    const int margin=int(std::ceil(effects::adjustmentStackPadding(document)/unitsPerPixel));
    return lensFrameFits(pixelWidth+2*margin,pixelHeight+2*margin);
}

std::shared_ptr<const Raster> SoftwareRenderer::renderScaledPatch(const Document& document,double tileX,double tileY,int offsetX,int offsetY,int width,int height,double unitsPerPixel)const {
    return graphics::StackRenderer({},preview_,[&document](const Layer& layer,std::shared_ptr<const DeepImage> current,graphics::RenderRegion region){return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height)});}).renderScaledPatch(document,tileX,tileY,offsetX,offsetY,width,height,unitsPerPixel);
}
std::shared_ptr<const DeepImage> SoftwareRenderer::renderDeep(const Document& document,int x,int y,int width,int height,const std::function<bool()>& cancelled)const {
    const int margin=effects::adjustmentStackPadding(document);
    if(width<1||height<1||width>30000-2*margin||height>30000-2*margin||uint64_t(width+2*margin)*(height+2*margin)*80>1200000000)throw std::runtime_error("HDR render exceeds working memory budget");
    const bool lens=effects::hasLensAdjustment(document);
    const bool hdr=std::any_of(document.layers.begin(),document.layers.end(),[](const Layer& layer){return layer.deep&&layer.deep->isHdr();});
    auto renderer=graphics::StackRenderer({},preview_,[&](const Layer& layer,std::shared_ptr<const DeepImage> current,graphics::RenderRegion region){
        if(lens&&!hdr&&layer.adjustmentJson.find("Lens Effects")!=std::string::npos)current=hdrTo16Bit(*current,cancelled);
        return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height)},cancelled);
    });
    if(lens){
        const int left=std::min(-margin,x),top=std::min(-margin,y),right=std::max(document.width+margin,x+width),bottom=std::max(document.height+margin,y+height);
        if(!lensFrameFits(right-left,bottom-top))throw std::runtime_error("Lens Effects full-image render exceeds working memory budget");
        if(!lensDeepFrame_||!lensDeepDocument_||*lensDeepDocument_!=document||lensDeepX_!=left||lensDeepY_!=top||lensDeepFrame_->width!=right-left||lensDeepFrame_->height!=bottom-top){
            lensDeepFrame_=renderer.renderDeep(document,{double(left),double(top),right-left,bottom-top,1},cancelled);
            lensDeepDocument_=document;lensDeepX_=left;lensDeepY_=top;
        }
        auto cropped=makeDeep(width,height,lensDeepFrame_->format);for(int row=0;row<height;++row){if(cancelled&&cancelled())throw std::runtime_error("HDR render cancelled");for(int col=0;col<width;++col)cropped->setPixel(col,row,lensDeepFrame_->pixel(x-left+col,y-top+row));}return cropped;
    }
    auto result=renderer.renderDeep(document,{double(x-margin),double(y-margin),width+2*margin,height+2*margin,1},cancelled);
    if(!margin)return result;
    auto cropped=makeDeep(width,height,result->format);for(int row=0;row<height;++row){if(cancelled&&cancelled())throw std::runtime_error("HDR render cancelled");for(int col=0;col<width;++col)cropped->setPixel(col,row,result->pixel(col+margin,row+margin));}return cropped;
}
std::shared_ptr<const Raster> SoftwareRenderer::render(const Document& document,int x,int y,int width,int height)const {
    if(width<1||height<1||width>30000||height>30000||std::abs(int64_t(x))>10000000||std::abs(int64_t(y))>10000000)throw std::invalid_argument("Invalid render region");
    if(effects::hasLensAdjustment(document)){
        const int margin=effects::adjustmentStackPadding(document);
        const int left=std::min(-margin,x),top=std::min(-margin,y),right=std::max(document.width+margin,x+width),bottom=std::max(document.height+margin,y+height);
        if(!lensFrameFits(right-left,bottom-top,lensFullSdrPixelBudget))throw std::runtime_error("Lens Effects full-image render exceeds working memory budget");
        if(!lensFrame_||!lensDocument_||*lensDocument_!=document||lensX_!=left||lensY_!=top||lensUnits_!=1||lensFrame_->width!=right-left||lensFrame_->height!=bottom-top){
            lensFrame_=stack(document,preview_,reduceNoiseFrames(document),lensPreviewMaxEdge_).render(document,left,top,right-left,bottom-top);
            lensDocument_=document;lensX_=left;lensY_=top;lensUnits_=1;
        }
        return cropRaster(*lensFrame_,x-left,y-top,width,height);
    }
    const int margin=effects::adjustmentStackPadding(document);
    auto rendered=stack(document,preview_,reduceNoiseFrames(document),lensPreviewMaxEdge_).render(document,x-margin,y-margin,width+2*margin,height+2*margin);
    return margin?cropRaster(*rendered,margin,margin,width,height):rendered;
}
std::shared_ptr<const Raster> SoftwareRenderer::renderScaled(const Document& document,double x,double y,int width,int height,double unitsPerPixel,const std::function<bool()>& cancelled)const {
    if(width<1||height<1||width>30000||height>30000||!std::isfinite(x)||!std::isfinite(y)||std::abs(x)>10000000||std::abs(y)>10000000||!std::isfinite(unitsPerPixel)||unitsPerPixel<1./32||unitsPerPixel>32768)throw std::invalid_argument("Invalid scaled render region");
    if(effects::hasLensAdjustment(document)){
        double left=std::fmod(x,unitsPerPixel),top=std::fmod(y,unitsPerPixel);
        if(left>0)left-=unitsPerPixel;if(top>0)top-=unitsPerPixel;
        // All viewport tiles share a grid, but fmod on each tile's document
        // coordinates can differ by rounding and even wrap across zero.
        const double tolerance=unitsPerPixel*1e-8;
        if(std::abs(left)<tolerance||(x>=0&&std::abs(left+unitsPerPixel)<tolerance))left=0;
        if(std::abs(top)<tolerance||(y>=0&&std::abs(top+unitsPerPixel)<tolerance))top=0;
        const int margin=int(std::ceil(effects::adjustmentStackPadding(document)/unitsPerPixel));
        left-=margin*unitsPerPixel;top-=margin*unitsPerPixel;
        const int ox=int(std::lround((x-left)/unitsPerPixel)),oy=int(std::lround((y-top)/unitsPerPixel));
        const int fullWidth=std::max(ox+width,int(std::ceil((document.width-left)/unitsPerPixel))+margin);
        const int fullHeight=std::max(oy+height,int(std::ceil((document.height-top)/unitsPerPixel))+margin);
        if(ox<0||oy<0||!lensFrameFits(fullWidth,fullHeight))throw std::runtime_error("Lens Effects full-image preview exceeds working memory budget");
        if(!lensFrame_||!lensDocument_||*lensDocument_!=document||std::abs(lensX_-left)>tolerance||std::abs(lensY_-top)>tolerance||lensUnits_!=unitsPerPixel||lensFrame_->width!=fullWidth||lensFrame_->height!=fullHeight){
            lensFrame_=stack(document,preview_,reduceNoiseFrames(document,cancelled),lensPreviewMaxEdge_,cancelled).renderScaled(document,left,top,fullWidth,fullHeight,unitsPerPixel,cancelled);
            lensDocument_=document;lensX_=left;lensY_=top;lensUnits_=unitsPerPixel;
        }
        return cropRaster(*lensFrame_,ox,oy,width,height);
    }
    const int margin=int(std::ceil(effects::adjustmentStackPadding(document)/unitsPerPixel));
    auto rendered=stack(document,preview_,reduceNoiseFrames(document,cancelled),lensPreviewMaxEdge_,cancelled,margin).renderScaled(document,x-margin*unitsPerPixel,y-margin*unitsPerPixel,width+2*margin,height+2*margin,unitsPerPixel,cancelled);
    return margin?cropRaster(*rendered,margin,margin,width,height):rendered;
}
std::vector<std::shared_ptr<const Raster>> SoftwareRenderer::renderScaledTiles(const Document& document,const std::vector<ScaledTile>& tiles,double unitsPerPixel,const std::function<bool()>& cancelled)const {
    const bool adjusted=std::any_of(document.layers.begin(),document.layers.end(),[](const Layer& layer){return !layer.adjustmentJson.empty();});
    if(adjusted)for(const auto& tile:tiles)if(tile.offsetX||tile.offsetY)throw std::invalid_argument("Adjustment layers render whole scaled tiles");
    // The Lens Effects frame is shared by every tile and is built once, by the first.
    if(effects::hasLensAdjustment(document)){
        std::vector<std::shared_ptr<const Raster>> result;result.reserve(tiles.size());
        for(const auto& tile:tiles)result.push_back(renderScaled(document,tile.x,tile.y,tile.width,tile.height,unitsPerPixel,cancelled));
        return result;
    }
    // renderScaled's padding for spatial adjustments: each tile is rendered with the same
    // margin and cropped. Adjustments run on worker threads, so their callback gets no
    // cancellation; the renderer polls it on this thread between groups.
    const int margin=adjusted?int(std::ceil(effects::adjustmentStackPadding(document)/unitsPerPixel)):0;
    std::vector<ScaledTile> padded;padded.reserve(tiles.size());
    for(const auto& tile:tiles)padded.push_back(margin?ScaledTile{tile.x-margin*unitsPerPixel,tile.y-margin*unitsPerPixel,tile.width+2*margin,tile.height+2*margin}:tile);
    auto result=stack(document,preview_,reduceNoiseFrames(document,cancelled),lensPreviewMaxEdge_,{},margin).renderScaledTiles(document,padded,unitsPerPixel,cancelled);
    if(margin)for(size_t i=0;i<result.size();++i)result[i]=cropRaster(*result[i],margin,margin,tiles[i].width,tiles[i].height);
    return result;
}
std::shared_ptr<const Raster> SoftwareRenderer::renderCursorRegion(const Document& document,double x,double y,int width,int height,double unitsPerPixel)const {
    const auto& noise=reduceNoiseFrames(document);
    return graphics::StackRenderer([&document,&noise](const Layer& layer,std::shared_ptr<const Raster> current,graphics::RenderRegion region){
        return adjusted(layer,std::move(current),region,noise,{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height)},{});
    },preview_,[&document](const Layer& layer,std::shared_ptr<const DeepImage> current,graphics::RenderRegion region){return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,{region.x,region.y,region.unitsPerPixel,double(document.width),double(document.height)});}).renderCursorRegion(document,x,y,width,height,unitsPerPixel);
}
}
