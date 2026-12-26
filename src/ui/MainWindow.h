#pragma once
#include "NativeCanvas.h"
#include "CropViewport.h"
#include "graphics/BrushSession.h"
#include "graphics/GrowingBrushSession.h"
#include "graphics/CloneCursorPreview.h"
#include "editing/Selection.h"
#include "editing/SelectionGesture.h"
#include <QChronoTimer>
#include "layers/LayerOperations.h"
#include "editing/PixelEdits.h"
#include "editing/GradientPreview.h"
#include "editing/Shapes.h"
#include "editing/DocumentGeometry.h"
#include "retouch/RetouchSession.h"
#include "editing_transform/TransformSessionState.h"
#include "editing_transform/LayerArrange.h"
#include "editing_transform/LayerDistances.h"
#include <QToolBar>
#include <QCheckBox>
#include "PaletteDialog.h"
#include "PropertyControls.h"
#include "RawImportDialog.h"
#include "ImportActions.h"
#include "EditPanelSession.h"
#include "ProjectSaveJob.h"
#include "ProjectToolState.h"
#include "CommandPalette.h"
#include "CommandRegistry.h"
#include "ViewportCompositeJob.h"
#include "ReduceNoiseJob.h"
#include "text/TextRaster.h"
#include <QStackedWidget>
#include <QPointer>
#include <QMainWindow>
#include <QAbstractNativeEventFilter>
#include <QTabWidget>
#include <QTreeWidget>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QSlider>
#include <QAction>
#include <QColor>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unordered_set>
#include <QJsonObject>
#include <QUuid>
class QMimeData;
class QTimer;
class QUrl;
class QInputMethodEvent;
class QDockWidget;
class QListWidget;
class QSpinBox;
class QToolButton;

namespace compositor {
namespace mcp {class Bridge;enum class Access;}
namespace ui {class SegmentedControl;class ImportQueue;class WorkspaceDropQueue;class LayerOpacityField;class PaletteSwatches;}
struct EditorProject {
    std::optional<Document> document;
    std::string active;
    std::vector<std::string> selected;
    bool maskSelected{};
    bool importing{},projectBusy{};
    bool proofColors{};
    ProjectToolState toolState;
    retouch::CloneAlignment cloneAlignment;
    bool cloneSampleAllLayers{};
    std::unordered_set<std::string> collapsedGroups;
    History history;
    CompositeCache composite;
    CompositeCache navigatorCache;
    ui::CropViewportCache cropViewportCache;
    std::shared_ptr<const graphics::GrowingBrushSnapshot> brushPreview;
    std::shared_ptr<const LayerRenderPreview> textPreview;
    std::shared_ptr<const LayerRenderPreview> retouchPreview;
    std::shared_ptr<const editing::GradientPreview> gradientPreview;
    std::optional<std::pair<std::string,Blend>> blendPreview;
    std::shared_ptr<const Document> effectPreview;
    std::shared_ptr<const Document> shapePreview;
    std::string brushLayerId;
    QString path;
    QString mcpId{QUuid::createUuid().toString(QUuid::WithoutBraces)};
    QString defaultTitle{"Untitled"};
    // The image the document was opened from and the format it was last exported in. Session only, never saved in a
    // project. Undo never empties a tab again, so both stay with the document.
    QString sourceImage,exportFormat;
    // Save activity is separate from projectBusy: edits remain allowed while the snapshot is written.
    QPointer<ui::ProjectSaveJob> saveJob;
    QString saveError;
    // Destination of the pending write; no other open project may save there until it completes.
    QString savePath;
    QStackedWidget* page{};
    QWidget* welcome{};
    NativeCanvas* canvas{};
};
class MainWindow final:public QMainWindow,private QAbstractNativeEventFilter {
public:
    // Runs on a worker thread; must not touch the window.
    using ReleaseFetcher=std::function<QByteArray(const std::function<bool()>& cancelled)>;
private:
    bool warp_,refreshing_{};
    bool managingProjectOpen_{},selectingProjectForOpen_{};
    // The tab images are headed to while a Photoshop file of the same import or drop opens.
    const QObject* importDestination_{};
    QTabWidget* tabs_{};
    QTreeWidget* layers_{};
    QDockWidget* gifTimeline_{};
    QListWidget* gifFrames_{};
    QSpinBox* gifDelay_{};
    QToolButton *gifPlay_{},*gifDuplicate_{},*gifDelete_{};
    QTimer* gifTimer_{};
    EditorProject* gifPlaybackProject_{};
    std::string gifPlaybackLayer_;
    std::string gifShownLayer_;
    std::vector<AnimationFrame> gifShownFrames_;
    QComboBox* blend_{};
    ui::TrackSlider* opacity_{};
    ui::LayerOpacityField* opacityPercent_{};
    QComboBox* target_{};
    std::array<QDoubleSpinBox*,5> geometry_{};
    std::array<QDoubleSpinBox*,5> barGeometry_{};
    // Shows the transform values in the dock and in the options bar, which repeats the same five fields.
    void showGeometry(const double (&values)[5]);
    void enableGeometry(bool enabled);
    QAction *undo_{},*redo_{};
    std::vector<std::unique_ptr<EditorProject>> projects_;
    EditorProject* activeProject_{};
    ui::ImportQueue* importQueue_{};
    ui::WorkspaceDropQueue* workspaceDrops_{};
    ui::CommandRegistry* commands_{};
    bool closingWindow_{};
    // Snapshot of the window placement and the chrome hidden by canvas-only full screen.
    struct CanvasOnlyState {
        bool maximized{};
        QRect normalGeometry;
        QPointer<QWidget> focus;
        std::vector<QPointer<QWidget>> restoreVisible;
        // Menu actions whose shortcuts the window holds while the hidden menu bar is out of view.
        std::vector<QPointer<QAction>> borrowedActions;
    };
    std::optional<CanvasOnlyState> canvasOnly_;
    int nextProjectNumber_{2};
    QColor foreground_{Qt::black};
    using Tool=ProjectTool;
    Tool tool_{Tool::Move};
    ProjectBrushMode brushMode_{ProjectBrushMode::Paint};
    QPointer<PaletteDialog> colorPicker_;
    ui::PaletteSwatches* paletteSwatches_{};
    QPointer<QWidget> maskPalettePopup_;
    QPointer<ui::CommandPalette> commandPalette_;
    EditorProject* paletteTarget_{};
    bool paletteWasMaskSelected_{};
    QPointer<ui::EditPanelSession> editPanel_;
    std::optional<QPoint> palettePosition_;
    bool samplingPalette_{},showSampleRing_{true};
    QColor sampleOriginal_;
    bool zoomDragging_{},zoomMoved_{};
    bool spaceHeld_{},spaceDragging_{};
    // An Alt+Space press kept from Qt, whose release Qt may then not report.
    bool altSpaceHeld_{};
    QPointF spacePress_;
    double zoomStart_{};
    QPointF zoomAnchor_;
    retouch::Settings cloneSettings_{}, blurSettings_{retouch::Mode::Liquify};
    retouch::Mode healingMode_{retouch::Mode::HealContentAware};
    std::unique_ptr<retouch::RetouchSession> retouch_;
    EditorProject* retouchOwner_{};
    std::optional<Layer> retouchOriginal_;
    retouch::Mode retouchMode_{};
    bool retouchMask_{};
    std::optional<Point> retouchAxisAnchor_;
    std::optional<bool> retouchAxisHorizontal_;
    std::array<QDoubleSpinBox*,3> retouchTip_{};
    std::array<ui::TrackSlider*,2> retouchSliders_{};
    ui::SegmentedControl *healingModes_{}, *blurModes_{};
    QToolBar* retouchBar_{};
    QCheckBox* cloneAligned_{};ui::SegmentedControl* cloneAllLayers_{};
    QColor background_{Qt::white};
    editing::GradientSettings gradientSettings_;
    editing::ShapeStyle shapeStyle_;
    std::optional<ShapeFillChoice> shapeFillChoice_;
    // The layer whose style shapeStyle_ last loaded, and the stored style it matched; the bar reloads when either changes (e.g. undo).
    std::string shapeStyleLayer_;
    editing::ShapeStyle shapeStyleSynced_;
    // Project whose open "Shape Style" history transaction collects spin-box steps until the field releases focus.
    EditorProject* shapeStyleOwner_{};
    std::optional<Layer> drawingOriginal_;
    EditorProject* gradientOwner_{};
    Point gradientStart_,gradientEnd_;
    int gradientHandle_{-1};
    bool gradientMask_{};
    TextContent textDefaults_{};
    QPointer<QWidget> textFontPopup_;
    QString textStylesFamily_;
    std::shared_ptr<const std::vector<text::FontFace>> textStylesCatalog_;
    struct TextSession {
        EditorProject* owner{};
        std::string layerId;
        std::string anchorLayerId;
        double originX{},originY{};
        // Origin when the session opened. Done without an edit compares against this,
        // so an automatic ink alignment does not replace the imported pixels.
        double homeOriginX{},homeOriginY{};
        TextContent style;
        int caret{},anchor{};
        struct Step { TextContent style; int caret{},anchor{}; };
        std::vector<Step> undo,redo;
        std::optional<TextContent> fontPreviewOriginal;
        std::optional<TextContent> layoutInput;
        std::string preedit;
        std::string toolbarFace,toolbarVariant;
        text::TextLayout layout;
    };
    std::optional<TextSession> textSession_;
    QPointer<QComboBox> textStyleBox_;
    bool textSelecting_{};
    bool textArming_{};
    Point textArmPoint_{};
    int textHandle_{-1};
    Transform textResizeStart_{};
    bool textResizeChanged_{};
    std::optional<editing::DragOutSize> textResizeDragSize_;
    std::optional<TextContent> textResizeBaseStyle_;
    std::optional<TextContent> colorBeforePicker_;
    std::string shapeDraftId_;
    editing::ShapeStyle shapeDraftStyle_;
    std::optional<editing::Rect> shapeDraftRect_;
    Point shapeDraftPoint_; // The dragged point of the shape draft, after snapping.
    // The shape draft once it has an extent to draw: a line needs one side, a box both.
    std::optional<editing::Rect> visibleShapeDraft() const;
    std::optional<editing::Rect> cropDraft_;
    QString cropRatioChoice_{"Free"};
    editing::LassoKind lassoKind_{editing::LassoKind::Freehand};
    int selectionModifyAmount_{5};
    std::optional<editing::CropDrag> cropDrag_;
    std::optional<editing::CropSnap> cropSnap_;
    bool ellipse_{},selectionAntialias_{true},movingSelection_{};
    editing::SelectionMode selectionMode_{editing::SelectionMode::Replace};
    std::optional<Selection> selectionBefore_;
    editing::SelectionGesture selectionGesture_;
    EditorProject* selectionOwner_{};
    QChronoTimer* selectionScrollTimer_{};
    std::optional<Point> selectionScrollPoint_;
    // Latest unsnapped document pointer of a selection drag, where a Space move starts from.
    Point selectionPointer_{};
    Qt::KeyboardModifiers selectionModifiers_{};
    // Bounds of the selection when a move began; the snapped move reads them each event.
    std::optional<editing::Rect> selectionMoveBox_;
    // The status bar's selection size is read on every hover; a committed selection never
    // changes in place, so its pointers and the canvas size identify the cached result.
    struct SelectionSizeCache {
        std::weak_ptr<const GrayRaster> coverage;
        std::weak_ptr<const editing::SelectionOutline> outline;
        int width{}, height{};
        std::optional<editing::SelectionStatusSize> size;
    } selectionSizeCache_;
    graphics::BrushSessionSettings brushSettings_;
    struct BrushTipDrag {QPointF start;double radius{},hardness{};bool hardnessShown{};};
    std::optional<BrushTipDrag> brushTipDrag_;
    std::optional<QPointF> brushPointer_;
    Qt::KeyboardModifiers brushPointerModifiers_{};
    std::array<QDoubleSpinBox*,3> brushTip_{};
    std::array<ui::TrackSlider*,2> brushSliders_{};
    std::optional<std::pair<int,qint64>> opacityDigit_;
    EditorProject* opacityOwner_{};
    std::optional<size_t> opacityPressUndoCount_;
    bool strokeMask_{},maskPaintWhite_{};
    std::optional<Point> lastBrushPoint_;
    std::string lastBrushLayer_;
    bool lastBrushMask_{};
    // Set only after a finished stroke opens its own history step.
    bool brushHistoryOpen_{};
    std::unique_ptr<graphics::GrowingBrushSession> stroke_;
    EditorProject* pointerOwner_{};
    std::shared_ptr<graphics::D3D11BrushCoverage> brushGpu_;
    struct BrushGpuState {
        std::mutex mutex;
        std::shared_ptr<graphics::D3D11BrushCoverage> gpu;
        bool started{},failed{},failureNotified{};
        std::string error;
    };
    std::shared_ptr<BrushGpuState> brushGpuState_=std::make_shared<BrushGpuState>();
    void prepareBrushGpu();
    void ensureBrushGpu();
    graphics::CloneCursorPreview cloneCursorPreview_;
    bool cloneCrosshairShown_{};
    Point press_;
    std::optional<Transform> moving_;
    std::optional<editing_transform::Drag> transformDrag_;
    std::optional<Point> transformPointer_; // The pointer of the latest transform drag update, for the resize size label.
    std::unique_ptr<editing_transform::TransformSessionState> transformSession_;
    ui::ViewportCompositeJob* viewportComposite_{};
    ui::MovePreviewJob* movePreviewJob_{};
    ui::ReduceNoiseJob* reduceNoiseJob_{};
    uint64_t previewGesture_{1};
    bool previewSealed_{};
    Transform previewDraft_{};
    std::string previewLayerId_;
    EditorProject* transformOwner_{};
    bool autoSelectLayers_{true},transformControls_{true};
    bool showDistances_{};
    // The pointer over the current canvas, in view coordinates, and the modifiers held, for Ctrl-hover distances.
    std::optional<QPointF> distanceHover_;
    Qt::KeyboardModifiers distanceModifiers_;
    std::optional<Document> transformBefore_;
    std::vector<std::string> transformIds_;
    bool lockRatio_{true};
    editing::SnapPolicy snapPolicy_;
    QPointF panOrigin_;
    EditorProject* current();
    Layer* active();
    bool canEditLayers();
    bool canEditAppearance();
    void captureToolState(EditorProject&)const;
    void restoreToolState(const EditorProject&);
    void initializeProject(EditorProject&);
    EditorProject* dropDestinationAt(QPoint,std::optional<Point>&);
    bool canReceiveLayerDrop(const QMimeData*,QPoint,Qt::KeyboardModifiers);
    bool receiveLayerDrop(const QMimeData*,QPoint,Qt::KeyboardModifiers,const layers::Placement* listPlacement=nullptr);
    bool canAcceptIncomingLayer(const QMimeData*) ;
    void activateHoveredProject(const QMimeData*,QPoint);
    void switchProject();
    bool canSwitchProjects();
    ui::CommandState commandState(EditorProject* owner=nullptr);
    void initializeCommands();
    void openCommandPalette();
    void openShortcutEditor();
    void openMcpControl();
    mcp::Access askMcpConsent();
    QJsonObject performMcp(const QString& action,const QJsonObject& arguments);
    QJsonObject mcpProjectSummary(EditorProject&);
    EditorProject& mcpTargetProject(const QJsonObject& arguments,bool editing);
    mcp::Bridge* mcpBridge_{};
    void bindCommand(QAction*,const QString& menu,const QString& label,std::function<void()>);
    ui::ImportQueue* ensureImportQueue();
    ui::WorkspaceDropQueue* ensureWorkspaceDropQueue();
    void queueImageImports(const QStringList&,EditorProject*,std::optional<Point>,const ui::RawSettings&,const ui::PreparedImages& = {},ui::PreparedPdfs = {});
    enum class PhotoshopResult { Imported, Cancelled, Failed };
    PhotoshopResult importPhotoshop(const QString& path,CmykProfilePtr fallback={});
    bool reviewCmykImports(const QStringList&,ui::RawSettings&);
    void setupCmykActions(QMenu*);
    QString chooseNativeCmykProfilePath();
    void chooseCmykProfile();
    void refreshCmykActions();
    void refresh(bool render=true,bool rebuildLayers=true);
    void refreshHistoryChrome(EditorProject* project);
    void setupGifTimeline();
    void refreshGifTimeline();
    void stopGifPlayback();
    void selectGifFrame(size_t index);
    void edit(const char* name,const std::function<void(Document&)>& operation,bool rebuildLayers=true,bool restoresSelection=false);
    QAction* action(QMenu*,const QString&,const QKeySequence&,std::function<void()>);
    void newDialog();
    void checkForUpdates();
    void runReleaseCheck(bool manual);
    void finishReleaseCheck(const QByteArray& response,const QString& error);
    void showUpdateNotice(const QString& version,const QString& running,const QString& pageUrl);
    ReleaseFetcher releaseFetcher_;
    std::function<void(const QUrl&)> urlOpener_;
    QTimer* releaseTimer_{};
    bool releaseCheckRunning_{},releaseCheckManual_{};
    std::vector<std::function<void(const QString&)>> releaseReports_;
    void importImage();
    void focusStackImages();
    void importWelcomeImage();
    void exportImage();
    // Each selected layer as its own PNG trimmed to its pixels; a layer with nothing visible is reported, not written.
    void exportLayers();
    void openProjectDialog();
    void setupRecentProjectsMenu(QMenu* file);
    void noteRecentProject(const QString& path);
    bool loadProjectDirectory(const QString&);
    bool saveProject(bool saveAs=false);
    void startProjectSave(EditorProject&,const QString& path);
    // Blocks the close flow until the project's pending write finishes. Returns false if that write failed.
    bool waitForProjectSave(EditorProject&);
    std::function<void()> projectSaveBeforeWrite_;
    bool closeProject(int);
    void pointerBegin(QPointF,Qt::KeyboardModifiers,int clickCount=1,std::optional<double> pressure={});
    void pointerUpdate(QPointF,Qt::KeyboardModifiers,double pressure=1,const std::vector<QPointF>& passed={});
    void pointerEnd(QPointF,Qt::KeyboardModifiers,double pressure=1);
    void pointerCancel();
    void interruptPointer();
    void selectTool(Tool);
    std::optional<double> cropRatio();
    void changeCropRatio();
    void cancelShape();
    QColor nextShapeFill();
    void refreshShapePreview();
    void refreshShapeControls();
    void applyShapeStyleToSelection(std::optional<bool> smoothing={},std::optional<QColor> fill={});
    void finishShapeStyleEdit();
    void cancelCrop();
    void refreshCropControls();
    void resizeSelection(bool expand,double amount);
    void featherSelectionBy(double radius);
    bool handleEditingKey(QKeyEvent*);
    bool beginTemporaryHand(Point);
    bool updateTemporaryHand(Point,bool finish);
    void cancelTemporaryHand();
    void releaseCanvasCursor();
    void setupBrushControls();
    void openPalette(bool background=false);
    void setupPaletteControls(QWidget*);
    void refreshPaletteControls();
    void refreshZoomControl();
    void setupStatusInfo();
    void refreshStatusInfo();
    bool wandRunning_{};
    QString toolHint() const;
    void swapPalette();
    void resetPalette();
    bool beginPalette(Point,Qt::KeyboardModifiers);
    bool updatePalette(Point,bool finish);
    void refreshBrushControls();
    bool pencilTool() const{return (tool_==Tool::Brush||tool_==Tool::Eraser)&&!brushSettings_.antialiased;}
    void updateBrushPointer(QPointF,Qt::KeyboardModifiers);
    void clearBrushPointer();
    void refreshBrushPointer();
    bool beginBrushTip(QPointF,Qt::KeyboardModifiers);
    bool updateBrushTip(QPointF,Qt::KeyboardModifiers,bool finish);
    void cancelBrushTip();
    bool canvasNavigationAllowed();
    void finishOpacityEdit();
    void withdrawOpacityPress();
    QDockWidget* setupLayersDock();
    void setupLayerFooter();
    void refreshLayerFooterTooltips();
    QWidget* createLayerOpacityControl();
    void refreshOpacityPercent();
    void detachOpacityPercent();
    void restoreHistorySnapshot(Snapshot);
    void previewBlendMode(std::optional<Blend>);
    void setLayerBlendMode(Blend);
    void editTransformGeometry(int,double);
    void changeTransformDraft(const std::function<void(Transform&)>&);
    Point transformScalePixelSize();
    void setupRetouchActions();
    void refreshRetouchControls();
    bool beginRetouch(Point,Qt::KeyboardModifiers);
    bool updateRetouch(Point,Qt::KeyboardModifiers,bool showPreview=true);
    bool endRetouch(Point,Qt::KeyboardModifiers);
    void cancelRetouch();
    void publishRetouch(bool finish);
    Point constrainRetouch(Point,Qt::KeyboardModifiers);
    bool beginBrush(Point,Qt::KeyboardModifiers,std::optional<double> pressure);
    static void applyRememberedBrushPressure(graphics::BrushSessionSettings&);
    bool updateBrush(Point,bool finish,double pressure=1,const std::vector<QPointF>& passed={});
    void publishBrush(std::shared_ptr<const graphics::GrowingBrushSnapshot>,bool finish=false);
    CompositeViewport brushViewport(EditorProject&,double,double,double,double,double);
    ui::ViewportCompositeJob::Request viewportSnapshot(EditorProject&,NativeCanvas::ViewportBounds);
    // Starts the Reduce Noise work an interactive render of this document is missing.
    void requestReduceNoise(EditorProject&,const Document&);
    void applyReduceNoise(const void* owner,ui::ReduceNoiseJob::State,const QString& error);
    CompositeViewport navigatorComposite(EditorProject&,int maxEdge);
    void setupAdjustmentActions();
    ui::EditPanelHost makeEditPanelHost(EditorProject&,const Document&,std::string action);
    std::shared_ptr<const Document> editPanelPreview(EditorProject&)const;
    void populateEditPanelCommandState(ui::CommandState&,EditorProject*) const;
    bool beginEditPanelPointer(Point,Qt::KeyboardModifiers);
    bool updateEditPanelPointer(Point,Qt::KeyboardModifiers,bool finish);
    void cancelEditPanel();
    void adjust(const QString& kind,bool live,bool existing=false);
    void removeBackground();
    void runFilter(int,bool repeating=false);
    void repeatLastFilter();
    bool canRunFilterKind(EditorProject&,filters::Kind);
    static QString filterKindDisplayName(filters::Kind);
    QPointer<QAction> lastFilterAction_;
    void setupSelectionActions();
    void runWand(Point,Qt::KeyboardModifiers,std::optional<editing::SelectionMode> modeOverride={});
    int wandTolerance_{32},wandSampleRadius_{};
    bool wandObjectMode_{};
    bool wandContiguous_{true},wandAllLayers_{};
    bool beginSelection(Point,Qt::KeyboardModifiers,int clickCount=1);
    bool updateSelection(Point,Qt::KeyboardModifiers,bool finish);
    void finishPolygon();
    void finishSelectionGesture();
    void cancelSelectionGesture();
    void refreshSelectionGesture();
    void hoverSelection(QPointF,Qt::KeyboardModifiers);
    void selectionModifiersChanged(Qt::KeyboardModifiers);
    void updateSelectionAutoscroll(Point);
    void stopSelectionAutoscroll();
    void stepSelectionAutoscroll();
    bool eventFilter(QObject*,QEvent*) override;
    bool nativeEventFilter(const QByteArray&,void*,qintptr*) override;
    void copySelection(bool merged,bool cut=false,bool viaLayer=false);
    void addPixelLayer(std::shared_ptr<const Raster>,Point,const char*,bool besideFolder=false);
    void pasteSelection(bool inPlace=false);
    void copyLayers();
    void pasteCopiedLayers(bool inPlace);
    bool holdsCopiedLayers() const;
    std::optional<QSize> copiedLayersSize() const;
    void releaseReplacedLayers();
    static QMimeData* imageClipboardData(const Raster&);
    std::optional<layers::LayerClip> layerClip_;
    QByteArray layerClipToken_;
    void pixelEdit(int operation);
    void setupLayerActions();
    void newBlankLayer();
    void finishVisibilitySwipe();
    void refreshLayerVisibility(EditorProject& project, const Layer& layer);
    EditorProject* visibilityOwner_{};
    void refreshLayerPanel();
    void maskCommand(int);
    void selectLayerTarget(const std::string&,bool);
    void loadLayerSelection(const std::string&,bool,Qt::KeyboardModifiers);
    layers::SelectionState layerSelection() const;
    void applyLayerEdit(layers::EditResult);
    void mergeLayers();
    void layerCommand(int);
    void convertLayerDepth(layers::BitDepth);
    void editLayerEffect(int);
    void setupTransformActions();
    // View > Layout Grid, Grid Settings, and Snap To. LayoutGridActions.cpp owns these controls.
    void setupLayoutGridActions(QMenu* view);
    void setupDistanceActions(QMenu* view);
    void showMovingDistances();
    void hoverDistances(std::optional<QPointF> viewPoint,Qt::KeyboardModifiers);
    void refreshHoverDistances();
    std::vector<editing_transform::DistanceLine> hoverDistanceLines(const NativeCanvas&);
    void refreshSnapControls();
    void setSnapPolicy(const editing::SnapPolicy& value);
    void showGridSettings();
    // The Snap To choices, without the guides and layout grid the canvas is not showing.
    editing::SnapPolicy visibleSnapPolicy();
    // Active snap lines for the current document, or nullopt when Snap is off. Excluded layers are moving layers.
    std::optional<editing::SnapLines> snapLines(const Document& document,std::span<const std::string> excluded={});
    // Snaps a gesture point and shows guide feedback. Ctrl suppresses snapping, matching transform moves.
    Point snapGesturePoint(Point point,Qt::KeyboardModifiers modifiers,std::span<const std::string> excluded={});
    bool startTransformSession(bool persistent,bool distort=false);
    bool applyTransformSession();
    void cancelTransformSession();
    void publishTransformSession(bool finish);
    void invalidateViewportComposite();
    void beginPreviewGesture(NativeCanvas* canvas=nullptr);
    void scheduleViewportComposite(EditorProject&);
    void applyViewportComposite(ui::ViewportCompositeJob::Result result);
    void applyMovePreview(ui::MovePreviewJob::Result result);
    void updateTransformActions();
    bool canArrangeLayers(bool distribute);
    void arrangeLayers(editing_transform::Arrange);
    std::optional<Transform> selectedTransform();
    bool beginTransform(Point,Qt::KeyboardModifiers);
    void updateTransform(Point,Qt::KeyboardModifiers,bool finish);
    void setupDrawingActions();
    void setupTypeControls();
    void refreshTypeControls();
    void beginTextPointer(Point,Qt::KeyboardModifiers,int clickCount);
    void updateTextPointer(Point,bool finish);
    void beginText(Point,bool forceNew=false,bool extend=false,int clickCount=1);
    void beginParagraph(Point,Point);
    bool editTextAt(Point,int clickCount);
    void updateTextCaret(Point);
    int hitTextHandle(Point);
    void resizeTextBox(Point);
    void showTextPointer();
    void focusTextCanvas();
    bool finishText();
    void cancelText();
    bool handleTextKey(QKeyEvent*);
    void handleTextInput(QInputMethodEvent*);
    bool publishTextEdit();
    void endTextFontPreview();
    void setTextFontFace(const text::FontFace&,bool preview);
    void setTextStyle(const std::string&,bool preview);
    void applyTextSize(double);
    void applyTextColor(double,double,double);
    void previewTextColor(double,double,double);
    void applyTextAlignment(TextAlignment);
    void applyTextTracking(double);
    void applyTextLeading(double);
    bool undoTextTyping(bool redo);
    void beginGradient(Point);
    void updateGradient(Point,Qt::KeyboardModifiers,bool);
    void refreshGradient();
    void applyGradient();
    void cancelGradient();
    void documentSizeDialog(bool imageSize);
    bool beginDrawing(Point,Qt::KeyboardModifiers);
    bool updateDrawing(Point,Qt::KeyboardModifiers,bool finish);
    void applyCrop();
    void setCanvasOnly(bool enabled);
protected:
    void closeEvent(QCloseEvent*)override;
    void keyPressEvent(QKeyEvent*)override;
    void keyReleaseEvent(QKeyEvent*)override;
    void changeEvent(QEvent*)override;
    void dragEnterEvent(QDragEnterEvent*)override;
    void dragMoveEvent(QDragMoveEvent*)override;
    void dropEvent(QDropEvent*)override;
    void acceptWorkspaceDrag(QDropEvent*,QPoint where);
public:
    static QString userDownloadsDirectory();
    void importSelectedImages(const QStringList&,QObject* destination=nullptr);
    // Focus-stacks the files into a new layer of the current document or a new document.
    void focusStackSelectedImages(const QStringList&);
    explicit MainWindow(bool warp=false);
    ~MainWindow()override;
    EditorProject& addEmptyProject(bool reuseEmpty=true);
    EditorProject& addProject(Document d,QString title="Untitled",bool reuseEmpty=true);
    void addFeasibilityDocument();
    bool startMcpBridge(const QString& pipeName);
    QByteArray handleMcpRequest(const QByteArray& line);
    void openPath(const QString&);
    void receiveDropPaths(const QStringList&,NativeCanvas* destination=nullptr,std::optional<Point> point={});
    bool openProjectPaths(const QStringList&);
    NativeCanvas* canvas(){auto*p=current();return p?p->canvas:nullptr;}
    QString brushAdapterName()const{return brushGpu_?QString::fromStdString(brushGpu_->adapterName()):QString{};}
    void exerciseNativeUi(const QString& evidenceDirectory);
    // Wait for startup imports and dialogs, then present the installed release if due.
    void startWhatsNew(std::function<void()> finished={});
    void showWhatsNew();
    // Test seam: holds the next background save on the worker before it writes.
    void setProjectSaveBeforeWriteForTesting(std::function<void()> hook){projectSaveBeforeWrite_=std::move(hook);}
    // Daily stable-release check: first after initialDelayMs, then re-evaluated every intervalMs.
    void startAutomaticUpdateChecks(int initialDelayMs=10000,int intervalMs=60*60*1000);
    // Manual check from Help > Check for Updates; ignores the 24 h spacing and skipped version.
    void checkForRelease(std::function<void(const QString&)> report);
    void setReleaseFetcherForTesting(ReleaseFetcher fetcher){releaseFetcher_=std::move(fetcher);}
    void setUrlOpenerForTesting(std::function<void(const QUrl&)> opener){urlOpener_=std::move(opener);}
};
}
