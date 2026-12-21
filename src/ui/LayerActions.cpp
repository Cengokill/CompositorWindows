#include "MainWindow.h"
#include "EditPanelPlacement.h"
#include "LastFilterJob.h"
#include "LayerPanel.h"
#include "LayerPanelWidgets.h"
#include "PropertyControls.h"
#include "ToolbarControls.h"
#include "NumberScrub.h"
#include "LayerPanelTokens.h"
#include "LayerCopyCommit.h"
#include "graphics/Downsample.h"
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QLabel>
#include <QInputDialog>
#include <QStatusBar>
#include <QFileInfo>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QMenu>
#include <QStackedWidget>
#include <algorithm>
#include <new>
#include <unordered_set>

namespace compositor {
layers::SelectionState MainWindow::layerSelection()const{
    int index=tabs_->currentIndex();if(index<0||index>=int(projects_.size())||!projects_[index]->document)return {};
    const auto&p=*projects_[index];return layers::normalizeSelection(*p.document,{p.selected.empty()?std::vector<std::string>{p.active}:p.selected,p.active});
}
void MainWindow::applyLayerEdit(layers::EditResult result){
    if(!result.changed)return;edit(result.action.c_str(),[&](Document&d){d=std::move(result.document);current()->active=result.selection.primary;current()->selected=result.selection.ids;});
}
void MainWindow::newBlankLayer(){
    if(!canEditLayers())return;
    edit("New Blank Layer",[this](Document& document){
        Layer layer;layer.id=newId();layer.transform={0,0,double(document.width),double(document.height)};
        int number=1;while(std::any_of(document.layers.begin(),document.layers.end(),[&](const Layer& item){return item.name=="Layer "+std::to_string(number);}))++number;
        layer.name="Layer "+std::to_string(number);
        auto selected=std::find_if(document.layers.begin(),document.layers.end(),[&](const Layer& item){return item.id==current()->active;});
        size_t insertion=document.layers.size();
        if(selected!=document.layers.end()){
            insertion=size_t(selected-document.layers.begin())+1;layer.parentId=selected->group?selected->id:selected->parentId;
            if(selected->group){const auto children=layers::descendants(document,selected->id);for(size_t i=0;i<document.layers.size();++i)if(children.contains(document.layers[i].id))insertion=std::max(insertion,i+1);}
        }
        if(!layer.parentId.empty())current()->collapsedGroups.erase(layer.parentId);
        current()->active=layer.id;current()->selected={layer.id};current()->maskSelected=false;
        const auto id=layer.id;document.layers.insert(document.layers.begin()+insertion,std::move(layer));layers::adoptClipping(document,id);
    });
}
void MainWindow::finishVisibilitySwipe(){
    auto* owner=visibilityOwner_;visibilityOwner_=nullptr;
    if(owner){
        try{owner->history.end(owner->document,owner->active);}
        catch(...){
            if(auto snapshot=owner->history.cancel()){
                owner->document=std::move(snapshot->document);
                owner->active=std::move(snapshot->activeLayer);
                if(owner==current())refresh();
            }
            throw;
        }
        if(owner==current()){
            const auto title=owner->path.isEmpty()?owner->defaultTitle:QFileInfo(owner->path).fileName();
            tabs_->setTabText(tabs_->currentIndex(),title+(owner->history.modified()?" *":""));
            refreshHistoryChrome(owner);
            if(commands_)commands_->refresh();
        }
    }
}
void MainWindow::refreshLayerVisibility(EditorProject& project, const Layer& layer) {
    if(auto* panel=ui::LayerPanelController::find(layers_))panel->syncVisibilityChrome(layer.id,layer.visible);
    if(auto* view=project.canvas){
        const auto bounds=view->viewportBounds();
        const bool reduced=std::any_of(project.document->layers.begin(),project.document->layers.end(),[&](const Layer& item){
            // Large source reductions caused the measured input stalls.
            return bounds.valid&&(item.visible||item.id==layer.id)&&item.raster&&
                   std::max(item.raster->width,item.raster->height)>512&&item.transform.sampling!=Transform::Sampling::Nearest&&
                   graphics::DownsampleCache::levelFor(item.transform.width/(bounds.units*item.raster->width))>0;
        });
        view->updateLayerVisibilityComposite(reduced);
        view->scheduleNavigator();
        if(tool_==Tool::Move&&(transformControls_||transformSession_))view->setTransformOverlay(selectedTransform());
    }
    const auto state=commandState(&project);
    const auto transform=selectedTransform();
    if(transform){
        const double values[]{transform->x,transform->y,transform->width,transform->height,transform->rotation};
        showGeometry(values);
    }
    const bool geometryEditable=state.activeLayer&&ui::commandEnabled(ui::CommandGate::TransformDraft,state)&&
                          !project.importing&&!project.projectBusy&&(!transformSession_||!transformSession_->corners);
    enableGeometry(geometryEditable);
    updateTransformActions();
    if(brushPointer_)refreshBrushPointer();
    if(commands_)commands_->refresh();
}
void MainWindow::convertLayerDepth(layers::BitDepth depth){
    auto* project=current();
    const auto available=[&]{
        return project&&current()==project&&project->document&&canEditLayers()&&!selectionGesture_.active()&&
               layers::canConvertDepth(*project->document,layerSelection(),depth);
    };
    if(!available())return;
    const auto title=depth==layers::BitDepth::Sixteen?QStringLiteral("Convert to 16-Bit"):QStringLiteral("Convert to 8-Bit");
    if(depth==layers::BitDepth::Eight){
        const auto targets=layers::depthTargets(*project->document,layerSelection());
        const bool clips=std::any_of(project->document->layers.begin(),project->document->layers.end(),[&](const Layer& layer){
            return layer.deep&&layer.deep->isHdr()&&std::find(targets.begin(),targets.end(),layer.id)!=targets.end();
        });
        if(clips){
            // Nothing pending is committed before this answer, so Cancel leaves the project as it was.
            QMessageBox confirmation(QMessageBox::Question,title,"Values brighter than white and negative colors will be clipped. This conversion can be undone.",QMessageBox::Ok|QMessageBox::Cancel,this);
            confirmation.setProperty("studioChrome",true);confirmation.setDefaultButton(QMessageBox::Cancel);
            if(confirmation.exec()!=QMessageBox::Ok||!available())return;
        }
    }
    finishOpacityEdit();if(textSession_)finishText();pointerCancel();
    if(!available())return;
    try{
        auto result=layers::convertDepth(*project->document,layerSelection(),depth);
        // The 16-bit samples this edit drops, or adds and then undoes, are held by history alone. Allow one
        // conversion above the normal budget so trimming keeps this step and the ones before it.
        std::unordered_set<const DeepImage*> counted;std::size_t bytes=0;
        for(std::size_t i=0;i<result.document.layers.size();++i){
            const auto& before=project->document->layers[i].deep;const auto& after=result.document.layers[i].deep;
            if(before!=after)for(const auto* deep:{before.get(),after.get()})
                if(deep&&counted.insert(deep).second)bytes+=deep->samples.size()*sizeof(std::uint16_t);
        }
        project->history.byteLimit=std::max(project->history.byteLimit,History::defaultByteLimit+bytes);
        applyLayerEdit(std::move(result));
    }
    catch(const std::bad_alloc&){QMessageBox::critical(this,title,"Not enough memory to convert these layers. Select fewer layers and try again.");}
    catch(const std::exception& error){QMessageBox::critical(this,title,QString::fromUtf8(error.what()));}
}
void MainWindow::layerCommand(int command){
    if(command==14){
        auto* p=current();auto* layer=active();if(!canEditLayers()||!p||!layer||!layer->deep||!layer->deep->isHdr()||layerSelection().ids.size()!=1)return;
        QMessageBox confirmation(QMessageBox::Question,"Convert HDR to 16-Bit","Values brighter than white and negative colors will be clipped. This conversion can be undone.",QMessageBox::Ok|QMessageBox::Cancel,this);confirmation.setProperty("studioChrome",true);confirmation.setDefaultButton(QMessageBox::Cancel);if(confirmation.exec()!=QMessageBox::Ok)return;
        const auto original=*layer;QPointer<NativeCanvas> token=p->canvas;ui::LastFilterJob::Host host;
        host.settled=[this,token]{if(!token)return;for(auto& project:projects_)if(project->canvas==token){project->projectBusy=false;refresh(false,false);break;}};
        host.error=[this](const QString& error){QMessageBox::critical(this,"Convert HDR to 16-Bit",error);};
        host.commit=[this,p,token,original](Layer converted){if(!token||current()!=p||p->canvas!=token||!p->document)return;auto target=std::find_if(p->document->layers.begin(),p->document->layers.end(),[&](const Layer& l){return l.id==original.id;});if(target==p->document->layers.end()||*target!=original)return;edit("Convert HDR to 16-Bit",[&](Document&){*target=std::move(converted);});};
        p->projectBusy=true;refresh(false,false);
        try{new ui::LastFilterJob([original](std::function<bool()> cancelled){auto layer=original;layer.deep=hdrTo16Bit(*original.deep,cancelled);layer.raster=rasterFromDeep(*layer.deep);return layer;},std::move(host),this,p,"Converting HDR pixels…");}
        catch(...){p->projectBusy=false;refresh(false,false);throw;}return;
    }
    if(command==16||command==17){convertLayerDepth(command==16?layers::BitDepth::Sixteen:layers::BitDepth::Eight);return;}
    applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();pointerCancel();
    auto*p=current();if(!p||!p->document)return;const auto&d=*p->document;auto selection=layerSelection();
    switch(command){
        case 0:applyLayerEdit(layers::addGroup(d,selection));break;
        case 1:applyLayerEdit(layers::group(d,selection));break;
        case 2:applyLayerEdit(layers::moveOut(d,selection));break;
        case 3:applyLayerEdit(layers::duplicateLayer(d,selection,p->active));break;
        case 4:applyLayerEdit(layers::moveSibling(d,selection,1));break;
        case 5:applyLayerEdit(layers::moveSibling(d,selection,-1));break;
        case 6:{auto plan=layers::deletionPlan(d,selection);auto mode=layers::DeleteMode::Bake;
            if(!plan.dependents.empty()){QMessageBox box(QMessageBox::Question,"Delete Layers","Other layers use the selected layers as clipping sources.",QMessageBox::Cancel,this);auto*bake=box.addButton("Bake Appearance",QMessageBox::AcceptRole);auto*release=box.addButton("Remove Clipping Links",QMessageBox::DestructiveRole);box.exec();if(box.clickedButton()==bake)mode=layers::DeleteMode::Bake;else if(box.clickedButton()==release)mode=layers::DeleteMode::RemoveLinks;else return;}
            applyLayerEdit(layers::erase(d,selection,mode));break;}
        case 7:applyLayerEdit(layers::toggleSelectedClipping(d,selection));break;
        case 8:mergeLayers();break;
        case 15:exportLayers();break;
        case 9:{
            QStringList titles{"New Project"};std::vector<QPointer<QObject>> identities{nullptr};
            for(int i=0;i<int(projects_.size());++i)if(projects_[i].get()!=p&&!projects_[i]->importing&&!projects_[i]->projectBusy){identities.push_back(projects_[i]->canvas);titles.append(tabs_->tabText(i));}
            QInputDialog dialog(this);dialog.setWindowTitle("Copy Layer to Project");dialog.setLabelText("Destination project");dialog.setComboBoxItems(titles);dialog.setComboBoxEditable(false);
            auto* choices=dialog.findChild<QComboBox*>();if(!choices)throw std::runtime_error("Copy destination control is unavailable");
            for(int i=0;i<int(identities.size());++i)choices->setItemData(i,QVariant::fromValue(identities[size_t(i)].data()));
            if(dialog.exec()!=QDialog::Accepted)return;
            auto* identity=choices->currentData().value<QObject*>();EditorProject* target=nullptr;
            if(identity){if(choices->currentIndex()<1||identities[size_t(choices->currentIndex())].data()!=identity)return;for(auto& project:projects_)if(project->canvas==identity){target=project.get();break;}if(!target||target->importing||target->projectBusy)return;}
            else{if(choices->currentIndex()!=0)return;target=&addEmptyProject(false);}
            const bool first=!target->document;Document destination;
            if(target->document)destination=*target->document;
            else{destination.id=newId();destination.width=d.width;destination.height=d.height;Layer blank;blank.id=newId();blank.name="Layer 1";blank.transform={0,0,double(d.width),double(d.height)};destination.layers.push_back(blank);}
            auto result=layers::copySubtree(d,p->active,destination);
            ui::commitPreparedLayerCopy(*target,target->document,target->active,result.edit);
            for(int i=0;i<int(projects_.size());++i)if(projects_[i].get()==target)tabs_->setCurrentIndex(i);refresh();if(first)target->canvas->fit();break;
        }
        case 10:QTimer::singleShot(0,this,[this]{if(auto*item=layers_->currentItem())layers_->editItem(item,0);});break;
        case 11:{
            auto toggled=layers::toggleSelectedVisibility(d,selection);if(!toggled.changed)break;
            std::vector<std::pair<std::string,bool>> changes;
            for(std::size_t i=0;i<d.layers.size();++i)if(d.layers[i].visible!=toggled.document.layers[i].visible)changes.emplace_back(d.layers[i].id,toggled.document.layers[i].visible);
            edit(toggled.action.c_str(),[&](Document& document){document=std::move(toggled.document);},false);
            if(auto* panel=ui::LayerPanelController::find(layers_))for(const auto& [id,visible]:changes)panel->syncVisibilityChrome(id,visible);
        }break;
        case 12:applyLayerEdit(layers::releaseSelectedClipping(d,selection));break;
        case 13:applyLayerEdit(layers::ungroup(d,selection));break;
    }
}
void MainWindow::setupLayerActions(){
    QMenu*menu=nullptr;for(auto*a:menuBar()->actions())if(a->text()=="&Layer")menu=a->menu();if(!menu)return;
    action(menu,"New Group",{},[this]{layerCommand(0);});action(menu,"Group Selected",QKeySequence("Ctrl+G"),[this]{layerCommand(1);});action(menu,"Ungroup",QKeySequence("Shift+Ctrl+G"),[this]{layerCommand(13);});action(menu,"Move Out of Group",{},[this]{layerCommand(2);});
    action(menu,"Text Layer…",{},[this]{if(!current()||!current()->document)return;selectTool(Tool::Text);beginText({32,32},true);});
    action(menu,"Create / Release Clipping Mask",QKeySequence("Ctrl+Alt+G"),[this]{layerCommand(7);});action(menu,"Merge Layers",QKeySequence("Ctrl+E"),[this]{layerCommand(8);});action(menu,"Copy Layer to Project…",{},[this]{layerCommand(9);});
    action(menu,"Convert HDR to 16-Bit…",{},[this]{layerCommand(14);});
    action(menu,"Convert to 16-Bit",{},[this]{layerCommand(16);});action(menu,"Convert to 8-Bit",{},[this]{layerCommand(17);});
    ui::LayerPanelController::Host host;
    host.dragOwner=[this]()->QObject*{auto*p=current();return p?p->canvas:nullptr;};
    host.deliverExternalDrop=[this](const QMimeData* mime,QPoint global,Qt::KeyboardModifiers modifiers,bool drop){
        const QPoint where=mapFromGlobal(global);
        if(!drop){QDragMoveEvent event(where,Qt::CopyAction|Qt::MoveAction,mime,Qt::LeftButton,modifiers);acceptWorkspaceDrag(&event,where);return event.isAccepted();}
        QDropEvent event(where,Qt::CopyAction|Qt::MoveAction,mime,Qt::LeftButton,modifiers);dropEvent(&event);return event.isAccepted();
    };
    host.incomingLayerDrop=[this](const QMimeData* mime,const std::string& target,ui::DropZone zone,bool perform){
        if(!canAcceptIncomingLayer(mime))return false;
        if(!perform)return true;
        layers::Placement placement;
        const auto& layers=current()->document->layers;
        const auto found=std::find_if(layers.begin(),layers.end(),[&](const Layer& layer){return layer.id==target;});
        if(zone==ui::DropZone::IntoGroup){if(found==layers.end()||!found->group)return false;placement.parent=target;}
        else if(zone==ui::DropZone::Above&&found!=layers.end()){placement.parent=found->parentId;placement.above=target;}
        else{placement.atBottom=true;placement.parent=target;}
        return receiveLayerDrop(mime,{},{},&placement);
    };
    host.prepare=[this]{if(refreshing_)return;applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();finishOpacityEdit();pointerCancel();};
    host.state=[this]{auto*p=current();return ui::PanelState{p&&p->document?&*p->document:nullptr,layerSelection(),p&&p->maskSelected,p?p->collapsedGroups:std::unordered_set<std::string>{}};};
    host.select=[this](layers::SelectionState selection,bool mask){auto*p=current();if(refreshing_||!p||!p->document||p->importing||p->projectBusy||selection.ids.empty())return;selection=layers::normalizeSelection(*p->document,std::move(selection));p->active=selection.primary;p->selected=selection.ids;p->maskSelected=mask&&selection.ids.size()==1&&active()&&active()->mask.has_value();refresh(false,false);if(auto*c=ui::LayerPanelController::find(layers_))c->updateSelection();};
    host.commit=[this](layers::EditResult result,bool mask){if(auto*p=current()){p->maskSelected=mask;applyLayerEdit(std::move(result));}};
    host.collapse=[this](const std::string& id,bool collapsed){auto*p=current();if(!p||!p->document)return;if(collapsed){auto children=layers::descendants(*p->document,id);if(children.contains(p->active)){p->active=id;p->selected={id};p->maskSelected=false;}p->collapsedGroups.insert(id);}else p->collapsedGroups.erase(id);if(auto*c=ui::LayerPanelController::find(layers_))c->updateSelection();};
    host.layerCommand=[this](int command){layerCommand(command);};host.maskCommand=[this](int command){maskCommand(command);};host.loadSelection=[this](const std::string&id,bool mask,Qt::KeyboardModifiers modifiers){loadLayerSelection(id,mask,modifiers);};host.error=[this](const QString& error){statusBar()->showMessage(error);};
    host.canEdit=[this]{return canEditLayers();};
    host.targetEnabled=[this]{auto* project=current();if(!project||!project->document)return false;const auto state=commandState(project);return !state.modalDialog&&!state.projectBusy&&!state.importing;};
    host.selectTarget=[this](const std::string& id,bool mask){selectLayerTarget(id,mask);};
    host.beginVisibilitySwipe=[this](const std::string& id)->std::optional<bool>{
        if(!canEditLayers())return {};finishVisibilitySwipe();finishOpacityEdit();
        auto* project=current();auto& document=*project->document;
        auto found=std::find_if(document.layers.begin(),document.layers.end(),[&](const Layer& layer){return layer.id==id;});if(found==document.layers.end())return {};
        const bool visible=!found->visible;
        project->history.begin(visible?"Show Layer":"Hide Layer",project->document,project->active);
        visibilityOwner_=project;
        found->visible=visible;
        refreshLayerVisibility(*project,*found);
        return visible;
    };
    host.setVisibilityInSwipe=[this](const std::string& id,bool visible){
        if(!visibilityOwner_||!visibilityOwner_->document)return;
        auto& layers=visibilityOwner_->document->layers;
        const auto found=std::find_if(layers.begin(),layers.end(),[&](const Layer& layer){return layer.id==id;});
        if(found==layers.end()||found->visible==visible)return;
        found->visible=visible;
        if(visibilityOwner_==current())refreshLayerVisibility(*visibilityOwner_,*found);
    };
    host.endVisibilitySwipe=[this]{finishVisibilitySwipe();};
    new ui::LayerPanelController(layers_,std::move(host));
    disconnect(layers_,&QTreeWidget::itemChanged,this,nullptr);
    connect(layers_,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int column){
        auto* owner=current();if(refreshing_||column!=0||!item||!owner||!owner->document||!canEditLayers())return;
        const auto id=item->data(0,Qt::UserRole).toString().toStdString();
        const auto name=item->text(0).trimmed().toStdString();const bool visible=item->checkState(0)==Qt::Checked;
        const auto documentId=owner->document->id;QPointer<NativeCanvas> token=owner->canvas;
        // A refresh rebuilds the tree. Qt still accesses the item after emitting
        // itemChanged from setData, so retain values and finish that call first.
        QTimer::singleShot(0,this,[this,owner,token,documentId,id,name,visible]{
            if(!token||current()!=owner||!owner->document||owner->document->id!=documentId||!canEditLayers())return;
            try{
                auto found=std::find_if(owner->document->layers.begin(),owner->document->layers.end(),[&](const Layer& layer){return layer.id==id;});
                if(found==owner->document->layers.end())return;
                const bool renamed=!name.empty()&&name!=found->name;if(!renamed&&visible==found->visible)return;
                applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();pointerCancel();
                const bool visibilityOnly=!renamed;edit(renamed?"Rename Layer":"Layer Visibility",[&](Document& document){for(auto& layer:document.layers)if(layer.id==id){layer.visible=visible;if(!name.empty())layer.name=name;}},!visibilityOnly);if(visibilityOnly)if(auto* panel=ui::LayerPanelController::find(layers_))panel->syncVisibilityChrome(id,visible);
            }catch(const std::exception& error){statusBar()->showMessage(QString::fromUtf8(error.what()));}
        });
    });
    connect(layers_,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem*item,int column){if(!item||column!=0)return;const auto id=item->data(0,Qt::UserRole).toString().toStdString();selectLayerTarget(id,false);if(active()&&!active()->adjustmentJson.empty())adjust({},true,true);else if(auto* current=layers_->currentItem())layers_->editItem(current,0);});
    auto*masks=menu->addMenu("Mask");masks->setObjectName("layerMaskMenu");
    struct Entry{const char* text;const char* name;ui::MaskCommand command;};
    for(const auto& entry:std::vector<Entry>{{"Add White Mask (Reveal Selection)","maskAddReveal",ui::MaskCommand::AddReveal},{"Add Black Mask (Hide Selection)","maskAddHide",ui::MaskCommand::AddHide},{"Reveal All","maskRevealAll",ui::MaskCommand::RevealAll},{"Hide All","maskHideAll",ui::MaskCommand::HideAll},{"Enable / Disable Mask","maskToggleEnabled",ui::MaskCommand::ToggleEnabled},{"Link / Unlink Mask","maskToggleLink",ui::MaskCommand::ToggleLink},{"Delete Mask","maskDelete",ui::MaskCommand::Delete},{"Edit Image","maskEditImage",ui::MaskCommand::EditImage},{"Edit Mask","maskEditMask",ui::MaskCommand::EditMask},{"Select Image Alpha","maskLoadAlpha",ui::MaskCommand::LoadAlpha},{"Select Mask Black Areas","maskLoadBlack",ui::MaskCommand::LoadBlack}}){auto*a=action(masks,entry.text,{},[this,command=entry.command]{maskCommand(int(command));});a->setObjectName(entry.name);a->setProperty("maskCommand",int(entry.command));}

    setupLayerFooter();
}
void MainWindow::editLayerEffect(int kind){
    auto* project=current();if(!project||!project->document||!canEditLayers())return;
    const auto id=project->active;if(id.empty())return;
    auto locate=[&]()->Layer*{auto found=std::find_if(project->document->layers.begin(),project->document->layers.end(),[&](const Layer& layer){return layer.id==id;});return found==project->document->layers.end()||found->group?nullptr:&*found;};
    auto* layer=locate();if(!layer)return;
    const Document original=*project->document;
    const char* titles[]={"Stroke","Drop Shadow","Color Overlay","Inner Shadow","Outer Glow","Inner Glow"};
    QDialog dialog(this);dialog.setWindowTitle(titles[std::clamp(kind,0,5)]);dialog.setObjectName("layerEffectDialog");
    auto* form=new QFormLayout(&dialog);
    auto* enabled=new QCheckBox("Enabled",&dialog);enabled->setChecked(true);
    auto* opacity=new ui::PropertyNumber;ui::styleAsPanelNumberField(opacity);opacity->setAccessibleName("Opacity");opacity->setRange(0,1);opacity->setSingleStep(.05);opacity->setDecimals(2);
    auto* size=new ui::PropertyNumber;ui::styleAsPanelNumberField(size);size->setAccessibleName("Size");size->setRange(0,250);size->setDecimals(1);size->setSuffix(" px");
    auto* angle=new ui::PropertyNumber;ui::styleAsPanelNumberField(angle);angle->setAccessibleName("Angle");angle->setRange(-360,360);angle->setDecimals(1);angle->setSuffix(QString::fromUtf8(" \xc2\xb0"));
    auto* distance=new ui::PropertyNumber;ui::styleAsPanelNumberField(distance);distance->setAccessibleName("Distance");distance->setRange(0,30000);distance->setDecimals(1);distance->setSuffix(" px");
    auto* position=new ui::CapsuleDropdown(&dialog);position->useGlassPopup();position->addItems({"Outside","Center","Inside"});
    auto* blend=new ui::CapsuleDropdown(&dialog);blend->useGlassPopup();for(const char* name:blendNames)blend->addItem(name);
    auto* colorButton=new ui::ColorWell;colorButton->setObjectName("layerEffectColor");colorButton->setAccessibleName("Effect color");colorButton->setFixedSize(colorButton->sizeHint());
    Pixel color{0,0,0,255};
    if(kind==0){enabled->setChecked(layer->effects.stroke.enabled||!layer->effects.specified);size->setValue(layer->effects.stroke.size);position->setCurrentIndex(layer->effects.stroke.position);color=layer->effects.stroke.color;}
    else if(kind==1||kind==3){auto& shadow=kind==1?layer->effects.dropShadow:layer->effects.innerShadow;enabled->setChecked(shadow.enabled||!layer->effects.specified);opacity->setValue(shadow.opacity);angle->setValue(shadow.angle);distance->setValue(shadow.distance);size->setValue(shadow.size);blend->setCurrentIndex(int(shadow.blend));color=shadow.color;}
    else if(kind==4||kind==5){auto& glow=kind==4?layer->effects.outerGlow:layer->effects.innerGlow;enabled->setChecked(glow.enabled||!layer->effects.specified);opacity->setValue(glow.opacity);size->setValue(glow.size);blend->setCurrentIndex(int(glow.blend));color=glow.color;}
    else{enabled->setChecked(layer->effects.colorOverlay.enabled||!layer->effects.specified);opacity->setValue(layer->effects.colorOverlay.opacity);blend->setCurrentIndex(int(layer->effects.colorOverlay.blend));color=layer->effects.colorOverlay.color;}
    auto paint=[&]{const QColor shown(color.r,color.g,color.b);colorButton->setColor(shown);colorButton->setToolTip(shown.name());colorButton->setAccessibleDescription(shown.name());};
    paint();
    auto republish=[&]{
        layer=locate();if(!layer)return;
        layer->effects.specified=true;
        if(kind==0){layer->effects.stroke.enabled=enabled->isChecked();layer->effects.stroke.size=size->value();layer->effects.stroke.position=position->currentIndex();layer->effects.stroke.color=color;}
        else if(kind==1||kind==3){auto& shadow=kind==1?layer->effects.dropShadow:layer->effects.innerShadow;shadow.enabled=enabled->isChecked();shadow.opacity=opacity->value();shadow.angle=angle->value();shadow.distance=distance->value();shadow.size=size->value();shadow.blend=Blend(blend->currentIndex());shadow.color=color;}
        else if(kind==4||kind==5){auto& glow=kind==4?layer->effects.outerGlow:layer->effects.innerGlow;glow.enabled=enabled->isChecked();glow.opacity=opacity->value();glow.size=size->value();glow.blend=Blend(blend->currentIndex());glow.color=color;}
        else{layer->effects.colorOverlay.enabled=enabled->isChecked();layer->effects.colorOverlay.opacity=opacity->value();layer->effects.colorOverlay.blend=Blend(blend->currentIndex());layer->effects.colorOverlay.color=color;}
        if(textSession_&&textSession_->owner==project&&textSession_->layerId==id)publishTextEdit();
        else refresh(true,false);
    };
    form->setContentsMargins(18,16,18,16);form->setHorizontalSpacing(16);form->setVerticalSpacing(10);form->setLabelAlignment(Qt::AlignLeft|Qt::AlignVCenter);
    form->addRow(enabled);
    auto numberRow=[&](const char* text,QDoubleSpinBox* field){auto* name=ui::makeCaption(text);name->setMinimumHeight(ui::layer_panel::controlHeight);ui::attachScrub(name,field);form->addRow(name,field);};
    if(kind!=0)numberRow("Opacity",opacity);
    if(kind!=2)numberRow("Size",size);
    if(kind==1||kind==3){numberRow("Angle",angle);numberRow("Distance",distance);}
    if(kind==0)form->addRow(ui::makeCaption("Position"),position);
    if(kind!=0)form->addRow(ui::makeCaption("Blend"),blend);
    form->addRow(ui::makeCaption("Color"),colorButton);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);form->addRow(buttons);
    ui::markDialogPill(buttons->button(QDialogButtonBox::Ok),true);ui::markDialogPill(buttons->button(QDialogButtonBox::Cancel));
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(enabled,&QCheckBox::toggled,&dialog,republish);connect(opacity,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,republish);connect(size,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,republish);connect(angle,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,republish);connect(distance,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,republish);connect(position,&QComboBox::currentIndexChanged,&dialog,republish);connect(blend,&QComboBox::currentIndexChanged,&dialog,republish);
    connect(colorButton,&QAbstractButton::clicked,&dialog,[&]{auto chosen=QColorDialog::getColor(QColor(color.r,color.g,color.b),&dialog,"Effect Color");if(!chosen.isValid())return;color={uint8_t(chosen.red()),uint8_t(chosen.green()),uint8_t(chosen.blue()),255};paint();republish();});
    republish();
    ui::placeEditPanel(&dialog,project->canvas);
    const int answer=dialog.exec();
    ui::rememberEditPanel(&dialog);
    if(answer!=QDialog::Accepted){*project->document=original;if(textSession_&&textSession_->owner==project&&textSession_->layerId==id)publishTextEdit();else refresh(false,false);return;}
    project->history.begin(titles[std::clamp(kind,0,5)],original,project->active);project->history.end(project->document,project->active);refresh();
}
void MainWindow::refreshLayerPanel(){
    if(auto* controller=ui::LayerPanelController::find(layers_))controller->rebuild();
    auto* stack=findChild<QStackedWidget*>("layerListStack");
    auto* empty=dynamic_cast<ui::EmptyState*>(findChild<QWidget*>("layerEmptyState"));
    if(!stack||!empty)return;
    const auto* project=current();
    const bool hasLayers=project&&project->document&&!project->document->layers.empty();
    empty->setDetail(project&&project->document?"Import a file or add a blank layer.":"Create a canvas or import a file.");
    stack->setCurrentWidget(hasLayers?static_cast<QWidget*>(layers_):static_cast<QWidget*>(empty));
}
}
