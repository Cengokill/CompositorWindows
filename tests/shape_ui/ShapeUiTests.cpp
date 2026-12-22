#include "core/DocumentExport.h"
#include "effects/Adjustments.h"
#include "render/ReduceNoiseFrames.h"
#include "ui/ViewportCompositeJob.h"
#include "ui/MainWindow.h"
#include "ui/NativeCanvas.h"
#include "ui/SegmentedControl.h"
#include "ui/PaletteDialog.h"
#include "ui/ToolbarControls.h"
#include "ui/LayerPanelWidgets.h"
#include "ui/LayerPanelTokens.h"
#include <QComboBox>
#include <QDialog>
#include <QApplication>
#include <QColorDialog>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QTest>
#include <QStatusBar>
#include <QPushButton>
#include <QToolButton>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QSlider>
#include <QKeyEvent>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolTip>
#include <QTreeWidget>
#include <QWidgetAction>
#include <array>
#include <future>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
using namespace compositor;
#define REQUIRE(...) do{if(!(__VA_ARGS__))throw std::runtime_error(std::string("line ")+std::to_string(__LINE__)+": " #__VA_ARGS__);}while(false)
Document fixture(){Document d;d.id="shape-witness";d.width=100;d.height=80;for(const char* id:{"bottom","middle","top"}){Layer l;l.id=id;l.name=id;l.transform={0,0,8,8};l.raster=Raster::filled(8,8,{50,60,70,255});d.layers.push_back(l);}return d;}
void shapeTool(MainWindow& w){for(auto* action:w.findChildren<QAction*>())if(action->text()=="Shape (U)"){action->trigger();return;}throw std::runtime_error("Shape tool absent");}
QDoubleSpinBox* radius(MainWindow&w){for(auto* value:w.findChildren<QDoubleSpinBox*>())if(value->accessibleName()=="Corner radius")return value;throw std::runtime_error("Shape radius absent");}
ui::SegmentedControl* kind(MainWindow&w){auto* value=ui::findSegmentedControl(&w,"shapeKind");REQUIRE(value);return value;}
void down(EditorProject&p,Point at){p.canvas->pointerDown({at.x,at.y},{});}
void move(EditorProject&p,Point at,Qt::KeyboardModifiers flags={}){p.canvas->pointerMove({at.x,at.y},flags);}
void up(EditorProject&p,Point at,Qt::KeyboardModifiers flags={}){p.canvas->pointerUp({at.x,at.y},flags);}
void draw(EditorProject&p,Point start={10,12},Point end={20,24},Qt::KeyboardModifiers flags={}){down(p,start);move(p,end,flags);up(p,end,flags);}
const Layer& added(const EditorProject&p){auto it=std::find_if(p.document->layers.begin(),p.document->layers.end(),[&](const Layer& l){return l.id==p.active;});REQUIRE(it!=p.document->layers.end()&&!it->shapeJson.empty());return *it;}
void shape_insert_sibling(){MainWindow w(true);auto d=fixture();auto&p=w.addProject(d);p.active="middle";p.selected={p.active};shapeTool(w);draw(p);REQUIRE(p.document->layers.size()==4);REQUIRE(p.document->layers[2].id==p.active&&added(p).parentId.empty());REQUIRE(p.document->layers[3].id=="top");}
void shape_insert_folder(){MainWindow w(true);auto d=fixture();d.layers[0].raster.reset();d.layers[0].group=true;d.layers[1].parentId="bottom";auto&p=w.addProject(d);p.active="bottom";p.selected={p.active};p.collapsedGroups.insert("bottom");shapeTool(w);draw(p);REQUIRE(p.document->layers.size()==4);REQUIRE(p.document->layers[1].id=="middle");REQUIRE(p.document->layers[2].id==p.active&&added(p).parentId=="bottom");REQUIRE(p.document->layers[3].id=="top"&&p.collapsedGroups.contains("bottom"));}
void shape_insert_nested_folder(){MainWindow w(true);auto d=fixture();for(int i:{0,1}){d.layers[i].raster.reset();d.layers[i].group=true;}d.layers[1].parentId="bottom";Layer leaf=d.layers[2];leaf.id="leaf";leaf.name="leaf";leaf.parentId="middle";d.layers.insert(d.layers.begin()+2,leaf);auto&p=w.addProject(d);p.active="middle";p.selected={p.active};shapeTool(w);draw(p);REQUIRE(p.document->layers[3].id==p.active&&added(p).parentId=="middle");REQUIRE(p.document->layers[4].id=="top"&&p.history.undoCount()==1);}
void shape_insert_empty_folder(){MainWindow w(true);auto d=fixture();d.layers[1].raster.reset();d.layers[1].group=true;auto&p=w.addProject(d);p.active="middle";p.selected={p.active};shapeTool(w);draw(p);REQUIRE(p.document->layers[2].id==p.active&&added(p).parentId=="middle"&&p.document->layers[3].id=="top");}
void shape_insert_nested_child(){MainWindow w(true);auto d=fixture();d.layers[0].raster.reset();d.layers[0].group=true;d.layers[1].parentId="bottom";auto&p=w.addProject(d);p.active="middle";p.selected={p.active};shapeTool(w);draw(p);REQUIRE(p.document->layers[2].id==p.active&&added(p).parentId=="bottom"&&p.document->layers[3].id=="top");}
void shape_fractional_anchor(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);draw(p,{10.6,12.4},{20.2,22.6});REQUIRE(added(p).transform==Transform{11,12,9,11});REQUIRE(added(p).raster->width==9&&added(p).raster->height==11);}
void shape_center_square(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);draw(p,{-10.6,12.4},{-4.2,16.4},Qt::ShiftModifier|Qt::AltModifier);REQUIRE(added(p).transform==Transform{-18,5,14,14});}
void shape_kind_change_cancels(){MainWindow w(true);auto d=fixture();auto&p=w.addProject(d);shapeTool(w);down(p,{10,12});move(p,{20,24});kind(w)->choose(1);up(p,{20,24});REQUIRE(p.document==d&&p.history.undoCount()==0);draw(p);REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).kind==editing::ShapeKind::Ellipse);}
void shape_radius_limit(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);REQUIRE(radius(w)->minimum()==0&&radius(w)->maximum()==5000);radius(w)->setValue(9000);REQUIRE(radius(w)->value()==5000);draw(p);REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).cornerRadius==5000);}
void shape_radius_frozen(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);radius(w)->setValue(3);down(p,{10,12});move(p,{20,24});radius(w)->setValue(8);up(p,{20,24});REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).cornerRadius==3);REQUIRE(radius(w)->value()==8);}
void shape_draft_immutable(){MainWindow w(true);auto d=fixture();auto&p=w.addProject(d);const auto active=p.active;shapeTool(w);down(p,{10,12});move(p,{20,24});REQUIRE(p.document==d&&p.active==active&&p.history.undoCount()==0);p.canvas->pointerCancel();REQUIRE(p.document==d&&p.active==active&&p.history.undoCount()==0);}
void shape_click_noop(){MainWindow w(true);auto d=fixture();auto&p=w.addProject(d);shapeTool(w);down(p,{10.6,12.4});up(p,{10.6,12.4});REQUIRE(p.document==d&&p.history.undoCount()==0);}
void shape_history_selection(){MainWindow w(true);auto d=fixture();d.selection=editing::rasterSelection(editing::SelectionOutline::rectangle({1,2,3,4},false),100,80);d.layers.back().mask=Mask{std::make_shared<GrayRaster>(GrayRaster{1,1,{255}})};auto&p=w.addProject(d);p.maskSelected=true;shapeTool(w);draw(p);REQUIRE(p.document->selection==d.selection&&!p.maskSelected);REQUIRE(p.history.undoCount()==1&&p.history.undoName()=="Rectangle");auto snapshot=p.history.undo();REQUIRE(snapshot&&snapshot->document==d);}
void shape_stroke_draw(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);auto*checkbox=w.findChild<QCheckBox*>("shapeStroke");REQUIRE(checkbox);checkbox->setChecked(true);w.findChild<QDoubleSpinBox*>("shapeStrokeWidth")->setValue(3);draw(p);const auto style=editing::decodeShapeStyle(added(p).shapeJson);REQUIRE(style.strokeEnabled&&style.strokeWidth==3);REQUIRE(added(p).raster->pixel(0,0).a==255);kind(w)->choose(2);draw(p,{30,30},{40,40});REQUIRE(!editing::decodeShapeStyle(added(p).shapeJson).strokeEnabled);}
void shape_style_loads_from_selected_layer(){MainWindow w(true);auto d=fixture();editing::ShapeStyle style{editing::ShapeKind::Rectangle,0,0,0,0};style.strokeEnabled=true;style.strokeWidth=3;d.layers.push_back(*editing::createShapeLayer({10,10,20,20},style,"Stroked"));auto&p=w.addProject(d);p.active=d.layers.back().id;p.selected={p.active};shapeTool(w);REQUIRE(w.findChild<QCheckBox*>("shapeStroke")->isChecked());REQUIRE(w.findChild<QDoubleSpinBox*>("shapeStrokeWidth")->value()==3);}
void shape_controls_edit_selected_layer(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);draw(p);const auto id=p.active;const auto fill=editing::decodeShapeStyle(added(p).shapeJson);w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);w.findChild<QDoubleSpinBox*>("shapeStrokeWidth")->setValue(3);const auto style=editing::decodeShapeStyle(added(p).shapeJson);REQUIRE(p.active==id&&style.strokeEnabled&&style.strokeWidth==3);REQUIRE(style.red==fill.red&&style.green==fill.green&&style.blue==fill.blue);REQUIRE(p.history.undoName()=="Shape Style");}
QAction* command(MainWindow&w,const char*id){for(auto*action:w.findChildren<QAction*>())if(action->property("commandId").toString()==id)return action;throw std::runtime_error(std::string("missing registered command ")+id);}
void shape_joins_clipping_stack_only_inside_it(){MainWindow w(true);auto d=fixture();d.layers[1].maskSourceId="bottom";d.layers[2].maskSourceId="bottom";auto&p=w.addProject(d);shapeTool(w);p.active="bottom";p.selected={p.active};draw(p);REQUIRE(p.document->layers.size()==4&&p.document->layers[1].id==p.active&&added(p).maskSourceId=="bottom"&&p.history.undoCount()==1);command(w,"edit.undo")->trigger();REQUIRE(p.document->layers.size()==3&&p.document->layers[1].maskSourceId=="bottom");p.active="top";p.selected={p.active};draw(p);REQUIRE(p.document->layers.size()==4&&p.document->layers.back().id==p.active&&added(p).maskSourceId.empty());}
QAction* labeledCommand(MainWindow& w,const char* id,const QString& text){for(auto* action:w.findChildren<QAction*>())if(action->property("commandId").toString()==id&&action->text()==text)return action;throw std::runtime_error("missing labeled command");}
PaletteDialog* palettePicker(MainWindow& w){for(auto* widget:w.findChildren<QWidget*>())if(auto* dialog=dynamic_cast<PaletteDialog*>(widget);dialog&&dialog->isVisible())return dialog;throw std::runtime_error("visible palette picker");}
void chooseShapeBackground(MainWindow& w,const char* hex,bool accept){
    const auto rgb=effects_tools::PaletteColor::fromHex(hex);REQUIRE(rgb);const QColor color=QColor::fromRgbF(rgb->red,rgb->green,rgb->blue);
    bool opened=false;QString title;QTimer poll;poll.setInterval(10);QElapsedTimer elapsed;elapsed.start();
    QObject::connect(&poll,&QTimer::timeout,&w,[&]{if(auto* picker=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){opened=true;title=picker->windowTitle();picker->setCurrentColor(color);if(accept)picker->accept();else picker->reject();}else if(elapsed.elapsed()>5000){if(auto* modal=qobject_cast<QDialog*>(QApplication::activeModalWidget()))modal->reject();poll.stop();}});
    poll.start();labeledCommand(w,"palette.background","Background Color")->trigger();poll.stop();REQUIRE(opened&&title=="Background color");QApplication::processEvents();
}
std::string paletteHex(MainWindow& w,const char* id){const QString text=QString(id)=="palette.background"?"Background":"Foreground";labeledCommand(w,id,text)->trigger();QApplication::processEvents();const auto hex=palettePicker(w)->color().hex();palettePicker(w)->reject();QApplication::processEvents();return hex;}
const Layer& layerById(const EditorProject& p,const std::string& id){auto it=std::find_if(p.document->layers.begin(),p.document->layers.end(),[&](const Layer& layer){return layer.id==id;});REQUIRE(it!=p.document->layers.end());return *it;}
void shape_undo_resyncs_bar(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);draw(p);auto*stroke=w.findChild<QCheckBox*>("shapeStroke");auto*width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");stroke->setChecked(true);REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).strokeEnabled);command(w,"edit.undo")->trigger();REQUIRE(!editing::decodeShapeStyle(added(p).shapeJson).strokeEnabled&&!stroke->isChecked());width->setValue(4);REQUIRE(!editing::decodeShapeStyle(added(p).shapeJson).strokeEnabled);}
void shape_smoothing_draft(){
    MainWindow w(true);
    auto d=fixture();
    auto& p=w.addProject(d);
    shapeTool(w);
    auto* smoothing=w.findChild<QCheckBox*>("shapeSmoothing");
    REQUIRE(smoothing&&!smoothing->isChecked()&&!smoothing->isHidden());
    kind(w)->choose(1);
    REQUIRE(smoothing->isHidden());
    kind(w)->choose(2);
    REQUIRE(smoothing->isHidden());
    kind(w)->choose(0);
    REQUIRE(!smoothing->isHidden());
    radius(w)->setValue(15);
    smoothing->setChecked(true);

    down(p,{10,12});
    move(p,{90,72});
    REQUIRE(p.canvas->shapeDraft()&&p.canvas->shapeDraft()->style.smoothing);
    p.canvas->pointerCancel();
    REQUIRE(!p.canvas->shapeDraft()&&p.document==d&&p.history.undoCount()==0);

    down(p,{10,12});
    move(p,{90,72});
    smoothing->setChecked(false);
    REQUIRE(p.canvas->shapeDraft()&&p.canvas->shapeDraft()->style.smoothing);
    up(p,{90,72});
    REQUIRE(!p.canvas->shapeDraft()&&p.history.undoCount()==1);
    const auto style=editing::decodeShapeStyle(added(p).shapeJson);
    REQUIRE(style.smoothing&&style.cornerRadius==15);
    auto ordinary=style;
    ordinary.smoothing=false;
    REQUIRE(added(p).raster->rgba()!=editing::shapeRaster(ordinary,80,60)->rgba());
    REQUIRE(smoothing->isChecked());

    radius(w)->setValue(20);
    emit radius(w)->editingFinished();
    auto resizedCorners=style;
    resizedCorners.cornerRadius=20;
    REQUIRE(editing::decodeShapeStyle(added(p).shapeJson)==resizedCorners&&smoothing->isChecked());
    REQUIRE(p.history.undoCount()==2&&p.history.undoName()=="Shape Style");

    down(p,{14,16});
    move(p,{86,68});
    REQUIRE(p.canvas->shapeDraft()&&!p.canvas->shapeDraft()->style.smoothing);
    p.canvas->pointerCancel();
    REQUIRE(smoothing->isChecked()&&p.history.undoCount()==2);
    draw(p,{14,16},{86,68});
    REQUIRE(!editing::decodeShapeStyle(added(p).shapeJson).smoothing&&!smoothing->isChecked());
}
void shape_smoothing_history(){
    MainWindow w(true);
    auto& p=w.addProject(fixture());
    shapeTool(w);
    radius(w)->setValue(15);
    draw(p,{10,12},{90,72});
    const auto ordinary=added(p);
    auto* smoothing=w.findChild<QCheckBox*>("shapeSmoothing");
    REQUIRE(smoothing&&!smoothing->isChecked());
    smoothing->setChecked(true);
    const auto smoothed=added(p);
    REQUIRE(p.history.undoCount()==2&&p.history.undoName()=="Shape Style");
    REQUIRE(smoothed.id==ordinary.id&&smoothed.raster->rgba()!=ordinary.raster->rgba());
    REQUIRE(editing::decodeShapeStyle(smoothed.shapeJson).smoothing);
    command(w,"edit.undo")->trigger();
    REQUIRE(added(p)==ordinary&&!smoothing->isChecked());
    command(w,"edit.redo")->trigger();
    REQUIRE(added(p)==smoothed&&smoothing->isChecked());
    kind(w)->choose(1);
    REQUIRE(smoothing->isHidden()&&!editing::decodeShapeStyle(added(p).shapeJson).smoothing);
    command(w,"edit.undo")->trigger();
    REQUIRE(added(p)==smoothed&&!smoothing->isHidden()&&smoothing->isChecked());
}
void shape_width_steps_coalesce(){MainWindow w(true);auto&p=w.addProject(fixture());shapeTool(w);draw(p);const auto base=p.history.undoCount();w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);auto*width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");const auto before=editing::decodeShapeStyle(added(p).shapeJson).strokeWidth;width->setValue(3);width->setValue(4);width->setValue(5);REQUIRE(p.history.undoCount()==base+1);emit width->editingFinished();REQUIRE(p.history.undoCount()==base+2&&p.history.undoName()=="Shape Style");REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).strokeWidth==5);command(w,"edit.undo")->trigger();REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).strokeWidth==before&&editing::decodeShapeStyle(added(p).shapeJson).strokeEnabled);}
void shape_line_controls(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);kind(w)->choose(2);
    auto* style=w.findChild<QComboBox*>("shapeLineStyle");auto* cap=w.findChild<QComboBox*>("shapeLineCap");auto* width=w.findChild<QDoubleSpinBox*>("shapeLineWidth");REQUIRE(style&&cap&&width);
    style->setCurrentIndex(1);cap->setCurrentIndex(1);width->setValue(6);emit width->editingFinished();
    const auto before=*p.document;down(p,{10,30});move(p,{80,30});REQUIRE(p.canvas->shapeDraft());p.canvas->pointerCancel();REQUIRE(!p.canvas->shapeDraft()&&*p.document==before&&p.history.undoCount()==0);
    draw(p,{10,30},{80,30});const auto line=added(p);const auto settings=editing::decodeShapeStyle(line.shapeJson);REQUIRE(settings.lineStyle==editing::ShapeLineStyle::Dashed&&settings.lineCap==editing::ShapeLineCap::Square&&settings.lineWidth==6);REQUIRE(p.history.undoCount()==1);
    style->setCurrentIndex(5);REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).lineStyle==editing::ShapeLineStyle::Dotted&&p.history.undoCount()==2);command(w,"edit.undo")->trigger();REQUIRE(added(p)==line&&style->currentIndex()==1);command(w,"edit.redo")->trigger();REQUIRE(style->currentIndex()==5);
    const auto prior=added(p);const auto priorStyle=editing::decodeShapeStyle(prior.shapeJson);auto endpoint=[](const Layer& l,const editing::ShapeStyle& s){return l.transform.fromUnit({s.startX*(l.raster->width-1)/l.raster->width,s.startY*(l.raster->height-1)/l.raster->height});};const auto start=endpoint(prior,priorStyle);width->setValue(30);emit width->editingFinished();const auto changed=added(p);const auto changedStyle=editing::decodeShapeStyle(changed.shapeJson);const auto moved=endpoint(changed,changedStyle);REQUIRE(std::hypot(start.x-moved.x,start.y-moved.y)<.001);command(w,"edit.undo")->trigger();REQUIRE(added(p)==prior);
}
// The drawing bar shows one group of options per tool; a widget counts as hidden when its group is.
bool hiddenInBar(MainWindow& w,const char* name){auto* bar=w.findChild<QToolBar*>("drawingOptions");auto* widget=w.findChild<QWidget*>(name);REQUIRE(bar&&widget);return !widget->isVisibleTo(bar);}
void shape_bar_limits_selected_shape(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,12},{90,72});
    const auto hidden=[&](const char* name){return hiddenInBar(w,name);};
    for(const char* name:{"gradientTitle","gradientShape","gradientStyle","gradientReverse","gradientOpacityGroup","gradientOpacity","gradientOpacitySlider","gradientCancelButton","gradientApplyButton"})REQUIRE(hidden(name));
    for(const char* name:{"shapeLineWidth","shapeLineStyle","shapeLineCap","cropRatioChoice","shapeStrokeWidth","shapeStrokeColor"})REQUIRE(hidden(name));
    for(const char* name:{"shapeTitle","shapeKind","shapeFillColor","shapeCornerRadius","shapeSmoothing","shapeStroke"})REQUIRE(!hidden(name));
    kind(w)->choose(1);
    REQUIRE(hidden("shapeCornerRadius")&&hidden("shapeSmoothing"));
    REQUIRE(!hidden("shapeStroke")&&hidden("shapeLineWidth"));
    kind(w)->choose(2);
    REQUIRE(!hidden("shapeLineWidth")&&!hidden("shapeLineStyle")&&!hidden("shapeLineCap"));
    REQUIRE(hidden("shapeStroke")&&hidden("shapeCornerRadius"));
    const auto shapeId=p.active;command(w,"tool.move")->trigger();
    // The gradient options belong to the Gradient tool alone; a selected shape keeps its own options.
    REQUIRE(hidden("gradientShape")&&!hidden("shapeKind"));
    p.active="top";p.selected={"top"};shapeTool(w);
    REQUIRE(hidden("gradientShape")&&!hidden("shapeKind"));
    command(w,"tool.gradient")->trigger();
    REQUIRE(!hidden("gradientShape")&&!hidden("gradientTitle")&&hidden("shapeKind"));
    p.active=shapeId;p.selected={shapeId};command(w,"tool.gradient")->trigger();
    REQUIRE(!hidden("gradientShape")&&hidden("shapeKind"));
}
// The Fill well opens the color dialog; with a shape selected it repaints it in one undo step, with none it sets the next shape's color.
void fill_well_opens_color_dialog(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);
    const auto pick=[&](QColor color){auto* well=w.findChild<QAbstractButton*>("shapeFillColor");REQUIRE(well&&well->isEnabled());bool opened=false;
        QTimer::singleShot(0,&w,[&]{if(auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){opened=true;dialog->setCurrentColor(color);dialog->accept();}});
        well->click();QApplication::processEvents();REQUIRE(opened);};
    pick(QColor(10,200,30));
    REQUIRE(dynamic_cast<ui::ColorWell*>(w.findChild<QAbstractButton*>("shapeFillColor"))->color()==QColor(10,200,30));
    draw(p,{10,12},{90,72});const auto base=p.history.undoCount();
    pick(QColor(255,0,0));
    REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).red==1&&p.history.undoCount()==base+1);
    kind(w)->choose(2);draw(p,{10,12},{90,72});const auto lineBase=p.history.undoCount();
    pick(QColor(0,0,255));
    REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).blue==1&&p.history.undoCount()==lineBase+1);
}
void shape_background_fill_selected(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,12},{90,72});const auto id=p.active;
    auto* stroke=w.findChild<QCheckBox*>("shapeStroke");auto* width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");REQUIRE(stroke&&width);
    stroke->setChecked(true);width->setValue(3);emit width->editingFinished();
    const auto before=added(p);const auto beforeStyle=editing::decodeShapeStyle(before.shapeJson);
    REQUIRE(beforeStyle.strokeEnabled&&beforeStyle.strokeWidth==3&&before.raster->width==80&&before.raster->height==60);
    REQUIRE(before.raster->pixel(40,30)==Pixel{0,0,0,255}&&before.raster->pixel(0,0)==Pixel{0,0,0,255});
    const auto base=p.history.undoCount();
    chooseShapeBackground(w,"FF0000",true);
    const auto painted=added(p);const auto style=editing::decodeShapeStyle(painted.shapeJson);
    REQUIRE(painted.id==id&&painted.transform==before.transform);
    REQUIRE(style.red==1&&style.green==0&&style.blue==0);
    REQUIRE(style.strokeEnabled&&style.strokeWidth==beforeStyle.strokeWidth&&style.strokeRed==beforeStyle.strokeRed&&style.strokeGreen==beforeStyle.strokeGreen&&style.strokeBlue==beforeStyle.strokeBlue);
    REQUIRE(style.kind==beforeStyle.kind&&style.cornerRadius==beforeStyle.cornerRadius&&style.smoothing==beforeStyle.smoothing);
    REQUIRE(painted.raster->pixel(40,30)==Pixel{255,0,0,255}&&painted.raster->pixel(0,0)==Pixel{0,0,0,255});
    REQUIRE(p.history.undoCount()==base+1&&p.history.undoName()=="Shape Style");
    REQUIRE(paletteHex(w,"palette.foreground")=="000000"&&paletteHex(w,"palette.background")=="FF0000");
    command(w,"edit.undo")->trigger();REQUIRE(added(p)==before&&paletteHex(w,"palette.background")=="FF0000");
    command(w,"edit.redo")->trigger();REQUIRE(added(p)==painted);
    draw(p,{14,16},{40,40});
    REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).red==0&&editing::decodeShapeStyle(added(p).shapeJson).green==0&&editing::decodeShapeStyle(added(p).shapeJson).blue==0);
    REQUIRE(editing::decodeShapeStyle(layerById(p,id).shapeJson).red==1&&editing::decodeShapeStyle(layerById(p,id).shapeJson).green==0&&editing::decodeShapeStyle(layerById(p,id).shapeJson).blue==0);
}
void shape_background_fill_ellipse_and_line(){
    {MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);kind(w)->choose(1);draw(p,{10,12},{90,72});
        const auto before=added(p);const auto beforeStyle=editing::decodeShapeStyle(before.shapeJson);
        REQUIRE(beforeStyle.kind==editing::ShapeKind::Ellipse&&beforeStyle.cornerRadius==0);
        chooseShapeBackground(w,"00FF00",true);
        const auto style=editing::decodeShapeStyle(added(p).shapeJson);
        REQUIRE(style.kind==editing::ShapeKind::Ellipse&&style.cornerRadius==0&&style.red==0&&style.green==1&&style.blue==0);
        REQUIRE(added(p).transform==before.transform&&added(p).raster->pixel(40,30)==Pixel{0,255,0,255}&&p.history.undoName()=="Shape Style");}
    {MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);kind(w)->choose(2);draw(p,{10,30},{80,30});
        const auto before=added(p);const auto beforeStyle=editing::decodeShapeStyle(before.shapeJson);int px=-1,py=-1;
        for(int y=0;y<before.raster->height&&px<0;++y)for(int x=0;x<before.raster->width;++x)if(before.raster->pixel(x,y).a==255){px=x;py=y;break;}
        REQUIRE(px>=0&&before.raster->pixel(px,py)==Pixel{0,0,0,255});
        chooseShapeBackground(w,"0000FF",true);
        const auto style=editing::decodeShapeStyle(added(p).shapeJson);
        REQUIRE(style.kind==editing::ShapeKind::Line&&style.lineWidth==beforeStyle.lineWidth&&style.lineStyle==beforeStyle.lineStyle&&style.lineCap==beforeStyle.lineCap);
        REQUIRE(style.startX==beforeStyle.startX&&style.startY==beforeStyle.startY&&style.endX==beforeStyle.endX&&style.endY==beforeStyle.endY);
        REQUIRE(style.red==0&&style.green==0&&style.blue==1&&added(p).transform==before.transform&&added(p).raster->pixel(px,py)==Pixel{0,0,255,255});}
}
void shape_background_fill_cancel(){MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p);const auto before=*p.document;const auto count=p.history.undoCount();chooseShapeBackground(w,"FF0000",false);REQUIRE(*p.document==before&&p.history.undoCount()==count&&paletteHex(w,"palette.background")=="FFFFFF");}
void shape_background_fill_same_color(){MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p);const auto before=added(p);const auto count=p.history.undoCount();chooseShapeBackground(w,"000000",true);REQUIRE(added(p)==before&&p.history.undoCount()==count&&paletteHex(w,"palette.background")=="000000");}
void shape_background_fill_other_tool(){MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p);const auto before=added(p);const auto count=p.history.undoCount();command(w,"tool.move")->trigger();chooseShapeBackground(w,"FF0000",true);REQUIRE(added(p)==before&&p.history.undoCount()==count&&p.history.undoName()=="Rectangle"&&paletteHex(w,"palette.background")=="FF0000");}
void shape_background_fill_pixel_layer(){MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);const auto before=*p.document;chooseShapeBackground(w,"FF0000",true);REQUIRE(*p.document==before&&p.history.undoCount()==0&&paletteHex(w,"palette.background")=="FF0000");}
void shape_background_fill_draft(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p);const auto before=*p.document;const auto count=p.history.undoCount();
    down(p,{30,30});move(p,{70,60});REQUIRE(p.canvas->shapeDraft());
    chooseShapeBackground(w,"FF0000",true);
    REQUIRE(*p.document==before&&p.history.undoCount()==count&&p.canvas->shapeDraft());
    p.canvas->pointerCancel();REQUIRE(!p.canvas->shapeDraft()&&*p.document==before&&p.history.undoCount()==count&&paletteHex(w,"palette.background")=="FF0000");
}
// Every tool bar names its tool and shows only the controls of the active tool.
void tool_bars_show_their_own_controls(){
    MainWindow w(true);auto& mainProject=w.addProject(fixture());w.resize(3200,900);w.show();QApplication::processEvents();
    const auto tool=[&](const char* id){command(w,id)->trigger();QApplication::processEvents();};
    const auto shown=[&](const char* barName,const char* child){auto* bar=w.findChild<QToolBar*>(barName);auto* widget=w.findChild<QWidget*>(child);REQUIRE(bar&&widget);return !bar->isHidden()&&widget->isVisibleTo(bar);};
    const auto title=[&](const char* name){auto* label=w.findChild<QLabel*>(name);REQUIRE(label&&label->font().bold());return label->text();};
    tool("tool.heal");
    REQUIRE(shown("retouchOptions","retouchHealingMode")&&!shown("retouchOptions","retouchSmearMode")&&!shown("retouchOptions","retouchAligned")&&!shown("retouchOptions","retouchCloneHint")&&title("retouchFamily")=="Spot Healing");
    tool("tool.clone");
    REQUIRE(shown("retouchOptions","retouchAligned")&&shown("retouchOptions","retouchAllLayers")&&shown("retouchOptions","retouchCloneHint")&&!shown("retouchOptions","retouchHealingMode")&&title("retouchFamily")=="Clone Stamp");
    tool("tool.retouch");
    REQUIRE(shown("retouchOptions","retouchSmearMode")&&!shown("retouchOptions","retouchAligned")&&!shown("retouchOptions","retouchCloneHint")&&title("retouchFamily")=="Smear"&&w.findChild<QLabel*>("retouchOpacityLabel")->text()=="Strength");
    tool("tool.gradient");
    REQUIRE(shown("drawingOptions","gradientShape")&&shown("drawingOptions","gradientOpacityGroup")&&!shown("drawingOptions","shapeKind")&&title("gradientTitle")=="Gradient");
    REQUIRE(shown("drawingOptions","gradientSwatch"));
    // The Opacity caption sits right against its slider: the group does not stretch.
    {auto* group=w.findChild<QWidget*>("gradientOpacityGroup");auto* caption=group->findChild<QLabel*>();auto* track=w.findChild<QSlider*>("gradientOpacitySlider");REQUIRE(caption&&track);const int gap=track->mapTo(group,QPoint(0,0)).x()-(caption->mapTo(group,QPoint(0,0)).x()+caption->width());REQUIRE(gap>=0&&gap<=10);}
    auto* slider=w.findChild<QSlider*>("gradientOpacitySlider");auto* number=w.findChild<QDoubleSpinBox*>("gradientOpacity");REQUIRE(slider&&number);
    slider->setValue(40);REQUIRE(number->value()==40);number->setValue(65);REQUIRE(slider->value()==65);
    REQUIRE(!command(w,"gradient.apply")->isEnabled());
    REQUIRE(!w.findChild<QPushButton*>("gradientApplyButton")->isEnabled());
    tool("tool.shape");
    REQUIRE(shown("drawingOptions","shapeKind")&&!shown("drawingOptions","gradientShape")&&title("shapeTitle")=="Shape");
    // Rectangle order: Fill, Stroke, Width, Radius, Smooth Corners.
    {auto* bar=w.findChild<QToolBar*>("drawingOptions");const auto x=[&](const char* name){auto* widget=w.findChild<QWidget*>(name);REQUIRE(widget);return widget->mapTo(bar,QPoint(0,0)).x();};
     w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);QApplication::processEvents();
     REQUIRE(x("shapeFillColor")<x("shapeStroke")&&x("shapeStroke")<x("shapeStrokeColor")&&x("shapeStrokeColor")<x("shapeStrokeWidth")&&x("shapeStrokeWidth")<x("shapeCornerRadius")&&x("shapeCornerRadius")<x("shapeSmoothing"));
     REQUIRE(!w.findChild<QCheckBox*>("shapeSmoothing")->isEnabled());
     w.findChild<QDoubleSpinBox*>("shapeCornerRadius")->setValue(10);REQUIRE(w.findChild<QSlider*>("shapeCornerRadiusSlider")->value()==10&&w.findChild<QCheckBox*>("shapeSmoothing")->isEnabled());}
    tool("tool.type");
    REQUIRE(!w.findChild<QToolBar*>("typeOptions")->isHidden());
    REQUIRE(w.findChild<QToolButton*>("textFont")->isVisibleTo(w.findChild<QToolBar*>("typeOptions")));
    REQUIRE(title("typeTitle")=="Type");
    REQUIRE(!shown("typeOptions","textDoneButton"));
    // Without a text being edited, the color well still opens the color dialog and sets the color of the next text.
    {auto* well=dynamic_cast<ui::ColorWell*>(w.findChild<QAbstractButton*>("textColor"));REQUIRE(well&&well->isEnabled());bool opened=false;
     QTimer::singleShot(0,&w,[&]{if(auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){opened=true;dialog->setCurrentColor(QColor(10,200,30));dialog->accept();}});
     well->click();QApplication::processEvents();REQUIRE(opened&&well->color()==QColor(10,200,30));}
    // The font and style selectors are capsules like the other drop-downs, and the alignment is drawn with icons.
    REQUIRE(dynamic_cast<ui::CapsuleButton*>(w.findChild<QToolButton*>("textFont"))&&dynamic_cast<ui::CapsuleDropdown*>(w.findChild<QComboBox*>("textStyle")));
    REQUIRE(!w.findChild<QToolButton*>("textAlignLeft")->icon().isNull());
    tool("tool.eyedropper");
    REQUIRE(shown("eyedropperOptions","eyedropperSampleRing")&&title("eyedropperTitle")=="Eyedropper"&&w.findChild<QCheckBox*>("eyedropperSampleRing")->isChecked());
    tool("tool.zoom");
    // The status bar shows the view and canvas on the left and a hint for the tool on the right.
    {auto text=[&](const char* name){auto* label=w.findChild<QLabel*>(name);REQUIRE(label);return label->text();};
     REQUIRE(text("statusZoom").endsWith(" %")&&text("statusDimensions").contains(QString::fromUtf8(" × "))&&text("statusProfile")=="sRGB · Transparent");
     REQUIRE(text("statusHint").startsWith("Click to zoom in"));
     tool("tool.marquee");REQUIRE(text("statusHint").startsWith("Drag a rectangle")&&text("statusHint").contains("Alt subtract"));
     // A message left on the status bar does not stay in place of the next tool's hint.
     w.statusBar()->showMessage("Object selection");tool("tool.zoom");REQUIRE(text("statusHint").startsWith("Click to zoom in"));}
    // A hint too long for the row gives up its own width and offers the whole text in a tooltip; one that fits has none.
    {auto* hint=w.findChild<QLabel*>("statusHint");const auto tip=[&]{QHelpEvent help(QEvent::ToolTip,QPoint(),QPoint());QApplication::sendEvent(hint,&help);return hint->toolTip();};
     w.statusBar()->showMessage(QString(2000,'x'));QApplication::processEvents();REQUIRE(hint->minimumSizeHint().width()==0&&hint->width()<hint->sizeHint().width()&&tip()==hint->text());
     w.statusBar()->showMessage("Ok");QApplication::processEvents();REQUIRE(hint->width()>=hint->sizeHint().width()&&tip().isEmpty());w.statusBar()->clearMessage();}
    REQUIRE(shown("zoomOptions","zoomPercent")&&title("zoomTitle")=="Zoom"&&w.findChild<QToolBar*>("eyedropperOptions")->isHidden());
    {auto* field=w.findChild<QDoubleSpinBox*>("zoomPercent");auto* canvas=mainProject.canvas;REQUIRE(field&&canvas);
     field->setValue(200);emit field->editingFinished();QApplication::processEvents();REQUIRE(std::abs(canvas->zoom-2)<1e-9);
     canvas->zoomAt(0.5,canvas->contentRect().center());QApplication::processEvents();REQUIRE(field->value()==50);}
    tool("tool.move");
    REQUIRE(w.findChild<QToolBar*>("eyedropperOptions")->isHidden()&&w.findChild<QToolBar*>("zoomOptions")->isHidden()&&w.findChild<QToolBar*>("typeOptions")->isHidden());
}
// Dragging a caption scrubs the value of its field; the helper sends press, move and release the way the mouse does.
void sendMouse(QWidget* label,QEvent::Type type,double globalX,Qt::KeyboardModifiers modifiers={}){
    const QPointF local(label->width()/2.,label->height()/2.);const QPointF global=label->mapToGlobal(local)+QPointF(globalX,0);
    QMouseEvent event(type,local,global,Qt::LeftButton,type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,modifiers);QApplication::sendEvent(label,&event);
}
QLabel* captionOf(MainWindow& w,const char* group){auto* host=w.findChild<QWidget*>(group);REQUIRE(host);auto* label=host->findChild<QLabel*>();REQUIRE(label);return label;}
void scrub_drag_is_one_undo_step(){
    MainWindow w(true);auto& p=w.addProject(fixture());w.resize(3200,900);w.show();shapeTool(w);draw(p,{10,12},{90,72});
    w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);QApplication::processEvents();
    auto* width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");auto* label=captionOf(w,"shapeStrokeGroup");REQUIRE(width&&label->cursor().shape()==Qt::SplitHCursor);
    const double start=width->value();const auto base=p.history.undoCount();
    sendMouse(label,QEvent::MouseButtonPress,0);sendMouse(label,QEvent::MouseMove,10);
    REQUIRE(std::abs(width->value()-(start+10))<1e-9);
    sendMouse(label,QEvent::MouseMove,20,Qt::ShiftModifier);sendMouse(label,QEvent::MouseMove,30,Qt::ShiftModifier);REQUIRE(std::abs(width->value()-(start+11))<1e-9);
    sendMouse(label,QEvent::MouseMove,30);sendMouse(label,QEvent::MouseMove,20);REQUIRE(std::abs(width->value()-(start+1))<1e-9);
    sendMouse(label,QEvent::MouseButtonRelease,20);
    REQUIRE(editing::decodeShapeStyle(added(p).shapeJson).strokeWidth==width->value());
    REQUIRE(p.history.undoCount()==base+1&&p.history.undoName()=="Shape Style");
    command(w,"edit.undo")->trigger();REQUIRE(p.history.undoCount()==base&&std::abs(width->value()-start)<1e-9);
}
void scrub_escape_and_click(){
    MainWindow w(true);auto& p=w.addProject(fixture());w.resize(3200,900);w.show();shapeTool(w);draw(p,{10,12},{90,72});
    w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);QApplication::processEvents();
    auto* width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");auto* label=captionOf(w,"shapeStrokeGroup");
    const double start=width->value();const auto base=p.history.undoCount();const auto before=added(p);
    sendMouse(label,QEvent::MouseButtonPress,0);sendMouse(label,QEvent::MouseMove,25);REQUIRE(width->value()!=start);
    QTest::keyClick(&w,Qt::Key_Escape);QApplication::processEvents();
    sendMouse(label,QEvent::MouseButtonRelease,25);
    REQUIRE(width->value()==start&&added(p)==before&&p.history.undoCount()==base);
    // A click without movement leaves the value alone and puts the cursor in the field.
    sendMouse(label,QEvent::MouseButtonPress,0);sendMouse(label,QEvent::MouseButtonRelease,0);QApplication::processEvents();
    REQUIRE(width->value()==start&&p.history.undoCount()==base);
}
void scrub_zoom_title(){
    MainWindow w(true);auto& p=w.addProject(fixture());w.resize(3200,900);w.show();command(w,"tool.zoom")->trigger();QApplication::processEvents();
    auto* title=w.findChild<QLabel*>("zoomTitle");auto* field=w.findChild<QDoubleSpinBox*>("zoomPercent");REQUIRE(title&&field&&title->cursor().shape()==Qt::SplitHCursor);
    p.canvas->zoomAt(1,p.canvas->contentRect().center());QApplication::processEvents();REQUIRE(field->value()==100);
    sendMouse(title,QEvent::MouseButtonPress,0);sendMouse(title,QEvent::MouseMove,50);
    REQUIRE(field->value()==150&&std::abs(p.canvas->zoom-1.5)<1e-9);
    sendMouse(title,QEvent::MouseMove,50,Qt::ControlModifier);sendMouse(title,QEvent::MouseMove,60,Qt::ControlModifier);
    REQUIRE(field->value()==250&&std::abs(p.canvas->zoom-2.5)<1e-9);
    sendMouse(title,QEvent::MouseButtonRelease,60);REQUIRE(std::abs(p.canvas->zoom-2.5)<1e-9);
    // The Brush size and the Tracking captions scrub their fields too.
    for(const char* name:{"brushSize","textTracking"}){auto* field=w.findChild<QWidget*>(name);if(!field){auto any=w.findChildren<QDoubleSpinBox*>();for(auto* box:any)if(box->accessibleName()==(QString(name)=="brushSize"?"Brush diameter":"Tracking"))field=box;}
        REQUIRE(field);auto* label=field->parentWidget()->findChild<QLabel*>();REQUIRE(label&&label->cursor().shape()==Qt::SplitHCursor);}
}
// Double-clicking a caption in an options bar restores the original value, as one undo step where the field edits the document.
void scrub_double_click_reset(){
    MainWindow w(true);auto& p=w.addProject(fixture());w.resize(3200,900);w.show();shapeTool(w);draw(p,{10,12},{90,72});
    auto doubleClick=[](QLabel* label){REQUIRE(label);for(auto type:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease,QEvent::MouseButtonDblClick,QEvent::MouseButtonRelease})sendMouse(label,type,0);QApplication::processEvents();};
    w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);QApplication::processEvents();
    auto* width=w.findChild<QDoubleSpinBox*>("shapeStrokeWidth");auto* label=captionOf(w,"shapeStrokeGroup");auto* slider=w.findChild<QSlider*>("shapeStrokeWidthSlider");
    width->setValue(9);QMetaObject::invokeMethod(width,"editingFinished");const auto base=p.history.undoCount();const auto before=added(p);
    doubleClick(label);
    REQUIRE(width->value()==2&&slider->value()==2&&editing::decodeShapeStyle(added(p).shapeJson).strokeWidth==2);
    REQUIRE(p.history.undoCount()==base+1&&p.history.undoName()=="Shape Style");
    doubleClick(label);REQUIRE(width->value()==2&&p.history.undoCount()==base+1);
    // A real Ctrl+Z, sent to whatever holds the focus after the double-click.
    QWidget* focus=QApplication::focusWidget();QTest::keyClick(focus?focus:static_cast<QWidget*>(p.canvas),Qt::Key_Z,Qt::ControlModifier);QApplication::processEvents();
    REQUIRE(p.history.undoCount()==base&&added(p)==before&&width->value()==9&&width->text().startsWith("9"));
    // Arrow steps leave their edit open while the field keeps the focus; the reset is still a step of its own.
    width->setFocus();for(int i=0;i<5;++i)QTest::keyClick(width,Qt::Key_Up);REQUIRE(width->value()==14);
    doubleClick(label);REQUIRE(width->value()==2&&p.history.undoCount()==base+2);
    command(w,"edit.undo")->trigger();QApplication::processEvents();REQUIRE(width->value()==14&&editing::decodeShapeStyle(added(p).shapeJson).strokeWidth==14);
    command(w,"edit.undo")->trigger();QApplication::processEvents();REQUIRE(width->value()==9&&p.history.undoCount()==base&&added(p)==before);
    width->setEnabled(false);doubleClick(label);REQUIRE(width->value()==9&&p.history.undoCount()==base);width->setEnabled(true);
    // A drag still works after a double-click.
    doubleClick(label);sendMouse(label,QEvent::MouseButtonPress,0);sendMouse(label,QEvent::MouseMove,10);sendMouse(label,QEvent::MouseButtonRelease,10);REQUIRE(width->value()==12);

    command(w,"tool.zoom")->trigger();QApplication::processEvents();
    auto* zoom=w.findChild<QDoubleSpinBox*>("zoomPercent");p.canvas->zoomAt(3,p.canvas->contentRect().center());QApplication::processEvents();
    doubleClick(w.findChild<QLabel*>("zoomTitle"));REQUIRE(zoom->value()==100&&std::abs(p.canvas->zoom-1)<1e-9);
    // The field shows a whole percentage, so a view that only rounds to 100 still has to move to it.
    p.canvas->zoomAt(1.004,p.canvas->contentRect().center());QApplication::processEvents();REQUIRE(zoom->value()==100);
    doubleClick(w.findChild<QLabel*>("zoomTitle"));REQUIRE(std::abs(p.canvas->zoom-1)<1e-9);

    // The caption of a bar field: the scrub label that shares the closest container with it.
    auto numberField=[&](const char* accessibleName){for(auto* box:w.findChildren<QDoubleSpinBox*>())if(box->accessibleName()==accessibleName&&box->property("numberField").toBool())return box;throw std::runtime_error(std::string("missing field ")+accessibleName);};
    auto captionFor=[](QWidget* box)->QLabel*{for(auto* candidate:box->parentWidget()->findChildren<QLabel*>(Qt::FindDirectChildrenOnly))if(candidate->cursor().shape()==Qt::SplitHCursor)return candidate;return nullptr;};
    auto resets=[&](const char* tool,const char* accessibleName,double changed,double wanted){
        command(w,tool)->trigger();QApplication::processEvents();
        auto* box=numberField(accessibleName);auto* caption=captionFor(box);REQUIRE(caption&&box->isEnabled());
        box->setValue(changed);doubleClick(caption);
        if(std::abs(box->value()-wanted)>1e-9)throw std::runtime_error(std::string(accessibleName)+" reset to "+std::to_string(box->value()));
    };
    resets("tool.brush","Brush diameter",300,40);
    resets("tool.brush","Brush hardness",30,100);
    resets("tool.brush","Brush opacity",30,100);
    resets("tool.clone","Retouch diameter",300,40);
    resets("tool.clone","Retouch hardness",30,0);
    resets("tool.heal","Retouch hardness",30,100);
    resets("tool.heal","Retouch opacity",30,100);
    resets("tool.gradient","Gradient opacity",30,100);
    command(w,"tool.wand")->trigger();QApplication::processEvents();
    {auto* tolerance=w.findChild<QSpinBox*>("wandTolerance");tolerance->setValue(200);doubleClick(w.findChild<QLabel*>("wandToleranceCaption"));REQUIRE(tolerance->value()==32&&QApplication::focusWidget()==p.canvas);}
    shapeTool(w);QApplication::processEvents();
    {kind(w)->choose(2);QApplication::processEvents();auto* line=w.findChild<QDoubleSpinBox*>("shapeLineWidth");line->setValue(30);doubleClick(captionOf(w,"shapeLineWidthGroup"));REQUIRE(line->value()==4);}
    {kind(w)->choose(0);QApplication::processEvents();auto* corner=radius(w);corner->setValue(30);doubleClick(captionOf(w,"shapeCornerRadiusGroup"));REQUIRE(corner->value()==0);}
    // The shape sliders restore the same originals as the names, not the end of their tracks.
    for(const auto& [index,name,wanted]:{std::tuple{0,"shapeStrokeWidth",2.},std::tuple{2,"shapeLineWidth",4.},std::tuple{0,"shapeCornerRadius",0.}}){
        kind(w)->choose(index);QApplication::processEvents();w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);QApplication::processEvents();
        auto* box=w.findChild<QDoubleSpinBox*>(name);auto* track=w.findChild<QSlider*>(QString(name)+"Slider");REQUIRE(box&&track&&track->isEnabled());
        box->setValue(30);QTest::mouseDClick(track,Qt::LeftButton);QApplication::processEvents();REQUIRE(box->value()==wanted);
    }
    command(w,"tool.type")->trigger();QApplication::processEvents();
    {auto* size=w.findChild<QDoubleSpinBox*>("textSize");size->setValue(90);doubleClick(captionOf(w,"textSizeGroup"));REQUIRE(size->value()==48);}

    // Transform: X has no original value, Scale goes back to 100 percent.
    command(w,"tool.move")->trigger();p.active="top";p.selected={p.active};QApplication::processEvents();
    auto* xName=w.findChild<QLabel*>("transformCaptionX");auto* x=w.findChild<QDoubleSpinBox*>("transformGeometryX");REQUIRE(x&&xName);
    const double position=x->value();doubleClick(xName);REQUIRE(x->value()==position);
    auto* scale=w.findChild<QDoubleSpinBox*>("transformScale");REQUIRE(scale&&scale->isEnabled());scale->setValue(250);QApplication::processEvents();
    doubleClick(w.findChild<QLabel*>("transformScaleCaption"));REQUIRE(std::abs(scale->value()-100)<1e-9);
}
// The Magic Wand sample, Crop ratio and Gradient color lists and the Type font and style lists open as rounded glass panels:
// painted inside, transparent outside the rounded corners.
bool glass(QWidget* popup){
    REQUIRE(popup&&popup->isVisible()&&popup->testAttribute(Qt::WA_TranslucentBackground));
    const QImage panel=popup->grab().toImage();const double scale=panel.devicePixelRatio();
    const auto alpha=[&](int x,int y){return panel.pixelColor(int(x*scale),int(y*scale)).alpha();};
    return alpha(2,2)==0&&alpha(popup->width()-3,popup->height()-3)==0&&alpha(popup->width()/2,popup->height()-4)>0;
}
void filter_sliders_use_option_slider(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    command(w,"filter.gaussian")->trigger();QApplication::processEvents();
    QDialog* panel=nullptr;for(auto* d:w.findChildren<QDialog*>())if(d->isVisible())panel=d;
    REQUIRE(panel);int count=0;
    for(auto* slider:panel->findChildren<QSlider*>()){++count;REQUIRE(dynamic_cast<ui::OptionSlider*>(slider));}
    REQUIRE(count>0);panel->reject();QApplication::processEvents();
}
void filter_lists_use_glass_dropdown(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    command(w,"filter.lens_effects")->trigger();QApplication::processEvents();
    QDialog* panel=nullptr;for(auto* d:w.findChildren<QDialog*>())if(d->isVisible())panel=d;
    REQUIRE(panel);auto* mode=panel->findChild<QComboBox*>("lensEffectMode");REQUIRE(mode);
    int count=0;for(auto* box:panel->findChildren<QComboBox*>()){++count;REQUIRE(dynamic_cast<ui::CapsuleDropdown*>(box)&&box->property("glassPopup").toBool());}
    REQUIRE(count>0);panel->reject();QApplication::processEvents();
}
void lens_effects_panel_fits_its_rows(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    command(w,"filter.lens_effects")->trigger();QApplication::processEvents();
    QDialog* panel=nullptr;for(auto* d:w.findChildren<QDialog*>())if(d->isVisible())panel=d;
    REQUIRE(panel);auto* mode=panel->findChild<QComboBox*>("lensEffectMode");REQUIRE(mode);
    const int order[]{3,0,4,1,2,3,2,4,0,1,4,3};
    for(int index:order){
        mode->setCurrentIndex(index);QTest::qWait(20);QApplication::processEvents();
        REQUIRE(panel->height()<=panel->sizeHint().height()+4);
    }
    panel->reject();QApplication::processEvents();
}
void layer_blend_list_is_glass(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    auto* blend=w.findChild<QComboBox*>("layerBlend");REQUIRE(blend&&blend->count()>1);
    blend->showPopup();QApplication::processEvents();
    REQUIRE(glass(blend->view()->window()));
    blend->hidePopup();QApplication::processEvents();
}
void layer_effect_lists_are_glass(){
    MainWindow w(true);auto& project=w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    REQUIRE(!project.active.empty());
    auto* menu=w.findChild<QMenu*>("layerEffectsMenu");REQUIRE(menu&&menu->actions().size()==6);
    for(auto* action:menu->actions()){
        int lists=0;bool checked=false;
        QTimer::singleShot(50,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(dialog){for(auto* box:dialog->findChildren<QComboBox*>()){++lists;if(!(dynamic_cast<ui::CapsuleDropdown*>(box)&&box->property("glassPopup").toBool()))lists=-100;}checked=true;dialog->reject();}
        });
        action->trigger();
        REQUIRE(checked);REQUIRE(lists==2);
    }
}
void options_lists_are_rounded_glass(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    const auto tool=[&](const char* id){command(w,id)->trigger();QApplication::processEvents();};
    for(const auto& [id,name]:{std::pair{"tool.wand","wandSampleSize"},{"tool.crop","cropRatioChoice"},{"tool.gradient","gradientStyle"},{"tool.move","transformSampling"},{"tool.shape","shapeLineStyle"},{"tool.shape","shapeLineCap"}}){
        tool(id);auto* box=w.findChild<QComboBox*>(name);REQUIRE(box);
        box->showPopup();QApplication::processEvents();
        REQUIRE(glass(box->view()->window()));
        box->hidePopup();QApplication::processEvents();
    }
    tool("tool.type");
    auto* fonts=w.findChild<QToolButton*>("textFont");REQUIRE(fonts&&fonts->isEnabled());
    fonts->click();QApplication::processEvents();
    auto* popup=w.findChild<QWidget*>("textFontPopup");
    REQUIRE(glass(popup));
    popup->hide();QApplication::processEvents();
    auto* styles=w.findChild<QComboBox*>("textStyle");REQUIRE(styles&&styles->count()>0);
    // The style list opens without the roll animation, which would show an opaque snapshot, and leaves the setting as it was.
    QApplication::setEffectEnabled(Qt::UI_General,true);QApplication::setEffectEnabled(Qt::UI_AnimateCombo,true);
    REQUIRE(QApplication::isEffectEnabled(Qt::UI_AnimateCombo));
    styles->showPopup();QApplication::processEvents();
    REQUIRE(QApplication::isEffectEnabled(Qt::UI_AnimateCombo));
    REQUIRE(glass(styles->view()->window()));
    // Every style name fits beside the check mark, although the list of an editable box starts as wide as the box.
    const int room=styles->view()->viewport()->width()-ui::layer_panel::blendMenuTextInset-8-2*8;
    for(int index=0;index<styles->count();++index)REQUIRE(styles->view()->fontMetrics().horizontalAdvance(styles->itemText(index))<=room);
    styles->hidePopup();QApplication::processEvents();
    // A click on the style field opens its list, and the list stays open once the button is released.
    // Through the window, as a real click is: the release then goes to the open list.
    QWindow* window=w.windowHandle();REQUIRE(window);
    const QPoint field=window->mapFromGlobal(styles->lineEdit()->mapToGlobal(styles->lineEdit()->rect().center()));
    QTest::mousePress(window,Qt::LeftButton,{},field);QApplication::processEvents();
    REQUIRE(styles->view()->isVisible());
    QTest::mouseRelease(window,Qt::LeftButton,{},field);QApplication::processEvents();
    REQUIRE(styles->view()->isVisible());
    styles->hidePopup();QApplication::processEvents();
}
// The Layers footer menus (New Adjustment Layer, New Filter Layer, Add Layer Effect) open as rounded glass panels with
// their items drawn over the glass, and without the roll or fade animation, which would show an opaque snapshot.
void layer_footer_menus_are_rounded_glass(){
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    QApplication::setEffectEnabled(Qt::UI_General,true);QApplication::setEffectEnabled(Qt::UI_AnimateMenu,true);
    for(const char* name:{"layerAdjustmentFooterMenu","layerFilterLayerFooterMenu","layerEffectsMenu"}){
        auto* menu=w.findChild<QMenu*>(name);REQUIRE(menu&&!menu->actions().isEmpty());
        menu->popup(w.mapToGlobal(QPoint(200,200)));QApplication::processEvents();
        REQUIRE(QApplication::isEffectEnabled(Qt::UI_AnimateMenu));
        REQUIRE(glass(menu));
        // The first item's name is drawn in light ink over the glass.
        const QImage panel=menu->grab().toImage();const double scale=panel.devicePixelRatio();
        const QRect item=menu->actionGeometry(menu->actions().first());
        int lightest=0;
        for(int y=item.top();y<=item.bottom();++y)for(int x=item.left();x<=item.right();++x)lightest=std::max(lightest,panel.pixelColor(int(x*scale),int(y*scale)).lightness());
        REQUIRE(lightest>180);
        menu->hide();QApplication::processEvents();
    }
}
// The two Layers footer menu buttons are greyed whenever none of their layer commands can run.
void layer_footer_menu_buttons_follow_editability(){
    MainWindow w(true);w.resize(1600,900);w.show();QApplication::processEvents();
    auto* adjustment=w.findChild<QToolButton*>("layerAdjustmentButton");auto* filter=w.findChild<QToolButton*>("layerFilterLayerButton");
    REQUIRE(adjustment&&filter);
    const auto enabled=[&](bool value){QApplication::processEvents();return adjustment->isEnabled()==value&&filter->isEnabled()==value;};
    REQUIRE(enabled(false));
    const auto original=fixture();auto&p=w.addProject(original);
    REQUIRE(enabled(true));
    command(w,"adjust.new.invert")->trigger();
    REQUIRE(enabled(false));
    QDialog* panel=nullptr;for(auto* widget:QApplication::topLevelWidgets())for(auto* dialog:widget->findChildren<QDialog*>())if(dialog->isVisible())panel=dialog;
    REQUIRE(panel);panel->reject();
    REQUIRE(enabled(true));
    command(w,"edit.undo")->trigger();
    REQUIRE(p.document==original&&p.history.undoCount()==0&&enabled(true));
    command(w,"tool.crop")->trigger();
    REQUIRE(enabled(false));
    command(w,"tool.move")->trigger();
    REQUIRE(enabled(true));
    w.addEmptyProject(false);
    REQUIRE(enabled(false));
}
// Each footer entry is a Layer menu command, so it creates the same layer in the same place and undo step.
void layer_footer_menus_match_menu_commands(){
    MainWindow w(true);
    auto* adjustment=w.findChild<QMenu*>("layerAdjustmentFooterMenu");auto* filter=w.findChild<QMenu*>("layerFilterLayerFooterMenu");
    REQUIRE(adjustment&&filter&&adjustment->actions().size()==9&&!filter->actions().isEmpty());
    std::set<QString> footer,registered;
    for(auto* menu:{adjustment,filter})for(auto* action:menu->actions())REQUIRE(footer.insert(action->property("commandId").toString()).second);
    for(auto* action:w.findChildren<QAction*>()){const auto id=action->property("commandId").toString();if(id.startsWith("adjust.new."))registered.insert(id);}
    REQUIRE(footer==registered);
    for(const auto& [menuName,id]:{std::pair{"layerAdjustmentFooterMenu","adjust.new.invert"},{"layerFilterLayerFooterMenu","adjust.new.gaussian"}}){
        MainWindow fromFooter(true),fromMenu(true);
        auto&a=fromFooter.addProject(fixture());auto&b=fromMenu.addProject(fixture());
        for(auto* project:{&a,&b}){project->active="middle";project->selected={"middle"};}
        QAction* entry=nullptr;for(auto* action:fromFooter.findChild<QMenu*>(menuName)->actions())if(action->property("commandId").toString()==id)entry=action;
        REQUIRE(entry);entry->trigger();
        QMenu* live=nullptr;for(auto* menu:fromMenu.menuBar()->findChildren<QMenu*>())if(menu->title()=="New Adjustment Layer")live=menu;
        REQUIRE(live);
        QAction* original=nullptr;for(auto* action:live->actions())if(action->property("commandId").toString()==id)original=action;
        REQUIRE(original);original->trigger();
        REQUIRE(a.document->layers.size()==4&&b.document->layers.size()==4);
        const auto&x=a.document->layers[2];const auto&y=b.document->layers[2];
        REQUIRE(x.id==a.active&&y.id==b.active);
        REQUIRE(x.name==y.name&&x.parentId==y.parentId&&x.transform==y.transform&&!x.adjustmentJson.empty()&&x.adjustmentJson==y.adjustmentJson);
        REQUIRE(a.history.undoCount()==1&&b.history.undoCount()==1&&a.history.undoName()==b.history.undoName());
    }
}
void layer_footer_menus_open_upward(){
    MainWindow w(true);w.addProject(fixture());w.resize(1280,760);w.show();QApplication::processEvents();
    for(const char* name:{"layerAdjustmentButton","layerFilterLayerButton"}){
        auto* button=w.findChild<QToolButton*>(name);REQUIRE(button&&button->isEnabled()&&button->menu());
        const QRect screen=button->screen()->availableGeometry();
        // Bring the footer near the bottom of the screen, where a menu opening downward would not fit.
        w.move(w.pos()+QPoint(screen.center().x(),screen.bottom()-20)-button->mapToGlobal(button->rect().center()));QApplication::processEvents();
        button->click();QApplication::processEvents();
        auto* menu=button->menu();REQUIRE(menu->isVisible());
        REQUIRE(menu->geometry().bottom()<button->mapToGlobal(QPoint()).y());
        REQUIRE(screen.contains(menu->geometry()));
        menu->hide();QApplication::processEvents();
    }
}
// Every menu of the top bar and every submenu opens as a rounded glass panel, with its disabled entries in the dimmed glass ink.
void menu_bar_menus_are_rounded_glass(){
    MainWindow w(true);w.resize(1600,900);w.show();QApplication::processEvents();
    QApplication::setEffectEnabled(Qt::UI_General,true);QApplication::setEffectEnabled(Qt::UI_AnimateMenu,true);
    QStringList titles;for(auto* action:w.menuBar()->actions())titles<<action->text().remove('&');
    REQUIRE(titles==QStringList{"File","Edit","View","Select","Image","Filters","Layer","Help"});
    int disabled=0,submenus=0;
    for(auto* menu:w.menuBar()->findChildren<QMenu*>()){
        // The overflow menu of a narrow window has no title and is not one of the eight.
        if(menu->title().isEmpty()||menu->actions().isEmpty())continue;
        if(!w.menuBar()->actions().contains(menu->menuAction()))++submenus;
        menu->popup(w.mapToGlobal(QPoint(100,60)));QApplication::processEvents();
        REQUIRE(glass(menu));
        REQUIRE(QApplication::isEffectEnabled(Qt::UI_AnimateMenu));
        for(auto* action:menu->actions()){
            if(action->isSeparator()||action->isEnabled())continue;
            ++disabled;
            const QImage panel=menu->grab().toImage();const double scale=panel.devicePixelRatio();
            const QRect item=menu->actionGeometry(action);
            int lightest=0;
            for(int y=item.top();y<=item.bottom();++y)for(int x=item.left();x<=item.right();++x)lightest=std::max(lightest,panel.pixelColor(int(x*scale),int(y*scale)).lightness());
            REQUIRE(lightest>120&&lightest<200);
            break;
        }
        menu->hide();QApplication::processEvents();
    }
    REQUIRE(submenus>=8&&disabled>0);
}
// Light text stays readable when a glass panel opens over a bright picture; a dark backdrop keeps the plain glass.
void glass_darkens_bright_backdrops(){
    QImage backdrop(64,64,QImage::Format_RGB32);backdrop.fill(QColor(30,30,30));
    REQUIRE(ui::glassVeilOpacity(backdrop)==0&&ui::glassVeilOpacity({})==0);
    const auto veiled=[](double value,double opacity){return value*(1-opacity)+31*opacity;};
    backdrop.fill(Qt::white);REQUIRE(veiled(255,ui::glassVeilOpacity(backdrop))<=96);
    // One bright corner is enough: the text over it must stay readable too.
    backdrop.fill(QColor(30,30,30));for(int y=0;y<16;++y)for(int x=0;x<16;++x)backdrop.setPixelColor(x,y,Qt::white);
    REQUIRE(ui::glassVeilOpacity(backdrop)>0.5);
}
// The tooltip window currently on screen, which Qt creates and reuses itself.
QWidget* visibleTip(){for(auto* widget:QApplication::topLevelWidgets())if(widget->inherits("QTipLabel")&&widget->isVisible())return widget;return nullptr;}
// Every tooltip is a rounded Liquid Glass panel that casts no rectangular shadow, lets clicks through and opens without
// the fade or roll, which would show an opaque snapshot. Qt moves the same window to the next tooltip.
void tooltips_are_glass(){
    QApplication::setEffectEnabled(Qt::UI_General,true);QApplication::setEffectEnabled(Qt::UI_AnimateTooltip,true);QApplication::setEffectEnabled(Qt::UI_FadeTooltip,true);
    MainWindow w(true);w.addProject(fixture());w.resize(1600,900);w.show();QApplication::processEvents();
    REQUIRE(!QApplication::isEffectEnabled(Qt::UI_AnimateTooltip)&&!QApplication::isEffectEnabled(Qt::UI_FadeTooltip));
    auto* button=w.findChild<QToolButton*>("layerAddButton");REQUIRE(button);
    for(const auto& [offset,text]:{std::pair{200,"Move (V)"},{420,"New blank layer (Ctrl+Shift+N)"}}){
        QToolTip::showText(w.mapToGlobal(QPoint(offset,offset)),text,button);QApplication::processEvents();QTest::qWait(30);
        auto* tip=visibleTip();REQUIRE(tip&&QToolTip::text()==text);
        REQUIRE(tip->windowFlags().testFlag(Qt::NoDropShadowWindowHint)&&tip->windowFlags().testFlag(Qt::WindowTransparentForInput));
        REQUIRE(glass(tip));
        const QImage panel=tip->grab().toImage();const double scale=panel.devicePixelRatio();
        const auto middle=[&](int y){return qGray(panel.pixel(int(tip->width()/2*scale),int(y*scale)));};
        // The glass is lit from its top edge, unlike a flat panel.
        REQUIRE(middle(2)>middle(tip->height()-3));
        int lightest=0;
        for(int y=0;y<panel.height();++y)for(int x=int(8*scale);x<panel.width()-int(8*scale);++x)lightest=std::max(lightest,qGray(panel.pixel(x,y)));
        REQUIRE(lightest>180);
    }
    QToolTip::hideText();
}
// Hovering a layer row lights a translucent glass band across the whole list width, lined along its top and bottom edges
// only. An unselected row is lit at once; over a selected row's own fill the glass fades in. Each row the pointer leaves
// fades out on its own, so a quick sweep leaves a trail of them. Hovering edits nothing.
void layer_row_hover_is_glass(){
    MainWindow w(true);const auto original=fixture();auto& p=w.addProject(original);w.resize(1600,900);w.show();QApplication::processEvents();
    auto* tree=w.findChild<QTreeWidget*>("layersTree");REQUIRE(tree&&tree->topLevelItemCount()==3);
    auto* view=tree->viewport();
    const auto row=[&](const char* id){for(int i=0;i<tree->topLevelItemCount();++i)if(auto* item=tree->topLevelItem(i);item->data(0,Qt::UserRole).toString()==id){const QRect r=tree->visualItemRect(item);return QRect(0,r.y(),view->width(),r.height());}throw std::runtime_error("layer row missing");};
    const auto shot=[&]{QApplication::processEvents();return view->grab().toImage();};
    const auto part=[](const QImage& image,const QRect& r){const double scale=image.devicePixelRatio();return image.copy(QRect(int(r.x()*scale),int(r.y()*scale),int(r.width()*scale),int(r.height()*scale)));};
    const auto hover=[&](const QPoint& at){QMouseEvent event(QEvent::MouseMove,at,view->mapToGlobal(at),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(view,&event);};
    const auto leave=[&]{QEvent event(QEvent::Leave);QApplication::sendEvent(view,&event);};
    leave();const QImage rest=shot();
    // Bounded wait for every fade to end and the list to return to its resting look.
    const auto settles=[&]{QElapsedTimer time;time.start();while(shot()!=rest){if(time.elapsed()>3000)return false;QTest::qWait(20);}return true;};
    const QRect bottom=row("bottom"),middle=row("middle"),selected=row(p.active.c_str());
    REQUIRE(p.active!="bottom"&&p.active!="middle");
    hover({30,bottom.center().y()});const QImage lit=shot();
    REQUIRE(part(lit,bottom)!=part(rest,bottom)&&part(lit,middle)==part(rest,middle)&&part(lit,selected)==part(rest,selected));
    // Away from the pointer's light and from any text, the top of the capsule is brighter than its bottom.
    const double scale=lit.devicePixelRatio();const auto gray=[&](int y){return qGray(lit.pixel(int((view->width()-16)*scale),int(y*scale)));};
    REQUIRE(gray(bottom.top()+5)>gray(bottom.bottom()-5));
    REQUIRE(gray(bottom.top()+5)>qGray(rest.pixel(int((view->width()-16)*scale),int((bottom.top()+5)*scale))));
    // The band reaches both sides of the list, with lines above and below and none at its ends.
    const auto at=[&](const QImage& image,int x,int y){return qGray(image.pixel(int(x*scale),int(y*scale)));};
    for(int x:{0,view->width()-1})REQUIRE(at(lit,x,bottom.center().y())>at(rest,x,bottom.center().y()));
    REQUIRE(std::abs(at(lit,view->width()-1,bottom.center().y())-at(lit,view->width()-6,bottom.center().y()))<=2);
    REQUIRE(at(lit,view->width()-16,bottom.top())>gray(bottom.top()+2));
    REQUIRE(at(lit,view->width()-16,bottom.bottom())>gray(bottom.bottom()-2));
    // The row left behind is still lit just after the pointer reaches the next one, then fades away.
    QElapsedTimer left;left.start();hover({30,middle.center().y()});const QImage moved=shot();
    REQUIRE(part(moved,bottom)!=part(rest,bottom)&&part(moved,middle)!=part(rest,middle));
    QTest::qWait(150);const QImage halfway=shot();
    REQUIRE(at(halfway,view->width()-16,bottom.top())<at(moved,view->width()-16,bottom.top()));
    REQUIRE(at(halfway,view->width()-16,bottom.top())>at(rest,view->width()-16,bottom.top()));
    QElapsedTimer waiting;waiting.start();while(part(shot(),bottom)!=part(rest,bottom)&&waiting.elapsed()<3000)QTest::qWait(20);
    REQUIRE(part(shot(),bottom)==part(rest,bottom)&&left.elapsed()>=280&&part(shot(),middle)!=part(rest,middle));
    leave();REQUIRE(shot()!=rest&&settles());
    // A quick sweep over the list: every row it crossed is fading at the same time.
    for(const QRect& crossed:{bottom,middle,selected}){hover({30,crossed.center().y()});shot();}
    leave();const QImage trail=shot();
    for(const QRect& crossed:{bottom,middle})REQUIRE(part(trail,crossed)!=part(rest,crossed));
    REQUIRE(settles());
    const auto sheen=[&](const QImage& image){return at(image,view->width()-16,selected.top()+5);};
    hover({30,selected.center().y()});const int starting=sheen(view->grab().toImage());
    QElapsedTimer waited;waited.start();QImage faded=shot();
    // Bounded wait for the fade: two equal frames a little apart mean it has ended.
    for(QImage previous;waited.elapsed()<3000&&(faded!=previous||sheen(faded)==sheen(rest));){previous=faded;QTest::qWait(80);faded=shot();}
    REQUIRE(starting<sheen(faded)&&sheen(faded)>sheen(rest));
    REQUIRE(part(faded,bottom)==part(rest,bottom)&&part(faded,middle)==part(rest,middle));
    // Moving inside the row does not start the fade again.
    hover({90,selected.center().y()});REQUIRE(sheen(shot())==sheen(faded));
    leave();REQUIRE(settles());
    // A drag clears the hover and its trail at once, leaving the list to its drop cues.
    hover({30,bottom.center().y()});hover({30,middle.center().y()});
    auto* layerTree=dynamic_cast<ui::LayerTree*>(tree);REQUIRE(layerTree);layerTree->clearHover();REQUIRE(shot()==rest);
    REQUIRE(p.document==original&&p.history.undoCount()==0);
}
// The size beside the pointer and in the status bar while a shape, a line or a Marquee is dragged out; gone once the drag ends.
void drag_size_label(){
    MainWindow w(true);auto& p=w.addProject(fixture());auto* status=w.findChild<QLabel*>("statusSelection");REQUIRE(status);
    const auto shows=[&](const char* text,Point corner){const auto& size=p.canvas->dragSize();return size&&size->text==text&&size->corner==corner;};
    const auto statusText=[&]{return status->isHidden()?QString():status->text();};
    shapeTool(w);down(p,{10,12});REQUIRE(!p.canvas->dragSize());
    move(p,{40,32});REQUIRE(shows("30 × 20 px",{40,32})&&statusText()==QString::fromUtf8("Shape 30 × 20 px"));
    move(p,{-20,-8});REQUIRE(shows("30 × 20 px",{-20,-8}));
    REQUIRE(p.history.undoCount()==0);
    up(p,{-20,-8});REQUIRE(!p.canvas->dragSize()&&statusText().isEmpty()&&p.history.undoCount()==1);
    // The bar's kind also restyles the selected shape, so count from after the choice.
    kind(w)->choose(2);auto count=p.history.undoCount();down(p,{10,12});move(p,{40,52});REQUIRE(shows("50 px",{40,52})&&statusText()==QString::fromUtf8("Line 50 px"));
    p.canvas->pointerCancel();REQUIRE(!p.canvas->dragSize()&&statusText().isEmpty()&&p.history.undoCount()==count);
    kind(w)->choose(0);count=p.history.undoCount();down(p,{10,12});move(p,{40,32});REQUIRE(p.canvas->dragSize());
    command(w,"tool.marquee")->trigger();REQUIRE(!p.canvas->dragSize()&&statusText().isEmpty()&&p.history.undoCount()==count);
    down(p,{70,62});move(p,{30,22});REQUIRE(shows("40 × 40 px",{30,22})&&statusText()==QString::fromUtf8("Selection 40 × 40 px"));
    up(p,{30,22});REQUIRE(!p.canvas->dragSize()&&statusText()==QString::fromUtf8("Selection 40 × 40 px")&&p.history.undoCount()==count+1);
    down(p,{20,20});move(p,{30,30});REQUIRE(p.canvas->dragSize());p.canvas->pointerCancel();REQUIRE(!p.canvas->dragSize());
    // From the center, every corner is equally far from the press: the label still follows the dragged one.
    shapeTool(w);
    for(int shape:{0,2}){
        kind(w)->choose(shape);down(p,{40,40});
        for(const Point at:{Point{60,55},Point{60,25},Point{20,55},Point{20,25}}){move(p,at,Qt::AltModifier);REQUIRE(shows(shape==2?"50 px":"40 × 30 px",at));}
        p.canvas->pointerCancel();
    }
}
std::vector<uint8_t> shown(EditorProject& p,double units=1){const auto view=p.canvas->viewportProvider(0,0,p.document->width,p.document->height,units);REQUIRE(view.raster);return view.raster->rgba();}
Pixel shownAt(EditorProject& p,int x,int y){const auto view=p.canvas->viewportProvider(0,0,p.document->width,p.document->height,1);REQUIRE(view.raster);return view.raster->pixel(x,y);}
Document previewFixture(){
    Document d;d.id="shape-preview";d.width=100;d.height=80;
    const auto add=[&](const char* id,Transform placed,Pixel color){Layer l;l.id=id;l.name=id;l.transform=placed;l.raster=Raster::filled(int(placed.width),int(placed.height),color);d.layers.push_back(l);};
    add("bottom",{20,20,30,30},{200,0,0,255});
    add("middle",{0,0,100,40},{0,0,200,255});
    add("top",{0,0,30,80},{0,200,0,255});
    return d;
}
void previewMatchesCommit(const Document& d,const std::string& active,Point from={5,5},Point to={90,70},bool visible=true){
    MainWindow w(true);auto& p=w.addProject(d);p.active=active;p.selected={active};shapeTool(w);
    const auto before=shown(p);
    down(p,from);move(p,to);
    const auto during=shown(p);
    REQUIRE((during!=before)==visible);
    REQUIRE(*p.document==d&&p.history.undoCount()==0);
    up(p,to);
    REQUIRE(p.history.undoCount()==1);
    REQUIRE(shown(p)==during);
}
void shape_preview_under_upper_layers(){previewMatchesCommit(previewFixture(),"bottom");previewMatchesCommit(previewFixture(),"middle");previewMatchesCommit(previewFixture(),"top");}
void shape_preview_clipping_stack(){
    auto d=previewFixture();d.layers[1].maskSourceId="bottom";d.layers[2].maskSourceId="bottom";
    previewMatchesCommit(d,"middle");
    previewMatchesCommit(d,"top");
    MainWindow w(true);auto& p=w.addProject(d);p.active="top";p.selected={p.active};shapeTool(w);
    REQUIRE(shownAt(p,80,60).a==0);
    down(p,{5,5});move(p,{90,70});
    REQUIRE(shownAt(p,80,60).a==255);
    p.canvas->pointerCancel();
}
void shape_preview_hidden_active_layer(){
    auto d=previewFixture();d.layers[1].visible=false;
    previewMatchesCommit(d,"middle");
    d.layers[1].visible=true;d.layers[2].visible=false;
    previewMatchesCommit(d,"top");
}
void shape_preview_folder(){
    auto d=previewFixture();d.layers[0].raster.reset();d.layers[0].group=true;d.layers[1].parentId="bottom";
    previewMatchesCommit(d,"bottom");
    previewMatchesCommit(d,"middle");
    d.layers[0].visible=false;
    previewMatchesCommit(d,"bottom",{5,5},{90,70},false);
}
void shape_preview_line_and_stroke(){
    MainWindow w(true);auto& p=w.addProject(previewFixture());p.active="bottom";p.selected={p.active};shapeTool(w);
    w.findChild<QCheckBox*>("shapeStroke")->setChecked(true);w.findChild<QDoubleSpinBox*>("shapeStrokeWidth")->setValue(3);
    for(const int choice:{0,1,2}){
        kind(w)->choose(choice);p.active="bottom";p.selected={p.active};
        down(p,{80,70});move(p,{8,6});
        const auto full=shown(p),reduced=shown(p,7);
        up(p,{8,6});
        REQUIRE(shown(p)==full&&shown(p,7)==reduced);
    }
}
void shape_preview_reduced_raster(){
    Document d;d.id="shape-preview-large";d.width=400;d.height=320;Layer l;l.id="base";l.name="base";l.transform={0,0,400,320};l.raster=Raster::filled(400,320,{200,200,200,255});d.layers={l};
    MainWindow w(true);auto& p=w.addProject(d);shapeTool(w);p.canvas->zoom=.25;
    down(p,{40,40});move(p,{360,280});
    const auto during=shown(p,4);
    REQUIRE(p.shapePreview&&p.shapePreview->layers.back().raster->width==80&&p.shapePreview->layers.back().raster->height==60);
    up(p,{360,280});
    const auto after=shown(p,4);
    REQUIRE(during.size()==after.size());
    size_t different=0;for(size_t i=0;i<after.size();++i)different+=std::abs(int(during[i])-int(after[i]))>40;
    REQUIRE(different<after.size()/50);
    REQUIRE(added(p).raster->width==320&&added(p).raster->height==240);
}
void shape_preview_reduce_noise(){
    Document d;d.id="shape-preview-noise";d.width=200;d.height=160;Layer base;base.id="base";base.name="base";base.transform={0,0,200,160};
    std::vector<uint8_t> rgba(200*160*4);unsigned seed=7;
    for(size_t i=0;i<rgba.size();i+=4){seed=seed*1103515245+12345;const auto value=uint8_t(100+(seed>>16)%60);rgba[i]=rgba[i+1]=rgba[i+2]=value;rgba[i+3]=255;}
    base.raster=Raster::fromRgba(200,160,rgba.data(),800);
    Layer noiseLayer;noiseLayer.id="noise";noiseLayer.name="Reduce Noise";noiseLayer.transform=base.transform;noiseLayer.adjustmentJson=effects::defaultAdjustmentJson("Reduce Noise");
    d.layers={base,noiseLayer};
    noise::compute(d,{});
    MainWindow w(true);auto& p=w.addProject(d);p.active="base";p.selected={p.active};shapeTool(w);kind(w)->choose(1);
    const auto before=shown(p);
    down(p,{20,20});move(p,{120,100});
    const auto during=shown(p);
    const auto pixel=[](const std::vector<uint8_t>& image,int x,int y){return std::array<uint8_t,4>{image[size_t(y*200+x)*4],image[size_t(y*200+x)*4+1],image[size_t(y*200+x)*4+2],image[size_t(y*200+x)*4+3]};};
    for(int y=0;y<160;++y)for(int x=0;x<200;++x)if(x<20||x>=120||y<20||y>=100)REQUIRE(pixel(during,x,y)==pixel(before,x,y));
    REQUIRE(pixel(during,23,23)==pixel(before,23,23));
    REQUIRE(pixel(during,70,60)!=pixel(before,70,60));
    REQUIRE(p.shapePreview&&p.shapePreview->layers.size()==3);
    std::promise<ui::ViewportCompositeJob::Result> done;auto finished=done.get_future();
    ui::ViewportCompositeJob job([&](ui::ViewportCompositeJob::Result result){done.set_value(std::move(result));},nullptr);
    ui::ViewportCompositeJob::Request request;request.owner=&p;request.document=*p.shapePreview;request.width=200;request.height=160;request.noiseDraft=p.shapePreview->layers[1].id;
    job.submit(std::move(request));
    REQUIRE(QTest::qWaitFor([&]{return finished.wait_for(std::chrono::seconds(0))==std::future_status::ready;},5000));
    const auto result=finished.get();
    REQUIRE(result.view.raster&&result.view.raster->rgba()==during);
    p.canvas->pointerCancel();
    REQUIRE(shown(p)==before);
}
void shape_preview_adjustment_above(){
    auto d=previewFixture();Layer blur;blur.id="blur";blur.name="Gaussian Blur";blur.transform={0,0,100,80};blur.adjustmentJson=effects::defaultAdjustmentJson("Gaussian Blur");d.layers.push_back(blur);
    previewMatchesCommit(d,"bottom");
}
void shape_preview_project_switch(){
    const auto d=previewFixture();auto other=previewFixture();other.id="shape-preview-other";
    MainWindow w(true);auto& p=w.addProject(d,"First");p.active="bottom";p.selected={p.active};shapeTool(w);
    const auto before=shown(p);
    down(p,{5,5});move(p,{90,70});REQUIRE(p.shapePreview&&shown(p)!=before);
    auto& q=w.addProject(other,"Second",false);
    REQUIRE(!p.shapePreview&&!q.shapePreview);
    REQUIRE(shown(p)==before&&*p.document==d&&p.history.undoCount()==0);
}
void shape_preview_cancel(){
    const auto d=previewFixture();MainWindow w(true);auto& p=w.addProject(d);p.active="bottom";p.selected={p.active};shapeTool(w);
    const auto before=shown(p);
    down(p,{5,5});move(p,{90,70});REQUIRE(shown(p)!=before);
    p.canvas->pointerCancel();
    REQUIRE(shown(p)==before&&*p.document==d&&p.history.undoCount()==0);
    down(p,{5,5});move(p,{90,70});REQUIRE(shown(p)!=before);
    kind(w)->choose(1);
    REQUIRE(shown(p)==before&&*p.document==d&&p.history.undoCount()==0);
}
void command_pills_are_clickable(){
    MainWindow w(true);auto& p=w.addProject(fixture());
    const auto tool=[&](const char* id){command(w,id)->trigger();QApplication::processEvents();};
    const auto pill=[&](const char* name){auto* button=w.findChild<QPushButton*>(name);REQUIRE(button&&button->isEnabled());return button;};
    const auto layers=p.document->layers.size();
    tool("tool.type");p.canvas->pointerDown({20,20},{});p.canvas->pointerUp({20,20},{});pill("textCancelButton")->click();
    REQUIRE(p.document->layers.size()==layers&&p.history.undoCount()==0);
    p.canvas->pointerDown({20,20},{});p.canvas->pointerUp({20,20},{});pill("textDoneButton")->click();
    REQUIRE(p.document->layers.size()==layers+1&&p.history.undoName()=="New Text Layer");
    p.active="top";p.selected={p.active};tool("tool.gradient");draw(p,{1,1},{7,7});pill("gradientCancelButton")->click();
    REQUIRE(p.history.undoCount()==1);
    draw(p,{1,1},{7,7});pill("gradientApplyButton")->click();
    REQUIRE(p.history.undoCount()==2);
    tool("tool.shape");draw(p);pill("shapeRestyleButton");
}
ui::ColorWell* fillWell(MainWindow& w){auto* well=dynamic_cast<ui::ColorWell*>(w.findChild<QAbstractButton*>("shapeFillColor"));REQUIRE(well&&well->isEnabled());return well;}
std::string fillWellHex(MainWindow& w){return fillWell(w)->color().name().mid(1).toUpper().toStdString();}
std::string pickFill(MainWindow& w,const char* hex,bool accept=true){
    std::string initial;
    QTimer::singleShot(0,&w,[&]{if(auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){initial=dialog->currentColor().name().mid(1).toUpper().toStdString();dialog->setCurrentColor(QColor(QString("#")+hex));if(accept)dialog->accept();else dialog->reject();}});
    fillWell(w)->click();QApplication::processEvents();REQUIRE(!initial.empty());return initial;
}
void acceptPalette(MainWindow& w,const char* id,const char* hex=nullptr){
    labeledCommand(w,id,QString(id)=="palette.background"?"Background":"Foreground")->trigger();QApplication::processEvents();
    auto* picker=palettePicker(w);
    if(hex)picker->sample(*effects_tools::PaletteColor::fromHex(hex));
    picker->accept();QApplication::processEvents();
}
std::string fillHex(const Layer& layer){const auto style=editing::decodeShapeStyle(layer.shapeJson);return QColor::fromRgbF(style.red,style.green,style.blue).name().mid(1).toUpper().toStdString();}
void select(MainWindow& w,EditorProject& p,const std::string& id){p.active=id;p.selected={id};shapeTool(w);}
void next_fill_carries_to_new_shapes(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{2,10},{22,30});
    const auto first=p.active;const auto base=p.history.undoCount();
    REQUIRE(pickFill(w,"0000FF")=="000000");
    REQUIRE(fillHex(layerById(p,first))=="0000FF"&&p.history.undoCount()==base+1&&p.history.undoName()=="Shape Style");
    REQUIRE(fillWellHex(w)=="0000FF");
    REQUIRE(paletteHex(w,"palette.foreground")=="000000"&&paletteHex(w,"palette.background")=="FFFFFF");
    struct Case {int kind;Point from,to,inside;};
    const Case cases[]{{0,{30,10},{50,30},{40,20}},{1,{55,10},{75,30},{65,20}},{2,{30,40},{90,70},{60,55}}};
    const Pixel blue{0,0,255,255};
    for(const auto& c:cases){
        select(w,p,"top");kind(w)->choose(c.kind);
        const auto count=p.history.undoCount();
        down(p,c.from);move(p,c.to);
        REQUIRE(shownAt(p,int(c.inside.x),int(c.inside.y))==blue);
        const auto during=shown(p);
        up(p,c.to);
        REQUIRE(shown(p)==during&&p.history.undoCount()==count+1);
        REQUIRE(int(editing::decodeShapeStyle(added(p).shapeJson).kind)==c.kind&&fillHex(added(p))=="0000FF"&&fillWellHex(w)=="0000FF");
    }
    QTemporaryDir folder;REQUIRE(folder.isValid());const auto file=folder.filePath("shapes.png");
    exportDocumentAtomic(*p.document,file.toStdWString());
    const QImage exported(file);REQUIRE(exported.size()==QSize(100,80));
    REQUIRE(exported.pixelColor(12,20).name()=="#0000ff");
    for(const auto& c:cases)REQUIRE(exported.pixelColor(int(c.inside.x),int(c.inside.y))==QColor(0,0,255));
}
void next_fill_cleared_by_foreground(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});
    pickFill(w,"0000FF");auto unchanged=*p.document;
    command(w,"palette.swap")->trigger();REQUIRE(fillWellHex(w)=="FFFFFF"&&*p.document==unchanged);
    command(w,"palette.swap")->trigger();REQUIRE(fillWellHex(w)=="000000"&&*p.document==unchanged);
    command(w,"palette.swap")->trigger();pickFill(w,"FF0000");REQUIRE(fillWellHex(w)=="FF0000");unchanged=*p.document;
    command(w,"palette.defaults")->trigger();REQUIRE(fillWellHex(w)=="000000"&&*p.document==unchanged);
    acceptPalette(w,"palette.foreground","0AC81E");REQUIRE(fillWellHex(w)=="0AC81E"&&*p.document==unchanged);
    pickFill(w,"00FF00");unchanged=*p.document;
    acceptPalette(w,"palette.foreground");REQUIRE(fillWellHex(w)=="00FF00");
    acceptPalette(w,"palette.background","FF00FF");REQUIRE(fillWellHex(w)=="00FF00"&&*p.document==unchanged);
    acceptPalette(w,"palette.foreground","123456");REQUIRE(fillWellHex(w)=="123456"&&*p.document==unchanged);
    const auto first=p.active;const auto count=p.history.undoCount();draw(p,{40,40},{60,60});
    REQUIRE(fillHex(added(p))=="123456"&&fillHex(layerById(p,first))=="00FF00"&&p.history.undoCount()==count+1);
}
void next_fill_ignores_selected_shape(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});const auto first=p.active;
    acceptPalette(w,"palette.foreground","FF0000");REQUIRE(fillWellHex(w)=="FF0000"&&fillHex(added(p))=="000000");
    draw(p,{40,10},{60,30});REQUIRE(fillHex(added(p))=="FF0000");
    select(w,p,first);REQUIRE(fillWellHex(w)=="FF0000");
    command(w,"tool.move")->trigger();REQUIRE(fillWellHex(w)=="FF0000");
    shapeTool(w);draw(p,{10,40},{30,60});
    REQUIRE(fillHex(added(p))=="FF0000"&&fillHex(layerById(p,first))=="000000");
}
void next_fill_undo_redo(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});const auto before=added(p);
    pickFill(w,"0000FF");const auto painted=added(p);REQUIRE(painted!=before);
    command(w,"edit.undo")->trigger();REQUIRE(added(p)==before&&fillWellHex(w)=="0000FF");
    command(w,"edit.redo")->trigger();REQUIRE(added(p)==painted&&fillWellHex(w)=="0000FF");
    command(w,"edit.undo")->trigger();draw(p,{40,40},{60,60});
    REQUIRE(fillHex(added(p))=="0000FF"&&layerById(p,before.id)==before);
}
void next_fill_cancel(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});
    for(const char* expected:{"000000","0000FF"}){
        const auto before=*p.document;const auto count=p.history.undoCount();
        REQUIRE(pickFill(w,"FF0000",false)==expected);
        REQUIRE(*p.document==before&&p.history.undoCount()==count&&fillWellHex(w)==expected);
        REQUIRE(paletteHex(w,"palette.foreground")=="000000"&&paletteHex(w,"palette.background")=="FFFFFF");
        pickFill(w,"0000FF");
    }
}
void next_fill_without_selection(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});const auto first=p.active;
    pickFill(w,"0000FF");select(w,p,"top");REQUIRE(fillWellHex(w)=="0000FF");
    const auto before=*p.document;const auto count=p.history.undoCount();
    REQUIRE(pickFill(w,"000000")=="0000FF");
    REQUIRE(fillWellHex(w)=="000000"&&*p.document==before&&p.history.undoCount()==count);
    draw(p,{40,40},{60,60});REQUIRE(fillHex(added(p))=="000000"&&fillHex(layerById(p,first))=="0000FF");
    select(w,p,"top");pickFill(w,"00FF00");
    REQUIRE(paletteHex(w,"palette.foreground")=="00FF00"&&fillWellHex(w)=="00FF00");
}
void next_fill_follows_eyedropper(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{20,20},{40,40});
    pickFill(w,"0000FF");const auto before=*p.document;const auto shape=p.active;
    command(w,"tool.eyedropper")->trigger();
    down(p,{4,4});REQUIRE(fillWellHex(w)=="323C46");up(p,{4,4});
    REQUIRE(fillWellHex(w)=="323C46"&&*p.document==before&&p.active==shape);
    shapeTool(w);draw(p,{50,50},{70,70});REQUIRE(fillHex(added(p))=="323C46");
}
void next_fill_per_project(){
    MainWindow w(true);auto& a=w.addProject(fixture(),"A");shapeTool(w);draw(a,{10,10},{30,30});pickFill(w,"0000FF");
    auto other=fixture();other.id="other";auto& b=w.addProject(other,"B");shapeTool(w);
    REQUIRE(fillWellHex(w)=="000000");draw(b,{10,10},{30,30});REQUIRE(fillHex(added(b))=="000000");
    pickFill(w,"FF0000");
    auto* tabs=w.findChild<QTabWidget*>();REQUIRE(tabs);
    const int second=tabs->currentIndex();
    tabs->setCurrentIndex(second-1);QApplication::processEvents();
    REQUIRE(fillWellHex(w)=="0000FF");draw(a,{40,40},{60,60});REQUIRE(fillHex(added(a))=="0000FF");
    tabs->setCurrentIndex(second);QApplication::processEvents();
    REQUIRE(fillWellHex(w)=="FF0000");draw(b,{40,40},{60,60});REQUIRE(fillHex(added(b))=="FF0000");
}
void next_fill_restyle(){
    MainWindow w(true);auto& p=w.addProject(fixture());shapeTool(w);draw(p,{10,10},{30,30});const auto first=p.active;
    draw(p,{40,10},{60,30});pickFill(w,"0000FF");
    select(w,p,first);REQUIRE(fillHex(added(p))=="000000");
    auto* restyle=w.findChild<QPushButton*>("shapeRestyleButton");REQUIRE(restyle&&restyle->isEnabled());
    const auto count=p.history.undoCount();restyle->click();
    REQUIRE(p.active==first&&fillHex(added(p))=="0000FF"&&p.history.undoCount()==count+1);
    command(w,"palette.swap")->trigger();restyle->click();
    REQUIRE(fillHex(added(p))=="FFFFFF"&&p.history.undoCount()==count+2);
}
void next_fill_refused_by_locked_shape(){
    MainWindow w(true);auto& p=w.addProject(fixture());w.resize(1600,900);w.show();shapeTool(w);draw(p,{10,10},{30,30});const auto first=p.active;
    command(w,"filter.gaussian")->trigger();QApplication::processEvents();
    QDialog* panel=nullptr;for(auto* d:w.findChildren<QDialog*>())if(d->isVisible())panel=d;
    REQUIRE(panel&&p.active==first);
    const auto before=*p.document;const auto count=p.history.undoCount();bool opened=false;
    QTimer::singleShot(0,&w,[&]{if(auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())){opened=true;dialog->setCurrentColor(QColor("#0000FF"));dialog->accept();}});
    fillWell(w)->click();QApplication::processEvents();
    REQUIRE(!opened&&*p.document==before&&p.history.undoCount()==count&&fillWellHex(w)=="000000");
    panel->reject();QApplication::processEvents();
    select(w,p,"top");REQUIRE(fillWellHex(w)=="000000");draw(p,{40,40},{60,60});REQUIRE(fillHex(added(p))=="000000");
}
int main(int argc,char**argv){QApplication app(argc,argv);std::map<std::string,void(*)()>tests{{"shape_preview_under_upper_layers",shape_preview_under_upper_layers},{"shape_preview_clipping_stack",shape_preview_clipping_stack},{"shape_preview_hidden_active_layer",shape_preview_hidden_active_layer},{"command_pills_are_clickable",command_pills_are_clickable},{"shape_preview_folder",shape_preview_folder},{"shape_insert_nested_folder",shape_insert_nested_folder},{"shape_insert_empty_folder",shape_insert_empty_folder},{"shape_preview_line_and_stroke",shape_preview_line_and_stroke},{"shape_preview_reduced_raster",shape_preview_reduced_raster},{"shape_preview_cancel",shape_preview_cancel},{"shape_preview_reduce_noise",shape_preview_reduce_noise},{"shape_preview_adjustment_above",shape_preview_adjustment_above},{"shape_preview_project_switch",shape_preview_project_switch},{"drag_size_label",drag_size_label},{"scrub_drag_is_one_undo_step",scrub_drag_is_one_undo_step},{"scrub_escape_and_click",scrub_escape_and_click},{"scrub_zoom_title",scrub_zoom_title},{"scrub_double_click_reset",scrub_double_click_reset},{"tool_bars_show_their_own_controls",tool_bars_show_their_own_controls},{"filter_sliders_use_option_slider",filter_sliders_use_option_slider},{"filter_lists_use_glass_dropdown",filter_lists_use_glass_dropdown},{"lens_effects_panel_fits_its_rows",lens_effects_panel_fits_its_rows},{"layer_blend_list_is_glass",layer_blend_list_is_glass},{"layer_effect_lists_are_glass",layer_effect_lists_are_glass},{"options_lists_are_rounded_glass",options_lists_are_rounded_glass},{"layer_footer_menus_are_rounded_glass",layer_footer_menus_are_rounded_glass},{"layer_footer_menu_buttons_follow_editability",layer_footer_menu_buttons_follow_editability},{"layer_footer_menus_match_menu_commands",layer_footer_menus_match_menu_commands},{"layer_footer_menus_open_upward",layer_footer_menus_open_upward},{"menu_bar_menus_are_rounded_glass",menu_bar_menus_are_rounded_glass},{"glass_darkens_bright_backdrops",glass_darkens_bright_backdrops},{"tooltips_are_glass",tooltips_are_glass},{"layer_row_hover_is_glass",layer_row_hover_is_glass},{"fill_well_opens_color_dialog",fill_well_opens_color_dialog},{"shape_controls_edit_selected_layer",shape_controls_edit_selected_layer},{"shape_style_loads_from_selected_layer",shape_style_loads_from_selected_layer},{"shape_stroke_draw",shape_stroke_draw},{"shape_line_controls",shape_line_controls},{"shape_insert_sibling",shape_insert_sibling},{"shape_insert_folder",shape_insert_folder},{"shape_insert_nested_child",shape_insert_nested_child},{"shape_fractional_anchor",shape_fractional_anchor},{"shape_center_square",shape_center_square},{"shape_kind_change_cancels",shape_kind_change_cancels},{"shape_radius_limit",shape_radius_limit},{"shape_joins_clipping_stack_only_inside_it",shape_joins_clipping_stack_only_inside_it},{"shape_radius_frozen",shape_radius_frozen},{"shape_draft_immutable",shape_draft_immutable},{"shape_click_noop",shape_click_noop},{"shape_history_selection",shape_history_selection},{"shape_undo_resyncs_bar",shape_undo_resyncs_bar},{"shape_width_steps_coalesce",shape_width_steps_coalesce},{"shape_smoothing_draft",shape_smoothing_draft},{"shape_smoothing_history",shape_smoothing_history},{"shape_bar_limits_selected_shape",shape_bar_limits_selected_shape},{"shape_background_fill_selected",shape_background_fill_selected},{"shape_background_fill_ellipse_and_line",shape_background_fill_ellipse_and_line},{"shape_background_fill_cancel",shape_background_fill_cancel},{"shape_background_fill_same_color",shape_background_fill_same_color},{"shape_background_fill_other_tool",shape_background_fill_other_tool},{"shape_background_fill_pixel_layer",shape_background_fill_pixel_layer},{"shape_background_fill_draft",shape_background_fill_draft},{"next_fill_carries_to_new_shapes",next_fill_carries_to_new_shapes},{"next_fill_cleared_by_foreground",next_fill_cleared_by_foreground},{"next_fill_ignores_selected_shape",next_fill_ignores_selected_shape},{"next_fill_undo_redo",next_fill_undo_redo},{"next_fill_cancel",next_fill_cancel},{"next_fill_without_selection",next_fill_without_selection},{"next_fill_follows_eyedropper",next_fill_follows_eyedropper},{"next_fill_per_project",next_fill_per_project},{"next_fill_restyle",next_fill_restyle},{"next_fill_refused_by_locked_shape",next_fill_refused_by_locked_shape}};int failed=0,passed=0;for(const auto&[name,test]:tests){if(argc>1&&argv[1]!=name)continue;try{test();++passed;std::cout<<"PASS "<<name<<'\n';}catch(const std::exception&e){++failed;std::cout<<"FAIL "<<name<<": "<<e.what()<<'\n';}}if(argc>1&&!tests.contains(argv[1]))return 2;std::cout<<"RESULT passed="<<passed<<" failed="<<failed<<'\n';return failed?1:0;}
