#include "MainWindow.h"
#include "NumberScrub.h"
#include "PropertyControls.h"
#include "WrappingToolOptions.h"
#include "LayerPanelTokens.h"
#include "LayerPanelWidgets.h"
#include "SegmentedControl.h"
#include "ToolbarControls.h"
#include "OpacityDigit.h"
#include <QColorDialog>
#include "CropViewport.h"
#include <QToolBar>
#include <QLabel>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QStatusBar>
#include <QLineEdit>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QSettings>
#include <QElapsedTimer>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QAbstractSpinBox>
#include <QButtonGroup>
#include <QToolButton>
#include <cmath>
#include <utility>

namespace compositor {
namespace {
constexpr const char* pressureSizeKey="brush/pressureSize";
constexpr const char* pressureOpacityKey="brush/pressureOpacity";
constexpr const char* pressureSizeControl="brushPressureSize";
constexpr const char* pressureOpacityControl="brushPressureOpacity";
constexpr const char* antialiasControl="brushAntialias";
}
void MainWindow::applyRememberedBrushPressure(graphics::BrushSessionSettings& settings) {
    const QSettings preferences;
    settings.pressureSize=preferences.value(pressureSizeKey,false).toBool();
    settings.pressureOpacity=preferences.value(pressureOpacityKey,false).toBool();
}
void MainWindow::setupBrushControls(){
    auto*bar=addToolBar("Brush Options");bar->setObjectName("brushOptions");
    auto* options=new ui::WrappingToolOptions;options->setObjectName("brushOptionsContents");bar->addWidget(options);
    options->addControl(ui::makeTitle("Brush","brushTitle"));
    auto* mode=new ui::SegmentedControl({"Paint","Erase"});mode->setObjectName("brushMode");mode->setAccessibleName("Brush mode");
    mode->segment(0)->setObjectName("brushModePaint");mode->segment(1)->setObjectName("brushModeErase");
    mode->changed=[this](int index){selectTool(index?Tool::Eraser:Tool::Brush);refreshBrushControls();};
    options->addControl(mode);
    auto slider=[&](int index){auto* value=ui::makeOptionSlider(index?"brushOpacitySlider":"brushHardnessSlider",index?"Brush opacity slider":"Brush hardness slider",index?100:0,10000);brushSliders_[size_t(index)]=value;return value;};
    auto pressureToggle=[&](const char* name,const char* label,const char* key,bool graphics::BrushSessionSettings::*setting){
        auto* button=new QToolButton;
        button->setObjectName(name);
        button->setText("Pressure");
        button->setAccessibleName(label);
        button->setToolTip(label);
        button->setCheckable(true);
        ui::markPill(button);
        connect(button,&QToolButton::toggled,this,[this,button,key,setting](bool checked){
            if(refreshing_||stroke_||retouch_){
                const QSignalBlocker block(button);
                button->setChecked(brushSettings_.*setting);
                return;
            }
            brushSettings_.*setting=checked;
            QSettings().setValue(key,checked);
        });
        return button;
    };
    auto* sizePressure=pressureToggle(pressureSizeControl,"Pen pressure for brush size",pressureSizeKey,&graphics::BrushSessionSettings::pressureSize);
    auto* opacityPressure=pressureToggle(pressureOpacityControl,"Pen pressure for brush opacity",pressureOpacityKey,&graphics::BrushSessionSettings::pressureOpacity);
    auto*size=ui::makeNumberField(1,2000,40,"Brush diameter");options->addGroup({ui::makeCaption("Size"),size,ui::makeCaption("px"),sizePressure});
    auto*hardness=ui::makeNumberField(0,100,100,"Brush hardness");options->addGroup({ui::makeCaption("Hardness"),slider(0),hardness,ui::makeCaption("%")});
    auto*opacity=ui::makeNumberField(1,100,100,"Brush opacity");options->addGroup({ui::makeCaption("Opacity"),slider(1),opacity,ui::makeCaption("%"),opacityPressure});
    auto* antialias=ui::makeOptionCheck("Anti-alias");antialias->setObjectName(antialiasControl);antialias->setAccessibleName("Brush anti-alias");
    antialias->setToolTip("Smooth edges; turn off for hard pixel edges, like a pencil");antialias->setChecked(brushSettings_.antialiased);options->addControl(antialias);
    connect(antialias,&QCheckBox::toggled,this,[this,antialias](bool checked){
        if(refreshing_||stroke_||retouch_){
            const QSignalBlocker block(antialias);
            antialias->setChecked(brushSettings_.antialiased);
            return;
        }
        brushSettings_.antialiased=checked;
        refreshBrushControls();
    });
    const graphics::BrushSessionSettings factory;ui::setScrubDefault(size,factory.radius*2);ui::setScrubDefault(hardness,factory.hardness*100);ui::setScrubDefault(opacity,factory.opacity*100);
    auto* colorWell=new ui::ColorWell;colorWell->setObjectName("brushColor");colorWell->setAccessibleName("Brush color");options->addGroup({ui::makeCaption("Color"),colorWell});
    connect(colorWell,&QAbstractButton::clicked,this,[this]{
        if(stroke_||retouch_||(current()&&current()->maskSelected))return;
        // The same Windows color dialog as Stroke Color, so Pick Screen Color and custom colors are available.
        const auto chosen=QColorDialog::getColor(foreground_,this);
        if(!chosen.isValid()||stroke_||retouch_)return;
        foreground_=chosen;refreshGradient();refresh(false,false);
    });
    // Windows also lets the brush paint a layer mask, so the editing target stays in the bar after the reference's controls.
    auto* targetBox=new ui::CapsuleDropdown;targetBox->useGlassPopup();target_=targetBox;target_->addItems({"Image","Mask"});target_->setAccessibleName("Editing target");options->addControl(target_);connect(target_,&QComboBox::currentIndexChanged,this,[this](int i){
        if(refreshing_)return;
        if(auto* project=current();project&&project->document&&active())selectLayerTarget(project->active,i==1);
        // Rejected busy/stroke or stale callbacks must show the actual target.
        if(target_){QSignalBlocker block(target_);target_->setCurrentIndex(current()&&current()->maskSelected?1:0);}
        refreshBrushControls();
    });
    auto*maskWhite=ui::makeOptionCheck("Paint mask white");maskWhite->setObjectName("paintMaskWhite");maskWhite->setChecked(maskPaintWhite_);options->addControl(maskWhite);connect(maskWhite,&QCheckBox::toggled,this,[this](bool v){maskPaintWhite_=v;refreshPaletteControls();});
    for(auto* number:{size,hardness,opacity})number->releaseFocus=[this]{if(canvas())canvas()->setFocus();};
    hardness->setAccessibleName("Brush hardness");opacity->setAccessibleName("Brush opacity");
    brushTip_={size,hardness,opacity};
    connect(size,&QDoubleSpinBox::valueChanged,this,[this](double v){if(!refreshing_&&!stroke_){brushSettings_.radius=v/2;refreshBrushControls();}});
    connect(hardness,&QDoubleSpinBox::valueChanged,this,[this](double v){if(!refreshing_&&!stroke_){brushSettings_.hardness=v/100;refreshBrushControls();}});
    connect(opacity,&QDoubleSpinBox::valueChanged,this,[this](double v){if(!refreshing_&&!stroke_){brushSettings_.opacity=v/100;refreshBrushControls();}});
    for(size_t i=0;i<brushSliders_.size();++i)connect(brushSliders_[i],&QSlider::valueChanged,this,[this,i](int value){if(refreshing_||stroke_||retouch_)return;(i?brushSettings_.opacity:brushSettings_.hardness)=value/10000.;refreshBrushControls();});
}
void MainWindow::prepareBrushGpu(){
    if(QGuiApplication::platformName()=="offscreen")return;
    {
        std::lock_guard lock(brushGpuState_->mutex);
        if(brushGpuState_->started)return;
        brushGpuState_->started=true;
    }
    auto shader=QDir(QApplication::applicationDirPath()).filePath("shaders/BrushCoverage.hlsl");
    if(!QFileInfo::exists(shader))shader=QStringLiteral(COMPOSITOR_SOURCE_ROOT)+"/shaders/BrushCoverage.hlsl";
    auto state=brushGpuState_;const bool warp=warp_;
    std::thread([state,path=std::filesystem::path(shader.toStdWString()),warp](){
        try{
            auto gpu=std::make_shared<graphics::D3D11BrushCoverage>(path,warp);
            graphics::GrowingBrushSession first({.transform={0,0,1024,1024}},{},1024,1024,gpu);
            first.begin({512,512});
            std::lock_guard lock(state->mutex);state->gpu=std::move(gpu);
        }catch(const std::exception& e){
            std::lock_guard lock(state->mutex);state->failed=true;state->error=e.what();
        }
    }).detach();
}
void MainWindow::ensureBrushGpu(){
    prepareBrushGpu();
    std::shared_ptr<graphics::D3D11BrushCoverage> gpu;bool failed=false;std::string error;bool notify=false;
    {
        std::lock_guard lock(brushGpuState_->mutex);
        gpu=brushGpuState_->gpu;failed=brushGpuState_->failed;error=brushGpuState_->error;
        if(failed&&!brushGpuState_->failureNotified){brushGpuState_->failureNotified=true;notify=true;}
    }
    if(gpu){brushGpu_=std::move(gpu);return;}
    if(notify)throw std::runtime_error(error);
}
void MainWindow::refreshBrushControls(){
    if(auto* view=canvas())view->setMouseHistoryEnabled(tool_==Tool::Brush||tool_==Tool::Eraser);
    if(tool_==Tool::Brush||tool_==Tool::Eraser||tool_==Tool::SpotHealing||tool_==Tool::CloneStamp||tool_==Tool::Blur)prepareBrushGpu();
    const auto* project=current();const bool enabled=project&&!project->projectBusy&&!project->importing&&!stroke_&&!retouch_;
    if(target_){const auto state=commandState();const auto* layer=active();
        target_->setEnabled(project&&project->document&&layer&&layer->mask&&!state.projectBusy&&!state.importing&&!state.modalDialog);
    }
    const double values[]{brushSettings_.radius*2,brushSettings_.hardness*100,brushSettings_.opacity*100};
    for(size_t i=0;i<brushTip_.size();++i)if(brushTip_[i]){QSignalBlocker block(brushTip_[i]);ui::synchronizeNumber(brushTip_[i],values[i]);brushTip_[i]->setEnabled(enabled);}
    for(size_t i=0;i<brushSliders_.size();++i)if(auto* slider=brushSliders_[i]){const QSignalBlocker block(slider);slider->setValue(int(std::lround(values[i+1]*100)));slider->setEnabled(enabled);}
    const bool hardnessEnabled=enabled&&brushSettings_.antialiased;
    if(brushTip_[1])brushTip_[1]->setEnabled(hardnessEnabled);
    if(brushSliders_[0])brushSliders_[0]->setEnabled(hardnessEnabled);
    if(auto* box=findChild<QCheckBox*>(antialiasControl)){
        const QSignalBlocker block(box);
        box->setChecked(brushSettings_.antialiased);
        box->setEnabled(enabled);
    }
    for(auto [name,checked]:{std::pair{pressureSizeControl,brushSettings_.pressureSize},
                            std::pair{pressureOpacityControl,brushSettings_.pressureOpacity}}){
        if(auto* button=findChild<QToolButton*>(name)){
            const QSignalBlocker block(button);
            button->setChecked(checked);
            button->setEnabled(enabled);
        }
    }
    const bool modeEnabled=ui::commandEnabled(ui::CommandGate::Tool,commandState());
    if(auto* modeControl=ui::findSegmentedControl(this,"brushMode")){modeControl->setCurrentIndex(brushMode_==ProjectBrushMode::Erase?1:0);modeControl->setEnabled(modeEnabled);}
}
bool MainWindow::beginBrush(Point point,Qt::KeyboardModifiers modifiers,std::optional<double> pressure){
    if(tool_!=Tool::Brush&&tool_!=Tool::Eraser)return false;
    auto*p=current();auto*l=active();if(!p||!p->document||!l||layerSelection().ids.size()!=1)return true;
    strokeMask_=p->maskSelected;if(strokeMask_&&(!l->mask||!l->mask->enabled))return true;if(!strokeMask_&&(l->group||!l->adjustmentJson.empty()))return true;
    auto visible=layers::entries(*p->document);if(std::none_of(visible.begin(),visible.end(),[&](const auto&item){return item.id==l->id&&item.visible;}))return true;
    if(p->document->selection&&(!p->document->selection->coverage||!p->document->selection->coverage->hasCoverage()))return true;
    try{
        try{ensureBrushGpu();}catch(const std::exception&e){statusBar()->showMessage(QString("Using software brush: ")+e.what());}
        auto settings=brushSettings_;settings.color={uint8_t(foreground_.red()),uint8_t(foreground_.green()),uint8_t(foreground_.blue())};settings.opacity*=foreground_.alphaF();settings.erase=tool_==Tool::Eraser&&!strokeMask_;if(strokeMask_){auto v=uint8_t(maskPaintWhite_?255:0);settings.color={v,v,v};settings.opacity=brushSettings_.opacity;}
        if(auto* size=findChild<QToolButton*>(pressureSizeControl))settings.pressureSize=size->isChecked();
        if(auto* opacity=findChild<QToolButton*>(pressureOpacityControl))settings.pressureOpacity=opacity->isChecked();
        if(!pressure){settings.pressureSize=false;settings.pressureOpacity=false;}
        const double strength=pressure.value_or(1);
        uint64_t remaining=100000000;
        uint64_t animationBudget=maxDocumentImagePixels;
        for(const auto&layer:p->document->layers)if(layer.id!=l->id){
            if(strokeMask_&&layer.mask&&layer.mask->raster)remaining-=uint64_t(layer.mask->raster->width)*layer.mask->raster->height;
            else if(!strokeMask_&&layer.raster)remaining-=uint64_t(layer.raster->width)*layer.raster->height;
        }
        if(!strokeMask_&&l->animation){
            for(const auto& layer:p->document->layers)if(layer.id!=l->id){
                if(layer.raster)animationBudget-=uint64_t(layer.raster->width)*layer.raster->height;
                if(layer.animation)for(size_t i=0;i<layer.animation->frames.size();++i)if(i!=layer.animation->selectedFrame){
                    const auto& raster=*layer.animation->frames[i].raster;
                    animationBudget-=uint64_t(raster.width)*raster.height;
                }
            }
        }
        if(!strokeMask_&&l->mask){uint64_t maskBudget=100000000;for(const auto&layer:p->document->layers)if(layer.id!=l->id&&layer.mask&&layer.mask->raster)maskBudget-=uint64_t(layer.mask->raster->width)*layer.mask->raster->height;remaining=std::min(remaining,maskBudget);}
        p->brushLayerId=l->id;
        const auto accelerator=(settings.pressureSize||settings.pressureOpacity||l->animation)?std::shared_ptr<graphics::D3D11BrushCoverage>{}:brushGpu_;
        stroke_=std::make_unique<graphics::GrowingBrushSession>(*l,settings,p->document->width,p->document->height,accelerator,p->document->selection?p->document->selection->coverage:nullptr,strokeMask_,remaining,graphics::GrowingTileCompositor{},animationBudget);
        if(p->canvas)p->canvas->setNavigatorDeferred(true);
        if(modifiers.testFlag(Qt::ShiftModifier)&&lastBrushPoint_&&lastBrushLayer_==l->id&&lastBrushMask_==strokeMask_){
            stroke_->begin(*lastBrushPoint_,strength);
            stroke_->append(point,strength);
        }else stroke_->begin(point,strength);
        publishBrush(stroke_->preview());
        lastBrushPoint_=point;lastBrushLayer_=l->id;lastBrushMask_=strokeMask_;
        refreshBrushControls();
        // The captured stroke locks the Layer appearance. A full refresh() would invalidate the whole composite.
        // A held opacity slider stays enabled: Qt releases a disabled slider, which would close its open edit.
        blend_->setEnabled(false);if(!opacity_->isSliderDown())opacity_->setEnabled(false);refreshOpacityPercent();
        if(commands_)commands_->refresh();
        if(p->canvas)p->canvas->update();
    }catch(const std::exception&e){if(stroke_||brushHistoryOpen_)pointerCancel();else{if(p){p->brushPreview.reset();p->brushLayerId.clear();}if(pointerOwner_==p)pointerOwner_=nullptr;}statusBar()->showMessage(e.what());}
    return true;
}
void MainWindow::publishBrush(std::shared_ptr<const graphics::GrowingBrushSnapshot> snapshot,bool finish){
    auto*p=current();if(!p||!p->document)return;
    if(!finish){p->brushPreview=std::move(snapshot);if(p->canvas)p->canvas->invalidateComposite();return;}
    auto layer=std::find_if(p->document->layers.begin(),p->document->layers.end(),[&](const Layer&l){return l.id==p->brushLayerId;});
    if(layer!=p->document->layers.end()&&snapshot->changed())*layer=snapshot->materializeLayer();
    p->brushPreview.reset();p->brushLayerId.clear();
}
ui::ViewportCompositeJob::Request MainWindow::viewportSnapshot(EditorProject& project,NativeCanvas::ViewportBounds bounds){
    ui::ViewportCompositeJob::Request request;
    request.owner=&project;
    request.x=bounds.x;request.y=bounds.y;request.width=bounds.width;
    request.height=bounds.height;request.units=bounds.units;
    if(tool_==Tool::Crop&&current()==&project)request.crop=cropDraft_;
    if(project.shapePreview){request.document=*project.shapePreview;request.noiseDraft=shapeDraftId_;}
    else if(auto preview=editPanelPreview(project))request.document=*preview;
    else{
        request.document=*project.document;
        if(project.blendPreview&&project.active==project.blendPreview->first){
            for(auto& layer:request.document.layers)
                if(layer.id==project.blendPreview->first){layer.blend=project.blendPreview->second;break;}
        }else if(project.textPreview)request.preview=project.textPreview;
        else if(project.gradientPreview)request.preview=project.gradientPreview->renderPreview();
        else if(project.retouchPreview)request.preview=project.retouchPreview;
        else if(project.brushPreview)request.preview=project.brushPreview->renderPreview();
    }
    return request;
}
void MainWindow::requestReduceNoise(EditorProject& project,const Document& document){
    // Dragging a layer moves it on every event; the render after the drop asks again.
    if(reduceNoiseJob_&&!(transformDrag_&&transformOwner_==&project))reduceNoiseJob_->request(&project,document);
}
void MainWindow::applyReduceNoise(const void* owner,ui::ReduceNoiseJob::State state,const QString& error){
    const auto message=QStringLiteral("Reducing noise…");
    if(state==ui::ReduceNoiseJob::State::Started){statusBar()->showMessage(message);return;}
    if(statusBar()->currentMessage()==message)statusBar()->clearMessage();
    if(state==ui::ReduceNoiseJob::State::Failed){statusBar()->showMessage(error);return;}
    if(state!=ui::ReduceNoiseJob::State::Finished)return;
    for(const auto& project:projects_)if(project.get()==owner&&project->canvas){
        project->canvas->invalidateComposite();project->canvas->update();project->canvas->scheduleNavigator();
    }
}
CompositeViewport MainWindow::brushViewport(EditorProject& project,double x,double y,double width,double height,double units){
    if(!project.document)return {};
    auto request=viewportSnapshot(project,{x,y,width,height,units,true});
    // A live stroke or preview changes on every event; its result is smoothed once it is committed.
    if(!request.preview&&!project.shapePreview)requestReduceNoise(project,request.document);
    if(request.crop){
        auto* cache=request.document==*project.document?&project.cropViewportCache:nullptr;
        return ui::renderCropViewport(request.document,*request.crop,x,y,width,height,units,std::move(request.preview),cache,{},true);
    }
    project.cropViewportCache={};
    project.composite.setDeferReduceNoise(true);
    project.composite.setNoiseDraft(request.noiseDraft);
    return project.composite.renderViewport(request.document,x,y,width,height,units,64,256,std::move(request.preview));
}
bool MainWindow::updateBrush(Point point,bool finish,double pressure,const std::vector<QPointF>& passed){
    if(!stroke_)return false;
    try{
        std::vector<Point> path;
        for(const auto& at:passed)path.push_back({at.x(),at.y()});
        path.push_back(point);
        stroke_->append(path,pressure);
        if(!finish){publishBrush(stroke_->preview());lastBrushPoint_=point;if(auto* view=canvas())view->update();return true;}
        auto snapshot=stroke_->commit();
        lastBrushPoint_=point;
        // A press that does not change pixels must not close another open edit.
        if(!snapshot->changed()){publishBrush(std::move(snapshot),true);stroke_.reset();refresh();return true;}
        const bool resumeOpacity=opacityOwner_&&opacityOwner_==pointerOwner_&&opacity_->isSliderDown();
        finishOpacityEdit();
        finishShapeStyleEdit();
        auto* project=pointerOwner_?pointerOwner_:current();
        if(!project||!project->document)throw std::runtime_error("Brush stroke has no document");
        // A stroke rebuilt at display resolution shares no pixels with the layer it replaces, so history holds
        // that whole layer for Undo. Allow it above the normal budget, as for a depth conversion, so trimming
        // keeps this step and the ones after it.
        std::size_t replacedBytes=0;
        const bool reduced=stroke_->reducedToDisplayResolution();
        if(reduced){
            const auto replaced=std::find_if(project->document->layers.begin(),project->document->layers.end(),[&](const Layer& l){return l.id==project->brushLayerId;});
            if(replaced!=project->document->layers.end()&&replaced->raster)replacedBytes=replaced->raster->tiles.size()*sizeof(Raster::Tile);
        }
        project->history.begin(tool_==Tool::Eraser?"Erase":"Brush",project->document,project->active);
        brushHistoryOpen_=true;
        if(replacedBytes)project->history.byteLimit=std::max(project->history.byteLimit,History::defaultByteLimit+replacedBytes);
        publishBrush(std::move(snapshot),true);
        stroke_.reset();
        project->history.end(project->document,project->active);
        brushHistoryOpen_=false;
        if(resumeOpacity){
            opacityPressUndoCount_=project->history.undoCount();
            project->history.begin("Layer Opacity",project->document,project->active);
            opacityOwner_=project;
        }
        refresh();
        if(reduced)statusBar()->showMessage("Stroke painted beyond the layer: the layer now uses the resolution it is displayed at. Undo restores the original.",8000);
    }catch(const std::exception&e){pointerCancel();statusBar()->showMessage(e.what());}
    return true;
}
void MainWindow::keyPressEvent(QKeyEvent*e){
    auto*focus=QApplication::focusWidget();if(qobject_cast<QLineEdit*>(focus)||qobject_cast<QAbstractSpinBox*>(focus)||qobject_cast<QTextEdit*>(focus)||qobject_cast<QPlainTextEdit*>(focus)){QMainWindow::keyPressEvent(e);return;}
    if(handleTextKey(e)){e->accept();return;}
    if(e->key()==Qt::Key_Escape&&editPanel_){cancelEditPanel();e->accept();return;}
    if(handleEditingKey(e))return;
    const bool brushTool=tool_==Tool::Brush||tool_==Tool::Eraser||tool_==Tool::SpotHealing||tool_==Tool::CloneStamp||tool_==Tool::Blur;
    if(brushTool&&!stroke_&&!retouch_&&(e->modifiers()==Qt::NoModifier||e->modifiers()==Qt::ShiftModifier)){
        double*radius=&brushSettings_.radius,*hardness=&brushSettings_.hardness;if(tool_==Tool::CloneStamp){radius=&cloneSettings_.radius;hardness=&cloneSettings_.hardness;}else if(tool_==Tool::Blur){radius=&blurSettings_.radius;hardness=&blurSettings_.hardness;}
        const int key=ui::brushSizeKey(*e);
        if(key!=-1){bool up=key==Qt::Key_BracketRight||key==Qt::Key_BraceRight;if(e->modifiers()==Qt::ShiftModifier||key==Qt::Key_BraceLeft||key==Qt::Key_BraceRight){if(pencilTool())return;double quarter=*hardness*4;*hardness=std::clamp(up?std::floor(quarter+.001)+1:std::ceil(quarter-.001)-1,0.,4.)/4;}else{double diameter=*radius*2;*radius=std::clamp(up?std::max(diameter+1,std::round(diameter*1.2)):std::min(diameter-1,std::round(diameter/1.2)),1.,2000.)/2;}refresh(false,false);return;}
    }
    const bool selectionTool=tool_==Tool::Marquee||tool_==Tool::Lasso||tool_==Tool::Polygon||tool_==Tool::Wand;
    const int typedDigit=ui::plainDigit(e);
    if(typedDigit>=0&&!stroke_&&!retouch_&&(brushTool||tool_==Tool::Gradient||((tool_==Tool::Move||(selectionTool&&!selectionGesture_.active()&&!movingSelection_))&&canEditLayers()))){
        const int digit=typedDigit;QElapsedTimer clock;clock.start();const auto now=clock.msecsSinceReference();int percent=digit?digit*10:100;if(opacityDigit_&&now-opacityDigit_->second<600){percent=std::max(1,opacityDigit_->first*10+digit);opacityDigit_.reset();}else opacityDigit_=std::pair{digit,now};double value=percent/100.;
        if(tool_==Tool::CloneStamp)cloneSettings_.opacity=value;else if(tool_==Tool::Blur)blurSettings_.opacity=value;else if(brushTool)brushSettings_.opacity=value;else if(tool_==Tool::Gradient){gradientSettings_.opacity=value;refreshGradient();}else{auto selected=layerSelection().ids;finishOpacityEdit();edit("Layer Opacity",[&](Document&d){for(auto&layer:d.layers)if(!layer.group&&std::find(selected.begin(),selected.end(),layer.id)!=selected.end())layer.opacity=value;});}refresh(false,false);return;
    }
    const auto plainModifiers=(e->key()==Qt::Key_Return||e->key()==Qt::Key_Enter)?e->modifiers()&~Qt::KeypadModifier:e->modifiers();
    if(plainModifiers==Qt::NoModifier){switch(e->key()){
        case Qt::Key_Tab:if(tool_==Tool::Wand){wandObjectMode_=!wandObjectMode_;refresh(false,false);statusBar()->showMessage(wandObjectMode_?"Object selection":"Magic wand");return;}break;
        case Qt::Key_Return:case Qt::Key_Enter:if(drawingOriginal_)applyGradient();else if(transformSession_)applyTransformSession();else if(tool_==Tool::Crop)applyCrop();else finishPolygon();return;
        case Qt::Key_Escape:pointerCancel();return;default:break;
    }}
    // Unmodified tool keys can reach the window without a QAction shortcut; dispatch them through the same remappable registry commands.
    const auto modifiers=e->modifiers()&~Qt::KeypadModifier;
    if(commands_&&(modifiers&~Qt::ShiftModifier)==Qt::NoModifier&&commands_->invokeShortcut(QKeySequence(QKeyCombination(modifiers,Qt::Key(e->key()))))){e->accept();return;}
    QMainWindow::keyPressEvent(e);
}
}
