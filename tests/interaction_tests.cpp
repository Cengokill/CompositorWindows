#include "ui/MainWindow.h"
#include "ui/SegmentedControl.h"
#include <QPushButton>
#include <QApplication>
#include <QLineEdit>
#include <QTreeWidget>
#include <QDir>
#include <QMouseEvent>
#include <QTest>
#include <QTemporaryDir>
#include "persistence/ProjectStore.h"
#include <filesystem>
#include <functional>
#include <atomic>
#include <deque>
#include <memory>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <iostream>
#include <stdexcept>
using namespace compositor;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class T>T* named(MainWindow&w,const char*name){auto* result=w.findChild<T*>(name);require(result,"Missing named control");return result;}
void action(MainWindow&w,const QString&text){for(auto*a:w.findChildren<QAction*>())if(a->text()==text){a->trigger();return;}throw std::runtime_error("Missing action");}
Document example(){Document d;d.id=newId();d.width=128;d.height=96;Layer l;l.id=newId();l.name="Layer";l.transform={0,0,128,96};l.raster=Raster::filled(128,96,{80,110,130,255});d.layers.push_back(l);return d;}
void drag(EditorProject&p,Point a,Point b){p.canvas->pointerDown({a.x,a.y},{});p.canvas->pointerMove({b.x,b.y},{});p.canvas->pointerUp({b.x,b.y},{});}
void showRulers(MainWindow&w){auto* rulers=w.findChild<QAction*>("viewRulers");require(rulers&&!rulers->isChecked()&&w.canvas()&&!w.canvas()->showRulers,"Rulers command missing");rulers->trigger();require(rulers->isChecked()&&w.canvas()->showRulers,"Showing rulers failed");}
// Save runs on a worker; tests that inspect the written package or path wait for its completion.
void awaitSave(EditorProject&p){for(int i=0;i<20000&&!p.saveJob.isNull();++i)QTest::qWait(1);require(p.saveJob.isNull(),"Background save did not finish");}
// Holds the next background write on the worker until open(). The wait is capped so a failed test cannot hang.
struct WriteGate{
    std::shared_ptr<std::atomic_bool> entered=std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> release=std::make_shared<std::atomic_bool>(false);
    std::function<void()> hook()const{auto e=entered,r=release;return [e,r]{e->store(true);for(int i=0;i<10000&&!r->load();++i)QThread::msleep(1);};}
    void open()const{release->store(true);}
};
// Counts key presses that reach the object it watches.
struct KeyProbe:QObject{int presses=0;bool eventFilter(QObject*,QEvent*event)override{if(event->type()==QEvent::KeyPress)++presses;return false;}};
QAction* commandAction(MainWindow&w,const char* id){for(auto*a:w.findChildren<QAction*>())if(a->property("commandId").toString()==id)return a;throw std::runtime_error("Missing command");}
// Answers modal message boxes in order while a nested loop runs, and records their text.
struct MessageAnswers{
    QTimer timer;
    std::deque<QMessageBox::StandardButton> answers;
    QStringList texts;
    MessageAnswers(MainWindow& window,std::deque<QMessageBox::StandardButton> queued):answers(std::move(queued)){
        timer.setInterval(5);
        QObject::connect(&timer,&QTimer::timeout,&window,[this,&window]{
            for(auto* box:window.findChildren<QMessageBox*>()){
                if(!box->isVisible()||answers.empty())continue;
                texts.append(box->text());
                auto* button=box->button(answers.front());answers.pop_front();
                if(button)button->click();else box->accept();
            }
        });
        timer.start();
    }
};
void stroke(EditorProject&p){p.canvas->pointerDown({30,30},{});p.canvas->pointerMove({60,50},{});p.canvas->pointerUp({60,50},{});}
}
int main(int argc,char**argv){QApplication app(argc,argv);std::cout<<std::unitbuf;int passed=0,failed=0;
auto test=[&](const char*name,const std::function<void()>&fn){if(argc>1&&std::string(argv[1])!=name)return;std::cout<<"START "<<name<<'\n';try{fn();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception&e){++failed;std::cout<<"FAIL "<<name<<": "<<e.what()<<'\n';}};
test("appearance_cannot_modify_pending_transform",[]{
 MainWindow w(true);auto&p=w.addProject(example());auto*blend=named<QComboBox>(w,"layerBlend");auto*opacity=named<QSlider>(w,"layerOpacity");
 named<QAction>(w,"freeTransform")->trigger();require(!blend->isEnabled()&&!opacity->isEnabled(),"Appearance enabled during transform");
 blend->setCurrentIndex(3);opacity->setValue(34);QTest::keyClick(&w,Qt::Key_5);
 require(p.document->layers.front().blend==Blend::Normal&&p.document->layers.front().opacity==1,"Pending appearance callback mutated draft");
 named<QAction>(w,"applyTransform")->trigger();require(p.history.undoCount()==0&&blend->isEnabled()&&opacity->isEnabled(),"No-op transform added hidden appearance edit");
 opacity->setValue(61);require(p.document->layers.front().opacity==.61&&p.history.undoCount()==1,"Appearance unavailable after transform");
});
test("appearance_locked_for_captured_brush",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Brush (B)");auto*blend=named<QComboBox>(w,"layerBlend");auto*opacity=named<QSlider>(w,"layerOpacity");
 auto*percent=named<QLineEdit>(w,"layerOpacityPercent");auto unlocked=[&]{return blend->isEnabled()&&opacity->isEnabled()&&percent->isEnabled();};
 const auto before=p.document;p.canvas->pointerDown({30,30},{});require(!blend->isEnabled()&&!opacity->isEnabled(),"Brush did not lock appearance");
 require(!percent->isEnabled(),"Brush did not lock the opacity percentage");
 opacity->setValue(40);blend->setCurrentIndex(2);p.canvas->pointerCancel();require(p.document==before&&p.history.undoCount()==0,"Brush cancel leaked appearance edit");
 require(unlocked(),"Appearance stayed locked after brush cancel");
 p.canvas->pointerDown({30,30},{});require(!unlocked(),"Second stroke did not lock appearance");
 p.canvas->pointerUp({30,30},{});require(unlocked()&&p.history.undoCount()==1,"Appearance stayed locked after a finished stroke");
 opacity->setSliderDown(true);p.canvas->pointerDown({30,30},{});
 require(opacity->isSliderDown()&&opacity->isEnabled()&&!blend->isEnabled()&&!percent->isEnabled(),"Brush released a held opacity slider");
 p.canvas->pointerCancel();opacity->setSliderDown(false);require(unlocked()&&p.history.undoCount()==1,"Held opacity slider left the appearance locked or added a step");
});
test("gradient_remains_pending_and_redrag_uses_original",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Gradient (G)");p.canvas->zoom=1;
 const auto before=p.document;drag(p,{10,10},{90,10});auto first=p.gradientPreview;
 require(first&&p.document==before&&p.history.undoCount()==0&&!p.history.canUndo(),"Mouse-up prematurely committed gradient");
 drag(p,{20,70},{110,70});require(p.gradientPreview!=first&&p.document==before&&p.history.undoCount()==0,"New line did not replace pending preview");
 QTest::keyClick(&w,Qt::Key_Escape);require(p.document==before&&p.history.undoCount()==0,"Gradient cancel did not restore original");
});
test("gradient_settings_and_palette_rebuild_before_one_apply",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Gradient (G)");const auto before=p.document;
 drag(p,{10,30},{110,30});const auto linear=p.gradientPreview;
 auto*shape=ui::findSegmentedControl(&w,"gradientShape");require(shape,"Missing gradient shape control");
 shape->choose(1);require(p.gradientPreview!=linear&&p.document==before,"Shape control did not update pending gradient");
 const auto radial=p.gradientPreview;action(w,"Swap (X)");require(p.gradientPreview!=radial&&p.document==before,"Palette did not update pending gradient");
 QTest::keyClick(&w,Qt::Key_Return);require(p.history.undoCount()==1&&p.history.undoName()=="Gradient","Gradient apply did not commit one transaction");
 auto undo=p.history.undo();require(undo&&undo->document==before,"Gradient undo lost exact original");
});
test("gradient_handle_drag_click_cancel_and_tool_resolve",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Gradient (G)");p.canvas->zoom=1;
 const auto before=p.document;drag(p,{10,40},{100,40});drag(p,{100,40},{110,60});require(p.history.undoCount()==0,"Endpoint drag committed");
 action(w,"Brush (B)");require(p.history.undoCount()==1&&p.document!=before,"Tool switch failed to apply gradient");
 action(w,"Gradient (G)");auto committed=p.document;drag(p,{64,48},{64,48});require(p.document==committed&&p.history.undoCount()==1,"Click created a pending gradient edit");
});
test("gradient_mask_uses_binary_palette_and_preserves_image",[]{
 MainWindow w(true);auto d=example();auto mask=std::make_shared<GrayRaster>();mask->width=128;mask->height=96;mask->pixels.resize(128*96,255);d.layers.front().mask=Mask{mask};auto&p=w.addProject(d);p.maskSelected=true;
 action(w,"Gradient (G)");const auto raster=p.document->layers.front().raster;drag(p,{10,40},{100,40});require(p.document->layers.front().raster==raster&&p.document->layers.front().mask==d.layers.front().mask&&p.gradientPreview&&p.gradientPreview->materializeLayer().mask!=d.layers.front().mask,"Mask gradient changed image or omitted preview");
 QTest::keyClick(&w,Qt::Key_Return);require(p.history.undoName()=="Gradient Mask"&&p.history.undoCount()==1,"Mask gradient history target wrong");
});
test("gradient_save_keeps_preview_out_of_package_and_history",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Gradient (G)");const auto original=p.document;
 drag(p,{10,30},{110,30});require(p.document==original&&p.gradientPreview,"Gradient preview entered document");
 const auto preview=p.gradientPreview;QTemporaryDir directory;require(directory.isValid(),"Temporary save directory unavailable");p.path=directory.filePath("Pending.comp");
 action(w,"&Save Project");awaitSave(p);ProjectStore store(makeWicProjectCodec());auto loaded=store.load(std::filesystem::path(p.path.toStdWString()));
 require(loaded.document.layers.size()==original->layers.size(),"Saved layer count changed");
 for(size_t i=0;i<loaded.document.layers.size();++i){auto& layer=loaded.document.layers[i];const auto& source=original->layers[i];require(layer.raster&&source.raster&&layer.raster->rgba()==source.raster->rgba(),"Saved pixels include pending gradient");layer.raster=source.raster;}
 require(loaded.document==*original,"Saved metadata changed");
 require(p.gradientPreview==preview&&p.document==original&&p.history.undoCount()==0&&!p.history.modified(),"Save changed pending gradient or history");
 named<QAction>(w,"applyGradient")->trigger();require(p.history.undoCount()==1&&p.history.modified()&&!p.gradientPreview,"Apply did not create one dirty gradient edit after Save");
 action(w,"Undo Gradient");require(p.document==original&&!p.history.modified(),"Gradient undo did not restore saved document");
});
test("blank_30000_brush_preview_is_bounded_and_commit_grows_source",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=d.height=30000;Layer l;l.id=newId();l.transform={0,0,30000,30000};d.layers.push_back(l);auto&p=w.addProject(d);action(w,"Brush (B)");
 Raster::resetMaterializationCount();p.canvas->pointerDown({15000,15000},{});p.canvas->pointerMove({15020,15000},{});
 require(!p.document->layers.front().raster&&p.brushPreview,"Brush preview mutated canonical document");
 auto patch=p.canvas->viewportProvider(14900,14900,256,256,1);require(patch.raster&&patch.raster->tiles.size()<=64,"Brush viewport exceeded tile budget");
 p.canvas->pointerUp({15020,15000},{});const auto&painted=p.document->layers.front();require(painted.raster&&painted.raster->width<100&&painted.raster->height<100&&p.history.undoCount()==1,"Blank brush allocated full canvas or lost history");
 require(Raster::materializationCount()==0&&!p.brushPreview,"Sparse brush flattened rgba or kept preview after commit");auto undo=p.history.undo();require(undo&&undo->document==std::optional(d),"Blank growth undo lost original");
});
test("guide_drag_commits_one_undo_and_restores",[]{
 MainWindow w(true);auto& p=w.addProject(example());w.resize(1100,820);w.show();QTest::qWait(50);
 auto* canvas=p.canvas;require(canvas->width()>200&&canvas->height()>160,"Canvas was not laid out");
 showRulers(w);
 const auto before=*p.document;require(before.guides.empty(),"Example started with guides");
 const auto frame=canvas->contentRect();
 auto send=[&](QEvent::Type type,QPointF position,Qt::MouseButton button,Qt::MouseButtons buttons){QMouseEvent event(type,position,canvas->mapToGlobal(position),button,buttons,Qt::NoModifier);QApplication::sendEvent(canvas,&event);};
 const QPointF drop(frame.center().x(),frame.top()+80);
 send(QEvent::MouseButtonPress,QPointF(frame.left()+36,8),Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,drop,Qt::NoButton,Qt::LeftButton);
 require(p.history.undoCount()==0&&p.document->guides.empty()&&canvas->guidePreview(),"Drag committed before release");
 require(std::abs(canvas->guidePreview()->position-canvas->documentPoint(drop).y())<1e-6,"Preview left the pointer");
 send(QEvent::MouseButtonRelease,drop,Qt::LeftButton,Qt::NoButton);
 require(p.history.undoCount()==1&&p.history.undoName()=="Add Guide"&&p.document->guides.size()==1,"Guide release did not commit one undo step");
 const auto createdId=p.document->guides.front().id;const double createdPosition=p.document->guides.front().position;
 require(p.document->guides.front().horizontal&&std::abs(createdPosition-canvas->documentPoint(drop).y())<1e-4,"Horizontal guide missed the drop");
 require(canvas->showGuides&&canvas->guides.size()==1,"Committed guide stayed hidden");
 send(QEvent::MouseButtonPress,QPointF(frame.left()+20,6),Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,QPointF(frame.center().x(),frame.top()+30),Qt::NoButton,Qt::LeftButton);
 QTest::keyClick(canvas,Qt::Key_Escape);
 require(p.history.undoCount()==1&&p.document->guides.size()==1&&std::abs(p.document->guides.front().position-createdPosition)<1e-6&&!canvas->guidePreview(),"Canceled drag changed the guide");
 const auto line=canvas->viewMapping().toView({0,createdPosition});
 const QPointF from(frame.center().x(),line.y),to(frame.center().x(),line.y+28);
 send(QEvent::MouseButtonPress,from,Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,to,Qt::NoButton,Qt::LeftButton);
 require(p.history.undoCount()==1&&std::abs(p.document->guides.front().position-createdPosition)<1e-6,"Move preview committed");
 send(QEvent::MouseButtonRelease,to,Qt::LeftButton,Qt::NoButton);
 require(p.history.undoCount()==2&&p.history.undoName()=="Move Guide","Move did not commit one undo step");
 const double moved=p.document->guides.front().position;
 require(p.document->guides.front().id==createdId&&std::abs(moved-canvas->documentPoint(to).y())<1e-4,"Move changed identity or missed the pointer");
 action(w,"Undo Move Guide");
 require(p.document->guides.size()==1&&std::abs(p.document->guides.front().position-createdPosition)<1e-6,"Undo did not restore the created guide");
 action(w,"Redo Move Guide");
 require(std::abs(p.document->guides.front().position-moved)<1e-6,"Redo did not restore the moved guide");
 action(w,"Undo Move Guide");action(w,"Undo Add Guide");
 require(p.document->guides.empty()&&*p.document==before,"Undo did not restore the original document");
});
test("guide_release_uses_the_drop_and_rejects_the_letterbox",[]{
 MainWindow w(true);auto& p=w.addProject(example());w.resize(1100,820);w.show();QTest::qWait(50);
 auto* canvas=p.canvas;require(canvas->width()>200&&canvas->height()>160,"Canvas was not laid out");
 showRulers(w);
 const auto frame=canvas->contentRect();
 const auto origin=canvas->viewMapping().toView({0,0});
 const auto opposite=canvas->viewMapping().toView({double(p.document->width),double(p.document->height)});
 require(origin.y>frame.top()+4,"Fitted document left no letterbox");
 auto send=[&](QEvent::Type type,QPointF position,Qt::MouseButton button,Qt::MouseButtons buttons){QMouseEvent event(type,position,canvas->mapToGlobal(position),button,buttons,Qt::NoModifier);QApplication::sendEvent(canvas,&event);};
 const QPointF inside(frame.center().x(),(origin.y+opposite.y)*.5),stale(inside.x(),origin.y+12);
 const QPointF above((origin.x+opposite.x)*.5,(frame.top()+origin.y)*.5);
 require(frame.contains(above)&&canvas->documentPoint(above).y()<0,"Above-document sample is inside the image");
 require(std::abs(canvas->documentPoint(inside).y()-canvas->documentPoint(stale).y())>1,"Release sample matches the stale move");
 require(canvas->documentPoint(inside).y()>=0&&canvas->documentPoint(inside).y()<=p.document->height,"Inside sample left the document");
 const QPointF ruler(frame.left()+36,8);
 send(QEvent::MouseButtonPress,ruler,Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,stale,Qt::NoButton,Qt::LeftButton);
 send(QEvent::MouseButtonRelease,inside,Qt::LeftButton,Qt::NoButton);
 require(p.history.undoCount()==1&&p.document->guides.size()==1,"Release inside the document did not commit");
 require(std::abs(p.document->guides.front().position-canvas->documentPoint(inside).y())<1e-4,"Committed guide kept the stale move");
 action(w,"Undo Add Guide");
 require(p.history.undoCount()==0&&p.document->guides.empty(),"Undo left the guide");
 send(QEvent::MouseButtonPress,ruler,Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,inside,Qt::NoButton,Qt::LeftButton);
 send(QEvent::MouseButtonRelease,above,Qt::LeftButton,Qt::NoButton);
 require(p.history.undoCount()==0&&p.document->guides.empty()&&!canvas->guidePreview(),"Letterbox release persisted a guide");
});
test("saved_guides_reopen_on_the_canvas",[]{
 QTemporaryDir dir;require(dir.isValid(),"Temporary project directory failed");
 const auto path=QDir(dir.path()).filePath("Guides.comp");
 MainWindow w(true);auto& p=w.addProject(example());w.resize(1100,820);w.show();QTest::qWait(50);
 auto* canvas=p.canvas;require(canvas->width()>200&&canvas->height()>160,"Canvas was not laid out");
 showRulers(w);
 const auto frame=canvas->contentRect();
 auto send=[&](QEvent::Type type,QPointF position,Qt::MouseButton button,Qt::MouseButtons buttons){QMouseEvent event(type,position,canvas->mapToGlobal(position),button,buttons,Qt::NoModifier);QApplication::sendEvent(canvas,&event);};
 const QPointF drop(frame.center().x(),frame.top()+80);
 send(QEvent::MouseButtonPress,QPointF(frame.left()+36,8),Qt::LeftButton,Qt::LeftButton);
 send(QEvent::MouseMove,drop,Qt::NoButton,Qt::LeftButton);
 send(QEvent::MouseButtonRelease,drop,Qt::LeftButton,Qt::NoButton);
 require(p.document->guides.size()==1&&canvas->showGuides,"Guide was not committed");
 const double position=p.document->guides.front().position;const auto id=p.document->guides.front().id;
 p.path=path;action(w,"&Save Project");awaitSave(p);require(!p.history.modified(),"Save left the project modified");
 action(w,"Close Project");
 w.openPath(path);
 auto* reopened=w.canvas();
 require(reopened&&reopened!=canvas&&reopened->showGuides&&reopened->guides.size()==1,"Reopened project hid its guides");
 require(reopened->guides.front().first&&std::abs(reopened->guides.front().second-position)<1e-4,"Reopened guide moved");
 auto* menu=w.findChild<QAction*>("viewGuides");
 require(menu&&menu->isChecked(),"View → Guides was unchecked after reopen");
 ProjectStore store(makeWicProjectCodec());
 auto loaded=store.load(std::filesystem::path(path.toStdWString()));
 require(loaded.document.guides.size()==1&&loaded.document.guides.front().id==id&&loaded.document.guides.front().horizontal&&std::abs(loaded.document.guides.front().position-position)<1e-6,"Saved project omitted the guide");
});
test("rulers_menu_hides_the_bands_and_restores_the_canvas",[]{
 MainWindow w(true);auto&p=w.addProject(example());w.resize(900,700);w.show();QTest::qWait(30);
 auto* rulers=w.findChild<QAction*>("viewRulers");
 require(rulers&&!rulers->isChecked()&&rulers->shortcut()==QKeySequence("Ctrl+R"),"Rulers command missing");
 require(!p.canvas->showRulers&&p.canvas->contentRect().left()==0&&p.canvas->contentRect().top()==0,"Rulers shown by default");
 rulers->trigger();
 require(rulers->isChecked()&&p.canvas->showRulers&&p.canvas->contentRect().left()==NativeCanvas::rulerThickness,"Showing rulers did not inset the canvas");
 rulers->trigger();
 require(!rulers->isChecked()&&!p.canvas->showRulers&&p.canvas->contentRect().left()==0&&p.canvas->contentRect().top()==0,"Hiding rulers left the inset");
});
test("brush_outside_existing_source_grows_without_moving_original_pixels",[]{
 MainWindow w(true);auto d=example();d.layers.front().transform={40,30,32,32};d.layers.front().raster=Raster::filled(32,32,{180,80,20,255});auto&p=w.addProject(d);action(w,"Brush (B)");
 auto before=SoftwareRenderer().render(d,0,0,128,96);drag(p,{20,45},{22,45});const auto&layer=p.document->layers.front();require(layer.transform.x<40&&layer.raster->width>32,"Brush was clipped to source extent");
 auto after=SoftwareRenderer().render(*p.document,0,0,128,96);require(after->pixel(60,45)==before->pixel(60,45)&&after->pixel(20,45).a>0,"Growth moved original or omitted new pixels");
});
test("save_runs_off_thread_and_later_edit_stays_dirty",[]{
 MainWindow w(true);auto&p=w.addProject(example());QTemporaryDir dir;require(dir.isValid(),"temporary directory");
 p.path=dir.filePath("Slow.comp");WriteGate gate;w.setProjectSaveBeforeWriteForTesting(gate.hook());
 const auto snapshot=*p.document;
 commandAction(w,"file.save")->trigger();
 require(!p.saveJob.isNull(),"Save did not start a background write");
 for(int i=0;i<2000&&!gate.entered->load();++i)QTest::qWait(1);
 require(gate.entered->load(),"Worker never reached the write");
 // The write is held, so this only passes if the event loop and editing stayed live.
 action(w,"Brush (B)");stroke(p);
 require(p.history.undoCount()==1&&!p.saveJob.isNull(),"Editing was blocked while the write was pending");
 gate.open();awaitSave(p);
 require(p.saveError.isEmpty(),"Background write failed");
 require(p.history.modified(),"Edit made after the snapshot was marked saved");
 ProjectStore store(makeWicProjectCodec());auto loaded=store.load(std::filesystem::path(p.path.toStdWString()));
 require(loaded.document.layers[0].raster->rgba()==snapshot.layers[0].raster->rgba(),"Package differs from the captured snapshot");
 commandAction(w,"edit.undo")->trigger();
 require(!p.history.modified(),"Undo to the saved revision left the project dirty");
 commandAction(w,"edit.redo")->trigger();
 require(p.history.modified(),"Redo past the saved revision did not mark the project dirty");
});
test("second_save_rejected_and_save_as_updates_path_after_completion",[]{
 MainWindow w(true);auto&p=w.addProject(example());QTemporaryDir dir;require(dir.isValid(),"temporary directory");
 p.path=dir.filePath("First.comp");WriteGate gate;w.setProjectSaveBeforeWriteForTesting(gate.hook());
 commandAction(w,"file.save")->trigger();
 const auto* job=p.saveJob.data();require(job,"Save did not start");
 commandAction(w,"file.save")->trigger();
 require(p.saveJob.data()==job&&w.statusBar()->currentMessage().contains("already in progress"),"Second Save started a concurrent write");
 w.setProperty("testNativeSavePath",dir.filePath("Ignored.comp"));
 commandAction(w,"file.save_as")->trigger();
 require(p.saveJob.data()==job&&p.path==dir.filePath("First.comp")&&!QFileInfo::exists(dir.filePath("Ignored.comp")),"Save As started while a write was pending");
 gate.open();awaitSave(p);
 require(p.path==dir.filePath("First.comp")&&!p.history.modified(),"Completed write did not update the saved state");
 w.setProperty("testNativeSavePath",dir.filePath("Second.comp"));
 commandAction(w,"file.save_as")->trigger();awaitSave(p);
 require(p.path==dir.filePath("Second.comp")&&QFileInfo::exists(dir.filePath("Second.comp")+"/manifest.json"),"Save As did not update the project path");
});
test("save_as_rejects_destination_pending_in_another_project",[]{
 MainWindow w(true);auto&first=w.addProject(example());QTemporaryDir dir;require(dir.isValid(),"temporary directory");
 first.path=dir.filePath("Shared.comp");WriteGate gate;w.setProjectSaveBeforeWriteForTesting(gate.hook());
 commandAction(w,"file.save")->trigger();
 const auto* job=first.saveJob.data();require(job,"Save did not start");
 auto&second=w.addProject(example());
 w.setProperty("testNativeSavePath",dir.filePath("Shared.comp"));
 commandAction(w,"file.save_as")->trigger();
 require(second.saveJob.isNull()&&first.saveJob.data()==job&&w.statusBar()->currentMessage().contains("already saving"),"Second project started a write to a destination pending in another project");
 gate.open();awaitSave(first);
 require(first.path==dir.filePath("Shared.comp")&&!first.history.modified(),"Pending write did not complete after the rejected Save As");
});
test("close_prompt_uses_capsules_and_escape_cancels",[]{
 MainWindow w(true);auto&p=w.addProject(example());w.show();action(w,"Brush (B)");stroke(p);require(p.history.modified(),"Stroke did not modify the project");
 const auto edited=*p.document;bool inspected=false;QString problem;
 QTimer timer;timer.setInterval(5);QObject::connect(&timer,&QTimer::timeout,&w,[&]{
  for(auto* box:w.findChildren<QMessageBox*>()){
   if(!box->isVisible()||inspected)continue;inspected=true;
   if(box->windowTitle()!="Unsaved Changes"||box->text()!="Save changes before closing this project?")problem="Prompt text changed";
   if(static_cast<QAbstractButton*>(box->defaultButton())!=box->button(QMessageBox::Save))problem="Save is no longer the default";
   if(box->buttons().size()!=3)problem="Prompt does not have three buttons";
   for(auto* button:box->buttons())if(!button->property("dialogPill").toBool()||button->property("primary").toBool()!=(button==static_cast<QAbstractButton*>(box->button(QMessageBox::Save))))problem="Prompt buttons are not capsules with a primary Save";
   QTest::keyClick(box,Qt::Key_Escape);
  }
 });timer.start();
 action(w,"Close Project");timer.stop();
 require(inspected&&problem.isEmpty(),problem.isEmpty()?"Close did not prompt":qPrintable(problem));
 require(w.findChild<QTabWidget*>()->count()==1&&p.history.modified()&&*p.document==edited,"Escape did not keep the modified project open");
});
test("close_waits_for_pending_save_then_prompts_for_later_edits",[]{
 MainWindow w(true);auto&p=w.addProject(example());QTemporaryDir dir;require(dir.isValid(),"temporary directory");
 p.path=dir.filePath("Closing.comp");WriteGate gate;w.setProjectSaveBeforeWriteForTesting(gate.hook());
 const auto snapshot=*p.document;
 commandAction(w,"file.save")->trigger();
 action(w,"Brush (B)");stroke(p);
 const auto edited=*p.document;
 // The close decision waits for the held write, then asks about the edit made after its snapshot. Cancel keeps the project open.
 QTimer release;release.setSingleShot(true);release.setInterval(10);QObject::connect(&release,&QTimer::timeout,&w,[&]{gate.open();});release.start();
 {
    MessageAnswers answers(w,{QMessageBox::Cancel});
    action(w,"Close Project");
    require(answers.texts.size()==1&&p.saveJob.isNull()&&p.history.modified()&&w.findChild<QTabWidget*>()->count()==1,"Close did not wait for the write and prompt for later edits");
 }
 {
    ProjectStore store(makeWicProjectCodec());auto loaded=store.load(std::filesystem::path(p.path.toStdWString()));
    require(loaded.document.layers[0].raster->rgba()==snapshot.layers[0].raster->rgba(),"Write during close differs from the snapshot");
 }
 // Save from the prompt writes the newer state before the project closes.
 {
    MessageAnswers answers(w,{QMessageBox::Save});
    action(w,"Close Project");
    require(answers.texts.size()==1,"Second close did not prompt");
 }
 ProjectStore store(makeWicProjectCodec());auto loaded=store.load(std::filesystem::path(dir.filePath("Closing.comp").toStdWString()));
 require(loaded.document.layers[0].raster->rgba()==edited.layers[0].raster->rgba(),"Save from close prompt dropped the later edit");
});
test("failed_save_reports_error_and_keeps_document_dirty",[]{
 MainWindow w(true);auto&p=w.addProject(example());QTemporaryDir dir;require(dir.isValid(),"temporary directory");
 p.path=dir.filePath("Good.comp");action(w,"Brush (B)");stroke(p);
 const auto before=*p.document;const auto undoCount=p.history.undoCount();
 w.setProperty("testNativeSavePath",dir.filePath("missing/Bad.comp"));
 MessageAnswers answers(w,{QMessageBox::Ok});
 commandAction(w,"file.save_as")->trigger();awaitSave(p);
 require(answers.texts.size()==1&&!p.saveError.isEmpty(),"Failed write was not reported");
 require(p.path==dir.filePath("Good.comp")&&p.history.modified()&&p.history.undoCount()==undoCount&&p.document==before,"Failed write changed the project path, dirty state or document");
});
// Number keys set the opacity of the selected layers with every selection tool, as with Move.
auto selectionOpacity=[&](const char*name,const char*tool,const char*kindControl,int kind){test(name,[=]{
 MainWindow w(true);Document d=example();Layer second=d.layers.front();second.id=newId();second.name="Second";d.layers.push_back(second);
 auto&p=w.addProject(d);const auto first=p.document->layers[0].id,other=p.document->layers[1].id;p.selected={first};p.active=first;
 action(w,tool);if(kindControl)static_cast<ui::SegmentedControl*>(named<QWidget>(w,kindControl))->choose(kind);
 QTest::keyClick(&w,Qt::Key_3);
 require(p.document->layers[0].opacity==.3&&p.document->layers[1].opacity==1&&p.history.undoCount()==1&&p.history.undoName()=="Layer Opacity","One digit did not set the selected layer opacity in one undo step");
 QTest::qWait(700);QTest::keyClick(&w,Qt::Key_7);
 require(p.document->layers[0].opacity==.7&&p.history.undoCount()==2,"A digit after the quick-input window did not start a new value");
 QTest::keyClick(&w,Qt::Key_5);
 require(p.document->layers[0].opacity==.75&&p.history.undoCount()==3,"Two quick digits did not set an exact value");
 QTest::qWait(700);QTest::keyClick(&w,Qt::Key_0);
 require(p.document->layers[0].opacity==1,"Zero did not set full opacity");
 p.selected={first,other};p.active=other;QTest::qWait(700);QTest::keyClick(&w,Qt::Key_4);
 require(p.document->layers[0].opacity==.4&&p.document->layers[1].opacity==.4,"Digit did not reach every selected layer");
 const auto afterAll=p.history.undoCount();commandAction(w,"edit.undo")->trigger();
 require(p.history.undoCount()==afterAll-1&&p.document->layers[0].opacity==1&&p.document->layers[1].opacity==1,"One digit was not one undo step for all selected layers");
 commandAction(w,"edit.redo")->trigger();require(p.document->layers[0].opacity==.4&&p.document->layers[1].opacity==.4,"Redo did not restore the digit opacity");
});};
selectionOpacity("selection_digits_marquee_rectangle","Marquee (M)",nullptr,0);
selectionOpacity("selection_digits_marquee_ellipse","Marquee (M)","marqueeShape",1);
selectionOpacity("selection_digits_lasso_freehand","Lasso (L)","lassoKind",0);
selectionOpacity("selection_digits_lasso_polygonal","Lasso (L)","lassoKind",1);
selectionOpacity("selection_digits_polygon","Polygon",nullptr,0);
selectionOpacity("selection_digits_wand","Wand (W)","wandKind",0);
selectionOpacity("selection_digits_object","Wand (W)","wandKind",1);
test("azerty_comma_semicolon_replace_the_bracket_keys",[]{
 // French and Belgian AZERTY type [ and ] only with AltGr, which Windows reports as Ctrl+Alt.
 auto run=[](bool azerty){
  qApp->setProperty("bracketKeysNeedAltGr",azerty);
  MainWindow w(true);Document d=example();Layer top=d.layers.front();top.id=newId();top.name="Top";d.layers.push_back(top);
  auto&p=w.addProject(d);const auto bottom=d.layers.front().id;w.show();p.canvas->setFocus();QTest::qWait(50);
  require(commandAction(w,"layer.raise")->shortcut()==QKeySequence(azerty?"Ctrl+;":"Ctrl+]"),"Raise Layer shows the wrong shortcut");
  require(commandAction(w,"layer.lower")->shortcut()==QKeySequence(azerty?"Ctrl+,":"Ctrl+["),"Lower Layer shows the wrong shortcut");
  const auto moved=p.document->layers.back().id;p.active=moved;p.selected={moved};w.show();
  action(w,"Move (V)");
  QTest::keyClick(p.canvas,azerty?Qt::Key_Comma:Qt::Key_BracketLeft,Qt::ControlModifier);
  require(p.document->layers.front().id==moved&&p.document->layers.back().id==bottom,"The lower shortcut did not lower the layer");
  QTest::keyClick(p.canvas,azerty?Qt::Key_Semicolon:Qt::Key_BracketRight,Qt::ControlModifier);
  require(p.document->layers.back().id==moved,"The raise shortcut did not raise the layer");
  action(w,"Brush (B)");QDoubleSpinBox*size=nullptr;for(auto*box:w.findChildren<QDoubleSpinBox*>())if(box->accessibleName()=="Brush diameter")size=box;
  require(size,"Missing brush diameter field");const double start=size->value();
  auto press=[&](int key,Qt::KeyboardModifiers modifiers){QKeyEvent event(QEvent::KeyPress,key,modifiers);QApplication::sendEvent(&w,&event);};
  p.canvas->setFocus();press(azerty?Qt::Key_Semicolon:Qt::Key_BracketRight,Qt::NoModifier);require(size->value()>start,"The larger brush key did nothing");
  press(azerty?Qt::Key_Comma:Qt::Key_BracketLeft,Qt::NoModifier);press(azerty?Qt::Key_Comma:Qt::Key_BracketLeft,Qt::NoModifier);require(size->value()<start,"The smaller brush key did nothing");
  QDoubleSpinBox*hard=nullptr;for(auto*box:w.findChildren<QDoubleSpinBox*>())if(box->accessibleName()=="Brush hardness")hard=box;
  require(hard,"Missing brush hardness field");const double hardness=hard->value();
  // On AZERTY, Shift turns the comma key into ? and the semicolon key into a period.
  press(azerty?Qt::Key_Question:Qt::Key_BraceLeft,Qt::ShiftModifier);const double softer=hard->value();require(softer<hardness||(hardness==0&&softer==0),"Shift did not soften the brush");
  press(azerty?Qt::Key_Period:Qt::Key_BraceRight,Qt::ShiftModifier);require(hard->value()>softer,"Shift did not harden the brush");
  if(!azerty){const double kept=size->value();press(Qt::Key_Semicolon,Qt::NoModifier);press(Qt::Key_Comma,Qt::NoModifier);require(size->value()==kept,"QWERTY comma or semicolon changed the brush");}
 };
 try{run(false);run(true);}catch(...){qApp->setProperty("bracketKeysNeedAltGr",QVariant());throw;}
 qApp->setProperty("bracketKeysNeedAltGr",QVariant());
});
test("brush_size_keys_reach_window_after_layers_focus",[]{
 // A layer click leaves focus in the Layers tree, whose type-ahead search would take ; , and [ before the window resizes the brush.
 qApp->setProperty("bracketKeysNeedAltGr",true);
 try{
  MainWindow w(true);Document d=example();Layer top=d.layers.front();top.id=newId();top.name="Top";d.layers.push_back(top);
  w.addProject(d);w.show();w.activateWindow();QTest::qWaitForWindowActive(&w);
  auto*tree=named<QTreeWidget>(w,"layersTree");auto*row=tree->topLevelItem(0);require(row,"Missing layer row");
  QToolButton*brush=nullptr;for(auto*button:w.findChildren<QToolButton*>())if(button->defaultAction()&&button->defaultAction()->text()=="Brush (B)")brush=button;
  require(brush,"Missing Brush tool button");
  QTest::mouseClick(brush,Qt::LeftButton);QTest::qWait(10);
  QTest::mouseClick(tree->viewport(),Qt::LeftButton,{},tree->visualItemRect(row).center());QTest::qWait(10);
  require(QApplication::focusWidget()==tree,"Layer click did not focus the Layers list");
  QDoubleSpinBox*size=nullptr;for(auto*box:w.findChildren<QDoubleSpinBox*>())if(box->accessibleName()=="Brush diameter")size=box;
  require(size,"Missing brush diameter field");const double start=size->value();
  QTest::keyClick(tree,Qt::Key_Semicolon);
  require(size->value()>start,"Semicolon did not enlarge the brush from the Layers list");
  const double enlarged=size->value();
  QTest::keyClick(tree,Qt::Key_Comma);
  require(size->value()<enlarged,"Comma did not shrink the brush from the Layers list");
  const double shrunk=size->value();
  QTest::keyClick(tree,Qt::Key_BracketLeft);
  require(size->value()<shrunk,"Left bracket did not shrink the brush from the Layers list");
 }catch(...){qApp->setProperty("bracketKeysNeedAltGr",QVariant());throw;}
 qApp->setProperty("bracketKeysNeedAltGr",QVariant());
});
test("selection_digits_from_azerty_row_and_keypad",[]{
 MainWindow w(true);Document d=example();auto&p=w.addProject(d);action(w,"Marquee (M)");
 auto press=[&](int key,Qt::KeyboardModifiers modifiers,quint32 scan,const QString&text){QKeyEvent event(QEvent::KeyPress,key,modifiers,scan,0,0,text);QApplication::sendEvent(&w,&event);};
 press(Qt::Key_ParenLeft,Qt::NoModifier,0x06,"(");
 require(p.document->layers.front().opacity==.5&&p.history.undoCount()==1,"AZERTY top-row 5 did not set 50%");
 QTest::qWait(700);press(Qt::Key_Ampersand,Qt::NoModifier,0x02,"&");press(Qt::Key_Egrave,Qt::NoModifier,0x08,"è");
 require(p.document->layers.front().opacity==.17&&p.history.undoCount()==3,"Two quick AZERTY top-row digits did not set 17%");
 QTest::qWait(700);press(Qt::Key_9,Qt::KeypadModifier,0x49,"9");
 require(p.document->layers.front().opacity==.9&&p.history.undoCount()==4,"Keypad 9 did not set 90%");
 QTest::qWait(700);press(Qt::Key_Agrave,Qt::NoModifier,0x0B,"à");
 require(p.document->layers.front().opacity==1&&p.history.undoCount()==5,"AZERTY top-row 0 did not set 100%");
 const auto before=p.document;QTest::qWait(700);
 press(Qt::Key_5,Qt::ShiftModifier,0x06,"5");press(Qt::Key_Q,Qt::NoModifier,0x10,"a");
 require(p.document==before&&p.history.undoCount()==5,"Shifted digit or an ordinary letter changed the opacity");
});
test("selection_digits_typed_while_layers_panel_has_focus",[]{
 // The Layers list is a tree view that consumes digits as type-ahead search, so the window never saw them.
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Marquee (M)");w.show();
 auto*tree=named<QTreeWidget>(w,"layersTree");tree->setFocus();QTest::qWait(50);
 QTest::keyClick(tree,Qt::Key_5);
 require(p.document->layers.front().opacity==.5&&p.history.undoCount()==1,"Digit typed in the Layers list did not set the opacity");
 QTest::qWait(700);QKeyEvent azerty(QEvent::KeyPress,Qt::Key_Egrave,Qt::NoModifier,0x08,0,0,"è");QApplication::sendEvent(tree,&azerty);
 require(p.document->layers.front().opacity==.7&&p.history.undoCount()==2,"AZERTY digit typed in the Layers list did not set the opacity");
});
test("selection_digits_ignored_during_gesture",[]{
 MainWindow w(true);auto&p=w.addProject(example());
 action(w,"Marquee (M)");p.canvas->pointerDown({20,20},{});p.canvas->pointerMove({50,40},{});
 QTest::keyClick(&w,Qt::Key_5);require(p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Digit changed opacity during a marquee drag");
 p.canvas->pointerCancel();
 action(w,"Polygon");p.canvas->pointerDown({20,20},{});p.canvas->pointerUp({20,20},{});
 QTest::keyClick(&w,Qt::Key_5);require(p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Digit changed opacity while a polygon was open");
 p.canvas->pointerCancel();QTest::keyClick(&w,Qt::Key_5);
 require(p.document->layers.front().opacity==.5&&p.history.undoCount()==1,"Digit stayed blocked after the gesture ended");
});
test("brush_and_gradient_digits_do_not_edit_layer_opacity",[]{
 MainWindow w(true);auto&p=w.addProject(example());
 action(w,"Brush (B)");QTest::keyClick(&w,Qt::Key_6);
 require(p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Brush digit changed layer opacity");
 require(named<QSlider>(w,"brushOpacitySlider")->value()==6000,"Brush digit did not set the brush opacity");
 action(w,"Gradient (G)");QTest::qWait(700);QTest::keyClick(&w,Qt::Key_2);
 require(p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Gradient digit changed layer opacity");
});
test("selection_digits_in_layers_panel_stay_out_of_text",[]{
 // While text is edited, a digit typed with the Layers list focused must not be inserted into the text.
 MainWindow w(true);auto&p=w.addProject(example());w.show();p.canvas->setFocus();QTest::keyClick(&w,Qt::Key_T);
 drag(p,{10,10},{110,60});QTest::keyClick(&w,Qt::Key_H);
 auto*tree=named<QTreeWidget>(w,"layersTree");tree->setFocus();QTest::qWait(50);QTest::keyClick(tree,Qt::Key_5);
 QTest::keyClick(&w,Qt::Key_Return,Qt::ControlModifier);
 const auto&text=p.document->layers.back();
 require(text.text&&text.text->value=="h","A digit typed in the Layers list was inserted into the text");
});
test("selection_digits_reach_layers_tree_when_no_shortcut_uses_them",[]{
 // A digit nothing uses stays available to the tree's type-ahead search; one the window uses never reaches the tree.
 MainWindow w(true);auto&p=w.addProject(example());auto*tree=named<QTreeWidget>(w,"layersTree");KeyProbe probe;tree->installEventFilter(&probe);
 action(w,"Hand (H)");QTest::keyClick(tree,Qt::Key_5);
 require(probe.presses==1&&p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Hand tool digit did not reach the Layers list");
 action(w,"Marquee (M)");QTest::keyClick(tree,Qt::Key_5);
 require(probe.presses==1&&p.document->layers.front().opacity==.5&&p.history.undoCount()==1,"A digit used for opacity also reached the Layers list");
});
test("selection_digits_typed_into_field_keep_layer_opacity",[]{
 MainWindow w(true);auto&p=w.addProject(example());action(w,"Marquee (M)");
 QLineEdit field(&w);field.setGeometry(300,100,220,30);w.show();field.setFocus();QTest::qWait(50);
 require(QApplication::focusWidget()==&field,"Field did not take focus");
 QTest::keyClick(&w,Qt::Key_5);
 require(p.document->layers.front().opacity==1&&p.history.undoCount()==0,"Digit typed in a field changed layer opacity");
});
std::cout<<"{\"passed\":"<<passed<<",\"failed\":"<<failed<<",\"mac_differential\":false}\n";return failed?1:0;
}
