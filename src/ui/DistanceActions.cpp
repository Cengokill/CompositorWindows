#include "MainWindow.h"
#include "editing_transform/TransformSessionState.h"
#include <QAction>
#include <QMenu>
#include <QSettings>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace compositor {
namespace {
constexpr auto distancesSetting="view/distances";
editing_transform::Rect boundsOf(const editing_transform::Corners& corners){
    double x0=corners[0].x,x1=x0,y0=corners[0].y,y1=y0;
    for(const auto point:corners){x0=std::min(x0,point.x);x1=std::max(x1,point.x);y0=std::min(y0,point.y);y1=std::max(y1,point.y);}
    return {x0,y0,x1-x0,y1-y0};
}
}

// View > Distances: the Move tool's pixel gaps, while a layer is dragged and with Ctrl held between drags.
// They are canvas overlay only and never reach the document, its history or an export.
void MainWindow::setupDistanceActions(QMenu* view){
    showDistances_=QSettings().value(distancesSetting,false).toBool();
    auto*item=action(view,"Distances",{},[this]{
        auto*toggle=findChild<QAction*>("viewDistances");if(!toggle)return;
        showDistances_=toggle->isChecked();
        QSettings().setValue(distancesSetting,showDistances_);
        if(!showDistances_&&canvas())canvas()->setDistanceLines({});
        refreshHoverDistances();
    });
    item->setObjectName("viewDistances");item->setCheckable(true);item->setChecked(showDistances_);
    item->setToolTip("Show pixel distances while moving layers, and to the layer under the pointer with Ctrl held");
}

void MainWindow::showMovingDistances(){
    auto*view=canvas();
    if(!view||!showDistances_||!transformDrag_||!transformSession_||transformDrag_->mode.kind!=editing_transform::ModeKind::Move)return;
    const auto& state=*transformSession_;
    if(state.pixels||state.maskOnly)return;
    std::vector<editing_transform::Rect> others;
    for(const auto& entry:editing_transform::visiblePlacements(state.original))
        if(std::find(state.ids.begin(),state.ids.end(),entry.id)==state.ids.end())others.push_back(editing_transform::bounds(entry.transform));
    const auto box=state.corners?boundsOf(*state.corners):editing_transform::bounds(state.draft);
    view->setDistanceLines(editing_transform::movingDistances(box,others,{double(state.original.width),double(state.original.height)}));
}

void MainWindow::hoverDistances(std::optional<QPointF> viewPoint,Qt::KeyboardModifiers modifiers){
    distanceHover_=viewPoint;distanceModifiers_=modifiers;
    refreshHoverDistances();
}

void MainWindow::refreshHoverDistances(){
    auto*view=canvas();
    // A drag owns the lines until it ends.
    if(!view||transformDrag_)return;
    view->setDistanceLines(hoverDistanceLines(*view));
}

std::vector<editing_transform::DistanceLine> MainWindow::hoverDistanceLines(const NativeCanvas& view){
    // Ctrl with Alt is AltGr, which types characters.
    if(!showDistances_||tool_!=Tool::Move||!distanceHover_||!distanceModifiers_.testFlag(Qt::ControlModifier)||distanceModifiers_.testFlag(Qt::AltModifier))return {};
    if(spaceHeld_||spaceDragging_||pointerOwner_||textSession_||view.pointerHeld())return {};
    const auto navigator=view.navigatorPlacement();
    if(!view.contentRect().contains(*distanceHover_)||(navigator.visible&&navigator.map.contains(*distanceHover_)))return {};
    auto*project=current();auto*layer=active();
    if(!project||!project->document||project->importing||project->projectBusy||!layer)return {};
    const auto selection=layerSelection();
    if(!layer->raster&&!layer->group&&selection.ids.size()<2&&!transformSession_)return {};
    std::optional<editing_transform::Rect> box;
    if(transformSession_&&transformOwner_==project&&transformSession_->corners)box=boundsOf(*transformSession_->corners);
    else if(const auto transform=selectedTransform())box=editing_transform::bounds(*transform);
    if(!box)return {};
    const auto& document=*project->document;
    std::unordered_set<std::string> held(selection.ids.begin(),selection.ids.end());held.insert(layer->id);
    for(const auto& id:std::vector<std::string>(held.begin(),held.end())){const auto children=layers::descendants(document,id);held.insert(children.begin(),children.end());}
    if(transformSession_&&transformOwner_==project)held.insert(transformSession_->ids.begin(),transformSession_->ids.end());
    const auto point=view.viewMapping().toDocument({distanceHover_->x(),distanceHover_->y()});
    editing_transform::Rect other{0,0,double(document.width),double(document.height)};
    const auto placements=editing_transform::visiblePlacements(document);
    for(auto it=placements.rbegin();it!=placements.rend();++it){
        if(held.contains(it->id))continue;
        const auto candidate=editing_transform::bounds(it->transform);
        if(point.x>=candidate.x&&point.y>=candidate.y&&point.x<candidate.x+candidate.width&&point.y<candidate.y+candidate.height){other=candidate;break;}
    }
    return editing_transform::distancesBetween(*box,other);
}
}
