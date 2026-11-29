#include "ui/MainWindow.h"
#include "ui/CommandRegistry.h"
#include "ui/KeyboardShortcutDialog.h"
#include "CompositorVersion.h"
#include <QApplication>
#include <QFont>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLineEdit>
#include <QSpinBox>
#include <QMenu>
#include <QMenuBar>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QTest>
#include <QJsonObject>
#include <QSet>
#include <QToolButton>
#include <QTreeWidget>
#include <QMessageBox>
#include <QWidgetAction>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace compositor;
namespace {
void check(bool value,const char*why){if(!value)throw std::runtime_error(why);}
ui::CommandRegistry& registry(MainWindow&w){for(auto*object:w.findChildren<QObject*>())if(auto*r=dynamic_cast<ui::CommandRegistry*>(object))return *r;throw std::runtime_error("registry not installed");}
QAction*command(MainWindow&w,const char*id){for(auto*action:w.findChildren<QAction*>())if(action->property("commandId").toString()==id)return action;throw std::runtime_error(std::string("missing registered command ")+id);}
Document example(bool raster=true,bool visible=true){Document d;d.id=newId();d.width=96;d.height=64;Layer layer;layer.id=newId();layer.name="Image";layer.transform={0,0,96,64};layer.visible=visible;if(raster)layer.raster=Raster::filled(96,64,{140,70,35,255});d.layers.push_back(layer);return d;}
void gradient(MainWindow&w,EditorProject&p){command(w,"tool.gradient")->trigger();p.canvas->pointerDown({8,30},{});p.canvas->pointerMove({80,30},{});p.canvas->pointerUp({80,30},{});registry(w).refresh();check(command(w,"gradient.apply")->isEnabled(),"gradient was not left pending");}
void about_version(){
    MainWindow w(true);QCoreApplication::setApplicationVersion(COMPOSITOR_VERSION_STRING);
    command(w,"app.about")->trigger();QApplication::processEvents();
    auto* about=w.findChild<QDialog*>("aboutDialog");check(about&&about->isVisible(),"About did not open");
    check(about->findChild<QLabel*>("aboutVersion")->text()==QStringLiteral("Compositor Windows ")+COMPOSITOR_VERSION_STRING,"About must display the application version");
    auto* text=about->findChild<QLabel*>("aboutText");auto* card=about->findChild<QWidget*>("aboutCard");auto* close=about->findChild<QPushButton*>("aboutClose");
    check(text&&card&&close,"About content missing");
    check(text->text().contains("https://x.com/Cengokill")&&text->text().contains("https://github.com/robbietilton/Compositor")&&text->openExternalLinks(),"About links missing");
    // The text fills its card: the last sentence is followed by the card margin only, then the button row and the dialog margin.
    check(text->height()>=text->heightForWidth(text->width()),"About text is clipped");
    check(text->height()<=text->heightForWidth(text->width())+2,"About leaves spare room under the last sentence");
    check(about->height()-about->mapFromGlobal(close->mapToGlobal(QPoint(0,close->height()))).y()<=24,"About leaves spare room under the button");
    const QPointer<QDialog> alive(about);close->click();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    check(!alive,"About did not close");
}
void registered_actions(){MainWindow w(true);w.addProject(example());for(auto*object:w.findChildren<QObject*>())check(!object->property("unregisteredCommand").toBool(),"host requested an uncatalogued command");size_t leaves=0;for(auto*menu:w.findChildren<QMenu*>())for(auto*action:menu->actions())if(!action->menu()&&!action->isSeparator()){++leaves;check(!action->property("commandId").toString().isEmpty(),"menu leaf has no command id");}check(leaves>65,"menu inventory unexpectedly small");auto*tools=w.findChild<QToolBar*>("tools");check(tools,"tools toolbar missing");auto* widget=tools->findChild<QWidget*>("paletteSwatches");check(widget,"palette tool rail container missing");
    QSet<QString> ids;const auto buttons=widget->findChildren<QToolButton*>();check(buttons.size()==4,"palette container must expose exactly four actionable controls");
    for(auto*button:buttons){auto* leaf=button->defaultAction();check(leaf,"palette control has no default action");const auto id=leaf->property("commandId").toString();check(!id.isEmpty()&&ui::commandSpecById(id),"palette control action is not catalogued");bool bound=false;for(const auto& entry:registry(w).manifest()){const auto object=entry.toObject();if(object["id"].toString()==id&&object["object_name"].toString()==leaf->objectName())bound=true;}check(bound,"palette control action is not registered");ids.insert(id);}
    check(ids==QSet<QString>{"palette.foreground","palette.background","palette.swap","palette.defaults"},"palette container commands are not the exact four source controls");std::cout<<"registered_actions="<<registry(w).manifest().size()<<" menu_leaves="<<leaves<<'\n';}
void pending_gradient_undo(){MainWindow w(true);auto&p=w.addProject(example());command(w,"layer.new")->trigger();check(p.history.undoCount()==1,"setup new layer history");const auto before=p.document;gradient(w,p);check(p.history.undoCount()==1&&command(w,"edit.undo")->isEnabled(),"pending gradient history eligibility");command(w,"edit.undo")->trigger();check(p.document==before&&p.history.undoCount()==1&&!command(w,"gradient.apply")->isEnabled(),"Undo must cancel gradient without undoing prior layer");command(w,"edit.undo")->trigger();check(p.document->layers.size()==1&&p.history.undoCount()==0,"second Undo should undo previous layer edit");}
void blocked_layers(){MainWindow w(true);auto&p=w.addProject(example());const auto before=p.document;gradient(w,p);const auto count=w.findChild<QTabWidget*>()->count();for(const char*id:{"layer.new","layer.group","layer.duplicate","selection.all","file.new","file.open","file.close"}){check(!command(w,id)->isEnabled(),"pending gradient command unexpectedly enabled");check(!registry(w).invoke(id),"pending gradient accepted blocked command");}check(w.findChild<QTabWidget*>()->count()==count&&p.history.undoCount()==0,"blocked commands changed workspace/history");command(w,"gradient.cancel")->trigger();check(p.document==before&&command(w,"layer.new")->isEnabled(),"cancel did not restore command eligibility");}
void import_busy(){MainWindow w(true);auto&p=w.addProject(example());const auto before=p.document;for(bool busy:{false,true}){p.importing=!busy;p.projectBusy=busy;registry(w).refresh();for(const char*id:{"layer.new","edit.undo","adjust.levels","tool.brush","file.save","selection.all"})check(!command(w,id)->isEnabled(),"import/busy command remained enabled");check(!registry(w).invoke("pixels.invert")&&p.document==before,"busy activation edited pixels");}p.importing=p.projectBusy=false;registry(w).refresh();check(command(w,"adjust.levels")->isEnabled(),"idle adjustment did not recover");}
void blank_hidden_transform(){for(auto pair:{std::pair{false,true},std::pair{true,false},std::pair{true,true}}){MainWindow w(true);auto&p=w.addProject(example(pair.first,pair.second));(void)p;check(command(w,"transform.free")->isEnabled()==(pair.first&&pair.second),"blank/hidden transform enablement mismatch");}}
void text_focus(){MainWindow w(true);auto&p=w.addProject(example());command(w,"layer.new")->trigger();const auto before=p.document;QLineEdit field(&w);field.setGeometry(300,100,220,30);w.show();field.show();field.setFocus();QApplication::processEvents();QTest::keyClicks(&field,"bml");check(field.text()=="bml"&&p.document==before,"document shortcut stole typed letters");QTest::keyClick(&field,Qt::Key_A,Qt::ControlModifier);check(field.selectedText()=="bml"&&!p.document->selection,"Select All escaped text field");QTest::keyClick(&field,Qt::Key_Z,Qt::ControlModifier);check(field.text().isEmpty()&&p.document==before&&p.history.undoCount()==1,"Undo escaped text field into document history");QTest::keyClick(&field,Qt::Key_Z,Qt::ControlModifier);check(p.document->layers.size()==1&&p.history.undoCount()==0,"idle field Ctrl+Z undoes the document");auto*spin=new QSpinBox(&w);spin->setGeometry(300,140,80,24);spin->show();spin->setFocus();QApplication::processEvents();QTest::keyClick(spin,Qt::Key_Y,Qt::ControlModifier);check(p.document==before&&p.history.undoCount()==1,"idle spin Ctrl+Y redoes the document");QTest::keyClick(spin,Qt::Key_Z,Qt::ControlModifier);check(p.document->layers.size()==1&&p.history.undoCount()==0,"idle spin Ctrl+Z undoes the document");field.setFocus();QApplication::processEvents();QTest::keyClicks(&field,"again");registry(w).invoke("selection.all");registry(w).invoke("clipboard.cut");check(field.text().isEmpty()&&p.document->layers.size()==1,"menu Cut escaped text field");}
void transform_draft(){MainWindow w(true);auto&p=w.addProject(example());const auto before=p.document;command(w,"transform.free")->trigger();check(command(w,"transform.apply")->isEnabled()&&!command(w,"edit.undo")->isEnabled()&&!command(w,"layer.new")->isEnabled(),"persistent transform gates");check(command(w,"transform.distort")->isEnabled(),"existing affine cannot become Distort");command(w,"transform.distort")->trigger();check(command(w,"transform.apply")->isEnabled()&&p.history.undoCount()==0,"draft distortion prematurely committed");command(w,"transform.cancel")->trigger();check(p.document==before&&p.history.undoCount()==0,"Cancel transform did not restore exact document");}
void command_palette(){
    MainWindow w(true);auto&p=w.addProject(example());w.show();QApplication::processEvents();
    auto* paletteCommand=command(w,"help.command_palette");
    check(paletteCommand->shortcut()==QKeySequence("Ctrl+Shift+P"),"palette shortcut");
    QLineEdit field(&w);field.setGeometry(300,100,220,30);field.show();field.setFocus();QApplication::processEvents();
    paletteCommand->trigger();QApplication::processEvents();
    auto* palette=w.findChild<QWidget*>("commandPalette");
    auto* search=palette?palette->findChild<QLineEdit*>("commandPaletteSearch"):nullptr;
    check(search,"palette search missing");
    QTest::keyClicks(search,"New Layer");QTest::keyClick(search,Qt::Key_Return);QApplication::processEvents();
    check(p.document->layers.size()==2&&p.history.undoCount()==1,"palette invoked existing command");
    field.setFocus();QApplication::processEvents();
    QTest::keyClicks(&field,"bml");check(field.text()=="bml","tool letters remain reserved after palette");
}
// Types a query, then clicks the field's clear button: it must sit centered in the field and empty it.
void check_clear_button(QLineEdit* field,const char* name){
    check(field&&field->isVisible(),name);
    field->setText("brush");QApplication::processEvents();
    const auto buttons=field->findChildren<QToolButton*>();
    check(buttons.size()==1,"search field must have exactly one tool button");
    auto* clear=buttons.first();
    check(clear&&clear->isVisible(),"search clear button missing");
    const QRect button=clear->geometry();
    check(field->rect().contains(button),"clear button leaves the search field");
    check(std::abs(button.center().y()-field->rect().center().y())<=1,"clear button is not vertically centered");
    QTest::mouseClick(clear,Qt::LeftButton);QApplication::processEvents();
    check(field->text().isEmpty(),"clear button did not empty the search field");
}
void search_clear_button(){
    MainWindow w(true);w.addProject(example());w.show();QApplication::processEvents();
    command(w,"help.command_palette")->trigger();QApplication::processEvents();
    auto* palette=w.findChild<QWidget*>("commandPalette");
    auto* search=palette?palette->findChild<QLineEdit*>("commandPaletteSearch"):nullptr;
    auto* list=palette?palette->findChild<QListWidget*>("commandPaletteList"):nullptr;
    check(search&&list,"palette controls missing");
    const int all=list->count();
    check_clear_button(search,"palette search missing");
    check(list->count()==all,"clearing the palette did not restore every row");
    auto* dialog=new ui::KeyboardShortcutDialog(&w,registry(w),[](const auto&,QString*){return true;});
    dialog->show();QApplication::processEvents();
    check_clear_button(dialog->findChild<QLineEdit*>("shortcutSearch"),"shortcut search missing");
    delete dialog;
}
}
double luminance(const QColor& color){const auto part=[](int value){const double v=value/255.;return v<=.03928?v/12.92:std::pow((v+.055)/1.055,2.4);};return .2126*part(color.red())+.7152*part(color.green())+.0722*part(color.blue());}
double contrast(const QColor& a,const QColor& b){const double x=luminance(a),y=luminance(b);return (std::max(x,y)+.05)/(std::min(x,y)+.05);}
// The glass opens over whatever the canvas holds, and a white canvas is the hardest case for its light text.
void palette_contrast(){
    MainWindow w(true);w.resize(1280,820);w.show();QTest::qWait(100);
    QWidget cover(&w);cover.setGeometry(w.rect());cover.setStyleSheet("background: white;");cover.setAttribute(Qt::WA_StyledBackground);cover.show();cover.raise();QTest::qWait(100);
    command(w,"help.command_palette")->trigger();QTest::qWait(100);
    auto* palette=w.findChild<QWidget*>("commandPalette");auto* list=palette?palette->findChild<QListWidget*>("commandPaletteList"):nullptr;
    check(list&&list->count()>1,"palette rows missing");
    const QImage panel=palette->grab().toImage();const double scale=panel.devicePixelRatio();
    const auto pixel=[&](int x,int y){return panel.pixelColor(int(x*scale),int(y*scale));};
    bool enabledRow=false,disabledRow=false;
    for(int i=1;i<list->count();++i){
        auto* item=list->item(i);const bool enabled=item->data(Qt::UserRole+1).toBool();
        if(!item->text().contains("Ctrl+")||(enabled?enabledRow:disabledRow))continue;
        const QRect row(list->viewport()->mapTo(palette,list->visualItemRect(item).topLeft()),list->visualItemRect(item).size());
        if(row.bottom()>palette->height()-20)break;
        const QColor glass=pixel(row.left()+row.width()*6/10,row.center().y());
        check(glass.lightness()>40,"the white backdrop did not reach the glass");
        const auto brightest=[&](int left,int right){QColor ink=glass;for(int y=row.top()+6;y<row.bottom()-6;++y)for(int x=left;x<right;++x)if(luminance(pixel(x,y))>luminance(ink))ink=pixel(x,y);return ink;};
        const double label=contrast(brightest(row.left()+10,row.left()+80),glass),shortcut=contrast(brightest(row.left()+row.width()*75/100,row.right()-4),glass);
        std::cout<<item->text().toStdString()<<" enabled="<<enabled<<" label="<<label<<" shortcut="<<shortcut<<'\n';
        if(enabled){enabledRow=true;check(label>=4.5&&shortcut>=4.5,"enabled text is hard to read over a white canvas");}
        else{disabledRow=true;check(label>=3&&shortcut>=3,"disabled text is hard to read over a white canvas");}
    }
    check(enabledRow&&disabledRow,"palette shows no enabled or no disabled row with a shortcut");
    palette->close();
}
// Without the Windows acrylic backdrop, here offscreen and on a frameless window in the Mac title bar style, the dialog paints
// an opaque surface of its own.
void about_opaque_surface(){
    MainWindow w(true);w.show();QApplication::processEvents();
    for(bool mac:{false,true}){
        qApp->setProperty("studioMacTitleBar",mac);
        command(w,"app.about")->trigger();QApplication::processEvents();
        auto* about=w.findChild<QDialog*>("aboutDialog");check(about&&about->windowFlags().testFlag(Qt::FramelessWindowHint)==mac,"About did not follow the title bar style");
        const QImage surface=about->grab().toImage();
        for(const QPoint& point:{QPoint(6,surface.height()/2),QPoint(surface.width()/2,surface.height()-6)}){
            const auto color=surface.pixelColor(point);check(color.alpha()==255&&color.lightness()<80,"About surface is not opaque and dark");
        }
        about->close();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    }
}
// About returns at once, so the commands it blocks while it is open must come back when it closes.
void about_restores_commands(){
    MainWindow w(true);w.addProject(example());w.show();QApplication::processEvents();registry(w).refresh();
    check(command(w,"file.new")->isEnabled()&&command(w,"tool.brush")->isEnabled(),"commands unavailable before About");
    command(w,"app.about")->trigger();QApplication::processEvents();
    auto* about=w.findChild<QDialog*>("aboutDialog");check(about&&!command(w,"tool.brush")->isEnabled(),"About did not block commands");
    about->findChild<QPushButton*>("aboutClose")->click();QApplication::processEvents();
    check(command(w,"file.new")->isEnabled()&&command(w,"tool.brush")->isEnabled(),"commands stayed disabled after About");
}
void layer_depth(){
    MainWindow w(true);auto document=example();Layer second=document.layers[0];second.id=newId();second.name="Second";document.layers.push_back(second);auto&p=w.addProject(document);
    auto* sixteen=command(w,"layer.convert_16bit");auto* eight=command(w,"layer.convert_8bit");
    int inLayerMenu=0;for(auto* menu:w.findChildren<QMenu*>())if(menu->title()=="&Layer")for(auto* action:menu->actions())inLayerMenu+=action==sixteen||action==eight;
    check(inLayerMenu==2,"depth commands are missing from the Layer menu");
    registry(w).refresh();check(sixteen->isEnabled()&&!eight->isEnabled(),"8-bit selection enablement");
    const auto original=p.document;
    p.importing=true;registry(w).refresh();check(!sixteen->isEnabled(),"conversion stayed enabled while importing");p.importing=false;
    p.projectBusy=true;registry(w).refresh();check(!sixteen->isEnabled(),"conversion stayed enabled while busy");p.projectBusy=false;
    registry(w).refresh();command(w,"transform.free")->trigger();check(command(w,"transform.apply")->isEnabled(),"transform did not start");registry(w).refresh();check(!sixteen->isEnabled()&&!registry(w).invoke("layer.convert_16bit"),"conversion stayed enabled during a transform");command(w,"transform.cancel")->trigger();
    check(p.document==original&&p.history.undoCount()==0,"blocked conversion changed the project");
    registry(w).refresh();sixteen->trigger();
    check(p.history.undoCount()==1&&p.document->layers[1].deep&&!p.document->layers[0].deep,"only the active layer converts, in one step");
    registry(w).refresh();check(!sixteen->isEnabled()&&eight->isEnabled(),"16-bit selection enablement");
    command(w,"edit.undo")->trigger();check(p.document==original&&p.history.undoCount()==0,"one undo restores the 8-bit layer");
    command(w,"edit.redo")->trigger();check(p.history.undoCount()==1&&p.document->layers[1].deep,"redo restores 16 bits");
    command(w,"edit.undo")->trigger();

    // Right-clicking a selected row keeps the whole selection and the command covers it.
    const std::vector<std::string> both{p.document->layers[0].id,p.document->layers[1].id};p.selected=both;p.active=both[1];
    command(w,"layer.new")->trigger();command(w,"edit.undo")->trigger();p.selected=both;p.active=both[1];
    w.resize(1280,800);w.show();QApplication::processEvents();
    auto* tree=w.findChild<QTreeWidget*>("layersTree");check(tree&&tree->topLevelItemCount()==2,"layers tree missing");
    {QSignalBlocker block(tree);for(int i=0;i<tree->topLevelItemCount();++i)tree->topLevelItem(i)->setSelected(true);}
    bool offered=false;
    QTimer::singleShot(0,&w,[&]{auto* menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());if(!menu)return;QAction* wide=nullptr;QAction* narrow=nullptr;for(auto* action:menu->actions()){if(action->text()=="Convert to 16-Bit")wide=action;if(action->text()=="Convert to 8-Bit")narrow=action;}offered=wide&&narrow&&wide->isEnabled()&&!narrow->isEnabled();if(offered)wide->trigger();menu->close();});
    emit tree->customContextMenuRequested(tree->visualItemRect(tree->topLevelItem(1)).center());
    check(offered,"context menu does not offer both entries with the right enablement");
    check(p.selected.size()==2&&p.document->layers[0].deep&&p.document->layers[1].deep&&p.history.undoCount()==1,"context menu conversion must cover the whole selection in one step");

    MainWindow bright(true);auto hdrDocument=example();auto samples=makeDeep(96,64,DeepImage::Format::HalfFloat);samples->setPixel(0,0,{2,1,0,1});hdrDocument.layers[0].deep=samples;hdrDocument.layers[0].raster=rasterFromDeep(*samples);auto&hdr=bright.addProject(hdrDocument);
    const auto untouched=hdr.document;
    const auto answer=[&](QMessageBox::StandardButton button,bool& asked){QTimer::singleShot(0,&bright,[&asked,button]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){asked=true;box->button(button)->click();}});};
    registry(bright).refresh();check(!command(bright,"layer.convert_16bit")->isEnabled()&&command(bright,"layer.convert_8bit")->isEnabled(),"HDR enablement");
    bool cancelled=false;answer(QMessageBox::Cancel,cancelled);command(bright,"layer.convert_8bit")->trigger();
    check(cancelled&&hdr.document==untouched&&hdr.history.undoCount()==0,"cancelled HDR warning changed the project");
    bool accepted=false;answer(QMessageBox::Ok,accepted);command(bright,"layer.convert_8bit")->trigger();
    check(accepted&&!hdr.document->layers[0].deep&&hdr.history.undoCount()==1,"accepted HDR warning should convert in one step");
}
// Above about 33.5 MP, the 16-bit samples that only history holds exceed its normal byte budget.
void layer_depth_history(){
    const auto large=[](bool hdr){Document d;d.id=newId();d.width=d.height=6000;Layer layer;layer.id=newId();layer.name="Large";layer.transform={0,0,6000,6000};layer.raster=Raster::filled(6000,6000,{140,70,35,255});if(hdr)layer.deep=makeDeep(6000,6000,DeepImage::Format::HalfFloat);d.layers.push_back(layer);return d;};
    const auto rename=[](EditorProject& p,const char* name){p.history.begin("Rename",p.document,p.active);p.document->layers[0].name=name;p.history.end(p.document,p.active);};
    {
        MainWindow w(true);auto&p=w.addProject(large(false));rename(p,"One");rename(p,"Two");
        const auto trigger=[&](const char* id){registry(w).refresh();check(command(w,id)->isEnabled(),"large history command is disabled");command(w,id)->trigger();};
        trigger("layer.convert_16bit");check(p.history.undoCount()==3,"widening a large layer dropped history");
        trigger("edit.undo");check(p.history.undoCount()==2&&p.history.canRedo()&&!p.document->layers[0].deep,"undoing a large widening dropped history");
        trigger("edit.redo");check(p.history.undoCount()==3&&p.document->layers[0].deep,"redoing a large widening dropped history");
        trigger("layer.convert_8bit");check(p.history.undoCount()==4&&!p.document->layers[0].deep,"narrowing a large layer dropped history");
        trigger("edit.undo");check(p.history.undoCount()==3&&p.history.canRedo()&&p.document->layers[0].deep,"undo must restore the large 16-bit pixels");
        trigger("edit.redo");check(p.history.undoCount()==4&&!p.document->layers[0].deep,"redo must narrow the large layer again");
        for(int i=0;i<4;++i)trigger("edit.undo");
        check(p.document->layers[0].name=="Large"&&!p.document->layers[0].deep,"older steps must stay reachable");
    }
    MainWindow w(true);auto&p=w.addProject(large(true));rename(p,"One");const auto samples=p.document->layers[0].deep;
    QTimer::singleShot(0,&w,[]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))box->button(QMessageBox::Ok)->click();});
    registry(w).refresh();command(w,"layer.convert_8bit")->trigger();
    check(p.history.undoCount()==2&&!p.document->layers[0].deep,"narrowing large HDR pixels dropped history");
    registry(w).refresh();command(w,"edit.undo")->trigger();
    check(p.history.undoCount()==1&&p.history.canRedo()&&p.document->layers[0].deep==samples,"undo must restore the large HDR pixels");
}
int main(int argc,char**argv){QApplication app(argc,argv);app.setFont(QFont("Segoe UI",10));try{check(argc==2,"one test name required");const std::string name=argv[1];if(name=="about_version")about_version();else if(name=="about_restores_commands")about_restores_commands();else if(name=="about_opaque_surface")about_opaque_surface();else if(name=="search_clear_button")search_clear_button();else if(name=="palette_contrast")palette_contrast();else if(name=="registered_actions")registered_actions();else if(name=="pending_gradient_undo")pending_gradient_undo();else if(name=="blocked_layers")blocked_layers();else if(name=="import_busy")import_busy();else if(name=="blank_hidden_transform")blank_hidden_transform();else if(name=="text_focus")text_focus();else if(name=="transform_draft")transform_draft();else if(name=="command_palette")command_palette();else if(name=="layer_depth")layer_depth();else if(name=="layer_depth_history")layer_depth_history();else throw std::runtime_error("unknown case");std::cout<<"PASS "<<name<<'\n';return 0;}catch(const std::exception&error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}}
