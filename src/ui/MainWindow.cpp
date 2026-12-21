#include "MainWindow.h"
#include "AboutDialog.h"
#include "ToolFlyoutButton.h"
#include "NumberScrub.h"
#include "LastFilterJob.h"
#include "render/ReduceNoiseFrames.h"
#include "LayerPanel.h"
#include "SegmentedControl.h"
#include "ToolbarControls.h"
#include "PreviewComboBox.h"
#include "PropertyControls.h"
#include "ProjectChrome.h"
#include "EditorIcons.h"
#include "VisualStyle.h"
#include "WrappingToolOptions.h"
#include "LayerPanelTokens.h"
#include "PaletteSwatches.h"
#include <QSettings>
#include <QToolButton>
#include <QStyle>
#include <QLineEdit>
#include <QLabel>
#include <QHBoxLayout>
#include <QShortcut>
#include <QSizePolicy>
#include <QApplication>
#include <QMenuBar>
#include <QStatusBar>
#include <QDockWidget>
#include <QToolBar>
#include <QFormLayout>
#include <QGridLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <cmath>
#include <QColorDialog>
#include <QClipboard>
#include <QImageReader>
#include <QImageWriter>
#include <QSaveFile>
#include <QCloseEvent>
#include <QSignalBlocker>
#include <QScreen>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace compositor {
namespace {
class ResponsiveToolRail final : public QScrollArea {
public:
    explicit ResponsiveToolRail(QToolBar* bar) : QScrollArea(bar), bar_(bar), contents_(new QWidget), grid_(new QGridLayout(contents_)) {
        setObjectName("responsiveToolRail");
        viewport()->setObjectName("toolRailViewport");
        contents_->setObjectName("toolRailContents");
        setStyleSheet("QScrollArea#responsiveToolRail, QWidget#toolRailViewport, QWidget#toolRailContents { background: transparent; border: 0; }");
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(false);
        setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMinimumSize(0, 0);
        grid_->setContentsMargins(0, 0, 0, 0);
        grid_->setHorizontalSpacing(2);
        grid_->setVerticalSpacing(2);
        grid_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
        setWidget(contents_);
    }
    void addTool(QToolButton* button) { buttons_.push_back(button); }
    void setPalette(QWidget* palette) { palette_ = palette; updateLayout(); }
protected:
    void resizeEvent(QResizeEvent* event) override { QScrollArea::resizeEvent(event); updateLayout(); }
    bool event(QEvent* event) override {
        const bool result = QScrollArea::event(event);
        if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange ||
            event->type() == QEvent::ScreenChangeInternal || event->type() == QEvent::Show)
            QTimer::singleShot(0, this, [this] { updateLayout(); });
        return result;
    }
private:
    void updateLayout() {
        if (!palette_ || buttons_.empty() || viewport()->height() <= 0) return;
        const int spacing = grid_->verticalSpacing();
        const auto effectiveSize = [](QWidget* widget) {
            return widget->sizeHint().expandedTo(widget->minimumSize()).boundedTo(widget->maximumSize());
        };
        int oneColumnHeight = effectiveSize(palette_).height() + int(buttons_.size()) * spacing;
        for (auto* button : buttons_) oneColumnHeight += effectiveSize(button).height();
        auto apply=[&](int columns){
            if (columns != columns_) {
                columns_ = columns;
                for (size_t index = 0; index < buttons_.size(); ++index)
                    grid_->addWidget(buttons_[index], int(index) / columns, int(index) % columns, Qt::AlignHCenter);
                grid_->addWidget(palette_, (int(buttons_.size()) + columns - 1) / columns, 0, 1, columns, Qt::AlignHCenter);
            }
            grid_->invalidate();
            const QSize required = grid_->minimumSize();
            const int contentWidth = qMax(columns == 1 ? 40 : 74, required.width());
            contents_->setFixedSize(contentWidth, required.height());
            // Include the styled toolbar layout margins, not just its CSS padding.
            const auto margins = bar_->layout()->contentsMargins();
            const int scrollbarWidth = required.height() > viewport()->height()
                ? verticalScrollBar()->sizeHint().width() : 0;
            const int railWidth = contentWidth + margins.left() + margins.right()
                + 2 * frameWidth() + scrollbarWidth;
            if (bar_->width() != railWidth) bar_->setFixedWidth(railWidth);
        };
        apply(viewport()->height() > oneColumnHeight ? 1 : 2);
        if (columns_ == 1 && contents_->height() > viewport()->height()) apply(2);
    }
    QToolBar* bar_;
    QWidget* contents_;
    QGridLayout* grid_;
    std::vector<QToolButton*> buttons_;
    QWidget* palette_{};
    int columns_{};
};
}
static QImage imageOf(const Raster&r){auto bytes=r.rgba();return QImage(bytes.data(),r.width,r.height,r.width*4,QImage::Format_RGBA8888_Premultiplied).copy();}
EditorProject* MainWindow::current(){int i=tabs_->currentIndex();return i<0||i>=int(projects_.size())?nullptr:projects_[i].get();}
Layer* MainWindow::active(){auto*p=current();if(!p||!p->document)return nullptr;for(auto&l:p->document->layers)if(l.id==p->active)return &l;return nullptr;}
bool MainWindow::canEditLayers(){const auto state=commandState();return !state.modalDialog&&ui::canEditLayers(state)&&shapeDraftId_.empty();}
bool MainWindow::canEditAppearance(){return canEditLayers()&&active()&&!active()->group&&current()->selected.size()==1;}
QAction* MainWindow::action(QMenu* menu,const QString& name,const QKeySequence& key,std::function<void()> invoke){
    auto* item=menu->addAction(name);if(!key.isEmpty())item->setShortcut(key);
    bindCommand(item,menu->title(),name,std::move(invoke));return item;
}
MainWindow::MainWindow(bool warp):warp_(warp){movePreviewJob_=new ui::MovePreviewJob([this](ui::MovePreviewJob::Result result){applyMovePreview(std::move(result));},this);reduceNoiseJob_=new ui::ReduceNoiseJob([this](const void* owner,ui::ReduceNoiseJob::State state,const QString& error){applyReduceNoise(owner,state,error);},this);viewportComposite_=new ui::ViewportCompositeJob([this](ui::ViewportCompositeJob::Result result){applyViewportComposite(std::move(result));},this);ui::installVisualStyle();setWindowTitle("Compositor");resize(1280,820);setAcceptDrops(true);tabs_=new QTabWidget;tabs_->setTabsClosable(true);tabs_->setDocumentMode(true);setCentralWidget(tabs_);tabs_->setMovable(true);tabs_->tabBar()->setAcceptDrops(true);connect(tabs_,&QTabWidget::currentChanged,this,[this]{switchProject();});connect(tabs_,&QTabWidget::tabCloseRequested,this,[this](int i){closeProject(i);});
initializeCommands();
auto*file=menuBar()->addMenu("&File");action(file,"&New Canvas…",QKeySequence::New,[this]{newDialog();});action(file,"&Import Image…",{},[this]{importImage();});action(file,"&Focus Stack Images…",{},[this]{focusStackImages();});action(file,"&Export Image…",QKeySequence("Ctrl+Shift+E"),[this]{exportImage();});file->addSeparator();action(file,"Close Project",QKeySequence::Close,[this]{closeProject(tabs_->currentIndex());});action(file,"Exit",QKeySequence("Alt+F4"),[this]{close();});
action(file,"&Open Project…",QKeySequence::Open,[this]{openProjectDialog();});setupRecentProjectsMenu(file);action(file,"&Save Project",QKeySequence::Save,[this]{saveProject();});action(file,"Save Project &As…",QKeySequence::SaveAs,[this]{saveProject(true);});
auto*editMenu=menuBar()->addMenu("&Edit");undo_=action(editMenu,"Undo",QKeySequence::Undo,[this]{if(textSession_){undoTextTyping(false);return;}if(drawingOriginal_){cancelGradient();return;}if(auto*p=current())if(auto s=p->history.undo()){restoreHistorySnapshot(std::move(*s));}});redo_=action(editMenu,"Redo",QKeySequence::Redo,[this]{if(textSession_){undoTextTyping(true);return;}if(auto*p=current())if(auto s=p->history.redo()){restoreHistorySnapshot(std::move(*s));}});
auto*layerMenu=menuBar()->addMenu("&Layer");action(layerMenu,"New Layer",QKeySequence("Ctrl+Shift+N"),[this]{newBlankLayer();});action(layerMenu,"Duplicate Layer",QKeySequence("Ctrl+Shift+J"),[this]{layerCommand(3);});action(layerMenu,"Rename Layer…",{},[this]{auto*l=active();if(!l)return;bool ok;auto name=QInputDialog::getText(this,"Rename Layer","Name",QLineEdit::Normal,QString::fromStdString(l->name),&ok).trimmed();if(ok&&!name.isEmpty())edit("Rename Layer",[&](Document&){active()->name=name.toStdString();});});action(layerMenu,"Delete Layer",{},[this]{layerCommand(6);});action(layerMenu,"Raise Layer",QKeySequence("Ctrl+]"),[this]{layerCommand(4);});action(layerMenu,"Lower Layer",QKeySequence("Ctrl+["),[this]{layerCommand(5);});
auto*imageMenu=menuBar()->addMenu("&Image");action(imageMenu,"Fill…",{},[this]{pixelEdit(0);});action(imageMenu,"Invert",QKeySequence("Ctrl+I"),[this]{pixelEdit(2);});action(imageMenu,"Trim",{},[this]{edit("Trim",[](Document&d){d=editing::trimDocument(d);});});action(imageMenu,"Rotate 90° Clockwise",{},[this]{edit("Rotate 90° Clockwise",[](Document&d){d=editing::rotateCanvas(d,true);});if(canvas())canvas()->fit();});action(imageMenu,"Rotate 90° Counterclockwise",{},[this]{edit("Rotate 90° Counterclockwise",[](Document&d){d=editing::rotateCanvas(d,false);});if(canvas())canvas()->fit();});
auto*view=menuBar()->addMenu("&View");action(view,"Fit Canvas",QKeySequence("Ctrl+0"),[this]{if(canvas())canvas()->fit();});action(view,"Actual Pixels",QKeySequence("Ctrl+1"),[this]{if(canvas())canvas()->zoomAt(1,canvas()->contentRect().center());});auto*grid=action(view,"Pixel Grid",{},[this]{if(canvas()){canvas()->showPixelGrid=!canvas()->showPixelGrid;canvas()->update();}});grid->setCheckable(true);auto*rulersAction=action(view,"Rulers",QKeySequence("Ctrl+R"),[this]{if(auto* item=findChild<QAction*>("viewRulers"))if(canvas())canvas()->setRulersVisible(item->isChecked());});rulersAction->setObjectName("viewRulers");rulersAction->setCheckable(true);rulersAction->setChecked(false);auto*guidesAction=action(view,"Guides",{},[this]{auto*p=current();if(!p||!p->document||!canvas())return;auto* guidesItem=findChild<QAction*>("viewGuides");const bool show=guidesItem&&guidesItem->isChecked();canvas()->showGuides=show;if(show)canvas()->revealGuides();refreshSnapControls();if(show&&p->document->guides.empty())edit("Add Guide",[p](Document&d){d.guides.push_back({newId(),true,d.height/2.});});canvas()->guides.clear();if(canvas()->showGuides&&p->document)for(const auto&guide:p->document->guides)canvas()->guides.push_back({guide.horizontal,guide.position});canvas()->update();});guidesAction->setObjectName("viewGuides");guidesAction->setCheckable(true);setupDistanceActions(view);auto*extrasAction=action(view,"Show Extras",QKeySequence("Ctrl+H"),[this]{if(auto*surface=canvas()){surface->setExtrasShown(!surface->extrasShown());refreshSnapControls();}});extrasAction->setObjectName("viewShowExtras");extrasAction->setCheckable(true);setupLayoutGridActions(view);setupCmykActions(view);auto*canvasOnly=action(view,"Canvas-Only Full Screen",QKeySequence("F11"),[this]{setCanvasOnly(!canvasOnly_.has_value());});canvasOnly->setObjectName("viewCanvasOnly");canvasOnly->setCheckable(true);addAction(canvasOnly);auto*help=menuBar()->addMenu("&Help");action(help,"Command Palette…",QKeySequence("Ctrl+Shift+P"),[this]{openCommandPalette();});action(help,"Keyboard Shortcuts…",{},[this]{openShortcutEditor();});action(help,"MCP Control…",{},[this]{openMcpControl();});action(help,"What's New",{},[this]{showWhatsNew();});action(help,"Check for Updates…",{},[this]{checkForUpdates();});action(help,"About Compositor",{},[this]{connect(ui::openAboutDialog(this),&QDialog::finished,this,[this]{commands_->refresh();});});
auto* tools = addToolBar("Tools");
tools->setObjectName("tools");
tools->setMovable(false);
tools->setFloatable(false);
tools->setFixedWidth(56);
tools->setIconSize({22,22});
tools->setToolButtonStyle(Qt::ToolButtonIconOnly);
tools->setStyleSheet(R"(
    QToolBar#tools { background: #1f1f1f; border: 0; border-right: 1px solid #363636; padding: 8px 7px; spacing: 2px; }
    QToolBar#tools QToolButton[editorToolButton="true"] {
        background: transparent; border: 1px solid transparent; border-radius: 7px; padding: 0;
        min-width: 36px; max-width: 36px; min-height: 36px; max-height: 36px;
    }
    QToolBar#tools QToolButton[editorToolButton="true"]:hover { background: rgba(128,128,128,32); }
    QToolBar#tools QToolButton[editorToolButton="true"]:checked {
        background: rgba(128,128,128,55); border: 1px solid rgba(128,128,128,80);
    }
    QToolBar#tools QToolButton[editorToolButton="true"]:focus { border: 1px solid palette(highlight); }
)");
addToolBar(Qt::LeftToolBarArea,tools);
auto* rail = new ResponsiveToolRail(tools);
tools->addWidget(rail);
struct ToolEntry { const char* label; Tool tool; ui::EditorIcon icon; };
const ToolEntry entries[]{
    {"Move (V)",Tool::Move,ui::EditorIcon::Move},
    {"Marquee (M)",Tool::Marquee,ui::EditorIcon::Marquee},
    {"Lasso (L)",Tool::Lasso,ui::EditorIcon::Lasso},
    {"Polygon",Tool::Polygon,ui::EditorIcon::Polygon},
    {"Wand (W)",Tool::Wand,ui::EditorIcon::Wand},
    {"Crop (C)",Tool::Crop,ui::EditorIcon::Crop},
    {"Brush (B)",Tool::Brush,ui::EditorIcon::Brush},
    {"Eraser (E)",Tool::Eraser,ui::EditorIcon::Eraser},
    {"Heal (J)",Tool::SpotHealing,ui::EditorIcon::Heal},
    {"Clone (S)",Tool::CloneStamp,ui::EditorIcon::Clone},
    {"Retouch (R)",Tool::Blur,ui::EditorIcon::Retouch},
    {"Gradient (G)",Tool::Gradient,ui::EditorIcon::Gradient},
    {"Shape (U)",Tool::Shape,ui::EditorIcon::Shape},
    {"Type (T)",Tool::Text,ui::EditorIcon::Type},
    {"Eyedropper (I)",Tool::Eyedropper,ui::EditorIcon::Eyedropper},
    {"Hand (H)",Tool::Hand,ui::EditorIcon::Hand},
    {"Zoom (Z)",Tool::Zoom,ui::EditorIcon::Zoom}
};
for (const auto& entry : entries) {
    const bool alternate = entry.tool==Tool::Polygon || entry.tool==Tool::Eraser;
    auto* a = new QAction(ui::editorIcon(entry.icon),entry.label,tools);
    addAction(a);
    a->setCheckable(true);
    a->setToolTip(entry.label);
    a->setProperty("editorTool",int(entry.tool));
    bindCommand(a,"Tools",entry.label,[this,t=entry.tool]{selectTool(t==Tool::Brush&&brushMode_==ProjectBrushMode::Erase?Tool::Eraser:t);});
    if(entry.tool==Tool::Brush)commands_->releaseShortcut(a);
    if(!alternate) {
        auto* button = new ui::ToolFlyoutButton;
        // Pressing and holding Marquee, Lasso, Wand or Brush offers the other kind through the same choice the options bar makes.
        const auto choose=[this](const char* control,int index){if(auto* choice=ui::findSegmentedControl(this,control))choice->choose(index);};
        if(entry.tool==Tool::Marquee)button->setFlyout([this]{return ui::ToolFlyoutButton::Entry{ui::editorIcon(ellipse_?ui::EditorIcon::Marquee:ui::EditorIcon::EllipseMarquee),ellipse_?"Rectangular Marquee":"Ellipse Marquee"};},[this,choose]{choose("marqueeShape",ellipse_?0:1);});
        if(entry.tool==Tool::Lasso)button->setFlyout([this]{const bool polygonal=lassoKind_==editing::LassoKind::Polygonal;return ui::ToolFlyoutButton::Entry{ui::editorIcon(polygonal?ui::EditorIcon::Lasso:ui::EditorIcon::Polygon),polygonal?"Freehand Lasso":"Polygonal Lasso"};},[this,choose]{choose("lassoKind",lassoKind_==editing::LassoKind::Polygonal?0:1);});
        if(entry.tool==Tool::Wand)button->setFlyout([this]{return ui::ToolFlyoutButton::Entry{ui::editorIcon(wandObjectMode_?ui::EditorIcon::Wand:ui::EditorIcon::Object),wandObjectMode_?"Magic Wand":"Object Selection"};},[this,choose]{choose("wandKind",wandObjectMode_?0:1);selectTool(Tool::Wand);});
        if(entry.tool==Tool::Brush)button->setFlyout([this]{const bool erasing=brushMode_==ProjectBrushMode::Erase;return ui::ToolFlyoutButton::Entry{ui::editorIcon(erasing?ui::EditorIcon::Brush:ui::EditorIcon::Eraser),erasing?"Brush":"Eraser"};},[this,choose]{choose("brushMode",brushMode_==ProjectBrushMode::Erase?0:1);});
        // Shape offers the two kinds it is not drawing, through the same choice as the Shape bar; the tool is selected first so the bar's choice applies to it.
        if(entry.tool==Tool::Shape)button->setFlyouts([this]{
            std::vector<ui::ToolFlyoutButton::Entry> offered;
            const struct{editing::ShapeKind kind;ui::EditorIcon icon;const char* text;}kinds[]{{editing::ShapeKind::Rectangle,ui::EditorIcon::Rectangle,"Rectangle"},{editing::ShapeKind::Ellipse,ui::EditorIcon::Ellipse,"Ellipse"},{editing::ShapeKind::Line,ui::EditorIcon::Line,"Line"}};
            for(const auto& kind:kinds)if(kind.kind!=shapeStyle_.kind)offered.push_back({ui::editorIcon(kind.icon),kind.text,[this,index=int(kind.kind)]{selectTool(Tool::Shape);if(auto* choice=ui::findSegmentedControl(this,"shapeKind"))choice->choose(index);}});
            return offered;
        });
        button->setDefaultAction(a);
        button->setIconSize({22,22});
        button->setProperty("editorToolButton",true);
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->setAccessibleName(entry.label);
        button->setFixedSize(36,36);
        rail->addTool(button);
    }
}
auto*brushKey=new QAction("Brush (B)",this);bindCommand(brushKey,"Tools","Brush (B)",[this]{selectTool(Tool::Brush);});addAction(brushKey);
setupPaletteControls(rail);
rail->setPalette(paletteSwatches_);
setupGifTimeline();
auto*dock=setupLayersDock();
auto*inspector=new QDockWidget("Transform",this);inspector->setObjectName("transformDock");inspector->setStyleSheet(QString("QDockWidget#transformDock, QWidget#sectionTitle, QWidget#transformContent { background: %1; }").arg(ui::layer_panel::background));auto*formWidget=new QWidget;formWidget->setObjectName("transformContent");auto*form=new QFormLayout(formWidget);const char*names[]{"X","Y","Width","Height","Angle"};for(int i=0;i<5;++i){auto*spin=new ui::PropertyNumber;spin->releaseFocus=[this]{if(canvas())canvas()->setFocus();};spin->setCompactDisplay(true);spin->setDecimals(3);spin->setRange(i==2||i==3?1:-1000000,i==2||i==3?300000:1000000);spin->setAccessibleName(names[i]);geometry_[i]=spin;form->addRow(names[i],spin);connect(spin,&QDoubleSpinBox::valueChanged,this,[this,i](double value){if(!refreshing_)editTransformGeometry(i,value);});}inspector->setWidget(formWidget);addDockWidget(Qt::RightDockWidgetArea,inspector);setupBrushControls();setupAdjustmentActions();setupSelectionActions();setupLayerActions();setupTransformActions();setupDrawingActions();setupTypeControls();setupRetouchActions();ui::installNumberScrubbing(this,{[this]{auto* project=current();return project?int(project->history.undoCount()):-1;},[this]{if(undo_)undo_->trigger();}});{QSettings settings;commands_->restoreShortcuts(settings);}setupStatusInfo();ui::installProjectChrome(this,tabs_,dock,layers_);ui::styleWorkspace(this);refresh(false);addEmptyProject(false);}
void MainWindow::restoreHistorySnapshot(Snapshot snapshot){
    stopGifPlayback();
    beginPreviewGesture();
    invalidateViewportComposite();
    auto* project=current();if(!project)return;
    if(project->canvas)project->canvas->setCompositeHeld(false);
    const bool keepDraft=selectionGesture_.active()&&selectionOwner_==project;
    auto draft=keepDraft?std::optional(std::move(selectionGesture_)):std::nullopt;
    auto* pointer=pointerOwner_;const auto scrollPoint=selectionScrollPoint_;
    const bool scrolling=selectionScrollTimer_&&selectionScrollTimer_->isActive();
    pointerCancel();project->document=std::move(snapshot.document);project->active=std::move(snapshot.activeLayer);
    if(!snapshot.selected.empty()){project->selected=std::move(snapshot.selected);project->maskSelected=false;}
    if(draft){selectionGesture_=std::move(*draft);selectionOwner_=project;if(pointer==project)pointerOwner_=project;
        // pointerCancel() above released Space, so the restored draft resizes again.
        selectionGesture_.endMarqueeMove();
        selectionScrollPoint_=scrollPoint;if(scrolling&&project->document)selectionScrollTimer_->start();}
    refresh();
}
void MainWindow::finishOpacityEdit(){auto*owner=opacityOwner_;opacityOwner_=nullptr;if(!owner)return;try{owner->history.end(owner->document,owner->active);}catch(...){if(auto snapshot=owner->history.cancel()){owner->document=std::move(snapshot->document);owner->active=std::move(snapshot->activeLayer);}throw;}}
// A double-click reaches the track after the first click's press already committed a snap.
// Undo that step through the Undo path so the reset becomes the only history entry.
void MainWindow::withdrawOpacityPress(){
    const auto pressCount=opacityPressUndoCount_;opacityPressUndoCount_.reset();
    auto* project=current();
    if(!project||!pressCount||project->history.undoCount()!=*pressCount+1)return;
    if(auto snapshot=project->history.undo())restoreHistorySnapshot(std::move(*snapshot));
}
void MainWindow::selectTool(Tool value){
    if(!ui::commandEnabled(ui::CommandGate::Tool,commandState()))return;
    if(textSession_&&value!=Tool::Text&&!finishText())return;
    if(value==Tool::Brush||value==Tool::Eraser)brushMode_=value==Tool::Eraser?ProjectBrushMode::Erase:ProjectBrushMode::Paint;
    if(value==Tool::Lasso&&lassoKind_==editing::LassoKind::Polygonal)value=Tool::Polygon;
    if(value==Tool::Polygon)lassoKind_=editing::LassoKind::Polygonal;
    if(value!=tool_){statusBar()->clearMessage();applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();pointerCancel();const bool leftHand=tool_==Tool::Hand;tool_=value;if(canvas()&&tool_==Tool::Hand)canvas()->setCursor(Qt::OpenHandCursor);else if(canvas()&&leftHand)canvas()->unsetCursor();if(canvas())canvas()->updateHoverCursorAtPointer();}
    if(value==Tool::Crop&&!cropDraft_)if(auto* p=current();p&&p->document){cropRatioChoice_="Free";cropDraft_=editing::Rect{0,0,double(p->document->width),double(p->document->height)};if(p->document->selection&&p->document->selection->coverage){auto bounds=editing::coverageBounds(*p->document->selection->coverage);if(!bounds.empty())cropDraft_=bounds;}}
    if(auto* box=ui::findSegmentedControl(this,"lassoKind"))box->setCurrentIndex(lassoKind_==editing::LassoKind::Polygonal?1:0);
    if(auto* box=findChild<QComboBox*>("cropRatioChoice")){const QSignalBlocker block(box);box->setCurrentText(cropRatioChoice_);}
    refresh(false,false);
}
void MainWindow::edit(const char*name,const std::function<void(Document&)>&fn,bool rebuildLayers,bool restoresSelection){stopGifPlayback();auto*p=current();if(!p||!p->document||p->importing||p->projectBusy)return;const auto held=[&]{return restoresSelection?layerSelection().ids:std::vector<std::string>{};};p->history.begin(name,p->document,p->active,held());try{fn(*p->document);validateDocument(*p->document);p->history.end(p->document,p->active,held());}catch(...){if(auto s=p->history.cancel()){p->document=std::move(s->document);p->active=std::move(s->activeLayer);}throw;}refresh(true,rebuildLayers);}
void MainWindow::setCanvasOnly(bool enabled){
    // A held canvas gesture owns mouse capture and focus, so hiding chrome now would interrupt it.
    if(enabled!=canvasOnly_.has_value()&&!(canvas()&&canvas()->pointerHeld())){
        if(enabled){
            CanvasOnlyState state{isMaximized(),normalGeometry(),QPointer<QWidget>(QApplication::focusWidget()),{}};
            std::vector<QWidget*> chrome{menuBar(),statusBar(),tabs_->tabBar()};
            for(auto* bar:findChildren<QToolBar*>(QString(),Qt::FindDirectChildrenOnly))chrome.push_back(bar);
            for(auto* dock:findChildren<QDockWidget*>(QString(),Qt::FindDirectChildrenOnly))chrome.push_back(dock);
            // Only chrome that is visible now is hidden and later shown, so panels the user already closed stay closed.
            for(auto* widget:chrome)if(!widget->isHidden()){state.restoreVisible.push_back(widget);widget->hide();}
            // Qt does not trigger a menu action's shortcut while its menu bar is hidden, so the window takes those shortcuts until exit.
            for(auto* action:menuBar()->findChildren<QAction*>())if(!action->shortcuts().isEmpty()&&!actions().contains(action)){addAction(action);state.borrowedActions.push_back(action);}
            canvasOnly_=std::move(state);
            showFullScreen();
            if(canvas())canvas()->setFocus();
        }else{
            auto state=std::move(*canvasOnly_);
            canvasOnly_.reset();
            for(auto& action:state.borrowedActions)if(action)removeAction(action);
            for(auto& widget:state.restoreVisible)if(widget)widget->show();
            if(state.maximized)showMaximized();else{showNormal();setGeometry(state.normalGeometry);}
            if(state.focus&&state.focus->isVisible())state.focus->setFocus(Qt::OtherFocusReason);else if(canvas())canvas()->setFocus();
        }
        refresh(false,false);
    }
    if(auto* item=findChild<QAction*>("viewCanvasOnly"))item->setChecked(canvasOnly_.has_value());
}
void MainWindow::refreshHistoryChrome(EditorProject* project){
    const bool editable=project&&!project->importing&&!project->projectBusy;
    undo_->setEnabled(editable&&project->history.canUndo());
    redo_->setEnabled(editable&&project->history.canRedo());
    undo_->setText(project&&project->history.canUndo()?"Undo "+QString::fromStdString(project->history.undoName()):"Undo");
    redo_->setText(project&&project->history.canRedo()?"Redo "+QString::fromStdString(project->history.redoName()):"Redo");
}
void MainWindow::refresh(bool render,bool rebuildLayers){if(refreshing_)return;refreshing_=true;auto*p=current();if(p&&p->canvas)p->canvas->invalidateComposite();auto*l=active();const auto layerState=commandState(p);const bool layerEditing=canEditLayers();layers_->setEnabled(p&&p->document&&!layerState.modalDialog&&!layerState.projectBusy&&!layerState.importing);layers_->setSelectionMode(layerEditing?QAbstractItemView::ExtendedSelection:QAbstractItemView::NoSelection);layers_->setEditTriggers(layerEditing?QAbstractItemView::EditKeyPressed:QAbstractItemView::NoEditTriggers);if(!rebuildLayers)if(auto* controller=ui::LayerPanelController::find(layers_))controller->updateSelection();if(p&&p->page){p->page->setCurrentWidget(p->document?static_cast<QWidget*>(p->canvas):p->welcome);p->welcome->setEnabled(!p->importing&&!p->projectBusy);}if(p&&!p->document){p->canvas->setDocumentSize(0,0);p->selected.clear();tabs_->setTabText(tabs_->currentIndex(),p->defaultTitle+(p->history.modified()?" *":""));}if((!p||!p->document)&&rebuildLayers)refreshLayerPanel();if(p&&p->document){if(p->selected.empty()||std::find(p->selected.begin(),p->selected.end(),p->active)==p->selected.end())p->selected={p->active};if(rebuildLayers)refreshLayerPanel();
p->canvas->setBlackSurround(canvasOnly_.has_value());p->canvas->setTransformOverlay(tool_==Tool::Move&&(transformControls_||transformSession_)?selectedTransform():std::nullopt);p->canvas->setGradientLine(drawingOriginal_&&gradientOwner_==p?std::optional(std::pair{gradientStart_,gradientEnd_}):std::nullopt);p->canvas->setDistortionOverlay(tool_==Tool::Move&&transformSession_?transformSession_->corners:std::nullopt);refreshHoverDistances();if(auto* rulers=findChild<QAction*>("viewRulers"))p->canvas->setRulersVisible(rulers->isChecked());if(auto* guidesItem=findChild<QAction*>("viewGuides")){const QSignalBlocker block(guidesItem);guidesItem->setChecked(p->canvas->showGuides);}p->canvas->guides.clear();if(p->canvas->showGuides)for(const auto&guide:p->document->guides)p->canvas->guides.push_back({guide.horizontal,guide.position});p->canvas->setSelection(p->document->selection?p->document->selection->coverage:nullptr,p->document->selection?p->document->selection->outline:nullptr);if(auto* extrasItem=findChild<QAction*>("viewShowExtras")){const QSignalBlocker block(extrasItem);extrasItem->setChecked(p->canvas->extrasShown());}if(render){try{p->canvas->setDocumentSize(p->document->width,p->document->height);}catch(const std::exception&e){statusBar()->showMessage(e.what());}const bool liveStroke=stroke_||bool(retouch_)||bool(transformDrag_);p->canvas->setNavigatorDeferred(liveStroke);if(!liveStroke)p->canvas->scheduleNavigator();}QString title=p->path.isEmpty()?p->defaultTitle:QFileInfo(p->path).fileName();tabs_->setTabText(tabs_->currentIndex(),title+(p->history.modified()?" *":""));}if(target_){QSignalBlocker block(target_);target_->setEnabled(l&&l->mask.has_value());if(p&&(!l||!l->mask))p->maskSelected=false;target_->setCurrentIndex(p&&p->maskSelected?1:0);}blend_->setEnabled(canEditAppearance());opacity_->setEnabled(canEditAppearance());refreshOpacityPercent();refreshLayerFooterTooltips();if(l){blend_->setCurrentIndex(blend_->findData(int(l->blend)));opacity_->setValue(int(std::lround(l->opacity*100)));auto t=selectedTransform().value_or(l->transform);double values[]{t.x,t.y,t.width,t.height,t.rotation};showGeometry(values);}enableGeometry(ui::commandEnabled(ui::CommandGate::TransformDraft,commandState())&&l!=nullptr&&p&&!p->importing&&!p->projectBusy&&(!transformSession_||!transformSession_->corners));refreshHistoryChrome(p);for(const auto*name:{"applyGradient","cancelGradient"})if(auto*a=findChild<QAction*>(name)){a->setVisible(drawingOriginal_.has_value());a->setEnabled(drawingOriginal_.has_value());}updateTransformActions();refreshBrushControls();refreshRetouchControls();refreshBrushPointer();{/* Option bars share one height so that switching tools does not resize, and so refit, the canvas. A bar whose options wrap (Brush, Retouch) is left out of that height: hidden, it reports the rows of a width it does not have yet; shown, it grows only when its row actually wraps. */int tallest=0;std::vector<QToolBar*> optionBars;for(auto*bar:findChildren<QToolBar*>())if(bar->objectName().endsWith("Options")){bar->ensurePolished();optionBars.push_back(bar);const auto children=bar->findChildren<QWidget*>();if(std::none_of(children.begin(),children.end(),[](QWidget* w){return dynamic_cast<ui::WrappingToolOptions*>(w)!=nullptr;}))tallest=std::max(tallest,bar->sizeHint().height());}for(auto*bar:optionBars)if(bar->minimumHeight()!=tallest)bar->setMinimumHeight(tallest);}for(auto*bar:findChildren<QToolBar*>()){auto name=bar->objectName();if(!canvasOnly_){if(name=="brushOptions")bar->setVisible(tool_==Tool::Brush||tool_==Tool::Eraser);else if(name=="selectionOptions")bar->setVisible(tool_==Tool::Marquee||tool_==Tool::Lasso||tool_==Tool::Polygon||tool_==Tool::Wand);else if(name=="transformOptions")bar->setVisible(tool_==Tool::Move);else if(name=="eyedropperOptions")bar->setVisible(tool_==Tool::Eyedropper);else if(name=="zoomOptions")bar->setVisible(tool_==Tool::Zoom);else if(name=="drawingOptions")bar->setVisible(tool_==Tool::Gradient||tool_==Tool::Shape||(tool_==Tool::Crop&&p&&p->document)||(active()&&!active()->shapeJson.empty()));else if(name=="typeOptions")bar->setVisible(tool_==Tool::Text||bool(textSession_));}if(name=="tools")for(auto*a:bar->findChildren<QAction*>())if(a->property("editorTool").isValid()){
    const auto actionTool=Tool(a->property("editorTool").toInt());
    a->setChecked(actionTool==tool_||(actionTool==Tool::Brush&&tool_==Tool::Eraser)||(actionTool==Tool::Lasso&&tool_==Tool::Polygon));
    if(actionTool==Tool::Marquee)a->setIcon(ui::editorIcon(ellipse_?ui::EditorIcon::EllipseMarquee:ui::EditorIcon::Marquee));
    if(actionTool==Tool::Lasso)a->setIcon(ui::editorIcon(lassoKind_==editing::LassoKind::Polygonal?ui::EditorIcon::Polygon:ui::EditorIcon::Lasso));
    if(actionTool==Tool::Wand)a->setIcon(ui::editorIcon(wandObjectMode_?ui::EditorIcon::Object:ui::EditorIcon::Wand));
    if(actionTool==Tool::Brush)a->setIcon(ui::editorIcon(brushMode_==ProjectBrushMode::Erase?ui::EditorIcon::Eraser:ui::EditorIcon::Brush));
}}
for(auto*a:findChildren<QAction*>())if(a->property("editorTool").isValid()){
    const auto actionTool=Tool(a->property("editorTool").toInt());
    a->setChecked(actionTool==tool_||(actionTool==Tool::Brush&&tool_==Tool::Eraser)||(actionTool==Tool::Lasso&&tool_==Tool::Polygon));
}
refreshCmykActions();refreshing_=false;refreshSelectionGesture();if(commands_)commands_->refresh();refreshPaletteControls();
    if(auto* control=findChild<QSpinBox*>("selectionModifyAmount"))control->setEnabled(ui::commandEnabled(ui::CommandGate::ModifySelection,commandState()));
    auto* selectionBar=findChild<QToolBar*>("selectionOptions");
    ui::setToolbarControlVisible(selectionBar,ui::findSegmentedControl(this,"lassoKind"),tool_==Tool::Lasso||tool_==Tool::Polygon);
    ui::setToolbarControlVisible(selectionBar,ui::findSegmentedControl(this,"marqueeShape"),tool_==Tool::Marquee);
    ui::setToolbarControlVisible(selectionBar,findChild<QCheckBox*>("selectionAntialias"),tool_!=Tool::Marquee);
    const bool wand=tool_==Tool::Wand;
    for(const char* name:{"wandKind","wandScope"})ui::setToolbarControlVisible(selectionBar,ui::findSegmentedControl(this,name),wand);
    for(const char* name:{"wandToleranceCaption","wandSampleSize","wandContiguous"})ui::setToolbarControlVisible(selectionBar,findChild<QWidget*>(name),wand);
    if(auto* tolerance=findChild<QSpinBox*>("wandTolerance"))ui::setToolbarControlVisible(selectionBar,tolerance->parentWidget(),wand);
    if(auto* kind=ui::findSegmentedControl(this,"wandKind"))kind->setCurrentIndex(wandObjectMode_?1:0);
    if(auto* title=findChild<QLabel*>("selectionToolTitle"))title->setText(tool_==Tool::Marquee?"Marquee":wand?"Magic":"Lasso");
    QStringList titles;for(const auto& project:projects_)titles.push_back(project->path.isEmpty()?project->defaultTitle:QFileInfo(project->path).fileName());ui::refreshProjectTabs(tabs_,canSwitchProjects(),titles);
    refreshShapeControls();refreshCropControls();refreshTypeControls();refreshZoomControl();refreshStatusInfo();refreshGifTimeline();
}
bool MainWindow::closeProject(int i){
    if(i<0||i>=int(projects_.size()))return true;
    if(auto* job=ui::LastFilterJob::find(this,projects_[i].get())){
        delete job;projects_[i]->projectBusy=false;
    }
    if(!canSwitchProjects()||projects_[i]->importing||projects_[i]->projectBusy)return false;
    if(auto* panel=ui::LayerPanelController::find(layers_))panel->finishVisibilitySwipe();finishVisibilitySwipe();
    finishOpacityEdit();finishShapeStyleEdit();if(textSession_&&textSession_->owner==projects_[i].get())finishText();applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();pointerCancel();
    auto&p=*projects_[i];
    // A write in flight must finish before deciding. Edits made after its snapshot still prompt again.
    for(;;){
        if(!p.saveJob.isNull()&&!waitForProjectSave(p))return false;
        if(!p.history.modified())break;
        tabs_->setCurrentIndex(i);
        QMessageBox prompt(QMessageBox::Warning,"Unsaved Changes","Save changes before closing this project?",QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,this);
        prompt.setDefaultButton(QMessageBox::Save);
        for(auto* button:prompt.buttons())ui::markDialogPill(button,button==prompt.button(QMessageBox::Save));
        const auto answer=prompt.exec();
        if(answer==QMessageBox::Cancel)return false;
        if(answer==QMessageBox::Discard)break;
        try{if(!saveProject())return false;}catch(const std::exception&e){QMessageBox::critical(this,"Save Project",e.what());return false;}
    }
    beginPreviewGesture(p.canvas);invalidateViewportComposite();
    if(reduceNoiseJob_)reduceNoiseJob_->cancel(&p);
    if(p.document)noise::forget(p.document->id);
    if(p.canvas->cancelWheelComposite)p.canvas->cancelWheelComposite();
    p.canvas->requestWheelComposite={};p.canvas->cancelWheelComposite={};
    auto*widget=p.page;p.canvas->viewportProvider={};p.canvas->pointerDown={};p.canvas->pointerDoubleClick={};p.canvas->pointerMove={};p.canvas->pointerUp={};p.canvas->pointerCancel={};p.canvas->pointerInterrupted={};p.canvas->pointerHover={};p.canvas->pointerLeave={};p.canvas->rightPointerDown={};p.canvas->rightPointerMove={};p.canvas->navigationAllowed={};p.canvas->navigatorProvider={};if(activeProject_==&p)activeProject_=nullptr;projects_.erase(projects_.begin()+i);tabs_->removeTab(i);widget->deleteLater();if(projects_.empty()&&!closingWindow_)addEmptyProject(false);else switchProject();refresh(false);return true;
}
void MainWindow::closeEvent(QCloseEvent*e){closingWindow_=true;for(int i=int(projects_.size())-1;i>=0;--i)if(!closeProject(i)){closingWindow_=false;e->ignore();return;}e->accept();}
void MainWindow::pointerBegin(QPointF p,Qt::KeyboardModifiers m,int clickCount,std::optional<double> pressure){stopGifPlayback();if(current()&&(current()->importing||current()->projectBusy))return;pointerOwner_=current();if(beginTemporaryHand({p.x(),p.y()}))return;if(beginEditPanelPointer({p.x(),p.y()},m))return;if(beginPalette({p.x(),p.y()},m))return;if(tool_==Tool::Text){beginTextPointer({p.x(),p.y()},m,clickCount);return;}if(tool_==Tool::Zoom&&canvas()){zoomDragging_=true;zoomMoved_=false;zoomStart_=canvas()->zoom;auto at=canvas()->viewMapping().toView({p.x(),p.y()});zoomAnchor_={at.x,at.y};return;}if(beginRetouch({p.x(),p.y()},m))return;if(beginDrawing({p.x(),p.y()},m))return;if(clickCount>=2&&tool_==Tool::Move&&editTextAt({p.x(),p.y()},clickCount))return;if(beginTransform({p.x(),p.y()},m))return;if(beginSelection({p.x(),p.y()},m,clickCount))return;if(beginBrush({p.x(),p.y()},m,pressure))return;if(!current())return;press_={p.x(),p.y()};panOrigin_=canvas()->pan;if(tool_==Tool::Hand)canvas()->setCursor(Qt::ClosedHandCursor);if(tool_==Tool::Move&&active()){moving_=active()->transform;current()->history.begin("Move Layer",current()->document,current()->active);}}
void MainWindow::pointerUpdate(QPointF p,Qt::KeyboardModifiers m,double pressure,const std::vector<QPointF>& passed){if(pointerOwner_!=current()){pointerCancel();return;}if(updateTemporaryHand({p.x(),p.y()},false))return;if(tool_==Tool::Text){updateTextPointer({p.x(),p.y()},false);return;}if(updateEditPanelPointer({p.x(),p.y()},m,false))return;if(updatePalette({p.x(),p.y()},false))return;if(zoomDragging_&&canvas()){auto at=canvas()->viewMapping().toView({p.x(),p.y()});auto dx=at.x-zoomAnchor_.x();zoomMoved_|=std::abs(dx)>3;if(zoomMoved_)canvas()->zoomAt(zoomStart_*std::pow(2,dx/100),zoomAnchor_);return;}if(updateRetouch({p.x(),p.y()},m))return;if(updateDrawing({p.x(),p.y()},m,false))return;if(transformDrag_){updateTransform({p.x(),p.y()},m,false);return;}if(updateSelection({p.x(),p.y()},m,false))return;if(updateBrush({p.x(),p.y()},false,pressure,passed))return;if(transformDrag_){updateTransform({p.x(),p.y()},m,false);return;}if(tool_==Tool::Hand){canvas()->panBy(QPointF(p.x()-press_.x,p.y()-press_.y)*canvas()->pointsPerPixel());return;}if(!moving_||!active())return;double dx=p.x()-press_.x,dy=p.y()-press_.y;if(m&Qt::ShiftModifier){if(std::abs(dx)>std::abs(dy))dy=0;else dx=0;}active()->transform.x=std::round(moving_->x+dx);active()->transform.y=std::round(moving_->y+dy);refresh();}
void MainWindow::pointerEnd(QPointF p,Qt::KeyboardModifiers m,double pressure){if(pointerOwner_!=current()){pointerCancel();return;}if(updateTemporaryHand({p.x(),p.y()},true)){pointerOwner_=nullptr;return;}if(tool_==Tool::Text){updateTextPointer({p.x(),p.y()},true);pointerOwner_=nullptr;return;}if(updateEditPanelPointer({p.x(),p.y()},m,true)){pointerOwner_=nullptr;return;}if(updatePalette({p.x(),p.y()},true)){pointerOwner_=nullptr;return;}if(zoomDragging_&&canvas()){if(!zoomMoved_)canvas()->zoomAt(zoomStart_*(m.testFlag(Qt::AltModifier)?.5:2),zoomAnchor_);zoomDragging_=false;pointerOwner_=nullptr;return;}if(endRetouch({p.x(),p.y()},m)){pointerOwner_=nullptr;return;}if(updateDrawing({p.x(),p.y()},m,true)){pointerOwner_=nullptr;return;}if(transformDrag_){updateTransform({p.x(),p.y()},m,true);pointerOwner_=nullptr;return;}if(updateSelection({p.x(),p.y()},m,true)){if(tool_!=Tool::Polygon)pointerOwner_=nullptr;return;}if(updateBrush({p.x(),p.y()},true,pressure)){pointerOwner_=nullptr;return;}if(transformDrag_){updateTransform({p.x(),p.y()},m,true);pointerOwner_=nullptr;return;}if(moving_){pointerUpdate(p,m);moving_.reset();current()->history.end(current()->document,current()->active);refresh(false);}pointerOwner_=nullptr;if(tool_==Tool::Hand&&canvas())canvas()->setCursor(Qt::OpenHandCursor);}
void MainWindow::pointerCancel(){const bool openedBrushHistory=brushHistoryOpen_;const bool activeBrush=bool(stroke_);brushHistoryOpen_=false;textSelecting_=false;textArming_=false;textHandle_=-1;textResizeChanged_=false;textResizeBaseStyle_.reset();textResizeDragSize_.reset();cancelShape();cancelBrushTip();cancelTemporaryHand();cancelGradient();samplingPalette_=false;zoomDragging_=false;if(canvas())canvas()->setSampleRing({});cancelTransformSession();cancelRetouch();drawingOriginal_.reset();shapeDraftId_.clear();cropDraft_.reset();cropDrag_.reset();cropSnap_.reset();refreshCropControls();transformDrag_.reset();transformBefore_.reset();transformIds_.clear();cancelSelectionGesture();selectionBefore_.reset();movingSelection_=false;if(stroke_){stroke_->cancel();stroke_.reset();}moving_.reset();auto*owner=pointerOwner_;pointerOwner_=nullptr;if(owner){owner->brushPreview.reset();owner->brushLayerId.clear();}if(activeBrush&&!openedBrushHistory){if(owner==current())refresh();return;}if(owner)if(auto s=owner->history.cancel()){owner->document=std::move(s->document);owner->active=std::move(s->activeLayer);if(owner==current())refresh();}if(tool_==Tool::Hand&&canvas())canvas()->setCursor(Qt::OpenHandCursor);if(canvas())canvas()->updateHoverCursorAtPointer();}
void MainWindow::addFeasibilityDocument(){Document d;d.id=newId();d.width=640;d.height=420;Layer bg;bg.id=newId();bg.name="Background";bg.transform={0,0,640,420};bg.raster=Raster::filled(640,420,{35,65,90,255});Layer l;l.id=newId();l.name="Translucent masked layer";l.transform={145.25,90.5,320,220,17};l.raster=Raster::filled(320,220,{180,75,30,200});auto mask=std::make_shared<GrayRaster>();mask->width=320;mask->height=220;mask->pixels.resize(320*220);for(int y=0;y<220;++y)for(int x=0;x<320;++x)mask->pixels[size_t(y)*320+x]=uint8_t(x*255/319);l.mask=Mask{mask};d.layers={bg,l};addProject(d,"Feasibility");}
}

