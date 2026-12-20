#pragma once
#include "core/Document.h"
#include "editing/SelectionGesture.h"
#include "editing/Shapes.h"
#include "editing/Snapping.h"
#include "editing_transform/LayerDistances.h"
#include "editing_transform/TransformGeometry.h"
#include "graphics/CanvasViewport.h"
#include "platform/DisplayProfile.h"
#include "platform/DisplayProfileWatcher.h"
#include "MouseHistory.h"
#include <QInputMethodEvent>
#include <QVariant>
#include <QWidget>
#include <QPointer>
#include <QTimer>
#include <QFutureWatcher>
#include <atomic>
#include <functional>
#include <optional>
#include <unordered_map>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace compositor {
class NativeCanvas:public QWidget {
public:
    struct ShapeDraftOverlay {editing::Rect rect;editing::ShapeStyle style;Pixel fill;};
    // `plate` is the moving layer's full painted appearance, shifted with the draft.
    // `front` is the frozen content that must stay above the moving layer.
    struct MovePreview {
        std::string layerId;
        uint64_t gesture{};
        std::shared_ptr<const Raster> base;
        double baseX{},baseY{},baseUnits{1};
        std::shared_ptr<const Raster> layer;
        Transform placed{};
        double opacity{1};
        std::shared_ptr<const Raster> plate,front;
        double plateX{},plateY{},anchorX{},anchorY{};
    };
    struct PreviewPlate { double x{},y{}; int width{},height{}; };
    struct TextCaretOverlay {
        std::shared_ptr<const Raster> raster;
        double originX{},originY{},width{},height{};
        struct Line { double x0{},y0{},x1{},y1{}; };
        std::vector<Line> carets;
        int caret{-1};
        // Document-space corners, in order around the highlight: top-left, top-right, bottom-right, bottom-left.
        struct Quad { double x0{},y0{},x1{},y1{},x2{},y2{},x3{},y3{}; };
        std::vector<Quad> selection;
        // Glyph raster of the text being edited, placed like `raster`; drawn inverted over the highlight.
        std::shared_ptr<const Raster> selectedGlyphs;
        bool showFrame{};
        std::array<Point,4> frame{};
        std::array<Point,8> handles{};
    };
private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swap_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2device_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_,image_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> checkerBrush_;
    float checkerScale_{};
    std::shared_ptr<const Raster> raster_;
    std::optional<MovePreview> movePreview_;
    void drawRasterTiles(const Raster& image,double docX,double docY,double units,float left,float top,double scale);
    void drawMoveSprite(double scale);
    std::shared_ptr<const GrayRaster> selection_;
    std::shared_ptr<const editing::SelectionOutline> selectionInputOutline_,selectionOutline_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> selectionGeometry_;
    std::optional<std::array<float,6>> selectionMatrix_;
    QTimer* selectionTimer_{};
    int selectionPhase_{};
    bool selectionEdgesHeld_{},guidesHeld_{},layoutGridHeld_{};
    std::optional<Transform> transformOverlay_;
    std::optional<editing_transform::Corners> distortionOverlay_;
    std::optional<std::pair<Point,Point>> gradientLine_;
    std::vector<std::pair<Point,Point>> cameraRawGuides_;
    std::optional<ShapeDraftOverlay> shapeDraft_;
    std::optional<TextCaretOverlay> textOverlay_;
    std::shared_ptr<const Raster> textRasterSource_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> textBitmap_;
    std::shared_ptr<const Raster> selectedGlyphsSource_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> selectedGlyphsBitmap_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> selectionBackdrop_;
    Microsoft::WRL::ComPtr<ID2D1Effect> selectionInvert_,glyphInvert_;
    void drawTextOverlay(bool pixelsOnly=false,bool decorationsOnly=false);
    std::optional<editing::Rect> cropOverlay_;
    std::optional<double> snapGuideX_,snapGuideY_;
    std::vector<editing_transform::DistanceLine> distanceLines_;
    void drawDistanceLines();
    std::optional<editing::DragOutSize> dragSize_;
    void drawDragSize();
    editing::LayoutGrid layoutGrid_;
    std::optional<editing::LassoDraft> selectionDraft_;
    struct BrushCursor {Point center;double diameter;std::optional<double> hardness;std::optional<Point> marker;std::shared_ptr<const Raster> preview;double opacity{1};};
    std::optional<BrushCursor> brushCursor_;
    std::shared_ptr<const Raster> brushPreviewSource_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> brushPreviewBitmap_;
    struct SampleRing {Point position;Pixel original,sampled;};
    std::optional<SampleRing> sampleRing_;
    int documentWidth_{},documentHeight_{};
    double rasterX_{},rasterY_{},rasterUnits_{1};
    // The composed part of raster_ in document units; zero width when all of it is.
    double rasterCoverX_{},rasterCoverY_{},rasterCoverWidth_{},rasterCoverHeight_{};
    void setRasterCover(const CompositeViewport& patch){rasterCoverX_=patch.coverX;rasterCoverY_=patch.coverY;rasterCoverWidth_=patch.coverWidth;rasterCoverHeight_=patch.coverHeight;}
    struct DisplayTile { std::shared_ptr<const Raster::Tile> source; Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap; };
    std::unordered_map<const Raster::Tile*,DisplayTile> displayTiles_;
    platform::DisplayProfile displayProfile_;
    std::unique_ptr<platform::DisplayProfileWatcher> profileWatcher_;
    std::optional<std::filesystem::path> displayProfileOverride_;
    QPointer<QWidget> profileWindow_;
    QMetaObject::Connection profileScreenConnection_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> presentationScene_;
    Microsoft::WRL::ComPtr<ID2D1Effect> presentationEffect_;
    QTimer* navigatorTimer_{};
    QTimer* viewportTimer_{};
    QTimer* caretBlinkTimer_{};
    bool caretVisible_{true};
    bool navigatorDeferred_{},navigatorDirty_{},navigating_{},viewportDeferred_{},viewportGesture_{},compositeHeld_{},viewportPresented_{},compositeDirty_{true};
    bool wheelZoomPending_{},wheelZoomRequested_{},wheelZoomFrame_{},hasPresented_{};
    bool layerVisibilityComposite_{};
    std::optional<graphics::CanvasViewport> presentedViewport_;
    std::optional<std::pair<QPointF,Qt::KeyboardModifiers>> wheelHover_;
    // Alt+wheel notches that arrive while a wheel composite is still running fold into one target.
    std::optional<double> queuedWheelZoom_;QPointF queuedWheelAnchor_;Qt::KeyboardModifiers queuedWheelModifiers_{};
    double lastCompositeX_{},lastCompositeY_{},lastCompositeW_{},lastCompositeH_{},lastCompositeUnits_{1};
    std::shared_ptr<const Raster> navigatorRaster_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> navigatorBitmap_;
    double navigatorOriginX_{},navigatorOriginY_{},navigatorUnits_{1};
    void refreshNavigator();
    void drawNavigator();
    void drawDocumentStandIn(D2D1_RECT_F bounds,bool zoomStandIn=false);
    bool canDrawZoomStandIn()const;
    bool sharpPatchCoversView() const;
    void ensureNavigatorBitmap();
    bool navigatorContains(QPointF) const;
    void navigateFrom(QPointF);
    void centerDocument(Point);
    void noteViewportInteraction();
    void settleViewport();
    void stopWheelZoom();
    void finishWheelZoomForPointer();
    void submitWheelZoom();
    void applyWheelZoom(double target,QPointF position,Qt::KeyboardModifiers modifiers);
    bool profileKnown_{},presentationAttempted_{};
    QString presentationDiagnostic_;
    uint64_t presentationBytes_{},profileDiscoveryCount_{};
    uint64_t presentationByteBudget_{128ULL*1024*1024};
    bool warp_,dragging_{},rightDragging_{},panning_{},tabletActive_{};
    std::optional<double> tabletPressure_;
    double backingScale_{1};
    bool followsFit_{true};
    bool blackSurround_{};
    QPointF last_;
    struct MouseMove {QPointF position;std::vector<QPointF> passed;};
    std::vector<MouseMove> mouseMoves_;
    std::optional<ui::MouseHistoryPoint> mouseAnchor_;
    bool mouseAnchorIsPress_{};
    void recordMouseMove(const MSG& message);
    bool mouseHistoryEnabled_{};
    QString error_;
    void createDevice();
    void createTarget();
    void upload();
    void ensureChecker();
    void releaseDevice();
    struct GuideDrag { bool horizontal{}; double position{}; int index{-1}; QPointF view; };
    std::optional<GuideDrag> guideDrag_;
    enum class RulerBand { None, Horizontal, Vertical };
    RulerBand rulerBandAt(QPointF) const;
    std::optional<int> guideIndexAt(QPointF) const;
    bool beginGuideDrag(QPointF);
    void updateGuideDrag(QPointF);
    void finishGuideDrag(QPointF);
    void cancelGuideDrag();
    void drawRulers();
    void drawGuideOverlay();
    void drawLayoutGrid();
    void draw(bool present=true);
    QImage readBackBuffer();
    void drawSelection();
    void updateSelectionAnimation();
    graphics::CanvasViewport viewportState()const;
    void installViewport(const graphics::CanvasViewport&);
    void synchronizeViewport();
    void watchPresentationWindow();
    void resetPresentationResources();
    struct ProofResult { std::vector<float> lookup;std::string hash;QString error;bool cancelled{}; };
    QFutureWatcher<ProofResult> proofWatcher_;
    CmykProfilePtr proofProfile_;
    std::shared_ptr<std::atomic_bool> proofCancelled_;
    std::vector<float> proofLut_;
    std::string proofLutHash_;
    QString proofFailure_;
    bool proofEnabled_{},proofConnected_{},proofApplied_{};
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> proofScene_;
    Microsoft::WRL::ComPtr<ID2D1Effect> proofEffect_;
    Microsoft::WRL::ComPtr<ID2D1Image> proofDestination_;
    void startCmykLookup();
    void shutdownCmykProof();
    void resetCmykResources();
    bool beginCmykProof();
    void finishCmykProof(D2D1_RECT_F);
    void preparePresentation();
    HRESULT finishPresentation();
public:
    explicit NativeCanvas(bool warp,QWidget* parent=nullptr);
    ~NativeCanvas() override;
    double zoom{1}; // Physical display pixels per document pixel.
    std::function<void()> viewChanged; // Runs after the viewport changes, so a zoom readout can follow it.
    QPointF pan; // Logical view pixels (DIPs).
    bool showPixelGrid{};
    bool showGuides{};
    // View > Show Extras holds back the selection edges, guides and layout grid. It is view-only:
    // their data and their own settings stay as they are. A new selection ends the hold on its
    // edges, and turning guides or the layout grid on again ends theirs.
    bool extrasShown() const{return !selectionEdgesHeld_&&!guidesHeld_&&!layoutGridHeld_;}
    void setExtrasShown(bool shown);
    bool guidesVisible() const{return showGuides&&!guidesHeld_;}
    bool layoutGridHeld() const{return layoutGridHeld_;}
    void revealGuides(){guidesHeld_=false;update();}
    void revealLayoutGrid(){layoutGridHeld_=false;update();}
    // Layout grid lines are overlay-only; they never reach the composite raster or exports.
    const editing::LayoutGrid& layoutGrid() const{return layoutGrid_;}
    void setLayoutGrid(const editing::LayoutGrid& value){layoutGrid_=value;update();}
    std::vector<std::pair<bool,double>> guides;
    // Screen-space bands around the canvas. Tick marks use the same mapping as
    // documentPoint, so a labeled pixel stays under its tick while zooming or panning.
    static constexpr double rulerThickness=24;
    bool showRulers{};
    void setRulersVisible(bool visible);
    // Canvas-only full screen paints the area outside the document black.
    void setBlackSurround(bool black);
    // Mouse or tablet ownership of a canvas gesture. Window-level mode changes wait for it to end.
    bool pointerHeld() const{return dragging_||rightDragging_||tabletActive_||panning_||navigating_;}
    QRectF contentRect() const;
    struct GuidePreview { bool horizontal{}; double position{}; int index{-1}; };
    std::optional<GuidePreview> guidePreview() const;
    double rulerMajorInterval() const;
    std::function<void(bool horizontal,double position)> guideDragUpdated;
    std::function<void(bool horizontal,double position,int index)> guideDragFinished;
    std::function<void()> guideDragCanceled;
    struct PointerSample {
        QPointF position;
        std::optional<double> pressure;
        std::vector<QPointF> passed;
        PointerSample(QPointF point,std::optional<double> penPressure) : position(point),pressure(penPressure) {}
        PointerSample(QPointF point,double penPressure) : position(point),pressure(penPressure) {}
        PointerSample(QPointF point) : position(point) {}
        PointerSample(double x,double y) : position(x,y) {}
    };
    std::function<void(PointerSample,Qt::KeyboardModifiers)> pointerDown,pointerMove,pointerUp;
    std::function<void(QPointF,Qt::KeyboardModifiers)> pointerDoubleClick;
    std::function<void()> pointerCancel;
    std::function<void()> pointerInterrupted;
    // Hover and right-drag coordinates are logical view pixels (DIPs).
    std::function<void(QPointF,Qt::KeyboardModifiers)> pointerHover;
    // Tool cursor first, then navigator, ruler, guide, crop, and transform targets.
    void updateHoverCursor(QPointF view,Qt::KeyboardModifiers modifiers);
    // Uses the pointer when it lies inside this canvas. Returns false otherwise.
    bool updateHoverCursorAtPointer();
    std::function<void()> pointerLeave;
    std::function<bool(QPointF,Qt::KeyboardModifiers)> rightPointerDown;
    std::function<void(QPointF,Qt::KeyboardModifiers,bool)> rightPointerMove;
    std::function<bool()> navigationAllowed;
    std::function<bool(QKeyEvent*)> textKey;
    std::function<void(QInputMethodEvent*)> textInput;
    std::function<CompositeViewport(double,double,double,double,double)> viewportProvider;
    // Reduced full-document composite. maxEdge is the longest side in pixels.
    // The canvas calls it after editing pauses, not on every repaint or brush step.
    std::function<CompositeViewport(int maxEdge)> navigatorProvider;
    std::function<bool(int maxEdge)> deferNavigatorComposite;
    struct NavigatorPlacement { bool visible{}; QRectF map; QRectF viewport; };
    NavigatorPlacement navigatorPlacement() const;
    void scheduleNavigator();
    void presentNavigator(CompositeViewport);
    void setNavigatorDeferred(bool deferred);
    bool navigatorDeferred() const { return navigatorDeferred_; }
    void setRaster(std::shared_ptr<const Raster>);
    // A plain layer move draws a frozen background plus the layer. The full
    // viewport composite waits until the drag ends.
    void setMovePreview(MovePreview preview);
    void setMovePreviewPlacement(Transform placed);
    void clearMovePreview();
    bool hasMovePreview() const { return movePreview_.has_value(); }
    bool previewMatches(const std::string& layerId,uint64_t gesture) const;
    std::string previewLayerId() const { return movePreview_?movePreview_->layerId:std::string{}; }
    uint64_t previewGesture() const { return movePreview_?movePreview_->gesture:0; }
    std::optional<PreviewPlate> previewPlate() const;
    // While held, paint keeps the current frame instead of composing on the UI thread.
    void setMouseHistoryEnabled(bool enabled){mouseHistoryEnabled_=enabled;if(!enabled){mouseAnchor_.reset();mouseMoves_.clear();}}
    bool mouseHistoryEnabled()const{return mouseHistoryEnabled_;}
    void setCompositeHeld(bool held);
    void invalidateComposite();
    void updateLayerVisibilityComposite(bool background);
    bool compositeHeld() const { return compositeHeld_; }
    struct ViewportBounds {
        double x{},y{},width{},height{},units{1}; bool valid{};
        bool operator==(const ViewportBounds&)const=default;
    };
    ViewportBounds viewportBounds() const;
    // Request a final-quality zoom composite from a snapshot taken on the UI thread.
    std::function<bool(ViewportBounds)> requestWheelComposite;
    std::function<void()> cancelWheelComposite;
    void presentWheelComposite(CompositeViewport);
    void failWheelComposite();
    // A deferred provider can keep the last frame while a worker prepares the view.
    std::function<bool()> deferViewportComposite;
    // Install a finished composite and, when requested, drop the move sprite in the same frame.
    void presentComposite(std::shared_ptr<const Raster> raster,double x,double y,double units,bool clearPreview);
    // presentComposite for a viewport patch, which may hold pixels only near its view.
    void presentComposite(CompositeViewport patch,bool clearPreview){presentComposite(std::move(patch.raster),patch.documentX,patch.documentY,patch.unitsPerPixel,clearPreview);setRasterCover(patch);}
    void setDocumentSize(int width,int height);
    void setSelection(std::shared_ptr<const GrayRaster>,std::shared_ptr<const editing::SelectionOutline> outline={});
    void setSelectionDraft(std::optional<editing::LassoDraft> value){selectionDraft_=std::move(value);update();}
    const std::optional<editing::LassoDraft>& selectionDraft()const{return selectionDraft_;}
    void setTransformOverlay(std::optional<Transform> value){transformOverlay_=value;update();}
    void setDistortionOverlay(std::optional<editing_transform::Corners> value){distortionOverlay_=value;update();}
    // Document coordinates. Source endpoints draw at radius6 DIPs; caller hit radius10 DIPs.
    void setGradientLine(std::optional<std::pair<Point,Point>> value){gradientLine_=value;update();}
    // Document coordinates for Camera Raw guided-upright segments, including the in-progress stroke.
    void setCameraRawGuides(std::vector<std::pair<Point,Point>> value){if(value==cameraRawGuides_)return;cameraRawGuides_=std::move(value);update();}
    void setShapeDraft(std::optional<ShapeDraftOverlay> value){shapeDraft_=std::move(value);update();}
    void setTextOverlay(std::optional<TextCaretOverlay> value);
    const std::optional<ShapeDraftOverlay>& shapeDraft()const{return shapeDraft_;}
    void setCropOverlay(std::optional<editing::Rect> value){cropOverlay_=value;update();}
    const std::optional<editing::Rect>& cropOverlay()const{return cropOverlay_;}
    static std::optional<int> cropResizeHandle(editing::Rect,Point viewPoint,const editing_transform::ViewMapping&);
    void setSnapGuides(std::optional<double> x={},std::optional<double> y={}){snapGuideX_=x;snapGuideY_=y;update();}
    bool hasSnapGuides() const{return snapGuideX_||snapGuideY_;}
    // Move tool pixel gaps in document coordinates. Overlay only, with labels of one size at any zoom.
    void setDistanceLines(std::vector<editing_transform::DistanceLine> value){if(value==distanceLines_)return;distanceLines_=std::move(value);update();}
    const std::vector<editing_transform::DistanceLine>& distanceLines()const{return distanceLines_;}
    // The size of what is being dragged out, beside the pointer, in document coordinates. Overlay only, one size at any zoom.
    void setDragSize(std::optional<editing::DragOutSize> value){if(value==dragSize_)return;dragSize_=std::move(value);update();}
    const std::optional<editing::DragOutSize>& dragSize()const{return dragSize_;}
    void setBrushCursor(std::optional<Point> logicalCenter,double logicalDiameter,std::optional<double> hardness={},std::optional<Point> marker={},std::shared_ptr<const Raster> preview={},double opacity=1){if(logicalCenter)brushCursor_=BrushCursor{*logicalCenter,logicalDiameter,hardness,marker,std::move(preview),opacity};else brushCursor_.reset();update();}
    void setSampleRing(std::optional<Point> position,Pixel original={},Pixel sampled={}){if(position)sampleRing_=SampleRing{*position,original,sampled};else sampleRing_.reset();update();}
    editing_transform::ViewMapping viewMapping()const;
    void fit();
    void zoomAt(double value,QPointF anchor);
    double pointsPerPixel()const{return zoom/backingScale_;}
    bool followsFit()const{return followsFit_;}
    void panBy(QPointF logicalDelta);
    QPointF documentPoint(QPointF) const;
    QString deviceError()const{return error_;}
    bool deviceReady()const{return bool(context_);}
    QString adapterName()const;
    void recreateDevice();
    QImage captureRendered();
    // Native render tests can observe the buffer submitted by the normal paint path.
    struct PresentedFrame {
        double zoom{};
        QPointF pan;
        bool viewportReady{};
        QImage pixels;
    };
    std::function<void(PresentedFrame)> observePresentation;
    bool readPresentationPixels{};
    // Override is local to this canvas; null restores Windows monitor discovery.
    void setDisplayProfileOverride(std::optional<std::filesystem::path>);
    void setPresentationBudget(uint64_t bytes);
    void refreshDisplayProfile();
    void setCmykProof(CmykProfilePtr,bool enabled);
    bool cmykProofReady()const{return proofEnabled_&&!proofLut_.empty()&&proofFailure_.isEmpty();}
    QString cmykProofError()const{return proofFailure_;}
    QString presentationProfileHash()const{return QString::fromStdString(displayProfile_.sha256);}
    QString presentationDiagnostic()const{return presentationDiagnostic_;}
    bool presentationConvertsColor()const{return bool(presentationEffect_);}
    uint64_t presentationBytes()const{return presentationBytes_;}
    uint64_t profileDiscoveryCount()const{return profileDiscoveryCount_;}
    std::vector<platform::DisplayProfileWatchStatus> profileWatchStatuses()const{return profileWatcher_?profileWatcher_->statuses():std::vector<platform::DisplayProfileWatchStatus>{};}
    QPaintEngine* paintEngine() const override{return nullptr;}
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void inputMethodEvent(QInputMethodEvent*) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery) const override;
    void tabletEvent(QTabletEvent*) override;
    void leaveEvent(QEvent*) override;
    bool event(QEvent*) override;
    bool nativeEvent(const QByteArray&,void*,qintptr*) override;
    std::vector<QPointF> takePassedPoints(QPointF position);
    bool eventFilter(QObject*,QEvent*) override;
};
}
