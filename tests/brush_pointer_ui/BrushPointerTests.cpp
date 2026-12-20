#include <QStatusBar>
#include "ui/MainWindow.h"
#include "ui/MouseHistory.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QKeyEvent>
#include <QSettings>
#include <QSlider>
#include <QTemporaryDir>
#include <QToolButton>
#include <functional>
#include <iostream>
#include <WinDef.h>
#include <WinUser.h>
#include <stdexcept>
using namespace compositor;
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
void closeEnough(double a,double b,const char* message){require(std::abs(a-b)<1e-7,message);}
void key(MainWindow& window,int code,Qt::KeyboardModifiers modifiers=Qt::NoModifier){QKeyEvent event(QEvent::KeyPress,code,modifiers);QApplication::sendEvent(&window,&event);}
template<class T>T* control(MainWindow& window,const char* name){auto* value=window.findChild<T*>(name);require(value!=nullptr,"Brush pointer control missing");return value;}
Document example(){Document document;document.id=newId();document.width=64;document.height=48;Layer layer;layer.id=newId();layer.transform={0,0,64,48};layer.raster=Raster::filled(64,48,{0,0,255,255});document.layers.push_back(layer);return document;}
QList<QDoubleSpinBox*> brushTip(MainWindow& window){auto* bar=control<QToolBar>(window,"brushOptions");auto controls=bar->findChildren<QDoubleSpinBox*>();require(controls.size()==3,"Brush settings controls differ");return controls;}
void callbacks(NativeCanvas& canvas){require(bool(canvas.rightPointerDown)&&bool(canvas.rightPointerMove)&&bool(canvas.pointerHover)&&bool(canvas.pointerLeave)&&bool(canvas.navigationAllowed),"Root brush pointer callback missing");}
void historyCommand(MainWindow& window,const QString& id){
    for(auto* action:window.findChildren<QAction*>())if(action->property("commandId").toString()==id){
        require(action->isEnabled(),"History command disabled");
        action->trigger();return;
    }
    throw std::runtime_error("Missing history command");
}
Pixel viewportPixel(NativeCanvas& canvas,int x,int y){
    require(bool(canvas.viewportProvider),"Missing viewport provider");
    auto frame=canvas.viewportProvider(0,0,64,48,1);
    require(bool(frame.raster),"Viewport composite missing");
    return frame.raster->pixel(x,y);
}
void dab(NativeCanvas& canvas,QPointF point,Qt::KeyboardModifiers modifiers={}){canvas.pointerDown(point,modifiers);canvas.pointerUp(point,modifiers);}
}
int main(int argc,char** argv){QApplication app(argc,argv);QTemporaryDir preferences;
    if(!preferences.isValid())return 2;
    QCoreApplication::setOrganizationName("CompositorFixture");
    QCoreApplication::setApplicationName("BrushPointer");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,preferences.path());
    QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,preferences.path());
    int passed=0,failed=0;auto test=[&](const char* name,const std::function<void()>& run){try{run();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception& error){++failed;std::cout<<"FAIL "<<name<<": "<<error.what()<<'\n';}};
    test("brush_pointer_right_drag_size_hardness_original_baseline",[]{MainWindow window(true);auto& project=window.addProject(example());auto& canvas=*project.canvas;callbacks(canvas);key(window,Qt::Key_B);auto tip=brushTip(window);tip[0]->setValue(40);tip[1]->setValue(25);canvas.zoomAt(canvas.devicePixelRatioF()*2,{200,150});const auto original=project.document;require(canvas.rightPointerDown({100,100},{}),"Brush right drag refused");canvas.rightPointerMove({120,900},{},false);closeEnough(tip[0]->value(),60,"Size did not follow pointer in DIPs");closeEnough(tip[1]->value(),25,"Vertical movement changed hardness");canvas.rightPointerMove({140,100},Qt::ShiftModifier,false);closeEnough(tip[0]->value(),40,"Shift failed to restore press diameter");closeEnough(tip[1]->value(),45,"Hardness not original plus dx/200");canvas.rightPointerMove({140,-900},{},false);closeEnough(tip[0]->value(),80,"Modifier switch accumulated previous diameter");closeEnough(tip[1]->value(),25,"Size mode failed to restore press hardness");canvas.rightPointerMove({150,100},{},true);require(project.document==original&&project.history.undoCount()==0,"Tip gesture changed document/history");});
    test("brush_pointer_limits_and_tool_tip_families",[]{MainWindow window(true);auto& project=window.addProject(example());auto& canvas=*project.canvas;callbacks(canvas);key(window,Qt::Key_B);auto tip=brushTip(window);tip[0]->setValue(40);canvas.zoomAt(canvas.devicePixelRatioF(),{200,150});require(canvas.rightPointerDown({100,100},{}),"Size press refused");canvas.rightPointerMove({-10000,100},{},false);closeEnough(tip[0]->value(),1,"Minimum diameter");canvas.rightPointerMove({10000,100},{},false);closeEnough(tip[0]->value(),2000,"Maximum diameter");canvas.rightPointerMove({10000,100},{},true);control<QAction>(window,"retouchClone")->trigger();control<QDoubleSpinBox>(window,"retouchDiameter")->setValue(18);require(canvas.rightPointerDown({100,100},{}),"Clone tip press refused");canvas.rightPointerMove({108,100},{},false);closeEnough(control<QDoubleSpinBox>(window,"retouchDiameter")->value(),34,"Clone family tip unchanged");canvas.rightPointerMove({108,100},{},true);key(window,Qt::Key_B);closeEnough(tip[0]->value(),2000,"Clone tip contaminated Brush family");});
    test("brush_pointer_hover_leave_space_and_interruption",[]{MainWindow window(true);auto& project=window.addProject(example());auto& canvas=*project.canvas;callbacks(canvas);QCursor::setPos(canvas.mapToGlobal(QPoint(-1000,-1000)));key(window,Qt::Key_B);canvas.pointerHover({100,100},{});require(canvas.cursor().shape()==Qt::BlankCursor,"Brush native pointer not hidden behind circle");canvas.pointerLeave();require(canvas.cursor().shape()!=Qt::BlankCursor,"Brush cursor survived leave");canvas.pointerHover({100,100},{});key(window,Qt::Key_Space);require(!canvas.rightPointerDown({100,100},{}),"Space allowed a tip edit");canvas.pointerInterrupted();require(canvas.rightPointerDown({100,100},{}),"Interruption did not clear Space");canvas.pointerInterrupted();require(canvas.cursor().shape()!=Qt::BlankCursor,"Interrupted brush cursor remained hidden");});
    test("brush_pointer_busy_raster_and_transform_navigation_guard",[]{MainWindow window(true);auto& project=window.addProject(example());auto& canvas=*project.canvas;callbacks(canvas);key(window,Qt::Key_B);project.canvas->pointerDown({20,20},{});require(!canvas.navigationAllowed(),"Navigation allowed during brush");require(!canvas.rightPointerDown({100,100},{}),"Tip changed during captured brush");project.canvas->pointerCancel();require(canvas.navigationAllowed(),"Brush cancellation retained navigation lock");key(window,Qt::Key_V);canvas.zoomAt(10,{200,150});control<QCheckBox>(window,"transformSnapping")->setChecked(false);canvas.pointerDown({32,24},{});require(!canvas.navigationAllowed(),"Navigation allowed during transform drag");canvas.pointerCancel();require(canvas.navigationAllowed(),"Transform cancel retained navigation lock");});
    test("animated_layer_brush_origin",[]{
        for(bool warp:{false,true}){
            Document d;d.id=newId();d.width=360;d.height=360;
            Layer l;l.id=newId();l.transform={0,0,360,360};l.raster=Raster::filled(360,360,{50,60,70,255});
            l.animation=GifAnimation{{{l.raster,1000},{l.raster,1000}},0};d.layers.push_back(l);
            MainWindow window(warp);auto& project=window.addProject(d);auto& canvas=*project.canvas;key(window,Qt::Key_B);
            require(bool(canvas.viewportProvider),"Missing viewport provider");
            auto checkOrigin=[&]{auto frame=canvas.viewportProvider(0,0,360,360,1);require(bool(frame.raster)&&frame.raster->pixel(0,0)==Pixel{50,60,70,255},"Brush preview painted origin");};
            checkOrigin();canvas.pointerDown({180,180},{});checkOrigin();
            for(int i=1;i<=12;++i){canvas.pointerMove({180.+i,180.+i},{});checkOrigin();}
            canvas.pointerUp({192,192},{});checkOrigin();
            require(project.document->layers[0].raster->pixel(0,0)==Pixel{50,60,70,255},"Brush committed a mark at origin");
        }
    });
    test("live_stroke_reaches_the_canvas_before_release",[]{
        enum class Edit {Paint,Erase,Mask};
        for(Edit edit:{Edit::Paint,Edit::Erase,Edit::Mask})for(double units:{1.,7.}){
            Document input;input.id=newId();input.width=1050;input.height=700;
            for(Pixel color:{Pixel{200,200,200,255},Pixel{0,0,255,255}}){
                Layer layer;layer.id=newId();layer.transform={0,0,1050,700};layer.raster=Raster::filled(1050,700,color);
                input.layers.push_back(layer);
            }
            if(edit==Edit::Mask)input.layers[1].mask=Mask{std::make_shared<GrayRaster>(GrayRaster{1050,700,std::vector<uint8_t>(1050*700,255)})};
            MainWindow window(true);window.resize(1200,900);
            auto& project=window.addProject(input);auto& canvas=*project.canvas;
            window.show();QApplication::processEvents();
            key(window,edit==Edit::Erase?Qt::Key_E:Qt::Key_B);
            brushTip(window)[0]->setValue(80);
            if(edit==Edit::Mask){
                QComboBox* target=nullptr;
                for(auto* box:window.findChildren<QComboBox*>())if(box->accessibleName()=="Editing target")target=box;
                require(target,"Mask target missing");
                target->setCurrentIndex(1);
                control<QCheckBox>(window,"paintMaskWhite")->setChecked(false);
            }
            canvas.zoomAt(1/units,{canvas.width()/2.,canvas.height()/2.});
            CompositeViewport shown;
            const auto provider=canvas.viewportProvider;
            canvas.viewportProvider=[&](double x,double y,double w,double h,double u){shown=provider(x,y,w,h,u);return shown;};
            canvas.invalidateComposite();canvas.repaint();
            require(bool(shown.raster),"Canvas did not request its composite");
            const auto at=[&](QPointF point){
                return shown.raster->pixel(int((point.x()-shown.documentX)/shown.unitsPerPixel),int((point.y()-shown.documentY)/shown.unitsPerPixel));
            };
            const Pixel blue{0,0,255,255},painted=edit==Edit::Paint?Pixel{0,0,0,255}:Pixel{200,200,200,255};
            const QPointF start=canvas.documentPoint({canvas.width()/2.-60,canvas.height()/2.}),end=canvas.documentPoint({canvas.width()/2.+60,canvas.height()/2.});
            require(at(start)==blue&&at(end)==blue,"Canvas fixture differs");
            const auto original=project.document;
            canvas.pointerDown(start,{});canvas.repaint();
            require(at(start)==painted&&at(end)==blue,"Press did not reach the canvas");
            canvas.pointerMove(end,{});canvas.repaint();
            require(at(start)==painted&&at((start+end)/2)==painted&&at(end)==painted,"Live stroke did not reach the canvas");
            require(project.document==original&&project.history.undoCount()==0,"Live stroke changed the document");
            canvas.pointerCancel();canvas.repaint();
            require(at(start)==blue&&at((start+end)/2)==blue&&at(end)==blue,"Cancel left the live stroke on the canvas");
            require(project.document==original&&project.history.undoCount()==0,"Cancel changed the document or history");
            canvas.pointerDown(start,{});canvas.pointerMove(end,{});canvas.repaint();
            const auto live=shown;
            const auto view=canvas.viewportBounds();
            canvas.pointerUp(end,{});canvas.repaint();
            require(project.history.undoCount()==1,"Stroke was not one undo step");
            require(live.documentX==shown.documentX&&live.documentY==shown.documentY&&live.unitsPerPixel==shown.unitsPerPixel,"Viewport moved when the stroke was committed");
            for(int y=0;y<live.raster->height;++y)for(int x=0;x<live.raster->width;++x){
                const double left=live.documentX+x*units,top=live.documentY+y*units;
                if(left<view.x||top<view.y||left+units>view.x+view.width||top+units>view.y+view.height)continue;
                require(live.raster->pixel(x,y)==shown.raster->pixel(x,y),"Committed stroke differs from its preview");
            }
            const auto committed=project.document;
            historyCommand(window,"edit.undo");canvas.repaint();
            require(project.document==original&&at((start+end)/2)==blue,"Undo did not restore the canvas");
            historyCommand(window,"edit.redo");canvas.repaint();
            require(project.document==committed&&at((start+end)/2)==painted,"Redo did not restore the stroke");
        }
    });
    test("mouse_path_between_events",[]{
        using Path=std::vector<QPoint>;
        const std::vector<ui::MouseHistoryPoint> history{{{50,50},20},{{40,90},19},{{40,90},18},{{-30,10},18},{{10,10},17},{{5,5},17},{{0,0},16}};
        require(ui::mousePathBetween(history,{{5,5},17},false)==Path{{10,10},{-30,10},{40,90}},"Path does not start after the previous event");
        require(ui::mousePathBetween(history,{{5,5},17},true)==Path{{-30,10},{40,90}},"Path includes points from before the press");
        require(ui::mousePathBetween(history,{{50,50},20},false).empty(),"Repeated event replayed its path");
        require(ui::mousePathBetween(history,{{1,1},2},false).size()==5,"Path lost points newer than the previous event");
        require(ui::mousePathBetween({},{{1,1},2},false).empty(),"Missing history produced points");
        const std::vector<ui::MouseHistoryPoint> wrapped{{{9,9},2},{{8,8},1},{{7,7},0xfffffffeu}};
        require(ui::mousePathBetween(wrapped,{{7,7},0xfffffffeu},false)==Path{{8,8}},"Clock wrap lost the path");
    });
    test("native_mouse_history_pairing_and_gating",[]{
        struct TestCanvas : NativeCanvas { using NativeCanvas::NativeCanvas; using NativeCanvas::nativeEvent; using NativeCanvas::takePassedPoints; };
        TestCanvas canvas(true);canvas.resize(200,200);canvas.show();QApplication::processEvents();
        auto local=[&](QPoint point){POINT converted{point.x(),point.y()};const double scale=canvas.devicePixelRatioF();if(!ScreenToClient(reinterpret_cast<HWND>(canvas.winId()),&converted))return QPointF(point.x()/scale,point.y()/scale);return QPointF(converted.x/scale,converted.y/scale);};
        auto send=[&](UINT message,POINT point,uint32_t time){MSG msg{};msg.message=message;msg.pt=point;msg.time=time;msg.hwnd=reinterpret_cast<HWND>(canvas.winId());qintptr result=0;canvas.nativeEvent("windows_generic_MSG",&msg,&result);};
        const uint32_t base=GetTickCount()+100000;
        canvas.setMouseHistoryEnabled(true);
        send(WM_LBUTTONDOWN,{10,10},base);send(WM_MOUSEMOVE,{20,10},base+1);send(WM_MOUSEMOVE,{35,10},base+2);
        const auto delivered=canvas.takePassedPoints(local({35,10}));
        require(std::any_of(delivered.begin(),delivered.end(),[&](const QPointF& p){return std::abs(p.x()-local({20,10}).x())<1&&std::abs(p.y()-local({20,10}).y())<1;}),"Undelivered native move was lost");
        send(WM_LBUTTONUP,{35,10},base+3);
        canvas.setMouseHistoryEnabled(false);
        send(WM_LBUTTONDOWN,{50,10},base+4);send(WM_MOUSEMOVE,{60,10},base+5);
        canvas.setMouseHistoryEnabled(true);
        require(canvas.takePassedPoints(local({60,10})).empty(),"Disabled mouse history recorded a move");
        MSG wrongType{};wrongType.message=WM_LBUTTONDOWN;wrongType.pt={70,10};wrongType.time=base+6;wrongType.hwnd=reinterpret_cast<HWND>(canvas.winId());qintptr result=0;canvas.nativeEvent("not_a_windows_message",&wrongType,&result);
        send(WM_MOUSEMOVE,{80,10},base+7);
        require(canvas.takePassedPoints(local({80,10})).empty(),"Non-Windows native event set the mouse anchor");
        send(WM_LBUTTONDOWN,{-20,10},base+8);send(WM_MOUSEMOVE,{-5,10},base+9);send(WM_MOUSEMOVE,{10,10},base+10);
        const auto negative=canvas.takePassedPoints(local({10,10}));
        require(std::any_of(negative.begin(),negative.end(),[&](const QPointF& p){return std::abs(p.x()-local({-5,10}).x())<1&&std::abs(p.y()-local({-5,10}).y())<1;}),"Negative-coordinate move was lost");
        send(WM_LBUTTONDOWN,{100,10},base+11);send(WM_MOUSEMOVE,{110,10},base+12);send(WM_CAPTURECHANGED,{0,0},base+13);send(WM_MOUSEMOVE,{120,10},base+14);
        require(canvas.takePassedPoints(local({120,10})).empty(),"Move after capture loss was recorded");
    });
    test("passed_points_are_painted_in_one_stroke",[]{
        for(int code:{Qt::Key_B,Qt::Key_E}){
            MainWindow window(true);auto& project=window.addProject(example());auto& canvas=*project.canvas;
            key(window,code);brushTip(window)[0]->setValue(4);
            const auto original=project.document;
            canvas.pointerDown({8.5,8.5},{});
            NativeCanvas::PointerSample sample(12.5,8.5);sample.passed={{30.5,40.5},{56.5,8.5}};
            canvas.pointerMove(sample,{});
            canvas.pointerUp({12.5,8.5},{});
            require(project.history.undoCount()==1,"Passed points split the stroke");
            const auto& raster=*project.document->layers[0].raster;
            for(auto point:{QPoint{8,8},{30,38},{56,8},{12,8}})require(raster.pixel(point.x(),point.y())!=Pixel{0,0,255,255},"A passed point was not painted");
            historyCommand(window,"edit.undo");
            require(project.document==original,"Undo did not restore the document");
        }
    });
    test("pen_pressure_controls_history_and_mouse_fallback",[]{
        MainWindow window(true);
        auto& project=window.addProject(example());
        const auto original=project.document;
        key(window,Qt::Key_B);
        auto* size=control<QToolButton>(window,"brushPressureSize");
        auto* opacity=control<QToolButton>(window,"brushPressureOpacity");
        require(!size->isChecked()&&!opacity->isChecked(),"Pressure defaults must be off");
        size->click();
        require(size->isChecked()&&!opacity->isChecked(),"Toggling size changed opacity");
        opacity->click();
        brushTip(window)[0]->setValue(16);
        auto& canvas=*project.canvas;
        const QPointF point(24.5,24.5);
        canvas.pointerDown({point,0.25},{});
        require(project.brushPreview&&!size->isEnabled()&&!opacity->isEnabled(),"Pressure controls remained editable during the stroke");
        canvas.pointerCancel();
        require(!project.brushPreview&&project.document==original&&project.history.undoCount()==0,"Cancelling pen stroke changed the project");
        canvas.pointerDown({point,0.25},{});
        canvas.pointerUp({point,0.25},{});
        require(project.history.undoCount()==1&&!project.brushPreview,"Pen stroke did not create exactly one undo entry");
        const auto painted=project.document;
        const auto raster=painted->layers[0].raster;
        require(raster->pixel(24,24).b==191&&raster->pixel(29,24).b==255,"Pen did not honor both pressure toggles");
        auto command=[&](const QString& id){
            for(auto* action:window.findChildren<QAction*>())if(action->property("commandId").toString()==id){
                require(action->isEnabled(),"History command disabled");
                action->trigger();return;
            }
            throw std::runtime_error("Missing history command");
        };
        command("edit.undo");
        require(project.document==original,"Undo did not restore original pixels");
        command("edit.redo");
        require(project.document==painted,"Redo did not restore pen pixels");
        canvas.pointerDown({42.5,24.5},{});
        canvas.pointerUp({42.5,24.5},{});
        require(project.document->layers[0].raster->pixel(47,24).b==0,"Mouse did not use full size and opacity");
        MainWindow reopened(true);
        reopened.addProject(example());
        require(control<QToolButton>(reopened,"brushPressureSize")->isChecked()&&
                control<QToolButton>(reopened,"brushPressureOpacity")->isChecked(),"Pressure preferences were not restored");
    });
    test("pencil_mode_controls_history_and_project_isolation",[]{
        MainWindow window(true);
        auto& project=window.addProject(example());
        auto& canvas=*project.canvas;callbacks(canvas);
        key(window,Qt::Key_B);
        auto* box=control<QCheckBox>(window,"brushAntialias");
        auto* slider=control<QSlider>(window,"brushHardnessSlider");
        auto tip=brushTip(window);
        require(box->isChecked()&&tip[1]->isEnabled()&&slider->isEnabled(),"Anti-alias must default to on");
        tip[0]->setValue(9);tip[1]->setValue(50);
        box->click();
        require(!box->isChecked()&&!tip[1]->isEnabled()&&!slider->isEnabled(),"Hardness stayed available without anti-aliasing");
        key(window,Qt::Key_BraceRight,Qt::ShiftModifier);
        closeEnough(tip[1]->value(),50,"Keyboard changed the unavailable hardness");
        canvas.zoomAt(canvas.devicePixelRatioF(),{200,150});
        require(canvas.rightPointerDown({100,100},Qt::ShiftModifier),"Brush right drag refused");
        canvas.rightPointerMove({140,100},Qt::ShiftModifier,false);
        closeEnough(tip[1]->value(),50,"Drag changed the unavailable hardness");
        canvas.rightPointerMove({100,100},Qt::ShiftModifier,true);
        tip[0]->setValue(9);
        const auto original=project.document;
        canvas.pointerDown({20.3,20.6},{});
        require(!box->isEnabled(),"Anti-alias remained editable during the stroke");
        canvas.pointerMove({40.7,31.2},{});
        canvas.pointerUp({40.7,31.2},{});
        require(project.history.undoCount()==1,"Pencil stroke was not one undo step");
        const auto painted=project.document;
        bool black=false;
        for(int y=0;y<48;++y)for(int x=0;x<64;++x){
            const auto pixel=painted->layers[0].raster->pixel(x,y);
            require(pixel==Pixel{0,0,0,255}||pixel==Pixel{0,0,255,255},"Committed pencil stroke has a soft pixel");
            black|=pixel.b==0;
        }
        require(black,"Pencil painted nothing");
        historyCommand(window,"edit.undo");
        require(project.document==original,"Undo did not restore the original pixels");
        historyCommand(window,"edit.redo");
        require(project.document==painted,"Redo did not restore the pencil pixels");
        key(window,Qt::Key_E);
        require(!box->isChecked(),"Eraser did not share the pencil mode");
        window.addProject(example());
        key(window,Qt::Key_B);
        require(box->isChecked()&&tip[1]->isEnabled(),"Pencil mode leaked into another project");
        box->click();box->click();
        require(box->isChecked()&&tip[1]->isEnabled()&&slider->isEnabled(),"Hardness did not come back");
        closeEnough(tip[1]->value(),100,"Second project hardness differs from its default");
    });
    test("mouse_strokes_undo_redo_eraser_escape_and_noop",[]{
        MainWindow window(true);
        auto& project=window.addProject(example());
        key(window,Qt::Key_B);
        brushTip(window)[0]->setValue(8);
        auto& canvas=*project.canvas;
        const auto original=*project.document;
        const Pixel blue{0,0,255,255},black{0,0,0,255};
        dab(canvas,{16.5,16.5});
        dab(canvas,{48.5,24.5});
        require(project.history.undoCount()==2&&project.history.undoName()=="Brush","Two mouse strokes did not record two Brush steps");
        require(project.document->layers[0].raster->pixel(16,16)==black&&project.document->layers[0].raster->pixel(48,24)==black,"Mouse dabs missed their centers");
        require(viewportPixel(canvas,16,16)==black&&viewportPixel(canvas,48,24)==black,"Viewport missed a committed dab");
        historyCommand(window,"edit.undo");
        require(project.document->layers[0].raster->pixel(16,16)==black&&project.document->layers[0].raster->pixel(48,24)==blue,"Undo removed the first stroke");
        require(viewportPixel(canvas,16,16)==black&&viewportPixel(canvas,48,24)==blue,"Viewport kept the undone stroke");
        historyCommand(window,"edit.undo");
        require(*project.document==original&&viewportPixel(canvas,16,16)==blue&&viewportPixel(canvas,48,24)==blue,"Second undo did not restore the document and viewport");
        historyCommand(window,"edit.redo");
        require(project.document->layers[0].raster->pixel(16,16)==black&&project.document->layers[0].raster->pixel(48,24)==blue,"Redo restored more than the first stroke");
        historyCommand(window,"edit.redo");
        require(project.document->layers[0].raster->pixel(48,24)==black,"Second redo did not restore the second stroke");
        const auto beforeShift=project.history.undoCount();
        dab(canvas,{20.5,40.5},Qt::ShiftModifier);
        require(project.history.undoCount()==beforeShift+1,"Shift continuation was not one stroke");
        key(window,Qt::Key_E);
        const auto beforeErase=*project.document;
        dab(canvas,{16.5,16.5});
        require(project.history.undoCount()==beforeShift+2&&project.history.undoName()=="Erase","Eraser stroke was not one Erase step");
        require(project.document->layers[0].raster->pixel(16,16).a==0,"Eraser left the dab opaque");
        historyCommand(window,"edit.undo");
        require(*project.document==beforeErase,"Eraser undo did not restore the painted pixels");
        const auto beforeEscape=*project.document;
        const auto escapeCount=project.history.undoCount();
        canvas.pointerDown({40.5,10.5},{});
        canvas.pointerMove({44.5,14.5},{});
        canvas.pointerCancel();
        require(!project.brushPreview&&*project.document==beforeEscape&&project.history.undoCount()==escapeCount,"Escape changed the document or history");
        Document blank=example();blank.layers[0].raster=Raster::filled(64,48,{0,0,0,255});
        auto& plain=window.addProject(blank);
        key(window,Qt::Key_B);
        const auto untouched=*plain.document;
        const auto plainCount=plain.history.undoCount();
        dab(*plain.canvas,{24.5,24.5});
        require(*plain.document==untouched&&plain.history.undoCount()==plainCount,"Identical dab added a history step");
    });
    test("brush_commits_beside_open_opacity_edit",[]{
        MainWindow window(true);
        auto& project=window.addProject(example());
        key(window,Qt::Key_B);
        brushTip(window)[0]->setValue(8);
        auto* opacity=control<QSlider>(window,"layerOpacity");
        opacity->setSliderDown(true);
        opacity->setValue(40);
        closeEnough(project.document->layers[0].opacity,.4,"Opacity press did not edit the layer");
        require(project.history.undoCount()==0,"Open opacity transaction recorded early");
        dab(*project.canvas,{16.5,16.5});
        require(project.history.undoCount()==2&&project.history.undoName()=="Brush","Brush nested inside opacity was not its own step");
        require(project.document->layers[0].raster->pixel(16,16)==Pixel{0,0,0,255},"Opacity transaction blocked the dab");
        opacity->setValue(50);
        opacity->setValue(60);
        opacity->setSliderDown(false);
        require(project.history.undoCount()==3&&project.history.undoName()=="Layer Opacity","Remaining opacity drag was not grouped");
        historyCommand(window,"edit.undo");
        closeEnough(project.document->layers[0].opacity,.4,"Undo did not restore opacity after the stroke");
        historyCommand(window,"edit.undo");
        require(project.document->layers[0].raster->pixel(16,16)==Pixel{0,0,255,255}&&std::abs(project.document->layers[0].opacity-.4)<1e-6,"Undo did not remove only the stroke");
        historyCommand(window,"edit.undo");
        closeEnough(project.document->layers[0].opacity,1,"Opacity undo did not restore the layer");
    });
    test("mask_stroke_preserves_image_and_undo_restores_mask",[]{
        Document input=example();
        input.layers[0].mask=Mask{std::make_shared<GrayRaster>(GrayRaster{64,48,std::vector<uint8_t>(64*48,255)})};
        MainWindow window(true);
        auto& project=window.addProject(input);
        key(window,Qt::Key_B);
        brushTip(window)[0]->setValue(8);
        QComboBox* target=nullptr;
        for(auto* box:window.findChildren<QComboBox*>())if(box->accessibleName()=="Editing target")target=box;
        require(target,"Mask target missing");
        target->setCurrentIndex(1);
        control<QCheckBox>(window,"paintMaskWhite")->setChecked(false);
        require(project.maskSelected,"Mask target not selected");
        const auto before=*project.document;
        dab(*project.canvas,{16.5,16.5});
        const auto& layer=project.document->layers[0];
        require(layer.raster==before.layers[0].raster,"Mask stroke changed the image raster");
        require(layer.mask->raster->pixels[16*64+16]<255,"Mask dab did not change the mask");
        require(project.history.undoCount()==1&&project.history.undoName()=="Brush","Mask stroke did not record a Brush step");
        historyCommand(window,"edit.undo");
        require(*project.document==before&&!project.brushPreview,"Undo did not restore the mask and clear the preview");
    });
    test("brush_escape_preserves_open_opacity_edit",[]{
        MainWindow window(true);
        auto& project=window.addProject(example());
        key(window,Qt::Key_B);
        auto* opacity=control<QSlider>(window,"layerOpacity");
        opacity->setSliderDown(true);
        opacity->setValue(40);
        const Document during=*project.document;
        project.canvas->pointerDown({16.5,16.5},{});
        require(bool(project.brushPreview),"Stroke did not start over an open opacity edit");
        project.canvas->pointerCancel();
        require(!project.brushPreview&&*project.document==during&&project.history.undoCount()==0,"Escape rolled back the open opacity edit");
        opacity->setSliderDown(false);
        require(project.history.undoCount()==1&&project.history.undoName()=="Layer Opacity","Released opacity edit was lost");
    });
    test("reduced_stroke_keeps_both_undo_steps_under_history_budget",[]{
        // Another layer leaves 200 000 pixels of brush budget, so a stroke far from the 400 px layer (shown at 100 units) is rebuilt at display resolution.
        Document d;d.id=newId();d.width=d.height=600;
        Layer big;big.id=newId();big.transform={0,0,600,600};big.raster=Raster::filled(9990,9990,{0,0,0,0});
        Layer shown;shown.id=newId();shown.transform={100,100,100,100};
        auto raster=std::make_shared<Raster>(*Raster::filled(400,400));
        for(auto& tile:raster->tiles){auto fresh=std::make_shared<Raster::Tile>();for(auto& pixel:fresh->pixels)pixel={0,0,255,255};tile=std::move(fresh);}
        shown.raster=raster;d.layers={big,shown};
        MainWindow window(true);auto& project=window.addProject(d);key(window,Qt::Key_B);brushTip(window)[0]->setValue(8);
        project.active=shown.id;
        const auto original=*project.document;project.history.byteLimit=1000000; // below the 1 MiB layer the first stroke replaces
        auto& canvas=*project.canvas;
        for(double x:{300.5,550.5}){canvas.pointerDown({110.5,110.5},{});canvas.pointerMove({x,110.5},{});canvas.pointerUp({x,110.5},{});}
        require(project.history.undoCount()==2,"Both far strokes should stay undoable");
        require(window.statusBar()->currentMessage().contains("resolution"),"A reduced stroke should say the layer changed resolution");
        historyCommand(window,"edit.undo");historyCommand(window,"edit.undo");
        require(*project.document==original,"Two undos did not restore the original layer");
    });
    std::cout<<"{\"suite\":\"brush_pointer_ui\",\"passed\":"<<passed<<",\"failed\":"<<failed<<",\"mac_differential\":false,\"visual_acceptance\":false}\n";return failed?1:0;
}
