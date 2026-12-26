#include "MainWindow.h"
#include "LayerPanel.h"
#include "filters/PixelFilters.h"
#include <QApplication>
#include <QKeyEvent>
#include <QSignalBlocker>
#include <QStatusBar>
#include <qt_windows.h>
#include <algorithm>

namespace compositor {
namespace {
bool hasSelection(const Document& document){if(!document.selection)return false;if(document.selection->outline)return !document.selection->outline->empty();const auto& coverage=document.selection->coverage;return coverage&&coverage->hasCoverage();}
bool visible(const Document& document,const std::string& id){const auto entries=layers::entries(document);return std::any_of(entries.begin(),entries.end(),[&](const layers::Entry& item){return item.id==id&&item.visible;});}
}

bool MainWindow::handleEditingKey(QKeyEvent* event){
    const auto key=event->key();const auto modifiers=event->modifiers();
    const bool shift=modifiers.testFlag(Qt::ShiftModifier),control=modifiers.testFlag(Qt::ControlModifier);
    const bool plain=(modifiers&~Qt::ShiftModifier)==Qt::NoModifier;
    const bool arrow=key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Up||key==Qt::Key_Down;
    const bool remove=key==Qt::Key_Delete||key==Qt::Key_Backspace;
    auto* project=current();auto* layer=active();
    // EditorCanvas swallows keys during a raster stroke, except Escape cancellation.
    if(stroke_||retouch_)return key!=Qt::Key_Escape;
    const bool canPaint=canEditLayers()&&project&&project->document&&layer&&layerSelection().ids.size()==1&&
        (!project->document->selection||hasSelection(*project->document))&&visible(*project->document,layer->id)&&
        (project->maskSelected?(layer->mask&&layer->mask->enabled):(!layer->group&&layer->adjustmentJson.empty()));
    try{
        if(remove&&(modifiers==Qt::AltModifier||modifiers==Qt::ControlModifier)){
            if(canPaint){const bool background=control;const auto color=background?background_:foreground_;const uint8_t gray=(background?!maskPaintWhite_:maskPaintWhite_)?255:0;
                const Pixel value=project->maskSelected?Pixel{gray,gray,gray,255}:Pixel{uint8_t(color.red()),uint8_t(color.green()),uint8_t(color.blue()),255};
                finishOpacityEdit();edit(project->maskSelected?"Fill Mask":"Fill",[&](Document& document){*active()=editing::editLayer(*active(),document,editing::PixelEdit::Fill,value,project->maskSelected);});
            }return true;
        }
        if(remove&&modifiers==Qt::ShiftModifier){
            if(canPaint&&!project->maskSelected&&layer->raster&&hasSelection(*project->document))runFilter(int(filters::Kind::ContentAwareFill));
            return true;
        }
        if(arrow&&project&&project->document){
            const double step=shift?10:1;const Point delta{key==Qt::Key_Left?-step:key==Qt::Key_Right?step:0,key==Qt::Key_Up?-step:key==Qt::Key_Down?step:0};
            if(control&&(modifiers&~(Qt::ControlModifier|Qt::ShiftModifier))==Qt::NoModifier&&hasSelection(*project->document)&&!selectionGesture_.active()){
                if(canPaint&&!project->maskSelected&&layer->raster){
                    editing_transform::PixelTransformSession session(*layer,project->document->selection->coverage);
                    if(session.begin()){session.move(delta);auto result=session.apply();const auto selection=editing::moveSelectionCoverage(project->document->selection,delta);finishOpacityEdit();
                        edit("Move Pixels",[&](Document& document){auto& target=*active();const auto source=target.raster;target=std::move(result.layer);if(target.raster!=source)target.shapeJson.clear();document.selection=selection;});}
                }return true;
            }
            const bool selectionTool=tool_==Tool::Marquee||tool_==Tool::Lasso||tool_==Tool::Polygon||tool_==Tool::Wand;
            if(plain&&selectionTool&&!selectionGesture_.active()&&hasSelection(*project->document)){
                if(canEditLayers()){finishOpacityEdit();edit("Move Selection",[&](Document& document){document.selection=editing::moveSelectionCoverage(document.selection,delta);});}return true;
            }
            if((modifiers&~Qt::ShiftModifier)==Qt::AltModifier&&tool_==Tool::Move){
                if(!transformDrag_&&!selectionGesture_.active()&&(!transformSession_||applyTransformSession())&&canEditLayers()){
                    finishOpacityEdit();auto result=layers::duplicateAndOffset(*project->document,layerSelection(),delta);
                    if(result.changed)edit(result.action.c_str(),[&](Document& document){document=std::move(result.document);project->active=result.selection.primary;project->selected=result.selection.ids;project->maskSelected=false;},true,true);
                }return true;
            }
            if(plain&&tool_==Tool::Move){
                const bool alreadyEditing=bool(transformSession_);
                if((alreadyEditing||canEditLayers())&&startTransformSession(false)){
                    auto& state=*transformSession_;state.draft.x+=delta.x;state.draft.y+=delta.y;
                    if(state.corners)for(auto& point:*state.corners){point.x+=delta.x;point.y+=delta.y;}
                    publishTransformSession(false);if(!alreadyEditing)applyTransformSession();else refresh();
                }return true;
            }
        }
        if(remove&&modifiers==Qt::NoModifier){
            if(tool_==Tool::Polygon&&selectionGesture_.active()){
                selectionGesture_.removeLast();if(!selectionGesture_.active()){pointerCancel();}else refreshSelectionGesture();return true;
            }
            if(!project||!project->document)return true;
            if(project->document->selection){
                if(canPaint&&(project->maskSelected||layer->raster)){
                    const uint8_t maskBackground=maskPaintWhite_?0:255;finishOpacityEdit();
                    edit(project->maskSelected?"Fill Mask":"Clear",[&](Document& document){*active()=editing::editLayer(*active(),document,editing::PixelEdit::Clear,{},project->maskSelected,maskBackground);});
                }
            }else if(canEditLayers()){
                if(project->maskSelected&&layer&&layer->mask&&layerSelection().ids.size()<=1)maskCommand(int(ui::MaskCommand::Delete));else layerCommand(6);
            }return true;
        }
        // Mid-drag, Space moves the Marquee being drawn instead of showing the Hand.
        if(key==Qt::Key_Space&&selectionGesture_.marquee()){spaceHeld_=true;selectionGesture_.beginMarqueeMove(selectionPointer_);if(canvas())canvas()->setSnapGuides();return true;}
        if(key==Qt::Key_Space){spaceHeld_=true;refreshBrushPointer();if(canvas()){canvas()->setCursor(spaceDragging_?Qt::ClosedHandCursor:Qt::OpenHandCursor);canvas()->updateHoverCursorAtPointer();}return true;}
        if(plain&&shift&&(key==Qt::Key_Plus||key==Qt::Key_Equal||key==Qt::Key_Minus||key==Qt::Key_Underscore)){
            if(canEditAppearance()){const bool forward=key==Qt::Key_Plus||key==Qt::Key_Equal;const int count=int(blendNames.size()),index=int(active()->blend);setLayerBlendMode(Blend((index+(forward?1:count-1))%count));}return true;
        }
        if(plain&&shift&&key==Qt::Key_U){
            if(tool_==Tool::Shape){if(!shapeDraftId_.empty())pointerCancel();shapeStyle_.kind=shapeStyle_.kind==editing::ShapeKind::Rectangle?editing::ShapeKind::Ellipse:shapeStyle_.kind==editing::ShapeKind::Ellipse?editing::ShapeKind::Line:editing::ShapeKind::Rectangle;if(auto* combo=findChild<QComboBox*>("shapeKind")){QSignalBlocker block(combo);combo->setCurrentIndex(int(shapeStyle_.kind));}refresh(false,false);}else selectTool(Tool::Shape);return true;
        }
    }catch(const std::exception& error){if(transformSession_&&!transformSession_->persistent)cancelTransformSession();statusBar()->showMessage(error.what());return true;}
    return false;
}

void MainWindow::releaseCanvasCursor(){if(auto* view=canvas()){if(tool_==Tool::Hand)view->setCursor(Qt::OpenHandCursor);else view->unsetCursor();view->updateHoverCursorAtPointer();}}
bool MainWindow::beginTemporaryHand(Point point){
    if(!spaceHeld_)return false;if(!canvas())return true;
    spaceDragging_=true;spacePress_={point.x,point.y};canvas()->setCursor(Qt::ClosedHandCursor);return true;
}
bool MainWindow::updateTemporaryHand(Point point,bool finish){
    if(!spaceDragging_)return false;if(canvas())canvas()->panBy((QPointF(point.x,point.y)-spacePress_)*canvas()->pointsPerPixel());
    if(finish){spaceDragging_=false;if(canvas()){if(spaceHeld_)canvas()->setCursor(Qt::OpenHandCursor);else releaseCanvasCursor();}refreshBrushPointer();}return true;
}
void MainWindow::cancelTemporaryHand(){spaceHeld_=spaceDragging_=false;selectionGesture_.endMarqueeMove();releaseCanvasCursor();}
void MainWindow::keyReleaseEvent(QKeyEvent* event){if(event->key()==Qt::Key_Space){if(!event->isAutoRepeat()){spaceHeld_=false;selectionGesture_.endMarqueeMove();selectionGesture_.modifiersChanged(selectionModifiers_.testFlag(Qt::ShiftModifier));if(selectionGesture_.marquee())refreshSelectionGesture();else if(!spaceDragging_)releaseCanvasCursor();refreshBrushPointer();}event->accept();return;}QMainWindow::keyReleaseEvent(event);}
// Qt answers Alt+Space with the window menu and sends no key event. A Marquee drawn with Alt (Subtract)
// takes that press for itself, with its repeats, even past the drag while Space stays down.
bool MainWindow::nativeEventFilter(const QByteArray& type,void* message,qintptr*){
    if(type!="windows_generic_MSG")return false;
    const auto* native=static_cast<const MSG*>(message);
    if(native->wParam!=VK_SPACE)return false;
    const auto send=[this](QEvent::Type kind,bool repeat){if(auto* view=canvas()){QKeyEvent key(kind,Qt::Key_Space,Qt::AltModifier,QString(),repeat);QApplication::sendEvent(view,&key);}};
    if(native->message==WM_SYSKEYDOWN&&(native->lParam&(LPARAM(1)<<29))){
        const bool repeat=native->lParam&(LPARAM(1)<<30);
        // A new press forgets one whose release went to another window.
        if(!repeat)altSpaceHeld_=false;
        if(!altSpaceHeld_&&!selectionGesture_.marquee())return false;
        altSpaceHeld_=true;send(QEvent::KeyPress,repeat);return true;
    }
    // Without Alt, or once Alt is released, Qt may still never report this release. It also sees the message.
    if(altSpaceHeld_&&(native->message==WM_KEYUP||native->message==WM_SYSKEYUP)){altSpaceHeld_=false;send(QEvent::KeyRelease,false);}
    return false;
}
void MainWindow::changeEvent(QEvent* event){if(event->type()==QEvent::ActivationChange&&!isActiveWindow()){cancelTemporaryHand();hoverDistances({},{});}QMainWindow::changeEvent(event);}

void MainWindow::interruptPointer(){
    stopSelectionAutoscroll();
    // A lost focus may never report the Ctrl release.
    hoverDistances({},{});if(canvas())canvas()->setDistanceLines({});
    cancelTemporaryHand();cancelBrushTip();samplingPalette_=false;zoomDragging_=false;if(canvas())canvas()->setSampleRing({});
    // Focus changes stop dragging without applying/cancelling a pending gradient.
    if(drawingOriginal_){gradientHandle_=-1;pointerOwner_=nullptr;refresh(false,false);return;}
    if(transformSession_&&transformSession_->persistent){
        if(transformDrag_){transformSession_->draft=transformDrag_->original;transformSession_->duplicateOnDrag=false;transformDrag_.reset();
            // The pinned source restores the affine draft but retains current corners.
            try{publishTransformSession(false);}catch(const std::exception& error){cancelTransformSession();statusBar()->showMessage(error.what());}}
        pointerOwner_=nullptr;refresh();return;
    }
    if(cropDraft_){cropDrag_.reset();cropSnap_.reset();pointerOwner_=nullptr;refresh(false,false);return;}
    if(movingSelection_&&current()){auto* project=current();project->history.end(project->document,project->active);movingSelection_=false;selectionBefore_.reset();cancelSelectionGesture();pointerOwner_=nullptr;refresh(false);return;}
    if(tool_==Tool::Polygon&&selectionGesture_.active()){pointerOwner_=nullptr;return;}
    pointerCancel();
}
}
