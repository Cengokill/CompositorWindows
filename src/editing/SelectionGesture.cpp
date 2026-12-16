// Adapted from Selection.swift:128-228 and EditorCanvas.swift:1583-1690.
// Copyright (c) 2026 Wonder Assembly LLC; MIT notice in graphics/upstream/LICENSE.
#include "SelectionGesture.h"
#include <algorithm>
#include <cmath>

namespace compositor::editing {
namespace {
bool finite(Point p){return std::isfinite(p.x)&&std::isfinite(p.y);}
Rect pointBounds(const std::vector<Point>& points){
    if(points.empty())return {};
    double x0=points.front().x,x1=x0,y0=points.front().y,y1=y0;
    for(auto p:points){x0=std::min(x0,p.x);x1=std::max(x1,p.x);y0=std::min(y0,p.y);y1=std::max(y1,p.y);}
    return {x0,y0,x1-x0,y1-y0};
}
SelectionOutline draftOutline(const LassoDraft& draft,bool aa){
    if(draft.kind==LassoKind::Ellipse&&draft.points.size()==4)return SelectionOutline::ellipse(pointBounds(draft.points),aa);
    return SelectionOutline::polygon(draft.points,aa);
}
// The side of the press the drag is on, not the distance: from the center, every corner is equally far.
Point dragOutCorner(Point anchor,Point dragged,Rect box){
    return {dragged.x<anchor.x?box.x:box.x+box.width,dragged.y<anchor.y?box.y:box.y+box.height};
}
}
void SelectionGesture::begin(Point point,LassoKind kind,SelectionMode mode,bool shift){
    if(!finite(point))return;
    const bool box=kind==LassoKind::Rectangle||kind==LassoKind::Ellipse;
    if(box)point={std::round(point.x),std::round(point.y)};
    LassoDraft draft;draft.kind=kind;draft.mode=mode;if(box)draft.anchor=point;
    appendLassoPoint(draft.points,point);draft_=std::move(draft);viewDistances_.assign(1,0);
    constrainArmed_=!shift;marqueeDragPoint_.reset();marqueeMove_.reset();
}
bool SelectionGesture::marquee()const{return draft_&&(draft_->kind==LassoKind::Rectangle||draft_->kind==LassoKind::Ellipse);}
SelectionMode SelectionGesture::cursorMode(bool shift,bool option,SelectionMode choice)const{return draft_?draft_->mode:selectionMode(shift,option,choice);}
void SelectionGesture::move(Point point,bool shift){
    if(!draft_||!finite(point))return;
    if(marquee()){
        if(!shift)constrainArmed_=true;
        if(marqueeMove_){
            const Point step{std::round(point.x-marqueeMove_->pointer.x),std::round(point.y-marqueeMove_->pointer.y)};
            const auto moved=[step](Point p){return Point{p.x+step.x,p.y+step.y};};
            draft_->anchor=moved(marqueeMove_->anchor);draft_->points=marqueeMove_->points;
            for(auto& corner:draft_->points)corner=moved(corner);
            // A later Shift change reshapes from the moved corner, not from where it was drawn.
            if(marqueeMove_->dragPoint)marqueeDragPoint_=moved(*marqueeMove_->dragPoint);
            return;
        }
        marqueeDragPoint_=point;dragMarquee(point,constrainArmed_&&shift,false);
    }else if(draft_->kind==LassoKind::Polygonal)moveCursor(point);
    else extend(point);
}
void SelectionGesture::moveCursor(std::optional<Point> point){if(draft_&&(!point||finite(*point)))draft_->cursor=point;}
void SelectionGesture::modifiersChanged(bool shift){
    if(!marquee()||!marqueeDragPoint_)return;
    // The stored corner is not a pointer position, so a moving box keeps its shape.
    if(marqueeMove_){if(!shift)constrainArmed_=true;}else move(*marqueeDragPoint_,shift);
}
void SelectionGesture::beginMarqueeMove(Point pointer){
    if(!marquee()||!draft_->anchor||marqueeMove_||!finite(pointer))return;
    marqueeMove_=MarqueeMove{pointer,*draft_->anchor,draft_->points,marqueeDragPoint_};
}
PolygonPressResult SelectionGesture::polygonPress(Point point,double distance){
    if(!draft_||draft_->kind!=LassoKind::Polygonal||!finite(point))return PolygonPressResult::Ignored;
    const bool valid=std::isfinite(distance)&&distance>=0;
    const bool leftStart=std::any_of(viewDistances_.begin(),viewDistances_.end(),[](double d){return d>8;});
    if(draft_->points.size()>=3&&valid&&distance<=8&&leftStart)return PolygonPressResult::FinishRequested;
    if(!extend(point))return PolygonPressResult::Ignored;
    viewDistances_.resize(draft_->points.size()-1,0);viewDistances_.push_back(valid?distance:0);
    return PolygonPressResult::Extended;
}
bool SelectionGesture::extend(Point point){return draft_&&appendLassoPoint(draft_->points,point);}
void SelectionGesture::dragMarquee(Point point,bool square,bool fromCenter){
    if(!marquee()||!draft_->anchor||!finite(point))return;
    const auto r=dragBox(*draft_->anchor,point,square,fromCenter);
    draft_->points={{r.x,r.y},{r.x+r.width,r.y},{r.x+r.width,r.y+r.height},{r.x,r.y+r.height}};
}
void SelectionGesture::removeLast(){if(!draft_)return;draft_->points.pop_back();if(viewDistances_.size()>draft_->points.size())viewDistances_.resize(draft_->points.size());if(draft_->points.empty())cancel();}
void SelectionGesture::cancel(){draft_.reset();marqueeDragPoint_.reset();marqueeMove_.reset();constrainArmed_=false;viewDistances_.clear();}
void SelectionGesture::interrupt(){if(draft_&&draft_->kind!=LassoKind::Polygonal)cancel();}
SelectionOutline SelectionGesture::outline(bool aa)const{return draft_?draftOutline(*draft_,aa):SelectionOutline();}
std::optional<SelectionGestureResult> SelectionGesture::finish(const std::optional<SelectionOutline>& current,int width,int height,bool aa){
    if(!draft_)return {};
    const auto saved=std::move(*draft_);cancel();
    const auto shape=draftOutline(saved,aa);
    if((saved.points.size()<3&&saved.kind!=LassoKind::Ellipse)||shape.bounds().empty()){
        if(saved.mode==SelectionMode::Replace)return SelectionGestureResult{{},"Deselect",current.has_value()};
        return SelectionGestureResult{current,{},false};
    }
    if(!current&&(saved.mode==SelectionMode::Subtract||saved.mode==SelectionMode::Intersect))return SelectionGestureResult{current,{},false};
    const auto name=saved.kind==LassoKind::Freehand?"Lasso":saved.kind==LassoKind::Polygonal?"Polygonal Lasso":saved.kind==LassoKind::Ellipse?"Elliptical Marquee":"Rectangular Marquee";
    return SelectionGestureResult{applySelection(current,shape,saved.mode,width,height,aa),name,true};
}
Point selectionMoveOffset(Point start,Point current,bool shift){
    if(!finite(start)||!finite(current))return {};
    Point offset{current.x-start.x,current.y-start.y};
    if(shift){if(std::abs(offset.x)>=std::abs(offset.y))offset.y=0;else offset.x=0;}
    return offset;
}
Point selectionAutoscrollDelta(Rect visible,Point point){
    if(!finite(point)||!finite({visible.x,visible.y})||!finite({visible.width,visible.height})||visible.empty())return {};
    const auto speed=[](double past){return past<=0?0:std::min(40.,2+past*.4);};
    return {speed(visible.x+12-point.x)-speed(point.x-(visible.x+visible.width-12)),
        speed(visible.y+12-point.y)-speed(point.y-(visible.y+visible.height-12))};
}
std::optional<SelectionStatusSize> marqueeDraftSize(const std::optional<LassoDraft>& draft){
    if(!draft||!draft->anchor||draft->points.size()!=4)return {};
    const auto box=pointBounds(draft->points);
    return SelectionStatusSize{int(std::lround(box.width)),int(std::lround(box.height))};
}
std::optional<DragOutSize> boxDragOutSize(Point anchor,Point dragged,Rect box,bool line){
    if(!finite(anchor)||!finite(dragged)||!finite({box.x,box.y})||!finite({box.width,box.height}))return {};
    const Point corner=dragOutCorner(anchor,dragged,box);
    if(line)return DragOutSize{std::to_string(std::lround(std::hypot(box.width,box.height)))+" px",corner};
    return DragOutSize{std::to_string(std::lround(box.width))+" × "+std::to_string(std::lround(box.height))+" px",corner};
}
std::optional<DragOutSize> marqueeDragOutSize(const std::optional<LassoDraft>& draft){
    const auto size=marqueeDraftSize(draft);if(!size)return {};
    const auto box=pointBounds(draft->points);
    // A box drawn from its corner has its center on the dragged side of the press.
    const Point center{box.x+box.width/2,box.y+box.height/2};
    return DragOutSize{std::to_string(size->width)+" × "+std::to_string(size->height)+" px",dragOutCorner(*draft->anchor,center,box)};
}
DragOutSize resizeDragOutSize(double width,double height,Point pointer){
    return {std::to_string(std::lround(std::abs(width)))+" × "+std::to_string(std::lround(std::abs(height)))+" px",pointer};
}
DragOutSize rotationDragOutSize(double degrees,Point pointer){
    const long whole=std::lround(std::fmod(degrees,360));
    return {std::to_string(((whole+180)%360+360)%360-180)+"°",pointer};
}
Rect dragOutLabelBox(Point corner,double width,double height,Rect view){
    Rect label{corner.x+14,corner.y-14-height,width,height};
    if(label.x+label.width>view.x+view.width-4)label.x=corner.x-14-width;
    if(label.y<view.y+4)label.y=corner.y+14;
    // A point dragged out of the view leaves the label at the edge. A view too small for it keeps the label's start.
    label.x=std::max(view.x+4,std::min(label.x,view.x+view.width-4-width));
    label.y=std::max(view.y+4,std::min(label.y,view.y+view.height-4-height));
    return label;
}
std::optional<SelectionStatusSize> committedSelectionSize(const std::optional<Selection>& selection,int width,int height){
    if(!selection)return {};
    Rect box;
    if(selection->outline){if(selection->outline->empty())return {};box=selection->outline->bounds();}
    else if(selection->coverage)box=coverageBounds(*selection->coverage);
    else return {};
    const double left=std::max(box.x,0.),top=std::max(box.y,0.);
    const double right=std::min(box.x+box.width,double(width)),bottom=std::min(box.y+box.height,double(height));
    if(right<=left||bottom<=top)return {};
    return SelectionStatusSize{int(std::ceil(right)-std::floor(left)),int(std::ceil(bottom)-std::floor(top))};
}
std::optional<int> selectionStatusFeather(const std::optional<Selection>& selection,bool drafting){
    if(drafting||!selection||!std::isfinite(selection->feather)||selection->feather<=0)return {};
    return std::max(1,int(std::lround(selection->feather)));
}
}
