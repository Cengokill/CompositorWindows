#pragma once
#include "CmykProfile.h"
#include "DeepImage.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace compositor {
namespace editing { class SelectionOutline; }
namespace graphics { struct SamplingSource; }
struct Pixel { uint8_t r{},g{},b{},a{}; bool operator==(const Pixel&) const = default; };
struct Point { double x{},y{}; bool operator==(const Point&) const = default; };
struct Transform {
    double x{},y{},width{1},height{1},rotation{};
    bool flipX{},flipY{};
    enum class Sampling { Nearest, Smooth, High } sampling{Sampling::High};
    bool valid() const;
    Point fromUnit(Point) const;
    Point toUnit(Point) const;
    bool operator==(const Transform&) const = default;
};
enum class Blend { Normal,Multiply,Screen,Overlay,Darken,Lighten,Difference,ColorDodge,ColorBurn,Hue,Saturation,Color,Luminosity,LinearBurn,LinearDodge,SoftLight,HardLight,VividLight,LinearLight,PinLight,HardMix,Exclusion,Subtract,Divide };
WidePixel blendWidePixel(WidePixel background,WidePixel source,Blend mode);
inline constexpr std::array<const char*,24> blendNames{"Normal","Multiply","Screen","Overlay","Darken","Lighten","Difference","Color Dodge","Color Burn","Hue","Saturation","Color","Luminosity","Linear Burn","Linear Dodge","Soft Light","Hard Light","Vivid Light","Linear Light","Pin Light","Hard Mix","Exclusion","Subtract","Divide"};

// Immutable 256x256 tiles. Editing copies only touched tiles. Flattening is explicit.
class Raster {
public:
    static constexpr int tileSide=256;
    struct Tile { std::array<Pixel,tileSide*tileSide> pixels{}; };
    int width{},height{};
    std::vector<std::shared_ptr<const Tile>> tiles;
    // RasterSnapshot.alignment: transient halving phase retained through crops.
    // PNG project encoding materializes pixels and intentionally resets it.
    int samplingOriginX{},samplingOriginY{};
    static std::shared_ptr<const Raster> filled(int width,int height,Pixel value={});
    static std::shared_ptr<const Raster> fromRgba(int width,int height,const uint8_t* data,size_t stride,const std::function<bool()>& cancelled={});
    Pixel pixel(int x,int y) const;
    std::shared_ptr<const Raster> replacing(int x,int y,int width,int height,const Pixel* pixels,size_t rowPixels) const;
    std::vector<uint8_t> rgba(const std::function<bool()>& cancelled={}) const;
    static uint64_t materializationCount();
    static void resetMaterializationCount();
    size_t retainedBytes() const { return tiles.size()*sizeof(Tile); }
};
struct GrayBounds {
    int x{},y{},width{},height{};
    bool empty()const{return width<=0||height<=0;}
};
// Immutable document-coordinate coverage. Large vector selections rasterize
// only requested tiles; dense image masks keep their existing byte storage.
class GrayRasterSource {
public:
    virtual ~GrayRasterSource()=default;
    virtual uint8_t pixel(int x,int y)const=0;
    virtual GrayBounds nonzeroBounds()const=0;
    virtual size_t retainedBytes()const=0;
    virtual std::shared_ptr<const editing::SelectionOutline> vectorOutline()const{return {};}
};
struct GrayRaster {
    int width{},height{};
    std::vector<uint8_t> pixels;
    int samplingOriginX{},samplingOriginY{};
    std::shared_ptr<const GrayRasterSource> source;
    uint8_t pixel(int x,int y,uint8_t exterior=0) const;
    bool validStorage()const;
    GrayBounds nonzeroBounds()const;
    bool hasCoverage()const{return !nonzeroBounds().empty();}
    size_t retainedBytes()const{return pixels.size()+(source?source->retainedBytes():0);}
    static std::shared_ptr<const GrayRaster> sampled(int width,int height,GrayBounds support,
        std::function<uint8_t(int,int)> pixel,size_t retainedBytes=0,
        std::shared_ptr<const editing::SelectionOutline> outline={});
};
struct Mask {
    std::shared_ptr<const GrayRaster> raster;
    bool enabled{true},linked{true};
    std::optional<Transform> placement;
    // Rendering-only crop metadata. Set on temporary viewport documents, never on saved layers.
    std::optional<uint8_t> previewExterior;
    bool operator==(const Mask&) const = default;
};
struct EffectShadow {
    bool enabled{};
    double opacity{.75},angle{120},distance{5},size{5};
    Pixel color{0,0,0,255};
    Blend blend{Blend::Multiply};
    bool operator==(const EffectShadow&) const = default;
};
struct EffectGlow {
    bool enabled{};
    double opacity{.75},size{8};
    Pixel color{255,255,190,255};
    Blend blend{Blend::Normal};
    bool operator==(const EffectGlow&) const = default;
};
struct EffectStroke {
    bool enabled{};
    double size{2};
    Pixel color{0,0,0,255};
    int position{}; // 0 outside, 1 center, 2 inside
    bool operator==(const EffectStroke&) const = default;
};
struct EffectOverlay {
    bool enabled{};
    double opacity{1};
    Pixel color{255,0,0,255};
    Blend blend{Blend::Normal};
    bool operator==(const EffectOverlay&) const = default;
};
// Hidden effects keep their parameters. `specified` is the persistence bit:
// an untouched layer omits the additive effects object.
struct LayerEffects {
    bool specified{};
    EffectShadow dropShadow,innerShadow;
    EffectGlow outerGlow,innerGlow;
    EffectStroke stroke;
    EffectOverlay colorOverlay;
    bool active() const { return specified && (dropShadow.enabled || innerShadow.enabled || outerGlow.enabled || innerGlow.enabled || stroke.enabled || colorOverlay.enabled); }
    bool operator==(const LayerEffects&) const = default;
};
enum class TextAlignment { Left, Center, Right };
struct TextRun {
    int location{},length{};
    double red{},green{},blue{1};
    bool hasColor{};
    std::string fontFamily;
    double fontSize{};
    bool hasFont{};
    // Empty means Regular, so older runs stay regular without a stored style.
    std::string fontStyle;
    bool operator==(const TextRun&) const = default;
};
// UTF-16 code-unit location/length, matching the project format. The PNG remains
// the appearance until the text is edited again. Absent box dimensions are point
// text. Leading 0 is automatic, at 120% of the font size.
struct TextContent {
    std::string value,fontFamily{"Segoe UI"};
    double fontSize{48},red{},green{},blue{},alpha{1};
    std::vector<TextRun> colorRuns,fontRuns;
    std::string fontStyle{"Regular"};
    double tracking{},leading{};
    TextAlignment alignment{TextAlignment::Left};
    std::optional<double> boxWidth,boxHeight;
    bool operator==(const TextContent&) const = default;
};
// Frames use immutable rasters so document history can share unchanged pixels.
struct AnimationFrame {
    std::shared_ptr<const Raster> raster;
    int delayMs{100};
    bool operator==(const AnimationFrame&) const = default;
};
struct GifAnimation {
    std::vector<AnimationFrame> frames;
    size_t selectedFrame{};
    bool operator==(const GifAnimation&) const = default;
};
struct Layer {
    std::string id,name{"Layer"},parentId,maskSourceId;
    bool visible{true},group{};
    double opacity{1};
    Blend blend{Blend::Normal};
    Transform transform;
    std::shared_ptr<const Raster> raster;
    // The selected frame is presented through raster for existing renderers and editors.
    std::optional<GifAnimation> animation;
    // Optional unsigned 16-bit or HDR pixels; raster is their SDR presentation.
    std::shared_ptr<const DeepImage> deep;
    std::optional<Mask> mask;
    // Exact serialized live metadata is retained while its editing implementation lands.
    std::string adjustmentJson,shapeJson;
    LayerEffects effects;
    std::optional<TextContent> text;
    bool operator==(const Layer&) const = default;
};
struct Selection {
    // optional absent means unrestricted. Present all-zero coverage means edit nothing.
    std::shared_ptr<const GrayRaster> coverage;
    std::shared_ptr<const editing::SelectionOutline> outline;
    double feather{}; // Total radius softened into coverage by repeated Feather, at most 250 px.
    bool operator==(const Selection&) const = default;
};
struct Guide {
    std::string id;
    bool horizontal{};
    double position{};
    bool operator==(const Guide&) const = default;
};
struct Document {
    std::string id;
    int width{800},height{600};
    double resolution{72};
    std::vector<Layer> layers; // Bottom to top.
    std::optional<Selection> selection;
    std::vector<Guide> guides;
    CmykProfilePtr cmykProfile;
    bool hiddenBasesClip{};
    bool operator==(const Document&) const = default;
};
// Immutable render-only source override. It is never part of Document, history,
// or serialized data. Sampling uses the unit coordinates of layer metadata.
struct LayerRenderPreview {
    struct Damage {double left{},top{},right{},bottom{};};
    Layer layer;
    std::shared_ptr<const void> identity;
    std::shared_ptr<const void> lineage;
    std::function<Pixel(Point,Transform::Sampling)> image;
    std::function<WidePixel(Point,Transform::Sampling)> deepImage;
    std::function<double(Point,Transform::Sampling,uint8_t)> mask;
    std::shared_ptr<const graphics::SamplingSource> imageSource,maskSource;
    // Null previous compares against the canonical source. Nullopt means that
    // every output tile must be invalidated; an empty vector means no change.
    std::function<std::optional<std::vector<Damage>>(const LayerRenderPreview*)> damageComparedWith;
    // The damage reported against the canonical layer covers everything the preview changes, so a
    // preview that starts or ends redraws only that damage and not the whole view.
    bool damageCoversCanonical{};
};
std::string newId();
inline constexpr std::uint64_t maxRasterPixels = 100'000'000;
// One imported raster plus four Split to Layers channel copies of a max-size image.
inline constexpr std::uint64_t maxDocumentImagePixels = 5 * maxRasterPixels;
void validateDocument(const Document&);
std::unordered_set<std::string> shownLayerIds(const Document&);
Pixel blendPixel(Pixel destination,Pixel source,Blend mode);
class IRasterBackend {
public:
    virtual ~IRasterBackend()=default;
    virtual std::shared_ptr<const Raster> render(const Document&,int x,int y,int width,int height) const=0;
    virtual std::shared_ptr<const DeepImage> renderDeep(const Document&,int,int,int,int,const std::function<bool()>& = {}) const;
};
// One tile of a scaled render: the corner before its first pixel centre and its size.
// offsetX and offsetY select pixels inside a larger tile at x, y with the same sample positions.
struct ScaledTile {double x{},y{};int width{},height{},offsetX{},offsetY{};};
// Each Reduce Noise layer's picture of the whole document, by layer id. A null picture leaves its input unchanged.
struct ReduceNoiseFrame{
    std::string first;
    std::shared_ptr<const Raster> second;
    std::shared_ptr<const Layer> draft;
    bool operator==(const ReduceNoiseFrame& other)const{return first==other.first&&second==other.second;}
};
using ReduceNoiseFrames=std::vector<ReduceNoiseFrame>;
class SoftwareRenderer final:public IRasterBackend {
    std::shared_ptr<const LayerRenderPreview> preview_;
    int lensPreviewMaxEdge_{};
    mutable std::optional<Document> lensDocument_;
    mutable std::shared_ptr<const Raster> lensFrame_;
    mutable double lensX_{},lensY_{},lensUnits_{};
    mutable std::optional<Document> lensDeepDocument_;
    mutable std::shared_ptr<const DeepImage> lensDeepFrame_;
    mutable int lensDeepX_{},lensDeepY_{};
    bool deferReduceNoise_{};
    std::string noiseDraft_;
    mutable std::optional<Document> noiseDocument_;
    mutable ReduceNoiseFrames noiseFrames_;
public:
    // Interactive renders never compute Reduce Noise: they show the pictures already made.
    void deferReduceNoise(std::string draftLayer={}){deferReduceNoise_=true;noiseDraft_=std::move(draftLayer);noiseDocument_.reset();}
    // The pictures this renderer uses for a document. They stay the same while the document does.
    const ReduceNoiseFrames& reduceNoiseFrames(const Document&,const std::function<bool()>& cancelled={}) const;
    explicit SoftwareRenderer(std::shared_ptr<const LayerRenderPreview> preview={},int lensPreviewMaxEdge=0):preview_(std::move(preview)),lensPreviewMaxEdge_(lensPreviewMaxEdge){}
    static bool lensViewportFits(const Document&,int pixelWidth,int pixelHeight,double unitsPerPixel);
    std::shared_ptr<const Raster> render(const Document&,int x,int y,int width,int height) const override;
    std::shared_ptr<const DeepImage> renderDeep(const Document&,int x,int y,int width,int height,const std::function<bool()>& cancelled={}) const override;
    std::shared_ptr<const Raster> renderScaled(const Document&,double x,double y,int width,int height,double unitsPerPixel,const std::function<bool()>& cancelled={}) const;
    // renderScaled for each tile of one grid, rendered together on the render pool.
    std::vector<std::shared_ptr<const Raster>> renderScaledTiles(const Document&,const std::vector<ScaledTile>&,double unitsPerPixel,const std::function<bool()>& cancelled={}) const;
    std::shared_ptr<const Raster> renderScaledPatch(const Document&,double tileX,double tileY,int offsetX,int offsetY,int width,int height,double unitsPerPixel) const;
    // Cursor previews have at most1024 samples per axis; ceil-to-screen sizing
    // can require a positive step slightly below the viewport minimum1/32.
    std::shared_ptr<const Raster> renderCursorRegion(const Document&,double x,double y,int width,int height,double unitsPerPixel) const;
};
struct CompositeViewport {
    std::shared_ptr<const Raster> raster;
    double documentX{},documentY{},unitsPerPixel{1};
    int documentWidth{},documentHeight{};
    // The part of raster that holds composed pixels, in document units. Empty when all of it does.
    double coverX{},coverY{},coverWidth{},coverHeight{};
};
// Recompose only document tiles affected by changed source tiles. Value snapshots
// and tile identities keep mouse-up and the next stroke independent of flattening.
class CompositeCache {
    std::optional<Document> previous_;
    std::shared_ptr<const Raster> output_;
    std::optional<Document> viewportPrevious_;
    // A tile composed only where the view could reach records that rectangle of its pixels.
    struct TilePixels {int left{},top{},right{256},bottom{256};};
    struct ViewportTile {std::shared_ptr<const Raster::Tile> pixels;uint64_t use{};TilePixels valid{};};
    std::map<std::pair<int,int>,ViewportTile> viewportTiles_;
    double viewportUnits_{},viewportPhaseX_{},viewportPhaseY_{};
    uint64_t viewportTick_{};
    std::shared_ptr<const LayerRenderPreview> viewportPreview_;
    size_t lastViewportComposedTiles_{};
    size_t lastViewportPatchedTiles_{};
    int lensPreviewMaxEdge_{};
    bool deferReduceNoise_{};
    std::string noiseDraft_;
    // The Reduce Noise pictures that composed the retained output.
    ReduceNoiseFrames noise_,viewportNoise_;
public:
    void setDeferReduceNoise(bool defer){if(deferReduceNoise_==defer)return;deferReduceNoise_=defer;reset();}
    void setNoiseDraft(std::string layer){noiseDraft_=std::move(layer);}
    void setLensPreviewMaxEdge(int edge){if(edge<0)edge=0;if(lensPreviewMaxEdge_==edge)return;lensPreviewMaxEdge_=edge;reset();}
    std::shared_ptr<const Raster> render(const Document&);
    CompositeViewport renderViewport(const Document&,double x,double y,double width,double height,double unitsPerPixel=1,size_t maxVisibleTiles=64,size_t maxRetainedTiles=256,std::shared_ptr<const LayerRenderPreview> preview={},const std::function<bool()>& cancelled={});
    size_t viewportRetainedTiles()const{return viewportTiles_.size();}
    size_t viewportMetadataEntries()const{return viewportTiles_.size();}
    // Tiles whose pixels were produced by the renderer during the last viewport call.
    size_t lastViewportComposedTiles()const{return lastViewportComposedTiles_;}
    size_t lastViewportPatchedTiles()const{return lastViewportPatchedTiles_;}
    void reset(){previous_.reset();output_.reset();viewportPrevious_.reset();viewportTiles_.clear();viewportUnits_=viewportPhaseX_=viewportPhaseY_=0;viewportTick_=0;viewportPreview_.reset();noise_.clear();viewportNoise_.clear();}
};
struct Snapshot { std::optional<Document> document; std::string activeLayer; uint64_t revision{}; std::vector<std::string> selected{}; };
class History {
    struct Entry { std::string name; Snapshot before,after; };
    std::vector<Entry> past_,future_;
    std::optional<Snapshot> pending_;
    std::string pendingName_;
    uint64_t revision_{1},savedRevision_{1},nextRevision_{2};
    int depth_{};
    struct TrimPlan { size_t past{},future{}; };
    static size_t retainedBytes(const std::optional<Document>&,std::span<const Entry>,std::span<const Entry>);
    TrimPlan planTrim(const std::optional<Document>&,std::span<const Entry>,std::span<const Entry>) const;
    void applyTrim(TrimPlan) noexcept;
public:
    static constexpr size_t defaultByteLimit=256*1024*1024;
    size_t entryLimit{100},byteLimit{defaultByteLimit};
    // A session may retain a small number of essential steps above the byte budget.
    size_t minimumEntries{};
    void begin(std::string name,const std::optional<Document>& doc,const std::string& active,std::vector<std::string> selected={});
    void end(const std::optional<Document>& doc,const std::string& active,std::vector<std::string> selected={});
    void end(std::optional<Document>& doc,const std::string& active,std::vector<std::string> selected={});
    std::optional<Snapshot> cancel() noexcept;
    std::optional<Snapshot> undo();
    std::optional<Snapshot> redo();
    void markSaved(){ savedRevision_=revision_; }
    // Revisions are unique for the life of the history. A background save uses the revision it captured,
    // so the saved state applies only while that exact revision is still current.
    uint64_t revision() const {return revision_;}
    bool markSavedIfCurrent(uint64_t revision){ if(revision!=revision_)return false; savedRevision_=revision; return true; }
    void reset();
    bool modified() const {return revision_!=savedRevision_;}
    bool canUndo() const {return depth_==0&&!past_.empty();}
    bool canRedo() const {return depth_==0&&!future_.empty();}
    std::string undoName() const {return past_.empty()?"":past_.back().name;}
    std::string redoName() const {return future_.empty()?"":future_.back().name;}
    size_t undoCount() const {return past_.size();}
    size_t retainedBytes(const std::optional<Document>&) const;
};
}
