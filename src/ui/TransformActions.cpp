#include "MainWindow.h"
#include "NumberScrub.h"
#include "LayerPanel.h"
#include "PropertyControls.h"
#include "LayerPanelTokens.h"
#include "ToolbarControls.h"
#include "editing/DocumentGeometry.h"
#include "editing/Shapes.h"
#include <QSignalBlocker>
#include <QToolBar>
#include <QCheckBox>
#include <QMenuBar>
#include <QMenu>
#include <QToolButton>
#include <QWidgetAction>
#include <QGridLayout>
#include <QPainter>
#include <QApplication>
#include <QLabel>
#include <QInputDialog>
#include <QStatusBar>
#include <cmath>
#include <algorithm>
#include <unordered_set>

namespace compositor {
namespace {
// The aspect-ratio lock: a square toggle button with a chain link, filled with the accent blue while the ratio is locked.
class LinkToggle final:public QCheckBox{
public:
    LinkToggle(){setFixedSize(ui::layer_panel::controlHeight,ui::layer_panel::controlHeight);setCursor(Qt::PointingHandCursor);}
    QSize sizeHint() const override{return size();}
    QSize minimumSizeHint() const override{return size();}
protected:
    void paintEvent(QPaintEvent*) override{
        namespace t=ui::layer_panel;
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        p.setBrush(!isEnabled()?QColor(t::controlDisabled):isChecked()?QColor(t::accent):underMouse()?QColor(t::pressed):QColor(t::control));
        p.drawRoundedRect(QRectF(rect()),t::fieldRadius,t::fieldRadius);
        // Keyboard focus is a thin ring, since the lock is otherwise only a fill.
        if(hasFocus()){p.setPen(QPen(QColor(t::primary),1.5));p.setBrush(Qt::NoBrush);p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),t::fieldRadius,t::fieldRadius);}
        p.setPen(QPen(!isEnabled()?QColor(t::controlTextDisabled):isChecked()?QColor(Qt::white):QColor(t::primary),1.5,Qt::SolidLine,Qt::RoundCap));p.setBrush(Qt::NoBrush);
        p.translate(width()/2.,height()/2.);p.rotate(-35);p.drawRoundedRect(QRectF(-3.5,-8,7,10),3.5,3.5);p.drawRoundedRect(QRectF(-3.5,-2,7,10),3.5,3.5);
    }
};
QIcon arrangeIcon(int command){
    QIcon icon;for(auto mode:{QIcon::Normal,QIcon::Disabled}){QPixmap image(24,24);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);auto color=QApplication::palette().color(mode==QIcon::Disabled?QPalette::Disabled:QPalette::Active,QPalette::ButtonText);p.setPen(QPen(color,1.5,Qt::SolidLine,Qt::RoundCap));p.setBrush(color);
        const bool vertical=command==3||command==4||command==5||command==7||command==9;if(vertical){p.translate(24,0);p.rotate(90);}
        if(command==0||command==3){p.drawLine(4,3,4,21);p.drawRoundedRect(QRectF(7,5,12,4),1,1);p.drawRoundedRect(QRectF(7,15,8,4),1,1);}
        else if(command==2||command==5){p.drawLine(20,3,20,21);p.drawRoundedRect(QRectF(5,5,12,4),1,1);p.drawRoundedRect(QRectF(9,15,8,4),1,1);}
        else if(command==1||command==4){p.drawLine(12,3,12,21);p.drawRoundedRect(QRectF(6,5,12,4),1,1);p.drawRoundedRect(QRectF(8,15,8,4),1,1);}
        else{p.drawLine(3,3,3,21);p.drawLine(21,3,21,21);if(command==6||command==7){p.drawRoundedRect(QRectF(5,8,3,8),1,1);p.drawRoundedRect(QRectF(10.5,5,3,14),1,1);p.drawRoundedRect(QRectF(16,8,3,8),1,1);}else{p.drawRoundedRect(QRectF(5,6,3,12),1,1);p.drawRoundedRect(QRectF(10,8,4,8),1,1);p.drawRoundedRect(QRectF(16,6,3,12),1,1);}}
        p.end();icon.addPixmap(image,mode);}return icon;
}
struct MovePreviewPlan { bool sprite{}; bool covered{}; bool masked{}; std::vector<const Layer*> above; };
MovePreviewPlan planMovePreview(const Document& document,const Layer& moving){
    MovePreviewPlan plan;
    const bool plain=!moving.group&&moving.raster&&moving.blend==Blend::Normal&&!moving.effects.active()&&moving.adjustmentJson.empty()&&moving.maskSourceId.empty()&&moving.parentId.empty()&&(!moving.mask||moving.mask->linked)&&std::none_of(document.layers.begin(),document.layers.end(),[&](const Layer& layer){return layer.maskSourceId==moving.id;});
    if(!plain)return plan;
    std::vector<const Layer*> top;for(const auto& layer:document.layers)if(layer.parentId.empty())top.push_back(&layer);
    auto at=std::find_if(top.begin(),top.end(),[&](const Layer* layer){return layer->id==moving.id;});if(at==top.end())return plan;
    for(auto it=std::next(at);it!=top.end();++it){const auto& layer=**it;if(!layer.visible)continue;
        if(layer.group||layer.blend!=Blend::Normal||layer.effects.active()||!layer.adjustmentJson.empty()||!layer.maskSourceId.empty())return {};
        if(!layer.raster)continue;plan.above.push_back(*it);}
    auto visible=editing_transform::visiblePlacements(document);
    plan.sprite=!moving.mask&&plan.above.empty()&&!visible.empty()&&visible.back().id==moving.id;
    plan.covered=!plan.above.empty();plan.masked=moving.mask.has_value();
    if(!plan.sprite&&!plan.covered&&!plan.masked)return {};
    return plan;
}
Document hideLayers(Document document,const std::unordered_set<std::string>& ids){for(auto& layer:document.layers)if(ids.contains(layer.id))layer.visible=false;return document;}
}
std::optional<Transform> MainWindow::selectedTransform(){
    if(transformSession_&&transformOwner_==current())return transformSession_->draft;
    auto*l=active();auto*p=current();if(!l||!p||!p->document)return {};
    const auto selected=layerSelection();
    if(selected.ids.size()==1&&!l->group){if(p->maskSelected&&l->mask&&!l->mask->linked)return l->mask->placement.value_or(l->transform);return l->transform;}
    std::unordered_set<std::string> ids(selected.ids.begin(),selected.ids.end());for(const auto&id:selected.ids){auto children=layers::descendants(*p->document,id);ids.insert(children.begin(),children.end());}
    double x0=1e100,y0=1e100,x1=-1e100,y1=-1e100;bool found=false;
    for(const auto&entry:editing_transform::visiblePlacements(*p->document))if(ids.contains(entry.id)){auto box=editing_transform::bounds(entry.transform);x0=std::min(x0,box.x);y0=std::min(y0,box.y);x1=std::max(x1,box.x+box.width);y1=std::max(y1,box.y+box.height);found=true;}
    if(!found)return {};return Transform{x0,y0,x1-x0,y1-y0};
}
bool MainWindow::beginTransform(Point point,Qt::KeyboardModifiers modifiers){
    const bool selectionTool=tool_==Tool::Marquee||tool_==Tool::Lasso||tool_==Tool::Polygon||tool_==Tool::Wand;
    auto*p=current();if(!p||!p->document)return tool_==Tool::Move;
    if(selectionTool&&modifiers.testFlag(Qt::ControlModifier)&&!transformSession_&&!selectionGesture_.active()&&canEditLayers()) {
        auto*l=active();const auto& selection=p->document->selection;
        if(!selection||!selection->coverage||selection->coverage->pixel(int(std::floor(point.x)),int(std::floor(point.y)))==0)return false;
        if(!l||!l->raster||l->group||p->maskSelected||layerSelection().ids.size()!=1)return true;
        const auto visible=editing_transform::visiblePlacements(*p->document);if(std::none_of(visible.begin(),visible.end(),[&](const auto&entry){return entry.id==l->id;}))return true;
        try {
            auto state=std::make_unique<editing_transform::TransformSessionState>();state->original=*p->document;state->originalActive=p->active;state->originalSelected=p->selected;state->originalMaskSelected=p->maskSelected;
            state->target=l->id;state->ids={l->id};state->pixelMove=true;
            state->pixels=std::make_unique<editing_transform::PixelTransformSession>(*l,selection->coverage,editing_transform::PixelTransformKind::Move,modifiers.testFlag(Qt::AltModifier));
            if(!state->pixels->begin())return true;
            state->draft=state->originalBox=state->pixels->originalFloatingTransform();
            finishOpacityEdit();p->history.begin(modifiers.testFlag(Qt::AltModifier)?"Duplicate Pixels":"Move Pixels",p->document,p->active);
            transformOwner_=p;transformSession_=std::move(state);beginPreviewGesture(p->canvas);transformDrag_=editing_transform::Drag{transformSession_->draft,point,{}};
        }catch(const std::exception& error){cancelTransformSession();statusBar()->showMessage(error.what());}
        return true;
    }
    if(tool_!=Tool::Move)return false;
    try {
        auto transform=selectedTransform();auto mapping=canvas()->viewMapping();
        std::optional<editing_transform::OverlayGeometry> overlay;
        if(transform)overlay=transformSession_&&transformSession_->corners?editing_transform::OverlayGeometry::fromCorners(*transformSession_->corners,mapping):editing_transform::OverlayGeometry::fromTransform(*transform,mapping);
        auto visible=editing_transform::visiblePlacements(*p->document);
        const auto selected=layerSelection();
        std::vector<std::string> held=selected.ids;
        if(!p->active.empty()&&std::find(held.begin(),held.end(),p->active)==held.end())held.push_back(p->active);
        const auto roots=held;
        for(const auto& id:roots)for(const auto& child:layers::descendants(*p->document,id))if(std::find(held.begin(),held.end(),child)==held.end())held.push_back(child);
        editing_transform::PressContext context;context.activeId=p->active;context.activeTransform=transform;context.visibleLayers=visible;context.heldIds=held;context.autoSelect=autoSelectLayers_;context.controlsVisible=transformControls_;
        context.hasEdit=bool(transformSession_);context.persistent=transformSession_&&transformSession_->persistent;context.hasDistortion=transformSession_&&transformSession_->corners.has_value();
        if(selected.ids.size()>1||(active()&&active()->group))context.groupBox=transform;
        const auto intent=editing_transform::resolvePress(context,mapping.toView(point),mapping,overlay,{modifiers.testFlag(Qt::ShiftModifier),modifiers.testFlag(Qt::AltModifier),modifiers.testFlag(Qt::ControlModifier),false});
        if(!intent)return true;
        const auto under=std::find_if(visible.rbegin(),visible.rend(),[&](const auto& layer){return editing_transform::contains(layer.transform,point);});
        const bool selectedOnCanvas=!context.hasEdit&&(intent->picked||(intent->mode.kind==editing_transform::ModeKind::Move&&selected.ids.size()==1&&under!=visible.rend()&&under->id==p->active));
        if(intent->picked){p->active=intent->layerId;p->selected={p->active};p->maskSelected=false;}
        if(!transformSession_&&!startTransformSession(false))return true;
        auto& state=*transformSession_;
        if(intent->mode.kind==editing_transform::ModeKind::Distort&&!state.corners)state.corners=editing_transform::corners(state.draft);
        state.duplicateOnDrag=intent->duplicateOnFirstDrag&&!state.persistent&&!state.pixels&&!state.maskOnly&&state.ids.size()==1&&!active()->group;
        if(state.duplicateOnDrag){p->history.cancel();p->history.begin("Duplicate Layer",state.original,state.originalActive);}
        transformDrag_=editing_transform::Drag{state.draft,point,intent->mode,state.corners};transformPointer_.reset();
        if(canvas())canvas()->setDistanceLines({});
        beginPreviewGesture(p->canvas);if(canvas())canvas()->setCompositeHeld(true);refresh(false,false);
        if(selectedOnCanvas)if(auto* controller=ui::LayerPanelController::find(layers_))controller->scrollSelectionToTop();
    }catch(const std::exception& error){cancelTransformSession();statusBar()->showMessage(error.what());}
    return true;
}
void MainWindow::updateTransform(Point point,Qt::KeyboardModifiers modifiers,bool finish){
    auto*p=current();if(!p||!p->document||!transformDrag_||!transformSession_)return;
    if(p!=transformOwner_){cancelTransformSession();return;}
    try {
        canvas()->setSnapGuides();canvas()->setDistanceLines({});transformPointer_=point;
        auto& state=*transformSession_;
        if(state.pixelMove) {
            state.moveOffset={std::round(point.x-transformDrag_->start.x),std::round(point.y-transformDrag_->start.y)};
            state.draft=state.originalBox;state.draft.x+=state.moveOffset.x;state.draft.y+=state.moveOffset.y;
        } else {
            if(state.duplicateOnDrag&&!state.duplicated&&point!=transformDrag_->start) {
                auto source=std::find_if(state.original.layers.begin(),state.original.layers.end(),[&](const Layer& layer){return layer.id==state.target;});
                if(source==state.original.layers.end())throw std::runtime_error("The duplicate target was removed");
                Layer copy=*source;const auto slot=layers::duplicateSlot(state.original,state.target);copy.id=newId();copy.name+=" Copy";state.target=copy.id;state.ids={copy.id};state.original.layers.insert(state.original.layers.begin()+slot,std::move(copy));state.duplicated=true;
            }
            const auto targets=snapLines(state.original,state.ids).value_or(editing_transform::SnapTargets{});
            // Windows Ctrl retains handle distortion and temporarily suppresses
            // move snapping. Source Command and Control are context-mapped here.
            auto preview=editing_transform::previewDrag(*transformDrag_,point,lockRatio_,{modifiers.testFlag(Qt::ShiftModifier),modifiers.testFlag(Qt::AltModifier),modifiers.testFlag(Qt::ControlModifier),modifiers.testFlag(Qt::ControlModifier)},targets,canvas()->pointsPerPixel());
            // A press that has not moved is a click: snapping must not shift the layer.
            const bool clicked=(transformDrag_->mode.kind==editing_transform::ModeKind::Move||transformDrag_->mode.kind==editing_transform::ModeKind::Rotate)&&point.x==transformDrag_->start.x&&point.y==transformDrag_->start.y;
            if(clicked){state.draft=transformDrag_->original;state.corners=transformDrag_->originalCorners;}
            else if(preview.accepted){state.draft=preview.transform;state.corners=preview.distortion;if(!finish)canvas()->setSnapGuides(preview.snap.x,preview.snap.y);}
        }
        if(!finish)showMovingDistances();
        const bool plainMove=!state.pixels&&!state.corners&&!state.maskOnly&&!state.group&&state.ids.size()==1&&transformDrag_->mode.kind==editing_transform::ModeKind::Move;
        const Layer* moving=nullptr;if(plainMove)for(const auto& layer:state.original.layers)if(layer.id==state.ids.front())moving=&layer;
        const auto preview=moving?planMovePreview(state.original,*moving):MovePreviewPlan{};
        Transform unmoved=state.draft;if(moving){unmoved.x=moving->transform.x;unmoved.y=moving->transform.y;}
        const bool fast=moving&&(moving->shapeJson.empty()||unmoved==moving->transform)&&(preview.sprite||preview.covered||preview.masked);
        if(fast){previewDraft_=state.draft;previewLayerId_=moving->id;}
        if(finish&&!state.persistent){applyTransformSession();return;}
        if(!finish&&fast&&canvas()&&canvas()->viewportBounds().valid&&movePreviewJob_){
            try{
                if(canvas()->previewMatches(moving->id,previewGesture_))canvas()->setMovePreviewPlacement(state.draft);
                else if(!movePreviewJob_->covers(previewGesture_)){
                    const auto bounds=canvas()->viewportBounds();
                    ui::MovePreviewJob::Request request;
                    request.gesture=previewGesture_;request.layerId=moving->id;request.opacity=preview.masked?1:moving->opacity;request.anchorX=moving->transform.x;request.anchorY=moving->transform.y;
                    request.viewX=bounds.x;request.viewY=bounds.y;request.viewWidth=bounds.width;request.viewHeight=bounds.height;request.units=bounds.units;
                    request.pixelsWide=std::max(1,int(std::ceil(bounds.width/bounds.units)));request.pixelsHigh=std::max(1,int(std::ceil(bounds.height/bounds.units)));
                    if(!preview.masked)request.sprite=moving->raster;
                    std::unordered_set<std::string> above;for(const auto* layer:preview.above)above.insert(layer->id);
                    auto backIds=above;backIds.insert(moving->id);request.back=hideLayers(state.original,backIds);
                    if(!above.empty()){request.wantFront=true;std::unordered_set<std::string> hidden;for(const auto& layer:state.original.layers)if(!above.contains(layer.id))hidden.insert(layer.id);request.front=hideLayers(state.original,hidden);}
                    if(preview.masked){const auto plate=ui::movingLayerPlateBounds(*moving,bounds.units);if(!plate.valid)throw std::runtime_error("The moving layer does not fit a preview plate");
                        request.wantPlate=true;request.plateX=plate.x;request.plateY=plate.y;request.plateWidth=plate.width;request.plateHeight=plate.height;request.platePixelsWide=plate.pixelsWide;request.platePixelsHigh=plate.pixelsHigh;
                        std::unordered_set<std::string> hidden;for(const auto& layer:state.original.layers)if(layer.id!=moving->id)hidden.insert(layer.id);request.plate=hideLayers(state.original,hidden);}
                    movePreviewJob_->submit(std::move(request));
                }
                refreshing_=true;canvas()->setNavigatorDeferred(true);canvas()->setTransformOverlay(transformControls_||transformSession_?std::optional(state.draft):std::nullopt);
                const double values[]{state.draft.x,state.draft.y,state.draft.width,state.draft.height,state.draft.rotation};showGeometry(values);refreshing_=false;
                // The sprite path returns before the shared publish. A persistent
                // session still has to expose the draft without closing history.
                if(state.persistent)publishTransformSession(false);
                return;
            }catch(const std::exception&){canvas()->clearMovePreview();}
        }
        if(finish&&canvas()&&canvas()->hasMovePreview()){
            publishTransformSession(false);transformDrag_.reset();
            if(canvas()->viewportBounds().valid){scheduleViewportComposite(*p);refresh(false);}
            else{canvas()->clearMovePreview();refresh();}
            return;
        }
        publishTransformSession(false);
        if(finish)transformDrag_.reset();
        if(canvas()&&canvas()->viewportBounds().valid){canvas()->setNavigatorDeferred(true);canvas()->setCompositeHeld(true);scheduleViewportComposite(*p);refresh(false);}
        else{if(canvas())canvas()->setCompositeHeld(false);refresh();}
    }catch(const std::exception& error){cancelTransformSession();statusBar()->showMessage(error.what());}
}
bool MainWindow::canArrangeLayers(bool distribute){
    auto* project=current();if(!project||!project->document||transformDrag_||selectionGesture_.active()||!shapeDraftId_.empty())return false;
    auto state=commandState();if(state.modalDialog)return false;
    if(transformSession_){if(transformOwner_!=project||transformSession_->corners||transformSession_->pixels||transformSession_->maskOnly)return false;state.transformEdit=false;}
    if(!ui::canEditLayers(state))return false;
    const auto count=layerSelection().ids.size();return distribute?count>=3:count>=1;
}
void MainWindow::arrangeLayers(editing_transform::Arrange command){
    const bool distribute=command>=editing_transform::Arrange::CentersX;if(!canArrangeLayers(distribute))return;
    if(transformSession_&&!applyTransformSession())return;
    if(!canArrangeLayers(distribute))return;
    finishOpacityEdit();auto* project=current();
    try{applyLayerEdit(editing_transform::arrange(*project->document,layerSelection(),command));}
    catch(const std::exception& error){statusBar()->showMessage(error.what());}
}
void MainWindow::showGeometry(const double (&values)[5]){
    for(int i=0;i<5;++i){
        ui::synchronizeNumber(geometry_[i],values[i]);
        // The bar's fields follow the model quietly: only the user's edit reaches editTransformGeometry.
        if(barGeometry_[i]){const QSignalBlocker quiet(barGeometry_[i]);ui::synchronizeNumber(barGeometry_[i],values[i]);}
    }
}
void MainWindow::enableGeometry(bool enabled){
    for(auto* field:geometry_)field->setEnabled(enabled);
    for(auto* field:barGeometry_)if(field)field->setEnabled(enabled);
}
void MainWindow::setupTransformActions(){
    auto*bar=addToolBar("Transform Options");bar->setObjectName("transformOptions");
    ui::addToolbarTitle(bar,"Transform","transformTitle");
    auto*autoSelect=ui::addOptionCheck(bar,"Auto Select","transformAutoSelect",true);connect(autoSelect,&QCheckBox::toggled,this,[this](bool value){autoSelectLayers_=value;});
    auto*controls=ui::addOptionCheck(bar,"Show Controls","transformShowControls",true);connect(controls,&QCheckBox::toggled,this,[this](bool value){transformControls_=value;refresh(false,false);});
    auto gap=[bar]{auto*space=new QWidget;space->setFixedWidth(8);bar->addWidget(space);};
    // The bar repeats the geometry fields of the Transform dock; both edit the same transform and follow it through refresh().
    const char* geometryCaptions[]{"X","Y","W","H"};const char* geometryNames[]{"X","Y","Width","Height"};const char* geometryLabels[]{"X position","Y position","Layer width","Layer height"};
    auto geometryField=[&](int i,const char* name,const char* label){auto*spin=new ui::PropertyNumber;spin->releaseFocus=[this]{if(canvas())canvas()->setFocus();};spin->setCompactDisplay(true);spin->setDecimals(geometry_[i]->decimals());spin->setRange(geometry_[i]->minimum(),geometry_[i]->maximum());spin->setObjectName(name);spin->setAccessibleName(label);ui::styleAsNumberField(spin);spin->setFixedWidth(ui::layer_panel::numberFieldWidth+6);barGeometry_[size_t(i)]=spin;bar->addWidget(spin);connect(spin,&QDoubleSpinBox::valueChanged,this,[this,i](double value){if(!refreshing_)editTransformGeometry(i,value);});return spin;};
    gap();
    for(int i=0;i<4;++i){ui::addToolbarCaption(bar,geometryCaptions[i],QString("transformCaption%1").arg(geometryCaptions[i]).toUtf8().constData());geometryField(i,QString("transformGeometry%1").arg(geometryNames[i]).toUtf8().constData(),geometryLabels[i]);}
    auto*ratio=new LinkToggle;ratio->setObjectName("transformLockRatio");ratio->setAccessibleName("Lock aspect ratio");ratio->setToolTip("Lock aspect ratio");bar->addWidget(ratio);connect(ratio,&QCheckBox::toggled,this,[this](bool v){lockRatio_=v;});
    gap();
    ui::addToolbarCaption(bar,"Scale","transformScaleCaption");
    auto*scale=new ui::PropertyNumber;scale->releaseFocus=[this]{if(canvas())canvas()->setFocus();};scale->setCompactDisplay(true);scale->setObjectName("transformScale");scale->setAccessibleName("Transform scale percent");scale->setRange(.01,100000);scale->setDecimals(2);scale->setValue(100);ui::setScrubDefault(scale,100);ui::styleAsNumberField(scale);bar->addWidget(scale);connect(scale,&QDoubleSpinBox::valueChanged,this,[this](double value){changeTransformDraft([&](Transform& draft){draft=editing_transform::scaledPercent(draft,value,transformScalePixelSize());});});
    ui::addToolbarCaption(bar,"%","transformScaleUnit");
    geometryField(4,"transformGeometryAngle","Rotation angle");ui::addToolbarCaption(bar,"°","transformAngleUnit");
    gap();
    ui::addToolbarCaption(bar,"Sampling","transformSamplingCaption");
    auto*sampling=ui::addDropdown(bar,"transformSampling","Transform sampling",{"Nearest","Smooth","High quality"});sampling->useGlassPopup();sampling->setCurrentIndex(2);connect(sampling,&QComboBox::currentIndexChanged,this,[this](int i){if(i>=0&&i<=2)changeTransformDraft([&](Transform& draft){draft.sampling=Transform::Sampling(i);});});
    for(bool horizontal:{true,false}){auto*flip=bar->addAction(horizontal?"Flip H":"Flip V");flip->setObjectName(horizontal?"transformFlipH":"transformFlipV");bindCommand(flip,"Transform Options",horizontal?"Flip H":"Flip V",[this,horizontal]{changeTransformDraft([&](Transform& draft){draft=editing_transform::flippedLocal(draft,horizontal);});});ui::markPillButton(bar,flip);}
    // Windows keeps snapping, alignment and the Apply/Cancel pair of a persistent session in this bar as well.
    bar->addSeparator();
    auto*snap=ui::addOptionCheck(bar,"Snap","transformSnapping",true);snap->setToolTip("Snap to edges and centers");connect(snap,&QCheckBox::toggled,this,[this](bool v){auto policy=snapPolicy_;policy.enabled=v;setSnapPolicy(policy);});
    QMenu* layerMenu=nullptr;for(auto* entry:menuBar()->actions())if(entry->text()=="&Layer")layerMenu=entry->menu();
    auto* alignMenu=layerMenu->addMenu("Align");auto* distributeMenu=layerMenu->addMenu("Distribute");
    auto* popup=new QMenu(bar);auto* button=new QToolButton(bar);button->setText("Align");button->setAccessibleName("Align and distribute layers");button->setPopupMode(QToolButton::InstantPopup);button->setMenu(popup);button->setObjectName("arrangeLayersButton");bar->addWidget(button);
    auto* panel=new QWidget(popup);auto* grid=new QGridLayout(panel);grid->setContentsMargins(6,6,6,6);grid->setSpacing(2);auto* panelAction=new QWidgetAction(popup);panelAction->setDefaultWidget(panel);popup->addAction(panelAction);
    const char* labels[]{"Left Edges","Horizontal Centers","Right Edges","Top Edges","Vertical Centers","Bottom Edges","Horizontal Centers","Vertical Centers","Horizontal Spacing","Vertical Spacing"};
    const int positions[]{0,1,2,5,6,7,3,8,4,9};
    for(int i=0;i<10;++i){const bool distribution=i>=6;auto* action=(distribution?distributeMenu:alignMenu)->addAction(labels[i]);action->setObjectName(QString("arrangeLayer%1").arg(i));const auto name=QString(distribution?"Distribute ":"Align ")+labels[i];action->setToolTip(name);connect(action,&QAction::triggered,this,[this,i,popup]{popup->close();arrangeLayers(static_cast<editing_transform::Arrange>(i));});auto* control=new QToolButton(panel);control->setObjectName(QString("arrangeControl%1").arg(i));control->setIcon(arrangeIcon(i));control->setToolButtonStyle(Qt::ToolButtonIconOnly);control->setAccessibleName(name);control->setToolTip(name);connect(control,&QToolButton::clicked,action,&QAction::trigger);connect(action,&QAction::changed,control,[action,control]{control->setEnabled(action->isEnabled());});grid->addWidget(control,positions[i]/5,positions[i]%5);}
    auto*menu=menuBar()->addMenu("&Transform");
    auto*free=menu->addAction("Free Transform");free->setObjectName("freeTransform");free->setShortcut(QKeySequence("Ctrl+T"));bindCommand(free,"Transform","Free Transform",[this]{startTransformSession(true);});
    auto*distort=menu->addAction("Distort");distort->setObjectName("distortTransform");bindCommand(distort,"Transform","Distort",[this]{startTransformSession(true,true);});
    auto*apply=menu->addAction("Apply Transform");apply->setObjectName("applyTransform");bar->addAction(apply);bindCommand(apply,"Transform","Apply Transform",[this]{applyTransformSession();});
    auto*cancel=menu->addAction("Cancel Transform");cancel->setObjectName("cancelTransform");bar->addAction(cancel);bindCommand(cancel,"Transform","Cancel Transform",[this]{cancelTransformSession();});
    updateTransformActions();
    action(menu,"Flip Layer Horizontally",{},[this]{if(current()&&current()->document)edit("Flip Horizontal",[&](Document&d){d=editing::flipLayers(d,layerSelection().ids,true);});});
    action(menu,"Flip Layer Vertically",{},[this]{if(current()&&current()->document)edit("Flip Vertical",[&](Document&d){d=editing::flipLayers(d,layerSelection().ids,false);});});
    action(menu,"Scale…",{},[this]{auto transform=selectedTransform();if(!transform||(transformSession_&&transformSession_->corners))return;bool ok;const double value=QInputDialog::getDouble(this,"Scale","Scale (%)",editing_transform::scalePercent(*transform,transformScalePixelSize()),.01,100000,2,&ok);if(ok)changeTransformDraft([&](Transform& draft){draft=editing_transform::scaledPercent(draft,value,transformScalePixelSize());});});
}
}
