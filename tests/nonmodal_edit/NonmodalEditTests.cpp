#include "ui/MainWindow.h"
#include "ui/LayerPanel.h"
#include "ui/EditPanelSession.h"
#include "ui/EditPanelPlacement.h"
#include "ui/VisualStyle.h"
#include "ui/LastFilterJob.h"
#include "core/DocumentExport.h"
#include "imaging/wic_codec.h"
#include "persistence/ProjectStore.h"
#include <QMessageBox>
#include "ui/AdjustmentAdvancedControls.h"
#include "effects/Adjustments.h"
#include "filters/PixelFilters.h"
#include "graphics/MaskSampling.h"
#include "render/ReduceNoiseFrames.h"
#include "ui/ReduceNoiseJob.h"
#include "core/DeepImage.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <tuple>
#include <QFormLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QSpinBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QInputDialog>
#include <QScreen>
#include <QSpinBox>
#include <QToolButton>
#include <QTreeWidget>
#include <QImage>
#include <QPixmap>
#include <QStyleOptionComboBox>
#include <QJsonDocument>
#include <QTest>
#include <QTemporaryDir>
#include <QTimer>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <array>
#include <map>

using namespace compositor;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class Fn>void wait(Fn predicate,const char* message,int ms=6000){QElapsedTimer elapsed;elapsed.start();while(!predicate()){if(elapsed.elapsed()>ms)throw std::runtime_error(message);QApplication::processEvents(QEventLoop::AllEvents,20);QTest::qWait(1);}}
QAction* action(MainWindow& window,const char* id){for(auto* value:window.findChildren<QAction*>())if(value->property("commandId")==id)return value;throw std::runtime_error(std::string("missing action ")+id);}
void trigger(MainWindow& window,const char* id){auto* value=action(window,id);require(value->isEnabled(),"requested action enabled");value->trigger();}
template<class T>T* control(QObject& owner,const char* name){for(auto* object:owner.findChildren<QObject*>())if(object->objectName()==name)if(auto* result=dynamic_cast<T*>(object))return result;throw std::runtime_error("named panel control");}
QDoubleSpinBox* field(QDialog& panel,const QString& name){for(auto* value:panel.findChildren<QDoubleSpinBox*>())if(value->accessibleName()==name)return value;throw std::runtime_error("named number field");}
QPushButton* apply(QDialog& panel){auto* buttons=panel.findChild<QDialogButtonBox*>();require(buttons,"panel buttons");auto* result=buttons->button(QDialogButtonBox::Apply);require(result,"panel Apply");return result;}
void ready(QDialog& panel){wait([&]{return apply(panel)->isEnabled();},"preview did not become ready");}
QCheckBox* preview(QDialog& panel){for(auto* box:panel.findChildren<QCheckBox*>())if(box->text()=="Preview")return box;throw std::runtime_error("source Preview checkbox is missing");}
Document fixture(Pixel pixel={80,100,120,255}){Document d;d.id="nonmodal-document";d.width=64;d.height=48;Layer l;l.id="pixels";l.name="Pixels";l.transform={16,12,32,24};l.raster=Raster::filled(32,24,pixel);d.layers={l};return d;}
struct Fixture {MainWindow window{true};EditorProject& project;Document before;
    explicit Fixture(Document d=fixture()):project(window.addProject(d)),before(std::move(d)){window.show();QApplication::processEvents();}
    Pixel visible(int x=30,int y=20){auto view=project.canvas->viewportProvider(0,0,64,48,1);require(bool(view.raster),"main canvas raster");return view.raster->pixel(x,y);}
    void unchanged(){require(project.document==before&&project.history.undoCount()==0&&!project.history.modified(),"draft changed canonical document/history");}
    void click(Point point){auto view=project.canvas->viewMapping().toView(point);QTest::mouseClick(project.canvas,Qt::LeftButton,{},QPoint(int(view.x),int(view.y)));QApplication::processEvents();}
};
template<class Fn>void panel(MainWindow& window,const char* command,const QString& title,Fn body){
    QEventLoop loop;QTimer poll;poll.setInterval(10);QElapsedTimer elapsed;elapsed.start();std::exception_ptr failure;bool visited=false;
    QObject::connect(&poll,&QTimer::timeout,&window,[&]{QPointer<QDialog> found;for(auto* candidate:window.findChildren<QDialog*>())if(candidate->isVisible()&&candidate->windowTitle()==title){found=candidate;break;}
        if(!found){if(elapsed.elapsed()<6000)return;poll.stop();failure=std::make_exception_ptr(std::runtime_error("owned editor panel did not open"));if(auto* modal=qobject_cast<QDialog*>(QApplication::activeModalWidget()))modal->reject();loop.quit();return;}
        poll.stop();visited=true;try{body(*found);}catch(...){failure=std::current_exception();}if(found&&found->isVisible())found->reject();loop.quit();});
    poll.start();QTimer::singleShot(0,&window,[&]{try{trigger(window,command);}catch(...){failure=std::current_exception();poll.stop();loop.quit();}});loop.exec();if(failure)std::rethrow_exception(failure);require(visited,"actual editor panel visited");QApplication::processEvents();
}
Pixel exposurePixel(const Document& doc,double amount){auto json=effects::defaultAdjustmentJson("Exposure");auto object=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();auto settings=object["exposureSettings"].toObject();settings["exposure"]=amount;settings["offset"]=0;settings["gamma"]=1;object["exposureSettings"]=settings;auto output=doc;output.layers[0].raster=effects::applyAdjustment(output.layers[0].raster,QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString());return SoftwareRenderer().render(output,0,0,64,48)->pixel(30,20);}
void adjustment_nonmodal(){Fixture f;panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){require(!QApplication::activeModalWidget()&&p.windowModality()==Qt::NonModal,"source adjustment panel is nonmodal");require(f.project.canvas->isEnabled(),"main canvas enabled during edit");f.unchanged();});f.unchanged();}
void chooseRimColor(QToolButton& swatch,const QColor& color,bool accept){
    bool opened=false;QTimer poll;poll.setInterval(10);QElapsedTimer elapsed;elapsed.start();
    QObject::connect(&poll,&QTimer::timeout,&swatch,[&]{
        if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){opened=true;picker->setCurrentColor(color);if(accept)picker->accept();else picker->reject();}
        else if(elapsed.elapsed()>5000){if(auto* modal=qobject_cast<QDialog*>(QApplication::activeModalWidget()))modal->reject();poll.stop();}
    });
    poll.start();swatch.click();poll.stop();require(opened,"rim color picker opens");
}
void rim_light_panel_geometry(){
    Fixture f;
    panel(f.window,"filter.rim_light","Rim Light",[&](QDialog& p){
        auto* count=control<QComboBox>(p,"rimLightCount");auto* active=control<QComboBox>(p,"rimActiveLight");auto* buttons=p.findChild<QDialogButtonBox*>();require(buttons,"rim panel buttons");
        QApplication::processEvents();const auto initial=p.size();const int initialGap=buttons->mapTo(&p,QPoint(0,0)).y()-preview(p)->mapTo(&p,QPoint(0,preview(p)->height())).y();
        for(int index:{1,2,1,0,1,0}){
            count->setCurrentIndex(index);QApplication::processEvents();
            if(p.size()!=initial)std::fprintf(stderr,"rim count=%d initial=%dx%d actual=%dx%d\n",index+1,initial.width(),initial.height(),p.width(),p.height());
            require(p.size()==initial,"rim panel size changes when choosing light count");
            const int gap=buttons->mapTo(&p,QPoint(0,0)).y()-preview(p)->mapTo(&p,QPoint(0,preview(p)->height())).y();require(gap<=initialGap+2,"rim panel adds empty vertical space");
            for(int selected=0;selected<=index;++selected){active->setCurrentIndex(selected);QApplication::processEvents();if(p.size()!=initial)std::fprintf(stderr,"rim selected=%d initial=%dx%d actual=%dx%d\n",selected+1,initial.width(),initial.height(),p.width(),p.height());require(p.size()==initial,"rim panel size changes when selecting a light");require(control<QToolButton>(p,QString("rimLightColor%1").arg(selected+1).toUtf8().constData())->isVisible(),"selected light controls remain visible");const int selectedGap=buttons->mapTo(&p,QPoint(0,0)).y()-preview(p)->mapTo(&p,QPoint(0,preview(p)->height())).y();require(selectedGap<=initialGap+2,"selecting a light adds empty vertical space");}
        }
        p.resize(initial.width()+70,initial.height()+50);QApplication::processEvents();const auto resized=p.size();count->setCurrentIndex(2);QApplication::processEvents();active->setCurrentIndex(0);QApplication::processEvents();require(p.size()==resized,"rim light changes override a manually resized panel");
        f.unchanged();
    });
    f.unchanged();require(!f.project.effectPreview,"rim Cancel clears overlay");
}
void rim_light_control_alignment(){
    Fixture f;
    panel(f.window,"filter.rim_light","Rim Light",[&](QDialog& p){
        auto* count=control<QComboBox>(p,"rimLightCount");auto* active=control<QComboBox>(p,"rimActiveLight");
        QApplication::processEvents();const auto initial=p.size();
        auto fits=[&](QComboBox* combo,const QString& text){QStyleOptionComboBox option;option.initFrom(combo);option.currentText=text;const auto edit=combo->style()->subControlRect(QStyle::CC_ComboBox,&option,QStyle::SC_ComboBoxEditField,combo);return edit.width()>=combo->fontMetrics().horizontalAdvance(text);};
        require(fits(count,"3")&&fits(active,"Light 3"),"compact light menu clips its text");
        count->setCurrentIndex(2);QApplication::processEvents();
        for(int light=1;light<=3;++light){
            active->setCurrentIndex(light-1);QApplication::processEvents();require(p.size()==initial,"compact menus changed panel size");
            const auto prefix=QString("Light %1 ").arg(light);auto* reference=field(p,prefix+"angle");QSlider* referenceSlider=nullptr;
            for(auto* slider:p.findChildren<QSlider*>())if(slider->accessibleName()==prefix+"angle slider")referenceSlider=slider;
            require(referenceSlider,"angle slider exists");reference->setValue(-180);auto* editor=reference->findChild<QLineEdit*>();require(editor&&editor->contentsRect().width()>=editor->fontMetrics().horizontalAdvance("-180"),"angle value is clipped");
            for(const auto& name:QStringList{prefix+"angle",prefix+"strength",prefix+"width",prefix+"choke","Glow"}){
                auto* spin=field(p,name);QSlider* slider=nullptr;for(auto* value:p.findChildren<QSlider*>())if(value->accessibleName()==name+" slider")slider=value;
                require(slider&&spin->isVisible()&&slider->isVisible(),"rim controls visible");
                require(spin->width()==reference->width()&&spin->mapTo(&p,QPoint()).x()==reference->mapTo(&p,QPoint()).x(),"rim value fields do not align");
                require(slider->width()==referenceSlider->width()&&slider->mapTo(&p,QPoint()).x()==referenceSlider->mapTo(&p,QPoint()).x(),"rim sliders do not align");
            }
        }
        require(count->width()<=count->fontMetrics().horizontalAdvance("3")+80,"light count menu is too wide");
        require(active->width()<=active->fontMetrics().horizontalAdvance("Light 3")+80,"active light menu is too wide");
        require(count->width()<active->width(),"count menu should be narrower than light names");
        f.unchanged();
    });
    f.unchanged();
}
void rim_light_lifecycle(){
    QImage input(QStringLiteral(COMPOSITOR_RIM_FIXTURE));require(!input.isNull(),"rim photo fixture");input=input.scaled(160,160,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    Document d;d.id="11111111-1111-4111-8111-111111111111";d.width=input.width();d.height=input.height();Layer layer;layer.id="22222222-2222-4222-8222-222222222222";layer.name="Photo";layer.transform={0,0,double(d.width),double(d.height)};layer.raster=Raster::fromRgba(d.width,d.height,input.constBits(),size_t(input.bytesPerLine()));auto layerMask=std::make_shared<GrayRaster>();layerMask->width=2;layerMask->height=2;layerMask->pixels={0,64,128,255};layer.mask=Mask{layerMask,false,false,Transform{2,3,40,40}};d.layers={layer};Fixture f(d);
    panel(f.window,"filter.rim_light","Rim Light",[&](QDialog& p){auto* swatch=control<QToolButton>(p,"rimLightColor1");require(swatch->size()==QSize(36,22),"rim swatch size");require(swatch->text().isEmpty(),"rim swatch text");require(swatch->styleSheet().contains(QColor::fromRgbF(1.f,.86f,.7f).name()),"rim swatch color");chooseRimColor(*swatch,QColor("#2164c8"),true);require(swatch->styleSheet().contains("#2164c8"),"rim swatch updates after choosing color");chooseRimColor(*swatch,QColor("#ff0000"),false);require(swatch->styleSheet().contains("#2164c8"),"rim swatch keeps color on picker Cancel");control<QComboBox>(p,"rimLightCount")->setCurrentIndex(2);p.reject();});f.unchanged();require(!f.project.effectPreview&&f.project.toolState.filterSettings.pixels.rimLight.count==1,"rim Cancel restores settings and clears overlay");
    auto replacement=Raster::filled(d.width,d.height,{30,30,30,255});
    panel(f.window,"filter.rim_light","Rim Light",[&](QDialog& p){wait([&]{return apply(p)->isEnabled();},"rim stale preview",120000);f.project.document->layers[0].raster=replacement;apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"rim stale Apply",120000);});
    require(f.project.document->layers[0].raster==replacement&&f.project.history.undoCount()==0&&!f.project.toolState.lastFilterKind,"rim stale result and settings discarded");f.project.document=d;
    std::vector<std::uint8_t> expected;
    panel(f.window,"filter.rim_light","Rim Light",[&](QDialog& p){wait([&]{return apply(p)->isEnabled();},"rim preview did not finish",120000);control<QComboBox>(p,"rimLightCount")->setCurrentIndex(1);field(p,"Light 2 strength")->setValue(75);auto* swatch=control<QToolButton>(p,"rimLightColor2");require(swatch->isVisible()&&swatch->size()==QSize(36,22)&&swatch->text().isEmpty(),"second rim swatch");chooseRimColor(*swatch,QColor("#2288cc"),true);require(swatch->styleSheet().contains("#2288cc"),"second rim swatch color");wait([&]{return apply(p)->isEnabled();},"rim second light preview",120000);require(bool(f.project.effectPreview),"rim preview available");expected=f.project.effectPreview->layers[0].raster->rgba();require(expected!=layer.raster->rgba(),"rim changes photo");f.unchanged();apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"rim Apply did not finish",120000);});
    require(f.project.history.undoCount()==1&&f.project.toolState.lastFilterKind==filters::Kind::RimLight&&!f.project.effectPreview,"rim Apply history and overlay");require(f.project.toolState.filterSettings.pixels.rimLight.count==2&&f.project.toolState.filterSettings.pixels.rimLight.lights[1].strength==75&&QColor::fromRgbF(f.project.toolState.filterSettings.pixels.rimLight.lights[1].color[0],f.project.toolState.filterSettings.pixels.rimLight.lights[1].color[1],f.project.toolState.filterSettings.pixels.rimLight.lights[1].color[2])==QColor("#2288cc"),"rim remembers settings after Apply");const auto applied=f.project.document;require(applied->layers[0].raster->rgba()==expected,"rim preview equals Apply");require(applied->layers[0].mask==layer.mask,"rim keeps placed mask");trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"rim redo");
    QTemporaryDir temp;require(temp.isValid(),"rim temporary directory");const auto root=std::filesystem::path(temp.path().toStdWString());ProjectStore store(makeWicProjectCodec());store.save(root/L"rim.comp",*applied,f.project.active);auto reopened=store.load(root/L"rim.comp");require(reopened.document.layers[0].raster->rgba()==expected,"rim save reopen pixels");auto rendered=SoftwareRenderer().render(reopened.document,0,0,d.width,d.height)->rgba();exportDocumentAtomic(reopened.document,root/L"rim.png");require(imaging::WicCodec::decode(root/L"rim.png").image.pixels==rendered,"rim PNG export pixels");
    trigger(f.window,"filter.last");wait([&]{return !f.project.projectBusy;},"rim Last Filter did not finish",120000);require(f.project.history.undoCount()==2,"rim Last Filter adds one history step");trigger(f.window,"edit.undo");require(f.project.document==applied,"rim Last Filter undo");
}
// A photo in a folder with a layer clipped to it and a layer above the folder.
Document volumetricFixture(){
    QImage input(QStringLiteral(COMPOSITOR_RIM_FIXTURE));require(!input.isNull(),"volumetric photo fixture");input=input.scaled(160,160,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    Document d;d.id=newId();d.width=input.width();d.height=input.height();
    Layer folder;folder.id=newId();folder.name="Folder";folder.group=true;
    Layer photo;photo.id=newId();photo.name="Photo";photo.parentId=folder.id;photo.transform={4,6,double(d.width-8),double(d.height-12)};
    photo.raster=Raster::fromRgba(input.width(),input.height(),input.constBits(),size_t(input.bytesPerLine()));
    auto layerMask=std::make_shared<GrayRaster>();layerMask->width=2;layerMask->height=2;layerMask->pixels={0,64,128,255};photo.mask=Mask{layerMask,false,false,Transform{2,3,40,40}};
    Layer tint;tint.id=newId();tint.name="Tint";tint.parentId=folder.id;tint.maskSourceId=photo.id;tint.transform=photo.transform;tint.raster=Raster::filled(8,8,{120,30,30,120});
    Layer top;top.id=newId();top.name="Top";top.transform={0,0,8,8};top.raster=Raster::filled(8,8,{0,0,255,255});
    d.layers={folder,photo,tint,top};return d;
}
void selectLayer(MainWindow& window,EditorProject& project,const std::string& id){project.active=id;project.selected={id};trigger(window,"tool.move");}
QPushButton* buttonsCancel(QDialog& p){auto* buttons=p.findChild<QDialogButtonBox*>();require(buttons,"panel buttons");return buttons->button(QDialogButtonBox::Cancel);}
QLabel* volumetricStatus(QDialog& p){return control<QLabel>(p,"filterPreviewStatus");}
void volumetric_light_lifecycle(){
    auto d=volumetricFixture();const auto photoId=d.layers[1].id;Fixture f(d);selectLayer(f.window,f.project,photoId);const auto before=*f.project.document;
    auto unchanged=[&]{require(f.project.document==before&&f.project.history.undoCount()==0,"volumetric draft changed the document or history");};
    // Cancel while the depth is being prepared: nothing partial is kept.
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        require(volumetricStatus(p)->text()=="Preparing depth…"&&!apply(p)->isEnabled()&&!control<QPushButton>(p,"volumetricExtractDepth")->isEnabled(),"preparation disables Apply and Extract Depth");
        require(buttonsCancel(p)->isEnabled(),"Cancel stays available while preparing");p.reject();});
    unchanged();require(!f.project.effectPreview,"Cancel during preparation leaves no preview");
    // A setting moved during the preparation is used once it finishes; clicking moves the light.
    std::vector<std::uint8_t> expected;
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        field(p,"Haze")->setValue(80);field(p,"Length")->setValue(60);
        require(volumetricStatus(p)->text()=="Preparing depth…","a setting does not restart the preparation");
        wait([&]{return apply(p)->isEnabled();},"volumetric preview did not finish",120000);
        require(control<QPushButton>(p,"volumetricExtractDepth")->isEnabled(),"Extract Depth ready with the depth model");
        const auto first=f.project.effectPreview;require(bool(first),"volumetric preview installed");unchanged();
        f.click({30,40});wait([&]{return apply(p)->isEnabled()&&f.project.effectPreview!=first;},"moving the light did not update the preview",120000);
        const auto& layer=*std::find_if(f.project.effectPreview->layers.begin(),f.project.effectPreview->layers.end(),[&](const Layer& l){return l.id==photoId;});
        expected=layer.raster->rgba();require(expected!=before.layers[1].raster->rgba()&&expected!=std::find_if(first->layers.begin(),first->layers.end(),[&](const Layer& l){return l.id==photoId;})->raster->rgba(),"light position changes the preview");
        unchanged();apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"volumetric Apply did not finish",120000);});
    require(f.project.history.undoCount()==1&&f.project.history.undoName()=="Volumetric Light"&&!f.project.effectPreview,"volumetric Apply is one step");
    const auto& remembered=f.project.toolState.filterSettings.pixels.volumetric;
    require(remembered.haze==80&&remembered.length==60&&remembered.center&&std::abs(remembered.center->x-30)<1&&std::abs(remembered.center->y-40)<1&&f.project.toolState.lastFilterKind==filters::Kind::VolumetricLight,"volumetric settings remembered after Apply");
    const auto applied=f.project.document;require(applied->layers[1].raster->rgba()==expected,"volumetric preview equals Apply");require(applied->layers[1].mask==before.layers[1].mask,"volumetric keeps the layer mask");
    trigger(f.window,"edit.undo");require(f.project.document==before,"volumetric undo");trigger(f.window,"edit.redo");require(f.project.document==applied,"volumetric redo");
    // Last Filter repeats it as one more step.
    trigger(f.window,"filter.last");
    // The progress window shows what it is doing and its moving bar, not an empty frame.
    wait([&]{auto* box=f.window.findChild<QDialog*>("lastFilterProgress");return box&&box->isVisible();},"Last Filter progress window did not appear",120000);
    {auto* box=f.window.findChild<QDialog*>("lastFilterProgress");auto* heading=box->findChild<QLabel*>("exportProgressHeading");auto* strip=box->findChild<QWidget*>("exportProgressStrip");
     require(heading&&heading->isVisible()&&heading->text()=="Applying the last filter"&&strip&&strip->isVisible()&&strip->width()>100&&box->findChild<QPushButton*>("exportProgressCancel")->isVisible(),"Last Filter progress window shows its heading, bar and Cancel");}
    wait([&]{return !f.project.projectBusy;},"volumetric Last Filter did not finish",120000);
    require(f.project.history.undoCount()==2,"volumetric Last Filter adds one step");trigger(f.window,"edit.undo");require(f.project.document==applied,"volumetric Last Filter undo");
    // A model Last Filter cannot load is an error, not a silently different result.
    {
        QString reported;QTimer dismiss;dismiss.setInterval(10);
        QObject::connect(&dismiss,&QTimer::timeout,&f.window,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){reported=box->text();box->accept();}});
        f.window.setProperty("testDepthModelPath","missing-depth-model.onnx");dismiss.start();trigger(f.window,"filter.last");
        wait([&]{return !reported.isEmpty()||f.project.history.undoCount()!=1;},"Last Filter without the depth model did not end",120000);
        dismiss.stop();f.window.setProperty("testDepthModelPath",QVariant());
        require(reported=="Local depth model is missing"&&!f.project.projectBusy&&f.project.document==applied&&f.project.history.undoCount()==1,"Last Filter reports an unavailable model and leaves the layer unchanged");
    }
    trigger(f.window,"edit.undo");require(f.project.document==before,"back to the original");
    // The light starts on the brightest area unless a click placed it during the preparation.
    const auto found=filters::volumetricBrightestPoint(*before.layers[1].raster);
    const Point brightest=before.layers[1].transform.fromUnit({found.x/before.layers[1].raster->width,found.y/before.layers[1].raster->height});
    for(const bool clicks:{false,true}){
        const Point placed=clicks?Point{50,60}:brightest;
        panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
            if(clicks){require(volumetricStatus(p)->text()=="Preparing depth…","still preparing before the click");f.click(placed);}
            wait([&]{return apply(p)->isEnabled();},"volumetric preview for the light start",120000);
            apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"volumetric Apply for the light start",120000);});
        const auto center=f.project.toolState.filterSettings.pixels.volumetric.center;
        require(center&&std::abs(center->x-placed.x)<1&&std::abs(center->y-placed.y)<1,"volumetric light start, or the click made while preparing");
        trigger(f.window,"edit.undo");require(f.project.document==before,"undo the light start check");
    }
    // A changed source is not extracted.
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        wait([&]{return apply(p)->isEnabled();},"volumetric preview for stale source",120000);
        auto changed=*f.project.document;changed.layers[1].raster=Raster::filled(4,4,{9,9,9,255});f.project.document=changed;
        control<QPushButton>(p,"volumetricExtractDepth")->click();QApplication::processEvents();
        require(p.isVisible()&&volumetricStatus(p)->text().startsWith("The source layer changed"),"changed source keeps the panel open");
        require(f.project.document->layers.size()==4,"changed source inserts nothing");f.project.document=before;p.reject();});
    // Extract Depth: one step, an opaque Depth layer above the clipped stack, at the source's size and place.
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        wait([&]{return control<QPushButton>(p,"volumetricExtractDepth")->isEnabled();},"Extract Depth did not become ready",120000);
        control<QPushButton>(p,"volumetricExtractDepth")->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Extract Depth did not close the panel",120000);});
    const auto extracted=f.project.document;
    require(extracted->layers.size()==5&&f.project.history.undoCount()==1&&f.project.history.undoName()=="Extract Depth","Extract Depth is one step");
    const auto& depth=extracted->layers[3];
    require(depth.name=="Depth"&&f.project.active==depth.id&&depth.parentId==before.layers[1].parentId&&depth.transform==before.layers[1].transform&&!depth.mask&&depth.maskSourceId.empty(),"Depth layer active, in the folder, at the source placement, without the mask");
    require(depth.raster->width==before.layers[1].raster->width&&depth.raster->height==before.layers[1].raster->height,"Depth at the source resolution");
    bool opaque=true,gray=true,varies=false;const auto first=depth.raster->pixel(0,0);
    for(int y=0;y<depth.raster->height;++y)for(int x=0;x<depth.raster->width;++x){const auto q=depth.raster->pixel(x,y);opaque&=q.a==255;gray&=q.r==q.g&&q.g==q.b;varies|=q.r!=first.r;}
    require(opaque&&gray&&varies,"Depth is an opaque gray map");
    require(extracted->layers[1]==before.layers[1]&&extracted->layers[2]==before.layers[2]&&extracted->layers[2].maskSourceId==before.layers[1].id,"source and clipped stack unchanged");
    require(extracted->layers[4]==before.layers[3],"layer above the folder unchanged");
    trigger(f.window,"edit.undo");require(f.project.document==before&&f.project.active==photoId,"Extract Depth undo");trigger(f.window,"edit.redo");require(f.project.document==extracted,"Extract Depth redo");
    QTemporaryDir temp;require(temp.isValid(),"volumetric temporary directory");const auto root=std::filesystem::path(temp.path().toStdWString());
    ProjectStore store(makeWicProjectCodec());store.save(root/L"depth.comp",*extracted,f.project.active);auto reopened=store.load(root/L"depth.comp");
    require(reopened.document.layers.size()==5&&reopened.document.layers[3].raster->rgba()==depth.raster->rgba()&&reopened.document.layers[3].name=="Depth"&&reopened.document.layers[2].maskSourceId==before.layers[1].id,"Depth save and reopen");
    const auto rendered=SoftwareRenderer().render(reopened.document,0,0,d.width,d.height)->rgba();exportDocumentAtomic(reopened.document,root/L"depth.png");
    require(imaging::WicCodec::decode(root/L"depth.png").image.pixels==rendered&&rendered==SoftwareRenderer().render(*extracted,0,0,d.width,d.height)->rgba(),"Depth export matches the document");
}
std::uint64_t peakWorkingSet(){PROCESS_MEMORY_COUNTERS counters{};counters.cb=sizeof(counters);return GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof(counters))?counters.PeakWorkingSetSize:0;}
void volumetric_light_large_image(){
    // 24 megapixels, beyond BiRefNet's direct budget: the subject and depth use an analysis copy.
    QImage input(QStringLiteral(COMPOSITOR_RIM_FIXTURE));require(!input.isNull(),"volumetric photo fixture");input=input.scaled(6000,4000,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    auto d=fixture();d.width=6000;d.height=4000;d.layers[0].transform={0,0,6000,4000};d.layers[0].raster=Raster::fromRgba(6000,4000,input.constBits(),size_t(input.bytesPerLine()));input=QImage();Fixture f(d);
    QElapsedTimer timer;
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        timer.start();wait([&]{return apply(p)->isEnabled();},"large volumetric preview did not finish",300000);std::printf("24MP preparation+first preview ms=%lld\n",timer.elapsed());
        timer.restart();field(p,"Haze")->setValue(30);wait([&]{return apply(p)->isEnabled();},"large slider preview",300000);std::printf("24MP haze slider preview ms=%lld\n",timer.elapsed());
        timer.restart();f.click({1500,1000});wait([&]{return apply(p)->isEnabled();},"large light move preview",300000);std::printf("24MP light move preview ms=%lld\n",timer.elapsed());
        timer.restart();apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"large volumetric Apply",300000);std::printf("24MP apply ms=%lld\n",timer.elapsed());});
    require(f.project.history.undoCount()==1&&f.project.document->layers[0].raster->width==6000,"large volumetric Apply is one full-size step");
    std::printf("24MP peak working set MiB=%.0f\n",double(peakWorkingSet())/(1024*1024));
}void volumetric_light_panel_geometry(){
    Fixture f;
    panel(f.window,"filter.volumetric_light","Volumetric Light",[&](QDialog& p){
        QApplication::processEvents();
        for(const auto& name:QStringList{"Haze","Distance","Depth Contrast","Size","Intensity","Length","Shafts"}){
            auto* spin=field(p,name);spin->setValue(100);auto* editor=spin->findChild<QLineEdit*>();
            require(spin->isVisible()&&editor&&editor->contentsRect().width()>=editor->fontMetrics().horizontalAdvance("100 %"),"volumetric value is clipped");
            require(spin->mapTo(&p,QPoint(spin->width(),0)).x()<=p.width(),"volumetric field leaves the panel");
        }
        for(auto* widget:std::initializer_list<QWidget*>{control<QPushButton>(p,"volumetricExtractDepth"),control<QToolButton>(p,"volumetricLightColor"),control<QCheckBox>(p,"volumetricKeepSubjectClear"),control<QLabel>(p,"volumetricLightHint")}){
            const auto box=QRect(widget->mapTo(&p,QPoint()),widget->size());require(widget->isVisible()&&p.rect().contains(box),"volumetric control outside the panel");
        }
        {const auto swatch=control<QToolButton>(p,"volumetricLightColor")->size();if(swatch!=QSize(36,22))std::fprintf(stderr,"swatch=%dx%d\n",swatch.width(),swatch.height());require(swatch==QSize(36,22),"volumetric color swatch size");}
        f.unchanged();p.reject();});
    f.unchanged();require(!f.project.effectPreview,"volumetric Cancel clears the preview");
}
void lens_effects_lifecycle(){
    auto d=fixture();d.id="11111111-1111-4111-8111-111111111111";d.layers[0].id="22222222-2222-4222-8222-222222222222";auto pixels=d.layers[0].raster->rgba();for(int y=8;y<14;++y)for(int x=8;x<14;++x)for(int c=0;c<4;++c)pixels[(y*32+x)*4+c]=255;d.layers[0].raster=Raster::fromRgba(32,24,pixels.data(),128);Fixture f(d);
    panel(f.window,"filter.lens_effects","Lens Effects",[&](QDialog& p){ready(p);control<QComboBox>(p,"lensEffectMode")->setCurrentIndex(3);ready(p);f.unchanged();preview(p)->setChecked(false);preview(p)->setChecked(true);});f.unchanged();require(!f.project.effectPreview,"lens Cancel left overlay");
    panel(f.window,"filter.lens_effects","Lens Effects",[&](QDialog& p){control<QComboBox>(p,"lensEffectMode")->setCurrentIndex(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"lens Apply did not finish");});
    require(f.project.history.undoCount()==1&&f.project.toolState.lastFilterKind==filters::Kind::LensEffects,"lens Apply history and Last Filter");auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"lens Redo");
    QTemporaryDir temp;require(temp.isValid(),"lens temporary directory");auto root=std::filesystem::path(temp.path().toStdWString());ProjectStore store(makeWicProjectCodec());store.save(root/L"lens.comp",*applied,f.project.active);auto reopened=store.load(root/L"lens.comp");require(reopened.document.layers[0].raster->rgba()==applied->layers[0].raster->rgba(),"lens save reopen pixels");
    auto expected=SoftwareRenderer().render(reopened.document,0,0,64,48)->rgba();exportDocumentAtomic(reopened.document,root/L"lens.png");require(imaging::WicCodec::decode(root/L"lens.png").image.pixels==expected,"lens reopened PNG export pixels");

}
void sharpen_filter_lifecycle(){
    auto d=fixture();d.id="11111111-1111-4111-8111-111111111111";d.layers[0].id="22222222-2222-4222-8222-222222222222";auto pixels=d.layers[0].raster->rgba();for(int y=8;y<14;++y)for(int x=8;x<14;++x)for(int c=0;c<4;++c)pixels[(y*32+x)*4+c]=255;d.layers[0].raster=Raster::fromRgba(32,24,pixels.data(),128);Fixture f(d);
    panel(f.window,"filter.sharpen","Sharpen",[&](QDialog& p){ready(p);field(p,"Amount")->setValue(200);ready(p);f.unchanged();preview(p)->setChecked(false);preview(p)->setChecked(true);});f.unchanged();require(!f.project.effectPreview,"sharpen Cancel left overlay");
    panel(f.window,"filter.sharpen","Sharpen",[&](QDialog& p){field(p,"Amount")->setValue(200);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"sharpen Apply did not finish");});
    require(f.project.history.undoCount()==1&&f.project.toolState.lastFilterKind==filters::Kind::Sharpen,"sharpen Apply history and Last Filter");auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"sharpen Redo");
    QTemporaryDir temp;require(temp.isValid(),"sharpen temporary directory");auto root=std::filesystem::path(temp.path().toStdWString());ProjectStore store(makeWicProjectCodec());store.save(root/L"sharpen.comp",*applied,f.project.active);auto reopened=store.load(root/L"sharpen.comp");require(reopened.document.layers[0].raster->rgba()==applied->layers[0].raster->rgba(),"sharpen save reopen pixels");
    auto expected=SoftwareRenderer().render(reopened.document,0,0,64,48)->rgba();exportDocumentAtomic(reopened.document,root/L"sharpen.png");require(imaging::WicCodec::decode(root/L"sharpen.png").image.pixels==expected,"sharpen reopened PNG export pixels");

}
void reduce_noise_filter_lifecycle(){
    auto d=fixture();d.id="11111111-1111-4111-8111-111111111111";d.layers[0].id="22222222-2222-4222-8222-222222222222";auto pixels=d.layers[0].raster->rgba();
    for(int y=0;y<24;++y)for(int x=0;x<32;++x){const int grain=(x*37+y*101+x*y*13)%41-20,tint=(x*53+y*29)%31-15;auto* p=&pixels[(y*32+x)*4];p[0]=uint8_t(120+grain+tint);p[1]=uint8_t(120+grain);p[2]=uint8_t(120+grain-tint);}
    d.layers[0].raster=Raster::fromRgba(32,24,pixels.data(),128);Fixture f(d);
    auto closed=[](QDialog& p){wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"reduce noise Apply did not finish");};
    panel(f.window,"filter.reduce_noise","Reduce Noise",[&](QDialog& p){
        ready(p);
        for(const auto& name:QStringList{"Strength","Preserve Details","Color Noise"}){auto* spin=field(p,name);require(spin->minimum()==0&&spin->maximum()==100&&spin->value()==50&&spin->suffix()==" %","reduce noise control range, default and unit");}
        field(p,"Strength")->setValue(100);ready(p);f.unchanged();preview(p)->setChecked(false);preview(p)->setChecked(true);});
    f.unchanged();require(!f.project.effectPreview&&!f.project.toolState.lastFilterKind&&f.project.toolState.filterSettings.pixels.reduceNoiseStrength==50,"reduce noise Cancel leaves no trace");
    panel(f.window,"filter.reduce_noise","Reduce Noise",[&](QDialog& p){field(p,"Strength")->setValue(0);field(p,"Color Noise")->setValue(0);ready(p);apply(p)->click();closed(p);});
    f.unchanged();require(!f.project.toolState.lastFilterKind,"neutral reduce noise adds no history");
    panel(f.window,"filter.reduce_noise","Reduce Noise",[&](QDialog& p){field(p,"Strength")->setValue(90);field(p,"Preserve Details")->setValue(20);field(p,"Color Noise")->setValue(70);ready(p);apply(p)->click();closed(p);});
    require(f.project.history.undoCount()==1&&f.project.toolState.lastFilterKind==filters::Kind::ReduceNoise,"reduce noise Apply history and Last Filter");
    const auto& kept=f.project.toolState.filterSettings.pixels;require(kept.reduceNoiseStrength==90&&kept.reduceNoiseDetail==20&&kept.reduceNoiseColor==70,"reduce noise settings remembered");
    filters::Request expectedJob;expectedJob.kind=filters::Kind::ReduceNoise;expectedJob.source=d.layers[0].raster;expectedJob.transform=d.layers[0].transform;expectedJob.canvasWidth=64;expectedJob.canvasHeight=48;expectedJob.settings=kept;
    auto applied=f.project.document;require(applied->layers[0].raster->rgba()!=d.layers[0].raster->rgba()&&applied->layers[0].raster->rgba()==filters::apply(expectedJob).raster->rgba(),"reduce noise commits the filter pixels");
    trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"reduce noise Redo");
    trigger(f.window,"filter.last");wait([&]{return f.project.history.undoCount()==2&&!f.project.projectBusy;},"Last Filter did not apply reduce noise");
    expectedJob.source=applied->layers[0].raster;require(f.project.document->layers[0].raster->rgba()==filters::apply(expectedJob).raster->rgba(),"Last Filter repeats the remembered reduce noise");
    trigger(f.window,"edit.undo");require(f.project.document==applied,"Last Filter is one undo step");
    QTemporaryDir temp;require(temp.isValid(),"reduce noise temporary directory");auto root=std::filesystem::path(temp.path().toStdWString());ProjectStore store(makeWicProjectCodec());store.save(root/L"noise.comp",*applied,f.project.active);auto reopened=store.load(root/L"noise.comp");require(reopened.document.layers[0].raster->rgba()==applied->layers[0].raster->rgba(),"reduce noise save reopen pixels");
    auto expected=SoftwareRenderer().render(reopened.document,0,0,64,48)->rgba();exportDocumentAtomic(reopened.document,root/L"noise.png");require(imaging::WicCodec::decode(root/L"noise.png").image.pixels==expected,"reduce noise reopened PNG export pixels");
    // A 16-bit layer asks before converting, and Cancel leaves it untouched.
    auto sixteen=fixture();auto deep=makeDeep(32,24,DeepImage::Format::Unorm16);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{.2f,.3f,.4f,1.f});sixteen.layers[0].deep=deep;sixteen.layers[0].raster=rasterFromDeep(*deep);Fixture wide(sixteen);
    bool answered=false;QTimer confirmation;confirmation.setInterval(5);QObject::connect(&confirmation,&QTimer::timeout,&wide.window,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){answered=true;confirmation.stop();box->button(QMessageBox::Cancel)->click();}});confirmation.start();
    trigger(wide.window,"filter.reduce_noise");QApplication::processEvents();require(answered,"reduce noise 16-bit conversion prompt missing");wide.unchanged();
    for(auto* candidate:wide.window.findChildren<QDialog*>("filterPanel"))require(!candidate->isVisible(),"declined conversion must not open the panel");
}
void filter_nonmodal(){Fixture f;panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){require(!QApplication::activeModalWidget()&&p.windowModality()==Qt::NonModal,"source filter panel is nonmodal");f.unchanged();});f.unchanged();
    auto d=fixture();auto deep=makeDeep(32,24,DeepImage::Format::Unorm16);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{.2f,.3f,.4f,1.f});d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture wide(d);
    bool answered=false;QTimer confirmation;confirmation.setInterval(5);QObject::connect(&confirmation,&QTimer::timeout,&wide.window,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){answered=true;confirmation.stop();box->button(QMessageBox::Ok)->click();}});confirmation.start();
    panel(wide.window,"filter.lens","Lens Correction",[&](QDialog& p){ready(p);wide.unchanged();});confirmation.stop();require(answered,"16-bit filter conversion prompt missing");wide.unchanged();
}
void adjustment_canvas_preview(){Fixture f;const auto expected=exposurePixel(f.before,1);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);f.unchanged();require(f.visible()==expected,"main canvas shows adjustment preview");});f.unchanged();require(f.visible()==Pixel{80,100,120,255},"Cancel restores original canvas");}
void adjustment_preview_toggle(){Fixture f;const auto expected=exposurePixel(f.before,1);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);require(f.visible()==expected,"preview before toggle");preview(p)->setChecked(false);QApplication::processEvents();require(f.visible()==Pixel{80,100,120,255},"Preview off restores original immediately");preview(p)->setChecked(true);ready(p);require(f.visible()==expected,"Preview on restores current adjustment");f.unchanged();});f.unchanged();}
void adjustment_apply_undo(){Fixture f;const auto expected=exposurePixel(f.before,1);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Apply did not finish");});require(f.visible()==expected&&f.project.history.undoCount()==1,"Apply commits rendered result once");trigger(f.window,"edit.undo");f.unchanged();}
void adjustment_close_cancel(){Fixture f;panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);p.close();});f.unchanged();require(f.visible()==Pixel{80,100,120,255},"window close restores original canvas");}
void adjustment_position(){Fixture f;QPoint position;panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){p.move(131,147);position=p.pos();});panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){require(p.pos()==position,"reopened panel retains source position");});f.unchanged();}
void edit_panel_placement_geometry(){
    using ui::EditPanelCorner;
    const QRect screen(0,0,1920,1040),second(1920,0,1280,1040),canvas(100,100,1500,800);const QList<QRect> one{screen},two{screen,second};
    require(ui::editPanelFrame({400,300},{},canvas,one,screen)==QRect(1400,350,400,300),"first panel straddles the canvas right edge");
    require(ui::editPanelFrame({400,300},{},QRect(420,100,1500,800),one,screen)==QRect(1520,350,400,300),"first panel is clamped at the screen edge");
    require(ui::editPanelFrame({400,300},{},{},one,screen)==QRect(760,370,400,300),"panel without a canvas is centered on the fallback screen");
    const auto right=ui::editPanelCorner({1300,120,400,300},one,screen);require(right.right&&right.corner==QPoint(1700,120),"right half stores the right corner");
    require(ui::editPanelFrame({520,300},right,canvas,one,screen)==QRect(1180,120,520,300),"wider panel keeps the right edge");
    const auto left=ui::editPanelCorner({200,140,400,300},one,screen);require(!left.right&&left.corner==QPoint(200,140),"left half stores the left corner");
    require(ui::editPanelFrame({520,300},left,canvas,one,screen)==QRect(200,140,520,300),"wider panel keeps the left edge");
    const auto onSecond=ui::editPanelCorner({2000,50,400,300},two,screen);require(!onSecond.right&&onSecond.corner==QPoint(2000,50),"the side is relative to the panel's own screen");
    require(ui::editPanelFrame({400,300},EditPanelCorner{{1800,900},false},canvas,two,screen)==QRect(1920,740,400,300),"the most overlapped screen clamps the panel");
    require(ui::editPanelFrame({400,300},EditPanelCorner{{2600,200},false},canvas,one,screen)==QRect(1520,200,400,300),"a corner on a removed screen clamps onto the fallback screen");
    require(ui::editPanelFrame({2200,1200},right,canvas,one,screen).topLeft()==QPoint(0,0),"an oversized panel keeps its title bar visible");
}
// The on-screen frame, and a move of that frame, that ignore QWidget's stale margins under the Mac-style chrome.
bool frameless(const QWidget& panel){return panel.windowFlags().testFlag(Qt::FramelessWindowHint);}
QRect windowFrame(const QWidget& panel){return frameless(panel)?panel.geometry():panel.frameGeometry();}
void moveFrame(QWidget& panel,QPoint point){if(frameless(panel))panel.setGeometry({point,panel.size()});else panel.move(point);}
QRect canvasArea(const Fixture& f){return {f.project.canvas->mapToGlobal(QPoint(0,0)),f.project.canvas->size()};}
// A point that keeps a whole panel on the primary screen, on the chosen side of its middle.
QPoint parkingSpot(const QWidget& panel,bool rightHalf){
    const auto screen=QGuiApplication::primaryScreen()->availableGeometry();
    return {rightHalf?screen.x()+screen.width()-panel.frameGeometry().width()-9:screen.x()+13,screen.y()+(rightHalf?29:17)};
}
int rightEdge(const QWidget& panel){return panel.frameGeometry().x()+panel.frameGeometry().width();}
void first_panel_canvas_right_edge(){
    Fixture f;QRect shown;QSize size,hint;
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){QApplication::processEvents();shown=p.frameGeometry();size=p.size();});
    const auto area=canvasArea(f),screen=QGuiApplication::primaryScreen()->availableGeometry();
    const auto expected=ui::editPanelFrame(shown.size(),{},area,{screen},screen);
    if(shown!=expected)std::fprintf(stderr,"first panel actual=%d,%d expected=%d,%d size=%dx%d\n",shown.x(),shown.y(),expected.x(),expected.y(),size.width(),size.height());
    require(shown==expected,"first panel opens on the canvas right edge, centered top to bottom");
    f.unchanged();
}
void shared_panel_position(){
    Fixture f;QPoint left;int right=0,top=0,width=0;
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){p.move(parkingSpot(p,false));QApplication::processEvents();left=p.pos();});f.unchanged();
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){QApplication::processEvents();require(p.pos()==left,"filter panel opens where the adjustment panel was left");p.move(parkingSpot(p,true));QApplication::processEvents();right=rightEdge(p);top=p.frameGeometry().y();width=p.width();});f.unchanged();
    panel(f.window,"adjust.levels","Levels",[&](QDialog& p){QApplication::processEvents();require(p.width()!=width,"Levels has another width than the filter panel");
        if(rightEdge(p)!=right||p.frameGeometry().y()!=top)std::fprintf(stderr,"levels right=%d,%d expected=%d,%d\n",rightEdge(p),p.frameGeometry().y(),right,top);
        require(rightEdge(p)==right&&p.frameGeometry().y()==top,"a panel of another width keeps the top-right corner");});f.unchanged();
}
void unmoved_panel_keeps_position(){
    Fixture f;const auto screen=QGuiApplication::primaryScreen()->availableGeometry();QPoint parked;int shortHeight=0;
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){QApplication::processEvents();shortHeight=p.frameGeometry().height();p.move(screen.x()+13,screen.y()+screen.height()-shortHeight);QApplication::processEvents();parked=p.pos();});
    panel(f.window,"adjust.levels","Levels",[&](QDialog& p){QApplication::processEvents();require(p.frameGeometry().height()>shortHeight&&p.pos().y()<parked.y(),"taller panel is pushed back on screen");});
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){QApplication::processEvents();require(p.pos()==parked,"closing an unmoved panel keeps the remembered position");});
    f.unchanged();
}
void selection_dialog_shared_position(){
    Fixture f;trigger(f.window,"selection.all");require(bool(f.project.document->selection),"selection prepared");
    const auto before=*f.project.document;const auto history=f.project.history.undoCount();
    auto unchanged=[&](const char* message){require(*f.project.document==before&&f.project.history.undoCount()==history,message);};
    QPoint position;
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){p.move(parkingSpot(p,false));QApplication::processEvents();position=p.pos();});unchanged("Exposure Cancel changed the document");
    panel(f.window,"selection.feather","Feather Selection",[&](QDialog& p){QApplication::processEvents();require(p.objectName()=="featherDialog"&&QApplication::activeModalWidget()==&p,"feather dialog stays modal");
        require(p.pos()==position,"selection dialog opens where the edit panel was left");p.move(position+QPoint(31,23));QApplication::processEvents();position=p.pos();});
    unchanged("Feather Cancel changed the document");
    panel(f.window,"layer.effect.drop_shadow","Drop Shadow",[&](QDialog& p){QApplication::processEvents();require(QApplication::activeModalWidget()==&p,"layer effect dialog stays modal");require(p.pos()==position,"effect dialog opens where the selection dialog was left");p.move(position+QPoint(19,11));QApplication::processEvents();position=p.pos();});
    unchanged("Drop Shadow Cancel changed the document");
    panel(f.window,"selection.color_range","Color Range",[&](QDialog& p){QApplication::processEvents();require(p.pos()==position,"Color Range opens where the effect dialog was left");});
    unchanged("Color Range Cancel changed the document");
}
// The application wraps every dialog in its own chrome while polishing it, which placement triggers early.
void chromePanelPosition(bool macTitleBar){
    ui::installVisualStyle();qApp->setProperty("studioMacTitleBar",macTitleBar);
    Fixture f;trigger(f.window,"selection.all");const auto before=*f.project.document;
    QSize unplaced;
    {QInputDialog reference(&f.window);reference.setWindowTitle("Expand Selection");reference.setLabelText("Pixels");reference.setDoubleDecimals(0);reference.setDoubleRange(1,500);reference.setDoubleValue(1);reference.setDoubleStep(1);reference.show();QApplication::processEvents();unplaced=reference.size();}
    QRect shown;QPoint position;
    panel(f.window,"selection.expand","Expand Selection",[&](QDialog& p){QApplication::processEvents();shown=windowFrame(p);
        if(p.size()!=unplaced)std::fprintf(stderr,"expand size=%dx%d unplaced=%dx%d\n",p.width(),p.height(),unplaced.width(),unplaced.height());
        require(p.size()==unplaced,"placement keeps the size Qt gives the dialog");
        auto* field=p.findChild<QDoubleSpinBox*>();require(field&&field->isVisible()&&p.rect().contains(field->mapTo(&p,field->rect().center())),"amount field stays inside the dialog");
        const auto screen=QGuiApplication::primaryScreen()->availableGeometry();require(shown==ui::editPanelFrame(shown.size(),{},canvasArea(f),{screen},screen),"first dialog straddles the canvas right edge");
        moveFrame(p,parkingSpot(p,false));QApplication::processEvents();position=windowFrame(p).topLeft();});
    panel(f.window,"selection.feather","Feather Selection",[&](QDialog& p){QApplication::processEvents();require(windowFrame(p).topLeft()==position,"feather dialog reuses the corner");
        auto* field=p.findChild<QSpinBox*>("featherRadius");require(field&&field->isVisible()&&p.rect().contains(field->mapTo(&p,field->rect().center())),"feather field stays inside the dialog");});
    panel(f.window,"layer.effect.drop_shadow","Drop Shadow",[&](QDialog& p){QApplication::processEvents();require(windowFrame(p).topLeft()==position,"effect dialog reuses the corner");});
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){QApplication::processEvents();require(windowFrame(p).topLeft()==position,"adjustment panel reuses the corner");});
    require(*f.project.document==before,"Cancel changed the document");
}
void studio_chrome_panel_position(){chromePanelPosition(false);}
void mac_chrome_panel_position(){chromePanelPosition(true);}
void color_well_keyboard(){
    Fixture f;
    panel(f.window,"adjust.gradient_map","Gradient Map",[&](QDialog& p){
        ready(p);
        QPointer<QDialog> adjustment=&p;
        auto* shadows=control<QAbstractButton>(p,"gradientMapShadows");
        apply(p)->setFocus(Qt::TabFocusReason);
        const auto unfocused=shadows->grab().toImage();
        shadows->setFocus(Qt::TabFocusReason);
        require(shadows->hasFocus(),"Gradient Map swatch has keyboard focus");
        const auto focused=shadows->grab().toImage();
        for(auto key:{Qt::Key_Return,Qt::Key_Enter,Qt::Key_Space}){
            shadows->setFocus(Qt::TabFocusReason);
            bool pickerOpened=false;
            QTimer::singleShot(0,&f.window,[&]{if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){pickerOpened=true;picker->reject();}});
            QTest::keyClick(shadows,key);
            QApplication::processEvents();
            require(adjustment&&adjustment->isVisible(),"color activation keeps the adjustment panel open");
            require(pickerOpened,"keyboard opens the Gradient Map color window");
            f.unchanged();
        }
        require(focused!=unfocused,"the focused swatch is visibly distinct");
    });
    f.unchanged();
    trigger(f.window,"tool.type");
    auto* textColor=control<QAbstractButton>(f.window,"textColor");
    require(textColor->isVisible()&&textColor->isEnabled(),"Type options color well is available");
    bool opened=false;
    QTimer::singleShot(0,&f.window,[&]{
        if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){
            opened=true;
            picker->reject();
        }
    });
    textColor->setFocus(Qt::TabFocusReason);
    QTest::keyClick(textColor,Qt::Key_Return);
    require(opened,"Enter opens the Type options color picker");
}
// Both color windows share the application theme, and dragging a value's name changes it with real mouse events.
void colorPickerTheme(bool macTitleBar){
    ui::installVisualStyle();qApp->setProperty("studioMacTitleBar",macTitleBar);
    auto drag=[](QLabel* label,int distance,bool escape=false,Qt::KeyboardModifiers modifiers={}){
        const QPointF local(5,label->height()/2.),global=label->mapToGlobal(local);
        auto send=[&](QEvent::Type type,int offset,Qt::MouseButtons held){QMouseEvent event(type,local+QPointF(offset,0),global+QPointF(offset,0),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,held,modifiers);QApplication::sendEvent(label,&event);};
        send(QEvent::MouseButtonPress,0,Qt::LeftButton);send(QEvent::MouseMove,distance,Qt::LeftButton);
        if(escape)QTest::keyClick(label->window(),Qt::Key_Escape);
        send(QEvent::MouseButtonRelease,distance,Qt::NoButton);
    };
    auto themed=[](QDialog& dialog){
        auto* box=dialog.findChild<QDialogButtonBox*>();require(box,"color window buttons");
        for(auto* button:dialog.findChildren<QPushButton*>())require(button->property("dialogPill").toBool(),"every color window button is a capsule");
        require(box->button(QDialogButtonBox::Ok)->property("primary").toBool()&&!box->button(QDialogButtonBox::Cancel)->property("primary").toBool(),"OK is the blue primary button");
        for(auto* spin:dialog.findChildren<QSpinBox*>())require(spin->buttonSymbols()==QAbstractSpinBox::NoButtons&&spin->property("numberField").toBool(),"compact number field without arrows");
        for(auto* spin:dialog.findChildren<QSpinBox*>())if(spin->isVisible()){
            require(dialog.rect().contains(QRect(spin->mapTo(&dialog,QPoint()),spin->size())),"number field stays inside the window");
            auto* editor=spin->findChild<QLineEdit*>();require(editor&&editor->contentsRect().width()>=editor->fontMetrics().horizontalAdvance("359"),"number is not clipped");
        }
        for(auto* button:dialog.findChildren<QPushButton*>())if(button->isVisible())require(dialog.rect().contains(QRect(button->mapTo(&dialog,QPoint()),button->size()))&&button->width()>=button->fontMetrics().horizontalAdvance(button->text().remove('&')),"button text is not clipped");
    };
    auto named=[](QDialog& dialog,const QString& text){for(auto* label:dialog.findChildren<QLabel*>())if(label->text().remove('&')==text&&label->buddy())return label;throw std::runtime_error("color value name: "+text.toStdString());};
    auto value=[](QLabel* label){auto* spin=qobject_cast<QSpinBox*>(label->buddy());if(!spin)throw std::runtime_error("name without number field");return spin;};
    auto capture=[](QDialog& dialog,const char* name){const auto folder=qEnvironmentVariable("COMPOSITOR_CAPTURE_DIR");if(!folder.isEmpty())dialog.grab().save(folder+"/"+name+(qApp->property("studioMacTitleBar").toBool()?"-mac":"")+".png");};
    {
        QColorDialog dialog(QColor(100,120,140));dialog.show();QApplication::processEvents();themed(dialog);capture(dialog,"windows-style-picker");
        for(const auto* text:{"Hue:","Sat:","Val:","Red:","Green:","Blue:"}){
            auto* label=named(dialog,text);auto* spin=value(label);require(label->cursor().shape()==Qt::SplitHCursor,"value name shows the drag cursor");
            const int start=spin->value();drag(label,10);require(spin->value()==start+10,"drag right raises the value");drag(label,-10);require(spin->value()==start,"drag left lowers the value");
        }
        auto* label=named(dialog,"Red:");auto* red=value(label);red->setValue(100);
        drag(label,20,false,Qt::ShiftModifier);require(red->value()==120,"Shift keeps whole-number steps, as on every integer field");red->setValue(100);
        drag(label,5,false,Qt::ControlModifier);require(red->value()==150,"Control drags in coarse steps");
        drag(label,4000);require(red->value()==255&&dialog.currentColor().red()==255,"drag stops at the limit and the color follows");
        red->setValue(100);const auto before=dialog.currentColor();drag(label,40,true);require(dialog.isVisible()&&dialog.currentColor()==before&&red->value()==100,"Escape restores the color and keeps the window open");
        drag(label,0);require(red->hasFocus(),"a click on a name focuses its field");
        QTest::keyClick(red,Qt::Key_Up);require(red->value()==101,"arrow keys still step");
        bool screen=false,custom=false;for(auto* button:dialog.findChildren<QPushButton*>()){const auto text=button->text().remove('&');screen|=text=="Pick Screen Color";custom|=text=="Add to Custom Colors";}
        require(screen&&custom,"screen sampling and custom colors remain");
    }
    {
        PaletteDialog dialog({100/255.,120/255.,140/255.},"Color Picker (Foreground Color)");dialog.show();QApplication::processEvents();themed(dialog);capture(dialog,"compositor-picker");
        require(dialog.minimumSize()==dialog.maximumSize()&&dialog.size()==dialog.minimumSize(),"Compositor picker cannot be resized");
        auto* fresh=dialog.findChild<QAbstractButton*>("paletteNew");auto* current=dialog.findChild<QAbstractButton*>("paletteCurrent");require(fresh&&current&&fresh->height()==32&&current->height()==32&&fresh->focusPolicy()==Qt::NoFocus,"the studio style leaves the swatches at their size and New unfocusable");
        dialog.findChild<QWidget*>("paletteHue")->setFocus(Qt::TabFocusReason);QTest::keyClick(dialog.focusWidget(),Qt::Key_Tab);require(dialog.focusWidget()==current,"Tab goes from the hue strip to Current");
        for(const auto* text:{"Red","Green","Blue"}){auto* label=named(dialog,text);auto* spin=value(label);const int start=spin->value();drag(label,10);require(spin->value()==start+10,"Compositor picker drag right raises the value");drag(label,-10);require(spin->value()==start,"Compositor picker drag left lowers the value");}
        auto* label=named(dialog,"Red");drag(label,4000);require(value(label)->value()==255&&dialog.color().hex()=="FF788C","hex and color follow the drag");
        drag(label,-30,true);require(dialog.isVisible()&&value(label)->value()==255,"Escape keeps the Compositor picker open");
    }
}
void color_picker_theme(){colorPickerTheme(false);}
void color_picker_theme_mac(){colorPickerTheme(true);}
void shifted_log_sliders(){
    Fixture f;
    auto check=[&](const char* command,const char* title,const char* name,double defaultValue){
        panel(f.window,command,title,[&](QDialog& p){
            auto* value=field(p,name);
            QSlider* slider=nullptr;
            for(auto* candidate:p.findChildren<QSlider*>())
                if(candidate->accessibleName()==QString(name)+" slider")slider=candidate;
            require(slider,"the adjustment has a slider for this value");
            const int defaultPosition=slider->value();

            slider->setValue(slider->minimum());
            require(value->value()==0.,"slider minimum sets zero");
            slider->setValue(slider->maximum());
            require(value->value()==value->maximum(),"slider maximum sets the field maximum");
            value->setValue(0.);
            require(slider->value()==slider->minimum(),"zero moves the slider to its minimum");
            value->setValue(value->maximum());
            require(slider->value()==slider->maximum(),"field maximum moves the slider to its maximum");

            slider->setValue((slider->minimum()+slider->maximum())/2);
            const double midpoint=std::sqrt(value->maximum()+1.)-1.;
            require(std::abs(value->value()-midpoint)<.051,"the slider midpoint follows the shifted logarithmic scale");
            QTest::mouseDClick(slider,Qt::LeftButton);
            require(value->value()==defaultValue&&slider->value()==defaultPosition,"double-click restores the default value and position");
        });
        f.unchanged();
    };
    check("adjust.gaussian","Gaussian Blur","Radius",8.);
    check("adjust.motion","Motion Blur","Distance",16.);
    check("adjust.noise","Add Noise","Amount",20.);
}
void panel_label_scrub(){
    Fixture f;
    auto name=[](QDialog& p,const QString& text){for(auto* label:p.findChildren<QLabel*>())if(label->text()==text)return label;throw std::runtime_error("value name label");};
    auto drag=[](QLabel* label,int distance,bool escape=false,Qt::KeyboardModifiers modifiers={}){
        const QPointF local(5,label->height()/2.),global=label->mapToGlobal(local);
        auto send=[&](QEvent::Type type,int offset,Qt::MouseButtons held){QMouseEvent event(type,local+QPointF(offset,0),global+QPointF(offset,0),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,held,modifiers);QApplication::sendEvent(label,&event);};
        send(QEvent::MouseButtonPress,0,Qt::LeftButton);send(QEvent::MouseMove,distance,Qt::LeftButton);
        if(escape)QTest::keyClick(label->window(),Qt::Key_Escape);
        send(QEvent::MouseButtonRelease,distance,Qt::NoButton);
    };
    panel(f.window,"adjust.gaussian","Gaussian Blur",[&](QDialog& p){
        ready(p);auto* radius=field(p,"Radius");
        drag(name(p,"Radius"),30);require(radius->value()==38,"dragging a name right raises its value");
        drag(name(p,"Radius"),-20);require(radius->value()==18,"dragging a name left lowers its value");
        drag(name(p,"Radius"),25,true);require(radius->value()==18&&p.isVisible(),"Escape restores the value and keeps the panel open");
        ready(p);require(bool(f.project.effectPreview),"a dragged value previews");
    });
    f.unchanged();
    panel(f.window,"adjust.levels","Levels",[&](QDialog& p){
        drag(name(p,"Gamma"),-5);require(std::abs(field(p,"Gamma")->value()-.5)<1e-9,"Levels gamma follows its caption");
        drag(name(p,"Output white"),-40);require(field(p,"Output white")->value()==215,"Levels output follows its caption");
    });
    panel(f.window,"adjust.color_balance","Color Balance",[&](QDialog& p){
        auto* value=control<QSpinBox>(p,"colorLevel0");
        drag(name(p,"Cyan"),20);require(value->value()==20,"Color Balance left name drags its level");
        drag(name(p,"Red"),-5);require(value->value()==15,"Color Balance right name drags its level");
    });
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){
        auto* radius=field(p,"Radius");const double before=radius->value();
        drag(name(p,"Radius"),10);require(radius->value()==before+10,"filter value follows its name");
    });
    auto checkUnitRange=[&](QDialog& p,const QString& label){
        auto* value=field(p,label);
        auto* caption=name(p,label);
        value->setValue(.5);
        drag(caption,10);
        require(value->value()==.6,"unit-range labels drag by hundredths");
        drag(caption,-10,false,Qt::ShiftModifier);
        require(value->value()==.5,"fine drag respects the field precision");
        drag(caption,4,false,Qt::ControlModifier);
        require(value->value()==.9,"coarse drag changes a unit-range value by tenths");
    };
    panel(f.window,"filter.vignette","Vignette",[&](QDialog& p){checkUnitRange(p,"Midpoint");});
    panel(f.window,"filter.bloom","Bloom",[&](QDialog& p){checkUnitRange(p,"Threshold");});
    f.unchanged();
}
// A double-click as Windows delivers it: press, release, double-click, release.
void doubleClickName(QLabel* label){
    const QPointF local(5,label->height()/2.),global=label->mapToGlobal(local);
    for(auto type:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease,QEvent::MouseButtonDblClick,QEvent::MouseButtonRelease}){
        QMouseEvent event(type,local,global,Qt::LeftButton,type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,{});QApplication::sendEvent(label,&event);
    }
}
void panel_label_reset(){
    auto name=[](QDialog& p,const QString& text){for(auto* label:p.findChildren<QLabel*>())if(label->text()==text)return label;throw std::runtime_error("value name label");};
    auto expect=[](double actual,double wanted,const std::string& what){if(std::abs(actual-wanted)>1e-9)throw std::runtime_error(what+": "+std::to_string(actual)+" instead of "+std::to_string(wanted));};
    // Every row with a slider: the name and the slider restore the same value.
    auto sweep=[&](QDialog& p,const std::string& title){
        int rows=0;
        for(auto* slider:p.findChildren<QSlider*>()){
            auto* row=slider->parentWidget();auto* value=row->findChild<QDoubleSpinBox*>();if(!value)continue;
            QLabel* label=nullptr;for(auto* form:p.findChildren<QFormLayout*>())if(auto* found=qobject_cast<QLabel*>(form->labelForField(row)))label=found;
            if(!label||!row->isVisible())continue;
            const auto what=title+" "+value->accessibleName().toStdString();
            value->setValue(value->maximum());QTest::mouseDClick(slider,Qt::LeftButton);const double fromSlider=value->value();
            value->setValue(fromSlider==value->minimum()?value->maximum():value->minimum());doubleClickName(label);
            expect(value->value(),fromSlider,what);++rows;
        }
        require(rows>0,"the panel has slider rows to compare");
    };
    {
        Fixture f;
        for(const auto& [command,title]:{std::pair{"adjust.exposure","Exposure"},{"adjust.gaussian","Gaussian Blur"},{"adjust.motion","Motion Blur"},{"adjust.noise","Add Noise"},{"filter.gaussian","Gaussian Blur"},{"filter.motion","Motion Blur"},{"filter.noise","Add Noise"},{"filter.vignette","Vignette"},{"filter.bloom","Bloom"},{"filter.sharpen","Sharpen"},{"filter.tonal","Tonal Contrast"},{"filter.progressive","Progressive Blur"},{"filter.rgb_split","RGB Split"},{"filter.lens_effects","Lens Effects"},{"filter.scanlines","Scanlines"},{"filter.lens","Lens Correction"}}){
            panel(f.window,command,title,[&](QDialog& p){sweep(p,command);});
            f.unchanged();
        }
        panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){
            ready(p);auto* exposure=field(p,"Exposure");auto* offset=field(p,"Offset");
            exposure->setValue(2);offset->setValue(.25);ready(p);
            doubleClickName(name(p,"Exposure"));
            expect(exposure->value(),0,"Exposure reset");expect(offset->value(),.25,"the other field keeps its value");
            offset->setValue(0);exposure->setValue(1);wait([&]{return f.visible()==exposurePixel(f.before,1);},"preview before the reset");
            doubleClickName(name(p,"Exposure"));
            wait([&]{return f.visible()==exposurePixel(f.before,0);},"the preview follows the reset");
            exposure->setValue(2);exposure->setEnabled(false);doubleClickName(name(p,"Exposure"));expect(exposure->value(),2,"a disabled field stays");
            exposure->setEnabled(true);exposure->setReadOnly(true);doubleClickName(name(p,"Exposure"));expect(exposure->value(),2,"a read-only field stays");
        });
        f.unchanged();
        panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){
            auto* radius=field(p,"Radius");const double first=radius->value();radius->setValue(100);doubleClickName(name(p,"Radius"));expect(radius->value(),first,"filter radius reset");
        });
        f.unchanged();
        panel(f.window,"adjust.levels","Levels",[&](QDialog& p){
            const QStringList names{"Input black","Gamma","Input white","Output black","Output white"};
            const double changed[]{20,2,200,30,220},defaults[]{0,1,255,0,255};
            for(int i=0;i<5;++i)field(p,names[i])->setValue(changed[i]);
            for(int i=0;i<5;++i){
                doubleClickName(name(p,names[i]));
                for(int j=0;j<5;++j)expect(field(p,names[j])->value(),j<=i?defaults[j]:changed[j],"Levels "+names[j].toStdString());
            }
        });
        f.unchanged();
        panel(f.window,"adjust.color_balance","Color Balance",[&](QDialog& p){
            auto* value=control<QSpinBox>(p,"colorLevel0");auto* slider=control<QSlider>(p,"colorBalanceSlider0");auto* other=control<QSpinBox>(p,"colorLevel1");
            for(const char* side:{"Cyan","Red"}){value->setValue(40);other->setValue(12);doubleClickName(name(p,side));require(value->value()==0&&slider->value()==0&&other->value()==12,"either Color Balance name resets its level only");}
        });
        f.unchanged();
        panel(f.window,"adjust.hue_saturation","Hue/Saturation",[&](QDialog& p){
            control<QCheckBox>(p,"hueColorize")->setChecked(true);
            auto* saturation=field(p,"Saturation");saturation->setValue(60);doubleClickName(name(p,"Saturation"));expect(saturation->value(),25,"Colorize saturation reset");
            QSlider* slider=nullptr;for(auto* candidate:p.findChildren<QSlider*>())if(candidate->accessibleName()=="Saturation slider")slider=candidate;require(slider,"Saturation slider");
            saturation->setValue(60);QTest::mouseDClick(slider,Qt::LeftButton);expect(saturation->value(),25,"Colorize saturation slider reset");
            control<QCheckBox>(p,"hueColorize")->setChecked(false);saturation->setValue(60);doubleClickName(name(p,"Saturation"));expect(saturation->value(),0,"saturation reset without Colorize");
        });
        f.unchanged();
    }
    // The value rows of a panel in the order they are shown, hidden effect groups included.
    auto valueRows=[](QDialog& p){
        std::vector<std::pair<QLabel*,QDoubleSpinBox*>> rows;
        for(auto* form:p.findChildren<QFormLayout*>())for(int row=0;row<form->rowCount();++row){
            auto* item=form->itemAt(row,QFormLayout::FieldRole);auto* value=item&&item->widget()?item->widget()->findChild<QDoubleSpinBox*>():nullptr;
            if(value)if(auto* label=qobject_cast<QLabel*>(form->labelForField(item->widget())))rows.push_back({label,value});
        }
        return rows;
    };
    // The factory values are written out here, so that a wrong or missing one cannot agree with itself.
    using Originals=std::vector<std::pair<const char*,double>>;
    const std::map<std::string,Originals> originals{
        {"Vignette",{{"Amount",35},{"Midpoint",50},{"Roundness",100},{"Feather",60},{"Highlights",25}}},
        {"Tonal Contrast",{{"Amount",50},{"Radius",16},{"Shadows",40},{"Midtones",60},{"Highlights",30}}},
        {"Lens Effects",{{"Threshold",90},{"Strength",50},{"Length",60},{"Blue",80},{"Threshold",90},{"Star strength",50},{"Star length",12},{"Star angle",15},
            {"Mist strength",50},{"Size",30},{"Prism strength",80},{"Copies",5},{"Offset",6},{"Prism angle",180},{"Blur",0},{"Radius",2},{"Brightness",50},{"Ring",100}}}};
    // An applied layer reopens on its stored values; the reset still goes back to the factory ones.
    for(const auto& [command,title,label,stored,factory]:{std::tuple{"adjust.new.vignette","Vignette","Amount",81.,35.},std::tuple{"adjust.new.tonal_contrast","Tonal Contrast","Amount",81.,50.},std::tuple{"adjust.new.lens_effects","Lens Effects","Strength",81.,50.}}){
        Fixture f;
        panel(f.window,command,title,[&,title,label,stored](QDialog& p){
            ready(p);const auto rows=valueRows(p);const auto& wanted=originals.at(title);require(rows.size()==wanted.size(),"every value row has an expected original");
            for(size_t i=0;i<rows.size();++i)rows[i].second->setValue(wanted[i].second==rows[i].second->maximum()?rows[i].second->minimum():rows[i].second->maximum());
            field(p,label)->setValue(stored);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"first Apply");});
        const auto applied=f.project.document;require(f.project.history.undoCount()==2,"creation and settings history");
        panel(f.window,"adjust.edit",title,[&,title,label,stored,factory](QDialog& p){
            expect(field(p,label)->value(),stored,"stored value on reopen");
            const auto rows=valueRows(p);const auto& wanted=originals.at(title);require(rows.size()==wanted.size(),"every reopened row has an expected original");
            for(size_t i=0;i<rows.size();++i){
                const auto what=std::string(command)+" "+wanted[i].first;
                require(rows[i].first->text()==wanted[i].first,"the rows keep their order");
                if(std::abs(rows[i].second->value()-wanted[i].second)<=1e-9)throw std::runtime_error(what+" reopened on its original");
                doubleClickName(rows[i].first);expect(rows[i].second->value(),wanted[i].second,what);
            }
            doubleClickName(name(p,label));expect(field(p,label)->value(),factory,std::string(command)+" factory reset");
            sweep(p,command);
            p.reject();
        });
        require(f.project.document==applied&&f.project.history.undoCount()==2&&!f.project.effectPreview,"Cancel after a reset restores the document");
        panel(f.window,"adjust.edit",title,[&,label,factory](QDialog& p){
            doubleClickName(name(p,label));expect(field(p,label)->value(),factory,"reset before Apply");ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Apply after reset");});
        require(f.project.history.undoCount()==3&&!(f.project.document==applied),"a reset applies as one step");
        trigger(f.window,"edit.undo");require(f.project.document==applied,"one Undo restores the value from before the reset");
    }
}
void levels_canvas_original_sample(){Fixture f(fixture({80,80,80,255}));panel(f.window,"adjust.levels","Levels",[&](QDialog& p){control<QDoubleSpinBox>(p,"levelsValue3")->setValue(160);ready(p);control<QPushButton>(p,"levelsSampleBlack")->click();f.click({30,20});auto settings=effects_tools::levelsFromAdjustmentJson(control<LevelsAdvancedControls>(p,"levelsAdvancedControls")->adjustmentJson());for(size_t c=1;c<4;++c)require(settings.ranges[c].black==80,"main canvas Levels samples original80 rather than preview");f.unchanged();});f.unchanged();}
void hue_canvas_sample(){Fixture f(fixture({0,255,0,255}));panel(f.window,"adjust.hue_saturation","Hue/Saturation",[&](QDialog& p){control<QComboBox>(p,"hueRange")->setCurrentIndex(int(effects_tools::ColorRange::Reds));auto* controls=control<HueAdvancedControls>(p,"hueAdvancedControls");auto before=effects_tools::hueFromAdjustmentJson(controls->adjustmentJson());control<QPushButton>(p,"hueSampleColor")->click();f.click({30,20});const auto actual=effects_tools::hueFromAdjustmentJson(controls->adjustmentJson());const auto expected=effects_tools::sampleHueRange(before,120,effects_tools::HueSample::Replace);require(actual==expected&&actual!=before,"main canvas Hue samples visible green");f.unchanged();});f.unchanged();}
void hue_canvas_target(){Fixture f(fixture({100,160,100,255}));panel(f.window,"adjust.hue_saturation","Hue/Saturation",[&](QDialog& p){auto* controls=control<HueAdvancedControls>(p,"hueAdvancedControls");auto expected=effects_tools::hueFromAdjustmentJson(controls->adjustmentJson());auto drag=effects_tools::beginHueTargeting(expected,effects_tools::PaletteColor{100/255.,160/255.,100/255.});require(drag.has_value(),"targeting fixture");control<QPushButton>(p,"hueTargetedAdjustment")->click();auto at=f.project.canvas->viewMapping().toView({30,20});QPoint start(int(at.x),int(at.y));QTest::mousePress(f.project.canvas,Qt::LeftButton,{},start);QTest::mouseMove(f.project.canvas,start+QPoint(20,0));QTest::mouseRelease(f.project.canvas,Qt::LeftButton,{},start+QPoint(20,0));QApplication::processEvents();expected=effects_tools::dragHueTargeting(expected,*drag,20,false);require(effects_tools::hueFromAdjustmentJson(controls->adjustmentJson())==expected,"main canvas targeted Hue drag uses view-pixel delta");f.unchanged();});f.unchanged();}
void filter_canvas_preview(){Fixture f;filters::Request job;job.kind=filters::Kind::GaussianBlur;job.source=f.before.layers[0].raster;job.transform=f.before.layers[0].transform;job.settings.radius=3;job.preview=true;auto result=filters::apply(job);auto expected=f.before;expected.layers[0].raster=result.raster;expected.layers[0].transform=result.transform;const auto pixel=SoftwareRenderer().render(expected,0,0,64,48)->pixel(16,12);panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);f.unchanged();require(f.visible(16,12)==pixel,"main canvas shows filter preview at layer edge");});f.unchanged();}
void filter_apply_undo(){Fixture f;panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"full filter Apply did not finish");});require(f.project.document!=f.before&&f.project.history.undoCount()==1,"full filter commits one edit");trigger(f.window,"edit.undo");f.unchanged();}
void progressive_canvas_cancel_apply(){
    Fixture f;
    auto drag=[&]{auto a=f.project.canvas->viewMapping().toView({20,16}),b=f.project.canvas->viewMapping().toView({42,30});QPoint start(int(a.x),int(a.y)),end(int(b.x),int(b.y));QTest::mousePress(f.project.canvas,Qt::LeftButton,{},start);QTest::mouseMove(f.project.canvas,end);QTest::mouseRelease(f.project.canvas,Qt::LeftButton,{},end);};
    panel(f.window,"filter.progressive","Progressive Blur",[&](QDialog& p){field(p,"To")->setValue(3);ready(p);auto beforeDrag=f.project.effectPreview;require(bool(beforeDrag),"initial progressive preview");drag();ready(p);require(f.project.effectPreview&&f.project.effectPreview!=beforeDrag&&f.project.effectPreview->layers[0].raster->rgba()!=beforeDrag->layers[0].raster->rgba(),"drag updates progressive preview pixels");f.unchanged();});
    f.unchanged();require(!f.project.effectPreview,"cancel clears progressive preview");
    panel(f.window,"filter.progressive","Progressive Blur",[&](QDialog& p){field(p,"To")->setValue(3);ready(p);drag();ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"progressive apply did not finish");});
    require(f.project.history.undoCount()==1&&f.project.document!=f.before,"progressive apply is one edit");const auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"progressive redo restores output");
}
void rgb_split_small_layer_apply_undo(){
    Fixture f;
    require(f.before.layers[0].transform.width<f.before.width&&f.before.layers[0].transform.height<f.before.height,"fixture layer is smaller than the canvas");
    panel(f.window,"filter.rgb_split","RGB Split",[&](QDialog& p){
        field(p,"Distance")->setValue(8);field(p,"Blur")->setValue(4);
        for(auto* box:p.findChildren<QCheckBox*>())if(box->text()=="Radial")box->setChecked(true);
        ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"RGB Split Apply did not finish");
    });
    require(f.project.document!=f.before&&f.project.history.undoCount()==1,"RGB Split on a smaller layer commits one edit");
    require(f.project.document->layers.size()==1,"RGB Split on a smaller layer keeps a single layer");
    trigger(f.window,"edit.undo");f.unchanged();
}
void rgb_split_canvas_split_layers(){
    auto doc=fixture({64,32,96,128});
    doc.id=newId();doc.layers[0].id=newId();
    auto mask=std::make_shared<GrayRaster>();mask->width=mask->height=1;mask->pixels={100};
    doc.layers[0].mask=Mask{mask};doc.layers[0].opacity=.5;
    Fixture f(std::move(doc));
    f.project.history.begin("Rename",f.project.document,f.project.active);
    f.project.document->layers[0].name="Renamed";
    f.project.history.end(f.project.document,f.project.active);
    panel(f.window,"filter.rgb_split","RGB Split",[&](QDialog& p){
        field(p,"Distance")->setValue(8);ready(p);require(bool(f.project.effectPreview),"RGB Split preview is installed");
        for(auto* box:p.findChildren<QCheckBox*>())if(box->text()=="Radial")box->setChecked(true);
        ready(p);auto before=f.project.effectPreview;f.click({30,20});ready(p);
        require(f.project.effectPreview&&f.project.effectPreview!=before,"radial RGB Split center updates preview");
        trigger(f.window,"edit.undo");f.unchanged();
        f.project.history.byteLimit=0;
        control<QPushButton>(p,"rgbSplitToLayers")->click();
        wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Split to Layers did not close the panel");
    });
    require(f.project.document->layers.size()==5&&f.project.history.undoCount()==1,"Split to Layers adds original-channel layers");
    require(f.project.document->layers[0]==f.before.layers[0],"Split to Layers preserves the current source including its undone name and mask");
    constexpr std::array names{"Red","Green","Blue","Alpha"};
    constexpr std::array<std::uint8_t,4> intensities{128,64,191,128};
    for(std::size_t i=0;i<names.size();++i){
        const auto& layer=f.project.document->layers[i+1];
        const auto value=intensities[i];
        require(layer.name==names[i]&&!layer.visible&&!layer.mask&&layer.opacity==1&&layer.transform==f.before.layers[0].transform,
                "Split channels are hidden, independent layers at the source placement");
        require(layer.raster->pixel(5,5)==Pixel{value,value,value,255},"Split uses original straight channels");
    }
    require(!f.project.effectPreview,"Split clears the preview");
    require(SoftwareRenderer().render(*f.project.document,0,0,64,48)->rgba()==SoftwareRenderer().render(f.before,0,0,64,48)->rgba(),"Split to Layers preserves the rendered canvas");
    const auto applied=f.project.document;
    trigger(f.window,"edit.undo");f.unchanged();
    trigger(f.window,"edit.redo");require(f.project.document==applied,"Split redo restores all four layers");

    QTemporaryDir temp;require(temp.isValid(),"temporary directory for RGB Split round trip");
    const auto root=std::filesystem::path(temp.path().toStdWString());
    ProjectStore store(makeWicProjectCodec());
    const auto package=root/"split.comp";
    store.save(package,*applied,f.project.active);
    const auto reopened=store.load(package);
    require(reopened.document.layers.size()==5,"saved Split reopens with all layers");
    for(std::size_t i=0;i<names.size();++i){
        const auto& layer=reopened.document.layers[i+1];
        const auto value=intensities[i];
        require(layer.name==names[i]&&!layer.visible&&layer.raster->pixel(5,5)==Pixel{value,value,value,255},
                "reopened Split preserves hidden channel pixels");
    }
    exportDocumentAtomic(f.before,root/"before.png");
    exportDocumentAtomic(reopened.document,root/"after.png");
    require(imaging::WicCodec::decode(root/"before.png").image.pixels==imaging::WicCodec::decode(root/"after.png").image.pixels,
            "hidden split layers preserve flattened PNG pixels after reopen");
}
void rgb_split_canvas_cancel_layers(){
    Fixture f;
    panel(f.window,"filter.rgb_split","RGB Split",[&](QDialog& p){
        ready(p);
        control<QPushButton>(p,"rgbSplitToLayers")->click();
        p.close();
        require(!p.isVisible(),"Split can be cancelled while its channels are pending");
    });
    f.unchanged();require(!f.project.effectPreview,"closing during Split clears the preview");

    auto doc=fixture();doc.id=newId();doc.layers[0].id=newId();
    auto deep=makeDeep(32,24,DeepImage::Format::Unorm16);
    for(int x=0;x<2;++x){auto* pixel=deep->at(x,0);pixel[0]=uint16_t(10001+x);pixel[1]=20003;pixel[2]=30007;pixel[3]=65535;}
    doc.layers[0].deep=deep;doc.layers[0].raster=rasterFromDeep(*deep);
    Fixture wide(std::move(doc));
    panel(wide.window,"filter.rgb_split","RGB Split",[&](QDialog& p){
        ready(p);
        auto answer=[&](QMessageBox::StandardButton button){
            bool answered=false;
            QTimer confirmation;
            QObject::connect(&confirmation,&QTimer::timeout,&wide.window,[&]{
                if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
                    answered=true;confirmation.stop();box->button(button)->click();
                }
            });
            confirmation.start(5);
            control<QPushButton>(p,"rgbSplitToLayers")->click();
            require(answered,"16-bit Split shows a confirmation");
        };
        answer(QMessageBox::Cancel);wide.unchanged();
        require(p.isVisible(),"declining 8-bit channel extraction keeps the filter open");
        answer(QMessageBox::Ok);
        wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"16-bit Split did not finish");
    });
    require(wide.project.document->layers.size()==5&&wide.project.history.undoCount()==1&&
            wide.project.document->layers[0].deep==deep&&!wide.project.document->layers[1].deep,
            "16-bit Split keeps source precision and adds 8-bit channel layers");
    QTemporaryDir temp;require(temp.isValid(),"temporary directory for 16-bit Split round trip");
    const auto root=std::filesystem::path(temp.path().toStdWString());
    ProjectStore store(makeWicProjectCodec());
    store.save(root/"split16.comp",*wide.project.document,wide.project.active);
    const auto reopened=store.load(root/"split16.comp");
    require(reopened.document.layers.size()==5&&reopened.document.layers[0].deep&&
            *reopened.document.layers[0].deep==*deep,"reopened Split preserves all 16-bit source samples");
    for(std::size_t i=1;i<5;++i)
        require(!reopened.document.layers[i].visible&&!reopened.document.layers[i].deep,
                "reopened Split channels remain hidden and 8-bit");
    exportDocumentAtomic(wide.before,root/"before16.png");
    exportDocumentAtomic(reopened.document,root/"after16.png");
    const auto beforePng=imaging::WicCodec::decodeProjectDeepPng(root/"before16.png");
    const auto afterPng=imaging::WicCodec::decodeProjectDeepPng(root/"after16.png");
    require(beforePng->samples==afterPng->samples&&beforePng->at(16,12)[0]==10001&&
            beforePng->at(17,12)[0]==10002&&beforePng->at(16,12)[1]==20003&&
            beforePng->at(16,12)[2]==30007&&beforePng->at(16,12)[3]==65535,
            "16-bit PNG export preserves sub-byte samples after Split and reopen");

    Document photo;photo.id=newId();photo.width=photo.height=5000;
    Layer sourceLayer;sourceLayer.id=newId();sourceLayer.name="Source";
    sourceLayer.transform={0,0,5000,5000};sourceLayer.raster=Raster::filled(5000,5000,{128,64,191,255});
    photo.layers.push_back(sourceLayer);
    auto planes=filters::splitChannels(*sourceLayer.raster,{});
    for(std::size_t i=0;i<planes.size();++i){
        Layer channel;channel.id=newId();channel.name="Channel";channel.visible=false;
        channel.transform=sourceLayer.transform;channel.raster=planes[i];photo.layers.push_back(std::move(channel));
    }
    validateDocument(photo);

    auto crowded=fixture();
    auto source=makeDeep(64,48,DeepImage::Format::Unorm16);
    crowded.layers[0].deep=source;crowded.layers[0].raster=rasterFromDeep(*source);
    const auto large=Raster::filled(5000,5000,{}),almost=Raster::filled(5000,4999,{});
    for(int i=0;i<20;++i){Layer layer;layer.id=newId();layer.name="Hidden";layer.visible=false;
        layer.transform={0,0,1,1};layer.raster=i==19?almost:large;crowded.layers.insert(crowded.layers.begin(),std::move(layer));}
    Fixture full(std::move(crowded));
    panel(full.window,"filter.rgb_split","RGB Split",[&](QDialog& p){
        bool confirmed=false,warned=false;
        QTimer prompts;QObject::connect(&prompts,&QTimer::timeout,&full.window,[&]{
            if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
                if(box->windowTitle()=="Create 8-Bit Channels"){confirmed=true;box->button(QMessageBox::Ok)->click();}
                else if(box->windowTitle()=="Cannot Split to Layers"){
                    warned=box->text().contains("500-megapixel");box->button(QMessageBox::Ok)->click();
                }
            }
        });
        prompts.start(5);control<QPushButton>(p,"rgbSplitToLayers")->click();
        wait([&]{return warned||!p.isVisible();},"Split budget warning did not appear after 16-bit confirmation");
        prompts.stop();
        require(confirmed&&warned&&p.isVisible(),"Split explains when the project pixel limit prevents channel creation");
        full.unchanged();
    });
}

void lens_adjustment_lifecycle(){
    Fixture f;const auto source=f.project.document->layers[0].raster;
    panel(f.window,"adjust.new.lens_effects","Lens Effects",[&](QDialog& p){
        ready(p);require(f.project.history.undoCount()==1,"lens layer creation history");
        auto* canvas=f.project.canvas;
        auto* worker=dynamic_cast<ui::ViewportCompositeJob*>(canvas->findChild<QObject*>("viewportCompositeJob"));
        require(worker&&canvas->viewportBounds().valid&&canvas->deferViewportComposite(),"lens canvas uses a background viewport render");
        const auto initial=worker->epoch();
        p.move(p.pos()+QPoint(40,30));
        require(canvas->deferViewportComposite()&&worker->epoch()==initial,"moving the lens window must reuse the viewport");
        control<QComboBox>(p,"lensEffectMode")->setCurrentIndex(3);
        field(p,"Copies")->setValue(2);field(p,"Copies")->setValue(4);
        ready(p);
        require(canvas->deferViewportComposite()&&worker->epoch()>initial,"new lens settings must request a fresh viewport");
        p.reject();
    });
    require(f.project.document->layers.size()==2&&!f.project.effectPreview&&!f.project.canvas->deferViewportComposite&&f.project.history.undoCount()==1,"lens Cancel retains default layer and detaches the viewport worker");
    const auto created=f.project.document;
    panel(f.window,"adjust.edit","Lens Effects",[&](QDialog& p){require(control<QComboBox>(p,"lensEffectMode")->currentIndex()==0,"lens Cancel restored mode");control<QComboBox>(p,"lensEffectMode")->setCurrentIndex(3);field(p,"Copies")->setValue(3);ready(p);require(bool(f.project.effectPreview),"lens preview");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"lens Apply");});
    const auto applied=f.project.document;require(f.project.history.undoCount()==2&&f.project.document->layers[0].raster==source&&!f.project.effectPreview,"lens source/history/overlay");
    trigger(f.window,"edit.undo");require(f.project.document==created,"lens undo");trigger(f.window,"edit.redo");require(f.project.document==applied,"lens redo");
    panel(f.window,"adjust.edit","Lens Effects",[&](QDialog& p){require(control<QComboBox>(p,"lensEffectMode")->currentIndex()==3&&field(p,"Copies")->value()==3,"lens controls restored");control<QComboBox>(p,"lensEffectMode")->setCurrentIndex(4);p.reject();});
    require(f.project.document==applied&&!f.project.effectPreview,"lens edit Cancel");
}
void lens_native_canvas(){
    auto document=fixture({16,16,16,255});
    document.width=1366;document.height=2048;
    auto& layer=document.layers.front();
    layer.transform={0,0,1366,2048};
    layer.raster=Raster::filled(1366,2048,{16,16,16,255});
    const std::vector<Pixel> light(96*96,{255,255,255,255});
    layer.raster=layer.raster->replacing(539,976,96,96,light.data(),96);
    Fixture f(std::move(document));
    auto& canvas=*f.project.canvas;
    canvas.zoomAt(1.5,canvas.contentRect().center());
    const auto readBlue=[&]{
        const auto point=canvas.viewMapping().toView({683,1024});
        const auto frame=canvas.captureRendered();
        const double dpr=canvas.devicePixelRatioF();
        return frame.pixelColor(int(point.x*dpr),int(point.y*dpr)).blue();
    };
    const int original=readBlue();
    panel(f.window,"adjust.new.lens_effects","Lens Effects",[&](QDialog& p){
        ready(p);
        wait([&]{return readBlue()>original+4;},"Lens Effects never reached the Windows canvas at 150% zoom");
        field(p,"Strength")->setValue(0);
        ready(p);
        wait([&]{return readBlue()==original;},"zero flare strength did not restore the original canvas pixels");
        field(p,"Strength")->setValue(75);
        ready(p);
        wait([&]{return readBlue()>original+4;},"changing flare strength did not update the Windows canvas");
        apply(p)->click();
        wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"native Lens Apply did not close");
    });
    require(readBlue()>original+4,"Apply lost the flare on the Windows canvas");
    trigger(f.window,"edit.undo");
    trigger(f.window,"edit.undo");
    require(readBlue()==original,"Undo did not restore the original Windows canvas");
}
void lens_large_adjustment_ui(){
    Document d;d.id="large-lens";d.width=2240;d.height=3360;
    auto image=Raster::filled(4,4,{32,32,32,255});const Pixel white{255,255,255,255};
    image=image->replacing(2,1,1,1,&white,1);
    Layer layer;layer.id="photo";layer.name="Photo";layer.transform={0,0,double(d.width),double(d.height),0,false,false,Transform::Sampling::Nearest};
    layer.raster=image;d.layers={layer};Fixture f(d);
    const auto view=[&]{return f.project.canvas->viewportProvider(0,0,d.width,d.height,8).raster->rgba();};
    const auto baseline=view();
    panel(f.window,"adjust.new.lens_effects","Lens Effects",[&](QDialog& p){
        auto* mode=control<QComboBox>(p,"lensEffectMode");
        for(int index=0;index<mode->count();++index){
            mode->setCurrentIndex(index);ready(p);
            require(bool(f.project.effectPreview),"large Lens preview missing");
            require(view()!=baseline,"large Lens mode did not reach viewport");
        }
        apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"large Lens Apply did not close",120000);
    });
    require(f.project.document->layers.size()==2&&!f.project.effectPreview&&view()!=baseline,"large Lens Apply did not reach viewport");
    trigger(f.window,"edit.undo");trigger(f.window,"edit.undo");
    require(view()==baseline,"large Lens undo did not restore viewport");
}
void tonal_lifecycle(){
    Fixture f;const auto source=f.project.document->layers[0].raster;
    panel(f.window,"adjust.new.tonal_contrast","Tonal Contrast",[&](QDialog& p){ready(p);require(f.project.history.undoCount()==1,"creation history");field(p,"Amount")->setValue(81);ready(p);p.reject();});
    require(f.project.document->layers.size()==2&&!f.project.effectPreview&&f.project.history.undoCount()==1,"cancel creation settings");const auto created=f.project.document;
    panel(f.window,"adjust.edit","Tonal Contrast",[&](QDialog& p){require(field(p,"Amount")->value()==50,"cancel restored defaults");field(p,"Amount")->setValue(80);field(p,"Radius")->setValue(5);field(p,"Shadows")->setValue(-50);field(p,"Midtones")->setValue(10);field(p,"Highlights")->setValue(90);ready(p);require(bool(f.project.effectPreview),"preview available");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"tonal Apply");});
    const auto applied=f.project.document;require(f.project.history.undoCount()==2&&f.project.document->layers[0].raster==source&&!f.project.effectPreview,"apply history and overlay");trigger(f.window,"edit.undo");require(f.project.document==created,"undo restores settings");trigger(f.window,"edit.redo");require(f.project.document==applied,"redo restores settings");
    panel(f.window,"adjust.edit","Tonal Contrast",[&](QDialog& p){require(field(p,"Shadows")->value()==-50&&field(p,"Radius")->value()==5,"saved controls");field(p,"Amount")->setValue(10);p.reject();});require(f.project.document==applied&&!f.project.effectPreview,"cancel restores document");
}

void sharpen_lifecycle(){
    Fixture f;const auto source=f.project.document->layers[0].raster;
    panel(f.window,"adjust.new.sharpen","Sharpen",[&](QDialog& p){ready(p);require(f.project.history.undoCount()==1,"creation history");field(p,"Amount")->setValue(81);ready(p);p.reject();});
    require(f.project.document->layers.size()==2&&!f.project.effectPreview&&f.project.history.undoCount()==1,"cancel creation settings");const auto created=f.project.document;
    panel(f.window,"adjust.edit","Sharpen",[&](QDialog& p){require(field(p,"Amount")->value()==100,"cancel restored defaults");field(p,"Amount")->setValue(80);field(p,"Radius")->setValue(5);ready(p);require(bool(f.project.effectPreview),"preview available");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"sharpen Apply");});
    const auto applied=f.project.document;require(f.project.history.undoCount()==2&&f.project.document->layers[0].raster==source&&!f.project.effectPreview,"apply history and overlay");trigger(f.window,"edit.undo");require(f.project.document==created,"undo restores settings");trigger(f.window,"edit.redo");require(f.project.document==applied,"redo restores settings");
    panel(f.window,"adjust.edit","Sharpen",[&](QDialog& p){require(field(p,"Radius")->value()==5,"saved controls");field(p,"Amount")->setValue(10);p.reject();});require(f.project.document==applied&&!f.project.effectPreview,"cancel restores document");
}

Document noisyFixture(){
    auto d=fixture();d.id="33333333-3333-4333-8333-333333333333";d.layers[0].id="44444444-4444-4444-8444-444444444444";d.layers[0].transform={0,0,64,48};
    std::vector<uint8_t> pixels(64*48*4);
    for(int y=0;y<48;++y)for(int x=0;x<64;++x){const int grain=(x*37+y*101+x*y*13)%41-20,tint=(x*53+y*29)%31-15;auto* p=&pixels[size_t(y*64+x)*4];p[0]=uint8_t(120+grain+tint);p[1]=uint8_t(120+grain);p[2]=uint8_t(120+grain-tint);p[3]=255;}
    d.layers[0].raster=Raster::fromRgba(64,48,pixels.data(),256);return d;
}
void reduce_noise_adjustment_lifecycle(){
    noise::clear();Fixture f(noisyFixture());const auto source=f.project.document->layers[0].raster;
    ui::ReduceNoiseJob* job=nullptr;for(auto* child:f.window.findChildren<QObject*>())if(child->objectName()=="reduceNoiseJob")job=static_cast<ui::ReduceNoiseJob*>(child);
    require(job,"Reduce Noise job");
    const auto exact=[&](const Document& document){return SoftwareRenderer().render(document,0,0,64,48)->rgba();};
    const auto shown=[&]{auto view=f.project.canvas->viewportProvider(0,0,64,48,1);require(bool(view.raster),"canvas raster");std::vector<uint8_t> result;for(int y=0;y<48;++y)for(int x=0;x<64;++x){const auto p=view.raster->pixel(x-int(view.documentX),y-int(view.documentY));result.insert(result.end(),{p.r,p.g,p.b,p.a});}return result;};
    const auto settled=[&]{wait([&]{f.project.canvas->viewportProvider(0,0,64,48,1);return !job->busy()&&noise::missing(f.project.effectPreview?*f.project.effectPreview:*f.project.document).empty();},"Reduce Noise did not settle");};
    panel(f.window,"adjust.new.reduce_noise","Reduce Noise",[&](QDialog& p){
        ready(p);
        for(const auto& name:QStringList{"Strength","Preserve Details","Color Noise"}){auto* spin=field(p,name);require(spin->minimum()==0&&spin->maximum()==100&&spin->value()==50&&spin->suffix()==" %","reduce noise layer control range, default and unit");}
        settled();field(p,"Strength")->setValue(100);ready(p);settled();p.reject();});
    require(f.project.document->layers.size()==2&&f.project.history.undoCount()==1&&!f.project.effectPreview,"Cancel keeps only the created layer");
    const auto created=f.project.document;
    require(created->layers[1].adjustmentJson==effects::defaultAdjustmentJson("Reduce Noise")||effects::reduceNoiseAdjustment(created->layers[1].adjustmentJson)->strength==50,"Cancel restores the default settings");
    // The canvas never computes on this thread: it shows the unfiltered picture until the worker is done.
    noise::clear();const auto computed=noise::computations();
    require(shown()==source->rgba()&&noise::computations()==computed&&job->busy(),"the first render waits for the worker");
    wait([&]{return !job->busy();},"Reduce Noise worker did not finish");
    require(noise::computations()==computed+1&&shown()==exact(*created)&&shown()!=source->rgba(),"the finished picture reaches the canvas");
    f.project.canvas->viewportProvider(8,8,32,24,.5);f.project.canvas->viewportProvider(0,0,64,48,2);f.project.canvas->navigatorProvider(64);
    require(!job->busy()&&noise::computations()==computed+1,"pan, zoom and navigator reuse the picture");
    // Content that is replaced while the delay runs is never computed.
    auto first=*created;first.layers[0].opacity=.9;auto second=*created;second.layers[0].opacity=.8;
    job->request(&f.project,first);job->request(&f.project,second);
    wait([&]{return !job->busy();},"replaced request did not finish");
    require(noise::computations()==computed+2&&noise::missing(second).empty()&&noise::missing(first).size()==1,"only the latest content is computed");
    // A request that is no longer shown leaves the document alone.
    job->request(&f.project,first);job->request(&f.project,*created);
    require(!job->busy(),"returning to cached content cancels the work");
    panel(f.window,"adjust.edit","Reduce Noise",[&](QDialog& p){field(p,"Strength")->setValue(90);field(p,"Preserve Details")->setValue(20);field(p,"Color Noise")->setValue(70);ready(p);require(bool(f.project.effectPreview),"preview available");settled();require(shown()==exact(*f.project.effectPreview),"the preview shows its own picture");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"reduce noise layer Apply");});
    const auto applied=f.project.document;settled();
    require(f.project.history.undoCount()==2&&applied->layers[0].raster==source&&!f.project.effectPreview&&shown()==exact(*applied),"Apply keeps the source pixels and adds one step");
    trigger(f.window,"edit.undo");require(f.project.document==created,"undo restores settings");settled();require(shown()==exact(*created),"undo shows the earlier picture");
    trigger(f.window,"edit.redo");require(f.project.document==applied,"redo restores settings");settled();require(shown()==exact(*applied),"redo shows the applied picture");
    panel(f.window,"adjust.edit","Reduce Noise",[&](QDialog& p){require(field(p,"Preserve Details")->value()==20&&field(p,"Color Noise")->value()==70,"saved controls");field(p,"Strength")->setValue(10);p.reject();});
    require(f.project.document==applied&&!f.project.effectPreview&&f.project.history.undoCount()==2,"Cancel restores the applied layer");settled();require(shown()==exact(*applied),"cancel leaves no late result");
    QTemporaryDir temp;ProjectStore store(makeWicProjectCodec());const auto package=std::filesystem::path(temp.filePath("noise.comp").toStdWString());
    store.save(package,*applied,f.project.active);noise::clear();const auto loaded=store.load(package);require(loaded.readVersion==24&&exact(loaded.document)==exact(*applied),"saved project reopens with the same pixels");
    const auto png=std::filesystem::path(temp.filePath("noise.png").toStdWString());exportDocumentAtomic(loaded.document,png);require(imaging::WicCodec::decode(png).image.pixels==exact(*applied),"export matches the composite");
    // A document past the budget is reported once and not retried.
    Document large;large.id="55555555-5555-4555-8555-555555555555";large.width=10000;large.height=9000;auto dot=fixture().layers[0];dot.transform={0,0,32,24};large.layers={dot,applied->layers[1]};
    int failures=0;ui::ReduceNoiseJob reporter([&](const void*,ui::ReduceNoiseJob::State state,const QString& error){if(state==ui::ReduceNoiseJob::State::Failed&&error.contains("83 megapixels"))++failures;},nullptr);
    reporter.request(&large,large);wait([&]{return !reporter.busy();},"budget failure");reporter.request(&large,large);require(!reporter.busy()&&failures==1,"a failure is reported once");
}
void reduce_noise_adjustment_hdr_refusal(){
    auto d=fixture();auto deep=makeDeep(32,24,DeepImage::Format::HalfFloat);d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);require(deep->isHdr(),"HDR fixture");
    Fixture f(d);QString reported;QTimer dismiss;dismiss.setInterval(10);
    QObject::connect(&dismiss,&QTimer::timeout,&f.window,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){reported=box->text();box->accept();}});
    dismiss.start();trigger(f.window,"adjust.new.reduce_noise");wait([&]{return !reported.isEmpty();},"no refusal was shown");
    f.unchanged();require(reported.contains("8-bit only"),"HDR documents are refused with a reason");
}

void vignette_lifecycle(){
    auto swatch=[](QDialog& panel,const QColor& expected){auto* button=control<QAbstractButton>(panel,"vignetteColor");auto image=button->grab().toImage();if(button->size()!=QSize(22,22))throw std::runtime_error("Vignette swatch size: "+std::to_string(button->width())+"x"+std::to_string(button->height()));require(button->text().isEmpty()&&image.pixelColor(image.rect().center())==expected,"Vignette displays the selected color as a filled square");};
    Fixture f;const auto source=f.project.document->layers[0].raster;
    panel(f.window,"adjust.new.vignette","Vignette",[&](QDialog& p){ready(p);swatch(p,QColor(Qt::black));require(f.project.history.undoCount()==1,"creation is one undo step");field(p,"Amount")->setValue(81);ready(p);p.reject();});
    require(f.project.document->layers.size()==2&&!f.project.effectPreview&&f.project.history.undoCount()==1,"Cancel retains created layer only");
    const auto created=f.project.document;const auto id=f.project.active;
    panel(f.window,"adjust.edit","Vignette",[&](QDialog& p){require(field(p,"Amount")->value()==35,"Cancel restored defaults");field(p,"Amount")->setValue(81);field(p,"Midpoint")->setValue(18);field(p,"Roundness")->setValue(-42);field(p,"Feather")->setValue(37);field(p,"Highlights")->setValue(67);ready(p);bool pickerOpened=false;QTimer::singleShot(0,&f.window,[&]{if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){pickerOpened=picker->windowTitle()=="Vignette Color";picker->setCurrentColor(Qt::red);swatch(p,QColor(Qt::red));picker->reject();}});control<QAbstractButton>(p,"vignetteColor")->click();require(pickerOpened,"Vignette opens the Stroke Color window");swatch(p,QColor(Qt::black));QTimer::singleShot(0,&f.window,[&]{if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){picker->setCurrentColor(QColor("#3399cc"));swatch(p,QColor("#3399cc"));picker->accept();}});control<QAbstractButton>(p,"vignetteColor")->click();swatch(p,QColor("#3399cc"));ready(p);require(bool(f.project.effectPreview),"vignette live preview");require(!preview(p)->isVisible(),"vignette adjustment layer has no Preview");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"vignette Apply");});
    const auto applied=f.project.document;require(f.project.history.undoCount()==2&&f.project.active==id&&f.project.document->layers[0].raster==source&&!f.project.effectPreview,"Apply preserves source identity history and clears overlay");
    trigger(f.window,"edit.undo");require(f.project.document==created,"first Undo restores creation settings");trigger(f.window,"edit.undo");require(f.project.document==f.before,"second Undo removes created layer");trigger(f.window,"edit.redo");trigger(f.window,"edit.redo");require(f.project.document==applied,"Redo restores applied settings");
    panel(f.window,"adjust.edit","Vignette",[&](QDialog& p){require(field(p,"Roundness")->value()==-42&&field(p,"Highlights")->value()==67,"controls restore existing values");swatch(p,QColor("#3399cc"));field(p,"Amount")->setValue(99);p.reject();});
    require(f.project.document==applied&&!f.project.effectPreview&&f.project.history.undoCount()==2,"Cancel restores applied document and history");
}

void live_filter_adjustments(){
    Fixture f;
    panel(f.window,"adjust.new.progressive","Progressive Blur",[&](QDialog& p){field(p,"To")->setValue(4);ready(p);require(bool(f.project.effectPreview),"live Progressive Blur preview");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"live Progressive Blur Apply");});
    require(f.project.document->layers.size()==2&&f.project.document->layers[1].adjustmentJson.find("Progressive Blur")!=std::string::npos,"Progressive Blur adjustment layer committed");
    panel(f.window,"adjust.new.bloom_glow","Bloom / Glow",[&](QDialog& p){field(p,"Amount")->setValue(55);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"live Bloom / Glow Apply");});
    panel(f.window,"adjust.new.rgb_split","RGB Split",[&](QDialog& p){field(p,"Distance")->setValue(7);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"live RGB Split Apply");});
    require(f.project.document->layers.size()==4,"three filter adjustment layers exist");
    const auto withLayers=f.project.document;
    trigger(f.window,"edit.undo");require(f.project.document!=withLayers,"RGB Split adjustment edit is undoable");
}
void filter_preview_checkbox(){Fixture f;panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);preview(p)->setChecked(false);QApplication::processEvents();require(f.visible(16,12)==Pixel{80,100,120,255},"filter Preview off restores original canvas");f.unchanged();});f.unchanged();}
void filter_mask_growth(){auto d=fixture();auto mask=std::make_shared<GrayRaster>();mask->width=32;mask->height=24;mask->pixels.assign(32*24,255);for(int y=0;y<24;++y)for(int x=0;x<16;++x)mask->pixels[size_t(y)*32+x]=0;d.layers[0].mask=Mask{mask,false,true,{}};Fixture f(d);panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"masked filter Apply did not finish");});const auto& layer=f.project.document->layers[0];require(layer.raster->width!=32,"blur fixture grows source grid");require(layer.mask&&layer.mask->raster->width==layer.raster->width&&layer.mask->raster->height==layer.raster->height,"grown filter carries attached mask to output grid");require(!layer.mask->enabled&&layer.mask->linked&&!layer.mask->placement,"mask growth preserves enabled/link/placement metadata");trigger(f.window,"edit.undo");f.unchanged();}
void pending_edit_guards(){Fixture f;panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){require(!QApplication::activeModalWidget(),"pending guard checked for real nonmodal session");require(!action(f.window,"adjust.levels")->isEnabled()&&!action(f.window,"layer.new")->isEnabled(),"pending edit blocks second adjustment and layer mutation");auto old=f.project.canvas->zoom;trigger(f.window,"view.actual");require(f.project.canvas->zoom==1&&old>0,"View Actual Pixels remains available");require(p.isVisible(),"navigation keeps panel open");f.unchanged();});f.unchanged();}
void existing_live_preview_cancel(){auto d=fixture();Layer adjustment;adjustment.id=newId();adjustment.name="Exposure";adjustment.transform={0,0,64,48};adjustment.adjustmentJson=effects::defaultAdjustmentJson("Exposure");d.layers.push_back(adjustment);Fixture f(d);const auto expected=exposurePixel(f.before,1);panel(f.window,"adjust.edit","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);require(f.visible()==expected,"existing live adjustment previews in canvas");f.unchanged();});f.unchanged();}
void latest_preview_wins(){Fixture f;const auto expected=exposurePixel(f.before,.5);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){auto* exposure=field(p,"Exposure");exposure->setValue(1);exposure->setValue(2);exposure->setValue(.5);ready(p);require(f.visible()==expected,"newest pending settings win canvas preview");f.unchanged();});f.unchanged();}

ui::EditPanelSession* editSession(MainWindow& window,const QDialog& panel){for(auto* object:window.findChildren<QObject*>())if(auto* session=dynamic_cast<ui::EditPanelSession*>(object);session&&session->panel()==&panel)return session;throw std::runtime_error("panel session");}
void clickApply(QDialog& panel){apply(panel)->click();wait([guard=QPointer<QDialog>(&panel)]{return !guard||!guard->isVisible();},"live adjustment Apply");}
// A layer's eye, not a panel checkbox, compares the picture with and without an adjustment layer.
void live_panel_without_preview(){
    auto d=fixture();Layer adjustment;adjustment.id=newId();adjustment.name="Exposure";adjustment.transform={0,0,64,48};adjustment.adjustmentJson=effects::defaultAdjustmentJson("Exposure");d.layers.push_back(adjustment);Fixture f(d);
    const Pixel plain{80,100,120,255};
    panel(f.window,"adjust.edit","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);clickApply(p);});
    const auto applied=f.project.document;require(applied!=f.before&&f.project.history.undoCount()==1,"first edit of the existing layer applied");
    auto* tree=f.window.findChild<QTreeWidget*>("layersTree");auto* layers=tree?ui::LayerPanelController::find(tree):nullptr;require(layers,"Layers panel controller");
    panel(f.window,"adjust.edit","Exposure",[&](QDialog& p){require(!preview(p)->isVisible(),"existing adjustment layer panel shows no Preview");const auto eye=layers->visibilityControl(adjustment.id);require(eye&&!eye->enabled,"the eye is unavailable while the panel is open");field(p,"Exposure")->setValue(-1);ready(p);require(f.visible()==exposurePixel(f.before,-1),"existing adjustment previews the edited value");
        auto* session=editSession(f.window,p);require(session->updateAdjustmentSettings(session->adjustmentSettings(),false),"complete settings accepted");require(!preview(p)->isVisible(),"Preview stays hidden");ready(p);require(f.visible()==exposurePixel(f.before,-1),"live preview cannot be switched off without a checkbox");});
    require(f.project.document==applied&&!f.project.effectPreview&&f.project.history.undoCount()==1,"Cancel restores the document and history from before the edit");
    panel(f.window,"adjust.edit","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(-1);ready(p);clickApply(p);});
    const auto second=f.project.document;require(second!=applied&&f.project.history.undoCount()==2,"second edit applied");
    trigger(f.window,"edit.undo");require(f.project.document==applied,"Undo restores the previous settings");trigger(f.window,"edit.redo");require(f.project.document==second,"Redo restores the new settings");
    require(layers->visibilityControl(adjustment.id)&&layers->visibilityControl(adjustment.id)->enabled,"the eye is available after the panel closes");
    layers->toggleVisibilityControl(adjustment.id);QApplication::processEvents();require(!f.project.document->layers.back().visible&&f.visible()==plain,"the closed adjustment's eye shows the picture without it");

    for(const auto& [command,title,control_,value]:{std::tuple{"adjust.new.levels","Levels","levelsValue0",40.},std::tuple{"adjust.new.hue_saturation","Hue/Saturation","hueValue0",90.}}){
        Fixture fresh;
        panel(fresh.window,command,title,[&](QDialog& p){require(!preview(p)->isVisible(),"new adjustment layer panel shows no Preview");ready(p);const auto created=fresh.project.document;const auto neutral=fresh.visible();control<QDoubleSpinBox>(p,control_)->setValue(value);ready(p);require(fresh.visible()!=neutral&&fresh.project.document==created,"new adjustment previews without changing the document");});
        require(fresh.project.history.undoCount()==1&&fresh.visible()==plain,"Cancel keeps only the created layer");
    }
    {Fixture curves;QPointer<QDialog> closed;
        panel(curves.window,"adjust.new.curves","Curves",[&](QDialog& p){require(!preview(p)->isVisible(),"Curves adjustment layer panel shows no Preview");ready(p);closed=&p;auto* focus=QApplication::focusWidget();require(focus&&(focus==&p||p.isAncestorOf(focus))&&focus->isVisible(),"a panel without decimal fields keeps keyboard focus");QTest::keyClick(focus,Qt::Key_Escape);require(!p.isVisible(),"Escape closes the panel");});
        require(!curves.project.effectPreview&&curves.project.history.undoCount()==1,"Escape cancels the Curves edit");}
    {Fixture destructive;panel(destructive.window,"adjust.exposure","Exposure",[&](QDialog& p){require(preview(p)->isVisible(),"destructive adjustment keeps Preview");});destructive.unchanged();}
}
void levels_reset_beside_channel(){
    const auto defaults=effects_tools::levelsFromAdjustmentJson(effects::defaultAdjustmentJson("Levels"));
    for(const auto& [command,live]:{std::pair{"adjust.levels",false},std::pair{"adjust.new.levels",true}}){
        Fixture f;
        panel(f.window,command,"Levels",[&](QDialog& p){ready(p);const auto before=f.project.document;
            auto* reset=control<QPushButton>(p,"levelsReset");auto* channel=control<QComboBox>(p,"levelsChannel");auto* histogram=control<QWidget>(p,"levelsAdvancedControls");
            const auto bounds=[&](QWidget* widget){return QRect(widget->mapTo(&p,QPoint(0,0)),widget->size());};
            require(reset->text()=="Reset"&&reset->accessibleName()=="Reset Levels"&&channel->accessibleName()=="Channel","Reset and Channel names");
            require(std::abs(bounds(reset).center().y()-bounds(channel).center().y())<=2,"Reset shares the Channel row");
            require(bounds(reset).left()>bounds(channel).right()&&std::abs(bounds(reset).right()-bounds(histogram).right())<=2,"Reset sits across from Channel at the right edge");
            require(bounds(reset).bottom()<bounds(histogram).top(),"Reset is above the histogram");
            control<QDoubleSpinBox>(p,"levelsValue0")->setValue(40);channel->setCurrentIndex(1);control<QDoubleSpinBox>(p,"levelsValue2")->setValue(200);ready(p);
            auto* session=editSession(f.window,p);require(!(effects_tools::levelsFromAdjustmentJson(session->adjustmentSettings())==defaults),"two channels edited");
            reset->click();ready(p);require(effects_tools::levelsFromAdjustmentJson(session->adjustmentSettings())==defaults,"Reset restores every Levels default");
            require(channel->currentIndex()==0&&control<QDoubleSpinBox>(p,"levelsValue0")->value()==0&&control<QDoubleSpinBox>(p,"levelsValue2")->value()==255,"controls show the defaults");
            require(f.project.document==before,"Levels edits and Reset stay in the draft until Apply");});
        require(f.project.document->layers.front()==f.before.layers.front()&&f.project.history.undoCount()==(live?1u:0u),"closing the panel keeps the pixels");
    }
}

void adjustment_reduced_preview_full_apply(){auto d=fixture();d.width=4096;d.height=4;d.layers[0].transform={0,0,4096,4};d.layers[0].raster=Raster::filled(4096,4,{40,60,80,255});Fixture f(d);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);require(f.project.effectPreview&&f.project.effectPreview->layers[0].raster->width==2048,"source FilterEdit preview limit2048");f.unchanged();apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"source-size Apply completed");});require(f.project.document->layers[0].raster->width==4096&&f.project.history.undoCount()==1,"full Apply preserves original grid");trigger(f.window,"edit.undo");f.unchanged();}
void levels_reduced_preview_full_apply(){auto d=fixture();d.width=9001;d.height=3;d.layers[0].transform={0,0,9001,3};d.layers[0].raster=Raster::filled(9001,3,{80,80,80,255});Fixture f(d);panel(f.window,"adjust.levels","Levels",[&](QDialog& p){control<QDoubleSpinBox>(p,"levelsValue0")->setValue(40);ready(p);require(f.project.effectPreview&&f.project.effectPreview->layers[0].raster->width==8000,"source Levels preview limit8000");f.unchanged();apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"source-size Levels Apply completed");});require(f.project.document->layers[0].raster->width==9001&&f.project.history.undoCount()==1,"Levels Apply preserves original grid");trigger(f.window,"edit.undo");f.unchanged();}
void worker_cancel_no_late_result(){auto d=fixture();d.width=2000;d.height=2000;d.layers[0].transform={0,0,2000,2000};d.layers[0].raster=Raster::filled(2000,2000,{40,60,80,255});Fixture f(d);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(2);p.reject();f.unchanged();require(!f.project.effectPreview,"Cancel clears canvas draft immediately");});wait([&]{for(auto* object:f.window.findChildren<QObject*>())if(dynamic_cast<ui::EditPanelSession*>(object))return false;return true;},"cancelled worker retired without publishing");f.unchanged();require(!f.project.effectPreview,"finished cancelled worker cannot resurrect draft");}
void palette_visible_preview(){Fixture f;const auto expected=exposurePixel(f.before,1);panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);trigger(f.window,"palette.foreground");PaletteDialog* picker=nullptr;for(auto* object:f.window.findChildren<QObject*>())if(auto* candidate=dynamic_cast<PaletteDialog*>(object);candidate&&candidate->isVisible())picker=candidate;require(picker,"source palette opens over active adjustment");f.click({30,20});auto actual=picker->color().quantized();require(actual.red==expected.r/255.&&actual.green==expected.g/255.&&actual.blue==expected.b/255.,"palette samples displayed adjustment rather than canonical pixels");picker->reject();f.unchanged();});f.unchanged();}
void filter_mask_placed_unchanged(){auto d=fixture();auto mask=std::make_shared<GrayRaster>();mask->width=2;mask->height=2;mask->pixels={0,64,128,255};d.layers[0].mask=Mask{mask,false,false,Transform{20,15,9,7}};const auto original=*d.layers[0].mask;Fixture f(d);panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"placed-mask Apply completed");});require(f.project.document->layers[0].mask==original,"explicit mask placement and pixels preserved across filter growth");trigger(f.window,"edit.undo");f.unchanged();}
void filter_solid_mask_unchanged(){auto d=fixture();auto mask=std::make_shared<GrayRaster>();mask->width=mask->height=1;mask->pixels={255};d.layers[0].mask=Mask{mask,true,false,{}};const auto original=*d.layers[0].mask;Fixture f(d);panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"solid-mask Apply completed");});require(f.project.document->layers[0].mask==original,"source uniform1x1 mask stays constant without growth allocation");trigger(f.window,"edit.undo");f.unchanged();}
void filter_mask_pretrim_order(){auto d=fixture();auto mask=std::make_shared<GrayRaster>();mask->width=32;mask->height=24;mask->pixels.assign(32*24,255);for(int y=0;y<24;++y)for(int x=0;x<16;++x)mask->pixels[size_t(y)*32+x]=0;d.layers[0].mask=Mask{mask,false,false,{}};Fixture f(d);panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);require(f.project.effectPreview&&f.project.effectPreview->layers[0].mask->placement==d.layers[0].transform,"preview pins original attached mask placement");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"mask-order Apply completed");});const auto& out=f.project.document->layers[0];require(out.mask&&out.mask->raster&&out.raster->width<54&&out.raster->height<46,"blur was padded11 then trimmed");const auto& actual=*out.mask->raster;for(int y=0;y<actual.height;++y)for(int x=0;x<actual.width;++x){const double sx=-11+(x+.5)*54/actual.width,sy=-11+(y+.5)*46/actual.height;double expected=255;if(sx>=0&&sy>=0&&sx<32&&sy<24){const double fx=sx-.5;const int ix=int(std::floor(fx));const auto pixel=[](int xx){return std::clamp(xx,0,31)<16?0.:255.;};expected=pixel(ix)*(1-(fx-ix))+pixel(ix+1)*(fx-ix);}require(actual.pixel(x,y)==uint8_t(std::lround(expected)),"mask samples pretrim padded placement using final grid size");}require(!out.mask->enabled&&!out.mask->linked&&!out.mask->placement,"mask metadata survives exact carry");trigger(f.window,"edit.undo");f.unchanged();}
void filter_mask_canvas_trim(){
    Document d;d.id="canvas-mask";d.width=64;d.height=48;
    Layer layer;layer.id="pixels";layer.name="Pixels";layer.transform={0,0,64,48};
    layer.raster=Raster::filled(64,48,{});
    {auto pixels=layer.raster->rgba();for(int y=8;y<40;++y)for(int x=16;x<48;++x){auto i=size_t(y)*64+x;pixels[i*4]=80;pixels[i*4+1]=100;pixels[i*4+2]=120;pixels[i*4+3]=255;}layer.raster=Raster::fromRgba(64,48,pixels.data(),size_t(64)*4);}
    auto mask=std::make_shared<GrayRaster>();mask->width=64;mask->height=48;mask->pixels.resize(64*48);
    for(int y=0;y<48;++y)for(int x=0;x<64;++x)mask->pixels[size_t(y)*64+x]=uint8_t(x<32?0:255);
    layer.mask=Mask{mask,true,true,{}};d.layers={layer};
    const auto originalMask=*mask;const auto originalTransform=layer.transform;
    Fixture f(d);
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"canvas-sized masked filter Apply did not finish");});
    const auto& out=f.project.document->layers[0];
    require(out.raster&&(out.raster->width!=64||out.raster->height!=48||out.transform!=originalTransform),"canvas-sized blur trimmed transparent margins");
    require(out.mask&&out.mask->raster&&out.mask->raster->width==out.raster->width&&out.mask->raster->height==out.raster->height,"trimmed canvas layer carries attached mask to output grid");
    for(int y=0;y<out.mask->raster->height;++y)for(int x=0;x<out.mask->raster->width;++x){
        const auto point=out.transform.fromUnit({(x+.5)/out.raster->width,(y+.5)/out.raster->height});
        const auto expected=graphics::sampleMask(originalMask,originalTransform.toUnit(point),Transform::Sampling::High,0);
        require(out.mask->raster->pixel(x,y)==uint8_t(std::clamp(std::lround(expected*255),0L,255L)),"trimmed mask stays aligned in document space");
    }
    require(out.mask->enabled&&out.mask->linked&&!out.mask->placement,"canvas trim preserves mask metadata");
    const auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"canvas trim mask redo restores output");
}
void property_step_and_slider(){Fixture f;panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){auto* exposure=field(p,"Exposure");exposure->setFocus();QTest::keyClick(exposure,Qt::Key_Up,Qt::ShiftModifier);require(exposure->value()==.1,"source Exposure precision2 uses Shift ten0.01 steps");bool found=false;for(auto* slider:p.findChildren<QSlider*>())if(slider->accessibleName()=="Exposure slider"){found=true;slider->setValue(5250);}require(found&&exposure->value()==1,"Exposure slider and exact field share state");f.unchanged();});f.unchanged();}
void hdr_conversion_cancel_undo(){
    auto d=fixture();auto deep=makeDeep(32,24);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{2,1,.5f,1});d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture f(d);
    auto confirm=[&](QMessageBox::StandardButton choice){bool answered=false;QTimer::singleShot(0,&f.window,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){answered=true;box->button(choice)->click();}});trigger(f.window,"layer.convert_hdr");require(answered,"HDR conversion confirmation missing");};
    confirm(QMessageBox::Cancel);f.unchanged();require(!ui::LastFilterJob::find(&f.window),"Declined conversion started worker");
    confirm(QMessageBox::Ok);auto* job=ui::LastFilterJob::find(&f.window);require(job,"HDR conversion worker missing");job->cancel();wait([&]{return !ui::LastFilterJob::find(&f.window);},"Cancelled conversion did not retire");f.unchanged();require(!f.project.projectBusy,"Cancelled conversion left project busy");
    confirm(QMessageBox::Ok);wait([&]{return !ui::LastFilterJob::find(&f.window);},"HDR conversion did not finish");require(f.project.history.undoCount()==1&&!f.project.document->layers[0].deep->isHdr()&&f.project.document->layers[0].deep->pixel(0,0)[0]==1,"Conversion did not clip in one undo step");trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(!f.project.document->layers[0].deep->isHdr(),"Conversion redo lost 16-bit result");
}
void hdr_adjustment_apply_cancel_undo(){
    auto d=fixture();auto deep=makeDeep(32,24);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{float(linearToSrgb(4)),1,.5f,1});d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture f(d);
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(-2);ready(p);f.unchanged();require(f.project.effectPreview&&f.project.effectPreview->layers[0].deep&&f.project.effectPreview->layers[0].deep->isHdr(),"HDR exposure preview lost retained pixels");require(std::abs(srgbToLinear(f.project.effectPreview->layers[0].deep->pixel(0,0)[0])-1)<.006,"HDR exposure preview used clipped pixels");require(f.visible().r>=254,"HDR exposure preview failed");});f.unchanged();require(!f.project.effectPreview,"HDR Cancel left a preview installed");
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(-1);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"HDR Apply did not finish");});
    require(f.project.history.undoCount()==1,"HDR Apply did not create exactly one history entry");require(f.project.document->layers[0].deep&&f.project.document->layers[0].deep->isHdr(),"HDR Apply lost retained pixels");require(!f.project.effectPreview,"HDR Apply left a preview installed");require(std::abs(srgbToLinear(f.project.document->layers[0].deep->pixel(0,0)[0])-2)<.006,"HDR Apply used clipped source");const auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied&&f.project.history.undoCount()==1,"HDR redo did not restore the exact applied result");
}

void hdr_filter_apply_cancel_undo(){
    auto d=fixture();auto deep=makeDeep(32,24);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{2,1,.5f,1});d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture f(d);
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);f.unchanged();require(f.project.effectPreview&&f.project.effectPreview->layers[0].deep&&f.project.effectPreview->layers[0].deep->isHdr(),"HDR filter preview lost retained pixels");});f.unchanged();require(!f.project.effectPreview,"HDR filter Cancel left a preview installed");
    panel(f.window,"filter.gaussian","Gaussian Blur",[&](QDialog& p){field(p,"Radius")->setValue(3);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"HDR filter Apply did not finish");});require(f.project.history.undoCount()==1&&f.project.document->layers[0].deep&&f.project.document->layers[0].deep->isHdr(),"HDR filter Apply lost pixels/history");require(!f.project.effectPreview,"HDR filter Apply left a preview installed");const auto applied=f.project.document;trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"HDR filter redo did not restore the exact result");
}
void deep_adjustment_apply_cancel_undo(){
    auto d=fixture();auto deep=makeDeep(32,24,DeepImage::Format::Unorm16);
    for(int y=0;y<24;++y)for(int x=0;x<32;++x){auto p=deep->at(x,y);p[0]=uint16_t(10001+x);p[1]=20003;p[2]=30007;p[3]=65535;}
    d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture f(d);
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);f.unchanged();require(f.project.effectPreview&&f.project.effectPreview->layers[0].deep&&!f.project.effectPreview->layers[0].deep->isHdr(),"16-bit preview lost precision");});
    f.unchanged();require(!f.project.effectPreview,"Cancel left a preview installed");
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(1);ready(p);apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Apply did not finish");});
    const auto applied=f.project.document;require(applied->layers[0].deep&&applied->layers[0].deep->at(0,0)[0]!=applied->layers[0].deep->at(1,0)[0],"16-bit adjustment lost sub-byte detail");
    require(f.project.history.undoCount()==1,"Apply did not create one history entry");trigger(f.window,"edit.undo");f.unchanged();trigger(f.window,"edit.redo");require(f.project.document==applied,"Redo did not restore adjusted pixels");
}
void hdr_stale_pixels_discard_apply(){
    auto d=fixture();auto deep=makeDeep(32,24);for(int y=0;y<24;++y)for(int x=0;x<32;++x)deep->setPixel(x,y,{2,1,.5f,1});d.layers[0].deep=deep;d.layers[0].raster=rasterFromDeep(*deep);Fixture f(d);std::optional<Document> changed;
    panel(f.window,"adjust.exposure","Exposure",[&](QDialog& p){field(p,"Exposure")->setValue(-1);ready(p);auto replacement=std::make_shared<DeepImage>(*deep);replacement->setPixel(0,0,{3,1,.5f,1});f.project.document->layers[0].deep=replacement;changed=f.project.document;require(f.project.document->layers[0].raster==f.before.layers[0].raster,"Stale HDR fixture changed the SDR raster");apply(p)->click();wait([guard=QPointer<QDialog>(&p)]{return !guard||!guard->isVisible();},"Stale HDR Apply did not finish");});require(f.project.document==changed&&f.project.history.undoCount()==0,"Stale HDR result replaced newer retained pixels");require(!f.project.effectPreview,"Discarded HDR result left a preview installed");
}

}
int main(int argc,char** argv){QApplication app(argc,argv);const std::map<std::string,void(*)()> cases{{"live_panel_without_preview",live_panel_without_preview},{"levels_reset_beside_channel",levels_reset_beside_channel},{"reduce_noise_adjustment_lifecycle",reduce_noise_adjustment_lifecycle},{"reduce_noise_adjustment_hdr_refusal",reduce_noise_adjustment_hdr_refusal},{"color_well_keyboard",color_well_keyboard},{"color_picker_theme",color_picker_theme},{"color_picker_theme_mac",color_picker_theme_mac},{"panel_label_scrub",panel_label_scrub},{"panel_label_reset",panel_label_reset},{"shifted_log_sliders",shifted_log_sliders},{"lens_large_adjustment_ui",lens_large_adjustment_ui},{"rim_light_control_alignment",rim_light_control_alignment},{"rim_light_panel_geometry",rim_light_panel_geometry},{"edit_panel_placement_geometry",edit_panel_placement_geometry},{"first_panel_canvas_right_edge",first_panel_canvas_right_edge},{"shared_panel_position",shared_panel_position},{"unmoved_panel_keeps_position",unmoved_panel_keeps_position},{"selection_dialog_shared_position",selection_dialog_shared_position},{"studio_chrome_panel_position",studio_chrome_panel_position},{"mac_chrome_panel_position",mac_chrome_panel_position},{"rim_light_lifecycle",rim_light_lifecycle},{"volumetric_light_lifecycle",volumetric_light_lifecycle},{"volumetric_light_large_image",volumetric_light_large_image},{"volumetric_light_panel_geometry",volumetric_light_panel_geometry},{"sharpen_filter_lifecycle",sharpen_filter_lifecycle},{"reduce_noise_filter_lifecycle",reduce_noise_filter_lifecycle},{"sharpen_lifecycle",sharpen_lifecycle},{"lens_native_canvas",lens_native_canvas},{"lens_adjustment_lifecycle",lens_adjustment_lifecycle},{"tonal_lifecycle",tonal_lifecycle},{"vignette_lifecycle",vignette_lifecycle},{"lens_effects_lifecycle",lens_effects_lifecycle},{"deep_adjustment_apply_cancel_undo",deep_adjustment_apply_cancel_undo},{"rgb_split_canvas_split_layers",rgb_split_canvas_split_layers},{"rgb_split_canvas_cancel_layers",rgb_split_canvas_cancel_layers},{"rgb_split_small_layer_apply_undo",rgb_split_small_layer_apply_undo},{"live_filter_adjustments",live_filter_adjustments},{"hdr_filter_apply_cancel_undo",hdr_filter_apply_cancel_undo},{"hdr_stale_pixels_discard_apply",hdr_stale_pixels_discard_apply},{"hdr_conversion_cancel_undo",hdr_conversion_cancel_undo},{"hdr_adjustment_apply_cancel_undo",hdr_adjustment_apply_cancel_undo},{"adjustment_reduced_preview_full_apply",adjustment_reduced_preview_full_apply},{"levels_reduced_preview_full_apply",levels_reduced_preview_full_apply},{"worker_cancel_no_late_result",worker_cancel_no_late_result},{"palette_visible_preview",palette_visible_preview},{"filter_mask_placed_unchanged",filter_mask_placed_unchanged},{"filter_solid_mask_unchanged",filter_solid_mask_unchanged},{"filter_mask_pretrim_order",filter_mask_pretrim_order},{"filter_mask_canvas_trim",filter_mask_canvas_trim},{"property_step_and_slider",property_step_and_slider},{"adjustment_nonmodal",adjustment_nonmodal},{"filter_nonmodal",filter_nonmodal},{"adjustment_canvas_preview",adjustment_canvas_preview},{"adjustment_preview_toggle",adjustment_preview_toggle},{"adjustment_apply_undo",adjustment_apply_undo},{"adjustment_close_cancel",adjustment_close_cancel},{"adjustment_position",adjustment_position},{"levels_canvas_original_sample",levels_canvas_original_sample},{"hue_canvas_sample",hue_canvas_sample},{"hue_canvas_target",hue_canvas_target},{"progressive_canvas_cancel_apply",progressive_canvas_cancel_apply},{"filter_canvas_preview",filter_canvas_preview},{"filter_apply_undo",filter_apply_undo},{"filter_preview_checkbox",filter_preview_checkbox},{"filter_mask_growth",filter_mask_growth},{"pending_edit_guards",pending_edit_guards},{"existing_live_preview_cancel",existing_live_preview_cancel},{"latest_preview_wins",latest_preview_wins}};try{require(argc==2&&cases.contains(argv[1]),"provide named nonmodal case");cases.at(argv[1])();std::printf("PASS %s\n",argv[1]);return 0;}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s: %s\n",argc>1?argv[1]:"argument",e.what());return 1;}}
