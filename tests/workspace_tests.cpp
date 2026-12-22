#include "ui/MainWindow.h"
#include <QApplication>
#include <QClipboard>
#include <QPushButton>
#include <QInputDialog>
#include <QTimer>
#include "ui/LayerPanel.h"
#include "ui/ProjectLayerDrag.h"
#include "core/DocumentExport.h"
#include "persistence/ProjectStore.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QImage>
#include <QMimeData>
#include <QUrl>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QTest>
#include <filesystem>
#include <functional>
#include <iostream>
using namespace compositor;
namespace {
void check(bool value,const char*message){if(!value)throw std::runtime_error(message);}
template<class T>T* control(QObject*object,const char*name){auto*p=object->findChild<T*>(name);check(p,"Control missing");return p;}
void action(MainWindow&w,const char*text){for(auto*a:w.findChildren<QAction*>())if(a->text()==text){a->trigger();return;}throw std::runtime_error("Action missing");}
}
int main(int argc,char**argv){QApplication app(argc,argv);std::cout<<std::unitbuf;int passed=0,failed=0;
QTemporaryDir preferences;if(!preferences.isValid())return 2;
QCoreApplication::setOrganizationName("CompositorFixture");QCoreApplication::setApplicationName("Workspace");QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,preferences.path());
auto test=[&](const char*name,std::function<void()>fn){try{QSettings().clear();QApplication::clipboard()->clear();fn();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception&e){++failed;std::cout<<"FAIL "<<name<<": "<<e.what()<<'\n';}};
test("initial_empty_tab_create_undo_redo_same_tab",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();auto*tabs=w.findChild<QTabWidget*>();check(tabs->count()==1&&!p.document&&p.page->currentWidget()==p.welcome,"Initial window is not one empty welcome tab");
 control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->setValue(91);control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->setValue(67);control<QPushButton>(p.welcome,"createCanvas")->click();
 check(tabs->count()==1&&p.document&&p.document->width==91&&p.document->height==67&&p.document->layers.size()==1&&!p.document->layers[0].raster&&p.history.undoCount()==0&&p.history.modified(),"Create did not initialize same project and history");
 for(auto*a:w.findChildren<QAction*>())if(a->text()=="Undo")check(!a->isEnabled(),"Undo is enabled on a new canvas");
 const auto created=p.document;
 action(w,"New Layer");check(p.document->layers.size()==2,"New Layer failed");
 action(w,"Undo New Blank Layer");check(p.document==created&&p.page->currentWidget()==p.canvas&&!p.history.canUndo(),"Undo did not stop at the new canvas");
 action(w,"Undo");check(p.document==created&&p.page->currentWidget()==p.canvas,"Undo returned the tab to the welcome card");
 action(w,"Redo New Blank Layer");check(p.document->layers.size()==2,"Redo failed after reaching the baseline");
 auto&other=w.addEmptyProject(false);check(!other.document&&!other.history.canUndo()&&p.history.canUndo(),"Second tab shares history");
});
test("new_tab_clipboard_defaults_and_close_last",[]{
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);QApplication::clipboard()->setImage(image);
 MainWindow w(true);auto&first=w.addEmptyProject();check(control<QDoubleSpinBox>(first.welcome,"newCanvasWidth")->value()==1920,"Initial tab used clipboard suggestion");
 action(w,"&New Canvas…");auto*tabs=w.findChild<QTabWidget*>();check(tabs->count()==2,"New did not create an empty tab");auto*page=tabs->currentWidget();check(control<QDoubleSpinBox>(page,"newCanvasWidth")->value()==23&&control<QDoubleSpinBox>(page,"newCanvasHeight")->value()==17&&control<QComboBox>(page,"newCanvasPreset")->currentIndex()==0,"New tab omitted clipboard dimensions");
 action(w,"Close Project");action(w,"Close Project");check(tabs->count()==1&&tabs->currentWidget()->findChild<QWidget*>("newCanvasWelcome"),"Closing final tab did not retain empty workspace");
});
test("new_canvas_enter_creates_canvas",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");
 width->setValue(91);control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->setValue(67);QTest::keyClick(width,Qt::Key_Return);
 check(p.document&&p.document->width==91&&p.document->height==67&&p.document->layers.size()==1&&p.history.undoCount()==0,"Enter did not create the canvas from the card");
});
test("new_canvas_ctrl_v_image_creates_canvas_of_image_size",[]{
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);QApplication::clipboard()->setImage(image);
 MainWindow w(true);auto&p=w.addEmptyProject();QTest::keyClick(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(p.document&&p.document->width==23&&p.document->height==17&&p.document->layers.size()==1&&p.document->layers[0].name=="Paste","Ctrl+V did not create a canvas of the image size with one Paste layer");
 const auto bytes=p.document->layers[0].raster->rgba();check(bytes.size()>=4&&bytes[0]==0&&bytes[1]==255&&bytes[2]==0&&bytes[3]==255,"Pasted layer lost the copied pixels");
 check(p.history.undoCount()==0&&p.history.modified(),"Ctrl+V canvas is not one New Canvas history step");
});
test("new_canvas_ctrl_v_from_tab_bar_creates_canvas_of_image_size",[]{
 // Window key events take the same path as a real Ctrl+V, with focus on the tab bar outside the card.
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);QApplication::clipboard()->setImage(image);
 MainWindow w(true);w.show();check(QTest::qWaitForWindowExposed(&w),"Window not exposed");auto&p=w.addEmptyProject();auto*tabs=w.findChild<QTabWidget*>();tabs->tabBar()->setFocus();
 QTest::keyClick(w.windowHandle(),Qt::Key_V,Qt::ControlModifier);QTest::qWait(50);
 check(p.document&&p.document->width==23&&p.document->height==17&&p.document->layers.size()==1&&p.document->layers[0].name=="Paste","Ctrl+V from the tab bar did not create a canvas of the image size");
});
test("new_canvas_ctrl_v_copied_image_file_opens_it_in_this_tab",[]{
 // Copying a file in the file explorer puts only its URL on the clipboard, which Qt also reports as text.
 QTemporaryDir dir;check(dir.isValid(),"temporary directory");const auto path=dir.filePath("Copied.png");
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);check(image.save(path),"Could not write the source image");
 auto*mime=new QMimeData;mime->setUrls({QUrl::fromLocalFile(path)});QApplication::clipboard()->setMimeData(mime);
 MainWindow w(true);w.show();check(QTest::qWaitForWindowExposed(&w),"Window not exposed");auto&p=w.addEmptyProject();
 QTest::keyClick(w.windowHandle(),Qt::Key_V,Qt::ControlModifier);
 for(int i=0;i<100&&!p.document;++i)QTest::qWait(50);
 check(p.document&&p.document->width==23&&p.document->height==17&&p.document->layers.size()==1,"Ctrl+V of a copied image file did not create a canvas of its size");
 check(w.findChild<QTabWidget*>()->count()==1,"Ctrl+V of a copied image file opened another tab");
});
test("new_canvas_ctrl_v_copied_image_file_keeps_white_background",[]{
 QTemporaryDir dir;check(dir.isValid(),"temporary directory");const auto path=dir.filePath("Copied.png");
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);check(image.save(path),"Could not write the source image");
 auto*mime=new QMimeData;mime->setUrls({QUrl::fromLocalFile(path)});QApplication::clipboard()->setMimeData(mime);
 MainWindow w(true);w.show();check(QTest::qWaitForWindowExposed(&w),"Window not exposed");auto&p=w.addEmptyProject();
 control<QComboBox>(p.welcome,"newCanvasBackground")->setCurrentIndex(1);
 QTest::keyClick(w.windowHandle(),Qt::Key_V,Qt::ControlModifier);
 for(int i=0;i<100&&!p.document;++i)QTest::qWait(50);
 check(p.document&&p.document->layers.size()==2&&p.document->layers[0].name=="Background"&&p.document->layers[1].name=="Copied"&&p.active==p.document->layers[1].id,"A pasted file ignored the White background");
 const auto bytes=p.document->layers[0].raster->rgba();check(p.document->layers[0].raster->width==23&&bytes[0]==255&&bytes[1]==255&&bytes[2]==255&&bytes[3]==255,"Background is not opaque white at the image size");
 check(p.history.undoCount()==0&&w.findChild<QTabWidget*>()->tabText(0).contains("Copied"),"Pasted file with a background changed history or the tab name");
});
test("new_canvas_ctrl_v_web_image_copy_creates_canvas",[]{
 // A browser's "Copy image" adds the image's web address, which Qt reports as text.
 auto*mime=new QMimeData;QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);mime->setImageData(image);
 mime->setUrls({QUrl("https://example.test/picture.png")});QApplication::clipboard()->setMimeData(mime);
 MainWindow w(true);auto&p=w.addEmptyProject();control<QComboBox>(p.welcome,"newCanvasBackground")->setCurrentIndex(1);
 QTest::keyClick(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(p.document&&p.document->width==23&&p.document->layers.size()==2&&p.document->layers[0].name=="Background"&&p.document->layers[1].name=="Paste","A web image copy did not create Background and Paste layers");
});
test("new_canvas_ctrl_v_large_image_shows_over_white_background",[]{
 QImage image(3072,4096,QImage::Format_ARGB32);image.fill(Qt::green);QApplication::clipboard()->setImage(image);
 MainWindow w(true);auto&p=w.addEmptyProject();control<QComboBox>(p.welcome,"newCanvasBackground")->setCurrentIndex(1);
 QTest::keyClick(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(p.document&&p.document->layers.size()==2,"Ctrl+V did not create two layers");
 // Zoomed out, the canvas composes reduced copies: equally sized layers must each keep their own pixels.
 for(const double units:{1.,7.}){
  compositor::CompositeCache cache;const auto view=cache.renderViewport(*p.document,0,0,3072,4096,units);const auto pixel=view.raster->pixel(100,100);
  check(pixel.r==0&&pixel.g==255&&pixel.b==0,"The pasted image is hidden under the White background");
 }
});
test("new_canvas_ctrl_v_image_over_pixel_budget_creates_nothing",[]{
 // A 1-bit image keeps the clipboard copy small; the budget refusal must come before any pixel conversion.
 QImage image(10001,10001,QImage::Format_Mono);image.fill(0);QApplication::clipboard()->setImage(image);
 MainWindow w(true);auto&p=w.addEmptyProject();QTest::keyClick(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(!p.document&&p.page->currentWidget()==p.welcome,"Ctrl+V of an image over the pixel budget changed the card");
});
test("new_canvas_ctrl_v_without_image_creates_nothing",[]{
 QApplication::clipboard()->clear();
 MainWindow w(true);auto&p=w.addEmptyProject();QTest::keyClick(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(!p.document&&p.page->currentWidget()==p.welcome,"Ctrl+V without an image changed the card");
});
test("new_canvas_preset_leaves_on_print_change",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();
 auto*preset=control<QComboBox>(p.welcome,"newCanvasPreset");auto*unit=control<QComboBox>(p.welcome,"newCanvasUnit");auto*resolution=control<QSpinBox>(p.welcome,"newCanvasResolution");auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");
 preset->setCurrentIndex(preset->findText("Letter",Qt::MatchStartsWith));
 check(width->value()==8.5&&resolution->value()==300&&width->accessibleName()=="Width in inches","Letter preset did not show its print size");
 resolution->setValue(150);
 check(preset->currentIndex()==0&&width->value()==17&&width->accessibleName()=="Width in inches","Resolution change kept the Letter label or the wrong print size");
 unit->setCurrentIndex(unit->findData(int(editing::PrintUnit::Pixels)));
 check(width->value()==2550&&width->accessibleName()=="Width in pixels","Unit change did not show pixels");
});
test("pending_gradient_prevents_tab_switch",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=80;d.height=60;Layer layer;layer.id=newId();layer.transform={0,0,80,60};layer.raster=Raster::filled(80,60,{80,120,160,255});d.layers.push_back(layer);auto&first=w.addProject(d);w.addEmptyProject(false);auto*tabs=w.findChild<QTabWidget*>();tabs->setCurrentWidget(first.page);action(w,"Gradient (G)");const auto before=first.document;
 first.canvas->pointerDown({10,10},{});first.canvas->pointerMove({60,10},{});first.canvas->pointerUp({60,10},{});tabs->setCurrentIndex(1);check(tabs->currentWidget()==first.page&&first.history.undoCount()==0,"Tab switch resolved or lost pending gradient");
 action(w,"&New Canvas…");check(tabs->count()==2&&first.history.undoCount()==0,"New bypassed workspace guard");QTest::keyClick(&w,Qt::Key_Escape);check(first.document==before,"Escape failed to cancel pending gradient");tabs->setCurrentIndex(1);check(tabs->currentIndex()==1,"Cancelled gradient kept tabs locked");
});
test("blank_layer_uses_parent_topmost_descendant_and_unique_name",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;Layer folder;folder.id="folder";folder.group=true;folder.name="Folder";folder.transform={0,0,96,64};Layer child;child.id="child";child.parentId="folder";child.name="Layer 1";child.transform=folder.transform;Layer top;top.id="top";top.name="Top";top.transform=folder.transform;d.layers={folder,child,top};auto&p=w.addProject(d);
 p.active="folder";p.selected={"folder"};p.collapsedGroups.insert("folder");action(w,"New Layer");
 check(p.document->layers.size()==4&&p.document->layers[2].id==p.active&&p.document->layers[2].parentId=="folder"&&p.document->layers[2].name=="Layer 2"&&!p.collapsedGroups.contains("folder"),"Blank layer insertion/parent/name wrong");
 check(!p.document->layers[2].raster&&p.history.undoName()=="New Blank Layer","Blank layer allocated pixels or wrong transaction");
});
test("paste_inherits_parent_floors_external_center_and_duplicate_shares_source",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;Layer group;group.id="g";group.group=true;group.transform={0,0,96,64};Layer layer;layer.id="a";layer.parentId="g";layer.name="Layer 1";layer.transform=group.transform;layer.raster=Raster::filled(96,64,{20,50,70,255});d.layers={group,layer};auto&p=w.addProject(d);
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::red);QApplication::clipboard()->setImage(image);action(w,"Paste");
 const auto& pasted=p.document->layers.back();check(pasted.parentId=="g"&&pasted.name=="Layer 2"&&pasted.transform.x==36&&pasted.transform.y==23,"Paste parent/name/floor origin wrong");
 const auto source=pasted.raster;const auto transform=pasted.transform;action(w,"Layer via Copy");check(p.document->layers.size()==4&&p.document->layers.back().raster==source&&p.document->layers.back().transform==transform&&p.document->layers.back().parentId=="g","Layer via Copy without selection resampled or lost parent");
});
test("copied_layers_paste_into_another_project_as_one_step",[]{
 MainWindow w(true);
 auto make=[](const std::string&id,double x,Pixel color){Layer l;l.id=id;l.name=id;l.transform={x,4,8,8};l.raster=Raster::filled(8,8,color);return l;};
 Document d;d.id=newId();d.width=96;d.height=64;const auto a=newId(),b=newId(),c=newId();
 d.layers={make(a,2,{200,0,0,255}),make(b,20,{0,200,0,255}),make(c,40,{0,0,200,255})};d.layers[0].name="A";d.layers[1].name="B";d.layers[2].name="C";d.layers[2].opacity=.5;
 Document other;other.id=newId();other.width=60;other.height=40;other.layers={make(newId(),0,{9,9,9,255})};
 auto&source=w.addProject(d);auto&target=w.addProject(other);auto*tabs=w.findChild<QTabWidget*>();
 tabs->setCurrentWidget(source.page);source.active=c;source.selected={a,c};action(w,"Copy");
 for(auto*item:w.findChildren<QAction*>())if(item->text()=="Cut")check(!item->isEnabled(),"Cut is enabled for a layer selection");
 check(source.document==std::optional(d)&&source.history.undoCount()==0,"Copy changed the source");
 const auto*mime=QApplication::clipboard()->mimeData();check(mime->hasFormat(ui::layerClipboardMime)&&mime->hasImage(),"Clipboard lacks layers or the image for other applications");
 const auto image=QApplication::clipboard()->image();check(image.width()==46&&image.height()==8,"Merged image was not cropped to the copied layers");
 tabs->setCurrentWidget(target.page);target.selected={target.active};const auto previous=target.selected;action(w,"Paste");
 check(target.document->layers.size()==3&&target.document->layers[1].name=="A copy"&&target.document->layers[2].name=="C copy"&&target.document->layers[2].opacity==.5,"Paste lost layers, order or data");
 check(target.document->layers[2].transform.x-target.document->layers[1].transform.x==38&&target.document->layers[1].transform.x==7&&target.document->layers[1].transform.y==16,"Paste did not centre the block");
 check(target.history.undoCount()==1&&target.selected.size()==2&&source.document==std::optional(d),"Paste was not one step selecting the copies");
 const auto pasted=target.document;const auto copies=target.selected;
 QTemporaryDir dir;check(dir.isValid(),"temporary project directory");const auto path=std::filesystem::path(dir.filePath("Pasted.comp").toStdWString());ProjectStore store(makeWicProjectCodec());store.save(path,*pasted,target.active);
 check(store.load(path).document.layers.size()==3,"Reopened project lost pasted layers");
 action(w,"Undo Paste");check(target.document==std::optional(other)&&target.selected==previous,"Undo did not remove the paste and restore the selection");
 action(w,"Redo Paste");check(target.document==pasted&&target.selected==copies,"Redo lost the pasted layers or their selection");
 action(w,"Paste in Place");check(target.document->layers.size()==5&&target.document->layers[3].transform.x==2&&target.document->layers[4].transform.x==40,"Paste in Place moved the layers");
 QImage outside(5,3,QImage::Format_ARGB32);outside.fill(Qt::red);QApplication::clipboard()->setImage(outside);action(w,"Paste");
 check(target.document->layers.size()==6&&target.document->layers.back().raster->width==5,"An image copied elsewhere did not replace the copied layers");
});
test("layer_via_copy_duplicates_the_selection_without_the_clipboard",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 const auto folder=newId(),child=newId(),loose=newId();
 Layer group;group.id=folder;group.group=true;group.name="Group";group.transform={0,0,96,64};
 Layer inner;inner.id=child;inner.parentId=folder;inner.name="Child";inner.transform={3,4,8,8};inner.raster=Raster::filled(8,8,{20,50,70,255});
 Layer other=inner;other.id=loose;other.parentId.clear();other.name="Loose";
 d.layers={group,inner,other};auto&p=w.addProject(d);QApplication::clipboard()->setText("kept");
 p.active=loose;p.selected={folder,loose};action(w,"Layer via Copy");
 check(p.document->layers.size()==6&&p.selected.size()==2&&p.history.undoCount()==1&&p.document->layers.back().transform==other.transform,"Layer via Copy did not duplicate the selection in place");
 check(QApplication::clipboard()->text()=="kept","Layer via Copy used the clipboard");
 action(w,"Undo Duplicate Layers");check(p.document==std::optional(d)&&p.selected==std::vector<std::string>{folder,loose},"Undo did not restore the selection");
});
test("layer_shortcuts_work_from_the_focused_layers_panel",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;Layer l;l.id=newId();l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});d.layers={l};auto&p=w.addProject(d);
 w.show();w.activateWindow();QApplication::processEvents();auto*tree=control<QTreeWidget>(&w,"layersTree");tree->setFocus();QApplication::processEvents();check(tree->hasFocus(),"Layers panel did not take focus");
 QTest::keyClick(tree,Qt::Key_C,Qt::ControlModifier);check(QApplication::clipboard()->mimeData()->hasFormat(ui::layerClipboardMime),"Ctrl+C in the Layers panel did not copy the layer");
 QTest::keyClick(tree,Qt::Key_V,Qt::ControlModifier);check(p.document->layers.size()==2,"Ctrl+V in the Layers panel did not paste");
 QTest::keyClick(tree,Qt::Key_V,Qt::ControlModifier|Qt::ShiftModifier);check(p.document->layers.size()==3,"Ctrl+Shift+V in the Layers panel did not paste");
 QTest::keyClick(tree,Qt::Key_J,Qt::ControlModifier);check(p.document->layers.size()==4,"Ctrl+J in the Layers panel did not duplicate");
});
test("new_tab_takes_copied_layer_bounds_and_a_replaced_clipboard_releases_the_layers",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;std::vector<uint8_t>half(8*8*4,0);for(int y=0;y<8;++y)for(int x=0;x<4;++x)half[(y*8+x)*4+3]=255;
 Layer l;l.id=newId();l.transform={2,4,8,8};l.raster=Raster::fromRgba(8,8,half.data(),32);d.layers={l};auto&p=w.addProject(d);action(w,"Copy");
 action(w,"&New Canvas…");auto*page=w.findChild<QTabWidget*>()->currentWidget();
 check(control<QDoubleSpinBox>(page,"newCanvasWidth")->value()==8&&control<QDoubleSpinBox>(page,"newCanvasHeight")->value()==8,"New tab did not take the size of the copied layers");
 action(w,"Close Project");const auto token=QApplication::clipboard()->mimeData()->data(ui::layerClipboardMime);QApplication::clipboard()->setText("elsewhere");QApplication::processEvents();
 auto*stale=new QMimeData;stale->setData(ui::layerClipboardMime,token);QApplication::clipboard()->setMimeData(stale);QApplication::processEvents();
 action(w,"Paste");check(p.document->layers.size()==1,"Replaced layers were kept in memory");
});
test("copy_with_a_pixel_selection_still_copies_pixels",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;Layer l;l.id=newId();l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});d.layers={l};w.addProject(d);
 action(w,"All");action(w,"Copy");const auto*mime=QApplication::clipboard()->mimeData();check(!mime->hasFormat(ui::layerClipboardMime)&&mime->hasImage(),"Pixel copy was replaced by a layer copy");
});
test("paste_with_folder_selected_creates_sibling_above_folder",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 Layer outer;outer.id="outer";outer.group=true;outer.name="Outer";outer.transform={0,0,96,64};
 Layer inner;inner.id="inner";inner.group=true;inner.parentId="outer";inner.name="Inner";inner.transform={0,0,96,64};
 Layer leaf;leaf.id="leaf";leaf.parentId="inner";leaf.name="Layer 1";leaf.transform={0,0,96,64};leaf.raster=Raster::filled(96,64,{20,50,70,255});
 Layer top;top.id="top";top.name="Top";top.transform={0,0,96,64};
 d.layers={outer,inner,leaf,top};auto&p=w.addProject(d);
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::red);QApplication::clipboard()->setImage(image);
 p.active="inner";p.selected={"inner"};action(w,"Paste");
 check(p.document->layers.size()==5&&p.document->layers[3].id==p.active&&p.document->layers[3].parentId=="outer"&&p.document->layers[4].id=="top","Paste above a nested folder did not become its sibling right after its last descendant");
 check(p.history.undoCount()==1&&p.history.undoName()=="Paste","Paste above a folder was not one undo step");
 action(w,"Undo Paste");check(p.document->layers.size()==4&&p.document->layers[3].id=="top","Undo did not remove the pasted sibling");
 action(w,"Redo Paste");check(p.document->layers.size()==5&&p.document->layers[3].parentId=="outer"&&p.document->layers[4].id=="top","Redo lost the pasted sibling parent or order");
 p.active="outer";p.selected={"outer"};action(w,"Paste");
 check(p.document->layers.size()==6&&p.document->layers[4].id==p.active&&p.document->layers[4].parentId.empty()&&p.document->layers[5].id=="top","Paste above a root folder did not become a root sibling after its last descendant");
});
test("paste_with_folder_selected_goes_right_after_folder_when_sibling_precedes_its_children",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 Layer folder;folder.id="folder";folder.group=true;folder.name="Folder";folder.transform={0,0,96,64};
 Layer moved;moved.id="moved";moved.name="Moved";moved.transform={0,0,96,64};
 Layer child;child.id="child";child.parentId="folder";child.name="Child";child.transform={0,0,96,64};
 d.layers={folder,moved,child};auto&p=w.addProject(d);
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::red);QApplication::clipboard()->setImage(image);
 p.active="folder";p.selected={"folder"};action(w,"Paste");
 check(p.document->layers.size()==4&&p.document->layers[1].id==p.active&&p.document->layers[1].parentId.empty()&&p.document->layers[2].id=="moved"&&p.document->layers[3].id=="child","Paste above a folder jumped over a sibling that precedes the folder's children");
});
test("paste_with_ordinary_layer_selected_stays_beside_it",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 Layer group;group.id="g";group.group=true;group.name="Group";group.transform={0,0,96,64};
 Layer first;first.id="a";first.parentId="g";first.name="Layer 1";first.transform={0,0,96,64};first.raster=Raster::filled(96,64,{20,50,70,255});
 Layer second;second.id="b";second.parentId="g";second.name="Layer 2";second.transform={0,0,96,64};second.raster=Raster::filled(96,64,{70,50,20,255});
 d.layers={group,first,second};auto&p=w.addProject(d);
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::red);QApplication::clipboard()->setImage(image);
 p.active="a";p.selected={"a"};action(w,"Paste");
 check(p.document->layers.size()==4&&p.document->layers[2].id==p.active&&p.document->layers[2].parentId=="g"&&p.document->layers[3].id=="b","Paste with an ordinary layer selected changed its placement");
});
test("new_blank_layer_joins_clipping_stack_only_inside_it",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 auto make=[&](const char*id,const char*parent,const char*base){Layer l;l.id=id;l.parentId=parent;l.maskSourceId=base;l.name=id;l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});return l;};
 Layer folder;folder.id="folder";folder.group=true;folder.name="Folder";folder.transform={0,0,96,64};
 d.layers={make("base","",""),make("a","","base"),make("b","","base"),folder,make("inner","folder",""),make("member","folder","inner")};auto&p=w.addProject(d);
 auto created=[&]{return *std::find_if(p.document->layers.begin(),p.document->layers.end(),[&](const Layer& l){return l.id==p.active;});};
 p.active="a";p.selected={"a"};action(w,"New Layer");check(p.document->layers[2].id==p.active&&created().maskSourceId=="base"&&p.history.undoCount()==1,"Blank layer inserted inside a clipping stack did not join it as one step");
 action(w,"Undo New Blank Layer");check(p.document->layers.size()==6&&p.document->layers[2].id=="b","Undo did not remove the adopted blank layer");
 p.active="base";p.selected={"base"};action(w,"New Layer");check(p.document->layers[1].id==p.active&&created().maskSourceId=="base","Blank layer inserted above the base did not join the stack");
 p.active="b";p.selected={"b"};action(w,"New Layer");check(created().maskSourceId.empty()&&p.document->layers[4].id==p.active,"Blank layer above the top clipped member was clipped");
 p.active="inner";p.selected={"inner"};action(w,"New Layer");check(created().parentId=="folder"&&created().maskSourceId=="inner","Blank layer inside a folder did not join the folder's stack");
});
test("paste_joins_clipping_stack_only_inside_it",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 const auto base=newId(),a=newId(),b=newId();
 auto make=[&](const std::string&id,const std::string&source){Layer l;l.id=id;l.maskSourceId=source;l.name="Layer "+id;l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});return l;};
 d.layers={make(base,""),make(a,base),make(b,base)};auto&p=w.addProject(d);
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::red);QApplication::clipboard()->setImage(image);
 auto created=[&]{return *std::find_if(p.document->layers.begin(),p.document->layers.end(),[&](const Layer& l){return l.id==p.active;});};
 p.active=a;p.selected={a};action(w,"Paste");check(p.document->layers[2].id==p.active&&created().maskSourceId==base&&p.history.undoCount()==1,"Paste inside a clipping stack did not join it as one step");
 const auto adopted=p.active;action(w,"Undo Paste");check(p.document->layers.size()==3&&p.document->layers[2].id==b,"Undo did not remove the adopted paste");
 action(w,"Redo Paste");check(p.document->layers[2].id==adopted&&p.document->layers[2].maskSourceId==base,"Redo did not restore the adopted clipping");
 QTemporaryDir dir;check(dir.isValid(),"temporary project directory");const auto project=std::filesystem::path(dir.filePath("Clipped.comp").toStdWString());ProjectStore store(makeWicProjectCodec());store.save(project,*p.document,p.active);
 const auto loaded=store.load(project).document;check(loaded.layers[2].id==adopted&&loaded.layers[2].maskSourceId==base,"Reopened project lost the adopted clipping");
 action(w,"Undo Paste");
 p.active=b;p.selected={b};action(w,"Paste");check(created().maskSourceId.empty(),"Paste above the top clipped member was clipped");
 action(w,"Undo Paste");p.active=a;p.selected={a};action(w,"All");action(w,"Layer via Copy");check(p.document->layers.size()==4&&p.document->layers[2].id==p.active&&created().maskSourceId==base,"Layer via Copy inside a clipping stack did not join it");
});
test("text_goes_to_the_top_of_the_selected_folder",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 auto make=[&](const std::string&id,const std::string&parent,bool group){Layer l;l.id=id;l.parentId=parent;l.name=id;l.group=group;l.transform={0,0,96,64};return l;};
 const auto outer=newId(),inner=newId(),leaf=newId(),side=newId(),empty=newId(),top=newId();
 d.layers={make(outer,"",true),make(inner,outer,true),make(leaf,inner,false),make(side,outer,false),make(empty,"",true),make(top,"",false)};auto&p=w.addProject(d);
 action(w,"Type (T)");
 auto type=[&](const std::string&selected){p.active=selected;p.selected={selected};p.canvas->pointerDown({20,20},{});p.canvas->pointerUp({20,20},{});action(w,"Done");};
 auto placed=[&](size_t index,const std::string&parent){return p.document->layers[index].id==p.active&&p.document->layers[index].text&&p.document->layers[index].parentId==parent;};
 p.collapsedGroups.insert(outer);type(outer);check(placed(4,outer)&&p.history.undoCount()==1&&p.collapsedGroups.contains(outer),"Text was not placed at the top of the root folder");
 const auto after=p.document;QTemporaryDir dir;check(dir.isValid(),"temporary project directory");const auto project=std::filesystem::path(dir.filePath("Text.comp").toStdWString());ProjectStore store(makeWicProjectCodec());store.save(project,*p.document,p.active);
 const auto loaded=store.load(project).document;check(loaded.layers[4].text&&loaded.layers[4].parentId==outer&&loaded.layers[5].id==empty,"Reopened project lost the text placement");
 action(w,"Undo New Text Layer");check(p.document->layers.size()==6,"Undo did not remove the text");action(w,"Redo New Text Layer");check(p.document==after,"Redo lost the text placement");action(w,"Undo New Text Layer");
 type(inner);check(placed(3,inner),"Text was not placed at the top of the nested folder");action(w,"Undo New Text Layer");
 type(empty);check(placed(5,empty)&&p.document->layers[6].id==top,"Text was not placed inside the empty folder");action(w,"Undo New Text Layer");
 p.active=outer;p.selected={outer};p.canvas->pointerDown({10,10},{});p.canvas->pointerMove({80,50},{});p.canvas->pointerUp({80,50},{});action(w,"Done");check(placed(4,outer),"Paragraph text was not placed at the top of the selected folder");
});
test("text_goes_above_the_layer_active_when_typing_began",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 const auto folder=newId(),base=newId(),a=newId(),b=newId(),top=newId();
 auto make=[&](const std::string&id,const std::string&parent,const std::string&source){Layer l;l.id=id;l.parentId=parent;l.maskSourceId=source;l.name=id;l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});return l;};
 Layer group=make(folder,"","");group.group=true;group.raster.reset();d.layers={group,make(base,folder,""),make(a,folder,base),make(b,folder,base),make(top,"","")};auto&p=w.addProject(d);
 action(w,"Type (T)");
 auto begin=[&]{p.active=a;p.selected={a};p.canvas->pointerDown({20,20},{});p.canvas->pointerUp({20,20},{});};
 begin();QTest::keyClick(p.canvas,Qt::Key_Escape);check(p.document==std::optional(d)&&p.history.undoCount()==0,"Cancelled text changed the document");
 begin();p.active=top;p.selected={top};action(w,"Done");
 const auto&created=p.document->layers[3];check(created.id==p.active&&created.text&&created.parentId==folder&&created.maskSourceId==base&&p.history.undoCount()==1,"Text did not stay above the layer active when typing began");
});
test("layer_via_copy_of_a_folder_mask_goes_to_the_top_of_the_folder",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 Layer folder;folder.id="folder";folder.group=true;folder.name="Folder";folder.transform={0,0,96,64};folder.mask=Mask{std::make_shared<GrayRaster>(GrayRaster{1,1,{255}})};
 Layer child;child.id="child";child.parentId="folder";child.name="Child";child.transform={0,0,96,64};
 Layer top;top.id="top";top.name="Top";top.transform={0,0,96,64};
 d.layers={folder,child,top};auto&p=w.addProject(d);p.active="folder";p.selected={"folder"};p.maskSelected=true;action(w,"All");action(w,"Layer via Copy");
 check(p.document->layers.size()==4&&p.document->layers[2].id==p.active&&p.document->layers[2].parentId=="folder"&&p.document->layers[3].id=="top","Layer via Copy was not placed at the top of the folder");
});
test("duplicating_a_clipping_base_places_copy_above_the_stack",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;
 auto make=[&](const char*id,const char*base){Layer l;l.id=id;l.maskSourceId=base;l.name=id;l.transform={0,0,96,64};l.raster=Raster::filled(96,64,{20,50,70,255});return l;};
 d.layers={make("base",""),make("a","base"),make("b","base"),make("other","")};auto&p=w.addProject(d);
 for(const char*command:{"Duplicate Layer","Layer via Copy"}){
  p.active="base";p.selected={"base"};action(w,command);check(p.document->layers.size()==5&&p.document->layers[3].id==p.active&&p.document->layers[3].maskSourceId.empty()&&p.document->layers[1].maskSourceId=="base"&&p.document->layers[2].maskSourceId=="base","Copy of a clipping base split its stack");
  action(w,"Undo Duplicate Layer");check(p.document->layers.size()==4,"Undo did not remove the copy");
 }
 p.active="a";p.selected={"a"};action(w,"Duplicate Layer");check(p.document->layers[2].id==p.active&&p.document->layers[2].maskSourceId=="base","Copy of a clipped member left its stack");
});
test("copy_layer_to_empty_project_is_history_baseline",[]{
 MainWindow w(true);Document d;d.id=newId();d.width=96;d.height=64;Layer layer;layer.id="source";layer.transform={0,0,96,64};layer.raster=Raster::filled(96,64,{20,50,70,255});d.layers={layer};auto&source=w.addProject(d);auto&target=w.addEmptyProject(false);auto*tabs=w.findChild<QTabWidget*>();tabs->setCurrentWidget(source.page);
 QTimer::singleShot(0,[]{for(auto* widget:QApplication::topLevelWidgets())if(auto* dialog=qobject_cast<QInputDialog*>(widget)){auto* combo=dialog->findChild<QComboBox*>();check(combo&&combo->count()==2,"Copy destinations omitted empty tab");combo->setCurrentIndex(1);dialog->accept();}});
 action(w,"Copy Layer to Project…");check(target.document&&target.document->width==96&&target.document->height==64&&target.document->layers.size()==2&&target.document->layers.back().raster==layer.raster&&target.history.undoCount()==0&&source.document==std::optional(d),"Copy to empty target failed or changed source");
});
test("new_canvas_presets_units_and_resolution_keep_pixels",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();auto*tabs=w.findChild<QTabWidget*>();
 auto*preset=control<QComboBox>(p.welcome,"newCanvasPreset");auto*unit=control<QComboBox>(p.welcome,"newCanvasUnit");auto*dpi=control<QSpinBox>(p.welcome,"newCanvasResolution");auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");auto*height=control<QDoubleSpinBox>(p.welcome,"newCanvasHeight");auto*create=control<QPushButton>(p.welcome,"createCanvas");
 check(width->value()==1920&&height->value()==1080&&preset->currentText()=="Full HD · 1920 × 1080"&&dpi->value()==72,"Default is 1920 × 1080 px at 72 DPI");
 preset->setCurrentIndex(preset->findText("4K UHD · 3840 × 2160"));check(width->value()==3840&&height->value()==2160,"Preset sets the pixel size");
 width->setValue(1000);check(preset->currentIndex()==0,"Editing a dimension selects Custom");
 for(int index:{1,2,3,0,1,0})unit->setCurrentIndex(index);check(width->value()==1000&&height->value()==2160,"Repeated unit switches keep the pixel size");
 unit->setCurrentIndex(1);dpi->setValue(20000);check(dpi->value()==9600,"Resolution is limited to 9600 DPI");
 dpi->setValue(300);width->setValue(8.5);height->setValue(11);
 dpi->setValue(3);dpi->setValue(30);dpi->setValue(300);check(width->value()==8.5&&height->value()==11,"Changing resolution keeps the pixel size and no decimal drift accumulates");
 create->click();
 check(tabs->count()==1&&p.document&&p.document->width==2550&&p.document->height==3300&&p.document->resolution==300&&p.document->layers.size()==1&&p.document->layers[0].name=="Layer 1"&&!p.document->layers[0].raster,"8.5 × 11 in at 300 DPI creates a transparent 2550 × 3300 canvas");
 const auto id=p.document->layers[0].id;check(p.active==id&&p.selected==std::vector<std::string>{id},"Initial layer is selected");
 check(!p.history.canUndo()&&p.page->currentWidget()==p.canvas,"New canvas is the first history state");
});
test("new_canvas_category_presets_set_units_and_resolution",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();
 auto*preset=control<QComboBox>(p.welcome,"newCanvasPreset");auto*unit=control<QComboBox>(p.welcome,"newCanvasUnit");auto*dpi=control<QSpinBox>(p.welcome,"newCanvasResolution");auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");auto*height=control<QDoubleSpinBox>(p.welcome,"newCanvasHeight");auto*create=control<QPushButton>(p.welcome,"createCanvas");
 auto* model=static_cast<QStandardItemModel*>(preset->model());check(model&&!model->item(preset->findText("Photo"))->isEnabled()&&!model->item(preset->findText("Web"))->isEnabled(),"Category headings are not selectable");
 preset->setCurrentIndex(preset->findText("5 × 7 in · portrait"));
 check(unit->currentData().toInt()==int(compositor::editing::PrintUnit::Inches)&&dpi->value()==300&&width->value()==5&&height->value()==7,"Photo preset sets inches at 300 DPI");
 create->click();check(p.document&&p.document->width==1500&&p.document->height==2100&&p.document->resolution==300,"5 × 7 in at 300 DPI is 1500 × 2100 px");
 auto&q=w.addEmptyProject(false);auto*preset2=control<QComboBox>(q.welcome,"newCanvasPreset");auto*unit2=control<QComboBox>(q.welcome,"newCanvasUnit");auto*dpi2=control<QSpinBox>(q.welcome,"newCanvasResolution");auto*width2=control<QDoubleSpinBox>(q.welcome,"newCanvasWidth");auto*height2=control<QDoubleSpinBox>(q.welcome,"newCanvasHeight");auto*create2=control<QPushButton>(q.welcome,"createCanvas");
 preset2->setCurrentIndex(preset2->findText("A4 · 210 × 297 mm"));
 check(unit2->currentData().toInt()==int(compositor::editing::PrintUnit::Millimeters)&&dpi2->value()==300&&width2->value()==210&&height2->value()==297,"A4 preset sets millimeters at 300 DPI");
 create2->click();check(q.document&&q.document->width==2480&&q.document->height==3508,"A4 at 300 DPI is 2480 × 3508 px");
 auto&r=w.addEmptyProject(false);auto*preset3=control<QComboBox>(r.welcome,"newCanvasPreset");auto*dpi3=control<QSpinBox>(r.welcome,"newCanvasResolution");auto*width3=control<QDoubleSpinBox>(r.welcome,"newCanvasWidth");
 preset3->setCurrentIndex(preset3->findText("Web · 1366 × 768"));check(dpi3->value()==72&&width3->value()==1366,"Web preset uses pixels at 72 DPI");
});
test("new_canvas_solid_background_color_and_budget",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();
 auto*unit=control<QComboBox>(p.welcome,"newCanvasUnit");auto*dpi=control<QSpinBox>(p.welcome,"newCanvasResolution");auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");auto*height=control<QDoubleSpinBox>(p.welcome,"newCanvasHeight");auto*background=control<QComboBox>(p.welcome,"newCanvasBackground");auto*create=control<QPushButton>(p.welcome,"createCanvas");auto*preset=control<QComboBox>(p.welcome,"newCanvasPreset");
 unit->setCurrentIndex(3);dpi->setValue(300);width->setValue(210);height->setValue(297);background->setCurrentIndex(2);
 check(create->isEnabled(),"Black print-size canvas is enabled");create->click();
 check(p.document&&p.document->width==2480&&p.document->height==3508&&p.document->layers.size()==1,"210 × 297 mm at 300 DPI rounds to 2480 × 3508 px");
 const auto& black=p.document->layers[0];check(black.name=="Background"&&black.transform==Transform{0,0,2480,3508}&&black.raster&&black.raster->pixel(0,0)==Pixel{0,0,0,255}&&black.raster->pixel(2479,3507)==Pixel{0,0,0,255}&&black.raster->pixel(1240,1754)==Pixel{0,0,0,255},"Black background is opaque across the full canvas");
 auto&q=w.addEmptyProject(false);auto*preset2=control<QComboBox>(q.welcome,"newCanvasPreset");auto*background2=control<QComboBox>(q.welcome,"newCanvasBackground");auto*create2=control<QPushButton>(q.welcome,"createCanvas");
 preset2->setCurrentIndex(preset2->findText("HD · 1280 × 720"));background2->setCurrentIndex(1);create2->click();
 check(q.document&&q.document->width==1280&&q.document->height==720&&q.document->layers[0].raster&&q.document->layers[0].raster->pixel(1279,719)==Pixel{255,255,255,255},"White preset is opaque");
 auto&r=w.addEmptyProject(false);auto*width3=control<QDoubleSpinBox>(r.welcome,"newCanvasWidth");auto*height3=control<QDoubleSpinBox>(r.welcome,"newCanvasHeight");auto*background3=control<QComboBox>(r.welcome,"newCanvasBackground");auto*create3=control<QPushButton>(r.welcome,"createCanvas");
 width3->setValue(0);check(width3->value()==1,"Zero width is clamped to one pixel");width3->setValue(30000);height3->setValue(30000);background3->setCurrentIndex(1);
 check(!create3->isEnabled(),"Solid background above the raster budget cannot be created");create3->click();check(!r.document,"Rejected solid background leaves the welcome card");
 background3->setCurrentIndex(0);check(create3->isEnabled(),"Transparent canvas has no raster budget");
});
test("new_canvas_background_saves_reopens_and_exports",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();
 control<QComboBox>(p.welcome,"newCanvasUnit")->setCurrentIndex(1);control<QSpinBox>(p.welcome,"newCanvasResolution")->setValue(300);control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->setValue(8.5);control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->setValue(11);control<QComboBox>(p.welcome,"newCanvasBackground")->setCurrentIndex(1);control<QPushButton>(p.welcome,"createCanvas")->click();
 check(p.document&&p.document->layers.size()==1,"White 8.5 × 11 in canvas created");
 QTemporaryDir dir;check(dir.isValid(),"temporary project directory");
 const auto project=std::filesystem::path(dir.filePath("White.comp").toStdWString());ProjectStore store(makeWicProjectCodec());store.save(project,*p.document,p.active);
 const auto loaded=store.load(project).document;
 check(loaded.width==2550&&loaded.height==3300&&loaded.resolution==300&&loaded.layers.size()==1&&loaded.layers[0].name=="Background"&&loaded.layers[0].raster&&loaded.layers[0].raster->pixel(0,0)==Pixel{255,255,255,255},"Saved background reopens at full size, resolution and opacity");
 const auto png=dir.filePath("White.png");exportDocumentAtomic(loaded,std::filesystem::path(png.toStdWString()));
 QImage image(png);check(!image.isNull()&&image.width()==2550&&image.height()==3300,"PNG has the document size");
 check(image.pixelColor(0,0)==QColor(255,255,255,255)&&image.pixelColor(1275,1650)==QColor(255,255,255,255)&&image.pixelColor(2549,3299)==QColor(255,255,255,255),"PNG corners and center are opaque white");
 check(image.dotsPerMeterX()==qRound(300/0.0254)&&image.dotsPerMeterY()==qRound(300/0.0254),"PNG records 300 DPI");
});
test("new_canvas_dropdown_closes_on_outside_click",[]{
 MainWindow w(true);w.resize(1100,760);auto&p=w.addEmptyProject();w.show();check(QTest::qWaitForWindowExposed(&w),"Window not exposed");
 for(auto*name:{"newCanvasPreset","newCanvasUnit","newCanvasBackground"}){
  auto*box=control<QComboBox>(p.welcome,name);box->showPopup();QApplication::processEvents();
  auto*popup=box->view()->window();check(popup->isVisible(),"Dropdown list did not open");
  // Press just outside the list, left of it and then below it, as a click beside the menu does.
  const QPoint outside[]{{popup->geometry().left()-3,popup->geometry().center().y()},{popup->geometry().center().x(),popup->geometry().bottom()+3}};
  for(const auto point:outside){
   if(!popup->isVisible()){box->showPopup();QApplication::processEvents();}
   QMouseEvent press(QEvent::MouseButtonPress,QPointF(popup->mapFromGlobal(point)),QPointF(point),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(popup,&press);QApplication::processEvents();
   check(!popup->isVisible(),"A click outside did not close the dropdown list");
  }
 }
});
test("new_canvas_dropdown_lists_are_rounded_glass_over_what_lies_behind",[]{
 MainWindow w(true);w.resize(1100,760);auto&p=w.addEmptyProject();w.show();check(QTest::qWaitForWindowExposed(&w),"Window not exposed");
 for(auto*name:{"newCanvasPreset","newCanvasUnit","newCanvasBackground"}){
  auto*box=control<QComboBox>(p.welcome,name);box->showPopup();QApplication::processEvents();
  auto*popup=box->view()->window();check(popup->isVisible()&&popup->testAttribute(Qt::WA_TranslucentBackground),"Dropdown list is not a translucent window");
  // Outside the rounded panel the list window is transparent rather than an opaque rectangle.
  const QImage panel=popup->grab().toImage();const double scale=panel.devicePixelRatio();
  check(panel.pixelColor(int(2*scale),int(2*scale)).alpha()==0&&panel.pixelColor(int((popup->width()-3)*scale),int((popup->height()-3)*scale)).alpha()==0,"Dropdown list corners are not rounded off");
  check(panel.pixelColor(int(popup->width()/2*scale),int((popup->height()-4)*scale)).alpha()>0,"Dropdown list panel is not painted");
  box->hidePopup();QApplication::processEvents();
 }
 // The glass shows a blurred view of what lies behind it: the Units list over a red Width field turns red there.
 auto*width=control<QDoubleSpinBox>(p.welcome,"newCanvasWidth");width->setStyleSheet("QDoubleSpinBox { background: #ff0000; }");QApplication::processEvents();
 auto*unit=control<QComboBox>(p.welcome,"newCanvasUnit");unit->showPopup();QApplication::processEvents();
 auto*popup=unit->view()->window();
 const QPoint behind=popup->mapFromGlobal(width->mapToGlobal(QPoint(width->width()-30,width->height()/2)));
 check(popup->rect().contains(behind),"Units list does not cover the Width field");
 const QImage panel=popup->grab().toImage();const double scale=panel.devicePixelRatio();
 const QColor color=panel.pixelColor(int(behind.x()*scale),int(behind.y()*scale));
 check(color.alpha()==255&&color.red()>color.green()+60&&color.red()>color.blue()+60,"Dropdown list glass does not show what lies behind it");
 unit->hidePopup();QApplication::processEvents();
});
test("first_import_names_untitled_project",[]{
 QTemporaryDir dir;check(dir.isValid(),"temporary directory");
 const auto write=[&](const char* name){QImage image(8,6,QImage::Format_ARGB32);image.fill(Qt::blue);const auto path=dir.filePath(name);check(image.save(path),"fixture image");return path;};
 const auto first=write("Sunset.png"),second=write("Harbor.png");
 MainWindow w(true);w.resize(900,650);w.show();auto*tabs=w.findChild<QTabWidget*>();check(tabs&&tabs->count()==1&&tabs->tabText(0).startsWith("Untitled"),"Fresh project is not untitled");
 const auto waitFor=[&](const char* text){for(int i=0;i<100&&!tabs->tabText(0).contains(text);++i)QTest::qWait(50);return tabs->tabText(0).contains(text);};
 w.importSelectedImages({first});check(waitFor("Sunset"),"First import did not name the project after the image");
 w.importSelectedImages({second});QTest::qWait(500);check(tabs->tabText(0).contains("Sunset")&&!tabs->tabText(0).contains("Harbor"),"A later import renamed the project again");
});
test("new_canvas_remembers_last_created_size_in_a_new_window",[]{
 {MainWindow w(true);auto&p=w.addEmptyProject();control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->setValue(91);control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->setValue(67);control<QComboBox>(p.welcome,"newCanvasBackground")->setCurrentIndex(1);control<QPushButton>(p.welcome,"createCanvas")->click();check(p.document.has_value(),"Canvas was not created");}
 MainWindow w(true);auto&p=w.addEmptyProject();
 check(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->value()==91&&control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->value()==67,"Last created size was not restored");
 check(control<QComboBox>(p.welcome,"newCanvasPreset")->currentIndex()==0&&control<QComboBox>(p.welcome,"newCanvasUnit")->currentData().toInt()==int(editing::PrintUnit::Pixels)&&control<QSpinBox>(p.welcome,"newCanvasResolution")->value()==72&&control<QComboBox>(p.welcome,"newCanvasBackground")->currentIndex()==0,"Restored card did not use Custom, Pixels, 72 DPI and Transparent");
});
test("new_canvas_remembers_print_sizes_as_pixels",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();
 control<QComboBox>(p.welcome,"newCanvasUnit")->setCurrentIndex(1);control<QSpinBox>(p.welcome,"newCanvasResolution")->setValue(300);control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->setValue(4);auto*height=control<QDoubleSpinBox>(p.welcome,"newCanvasHeight");height->setValue(6);QTest::keyClick(height,Qt::Key_Return);
 auto&q=w.addEmptyProject(false);
 check(control<QDoubleSpinBox>(q.welcome,"newCanvasWidth")->value()==1200&&control<QDoubleSpinBox>(q.welcome,"newCanvasHeight")->value()==1800&&control<QComboBox>(q.welcome,"newCanvasUnit")->currentData().toInt()==int(editing::PrintUnit::Pixels),"Print size was not remembered in pixels");
});
test("new_canvas_remembered_size_selects_matching_pixel_preset",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();auto*preset=control<QComboBox>(p.welcome,"newCanvasPreset");
 preset->setCurrentIndex(preset->findText("4K UHD · 3840 × 2160"));control<QPushButton>(p.welcome,"createCanvas")->click();
 auto&q=w.addEmptyProject(false);
 check(control<QComboBox>(q.welcome,"newCanvasPreset")->currentText()=="4K UHD · 3840 × 2160"&&control<QDoubleSpinBox>(q.welcome,"newCanvasWidth")->value()==3840,"Matching pixel preset was not selected");
});
test("new_canvas_keeps_remembered_size_without_blank_creation",[]{
 MainWindow w(true);auto&p=w.addEmptyProject();control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->setValue(91);control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->setValue(67);control<QPushButton>(p.welcome,"createCanvas")->click();
 const auto shows=[&](int width,int height){auto&next=w.addEmptyProject(false);return control<QDoubleSpinBox>(next.welcome,"newCanvasWidth")->value()==width&&control<QDoubleSpinBox>(next.welcome,"newCanvasHeight")->value()==height;};
 QApplication::clipboard()->clear();
 auto&q=w.addEmptyProject(false);auto*width=control<QDoubleSpinBox>(q.welcome,"newCanvasWidth");width->setValue(30000);control<QDoubleSpinBox>(q.welcome,"newCanvasHeight")->setValue(30000);control<QComboBox>(q.welcome,"newCanvasBackground")->setCurrentIndex(1);QTest::keyClick(width,Qt::Key_Return);
 check(!q.document&&shows(91,67),"Unaccepted or refused size was remembered");
 QImage image(23,17,QImage::Format_ARGB32);image.fill(Qt::green);QApplication::clipboard()->setImage(image);
 auto&r=w.addEmptyProject(false);QTest::keyClick(control<QDoubleSpinBox>(r.welcome,"newCanvasWidth"),Qt::Key_V,Qt::ControlModifier);
 check(r.document&&r.document->width==23,"Ctrl+V did not create the image canvas");
 check(shows(23,17),"Clipboard size lost precedence over the remembered size");
 QApplication::clipboard()->clear();
 check(shows(91,67),"A pasted image canvas replaced the remembered size");
});
test("new_canvas_ignores_invalid_remembered_size",[]{
 const std::pair<QVariant,QVariant> stored[]{{0,600},{800,30001},{"abc",600},{800,QVariant()}};
 for(const auto&[width,height]:stored){
  QSettings settings;settings.clear();settings.setValue("newCanvas/width",width);if(height.isValid())settings.setValue("newCanvas/height",height);settings.sync();
  MainWindow w(true);auto&p=w.addEmptyProject();
  check(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->value()==1920&&control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->value()==1080&&control<QComboBox>(p.welcome,"newCanvasPreset")->currentText()=="Full HD · 1920 × 1080","Invalid stored size did not fall back to the default");
 }
});
test("new_canvas_restores_remembered_size_at_the_limits",[]{
 const std::pair<int,int> stored[]{{30000,1},{1,30000},{30000,30000},{1,1}};
 for(const auto&[width,height]:stored){
  QSettings settings;settings.clear();settings.setValue("newCanvas/width",width);settings.setValue("newCanvas/height",height);settings.sync();
  MainWindow w(true);auto&p=w.addEmptyProject();
  check(control<QDoubleSpinBox>(p.welcome,"newCanvasWidth")->value()==width&&control<QDoubleSpinBox>(p.welcome,"newCanvasHeight")->value()==height&&control<QPushButton>(p.welcome,"createCanvas")->isEnabled(),"A valid stored size at a limit was rejected");
 }
});
std::cout<<"{\"passed\":"<<passed<<",\"failed\":"<<failed<<",\"native_window\":false}\n";return failed?1:0;
}
