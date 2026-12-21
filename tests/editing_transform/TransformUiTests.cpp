#include "editing/Shapes.h"
#include "ui/MainWindow.h"
#include "ui/SelectionCursors.h"
#include "ui/ViewportCompositeJob.h"
#include <QApplication>
#include <QAction>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <atomic>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>

using namespace compositor;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class T>T* control(MainWindow& window,const char* name){auto* value=window.findChild<T*>(name);require(value!=nullptr,"Transform control missing");return value;}
void action(MainWindow& window,const char* name){control<QAction>(window,name)->trigger();}
void down(EditorProject& project,Point p,Qt::KeyboardModifiers modifiers=Qt::NoModifier){project.canvas->pointerDown({p.x,p.y},modifiers);}
void move(EditorProject& project,Point p,Qt::KeyboardModifiers modifiers=Qt::NoModifier){project.canvas->pointerMove({p.x,p.y},modifiers);}
void up(EditorProject& project,Point p,Qt::KeyboardModifiers modifiers=Qt::NoModifier){project.canvas->pointerUp({p.x,p.y},modifiers);}
void drag(EditorProject& project,Point a,Point b,Qt::KeyboardModifiers modifiers=Qt::NoModifier){down(project,a,modifiers);move(project,b,modifiers);up(project,b,modifiers);}
std::shared_ptr<const GrayRaster> selection(){auto gray=std::make_shared<GrayRaster>();gray->width=64;gray->height=48;gray->pixels.resize(64*48);for(int y=10;y<20;++y)for(int x=10;x<20;++x)gray->pixels[size_t(y)*64+x]=255;return gray;}
Document example(){Document document;document.id=newId();document.width=64;document.height=48;Layer layer;layer.id=newId();layer.name="Transform witness";layer.transform={0,0,64,48};layer.transform.sampling=Transform::Sampling::Nearest;std::vector<Pixel> pixels(64*48,{0,0,255,255});for(int y=10;y<20;++y)for(int x=10;x<20;++x)pixels[size_t(y)*64+x]={255,0,0,255};layer.raster=Raster::fromRgba(64,48,reinterpret_cast<const uint8_t*>(pixels.data()),64*4);document.layers.push_back(layer);return document;}
Layer& originalLayer(EditorProject& project){return project.document->layers.front();}
void setup(MainWindow& window,EditorProject& project){project.canvas->zoom=10;control<QCheckBox>(window,"transformSnapping")->setChecked(false);}
void selectionTool(MainWindow& window){for(auto* item:window.findChildren<QAction*>())if(item->text()=="Marquee (M)"){item->trigger();return;}throw std::runtime_error("Marquee action missing");}
QAction* historyAction(MainWindow& window,QKeySequence shortcut,const char* label){for(auto* item:window.findChildren<QAction*>())if(item->shortcut()==shortcut||item->shortcuts().contains(shortcut))return item;throw std::runtime_error(label);}
void showCanvas(MainWindow& window){window.show();QCoreApplication::processEvents();require(window.canvas()&&window.canvas()->width()>0&&window.canvas()->height()>0,"Canvas has no size");}
void pump(int budgetMs){QElapsedTimer timer;timer.start();while(timer.elapsed()<budgetMs)QCoreApplication::processEvents(QEventLoop::AllEvents,20);}
ui::ViewportCompositeJob* compositeJob(MainWindow& window){for(auto* child:window.findChildren<QObject*>())if(auto* job=dynamic_cast<ui::ViewportCompositeJob*>(child))return job;throw std::runtime_error("Viewport composite job missing");}
void waitPreview(EditorProject& project,const std::string& layerId){
    QElapsedTimer timer;timer.start();
    while(timer.elapsed()<4000){QCoreApplication::processEvents(QEventLoop::AllEvents,20);if(project.canvas->hasMovePreview()&&project.canvas->previewLayerId()==layerId)return;}
    throw std::runtime_error("Timed out waiting for the move preview");
}
std::shared_ptr<const GrayRaster> solidMask(int width,int height){auto gray=std::make_shared<GrayRaster>();gray->width=width;gray->height=height;gray->pixels.assign(size_t(width*height),255);return gray;}
void expectShiftedPlate(const Document& document,const std::string& id,int dx,int dy,double units){
    const Layer* moving=nullptr;for(const auto& layer:document.layers)if(layer.id==id)moving=&layer;require(moving!=nullptr,"Plate layer missing");
    const auto bounds=ui::movingLayerPlateBounds(*moving,units);require(bounds.valid,"Moving layer plate bounds were rejected");
    const int wide=std::max(1,int(std::ceil(document.width/units))),high=std::max(1,int(std::ceil(document.height/units)));
    Document moved=document;for(auto& layer:moved.layers)if(layer.id==id){layer.transform.x+=dx;layer.transform.y+=dy;}
    auto full=SoftwareRenderer().renderScaled(moved,0,0,wide,high,units);
    auto hidden=document;for(auto& layer:hidden.layers)if(layer.id==id)layer.visible=false;
    auto back=SoftwareRenderer().renderScaled(hidden,0,0,wide,high,units);
    auto alone=document;for(auto& layer:alone.layers)if(layer.id!=id)layer.visible=false;
    auto plate=SoftwareRenderer().renderScaled(alone,bounds.x,bounds.y,bounds.pixelsWide,bounds.pixelsHigh,units);
    for(int y=0;y<high;++y)for(int x=0;x<wide;++x){
        Pixel under=back->pixel(x,y);
        const int sx=int(std::floor(((x+.5)*units-(bounds.x+dx))/units));
        const int sy=int(std::floor(((y+.5)*units-(bounds.y+dy))/units));
        if(sx>=0&&sy>=0&&sx<bounds.pixelsWide&&sy<bounds.pixelsHigh)under=blendPixel(under,plate->pixel(sx,sy),Blend::Normal);
        if(under!=full->pixel(x,y))throw std::runtime_error("Shifted layer plate did not match the full composite at "+std::to_string(x)+","+std::to_string(y)+" units "+std::to_string(units));
    }
}
// The mover is the active layer. Its neighbor sits to the right, level with it.
Document distanceExample(){Document document;document.id=newId();document.width=200;document.height=100;
    for(const auto& [name,box]:{std::pair{"Neighbor",Transform{100,20,20,20}},std::pair{"Mover",Transform{20,20,20,20}}}){Layer layer;layer.id=newId();layer.name=name;layer.transform=box;layer.raster=Raster::filled(20,20,{255,0,0,255});document.layers.push_back(layer);}
    return document;}
using Lines=std::vector<editing_transform::DistanceLine>;
// After a 10 px move to the right: gaps to the left edge, to the neighbor, and above and below to the canvas.
const Lines movedLines{{true,0,30,30},{true,50,100,30},{false,0,20,40},{false,40,100,40}};
// From the mover at rest to the neighbor under the pointer.
const Lines hoveredLines{{true,40,100,30}};
// From the mover at rest to the canvas edges.
const Lines canvasLines{{true,0,20,30},{true,40,200,30},{false,0,20,30},{false,40,100,30}};
void distances(MainWindow& window,bool enabled){auto* toggle=control<QAction>(window,"viewDistances");if(toggle->isChecked()!=enabled)toggle->trigger();require(toggle->isChecked()==enabled,"Distances toggle did not follow");}
void hover(EditorProject& project,Point documentPoint,Qt::KeyboardModifiers modifiers){const auto at=project.canvas->viewMapping().toView(documentPoint);project.canvas->pointerHover({at.x,at.y},modifiers);}
void controlKey(EditorProject& project,bool press){QKeyEvent event(press?QEvent::KeyPress:QEvent::KeyRelease,Qt::Key_Control,press?Qt::NoModifier:Qt::ControlModifier);QApplication::sendEvent(project.canvas,&event);}
}
int main(int argc,char** argv){QApplication app(argc,argv);int passed=0,failed=0;
    // The preferences these tests read and write must not be the user's.
    QTemporaryDir preferences;if(!preferences.isValid())return 2;
    QCoreApplication::setOrganizationName("CompositorFixture");QCoreApplication::setApplicationName("TransformUi");QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,preferences.path());
    auto test=[&](const char* name,const std::function<void()>& run){try{QSettings().clear();run();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception& error){++failed;std::cout<<"FAIL "<<name<<": "<<error.what()<<'\n';}};
    test("ui_dragging_outside_each_corner_rotates_and_shows_the_angle",[]{
        for(const Point side:{Point{-1,-1},Point{1,-1},Point{1,1},Point{-1,1}}){
            MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);
            const auto before=project.document->layers.back().transform;const double reach=10+12/project.canvas->viewMapping().pointsPerPixel;const Point start{30+side.x*reach,30+side.y*reach},end{30-side.y*reach,30+side.x*reach};
            down(project,start);require(!project.canvas->dragSize(),"A press showed an angle");move(project,end);
            const auto rotated=project.document->layers.back().transform;require(rotated.rotation==90&&rotated.x==before.x&&rotated.width==before.width,"The corner drag did not rotate in place");
            const auto& label=project.canvas->dragSize();require(label&&label->text=="90°"&&label->corner==end,"The angle did not follow the draft and pointer");
            up(project,end);require(!project.canvas->dragSize()&&project.history.undoCount()==1,"The rotation did not end as one step");
            historyAction(window,QKeySequence::Undo,"Undo missing")->trigger();require(project.document->layers.back().transform==before,"Undo did not restore the rotation");
            historyAction(window,QKeySequence::Redo,"Redo missing")->trigger();require(project.document->layers.back().transform==rotated,"Redo lost the rotation");
        }
    });
    test("ui_rotation_angle_wraps_and_clears_however_the_drag_ends",[]{
        auto document=distanceExample();document.layers.back().transform.rotation=180;
        MainWindow window(true);auto& project=window.addProject(document);setup(window,project);showCanvas(window);
        const double reach=10+12/project.canvas->viewMapping().pointsPerPixel;const auto turn=[&]{down(project,{30+reach,30+reach});move(project,{30-reach,30+reach});require(project.canvas->dragSize().has_value(),"A rotation showed no angle");};
        turn();require(project.canvas->dragSize()->text=="-90°","The angle was not kept within a half turn");
        project.canvas->pointerCancel();require(!project.canvas->dragSize()&&project.document->layers.back().transform.rotation==180&&project.history.undoCount()==0,"Cancel kept the rotation");
        action(window,"freeTransform");turn();project.canvas->pointerInterrupted();require(!project.canvas->dragSize(),"The angle stayed after an interrupted drag");
        turn();action(window,"cancelTransform");require(!project.canvas->dragSize()&&project.document->layers.back().transform.rotation==180&&project.history.undoCount()==0,"Cancel Transform kept the rotation");
        project.canvas->pointerCancel();action(window,"freeTransform");turn();action(window,"applyTransform");require(!project.canvas->dragSize()&&project.history.undoCount()==1,"Apply did not keep one rotation step");
    });
    test("ui_click_outside_a_corner_changes_nothing",[]{
        auto document=distanceExample();document.layers.back().transform={20.5,20.25,20,20,10.5};const auto before=document.layers.back().transform;
        MainWindow window(true);auto& project=window.addProject(document);setup(window,project);showCanvas(window);
        const auto corner=editing_transform::corners(before)[2];const double past=12/project.canvas->viewMapping().pointsPerPixel;const Point at{corner.x+past,corner.y+past};
        down(project,at);up(project,at);require(project.document->layers.back().transform==before&&project.history.undoCount()==0,"A click moved or rounded the layer");
    });
    test("ui_rotation_pointer_appears_only_outside_a_corner",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);project.canvas->zoom=2;
        const auto shape=[&](double offset){const auto at=project.canvas->viewMapping().toView({40,40});project.canvas->updateHoverCursor({at.x+offset,at.y+offset},Qt::NoModifier);return project.canvas->cursor().shape();};
        require(shape(0)==Qt::SizeFDiagCursor,"The corner handle lost its resize pointer");
        require(shape(12)==Qt::BitmapCursor,"No rotation pointer outside the corner");
        require(shape(30)==Qt::SizeAllCursor,"The rotation pointer reaches too far");
        action(window,"distortTransform");require(shape(12)==Qt::SizeAllCursor,"A distortion offered rotation");
    });
    test("ui_rotation_pointer_turns_toward_its_corner",[]{
        std::vector<QImage> images;
        for(int corner=0;corner<4;++corner){
            const double angle=(corner*2+1)*std::numbers::pi/4;const auto image=ui::rotationCursor(angle,1).pixmap().toImage();
            double x=0,y=0,weight=0;for(int row=0;row<image.height();++row)for(int column=0;column<image.width();++column){const double alpha=qAlpha(image.pixel(column,row));x+=(column+.5-image.width()/2.)*alpha;y+=(row+.5-image.height()/2.)*alpha;weight+=alpha;}
            require(weight>0&&std::abs(std::remainder(std::atan2(y,x)-angle,2*std::numbers::pi))<std::numbers::pi/8,"The pointer does not face its corner");
            for(const auto& other:images)require(image!=other,"Two corners share a pointer");
            require(image==ui::rotationCursor(angle-2*std::numbers::pi,1).pixmap().toImage(),"A full turn changed the pointer");images.push_back(image);
        }
    });
    test("ui_distances_need_a_document",[]{
        {MainWindow empty(true);require(!control<QAction>(empty,"viewDistances")->isEnabled(),"Distances was enabled without a document");}
        {MainWindow window(true);window.addProject(distanceExample());require(control<QAction>(window,"viewDistances")->isEnabled(),"Distances was disabled with a document");}
    });
    test("ui_distances_are_off_by_default_and_remembered",[]{
        {MainWindow empty(true);require(!control<QAction>(empty,"viewDistances")->isChecked(),"Distances started on");}
        {MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);
            require(!control<QAction>(window,"viewDistances")->isChecked(),"Distances started on");
            down(project,{30,30});move(project,{40,30});require(project.canvas->distanceLines().empty(),"Distances showed while off");up(project,{40,30});
            hover(project,{110,30},Qt::ControlModifier);require(project.canvas->distanceLines().empty(),"Ctrl hover showed distances while off");
            distances(window,true);}
        {MainWindow window(true);window.addProject(distanceExample());require(control<QAction>(window,"viewDistances")->isChecked(),"A new window did not restore Distances");distances(window,false);}
        MainWindow window(true);require(!control<QAction>(window,"viewDistances")->isChecked(),"Turning Distances off was not remembered");
    });
    test("ui_distances_follow_a_move_and_clear_without_touching_history",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);distances(window,true);control<QCheckBox>(window,"transformShowControls")->setChecked(false);
        const auto before=project.document;
        // The same document pixels at every zoom and pan.
        for(const double zoom:{.5,4.}){
            project.canvas->zoom=zoom;project.canvas->pan={zoom*7,-zoom*3};
            down(project,{30,30});move(project,{40,30});require(project.canvas->distanceLines()==movedLines,"Move gaps are wrong");
            move(project,{45,30});require(project.canvas->distanceLines().front().to==35,"Gaps did not update during the drag");
            project.canvas->pointerCancel();require(project.canvas->distanceLines().empty(),"Cancel kept the overlay");
            require(project.document==before&&project.history.undoCount()==0,"Cancel changed the document or history");
        }
        down(project,{30,30});move(project,{40,30});up(project,{40,30});
        require(project.canvas->distanceLines().empty(),"Release kept the overlay");require(project.history.undoCount()==1,"The move was not one undo step");
        distances(window,false);auto plain=*before;plain.layers.back().transform.x=30;require(*project.document==plain,"The overlay changed the moved document");
    });
    test("ui_distances_measure_the_snapped_position",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());showCanvas(window);distances(window,true);project.canvas->zoom=1;
        control<QCheckBox>(window,"transformShowControls")->setChecked(false);control<QCheckBox>(window,"transformSnapping")->setChecked(true);
        down(project,{30,30});move(project,{87,30});
        // The pointer asks for x 77; snapping puts the right edge on the neighbor at x 100, so no gap to it is left.
        const auto lines=project.canvas->distanceLines();
        require(std::count_if(lines.begin(),lines.end(),[](const auto& line){return line.horizontal;})==1&&lines.front()==editing_transform::DistanceLine{true,0,80,30},"Gaps ignore the snapped position");
        up(project,{87,30});require(project.document->layers.back().transform.x==80,"The move did not snap to the neighbor");
        distances(window,false);
    });
    test("ui_distances_only_show_for_moves",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);distances(window,true);
        down(project,{40,40});move(project,{55,55});require(project.document->layers.back().transform.width>20,"The corner drag did not resize");
        require(project.canvas->distanceLines().empty(),"A resize showed distances");project.canvas->pointerCancel();distances(window,false);
    });
    test("ui_resize_shows_the_layer_size_beside_the_pointer",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);
        const auto label=[&]{const auto& box=project.document->layers.back().transform;return std::to_string(std::lround(box.width))+" × "+std::to_string(std::lround(box.height))+" px";};
        down(project,{40,40});require(!project.canvas->dragSize(),"A press showed a size");
        move(project,{55,47});require(project.document->layers.back().transform.width>20,"The corner drag did not resize");
        const auto& size=project.canvas->dragSize();require(size&&size->text==label()&&size->corner==Point{55,47},"The resize size did not follow the draft and pointer");
        up(project,{55,47});require(!project.canvas->dragSize(),"The size stayed after release");
        {const auto box=project.document->layers.back().transform;down(project,{box.x+box.width,box.y+box.height});}move(project,{60,60});require(project.canvas->dragSize().has_value(),"A second resize showed no size");
        project.canvas->pointerCancel();require(!project.canvas->dragSize(),"The size stayed after cancel");
        down(project,{30,30});move(project,{35,30});require(!project.canvas->dragSize(),"A move showed a size");up(project,{35,30});
    });
    test("ui_resize_size_clears_however_a_persistent_drag_ends",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);action(window,"freeTransform");
        // The dragged corner moves with the session's draft, so each drag starts from where the last one left it.
        const auto drag=[&]{const auto box=project.document->layers.back().transform;const Point corner{box.x+box.width,box.y+box.height};down(project,corner);move(project,{corner.x+5,corner.y+5});require(project.canvas->dragSize().has_value(),"A persistent resize showed no size");return Point{corner.x+5,corner.y+5};};
        up(project,drag());require(!project.canvas->dragSize(),"The size stayed after release in an open session");
        drag();project.canvas->pointerInterrupted();require(!project.canvas->dragSize(),"The size stayed after an interrupted drag");
        drag();action(window,"applyTransform");require(!project.canvas->dragSize(),"The size stayed after Apply");require(project.history.undoCount()==1,"Apply did not close the session");
        project.canvas->pointerCancel();action(window,"freeTransform");drag();action(window,"cancelTransform");require(!project.canvas->dragSize(),"The size stayed after Cancel Transform");
    });
    test("ui_distances_clear_when_a_persistent_drag_is_interrupted",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);distances(window,true);control<QCheckBox>(window,"transformShowControls")->setChecked(false);
        action(window,"freeTransform");down(project,{30,30});move(project,{40,30});require(project.canvas->distanceLines()==movedLines,"A persistent drag showed no distances");
        project.canvas->pointerInterrupted();require(project.canvas->distanceLines().empty(),"An interrupted drag kept the overlay");
        down(project,{30,30});move(project,{40,30});action(window,"cancelTransform");require(project.canvas->distanceLines().empty(),"Cancel Transform kept the overlay");distances(window,false);
    });
    test("ui_distances_ctrl_hover_shows_and_clears",[]{
        MainWindow window(true);auto& project=window.addProject(distanceExample());setup(window,project);showCanvas(window);project.canvas->zoom=2;distances(window,true);
        const auto before=project.document;auto& canvas=*project.canvas;
        hover(project,{110,30},Qt::NoModifier);require(canvas.distanceLines().empty(),"Distances showed without Ctrl");
        controlKey(project,true);require(canvas.distanceLines()==hoveredLines,"Pressing Ctrl did not measure to the hovered layer");
        controlKey(project,false);require(canvas.distanceLines().empty(),"Releasing Ctrl kept the overlay");
        hover(project,{160,80},Qt::ControlModifier);require(canvas.distanceLines()==canvasLines,"Empty canvas did not measure to the canvas edges");
        hover(project,{110,30},Qt::ControlModifier|Qt::AltModifier);require(canvas.distanceLines().empty(),"AltGr showed distances");
        hover(project,{110,30},Qt::ControlModifier);canvas.pointerLeave();require(canvas.distanceLines().empty(),"Leaving the canvas kept the overlay");
        hover(project,{110,30},Qt::ControlModifier);distances(window,false);require(canvas.distanceLines().empty(),"Turning Distances off kept the overlay");
        distances(window,true);require(canvas.distanceLines()==hoveredLines,"Turning Distances on did not restore the hover");
        selectionTool(window);require(canvas.distanceLines().empty(),"Another tool kept the overlay");
        require(project.document==before&&project.history.undoCount()==0,"Hover distances changed the document or history");distances(window,false);
    });
    test("ui_persistent_transform_multiple_drags_apply_cancel",[]{
        MainWindow window(true);auto& project=window.addProject(example());setup(window,project);const auto source=originalLayer(project).raster;
        action(window,"freeTransform");drag(project,{32,24},{37,27});require(project.history.undoCount()==0&&!project.history.canUndo(),"Persistent transform committed on mouse-up");drag(project,{37,27},{40,31});require(originalLayer(project).transform.x==8&&originalLayer(project).transform.y==7,"Second gesture drifted from its draft");action(window,"applyTransform");require(project.history.undoCount()==1&&originalLayer(project).raster==source,"Transform did not close one immutable history entry");
        const auto before=project.document;action(window,"freeTransform");drag(project,{40,31},{45,36});action(window,"cancelTransform");require(project.document==before&&project.history.undoCount()==1,"Cancel failed to restore exact pending snapshot");
    });
    test("ui_arrange_commits_pending_transform",[]{
        MainWindow window(true);auto d=example();d.layers[0].transform={10,10,20,20};auto& project=window.addProject(d);setup(window,project);
        action(window,"freeTransform");drag(project,{20,20},{25,20});require(control<QAction>(window,"arrangeLayer0")->isEnabled(),"align disabled in pending transform");
        action(window,"arrangeLayer0");require(originalLayer(project).transform.x==0&&project.history.undoCount()==2,"pending transform and align history");
        auto alignUndo=project.history.undo();require(alignUndo&&alignUndo->document->layers[0].transform.x==15,"undo alignment did not retain transform");
        auto moveUndo=project.history.undo();require(moveUndo&&moveUndo->document->layers[0].transform.x==10,"undo transform did not restore original");
    });
    test("ui_arrange_blocks_floating_selection",[]{
        MainWindow window(true);auto d=example();d.selection=Selection{selection()};auto& project=window.addProject(d);setup(window,project);action(window,"freeTransform");
        const auto before=project.document;require(!control<QAction>(window,"arrangeLayer0")->isEnabled(),"align enabled during floating selection");action(window,"arrangeLayer0");require(project.document==before&&project.history.undoCount()==0,"disabled align changed floating preview");action(window,"cancelTransform");
    });
    test("ui_floating_selection_live_stack_apply_without_ghost",[]{
        MainWindow window(true);auto document=example();document.selection=Selection{selection()};auto& project=window.addProject(document);setup(window,project);const auto sourceId=project.active;const auto before=project.document;
        action(window,"freeTransform");require(project.document->layers.size()==2&&project.active!=sourceId,"Selection was not lifted onto a floating layer");require(originalLayer(project).raster->pixel(15,15).a==0,"Selected source pixels were not cleared");
        drag(project,{15,15},{25,15});require(project.document->layers.size()==2,"Floating preview added extra layers");drag(project,{25,15},{35,15});action(window,"applyTransform");require(project.document->layers.size()==1&&project.active==sourceId,"Apply left a floating layer");require(originalLayer(project).raster->pixel(15,15).a==0,"Apply restored lifted source pixels");require(originalLayer(project).raster->pixel(25,15)==Pixel{0,0,255,255},"Earlier floating position left a ghost");require(originalLayer(project).raster->pixel(35,15)==Pixel{255,0,0,255},"Final floating pixels absent");require(project.document->selection->coverage->pixel(35,15)==255&&project.document->selection->coverage->pixel(15,15)==0,"Selection did not move with applied pixels");require(project.history.undoCount()==1,"Floating transform had multiple undo entries");auto undo=project.history.undo();require(undo&&undo->document==before,"Floating transform undo did not restore immutable original");
    });
    test("ui_floating_cancel_and_unchanged_soft_selection",[]{
        MainWindow window(true);auto document=example();document.selection=Selection{selection()};auto& project=window.addProject(document);setup(window,project);const auto before=project.document;const auto id=project.active;
        action(window,"freeTransform");drag(project,{15,15},{23,15});project.canvas->pointerCancel();require(project.document==before&&project.active==id&&project.history.undoCount()==0,"Floating Escape/capture cancel failed");action(window,"freeTransform");action(window,"applyTransform");require(project.document==before&&project.history.undoCount()==0,"Unchanged floating apply added a seam or history");
    });
    test("ui_selected_pixel_ctrl_move_and_alt_duplicate",[]{
        MainWindow window(true);auto document=example();document.selection=Selection{selection(),nullptr,6};auto& project=window.addProject(document);setup(window,project);selectionTool(window);
        drag(project,{15,15},{25,15},Qt::ControlModifier|Qt::AltModifier);require(project.document->selection->feather==6,"Duplicating pixels lost the selection's feather");require(project.document->layers.size()==1,"Pixel duplicate duplicated the layer");require(originalLayer(project).raster->pixel(15,15)==Pixel{255,0,0,255}&&originalLayer(project).raster->pixel(25,15)==Pixel{255,0,0,255},"Ctrl+Alt did not duplicate selected pixels");require(project.history.undoName()=="Duplicate Pixels"&&project.history.undoCount()==1,"Pixel duplicate history");
        drag(project,{25,15},{35,15},Qt::ControlModifier);require(originalLayer(project).raster->pixel(25,15).a==0&&originalLayer(project).raster->pixel(35,15)==Pixel{255,0,0,255},"Ctrl did not move selected pixels");require(project.document->selection->feather==6,"Moving pixels lost the selection's feather");require(project.history.undoName()=="Move Pixels"&&project.history.undoCount()==2,"Pixel move history");
    });
    test("ui_distort_apply_cancel_and_layer_duplicate",[]{
        MainWindow window(true);auto& project=window.addProject(example());setup(window,project);const auto before=project.document;
        action(window,"distortTransform");drag(project,{0,0},{8,3});require(project.history.undoCount()==0,"Distort committed on mouse-up");action(window,"cancelTransform");require(project.document==before,"Distort cancel changed original");
        action(window,"distortTransform");drag(project,{0,0},{8,3});action(window,"applyTransform");require(project.history.undoCount()==1&&originalLayer(project).raster!=before->layers.front().raster,"Distort Apply did not rasterize");require(originalLayer(project).raster->pixel(0,0).a==0,"Distort failed to cut away old corner");
        const auto count=project.document->layers.size();down(project,{32,24},Qt::AltModifier);up(project,{32,24},Qt::AltModifier);require(project.document->layers.size()==count,"Alt click duplicated without movement");drag(project,{32,24},{36,24},Qt::AltModifier);require(project.document->layers.size()==count+1,"Alt drag failed to duplicate layer");require(project.history.undoCount()==2,"Layer duplicate history was not one step");
    });
    test("ui_alt_duplicate_of_clipping_base_keeps_stack",[]{
        MainWindow window(true);auto document=example();const auto base=document.layers.front().id;Layer member;member.id=newId();member.name="Member";member.maskSourceId=base;member.transform={40,30,10,10};member.raster=Raster::filled(10,10,{0,255,0,255});document.layers.push_back(member);auto& project=window.addProject(document);setup(window,project);project.active=base;project.selected={base};
        drag(project,{20,20},{24,20},Qt::AltModifier);const auto& layers=project.document->layers;require(layers.size()==3&&layers.back().id==project.active&&layers.back().maskSourceId.empty(),"Copy of a clipping base was not placed above its stack");require(layers[1].id==member.id&&layers[1].maskSourceId==base&&project.history.undoCount()==1,"Alt drag split the clipping stack");
    });
    test("ui_linked_and_unlinked_mask_transform_scope",[]{
        MainWindow window(true);auto document=example();document.layers.front().mask=Mask{selection()};auto& project=window.addProject(document);setup(window,project);project.maskSelected=true;
        drag(project,{32,24},{37,24});require(originalLayer(project).transform.x==5&&originalLayer(project).mask->linked,"Linked selected mask did not move with image");
        originalLayer(project).mask->linked=false;const auto imageTransform=originalLayer(project).transform;drag(project,{37,24},{40,24});require(originalLayer(project).transform==imageTransform&&originalLayer(project).mask->placement->x==8,"Unlinked selected mask moved the image");
    });
    test("ui_move_keeps_preview_until_composite",[]{
        MainWindow window(true);auto& project=window.addProject(example());setup(window,project);showCanvas(window);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        down(project,{32,24});move(project,{40,30});
        require(!project.canvas->hasMovePreview(),"Preview preparation ran on the pointer-update path");
        waitPreview(project,originalLayer(project).id);
        up(project,{40,30});
        require(project.history.undoCount()==1&&project.history.undoName()=="Transform Layer","Plain move did not commit one history step");
        require(originalLayer(project).transform.x==8&&originalLayer(project).transform.y==6,"Plain move did not commit the release position");
        require(project.canvas->hasMovePreview()&&project.canvas->previewLayerId()==originalLayer(project).id,"Move preview was cleared before the composite was ready");
        gate->store(true);pump(3000);
        require(!project.canvas->hasMovePreview()&&!project.canvas->compositeHeld(),"Composite did not replace the move preview");
        require(project.composite.lastViewportComposedTiles()>0,"Finished composite was not installed");
        require(originalLayer(project).transform.x==8&&project.history.undoCount()==1,"Composite changed the committed move");
        historyAction(window,QKeySequence::Undo,"Undo action missing")->trigger();require(originalLayer(project).transform.x==0&&originalLayer(project).transform.y==0&&project.history.undoCount()==0,"Undo did not restore the single move");
        historyAction(window,QKeySequence("Ctrl+Y"),"Redo action missing")->trigger();require(originalLayer(project).transform.x==8&&project.history.undoCount()==1,"Redo did not restore the single move");
    });
    test("ui_move_undo_discards_stale_composite",[]{
        MainWindow window(true);auto& project=window.addProject(example());setup(window,project);showCanvas(window);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        const auto before=*project.document;drag(project,{32,24},{42,28});
        waitPreview(project,originalLayer(project).id);
        require(project.canvas->hasMovePreview()&&project.history.undoCount()==1,"Move was not committed behind its preview");
        historyAction(window,QKeySequence::Undo,"Undo action missing")->trigger();require(*project.document==before&&!project.canvas->hasMovePreview(),"Undo did not restore the document and clear the preview");
        gate->store(true);pump(3000);require(*project.document==before&&project.history.undoCount()==0,"Stale composite overwrote undo");
    });
    test("ui_masked_move_coalesces_one_history_step",[]{
        MainWindow window(true);auto document=example();document.layers.front().mask=Mask{selection()};auto& project=window.addProject(document);setup(window,project);showCanvas(window);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        const auto before=*project.document;drag(project,{32,24},{40,28});
        waitPreview(project,originalLayer(project).id);
        require(project.canvas->hasMovePreview(),"Masked move left the pixels behind the frame");
        require(project.history.undoCount()==1&&originalLayer(project).transform.x==8,"Masked move did not commit one step");
        historyAction(window,QKeySequence::Undo,"Undo action missing")->trigger();require(*project.document==before,"Masked move undo failed");
        gate->store(true);pump(3000);require(*project.document==before&&project.history.undoCount()==0,"Stale masked composite overwrote undo");
    });
    test("ui_covered_move_keeps_preview",[]{
        MainWindow window(true);auto document=example();Layer cover;cover.id=newId();cover.name="Cover";cover.transform={0,0,8,8};cover.transform.sampling=Transform::Sampling::Nearest;cover.raster=Raster::filled(8,8,{0,255,0,255});document.layers.push_back(std::move(cover));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        project.active=project.document->layers.front().id;project.selected={project.active};
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        drag(project,{32,24},{40,30});
        waitPreview(project,project.document->layers.front().id);
        require(project.canvas->hasMovePreview(),"Covered layer move did not keep the pixels with the frame");
        require(project.history.undoCount()==1&&originalLayer(project).transform.x==8,"Covered layer move did not commit one step");
        gate->store(true);pump(3000);require(!project.canvas->hasMovePreview(),"Covered layer preview survived the composite");
    });
    test("ui_shape_move_uses_live_preview",[]{
        for(const bool shapeAbove:{false,true}){
            MainWindow window(true);auto document=example();editing::ShapeStyle style{editing::ShapeKind::Rectangle,1,0,0,0};
            document.layers.push_back(*editing::createShapeLayer({0,0,16,16},style,"Moved"));
            if(shapeAbove)document.layers.push_back(*editing::createShapeLayer({40,30,8,8},style,"Above"));
            auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
            const auto id=project.document->layers[1].id,json=project.document->layers[1].shapeJson;project.active=id;project.selected={id};
            auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
            const auto before=*project.document;
            down(project,{8,8});move(project,{12,10});waitPreview(project,id);move(project,{20,14});
            require(project.canvas->hasMovePreview(),"A moving shape lost its live preview");
            project.canvas->pointerCancel();
            require(*project.document==before&&project.history.undoCount()==0&&!project.canvas->hasMovePreview(),"Cancel did not restore the shape");
            drag(project,{8,8},{20,14});waitPreview(project,id);
            require(project.history.undoCount()==1&&project.document->layers[1].transform.x==12&&project.document->layers[1].shapeJson==json,"Release did not keep one editable shape move");
            gate->store(true);pump(3000);require(!project.canvas->hasMovePreview(),"Shape preview survived the composite");
        }
    });
    test("ui_resized_shape_move_skips_stale_preview",[]{
        for(const bool masked:{false,true}){
            MainWindow window(true);auto document=example();editing::ShapeStyle style{editing::ShapeKind::Rectangle,1,0,0,6};
            document.layers.push_back(*editing::createShapeLayer({4,4,20,20},style,"Rounded"));
            if(masked)document.layers[1].mask=Mask{solidMask(20,20)};
            auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
            const auto id=project.document->layers[1].id;project.active=id;project.selected={id};
            action(window,"freeTransform");
            down(project,{14,14});move(project,{16,14});waitPreview(project,id);up(project,{16,14});pump(1000);
            drag(project,{26,14},{46,14});pump(1000);
            require(project.document->layers[1].transform.width==40,"The pending resize was not published");
            down(project,{20,14});move(project,{22,16});pump(1000);
            require(!project.canvas->hasMovePreview(),"A resized shape previewed its old pixels");
            up(project,{22,16});action(window,"applyTransform");
            require(project.history.undoCount()==1&&project.document->layers[1].transform.x==8&&project.document->layers[1].transform.width==40,"Apply did not keep the resized and moved shape");
        }
    });
    test("ui_raster_move_under_shape_uses_live_preview",[]{
        MainWindow window(true);auto document=example();editing::ShapeStyle style{editing::ShapeKind::Rectangle,1,0,0,0};
        document.layers.push_back(*editing::createShapeLayer({40,30,8,8},style,"Above"));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        const auto id=project.document->layers[0].id;project.active=id;project.selected={id};
        down(project,{8,8});move(project,{12,10});waitPreview(project,id);up(project,{12,10});
        require(project.history.undoCount()==1&&originalLayer(project).transform.x==4&&originalLayer(project).transform.y==2,"Raster move under a shape did not commit one step");
    });
    test("translated_mask_preview_matches_composite",[]{
        Document document=example();auto mask=std::make_shared<GrayRaster>();mask->width=64;mask->height=48;mask->pixels.assign(64*48,0);for(int y=10;y<20;++y)for(int x=10;x<20;++x)mask->pixels[size_t(y)*64+x]=255;
        document.layers.front().mask=Mask{mask};Layer floor;floor.id=newId();floor.name="Floor";floor.transform={0,0,64,48};floor.transform.sampling=Transform::Sampling::Nearest;floor.raster=Raster::filled(64,48,{0,0,80,255});document.layers.insert(document.layers.begin(),std::move(floor));
        const std::string id=document.layers.back().id;const int dx=5,dy=3;
        Document moved=document;for(auto& layer:moved.layers)if(layer.id==id){layer.transform.x+=dx;layer.transform.y+=dy;}
        auto full=SoftwareRenderer().renderScaled(moved,0,0,64,48,1);
        auto hide=[&](Document source,const std::string& only){if(only.empty()){for(auto& layer:source.layers)if(layer.id==id)layer.visible=false;}else for(auto& layer:source.layers)if(layer.id!=only)layer.visible=false;return source;};
        auto back=SoftwareRenderer().renderScaled(hide(document,""),0,0,64,48,1);
        auto plate=SoftwareRenderer().renderScaled(hide(document,id),0,0,64,48,1);
        for(int y=0;y<48;++y)for(int x=0;x<64;++x){Pixel under=back->pixel(x,y);const int sx=x-dx,sy=y-dy;if(sx>=0&&sy>=0&&sx<64&&sy<48)under=blendPixel(under,plate->pixel(sx,sy),Blend::Normal);require(under==full->pixel(x,y),"Shifted masked layer did not match the canonical composite");}
    });
    test("ui_second_drag_keeps_its_own_preview",[]{
        MainWindow window(true);auto document=example();Layer other;other.id=newId();other.name="Second";other.transform={40,0,16,16};other.transform.sampling=Transform::Sampling::Nearest;other.raster=Raster::filled(16,16,{0,255,0,255});document.layers.push_back(std::move(other));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        const auto firstId=project.document->layers.front().id;const auto secondId=project.document->layers.back().id;
        project.active=firstId;project.selected={firstId};drag(project,{8,40},{16,40});waitPreview(project,firstId);
        project.active=secondId;project.selected={secondId};down(project,{48,8});
        require(!project.canvas->hasMovePreview(),"A new drag kept the previous layer preview");
        move(project,{52,14});
        require(project.canvas->previewLayerId()!=firstId,"The second drag moved the first layer's preview");
        waitPreview(project,secondId);
        gate->store(true);pump(3000);require(project.canvas->previewLayerId()==secondId,"The first layer's composite replaced the second layer's preview");
        up(project,{52,14});require(project.document->layers.back().transform.x==44&&project.document->layers.back().transform.y==6,"Second drag did not commit its own translation");
    });
    test("ui_cancel_then_other_layer_discards_stale_preview",[]{
        MainWindow window(true);auto document=example();Layer other;other.id=newId();other.name="Second";other.transform={40,0,16,16};other.transform.sampling=Transform::Sampling::Nearest;other.raster=Raster::filled(16,16,{0,255,0,255});document.layers.push_back(std::move(other));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        const auto firstId=project.document->layers.front().id;const auto secondId=project.document->layers.back().id;
        project.active=firstId;project.selected={firstId};down(project,{8,40});move(project,{18,40});waitPreview(project,firstId);
        project.canvas->pointerCancel();require(!project.canvas->hasMovePreview()&&project.document->layers.front().transform.x==0,"Cancel left the first layer preview in place");
        project.active=secondId;project.selected={secondId};drag(project,{48,8},{56,12});waitPreview(project,secondId);
        historyAction(window,QKeySequence::Undo,"Undo action missing")->trigger();require(!project.canvas->hasMovePreview()&&project.document->layers.back().transform.x==40,"Undo restored a stale move preview");
        historyAction(window,QKeySequence("Ctrl+Y"),"Redo action missing")->trigger();require(!project.canvas->hasMovePreview()&&project.document->layers.back().transform.x==48,"Redo resurrected another layer's preview");
    });
    test("ui_ineligible_layer_does_not_reuse_preview",[]{
        MainWindow window(true);auto document=example();Layer other;other.id=newId();other.name="Multiply";other.blend=Blend::Multiply;other.transform={40,0,16,16};other.transform.sampling=Transform::Sampling::Nearest;other.raster=Raster::filled(16,16,{0,255,0,255});document.layers.insert(document.layers.begin(),std::move(other));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        const auto multiplyId=project.document->layers.front().id;const auto imageId=project.document->layers.back().id;
        project.active=imageId;project.selected={imageId};drag(project,{8,40},{14,40});waitPreview(project,imageId);
        project.active=multiplyId;project.selected={multiplyId};down(project,{48,8});move(project,{54,10});pump(400);require(!project.canvas->hasMovePreview(),"An ineligible layer kept the previous layer's preview");
        up(project,{54,10});
    });
    test("masked_plate_includes_pixels_outside_the_viewport",[]{
        Document document;document.id=newId();document.width=64;document.height=48;
        Layer floor;floor.id=newId();floor.name="Floor";floor.transform={0,0,64,48};floor.transform.sampling=Transform::Sampling::Nearest;floor.raster=Raster::filled(64,48,{0,0,80,255});
        Layer moving;moving.id=newId();moving.name="Partial";moving.transform={-12,8,16,16};moving.transform.sampling=Transform::Sampling::Nearest;moving.raster=Raster::filled(16,16,{255,0,0,255});moving.mask=Mask{solidMask(16,16)};
        const auto id=moving.id;document.layers.push_back(std::move(floor));document.layers.push_back(std::move(moving));
        const auto bounds=ui::movingLayerPlateBounds(document.layers.back(),1);require(bounds.valid&&bounds.x<0,"Plate bounds stayed inside the viewport");
        expectShiftedPlate(document,id,20,4,1);expectShiftedPlate(document,id,20,4,.5);
        document.layers.back().transform={8,8,48,48,30};document.layers.back().transform.sampling=Transform::Sampling::Smooth;document.layers.back().raster=Raster::filled(16,16,{255,0,0,255});
        const auto rotated=ui::movingLayerPlateBounds(document.layers.back(),.25);require(rotated.valid&&rotated.x<8,"Rotated plate did not cover the layer");
        const int wide=std::max(1,int(std::ceil(document.width/.25))),high=std::max(1,int(std::ceil(document.height/.25)));
        Document moved=document;moved.layers.back().transform.x+=6;moved.layers.back().transform.y+=3;
        auto full=SoftwareRenderer().renderScaled(moved,0,0,wide,high,.25);
        auto hidden=document;hidden.layers.back().visible=false;auto back=SoftwareRenderer().renderScaled(hidden,0,0,wide,high,.25);
        auto alone=document;alone.layers.front().visible=false;auto plate=SoftwareRenderer().renderScaled(alone,rotated.x,rotated.y,rotated.pixelsWide,rotated.pixelsHigh,.25);
        auto solid=[&](int x,int y){if(x<0||y<0||x>=wide||y>=high)return false;const auto pixel=full->pixel(x,y);return pixel.r>200&&pixel.g<30&&pixel.b<30;};
        int holes=0;
        for(int y=0;y<high;++y)for(int x=0;x<wide;++x){Pixel under=back->pixel(x,y);const int sx=int(std::floor(((x+.5)*.25-(rotated.x+6))/.25));const int sy=int(std::floor(((y+.5)*.25-(rotated.y+3))/.25));if(sx>=0&&sy>=0&&sx<rotated.pixelsWide&&sy<rotated.pixelsHigh)under=blendPixel(under,plate->pixel(sx,sy),Blend::Normal);if(solid(x,y)&&solid(x-2,y)&&solid(x+2,y)&&solid(x,y-2)&&solid(x,y+2)&&under.r<40)++holes;}
        if(holes)throw std::runtime_error("Rotated plate left "+std::to_string(holes)+" holes");
    });
    test("ui_masked_preview_plate_covers_offscreen_layer",[]{
        MainWindow window(true);Document document;document.id=newId();document.width=64;document.height=48;
        Layer floor;floor.id=newId();floor.name="Floor";floor.transform={0,0,64,48};floor.transform.sampling=Transform::Sampling::Nearest;floor.raster=Raster::filled(64,48,{0,0,80,255});
        Layer moving;moving.id=newId();moving.name="Partial";moving.transform={-12,8,16,16};moving.transform.sampling=Transform::Sampling::Nearest;moving.raster=Raster::filled(16,16,{255,0,0,255});moving.mask=Mask{solidMask(16,16)};
        const auto id=moving.id;const auto start=moving.transform;document.layers.push_back(std::move(floor));document.layers.push_back(std::move(moving));
        auto& project=window.addProject(document);setup(window,project);showCanvas(window);control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        project.active=id;project.selected={id};
        auto gate=std::make_shared<std::atomic_bool>(false);compositeJob(window)->setProceedGate(gate);
        drag(project,{-4,16},{16,20});waitPreview(project,id);
        Layer probe=project.document->layers.back();probe.transform=start;
        const auto units=project.canvas->viewportBounds().units;const auto expected=ui::movingLayerPlateBounds(probe,units);
        const auto plate=project.canvas->previewPlate();
        require(expected.valid&&plate.has_value(),"Masked move did not install a full-layer plate");
        require(std::abs(plate->x-expected.x)<1e-4&&std::abs(plate->y-expected.y)<1e-4&&plate->width==expected.pixelsWide&&plate->height==expected.pixelsHigh,"Preview plate was cropped to the starting viewport");
        require(expected.x<0,"Offscreen masked pixels were outside the preview plate");
        const auto view=project.canvas->viewportBounds();
        require(std::abs(plate->x-view.x)>0.5||plate->width!=std::max(1,int(std::ceil(view.width/view.units))),"Preview plate reused the viewport crop");
    });
    test("ui_click_selects_shape_above_image",[]{
        MainWindow window(true);auto document=example();
        auto shape=editing::createShapeLayer({20,16,12,10},{editing::ShapeKind::Rectangle,1,0,0},"Mark");
        require(shape.has_value(),"Shape layer was not created");
        const auto shapeId=shape->id;document.layers.push_back(std::move(*shape));
        auto& project=window.addProject(std::move(document));setup(window,project);showCanvas(window);
        const auto imageId=project.document->layers.front().id;
        project.active=imageId;project.selected={imageId};project.maskSelected=true;
        const auto undo=project.history.undoCount();
        down(project,{26,21});up(project,{26,21});
        require(project.active==shapeId&&project.selected==std::vector<std::string>{shapeId}&&!project.maskSelected,"Click did not select the shape above the image");
        require(project.history.undoCount()==undo,"Selecting the shape added history");
        down(project,{4,4});up(project,{4,4});
        require(project.active==imageId&&project.selected==std::vector<std::string>{imageId},"Click outside the shape did not restore the image");
        require(project.history.undoCount()==undo,"Selecting the image added history");
        control<QCheckBox>(window,"transformAutoSelect")->setChecked(false);
        down(project,{26,21});up(project,{26,21});
        require(project.active==imageId&&project.selected==std::vector<std::string>{imageId},"Auto-select off changed the selection");
        require(project.history.undoCount()==undo,"A click without movement added history");
    });
    test("ui_move_ignores_grid_snap_while_the_grid_is_hidden",[]{
        // A remembered Snap To Grid choice must not pull a layer onto lines the canvas does not show.
        MainWindow window(true);Document d;d.id=newId();d.width=1000;d.height=1000;
        Layer back;back.id=newId();back.name="Back";back.transform={0,0,1000,1000};back.raster=Raster::filled(1000,1000,{255,255,255,255});d.layers.push_back(back);
        Layer square;square.id=newId();square.name="Square";square.transform={103,207,200,200};square.raster=Raster::filled(200,200,{220,40,40,255});d.layers.push_back(square);
        auto& project=window.addProject(d);showCanvas(window);project.canvas->zoom=1;project.active=square.id;project.selected={square.id};
        auto* gridSnap=control<QAction>(window,"snapGrid");auto* gridShown=control<QAction>(window,"viewLayoutGrid");
        if(!gridSnap->isChecked())gridSnap->trigger();
        require(gridSnap->isChecked()&&!gridShown->isChecked(),"Expected Snap To Grid with a hidden grid");
        const auto& moved=[&]()->const Transform&{return project.document->layers.back().transform;};
        down(project,{203,307});move(project,{207,310});require(!project.canvas->hasSnapGuides(),"A hidden grid showed snap guides");up(project,{207,310});
        require(moved().x==107&&moved().y==210,"A hidden grid pulled the moved layer");
        gridShown->trigger();require(gridShown->isChecked(),"Layout grid did not show");
        drag(project,{207,310},{211,311});require(moved().x==100&&moved().y==200,"A shown grid must still snap the moved layer");
        require(project.history.undoCount()==2,"Each move must be one undo step");
        gridSnap->trigger();
    });
    test("ui_hidden_guides_snap_neither_a_layer_nor_a_crop",[]{
        MainWindow window(true);Document d;d.id=newId();d.width=1000;d.height=1000;
        Layer back;back.id=newId();back.name="Back";back.transform={0,0,1000,1000};back.raster=Raster::filled(1000,1000,{255,255,255,255});d.layers.push_back(back);
        Layer square;square.id=newId();square.name="Square";square.transform={103,207,200,200};square.raster=Raster::filled(200,200,{220,40,40,255});d.layers.push_back(square);
        d.guides={{newId(),false,112},{newId(),true,215}};
        auto& project=window.addProject(d);showCanvas(window);project.canvas->zoom=1;project.active=square.id;project.selected={square.id};
        auto* extras=control<QAction>(window,"viewShowExtras");auto* guides=control<QAction>(window,"viewGuides");
        const auto command=[&](const char* id){for(auto* item:window.findChildren<QAction*>())if(item->property("commandId").toString()==id){item->trigger();return;}throw std::runtime_error(std::string("Missing command ")+id);};
        const auto& moved=[&]()->const Transform&{return project.document->layers.back().transform;};
        const auto undo=[&]{command("edit.undo");require(moved().x==103&&moved().y==207,"Undo did not restore the layer");};
        const auto cropCorner=[&]{
            command("tool.crop");project.canvas->zoom=1;drag(project,{600,600},{118,221});const auto frame=project.canvas->cropOverlay();require(frame.has_value(),"Crop frame missing");
            const Point corner{frame->x,frame->y};command("crop.cancel");command("tool.move");return corner;
        };
        const auto expectFree=[&](const char* how){
            drag(project,{203,307},{207,310});require(moved().x==107&&moved().y==210,how);undo();
            const auto corner=cropCorner();require(corner.x==118&&corner.y==221,how);
        };
        extras->trigger();expectFree("Guides hidden by Show Extras still snapped");extras->trigger();
        guides->trigger();expectFree("Guides turned off in View still snapped");guides->trigger();
        drag(project,{203,307},{207,310});require(moved().x==112&&moved().y==215,"Restored guides did not snap the layer");undo();
        const auto corner=cropCorner();require(corner.x==112&&corner.y==215,"Restored guides did not snap the crop");
    });
    std::cout<<"{\"suite\":\"transform_ui\",\"passed\":"<<passed<<",\"failed\":"<<failed<<",\"mac_differential\":false,\"visual_acceptance\":false}\n";return failed?1:0;
}
