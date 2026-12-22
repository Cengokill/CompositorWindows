#include "ui/MainWindow.h"
#include "ui/ExportProgressDialog.h"
#include "ui/LayerExportNames.h"
#include "ui/ImportActions.h"
#include "ui/WorkspaceDropQueue.h"
#include "imaging/cmyk.h"
#include "../cmyk/Fixtures.h"
#include "../cmyk/ProfileFixture.h"
#include "imaging/wic_codec.h"
#include "imaging/hdr_codec.h"
#include "imaging/gif_codec.h"
#include "persistence/ProjectStore.h"
#include "ui/LayerPanelWidgets.h"
#include "ui/ToolbarControls.h"
#include <QApplication>
#include <QAction>
#include <QColorDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <iostream>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>
using namespace compositor;
namespace {
void require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
Document blank(int width,int height){Document d;d.id=newId();d.width=width;d.height=height;return d;}
QAction* exportAction(MainWindow& window){for(auto* action:window.findChildren<QAction*>())if(action->text().contains("Export Image")){require(action->isEnabled(),"Export action disabled before test");return action;}throw std::runtime_error("Export action absent");}
QByteArray read(const QString& path){QFile file(path);require(file.open(QIODevice::ReadOnly),"Cannot read native export evidence");return file.readAll();}
void drive(MainWindow& window,const std::function<void()>& callback){
    std::exception_ptr error;QElapsedTimer elapsed;elapsed.start();QTimer timer;timer.setInterval(10);
    QObject::connect(&timer,&QTimer::timeout,&window,[&]{try{if(elapsed.elapsed()>15000)throw std::runtime_error("Native export dialog timed out");callback();}catch(...){error=std::current_exception();timer.stop();for(auto*widget:QApplication::topLevelWidgets())if(auto*dialog=qobject_cast<QDialog*>(widget))dialog->reject();}});
    timer.start();exportAction(window)->trigger();timer.stop();if(error)std::rethrow_exception(error);
}
template<class T>T* control(QDialog* dialog,const char* name){auto* result=dialog->findChild<T*>(name);require(result,"Missing actual export control");return result;}
ui::ColorWell* well(QDialog* dialog){auto* result=dynamic_cast<ui::ColorWell*>(control<QAbstractButton>(dialog,"exportMatte"));require(result,"Background is not the shared color well");return result;}
Transform exact(double x,double y,double width,double height){Transform t{x,y,width,height};t.sampling=Transform::Sampling::Nearest;return t;}
Layer solid(const char* name,Transform transform,Pixel color){Layer layer;layer.id=newId();layer.name=name;layer.transform=transform;layer.raster=Raster::filled(int(transform.width),int(transform.height),color);return layer;}
QTreeWidgetItem* layerItem(MainWindow& window,const std::string& id){auto* tree=window.findChild<QTreeWidget*>("layersTree");require(tree,"Layer tree exists");for(QTreeWidgetItemIterator it(tree);*it;++it)if((*it)->data(0,Qt::UserRole).toString().toStdString()==id)return *it;throw std::runtime_error("Layer row missing");}
// Selects `ids` in the Layers panel, opens the context menu on the first one and chooses `entry`, as a user would.
// `modal` runs on a timer for everything the entry then shows (confirmations, the summary).
void chooseLayerMenuEntry(MainWindow& window,const std::vector<std::string>& ids,const QString& entry,const std::function<void()>& modal){
    window.show();QApplication::processEvents();
    auto* tree=window.findChild<QTreeWidget*>("layersTree");require(tree,"Layer tree exists");tree->clearSelection();
    for(const auto& id:ids)layerItem(window,id)->setSelected(true);
    QApplication::processEvents();
    std::exception_ptr error;QElapsedTimer elapsed;elapsed.start();bool chosen=false;QTimer timer;timer.setInterval(10);
    const auto abandon=[&]{timer.stop();for(auto* widget:QApplication::topLevelWidgets()){if(auto* dialog=qobject_cast<QDialog*>(widget))dialog->reject();else if(auto* menu=qobject_cast<QMenu*>(widget))menu->close();}};
    QObject::connect(&timer,&QTimer::timeout,&window,[&]{
        try{
            if(elapsed.elapsed()>20000)throw std::runtime_error("Layer export timed out");
            if(!chosen){
                for(auto* widget:QApplication::topLevelWidgets()){
                    auto* menu=qobject_cast<QMenu*>(widget);if(!menu||menu->objectName()!="layerContextMenu"||!menu->isVisible())continue;
                    // Liquid Glass like the menu bar: a frameless translucent window, the Mask submenu included.
                    const auto glass=[](QMenu* m){return m->testAttribute(Qt::WA_TranslucentBackground)&&(m->windowFlags()&Qt::FramelessWindowHint);};
                    require(glass(menu),"The layer menu is not Liquid Glass");
                    for(auto* child:menu->findChildren<QMenu*>())require(glass(child),"A layer submenu is not Liquid Glass");
                    for(auto* action:menu->actions())if(action->text()==entry){require(action->isEnabled(),"Layer export entry is disabled");chosen=true;
                        // Not from inside this timer slot: Qt delivers no timer events to nested loops started from one,
                        // and the entry opens modal dialogs that this timer must still answer.
                        QMetaObject::invokeMethod(menu,[action,menu]{action->trigger();menu->close();},Qt::QueuedConnection);return;}
                    throw std::runtime_error("Layer menu has no entry "+entry.toStdString());
                }
                return;
            }
            modal();
        }catch(...){error=std::current_exception();abandon();}
    });
    timer.start();emit tree->customContextMenuRequested(tree->visualItemRect(layerItem(window,ids.front())).center());timer.stop();
    if(error)std::rethrow_exception(error);require(chosen,"Layer menu entry was not chosen");
}
// Lets the dialog's animations run and paint for `ms`.
void settle(int ms){QElapsedTimer waited;waited.start();while(waited.elapsed()<ms){QApplication::processEvents();QThread::msleep(5);}}
bool isBlue(const QColor& color){return color.blue()>=150&&color.red()<=60&&color.blue()-color.red()>=100;}
QPoint inDialog(QWidget* dialog,QWidget* child,QPoint at){return child->mapTo(dialog,at);}
QMessageBox* shown(MainWindow& window,const char* name){auto* box=window.findChild<QMessageBox*>(name);return box&&box->isVisible()?box:nullptr;}
void press(QMessageBox* box,const char* text){for(auto* button:box->buttons())if(button->text()==text){button->click();return;}throw std::runtime_error(std::string("Message box has no button ")+text);}
void until(const std::function<bool()>& ready,const char* text){QElapsedTimer waited;waited.start();while(!ready()){QApplication::processEvents();require(waited.elapsed()<15000,text);QThread::msleep(5);}}
void imported(MainWindow& window){QApplication::processEvents();until([&]{auto* drops=ui::WorkspaceDropQueue::find(&window);auto* queue=ui::ImportQueue::find(&window);return (!drops||drops->idle())&&(!queue||queue->idle());},"Import did not finish");QApplication::processEvents();}
QString writeImage(const QTemporaryDir& directory,const QString& name,imaging::ImageFormat format){const auto path=directory.filePath(name);imaging::RgbaImage image{8,6,32,std::vector<uint8_t>(8*6*4,255)};imaging::ExportOptions options;options.format=format;imaging::WicCodec::encode(std::filesystem::path(path.toStdWString()),image,options);return path;}
QString writePsd(const QTemporaryDir& directory,const QString& name){std::vector<uint8_t> bytes{'8','B','P','S',0,1,0,0,0,0,0,0,0,3,0,0,0,1,0,0,0,1,0,8,0,3};bytes.insert(bytes.end(),14,0);bytes.insert(bytes.end(),{255,0,0});const auto path=directory.filePath(name);QFile file(path);require(file.open(QIODevice::WriteOnly)&&file.write(reinterpret_cast<const char*>(bytes.data()),qint64(bytes.size()))==qint64(bytes.size()),"PSD fixture");return path;}
QString tabTitle(MainWindow& window){auto* tabs=window.findChild<QTabWidget*>();require(tabs,"Project tabs exist");return tabs->tabText(tabs->currentIndex());}
QAction* command(MainWindow& window,const char* id){for(auto* action:window.findChildren<QAction*>())if(action->property("commandId").toString()==id)return action;throw std::runtime_error(std::string("Command absent ")+id);}
QString offered(MainWindow& window){return QDir::cleanPath(window.property("lastNativeSaveSuggestion").toString());}
QString inDownloads(const QString& name){return QDir::cleanPath(QDir(MainWindow::userDownloadsDirectory()).filePath(name));}
QString beside(const QString& source,const QString& name){return QDir::cleanPath(QFileInfo(source).dir().filePath(name));}
// Opens Export Image, returns the format it starts on, then saves as `pick` to `destination`. An empty destination
// cancels at the native picker, which still records where it would have started.
QString exportOnce(MainWindow& window,const QString& destination={},const char* pick=nullptr){
    window.setProperty("lastNativeSaveSuggestion",QString());window.setProperty("testNativeSavePath",destination);window.setProperty("nativePickerInProgress",destination.isEmpty());
    QString started;int stage=0;
    drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* format=control<QComboBox>(dialog,"exportFormat");auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);
        if(stage==0){started=format->currentText();if(pick)format->setCurrentIndex(format->findText(pick));stage=1;}else if(stage==1&&save->isEnabled()){stage=2;save->click();}});
    require(stage==2,"Export did not reach the destination picker");window.setProperty("nativePickerInProgress",false);window.setProperty("testNativeSavePath",QString());return started;
}
QString saveSuggestion(MainWindow& window){window.setProperty("lastNativeSaveSuggestion",QString());window.setProperty("testNativeSavePath",QString());window.setProperty("nativePickerInProgress",true);command(window,"file.save")->trigger();window.setProperty("nativePickerInProgress",false);return offered(window);}
QString storedFormat(){return QSettings().value("lastExportFormat").toString();}
}
int main(int argc,char**argv){
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);QApplication app(argc,argv);QTemporaryDir settings;
    QCoreApplication::setOrganizationName("CompositorExportTests");QCoreApplication::setApplicationName("IsolatedExportUi");
    QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    int passed=0,failed=0;auto test=[&](const char* name,const std::function<void()>& run){QSettings().remove("lastExportFormat");try{run();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception&error){++failed;std::cout<<"FAIL "<<name<<": "<<error.what()<<'\n';}};
    test("channel_pack_cancel",[]{MainWindow window(true);auto& project=window.addProject(blank(32,32));const auto before=project.document;int stage=0;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* format=control<QComboBox>(dialog,"exportFormat");auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");if(stage==0){format->setCurrentIndex(format->findText("Channel Pack"));control<QComboBox>(dialog,"exportChannelRed")->setCurrentIndex(1);stage=1;}else if(stage==1&&buttons->button(QDialogButtonBox::Save)->isEnabled()){require(dialog->property("readyExportPath").toString().endsWith(".png"),"Channel Pack did not prepare PNG");stage=2;buttons->button(QDialogButtonBox::Cancel)->click();}});require(stage==2&&project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Channel Pack cancel changed project");});
    test("png_settings_and_channel_pack",[]{MainWindow window(true);auto& project=window.addProject(blank(32,32));const auto before=project.document;int stage=0;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* format=control<QComboBox>(dialog,"exportFormat");auto* alpha=control<QCheckBox>(dialog,"exportPngTransparency");auto* interlace=control<QCheckBox>(dialog,"exportPngInterlaced");auto* matte=well(dialog);auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");auto* save=buttons->button(QDialogButtonBox::Save);
        if(stage==0){require(alpha->isChecked()&&!interlace->isChecked()&&!alpha->isHidden()&&!interlace->isHidden()&&!matte->isHidden()&&!matte->isEnabled()&&matte->color()==QColor(Qt::white),"Incorrect default PNG settings");alpha->setChecked(false);interlace->setChecked(true);require(!matte->isHidden()&&matte->isEnabled()&&!save->isEnabled(),"PNG settings did not activate the swatch and invalidate preview");stage=1;}
        else if(stage==1&&save->isEnabled()){const auto file=read(dialog->property("readyExportPath").toString());require(file.size()>29&&uint8_t(file[28])==1,"PNG preview is not interlaced");auto decoded=imaging::WicCodec::decode(std::filesystem::path(dialog->property("readyExportPath").toString().toStdWString()));require(decoded.image.pixels[0]==255&&decoded.image.pixels[3]==255,"PNG did not flatten transparent canvas on white");format->setCurrentIndex(format->findText("Channel Pack"));require(alpha->isHidden()&&interlace->isHidden(),"PNG options visible for Channel Pack");stage=2;}
        else if(stage==2&&save->isEnabled()){const auto file=read(dialog->property("readyExportPath").toString());require(file.size()>29&&file[28]==0,"PNG interlace leaked into Channel Pack");stage=3;buttons->button(QDialogButtonBox::Cancel)->click();}
    });require(stage==3&&project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"PNG settings changed project");});
    test("oversized_preflight",[]{MainWindow window(true);auto&project=window.addProject(blank(30000,30000));const auto before=project.document;bool message=false;Raster::resetMaterializationCount();drive(window,[&]{require(!window.findChild<QDialog*>("imageExportDialog"),"Oversized export opened renderer dialog");for(auto*box:window.findChildren<QMessageBox*>()){require(box->text().contains("100 megapixels"),"Oversized export error lost source limit");message=true;box->accept();}});require(message&&project.document==before&&!project.projectBusy&&project.history.undoCount()==0&&Raster::materializationCount()==0,"Oversized export changed project or allocated raster");});
    test("cancel_active_worker",[]{MainWindow window(true);auto&project=window.addProject(blank(10000,10000));const auto before=project.document;bool cancelled=false;int events=0;Raster::resetMaterializationCount();drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;++events;require(project.projectBusy,"Project editable during export");auto*label=control<QLabel>(dialog,"exportEncodedSize");if(label->text().startsWith("Encoding")&&dialog->property("readyExportPath").toString().isEmpty()){cancelled=true;control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();}});require(cancelled&&events>2&&!project.projectBusy&&project.document==before&&project.history.undoCount()==0&&Raster::materializationCount()==0,"Worker cancellation changed project or blocked GUI");});
    test("supersede_and_cancel_ready",[]{MainWindow window(true);auto&project=window.addProject(blank(1000,650));const auto before=project.document;int state=0;bool ready=false;drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto*buttons=control<QDialogButtonBox>(dialog,"exportButtons");if(state==0&&buttons->button(QDialogButtonBox::Save)->isEnabled()){auto old=dialog->property("readyExportGeneration").toULongLong();control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);auto*quality=control<QSlider>(dialog,"exportQuality");require(quality->minimum()==0&&quality->maximum()==100,"JPEG source quality range changed");quality->setValue(10);quality->setValue(100);quality->setValue(0);require(!buttons->button(QDialogButtonBox::Save)->isEnabled(),"Stale encoded result remained saveable");dialog->setProperty("oldGeneration",old);state=1;}else if(state==1&&buttons->button(QDialogButtonBox::Save)->isEnabled()){require(dialog->property("readyExportGeneration").toULongLong()>dialog->property("oldGeneration").toULongLong(),"Superseded generation published");require(dialog->property("readyExportPath").toString().endsWith(".jpg"),"JPEG result did not replace PNG");require(!control<QLabel>(dialog,"exportPreview")->pixmap().isNull(),"Bounded encoded preview missing");ready=true;buttons->button(QDialogButtonBox::Cancel)->click();}});require(ready&&project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Cancel-ready mutated source/history");});
    test("modern_style_for_every_format",[]{
        auto document=blank(32,32);
        MainWindow window(true);auto& project=window.addProject(document);const auto before=project.document;bool checked=false;
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||checked)return;checked=true;
            require(dialog->property("glassDialog").toBool(),"Export Image is not a Liquid Glass dialog");
            auto* format=control<QComboBox>(dialog,"exportFormat");auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");auto* matte=well(dialog);
            for(auto* list:dialog->findChildren<QComboBox*>())require(dynamic_cast<ui::CapsuleDropdown*>(list)&&list->property("glassPopup").toBool(),"An export list is not the shared glass dropdown");
            for(auto* button:dialog->findChildren<QPushButton*>())require(button->property("dialogPill").toBool(),"An export button is not a capsule");
            require(buttons->button(QDialogButtonBox::Save)->property("primary").toBool()&&!buttons->button(QDialogButtonBox::Cancel)->property("primary").toBool(),"Only Save is primary");
            for(const char* name:{"exportQuality","exportPreviewZoom"})require(dynamic_cast<ui::OptionSlider*>(control<QSlider>(dialog,name)),"An export slider is not the shared option slider");
            auto* quality=control<QSlider>(dialog,"exportQuality");quality->setValue(42);require(control<QLabel>(dialog,"exportQualityValue")->text()=="42","Quality value is not shown");
            auto* zoom=control<QSlider>(dialog,"exportPreviewZoom");zoom->setValue(150);require(control<QLabel>(dialog,"exportPreviewZoomValue")->text()=="150 %","Zoom value is not shown");
            for(int index=0;index<format->count();++index){format->setCurrentIndex(index);require(dynamic_cast<ui::ColorWell*>(control<QAbstractButton>(dialog,"exportMatte"))==matte&&matte->maximumWidth()==matte->sizeHint().width(),"The background well changed with the format");
                require(control<QLabel>(dialog,"exportQualityValue")->isVisibleTo(dialog)==(format->currentText()=="JPEG"),"JPEG quality row visibility changed");
                require(control<QPushButton>(dialog,"exportAnimatedPreview")->isVisibleTo(dialog)==(format->currentText()=="GIF"),"Animated preview visibility changed");}
            auto* result=control<QLabel>(dialog,"exportEncodedSize");require(result->text()=="Updating preview…"&&!result->property("glassFigure").toBool()&&result->fontInfo().pixelSize()==13,"A status is shown as a prominent figure");
            buttons->button(QDialogButtonBox::Cancel)->click();});
        require(checked&&project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Style check changed the project");
    });
    test("jpeg_swatch_and_prepared_size",[]{
        MainWindow window(true);auto& project=window.addProject(blank(64,64));const auto before=project.document;int stage=0;const QColor chosen(10,20,230);
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);auto* matte=well(dialog);
            if(stage==0){control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);require(matte->width()<=36&&!matte->accessibleName().isEmpty(),"JPEG background swatch is not accessible");stage=1;}
            else if(stage==1&&save->isEnabled()){
                require(control<QLabel>(dialog,"exportEncodedSize")->text()=="< 0.01 Mb","Small prepared file size not displayed in Mb");
                require(control<QLabel>(dialog,"exportEncodedSize")->fontInfo().pixelSize()==18&&control<QLabel>(dialog,"exportEncodedSizeCaption")->isVisibleTo(dialog),"The encoded size is not the prominent figure");
                QTimer accept;accept.setInterval(10);QObject::connect(&accept,&QTimer::timeout,&window,[&]{for(auto* widget:QApplication::topLevelWidgets())if(auto* colors=qobject_cast<QColorDialog*>(widget)){accept.stop();colors->setCurrentColor(chosen);colors->accept();}});accept.start();matte->click();accept.stop();
                require(matte->color()==chosen&&matte->accessibleDescription()==chosen.name()&&matte->toolTip()==chosen.name(),"Swatch did not reflect selected color");require(!save->isEnabled(),"Old JPEG remained saveable after background change");stage=2;
            }else if(stage==2&&save->isEnabled()){
                auto decoded=imaging::WicCodec::decode(std::filesystem::path(dialog->property("readyExportPath").toString().toStdWString()));const auto* p=decoded.image.pixels.data();require(std::abs(int(p[0])-chosen.red())<8&&std::abs(int(p[1])-chosen.green())<8&&std::abs(int(p[2])-chosen.blue())<8,"Prepared JPEG ignored background color");
                const auto generation=dialog->property("readyExportGeneration");QTimer reject;reject.setInterval(10);QObject::connect(&reject,&QTimer::timeout,&window,[&]{for(auto* widget:QApplication::topLevelWidgets())if(auto* colors=qobject_cast<QColorDialog*>(widget)){reject.stop();colors->setCurrentColor(Qt::red);colors->reject();}});reject.start();matte->click();reject.stop();
                require(matte->accessibleDescription()==chosen.name()&&save->isEnabled()&&dialog->property("readyExportGeneration")==generation,"Cancelled color selection changed the prepared result");stage=3;control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();
            }
        });require(stage==3&&project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"JPEG swatch test changed project");
    });
    test("jpeg_mode_preference_new_project",[]{
        QTemporaryDir output;MainWindow window(true);auto& first=window.addProject(blank(32,32));const auto before=first.document;int stage=0;
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* mode=control<QComboBox>(dialog,"exportJpegMode");auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);if(stage==0){control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);mode->setCurrentIndex(2);stage=1;}else if(stage==1&&save->isEnabled()){window.setProperty("testNativeSavePath",output.filePath("progressive.jpg"));stage=2;save->click();}});
        require(stage==2&&first.document==before&&first.history.undoCount()==0&&QSettings().value("jpegExportMode").toString()=="Progressive","JPEG mode not saved or project changed");
        const auto checkPreference=[&](MainWindow& owner){bool restored=false;
            drive(owner,[&]{auto* dialog=owner.findChild<QDialog*>("imageExportDialog");if(!dialog)return;control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);require(control<QComboBox>(dialog,"exportJpegMode")->currentText()=="Progressive","JPEG mode not restored");restored=true;control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();});require(restored,"Export dialog did not reopen");};
        auto& second=window.addProject(blank(32,32));checkPreference(window);require(second.history.undoCount()==0,"Preference check changed history");
        const auto projectPath=std::filesystem::path(output.filePath("saved.comp").toStdWString());ProjectStore store(makeWicProjectCodec());store.save(projectPath,*first.document,first.active);
        window.openPath(output.filePath("saved.comp"));checkPreference(window);QSettings().setValue("jpegExportMode","invalid");
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;require(control<QComboBox>(dialog,"exportJpegMode")->currentText()=="Standard","Invalid JPEG preference was not rejected");control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();});QSettings().remove("jpegExportMode");
    });
    test("encoded_size_matches_prepared_png",[]{
        auto d=blank(256,256);std::vector<uint8_t> samples(256*256*4);uint32_t state=0x12345678;for(size_t i=0;i<samples.size();i+=4){for(int c=0;c<3;++c){state=state*1664525u+1013904223u;samples[i+c]=uint8_t(state>>24);}samples[i+3]=255;}Layer layer;layer.id=newId();layer.name="Noise";layer.transform={0,0,256,256};layer.raster=Raster::fromRgba(256,256,samples.data(),1024);d.layers.push_back(layer);MainWindow window(true);window.addProject(d);bool done=false;
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");if(!buttons->button(QDialogButtonBox::Save)->isEnabled())return;const auto size=QFileInfo(dialog->property("readyExportPath").toString()).size();require(size>=10000,"PNG size fixture too small");require(control<QLabel>(dialog,"exportEncodedSize")->text()==QString::number(double(size)/1000000.,'f',2)+" Mb","Shown size does not match prepared PNG");done=true;buttons->button(QDialogButtonBox::Cancel)->click();});require(done,"Prepared PNG size not checked");
    });
    test("cancel_preserves_redo",[]{MainWindow window(true);auto& project=window.addProject(blank(32,32));project.history.begin("Resolution",project.document,project.active);project.document->resolution=144;project.history.end(project.document,project.active);auto undone=project.history.undo();require(bool(undone),"Could not prepare redo history");project.document=std::move(undone->document);const auto before=project.document;const auto count=project.history.undoCount();require(project.history.canRedo(),"Redo was not prepared");bool cancelled=false;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);control<QComboBox>(dialog,"exportJpegMode")->setCurrentIndex(2);cancelled=true;control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();});require(cancelled&&project.document==before&&project.history.undoCount()==count&&project.history.canRedo(),"Cancelled export changed history");auto redone=project.history.redo();require(redone&&redone->document&&redone->document->resolution==144,"Redo did not restore the edit after export");});
    test("jpeg_missing_destination_preserves_preferences",[]{QSettings().setValue("jpegExportMode","Standard");QSettings().setValue("jpegExportQuality",.85);MainWindow window(true);auto& project=window.addProject(blank(32,32));const auto before=project.document;window.setProperty("nativePickerInProgress",true);int stage=0;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);if(stage==0){control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);control<QComboBox>(dialog,"exportJpegMode")->setCurrentIndex(2);control<QSlider>(dialog,"exportQuality")->setValue(25);stage=1;}else if(stage==1&&save->isEnabled()){stage=2;save->click();}});require(stage==2&&project.document==before&&project.history.undoCount()==0&&QSettings().value("jpegExportMode").toString()=="Standard"&&QSettings().value("jpegExportQuality").toDouble()==.85,"Missing destination changed project or JPEG preferences");window.setProperty("nativePickerInProgress",false);QSettings().remove("jpegExportMode");});
    test("exact_encoded_file_save",[]{QTemporaryDir output;const auto destination=output.filePath(QString::fromUtf8("export-画像.jpg"));MainWindow window(true);auto&project=window.addProject(blank(128,128));const auto before=project.document;QByteArray expected;bool selected=false,submitted=false;drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||submitted)return;if(!selected){control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);control<QSlider>(dialog,"exportQuality")->setValue(31);selected=true;}auto*save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);if(save->isEnabled()){expected=read(dialog->property("readyExportPath").toString());submitted=true;window.setProperty("testNativeSavePath",destination);save->click();}});require(submitted&&!expected.isEmpty()&&read(destination)==expected,"Saved bytes differ from encoded preview file");require(QSettings().value("jpegExportQuality").toDouble()==.31,"JPEG quality was not retained on export");require(project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Export changed source/history");});
    test("gif_export_composites_and_preserves_timing",[]{
        QTemporaryDir output;const auto destination=output.filePath("animated.gif");auto d=blank(2,2);Layer animated;animated.id=newId();animated.transform={0,0,2,2};
        auto red=Raster::filled(2,2,{255,0,0,255}),blue=Raster::filled(2,2,{0,0,255,255});animated.raster=red;animated.animation=GifAnimation{{{red,70},{blue,130}},0};d.layers.push_back(animated);
        MainWindow window(true);auto& project=window.addProject(d);project.active=animated.id;const auto before=project.document;bool selected=false,saved=false;
        drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||saved)return;auto*format=control<QComboBox>(dialog,"exportFormat");if(!selected){const auto index=format->findText("GIF");require(index>=0,"GIF export format missing");format->setCurrentIndex(index);selected=true;return;}auto*save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);if(save->isEnabled()&&dialog->property("readyExportPath").toString().endsWith(".gif")){window.setProperty("testNativeSavePath",destination);saved=true;save->click();}});
        require(saved,"GIF export was not saved");auto decoded=imaging::decodeGif(std::filesystem::path(destination.toStdWString()));require(decoded.frames.size()==2&&decoded.frames[0].delayCentiseconds==7&&decoded.frames[1].delayCentiseconds==13,"GIF export frame timing changed");require(decoded.frames[0].image.pixels[0]==255&&decoded.frames[1].image.pixels[2]==255,"GIF output pixels changed");require(project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"GIF export mutated project history");
    });
    test("gif_animated_preview",[]{
        auto d=blank(2,2);Layer animated;animated.id=newId();animated.transform={0,0,2,2};
        auto red=Raster::filled(2,2,{255,0,0,255}),blue=Raster::filled(2,2,{0,0,255,255});animated.raster=red;animated.animation=GifAnimation{{{red,80},{blue,120}},0};d.layers.push_back(animated);
        MainWindow window(true);auto& project=window.addProject(d);const auto before=project.document;int stage=0;bool finished=false;
        drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||finished)return;auto*format=control<QComboBox>(dialog,"exportFormat");auto*play=control<QPushButton>(dialog,"exportAnimatedPreview");
            if(stage==0){require(!play->isVisible(),"GIF preview visible for PNG");format->setCurrentIndex(format->findText("GIF"));stage=1;}
            else if(stage==1&&play->isEnabled()){require(play->isVisible()&&dialog->property("animatedPreviewFrame").toInt()==0,"GIF preview not ready");play->click();require(play->text()=="Pause","GIF preview did not start");stage=2;}
            else if(stage==2&&dialog->property("animatedPreviewFrame").toInt()==1){auto*label=control<QLabel>(dialog,"exportPreview");require(!label->pixmap().isNull()&&label->pixmap().toImage().pixelColor(0,0).blue()>200,"Animated frame not displayed");play->click();require(play->text()=="Play","GIF preview did not pause");const auto width=label->pixmap().width();control<QSlider>(dialog,"exportPreviewZoom")->setValue(50);require(label->pixmap().width()<width,"Preview zoom did not update paused frame");format->setCurrentIndex(0);require(!play->isVisible()&&!play->isEnabled(),"GIF playback remained available after switching format");stage=3;}
            else if(stage==3){finished=true;control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Cancel)->click();}
        });require(finished&&project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Animated preview changed document or history");
    });
    test("jpeg_export_replaces_png_suffix",[]{QTemporaryDir output;const auto typed=output.filePath("photo.png");const auto expected=output.filePath("photo.jpg");MainWindow window(true);auto&project=window.addProject(blank(64,64));const auto before=project.document;QByteArray preview;bool submitted=false;drive(window,[&]{auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||submitted)return;control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);auto*save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);if(save->isEnabled()){preview=read(dialog->property("readyExportPath").toString());submitted=true;window.setProperty("testNativeSavePath",typed);save->click();}});require(submitted&&!preview.isEmpty()&&QFileInfo::exists(expected)&&read(expected)==preview,"JPEG export did not replace a PNG suffix");require(!QFileInfo::exists(typed),"JPEG export concatenated .jpg onto .png");require(project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Suffix replacement mutated the project");});
    test("pdf_export_scale_background_and_save",[]{
        // A 300 x 200 px canvas at 150 DPI is a 2 x 1.33 in page; 50% makes it 1 x 0.67 in, 150 x 100 px.
        QTemporaryDir output;const auto typed=output.filePath("sheet.png");const auto expected=output.filePath("sheet.pdf");
        auto document=blank(300,200);document.resolution=150;MainWindow window(true);auto&project=window.addProject(std::move(document));const auto before=project.document;
        QByteArray whiteFile,preview;int step=0;bool submitted=false;const QColor chosen(10,20,230);
        drive(window,[&]{
            auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||submitted)return;
            auto*format=control<QComboBox>(dialog,"exportFormat");auto*scale=control<QComboBox>(dialog,"exportScale");auto*matte=well(dialog);
            auto*page=control<QLabel>(dialog,"exportPageSize");auto*preview_=control<QLabel>(dialog,"exportPreview");auto*save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);
            if(step==0){
                require(format->count()==7&&format->itemText(6)=="PSD"&&format->itemText(5)=="Channel Pack"&&format->itemText(2)=="PDF"&&format->itemText(0)=="PNG"&&format->itemText(1)=="JPEG"&&format->itemText(3)=="TIFF"&&format->itemText(4)=="OpenEXR","Expected export formats in order");
                auto*quality=control<QSlider>(dialog,"exportQuality");
                require(!scale->isEnabled()&&!matte->isEnabled()&&page->isHidden()&&scale->isHidden()&&!quality->isVisibleTo(dialog),"PNG offered PDF-only or JPEG-only controls");
                format->setCurrentIndex(2);
                require(scale->isEnabled()&&matte->isEnabled()&&!page->isHidden()&&!scale->isHidden()&&!quality->isVisibleTo(dialog)&&scale->currentText()=="100%","PDF controls not offered");
                require(page->text()=="2 × 1.33 in at 150 DPI (300 × 200 px)","Page size not shown at 100%");
                scale->setCurrentIndex(1);require(page->text()=="1 × 0.67 in at 150 DPI (150 × 100 px)","Page size ignored the scale");
                require(!save->isEnabled(),"Stale encoded result remained saveable");step=1;
            }else if(step==1&&save->isEnabled()){
                const auto ready=dialog->property("readyExportPath").toString();require(ready.endsWith(".pdf"),"PDF result did not replace PNG");
                whiteFile=read(ready);require(whiteFile.startsWith("%PDF-")&&whiteFile.contains("/MediaBox [0 0 72.0000 48.0000]"),"Preview file is not a half-scale one-page PDF");
                const auto shown=preview_->pixmap();require(!shown.isNull()&&shown.width()==150&&shown.height()==100&&shown.toImage().pixelColor(0,0)==QColor(Qt::white),"PDF preview is not the white-backed scaled page");
                // QColorDialog::getColor blocks in a nested loop where this timer is not re-entered, so a second timer accepts it.
                QTimer accept;accept.setInterval(10);
                QObject::connect(&accept,&QTimer::timeout,&window,[&]{for(auto*widget:QApplication::topLevelWidgets())if(auto*colors=qobject_cast<QColorDialog*>(widget)){accept.stop();colors->setCurrentColor(chosen);colors->accept();}});
                accept.start();matte->click();accept.stop();
                step=3;
            }else if(step==3&&save->isEnabled()){
                const auto ready=dialog->property("readyExportPath").toString();preview=read(ready);
                require(preview!=whiteFile&&preview.contains("/MediaBox [0 0 72.0000 48.0000]"),"Background change did not re-encode the PDF");
                require(preview_->pixmap().toImage().pixelColor(0,0)==chosen,"PDF preview did not show the chosen background");
                submitted=true;window.setProperty("testNativeSavePath",typed);save->click();
            }
        });
        require(submitted&&QFileInfo::exists(expected)&&read(expected)==preview,"Saved PDF differs from the encoded preview file");require(!QFileInfo::exists(typed),"PDF export kept the typed .png name");
        require(project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"PDF export changed source/history");
    });
    test("pdf_export_cancel_keeps_destination",[]{
        QTemporaryDir output;const auto existing=output.filePath("existing.pdf");const QByteArray original("preserve original pdf");
        {QFile file(existing);require(file.open(QIODevice::WriteOnly),"Cannot create existing destination");file.write(original);}
        MainWindow window(true);auto&project=window.addProject(blank(200,120));const auto before=project.document;bool cancelled=false;
        drive(window,[&]{
            auto*dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||cancelled)return;
            control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(2);
            auto*buttons=control<QDialogButtonBox>(dialog,"exportButtons");
            if(buttons->button(QDialogButtonBox::Save)->isEnabled()&&dialog->property("readyExportPath").toString().endsWith(".pdf")){cancelled=true;buttons->button(QDialogButtonBox::Cancel)->click();}
        });
        require(cancelled&&read(existing)==original&&QDir(output.path()).entryList(QDir::Files).size()==1,"Cancelling a ready PDF export touched the destination");
        require(project.document==before&&!project.projectBusy&&project.history.undoCount()==0,"Cancelled PDF export changed source/history");
    });
    test("cmyk_export_generation_save_and_cancel",[]{
        cmyk_test::ProfileFile fixture;const auto profile=imaging::readCmykProfile(std::filesystem::path(fixture.path.toStdWString()));
        QTemporaryDir output;MainWindow window(true);auto d=blank(64,32);d.cmykProfile=profile;auto& project=window.addProject(d);const auto before=project.document;
        QByteArray expected;const auto destination=output.filePath("CMYK.tif");int stage=0;
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);
            if(stage==0){auto* mode=control<QComboBox>(dialog,"exportColorMode");require(!mode->isEnabled()&&mode->currentIndex()==0,"PNG did not default to RGB");control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(3);mode->setCurrentIndex(1);require(!save->isEnabled(),"RGB preview remained saveable after CMYK choice");stage=1;}
            else if(stage==1&&save->isEnabled()){expected=read(dialog->property("readyExportPath").toString());window.setProperty("testNativeSavePath",destination);stage=2;save->click();}
        });
        require(stage==2&&read(destination)==expected,"CMYK Save did not use prepared bytes");require(imaging::WicCodec::sourceCmykProfile(std::filesystem::path(destination.toStdWString()))->sha256==profile->sha256,"TIFF export lost CMYK profile");
        bool cancelled=false;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(1);control<QComboBox>(dialog,"exportColorMode")->setCurrentIndex(1);auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");if(buttons->button(QDialogButtonBox::Save)->isEnabled()){cancelled=true;buttons->button(QDialogButtonBox::Cancel)->click();}});
        require(cancelled&&project.document==before&&project.history.undoCount()==0&&!project.projectBusy&&read(destination)==expected,"Cancelled CMYK export changed document/destination");
    });
    test("cmyk_profile_menu_undo_noop_and_preference",[]{
        MainWindow window(true);auto& project=window.addProject(blank(64,32));auto* load=window.findChild<QAction*>("viewCmykProfile");auto* proof=window.findChild<QAction*>("viewCmykProof");require(load&&proof,"CMYK menu commands missing");
        cmyk_test::ProfileFile fixture;const auto file=fixture.path;
        auto choose=[&](bool cancel){window.setProperty("testCmykProfileCancel",cancel);window.setProperty("testCmykProfilePath",cancel?QString{}:file);load->trigger();window.setProperty("testCmykProfileCancel",false);window.setProperty("testCmykProfilePath",QString{});};
        choose(true);require(!project.document->cmykProfile&&project.history.undoCount()==0,"Profile picker Cancel changed history");choose(false);require(project.document->cmykProfile&&project.history.undoCount()==1,"Profile menu did not make one edit");
        const auto profile=project.document->cmykProfile;choose(false);require(project.history.undoCount()==1,"Same ICC profile created a no-op edit");
        proof->trigger();require(project.proofColors&&project.history.undoCount()==1,"Proof toggle changed history");proof->trigger();require(!project.proofColors,"Proof toggle did not restore normal view");
        project.document=project.history.undo()->document;require(!project.document->cmykProfile,"Undo lost original profile state");project.document=project.history.redo()->document;require(project.document->cmykProfile==profile,"Redo lost selected profile");
        const auto stored=QSettings().value("cmyk/fallbackBytes").toByteArray();require(stored.size()==qsizetype(profile->bytes.size()),"Accepted fallback preference missing");
        QTemporaryDir source;const auto unprofiled=source.filePath("fallback.psd");const auto bytes=cmyk_test::psd();{QFile file(unprofiled);require(file.open(QIODevice::WriteOnly),"Write fallback fixture");file.write(reinterpret_cast<const char*>(bytes.data()),qint64(bytes.size()));}
        MainWindow reopened(true);bool prompted=false;QTimer answer;answer.setInterval(10);QObject::connect(&answer,&QTimer::timeout,&reopened,[&]{if(auto* message=reopened.findChild<QMessageBox*>("missingCmykProfile")){prompted=true;message->done(QMessageBox::Cancel);}});answer.start();reopened.openPath(unprofiled);answer.stop();auto* name=reopened.findChild<QAction*>("viewCmykProfileName");require(!prompted&&name&&name->text().contains(QString::fromStdString(profile->name)),"Saved fallback was not restored in a new window import");
    });
    test("exr_export_preserves_highlights_and_corrects_suffix",[]{
        QTemporaryDir output;MainWindow window(true);auto d=blank(8,4);Layer layer;layer.id=newId();layer.name="HDR";layer.transform={0,0,8,4};auto pixels=makeDeep(8,4);for(int y=0;y<4;++y)for(int x=0;x<8;++x)pixels->setPixel(x,y,{2,1,.5f,1});layer.deep=pixels;layer.raster=rasterFromDeep(*pixels);d.layers={layer};auto& project=window.addProject(d);const auto before=project.document;
        window.setProperty("testNativeSavePath",output.filePath("bright.png"));bool saved=false;
        drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog||saved)return;control<QComboBox>(dialog,"exportFormat")->setCurrentIndex(4);require(!control<QSlider>(dialog,"exportQuality")->isEnabled()&&!well(dialog)->isEnabled(),"EXR enabled SDR quality/matte controls");auto* buttons=control<QDialogButtonBox>(dialog,"exportButtons");if(buttons->button(QDialogButtonBox::Save)->isEnabled()&&dialog->property("readyExportPath").toString().endsWith(".exr")){saved=true;buttons->button(QDialogButtonBox::Save)->click();}});
        auto result=imaging::decodeExr(std::filesystem::path(output.filePath("bright.exr").toStdWString()));require(saved&&result->pixel(7,0)[0]>1.99f&&!QFile::exists(output.filePath("bright.png")),"EXR export lost highlights or used wrong suffix");require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"EXR export mutated source/history");
    });
    test("layer_export_folder",[]{
        QTemporaryDir output;MainWindow window(true);
        auto lower=solid("logo - dark- v2",exact(4,4,2,2),{0,255,0,255});auto upper=solid("Logo / Dark: v2",exact(1,1,3,2),{255,0,0,255});
        auto device=solid("CON",exact(7,11,1,1),{0,0,255,255});auto clear=solid("Clear",exact(0,0,8,12),{0,0,0,0});
        auto d=blank(8,12);d.layers={lower,upper,device,clear};auto& project=window.addProject(d);const auto before=project.document;
        window.setProperty("testNativeExportFolder",output.path());bool summary=false;
        chooseLayerMenuEntry(window,{lower.id,upper.id,device.id,clear.id},QString::fromUtf8("Export Layers as PNGs\xE2\x80\xA6"),[&]{
            require(!shown(window,"layerExportReplace"),"Nothing existed yet, yet replacement was asked");
            if(auto* box=shown(window,"layerExportSummary")){require(box->text().contains("3 of 4")&&box->text().contains("Clear")&&!box->text().contains("cancelled"),"The summary does not say what was written and skipped");summary=true;box->accept();}
        });
        require(summary,"No summary for the empty layer");
        const auto names=QDir(output.path()).entryList({"*.png"},QDir::Files);require(QSet<QString>(names.begin(),names.end())==QSet<QString>{"Logo - Dark- v2.png","logo - dark- v2 2.png","Layer CON.png"},"Unexpected exported file names");
        const auto decode=[&](const char* name){return imaging::WicCodec::decode(std::filesystem::path(output.filePath(name).toStdWString())).image;};
        const auto topLayer=decode("Logo - Dark- v2.png"),bottomLayer=decode("logo - dark- v2 2.png"),reserved=decode("Layer CON.png");
        require(topLayer.width==3&&topLayer.height==2&&topLayer.pixels[0]==255&&topLayer.pixels[1]==0&&topLayer.pixels[3]==255,"The upper layer did not keep the name, or its pixels are wrong");
        require(bottomLayer.width==2&&bottomLayer.height==2&&bottomLayer.pixels[0]==0&&bottomLayer.pixels[1]==255&&bottomLayer.pixels[3]==255,"The duplicate name did not get the lower layer");
        require(reserved.width==1&&reserved.height==1&&reserved.pixels[2]==255,"The reserved name was not prefixed");
        auto* tree=window.findChild<QTreeWidget*>("layersTree");require(tree->selectedItems().size()==4,"Exporting changed the layer selection");
        require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"Layer export changed the project");
    });
    test("layer_export_replace_cancel",[]{
        QTemporaryDir output;MainWindow window(true);
        auto one=solid("One",exact(0,0,2,2),{255,0,0,255});auto two=solid("Two",exact(2,2,2,2),{0,255,0,255});
        auto d=blank(6,6);d.layers={one,two};auto& project=window.addProject(d);const auto before=project.document;
        const auto existing=output.filePath("One.png");{QFile file(existing);require(file.open(QIODevice::WriteOnly),"Cannot create the existing file");file.write("keep me");}
        window.setProperty("testNativeExportFolder",output.path());
        const auto entry=QString::fromUtf8("Export Layers as PNGs\xE2\x80\xA6");bool asked=false;
        chooseLayerMenuEntry(window,{one.id,two.id},entry,[&]{if(auto* box=shown(window,"layerExportReplace")){require(box->defaultButton()&&box->defaultButton()->text()=="Cancel"&&box->text().contains("One.png"),"Replacement is not cancel-by-default or does not name the file");asked=true;press(box,"Cancel");}});
        require(asked&&read(existing)=="keep me"&&!QFile::exists(output.filePath("Two.png")),"Cancelling the replacement wrote files");
        require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"Cancelled export changed the project");
        asked=false;chooseLayerMenuEntry(window,{one.id,two.id},entry,[&]{if(auto* box=shown(window,"layerExportReplace")){asked=true;press(box,"Replace");}});
        const auto replaced=imaging::WicCodec::decode(std::filesystem::path(existing.toStdWString())).image;
        require(asked&&replaced.width==2&&replaced.pixels[0]==255&&QFile::exists(output.filePath("Two.png"))&&!shown(window,"layerExportSummary"),"Replacing did not write both layers");
        require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"Replacing export changed the project");
    });
    test("layer_export_single",[]{
        QTemporaryDir output;MainWindow window(true);
        auto shape=solid("Shape",exact(1,2,2,3),{255,0,0,255});auto other=solid("Other",exact(0,0,1,1),{0,0,255,255});
        auto d=blank(6,8);d.layers={shape,other};auto& project=window.addProject(d);const auto before=project.document;
        const auto destination=output.filePath("shape.png");window.setProperty("testNativeSavePath",destination);
        chooseLayerMenuEntry(window,{shape.id},QString::fromUtf8("Export Layer as PNG\xE2\x80\xA6"),[]{});
        const auto exported=imaging::WicCodec::decode(std::filesystem::path(destination.toStdWString())).image;
        require(exported.width==2&&exported.height==3&&exported.pixels[0]==255&&exported.pixels[3]==255,"The single layer export is not the trimmed layer");
        require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"Single layer export changed the project");
    });
    test("export_progress_dialog_tiles",[]{
        MainWindow window(true);
        ui::ExportProgressDialog dialog(&window,"Export Layers as PNGs","Saving layer",5);
        int cancelled=0;dialog.setCancelHandler([&]{++cancelled;});dialog.show();dialog.setProgress(2,"Shape.png");settle(1000);
        // The application chrome must not wrap this dialog: the wrapper hid the children of the Qt progress dialog.
        require(!dialog.findChild<QWidget*>("dialogContent"),"The progress dialog was wrapped by the dialog chrome");
        auto* heading=dialog.findChild<QLabel*>("exportProgressHeading");auto* current=dialog.findChild<QLabel*>("exportProgressCurrent");auto* count=dialog.findChild<QLabel*>("exportProgressCount");
        auto* strip=dialog.findChild<QWidget*>("exportProgressStrip");auto* cancel=dialog.findChild<QPushButton*>("exportProgressCancel");
        require(heading&&current&&count&&strip&&cancel&&heading->isVisible()&&current->isVisible()&&strip->isVisible()&&cancel->isVisible(),"A progress control is missing or hidden");
        require(heading->text()=="Exporting layer 3 of 5"&&current->text()=="Shape.png"&&count->text()=="2 of 5 done"&&cancel->text()=="Cancel","Progress texts are wrong");
        require(cancel->property("pill").toBool(),"Cancel is not the capsule button");
        const auto image=dialog.grab().toImage();
        // Tiles are 44 px with 8 px gaps. The two written tiles are filled with the accent blue, the others are glass.
        const auto sample=[&](int tile){const auto at=inDialog(&dialog,strip,QPoint(tile*52+7,strip->height()-9));return image.pixelColor(at);};
        require(isBlue(sample(0))&&isBlue(sample(1)),"Written tiles are not filled with the accent blue");
        require(!isBlue(sample(3))&&!isBlue(sample(4)),"Waiting tiles are filled");
        // The surface behind the controls is opaque.
        require(image.pixelColor(QPoint(3,dialog.height()/2)).alpha()==255,"The progress window is not opaque");
        cancel->click();cancel->click();
        require(cancelled==1&&!cancel->isEnabled()&&cancel->text()=="Cancelling…","Cancel did not ask for a stop exactly once");
    });
    test("export_progress_dialog_bar",[]{
        MainWindow window(true);
        ui::ExportProgressDialog dialog(&window,"Export Image","Saving image",1);
        dialog.show();dialog.setProgress(0,"Photo.png");settle(400);
        auto* heading=dialog.findChild<QLabel*>("exportProgressHeading");auto* strip=dialog.findChild<QWidget*>("exportProgressStrip");
        require(heading&&strip&&heading->isVisible()&&heading->text()=="Saving image"&&dialog.findChild<QLabel*>("exportProgressCurrent")->text()=="Photo.png","Single export texts are wrong");
        // The sliding capsule is 35% of the bar wide, so a row through the bar always crosses some of it.
        const auto image=dialog.grab().toImage();bool capsule=false;const auto row=strip->height()/2;
        for(int x=0;x<strip->width();++x)capsule=capsule||isBlue(image.pixelColor(inDialog(&dialog,strip,QPoint(x,row))));
        require(capsule,"The sliding capsule is not drawn");
        dialog.finish(1);require(!dialog.isVisible(),"A single export did not close at once");
    });
    test("export_progress_dialog_skipped",[]{
        MainWindow window(true);
        ui::ExportProgressDialog dialog(&window,"Export Layers as PNGs","Saving layer",4);
        dialog.show();dialog.setProgress(0,"One.png");dialog.markSkipped(1);dialog.setProgress(3,"Four.png");settle(1000);
        auto* strip=dialog.findChild<QWidget*>("exportProgressStrip");require(strip,"The strip is missing");
        const auto image=dialog.grab().toImage();
        const auto sample=[&](int tile){return image.pixelColor(inDialog(&dialog,strip,QPoint(tile*52+7,strip->height()-9)));};
        // Tiles 0 and 2 were written; tile 1 was handled without a file and must not look like a success.
        require(isBlue(sample(0))&&isBlue(sample(2)),"Written tiles are not filled with the accent blue");
        require(!isBlue(sample(1)),"A tile for a layer that wrote nothing is filled like a success");
    });
    test("export_progress_dialog_long",[]{
        MainWindow window(true);
        // More files than tiles can show: the strip fills like a bar, in proportion to the files written.
        ui::ExportProgressDialog dialog(&window,"Export Layers as PNGs","Saving layer",200);
        dialog.show();dialog.setProgress(100,"Layer 101.png");settle(300);
        auto* strip=dialog.findChild<QWidget*>("exportProgressStrip");require(strip,"The strip is missing");
        const auto image=dialog.grab().toImage();const auto row=strip->height()/2;
        const auto at=[&](double share){return image.pixelColor(inDialog(&dialog,strip,QPoint(int(strip->width()*share),row)));};
        require(isBlue(at(0.2))&&isBlue(at(0.45)),"The first half of a long export is not filled");
        require(!isBlue(at(0.6))&&!isBlue(at(0.95)),"A long export is filled beyond the files written");
    });
    test("layer_export_names",[]{
        const auto stem=[](const QString& name){return ui::layerExportStem(name);};
        require(stem("Logo / Dark: v2")=="Logo - Dark- v2","Invalid characters are not replaced");
        require(stem("name. . ")=="name"&&stem("...")=="Layer"&&stem("   ")=="Layer"&&stem("")=="Layer","Trailing dots and spaces, or an empty name, are not handled");
        require(stem(".hidden")=="Layer .hidden","A leading dot is kept");
        require(stem("con")=="Layer con"&&stem("CON.txt")=="Layer CON.txt"&&stem("Lpt9")=="Layer Lpt9"&&stem("COM10")=="COM10"&&stem("Console")=="Console","Reserved device names are not prefixed exactly");
        require(stem(QString("a\tb\nc"))=="a-b-c","Control characters are kept");
        const auto longest=stem(QString(300,QLatin1Char('x')));require(longest.size()==120,"A long name is not cut to 120 characters");
        require(stem(QString(119,QLatin1Char('x'))+" tail")==QString(119,QLatin1Char('x')),"The cut does not drop the space it leaves at the end");
        // 119 characters then a surrogate pair: cutting at 120 would keep half of the pair.
        const auto pair=stem(QString(119,QLatin1Char('x'))+QString(QChar(0xD83D))+QChar(0xDE00));
        require(pair==QString(119,QLatin1Char('x')),"A surrogate pair is cut in half");
    });
    test("source_image_names_export_and_save",[]{QTemporaryDir input;const auto source=writeImage(input,QString::fromUtf8("été 画像.jpeg"),imaging::ImageFormat::Jpeg);MainWindow window(true);window.openPath(source);imported(window);
        require(tabTitle(window).contains(QString::fromUtf8("été 画像")),"The tab is not named after the image");
        require(exportOnce(window)=="JPEG","Export does not start on the source format");require(offered(window)==beside(source,QString::fromUtf8("été 画像.jpeg")),"Export does not start on the source file");
        exportOnce(window,{},"PNG");require(offered(window)==beside(source,QString::fromUtf8("été 画像.png")),"Another format does not keep the source name and folder");
        require(storedFormat().isEmpty(),"A cancelled export changed the remembered format");
        require(saveSuggestion(window)==beside(source,QString::fromUtf8("été 画像.comp")),"Save does not start beside the source image");});
    test("export_format_remembered_after_success",[]{QTemporaryDir input;const auto png=writeImage(input,"first.png",imaging::ImageFormat::Png);const auto other=writeImage(input,"second.png",imaging::ImageFormat::Png);const auto psd=writePsd(input,"third.psd");const auto vector=input.filePath("fourth.svg");QFile drawing(vector);require(drawing.open(QIODevice::WriteOnly)&&drawing.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"8\" height=\"6\"><rect width=\"8\" height=\"6\" fill=\"red\"/></svg>")>0,"SVG fixture");drawing.close();
        MainWindow window(true);window.openPath(png);imported(window);require(exportOnce(window,input.filePath("out.tif"),"TIFF")=="PNG","A PNG source does not start on PNG");
        require(storedFormat()=="TIFF","A completed export was not remembered");require(exportOnce(window)=="TIFF","The document forgot the format it was exported in");
        MainWindow next(true);next.addProject(blank(32,32));require(exportOnce(next)=="TIFF"&&offered(next)==inDownloads("Untitled.tif"),"A new document does not start on the remembered format");
        MainWindow fromPng(true);fromPng.openPath(other);imported(fromPng);require(exportOnce(fromPng)=="PNG","The source format does not win over the remembered one");
        MainWindow fromPsd(true);fromPsd.openPath(psd);imported(fromPsd);require(exportOnce(fromPsd)=="PSD"&&offered(fromPsd)==beside(psd,"third.psd"),"A PSD source does not start on PSD");
        MainWindow fromSvg(true);fromSvg.openPath(vector);imported(fromSvg);require(exportOnce(fromSvg)=="TIFF"&&offered(fromSvg)==beside(vector,"fourth.tif"),"An unsupported source format does not fall back to the remembered one");});
    test("saved_project_takes_over_naming",[]{QTemporaryDir input,output;const auto source=writeImage(input,"photo.png",imaging::ImageFormat::Png);const auto project=output.filePath("poster.comp");MainWindow window(true);window.openPath(source);imported(window);
        window.setProperty("testNativeSavePath",project);command(window,"file.save")->trigger();until([&]{return QFileInfo(project).isDir()&&tabTitle(window)=="poster.comp";},"Project save did not finish");
        exportOnce(window);require(offered(window)==inDownloads("poster.png"),"The saved project does not name the export");
        MainWindow reopened(true);reopened.openPath(project);exportOnce(reopened);require(offered(reopened)==inDownloads("poster.png"),"A reopened project kept the image source");});
    test("importing_keeps_the_document_source",[]{QTemporaryDir input;const auto first=writeImage(input,"first.png",imaging::ImageFormat::Png);const auto second=writeImage(input,"second.jpg",imaging::ImageFormat::Jpeg);
        MainWindow window(true);window.importSelectedImages({first,second});imported(window);require(exportOnce(window)=="PNG"&&offered(window)==beside(first,"first.png"),"A multi-file open does not start from its first image");
        window.importSelectedImages({second});imported(window);require(exportOnce(window)=="PNG"&&offered(window)==beside(first,"first.png"),"A later import replaced the source");
        MainWindow blankDocument(true);blankDocument.addProject(blank(32,32));blankDocument.importSelectedImages({second});imported(blankDocument);require(exportOnce(blankDocument)=="PNG"&&offered(blankDocument)==inDownloads("Untitled.png"),"An import into an existing document became its source");
        MainWindow dropped(true);dropped.receiveDropPaths({second});imported(dropped);require(exportOnce(dropped)=="JPEG"&&offered(dropped)==beside(second,"second.jpg"),"A dropped or command-line image was not remembered");});
    test("source_survives_editing",[]{QTemporaryDir input;const auto source=writeImage(input,"photo.jpg",imaging::ImageFormat::Jpeg);MainWindow window(true);window.openPath(source);imported(window);
        command(window,"layer.new")->trigger();command(window,"edit.undo")->trigger();command(window,"edit.redo")->trigger();require(exportOnce(window)=="JPEG"&&offered(window)==beside(source,"photo.jpg"),"Editing, undo or redo lost the source");});
    test("temporary_dropped_image_has_no_source",[]{MainWindow window(true);window.show();QApplication::processEvents();QImage image(7,5,QImage::Format_RGBA8888);image.fill(Qt::green);QMimeData mime;mime.setImageData(image);
        const QPoint middle(window.width()/2,window.height()/2);QDragEnterEvent enter(middle,Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&window,&enter);QDropEvent drop(middle,Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&window,&drop);require(drop.isAccepted(),"Image drop refused");imported(window);
        exportOnce(window);require(offered(window)==inDownloads("Untitled.png"),"A temporary dropped image became the source");});
    test("photoshop_source",[]{QTemporaryDir input;const auto path=writePsd(input,"layered.psd");
        MainWindow window(true);window.openPath(path);imported(window);require(exportOnce(window)=="PSD"&&offered(window)==beside(path,"layered.psd"),"A Photoshop document does not start from its file");});
    test("psd_layers_and_changes",[]{QTemporaryDir output;auto d=blank(16,12);auto title=solid("Title",exact(1,1,4,4),{0,0,0,255});title.text=TextContent{"Hi"};d.layers={solid("Back",exact(0,0,16,12),{10,20,30,255}),title};
        MainWindow window(true);auto& project=window.addProject(d);const auto before=project.document;const auto target=output.filePath("layers.psd");window.setProperty("testNativeSavePath",target);
        int stage=0;drive(window,[&]{auto* dialog=window.findChild<QDialog*>("imageExportDialog");if(!dialog)return;auto* format=control<QComboBox>(dialog,"exportFormat");auto* save=control<QDialogButtonBox>(dialog,"exportButtons")->button(QDialogButtonBox::Save);auto* changes=control<QLabel>(dialog,"exportChanges");
            if(stage==0){require(!changes->isVisibleTo(dialog),"The Changes row shows for PNG");require(format->findText("PSD")==format->count()-1,"PSD is not the last format");format->setCurrentIndex(format->findText("PSD"));
                require(changes->isVisibleTo(dialog)&&changes->text()==QString::fromUtf8("Text drawn as pixels: \xE2\x80\x9CTitle\xE2\x80\x9D"),"The Changes row does not name the text layer");
                require(!control<QComboBox>(dialog,"exportColorMode")->isEnabled()&&!control<QSlider>(dialog,"exportQuality")->isVisibleTo(dialog)&&!well(dialog)->isVisibleTo(dialog)&&!control<QComboBox>(dialog,"exportScale")->isVisibleTo(dialog),"PSD offers settings of other formats");stage=1;}
            else if(stage==1&&save->isEnabled()){require(dialog->property("readyExportPath").toString().endsWith(".psd"),"No PSD was prepared");stage=2;save->click();}});
        require(stage==2&&read(target).startsWith("8BPS"),"The PSD was not written");require(offered(window)==inDownloads("Untitled.psd")&&storedFormat()=="PSD","The PSD name or format was not kept");
        require(project.document==before&&project.history.undoCount()==0&&!project.projectBusy,"Exporting PSD changed the project");});
    test("channel_pack_stays_with_its_document",[]{QTemporaryDir output;MainWindow window(true);window.addProject(blank(32,32));exportOnce(window,output.filePath("pack.png"),"Channel Pack");
        require(exportOnce(window)=="Channel Pack","The document forgot Channel Pack");require(storedFormat().isEmpty(),"Channel Pack was remembered for other documents");
        MainWindow next(true);next.addProject(blank(32,32));require(exportOnce(next)=="PNG","A new document starts on Channel Pack");});
    test("missing_source_folder_keeps_the_name",[]{QTemporaryDir input;require(QDir(input.path()).mkdir("gone"),"Fixture folder");const auto source=writeImage(input,"gone/photo.png",imaging::ImageFormat::Png);MainWindow window(true);window.openPath(source);imported(window);
        require(QDir(input.filePath("gone")).removeRecursively(),"Fixture removal");require(saveSuggestion(window)==inDownloads("photo.comp"),"Save lost the image name");
        exportOnce(window);require(offered(window)==inDownloads("photo.png"),"Export lost the image name");});
    test("existing_project_is_not_offered",[]{QTemporaryDir input;const auto source=writeImage(input,"photo.png",imaging::ImageFormat::Png);require(QDir(input.path()).mkdir("photo.comp"),"Fixture folder");MainWindow window(true);window.openPath(source);imported(window);
        require(saveSuggestion(window)==beside(source,"photo 2.comp"),"Save offers an existing project");require(QDir(input.path()).mkdir("photo 2.comp"),"Fixture folder");require(saveSuggestion(window)==beside(source,"photo 3.comp"),"Save offers an existing numbered project");});
    test("save_picker_text_keeps_an_absolute_folder",[]{require(ui::saveFieldText("C:/pictures/photo.png")=="C:\\pictures\\photo.png","The picker loses the suggested folder");require(ui::saveFieldText("photo.comp")=="photo.comp"&&ui::saveFieldText("folder/photo.comp")=="photo.comp"&&ui::saveFieldText(QString()).isEmpty(),"A relative suggestion is not reduced to its name");});
    std::cout<<"Export UI "<<passed<<" passed, "<<failed<<" failed\n";return failed?1:0;
}
