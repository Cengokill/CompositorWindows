#include "ui/MainWindow.h"
#include "ui/PaletteDialog.h"
#include "ui/LayerPanelWidgets.h"
#include "ui/ToolbarControls.h"
#include "ui/LayerPanelTokens.h"
#include "imaging/wic_codec.h"
#include <QApplication>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QAccessible>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QSlider>
#include <QTest>
#include <QTimer>
#include <filesystem>
#include <cstdio>
#include <map>
using namespace compositor;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class Fn>void wait(Fn predicate,const char* message){QElapsedTimer timer;timer.start();while(!predicate()){if(timer.elapsed()>30000)throw std::runtime_error(message);QApplication::processEvents(QEventLoop::AllEvents,20);QTest::qWait(1);}}
QAction* action(MainWindow& window,const char* id){for(auto* item:window.findChildren<QAction*>())if(item->property("commandId")==id)return item;throw std::runtime_error(std::string("missing command ")+id);}
void trigger(MainWindow& window,const char* id){auto* item=action(window,id);require(item->isEnabled(),"requested command enabled");item->trigger();}
Document fixture(bool subject){Document d;d.id=newId();d.width=128;d.height=128;Layer layer;layer.id=newId();layer.name="Pixels";layer.transform={0,0,128,128};if(subject){const auto root=std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();const auto image=imaging::WicCodec::decode(root/L"evidence/imaging/astronaut.png").image;layer.raster=Raster::fromRgba(int(image.width),int(image.height),image.pixels.data(),image.stride);}else layer.raster=Raster::filled(128,128,{128,128,128,255});d.layers={layer};return d;}
struct Fixture {MainWindow window{true};EditorProject& project;Document before;explicit Fixture(bool subject=false):project(window.addProject(fixture(subject))),before(*project.document){window.show();QApplication::processEvents();}void unchanged(){require(project.document==before&&project.history.undoCount()==0&&!project.history.modified(),"draft leaves exact canonical document and history unchanged");}Pixel visible(int x=64,int y=64){auto result=project.canvas->viewportProvider(0,0,128,128,1);require(bool(result.raster),"actual viewport provider returned raster");return result.raster->pixel(x,y);}void click(Point point){const auto mapped=project.canvas->viewMapping().toView(point);QTest::mouseClick(project.canvas,Qt::LeftButton,{},QPoint(int(mapped.x),int(mapped.y)));QApplication::processEvents();}};
QPushButton* apply(QDialog& dialog){auto* buttons=dialog.findChild<QDialogButtonBox*>();require(buttons,"panel button box");auto* result=buttons->button(QDialogButtonBox::Apply);require(result,"panel Apply button");return result;}
void ready(QDialog& dialog){wait([&]{return apply(dialog)->isEnabled();},"real preview did not become ready in30 seconds");}
QCheckBox* previewSwitch(QDialog& dialog){for(auto* box:dialog.findChildren<QCheckBox*>())if(box->text()=="Preview")return box;throw std::runtime_error("source FilterSheet68 Preview switch exists");}
template<class Fn>void panel(Fixture& f,const char* command,const QString& title,Fn body){QEventLoop loop;QTimer timer;timer.setInterval(10);QElapsedTimer elapsed;elapsed.start();std::exception_ptr failure;bool visited=false;QObject::connect(&timer,&QTimer::timeout,&f.window,[&]{QPointer<QDialog> found;for(auto* item:f.window.findChildren<QDialog*>())if(item->isVisible()&&item->windowTitle()==title){found=item;break;}if(!found){if(elapsed.elapsed()<30000)return;timer.stop();failure=std::make_exception_ptr(std::runtime_error("owned editor panel not found"));loop.quit();return;}timer.stop();visited=true;try{body(*found);}catch(...){failure=std::current_exception();}if(found&&found->isVisible())found->reject();loop.quit();});timer.start();QTimer::singleShot(0,&f.window,[&]{try{trigger(f.window,command);}catch(...){failure=std::current_exception();timer.stop();loop.quit();}});loop.exec();if(failure)std::rethrow_exception(failure);require(visited,"actual panel visited");QApplication::processEvents();}
QAbstractSpinBox* number(QDialog& dialog,const QString& name){for(auto* field:dialog.findChildren<QAbstractSpinBox*>())if(field->accessibleName()==name)return field;throw std::runtime_error("subject numeric field");}
void subject_nonmodal(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){require(p.windowModality()==Qt::NonModal&&QApplication::activeModalWidget()==nullptr&&f.window.isEnabled(),"Remove Background uses source nonmodal Filter panel");f.unchanged();});}
struct ShowCounter:QObject{int shows=0;bool eventFilter(QObject*,QEvent* event)override{if(event->type()==QEvent::Show)++shows;return false;}};
void subject_modern_style(){ShowCounter counter;Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){
    require(p.property("neutralSurface").toBool()&&!p.findChild<QProgressBar*>(),"neutral surface without a stock progress bar");
    auto* bar=p.findChild<QWidget*>("subjectProgress");require(bar,"shared export bar");auto* spoken=QAccessible::queryAccessibleInterface(bar);require(spoken&&spoken->role()==QAccessible::ProgressBar&&spoken->text(QAccessible::Name)=="Background removal progress","the bar is announced as a progress bar");bar->installEventFilter(&counter);
    wait([&]{return bar->isVisible()||apply(p)->isEnabled();},"foreground stage started");require(bar->isVisible()&&!apply(p)->isEnabled(),"bar shows while the foreground is found");
    ready(p);require(!bar->isVisible(),"bar hides once the preview is ready");
    auto* box=p.findChild<QDialogButtonBox*>();require(apply(p)->property("dialogPill").toBool()&&apply(p)->property("primary").toBool(),"Apply is the primary capsule");require(box->button(QDialogButtonBox::Cancel)->property("dialogPill").toBool()&&!box->button(QDialogButtonBox::Cancel)->property("primary").toBool(),"Cancel is a quiet capsule");
    const int before=counter.shows;p.findChild<QComboBox*>("backgroundQuality")->setCurrentIndex(1);ready(p);require(counter.shows>before&&!bar->isVisible(),"bar returns for a preview update and hides again");
    const int updated=counter.shows;QPointer<QDialog> guard=&p;QPointer<QWidget> shownBar=bar;apply(p)->click();require(counter.shows>updated,"bar returns while the mask is applied");wait([guard]{return !guard||!guard->isVisible();},"mask applied");require(!shownBar||!shownBar->isVisible(),"bar is gone after Apply");});}
void subject_canvas_preview(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){ready(p);require(bool(f.project.effectPreview),"refined subject preview is displayed in main canvas");const auto shown=f.project.canvas->viewportProvider(0,0,128,128,1);const auto original=SoftwareRenderer().render(f.before,0,0,128,128);require(shown.raster->rgba()!=original->rgba(),"real foreground inference changes canvas pixels");f.unchanged();});f.unchanged();}
void subject_preview_toggle(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){ready(p);auto* toggle=previewSwitch(p);require(toggle->isChecked()&&bool(f.project.effectPreview),"subject Preview initially enabled");toggle->setChecked(false);require(!f.project.effectPreview,"Preview off restores original main canvas immediately");toggle->setChecked(true);require(bool(f.project.effectPreview),"Preview on restores cached subject result");f.unchanged();});}
void subject_cancel(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){p.reject();f.unchanged();require(!f.project.effectPreview,"Cancel clears subject preview");});QTest::qWait(250);QApplication::processEvents();f.unchanged();require(!f.project.effectPreview,"completed cancelled worker cannot publish later");}
void subject_apply(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){ready(p);QPointer<QDialog> guard=&p;apply(p)->click();wait([guard]{return !guard||!guard->isVisible();},"source-size mask Apply completed");});const auto& layer=f.project.document->layers[0];require(layer.mask&&layer.mask->enabled&&f.project.maskSelected,"Apply enables mask and selects mask edit target");require(layer.raster==f.before.layers[0].raster&&layer.transform==f.before.layers[0].transform,"Apply retains original immutable raster and transform");require(layer.mask->raster->width==layer.raster->width&&layer.mask->raster->height==layer.raster->height&&f.project.history.undoCount()==1,"full-resolution subject mask is one undo edit");f.window.activateWindow();f.project.canvas->setFocus();QApplication::processEvents();trigger(f.window,"edit.undo");require(f.project.document==f.before,"subject Undo restores exact original");}
void subject_ranges(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){auto* quality=p.findChild<QComboBox*>("backgroundQuality");require(quality&&quality->count()==2&&quality->currentIndex()==0,"Basic/Advanced source quality controls");require(dynamic_cast<compositor::ui::CapsuleDropdown*>(quality),"Quality list uses the shared glass dropdown");int sliders=0;for(auto* slider:p.findChildren<QSlider*>()){++sliders;require(dynamic_cast<compositor::ui::OptionSlider*>(slider),"Advanced sliders use the shared option slider");}require(sliders==3,"Refine, Contrast and Shift Edge sliders");auto* refine=number(p,"Refine");auto* contrast=number(p,"Contrast");auto* shift=number(p,"Shift Edge");require(refine->property("minimum").toDouble()==0&&refine->property("maximum").toDouble()==40&&refine->property("value").toDouble()==12,"Refine source range and default");require(contrast->property("minimum").toDouble()==0&&contrast->property("maximum").toDouble()==100&&contrast->property("value").toDouble()==25,"Contrast source range and default");require(shift->property("minimum").toDouble()==-10&&shift->property("maximum").toDouble()==10&&shift->property("value").toDouble()==0,"Shift source range and default");});}
void subject_shift_step(){Fixture f(true);panel(f,"filter.subject","Remove Background",[&](QDialog& p){ready(p);auto* quality=p.findChild<QComboBox*>("backgroundQuality");require(quality,"background quality selector");quality->setCurrentIndex(1);auto* refine=number(p,"Refine");refine->setFocus();QTest::keyClick(refine,Qt::Key_Up,Qt::ShiftModifier);require(refine->property("value").toDouble()==22,"source Shift arrow uses ten ordinary refinement steps");});}
compositor::ui::ColorWell* endpointButton(QDialog& p,bool highlights=false){if(auto* well=dynamic_cast<compositor::ui::ColorWell*>(p.findChild<QWidget*>(highlights?"gradientMapHighlights":"gradientMapShadows")))return well;throw std::runtime_error("Gradient Map endpoint button");}
// The endpoint opens the modal Stroke Color window, so the body runs from a timer inside its event loop.
// The timer keeps ticking: without further events the offscreen platform can leave a closed window in that loop.
template<class Fn>void endpoint(Fixture& f,QDialog& p,Fn body){QTimer timer;timer.setInterval(10);std::exception_ptr failure;bool visited=false;QElapsedTimer elapsed;elapsed.start();QObject::connect(&timer,&QTimer::timeout,&f.window,[&]{if(visited)return;QPointer<QColorDialog> found=qobject_cast<QColorDialog*>(QApplication::activeModalWidget());if(!found){if(elapsed.elapsed()<30000)return;timer.stop();failure=std::make_exception_ptr(std::runtime_error("endpoint color window not found"));return;}visited=true;try{body(*found);}catch(...){failure=std::current_exception();}if(found&&found->isVisible())found->reject();});timer.start();endpointButton(p)->click();timer.stop();if(failure)std::rethrow_exception(failure);require(visited,"actual endpoint color window visited");}
void gradient_picker_app(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){require(picker.windowTitle()=="Shadows Color"&&picker.options()==QColorDialog::ColorDialogOptions()&&picker.currentColor()==QColor(Qt::black),"endpoint opens the Stroke Color window on its current color");f.unchanged();});});}
void gradient_working_cancel(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);const auto original=f.visible();endpoint(f,p,[&](QColorDialog& picker){picker.setCurrentColor(Qt::red);wait([&]{return f.visible()!=original;},"working endpoint previews on actual canvas");f.unchanged();picker.reject();});wait([&]{return f.visible()==original;},"endpoint Cancel restores original preview");require(endpointButton(p)->color().name()=="#000000","Cancel restores source endpoint value");});f.unchanged();}
void gradient_working_apply(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){picker.setCurrentColor(Qt::red);picker.accept();});ready(p);require(endpointButton(p)->color().name()=="#ff0000","picker Apply retains endpoint value");f.unchanged();QPointer<QDialog> guard=&p;apply(p)->click();wait([guard]{return !guard||!guard->isVisible();},"Gradient Map Apply completed");});require(f.project.document->layers[0].raster!=f.before.layers[0].raster&&f.project.history.undoCount()==1,"parent Apply commits one source image edit");trigger(f.window,"palette.foreground");for(auto* widget:f.window.findChildren<QWidget*>())if(auto* picker=dynamic_cast<PaletteDialog*>(widget);picker&&picker->isVisible()){require(picker->color().hex()=="000000","endpoint does not alter foreground palette");picker->reject();}}
void gradient_parent_cancel(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){QPointer<QColorDialog> guard=&picker;picker.setCurrentColor(Qt::red);p.reject();wait([guard]{return !guard||!guard->isVisible();},"parent Cancel closes endpoint picker");});});f.unchanged();}
void gradient_parent_apply(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){QPointer<QColorDialog> pickerGuard=&picker;picker.setCurrentColor(Qt::red);ready(p);QPointer<QDialog> panelGuard=&p;apply(p)->click();wait([panelGuard]{return !panelGuard||!panelGuard->isVisible();},"parent Apply with open endpoint completes");require(!pickerGuard||!pickerGuard->isVisible(),"parent Apply closes endpoint picker");});});require(f.project.history.undoCount()==1&&f.project.document->layers[0].raster->pixel(64,64).r>128,"parent Apply keeps working red endpoint");}
void gradient_picker_tools(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){bool screen=false,custom=false;for(auto* button:picker.findChildren<QPushButton*>()){const auto text=button->text().remove('&');screen|=text=="Pick Screen Color";custom|=text=="Add to Custom Colors";}require(screen&&custom,"screen sampling and custom colors are available for an endpoint");picker.accept();});require(endpointButton(p)->color()==QColor(Qt::black),"confirming without a change keeps the endpoint");});f.unchanged();}
void gradient_endpoint_exclusion(){Fixture f;panel(f,"adjust.gradient_map","Gradient Map",[&](QDialog& p){ready(p);endpoint(f,p,[&](QColorDialog& picker){picker.setCurrentColor(Qt::red);endpointButton(p,true)->click();require(picker.isVisible()&&QApplication::activeModalWidget()==&picker&&picker.windowTitle()=="Shadows Color"&&picker.currentColor()==QColor(Qt::red),"existing endpoint picker excludes opening another endpoint");});});}
}
// Runs one of the modal Canvas/Image Size dialogs: the body drives it while its event loop runs, and must close it.
template<class Fn>void sizeDialog(Fixture& f,const char* command,const char* objectName,Fn body){
 bool visited=false;std::exception_ptr failure;
 QTimer::singleShot(0,&f.window,[&]{auto* dialog=f.window.findChild<QDialog*>(objectName);if(!dialog||!dialog->isVisible())return;visited=true;try{body(*dialog);}catch(...){failure=std::current_exception();dialog->reject();}});
 trigger(f.window,command);require(visited,"size dialog opened");if(failure)std::rethrow_exception(failure);
}
template<class T>T& child(QDialog& dialog,const char* name){auto* result=dialog.findChild<T*>(name);require(result,name);return *result;}
void requireModernStyle(QDialog& dialog){
 require(dialog.property("glassDialog").toBool(),"size dialog uses the glass surface");
 for(auto* box:dialog.findChildren<QComboBox*>())require(dynamic_cast<ui::CapsuleDropdown*>(box),"size dialog lists are capsule dropdowns");
 for(auto* spin:dialog.findChildren<QDoubleSpinBox*>()){
  require(spin->property("numberField").toBool()&&spin->buttonSymbols()==QAbstractSpinBox::NoButtons&&spin->height()==ui::layer_panel::controlHeight+2&&spin->width()==ui::layer_panel::sizeFieldWidth,"size fields are compact number fields");
  const double value=spin->value();spin->setValue(spin->minimum());auto* text=spin->findChild<QLineEdit*>();require(text&&text->fontMetrics().horizontalAdvance(text->text())<=text->width()-4,"size field shows its longest value");spin->setValue(value);
 }
 auto* buttons=dialog.findChild<QDialogButtonBox*>();require(buttons,"size dialog buttons");auto* ok=buttons->button(QDialogButtonBox::Ok);auto* cancel=buttons->button(QDialogButtonBox::Cancel);
 require(ok->property("dialogPill").toBool()&&ok->property("primary").toBool()&&ok->isDefault()&&cancel->property("dialogPill").toBool()&&!cancel->property("primary").toBool(),"size dialog buttons are capsules with a primary default OK");
}
void document_size_dialogs(){
 Fixture f;
 sizeDialog(f,"canvas.size","canvasSizeDialog",[&](QDialog& d){
  requireModernStyle(d);require(!d.findChild<QPushButton*>("canvasSizeFillColor"),"canvas fill color is a color well");
  auto& well=child<QAbstractButton>(d,"canvasSizeFillColor");auto* color=dynamic_cast<ui::ColorWell*>(&well);require(color&&color->color()==QColor(Qt::white),"canvas fill starts white");
  bool picked=false;QTimer::singleShot(0,&d,[&]{for(auto* item:d.findChildren<QColorDialog*>())if(item->isVisible()){picked=item->windowTitle()=="Canvas extension color";item->setCurrentColor(Qt::red);item->accept();}});
  well.click();require(picked&&color->color()==QColor(Qt::red)&&child<QCheckBox>(d,"canvasSizeFill").isChecked(),"picking a fill color shows it and turns the fill on");
  child<QComboBox>(d,"canvasSizeAnchor").setCurrentIndex(0);auto& width=child<QDoubleSpinBox>(d,"documentSizeWidth");width.setFocus();width.selectAll();
  QTest::keyClicks(&width,"160");QTest::keyClick(&width,Qt::Key_Return);require(d.result()==QDialog::Accepted&&!d.isVisible(),"Enter accepts the size dialog");
 });
 require(f.project.document->width==160&&f.project.document->height==128&&f.project.history.undoCount()==1,"Canvas Size applies one edit");
 const auto resized=*f.project.document;
 sizeDialog(f,"canvas.image_size","imageSizeDialog",[&](QDialog& d){
  requireModernStyle(d);require(child<QCheckBox>(d,"documentSizeLocked").isChecked()&&child<QComboBox>(d,"imageSizeResampling").currentIndex()==2,"Image Size defaults");
  child<QDoubleSpinBox>(d,"documentSizeWidth").setValue(80);require(child<QDoubleSpinBox>(d,"documentSizeHeight").value()==64,"locked height follows width");
  QTest::keyClick(&d,Qt::Key_Escape);require(!d.isVisible(),"Escape closes the size dialog");
 });
 require(*f.project.document==resized&&f.project.history.undoCount()==1,"cancelled Image Size leaves the document alone");
 sizeDialog(f,"canvas.image_size","imageSizeDialog",[&](QDialog& d){
  child<QDoubleSpinBox>(d,"documentSizeWidth").setValue(80);d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
 });
 require(f.project.document->width==80&&f.project.document->height==64&&f.project.history.undoCount()==2,"Image Size applies one edit");
}
int main(int argc,char** argv){QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);QApplication app(argc,argv);const std::map<std::string,void(*)()> cases{{"subject_nonmodal",subject_nonmodal},{"subject_modern_style",subject_modern_style},{"subject_canvas_preview",subject_canvas_preview},{"subject_preview_toggle",subject_preview_toggle},{"subject_cancel",subject_cancel},{"subject_apply",subject_apply},{"subject_ranges",subject_ranges},{"subject_shift_step",subject_shift_step},{"gradient_picker_app",gradient_picker_app},{"gradient_working_cancel",gradient_working_cancel},{"gradient_working_apply",gradient_working_apply},{"gradient_parent_cancel",gradient_parent_cancel},{"gradient_parent_apply",gradient_parent_apply},{"gradient_picker_tools",gradient_picker_tools},{"gradient_endpoint_exclusion",gradient_endpoint_exclusion},{"document_size_dialogs",document_size_dialogs}};try{require(argc==2&&cases.contains(argv[1]),"provide named panel follow-up case");cases.at(argv[1])();std::printf("PASS %s\n",argv[1]);return 0;}catch(const std::exception& error){std::fprintf(stderr,"FAIL %s: %s\n",argc>1?argv[1]:"argument",error.what());return 1;}}
