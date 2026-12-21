#include "MainWindow.h"
#include "NumberScrub.h"
#include "GlassDialog.h"
#include "CropViewport.h"
#include "LayerPanelTokens.h"
#include "PropertyControls.h"
#include "ToolbarControls.h"
#include "LayerPanelWidgets.h"
#include "SegmentedControl.h"
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QMenuBar>
#include <QToolBar>
#include <QWidgetAction>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QLabel>
#include <QLocale>
#include <QSizePolicy>
#include <QStatusBar>
#include <QPushButton>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
using compositor::ui::setToolbarControlVisible;
constexpr double maxCropSide=30000.;
QString cropDimensionsText(compositor::editing::Rect crop){
    const QLocale locale(QLocale::French,QLocale::France);
    return QString("%1 × %2 px").arg(locale.toString(int(crop.width)),locale.toString(int(crop.height)));
}
std::optional<double> parseCropRatio(const QString& value,QString* normalized=nullptr){
    const auto parts=value.split(QLatin1Char(':'),Qt::KeepEmptyParts);if(parts.size()!=2)return {};
    auto widthText=parts[0].trimmed().replace(QLatin1Char(','),QLatin1Char('.'));
    auto heightText=parts[1].trimmed().replace(QLatin1Char(','),QLatin1Char('.'));
    bool widthOk=false,heightOk=false;const double width=widthText.toDouble(&widthOk),height=heightText.toDouble(&heightOk);
    if(!widthOk||!heightOk||!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)return {};
    const double ratio=width/height;if(!std::isfinite(ratio)||ratio<1./maxCropSide||ratio>maxCropSide)return {};
    if(normalized)*normalized=widthText+QLatin1Char(':')+heightText;
    return ratio;
}
bool customCropRatioChoice(const QString& value){
    static const QStringList presets{"Free","Canvas","1:1","4:3","3:4","16:9","9:16","2.39:1"};
    return !presets.contains(value)&&parseCropRatio(value).has_value();
}
std::optional<QString> customCropRatioDialog(QWidget* parent,const QString& initial){
    QDialog dialog(parent);dialog.setWindowTitle("Custom ratio");QFormLayout form(&dialog);
    QLineEdit input(initial);input.setObjectName("customCropRatioInput");input.setAccessibleName("Width:height");input.setPlaceholderText("4:5");form.addRow("Width:height",&input);
    QLabel example("Width:height, such as 4:5 or 3:2");example.setWordWrap(true);form.addRow(&example);
    QLabel invalid("Enter a positive ratio within the document size limits.");invalid.setObjectName("customCropRatioValidation");invalid.setWordWrap(true);form.addRow(&invalid);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);buttons.button(QDialogButtonBox::Ok)->setText("Apply");form.addRow(&buttons);
    auto update=[&]{QString normalized;const bool valid=parseCropRatio(input.text(),&normalized).has_value();buttons.button(QDialogButtonBox::Ok)->setEnabled(valid);invalid.setVisible(!valid);};
    QObject::connect(&input,&QLineEdit::textChanged,&dialog,update);
    QObject::connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);QObject::connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    update();input.selectAll();if(dialog.exec()!=QDialog::Accepted)return {};
    QString normalized;if(!parseCropRatio(input.text(),&normalized))return {};return normalized;
}
}

namespace compositor {
void MainWindow::documentSizeDialog(bool imageSize){
    auto*p=current();if(!p||!p->document)return;const auto original=*p->document;
    QDialog dialog(this);dialog.setObjectName(imageSize?"imageSizeDialog":"canvasSizeDialog");dialog.setWindowTitle(imageSize?"Image Size":"Canvas Size");
    editing::CanvasSizeDraft draft(original.width,original.height,original.resolution);
    // The settings sit in one glass card. The widgets below live on the stack and are destroyed before the card, which the dialog owns.
    auto*root=new QVBoxLayout(&dialog);root->setContentsMargins(18,16,18,16);root->setSpacing(14);
    auto*card=new QFrame(&dialog);card->setProperty("glassCard",true);card->setMinimumWidth(340);root->addWidget(card);
    QFormLayout form(card);form.setContentsMargins(16,16,16,16);form.setHorizontalSpacing(12);form.setVerticalSpacing(12);form.setLabelAlignment(Qt::AlignLeft|Qt::AlignVCenter);
    const auto row=[&](const char* text,QWidget* field){auto*label=ui::makeCaption(text);label->setBuddy(field);form.addRow(label,field);return label;};
    const auto choice=[](ui::CapsuleDropdown& box,const char* name,const char* accessibleName,const QStringList& items,int current){box.useGlassPopup();box.setObjectName(name);box.setAccessibleName(accessibleName);box.addItems(items);box.setCurrentIndex(current);};
    // A compact number field, wide enough for -30000.000; dragging its name changes the value by one per pixel.
    const auto number=[&](QDoubleSpinBox& spin,const char* text,const char* name,int decimals,double minimum,double maximum,double value,const char* unit=nullptr){
        ui::styleAsNumberField(&spin);spin.setFixedWidth(ui::layer_panel::sizeFieldWidth);spin.setObjectName(name);spin.setDecimals(decimals);spin.setRange(minimum,maximum);spin.setValue(value);
        auto*line=new QHBoxLayout;line->setSpacing(6);line->addWidget(&spin);if(unit)line->addWidget(ui::makeCaption(unit));line->addStretch();
        auto*label=ui::makeCaption(text);label->setBuddy(&spin);form.addRow(label,line);ui::attachScrub(label,&spin,{},1.);
    };
    ui::CapsuleDropdown units;choice(units,"documentSizeUnits","Units",{"Pixels","Percent","Inches","Centimeters"},0);row("Units",&units);
    QDoubleSpinBox width,height,resolution;number(width,"Width","documentSizeWidth",3,-30000,30000,original.width);number(height,"Height","documentSizeHeight",3,-30000,30000,original.height);width.setAccessibleName("Width");height.setAccessibleName("Height");
    QCheckBox relative("Relative"),locked("Lock aspect ratio");relative.setObjectName("canvasSizeRelative");locked.setObjectName("documentSizeLocked");locked.setChecked(imageSize);draft.locked=imageSize;if(!imageSize)form.addRow(QString(),&relative);form.addRow(QString(),&locked);
    ui::CapsuleDropdown anchor,sampling;choice(anchor,"canvasSizeAnchor","Anchor",{"Top left","Top","Top right","Left","Center","Right","Bottom left","Bottom","Bottom right"},4);choice(sampling,"imageSizeResampling","Resampling",{"Nearest","Smooth","High quality"},2);
    if(imageSize){number(resolution,"Resolution","imageSizeResolution",2,1,9600,original.resolution,"pixels/inch");resolution.setAccessibleName("Resolution (pixels/inch)");row("Resampling",&sampling);}else{resolution.setRange(1,9600);resolution.setValue(original.resolution);row("Anchor",&anchor);}
    QCheckBox extension("Fill canvas extension");extension.setObjectName("canvasSizeFill");ui::ColorWell fillColor;fillColor.setObjectName("canvasSizeFillColor");fillColor.setAccessibleName("Canvas extension color");fillColor.setToolTip("Canvas extension color");fillColor.setFixedSize(fillColor.sizeHint());QColor fill=Qt::white;fillColor.setColor(fill);
    if(!imageSize){auto*line=new QHBoxLayout;line->setSpacing(8);line->addWidget(&extension);line->addWidget(&fillColor);line->addStretch();form.addRow(QString(),line);}
    connect(&fillColor,&QAbstractButton::clicked,&dialog,[&]{auto color=QColorDialog::getColor(fill,&dialog,"Canvas extension color");if(color.isValid()){fill=color;fillColor.setColor(color);extension.setChecked(true);}});
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);root->addWidget(&buttons);
    ui::markDialogPill(buttons.button(QDialogButtonBox::Ok),true);ui::markDialogPill(buttons.button(QDialogButtonBox::Cancel));buttons.button(QDialogButtonBox::Ok)->setDefault(true);
    ui::makeGlassDialog(&dialog);
    auto sync=[&]{QSignalBlocker a(width),b(height);width.setValue(draft.displayed(true));height.setValue(draft.displayed(false));buttons.button(QDialogButtonBox::Ok)->setEnabled(draft.valid());};
    connect(&width,&QDoubleSpinBox::valueChanged,&dialog,[&](double v){draft.set(v,true);sync();});connect(&height,&QDoubleSpinBox::valueChanged,&dialog,[&](double v){draft.set(v,false);sync();});
    connect(&units,&QComboBox::currentIndexChanged,&dialog,[&](int i){draft.unit=editing::CanvasUnit(i);sync();});connect(&relative,&QCheckBox::toggled,&dialog,[&](bool v){draft.relative=v;sync();});connect(&locked,&QCheckBox::toggled,&dialog,[&](bool v){draft.locked=v;});connect(&resolution,&QDoubleSpinBox::valueChanged,&dialog,[&](double v){draft.resolution=v;sync();});
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if(dialog.exec()!=QDialog::Accepted)return;
    edit(imageSize?"Image Size":"Canvas Size",[&](Document&d){if(imageSize)d=editing::imageResize(d,{int(std::round(draft.width)),int(std::round(draft.height)),resolution.value(),Transform::Sampling(sampling.currentIndex())});else{editing::CanvasSizeOptions options{int(std::round(draft.width)),int(std::round(draft.height)),anchor.currentIndex()};if(extension.isChecked())options.fill=Pixel{uint8_t(fill.red()),uint8_t(fill.green()),uint8_t(fill.blue()),255};d=editing::canvasResize(d,options);}});canvas()->fit();
}
void MainWindow::setupDrawingActions(){
    auto*menu=menuBar()->addMenu("&Canvas");action(menu,"Canvas Size…",{},[this]{documentSizeDialog(false);});action(menu,"Image Size…",{},[this]{documentSizeDialog(true);});
    action(menu,"Flip Canvas Horizontally",{},[this]{edit("Flip Canvas Horizontal",[](Document&d){d=editing::flipCanvas(d,true);});});action(menu,"Flip Canvas Vertically",{},[this]{edit("Flip Canvas Vertical",[](Document&d){d=editing::flipCanvas(d,false);});});
    action(menu,"Crop Tool",{},[this]{selectTool(Tool::Crop);refresh(false);});auto*cropApply=action(menu,"Apply Crop",{},[this]{applyCrop();});auto*cropCancel=action(menu,"Cancel Crop",{},[this]{cancelCrop();});
    auto*bar=addToolBar("Drawing Options");bar->setObjectName("drawingOptions");
    // The tool, apply and cancel commands stay in the bar for their command ids and shortcuts; the titles and options below are what the bar shows.
    const auto commandInBar=[&](const char* text,const char* group,const char* commandName,std::function<void()> run){auto*item=bar->addAction(text);bindCommand(item,group,commandName,std::move(run));commands_->releaseShortcut(item);item->setVisible(false);return item;};
    commandInBar("Gradient (G)","Tools","Gradient (G)",[this]{selectTool(Tool::Gradient);refresh(false);});
    ui::addToolbarTitle(bar,"Gradient","gradientTitle");
    auto*gradientShape=new ui::SegmentedControl({"Linear","Radial"});gradientShape->setObjectName("gradientShape");gradientShape->setAccessibleName("Gradient shape");gradientShape->setToolTip("Linear runs along the line; Radial spreads out from the start point");bar->addWidget(gradientShape);gradientShape->changed=[this](int i){gradientSettings_.shape=editing::GradientShape(i);refreshGradient();};
    auto*swatch=new ui::GradientSwatch;swatch->setObjectName("gradientSwatch");swatch->setAccessibleName("Gradient preview");bar->addWidget(swatch);
    auto*style=ui::addDropdown(bar,"gradientStyle","Gradient colors",{"Foreground to Background","Foreground to Transparent"});style->useGlassPopup();style->setCurrentIndex(1);connect(style,&QComboBox::currentIndexChanged,this,[this](int i){gradientSettings_.style=editing::GradientStyle(i);refreshGradient();refreshShapeControls();});
    auto*reverse=ui::addOptionCheck(bar,"Reverse","gradientReverse");connect(reverse,&QCheckBox::toggled,this,[this](bool v){gradientSettings_.reversed=v;refreshGradient();refreshShapeControls();});
    auto*opacitySlider=ui::makeOptionSlider("gradientOpacitySlider","Gradient opacity slider",1,100);
    auto*opacity=ui::makeNumberField(1,100,100,"Gradient opacity");opacity->setObjectName("gradientOpacity");opacity->releaseFocus=[this]{if(canvas())canvas()->setFocus();};
    ui::setScrubDefault(opacity,editing::GradientSettings{}.opacity*100);
    ui::addToolbarGroup(bar,{ui::makeCaption("Opacity"),opacitySlider,opacity,ui::makeCaption("%")},"gradientOpacityGroup");
    connect(opacity,&QDoubleSpinBox::valueChanged,this,[this,opacitySlider](double v){{const QSignalBlocker block(opacitySlider);opacitySlider->setValue(int(std::lround(v)));}gradientSettings_.opacity=v/100;refreshGradient();});
    connect(opacitySlider,&QSlider::valueChanged,opacity,[opacity](int v){opacity->setValue(v);});
    auto*gradientSpacer=new QWidget;gradientSpacer->setObjectName("gradientSpacer");gradientSpacer->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);bar->addWidget(gradientSpacer);
    auto*cancel=commandInBar("Cancel Gradient","Drawing Options","Cancel Gradient",[this]{cancelGradient();});cancel->setObjectName("cancelGradient");
    auto*apply=commandInBar("Apply Gradient","Drawing Options","Apply Gradient",[this]{applyGradient();});apply->setObjectName("applyGradient");
    ui::addCommandPill(bar,"Cancel","gradientCancelButton",cancel,false);ui::addCommandPill(bar,"Apply","gradientApplyButton",apply,true);
    commandInBar("Shape (U)","Tools","Shape (U)",[this]{selectTool(Tool::Shape);refresh(false);});
    ui::addToolbarTitle(bar,"Shape","shapeTitle");
    auto*kind=new ui::SegmentedControl({"Rectangle","Ellipse","Line"});kind->setObjectName("shapeKind");kind->setAccessibleName("Shape kind");bar->addWidget(kind);kind->changed=[this](int i){if(refreshing_)return;cancelShape();shapeStyle_.kind=editing::ShapeKind(i);applyShapeStyleToSelection();finishShapeStyleEdit();refresh(false,false);};
    const auto shapeNumber=[this](const char* objectName,const char* accessibleName,double minimum,double maximum,int decimals){auto*field=ui::makeNumberField(minimum,maximum,minimum,accessibleName,decimals);field->setObjectName(objectName);field->releaseFocus=[this]{if(canvas())canvas()->setFocus();};connect(field,&QDoubleSpinBox::editingFinished,this,[this]{finishShapeStyleEdit();});return field;};
    // The fill well edits the selected shape; with none selected it sets the color of the next shape, like the Brush color.
    auto*fill=new ui::ColorWell;fill->setObjectName("shapeFillColor");fill->setAccessibleName("Shape color");
    connect(fill,&QAbstractButton::clicked,this,[this]{
        const auto* layer=active();
        const bool shapeLayer=layer&&!layer->shapeJson.empty();
        QColor initial=foreground_;
        if(shapeLayer){const auto stored=editing::decodeShapeStyle(layer->shapeJson);initial=QColor::fromRgbF(stored.red,stored.green,stored.blue);}
        const auto color=QColorDialog::getColor(initial,this,"Fill color");
        if(!color.isValid())return;
        if(shapeLayer){background_=color;finishShapeStyleEdit();applyShapeStyleToSelection(std::nullopt,color);finishShapeStyleEdit();}
        else foreground_=color;
        refreshGradient();refresh(false,false);
    });
    ui::addToolbarGroup(bar,{ui::makeCaption("Fill"),fill},"shapeFillGroup");
    auto*stroke=ui::addOptionCheck(bar,"Stroke","shapeStroke");connect(stroke,&QCheckBox::toggled,this,[this](bool v){shapeStyle_.strokeEnabled=v;applyShapeStyleToSelection();finishShapeStyleEdit();refresh(false,false);});
    auto*strokeColor=new ui::ColorWell;strokeColor->setObjectName("shapeStrokeColor");strokeColor->setAccessibleName("Stroke color");connect(strokeColor,&QAbstractButton::clicked,this,[this]{const auto color=QColorDialog::getColor(QColor::fromRgbF(shapeStyle_.strokeRed,shapeStyle_.strokeGreen,shapeStyle_.strokeBlue),this,"Stroke color");if(color.isValid()){shapeStyle_.strokeRed=color.redF();shapeStyle_.strokeGreen=color.greenF();shapeStyle_.strokeBlue=color.blueF();applyShapeStyleToSelection();finishShapeStyleEdit();}});
    bar->addWidget(strokeColor);
    // A caption, a slider and a number field that edit one value; the slider covers the usual range, the field the whole one.
    const auto shapeSliderField=[&](const char* caption,const char* groupName,const char* numberName,const char* accessibleName,double minimum,double maximum,int decimals,int sliderMaximum,double original,std::function<void(double)> apply){
        auto*field=shapeNumber(numberName,accessibleName,minimum,maximum,decimals);
        auto*slider=ui::makeOptionSlider((std::string(numberName)+"Slider").c_str(),QString(accessibleName)+" slider",0,sliderMaximum);
        ui::setScrubDefault(field,original);slider->setDefaultValue(int(std::lround(original)));
        connect(field,&QDoubleSpinBox::valueChanged,this,[slider,sliderMaximum,apply](double v){{const QSignalBlocker block(slider);slider->setValue(int(std::lround(std::min<double>(v,sliderMaximum))));}apply(v);});
        connect(slider,&QSlider::valueChanged,field,[field,minimum](int v){field->setValue(std::max<double>(v,minimum));});
        connect(slider,&QSlider::sliderReleased,this,[this]{finishShapeStyleEdit();});
        ui::addToolbarGroup(bar,{ui::makeCaption(caption),slider,field},groupName);
    };
    // Order of the bar: Fill, Stroke, Width, Radius, Smooth Corners; a line shows Width, Style and Cap instead.
    shapeSliderField("Width","shapeStrokeGroup","shapeStrokeWidth","Stroke width",.1,500,1,50,editing::ShapeStyle{}.strokeWidth,[this](double v){shapeStyle_.strokeWidth=v;applyShapeStyleToSelection();});
    shapeSliderField("Width","shapeLineWidthGroup","shapeLineWidth","Line width",.1,500,1,50,editing::ShapeStyle{}.lineWidth,[this](double v){shapeStyle_.lineWidth=v;applyShapeStyleToSelection();});
    auto*lineStyle=new ui::CapsuleDropdown;lineStyle->useGlassPopup();lineStyle->setObjectName("shapeLineStyle");lineStyle->setAccessibleName("Line style");lineStyle->addItems({"Solid","Dashed","Long Dash","Dash Dot","Long Dash Dot","Dotted"});connect(lineStyle,&QComboBox::currentIndexChanged,this,[this](int i){if(refreshing_)return;finishShapeStyleEdit();shapeStyle_.lineStyle=editing::ShapeLineStyle(i);applyShapeStyleToSelection();finishShapeStyleEdit();refresh(false,false);});
    ui::addToolbarGroup(bar,{ui::makeCaption("Style"),lineStyle},"shapeLineStyleGroup");
    auto*lineCap=new ui::CapsuleDropdown;lineCap->useGlassPopup();lineCap->setObjectName("shapeLineCap");lineCap->setAccessibleName("Line cap");lineCap->addItems({"Round","Square"});connect(lineCap,&QComboBox::currentIndexChanged,this,[this](int i){if(refreshing_)return;finishShapeStyleEdit();shapeStyle_.lineCap=editing::ShapeLineCap(i);applyShapeStyleToSelection();finishShapeStyleEdit();refresh(false,false);});
    ui::addToolbarGroup(bar,{ui::makeCaption("Cap"),lineCap},"shapeLineCapGroup");
    shapeSliderField("Radius","shapeCornerRadiusGroup","shapeCornerRadius","Corner radius",0,5000,0,200,editing::ShapeStyle{}.cornerRadius,[this](double v){shapeStyle_.cornerRadius=v;applyShapeStyleToSelection();refreshShapeControls();});
    auto*smoothing=ui::addOptionCheck(bar,"Smooth Corners","shapeSmoothing");
    smoothing->setToolTip("Smooth the transitions into rounded corners. Requires a corner radius above zero.");
    connect(smoothing,&QCheckBox::toggled,this,[this](bool enabled){
        if(refreshing_)return;
        finishShapeStyleEdit();
        shapeStyle_.smoothing=enabled;
        applyShapeStyleToSelection(enabled);
        finishShapeStyleEdit();
    });
    auto*restyle=commandInBar("Update Shape Style","Drawing Options","Update Shape Style",[this]{
        finishShapeStyleEdit();
        if(!active()||active()->shapeJson.empty())return;
        edit("Shape Style",[&](Document&){
            auto style=shapeStyle_;
            const auto stored=editing::decodeShapeStyle(active()->shapeJson);
            if(style.kind==editing::ShapeKind::Line&&stored.kind==editing::ShapeKind::Line){style.startX=stored.startX;style.startY=stored.startY;style.endX=stored.endX;style.endY=stored.endY;}
            if(style.kind!=editing::ShapeKind::Rectangle)style.smoothing=false;
            else if(stored.kind==editing::ShapeKind::Rectangle)style.smoothing=stored.smoothing;
            if(style.kind==editing::ShapeKind::Line)style.strokeEnabled=false;
            style.red=foreground_.redF();style.green=foreground_.greenF();style.blue=foreground_.blueF();
            *active()=editing::restyleShape(*active(),style);
        });
    });
    ui::addCommandPill(bar,"Update Shape Style","shapeRestyleButton",restyle,false);
    ui::addToolbarTitle(bar,"Crop","cropTitle");
    auto* ratioLabel=ui::addToolbarCaption(bar,"Ratio","cropRatioLabel");
    auto*cropRatioControl=ui::addDropdown(bar,"cropRatioChoice","Crop ratio");cropRatioControl->useGlassPopup();
    ratioLabel->setBuddy(cropRatioControl);
    // Groups are drawn by the capsule dropdown's own delegate: a flagged item starts a new group under a thin line, not a separator row.
    cropRatioControl->addItems({"Free","Canvas","1:1","4:3","16:9","2.39:1","3:4","9:16"});
    for(const char* groupStart:{"1:1","4:3","3:4"})cropRatioControl->setItemData(cropRatioControl->findText(groupStart),true,Qt::UserRole+1);
    const int customActionIndex=cropRatioControl->count();cropRatioControl->addItem("Custom…");cropRatioControl->setItemData(customActionIndex,"crop-custom-action",Qt::UserRole);cropRatioControl->setItemData(customActionIndex,true,Qt::UserRole+1);
    connect(cropRatioControl,&QComboBox::currentTextChanged,this,[this](const QString& value){
        if(refreshing_)return;
        if(value=="Custom…"){
            const auto initial=customCropRatioChoice(cropRatioChoice_)?cropRatioChoice_:QString("4:5");
            if(auto custom=customCropRatioDialog(this,initial)){cropRatioChoice_=*custom;changeCropRatio();}else refreshCropControls();
            return;
        }
        cropRatioChoice_=value;changeCropRatio();
    });
    ui::addToolbarCaption(bar,{},"cropDimensions");
    auto* cropSpacer=new QWidget;
    cropSpacer->setObjectName("cropSpacer");
    cropSpacer->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    bar->addWidget(cropSpacer);
    ui::addCommandPill(bar,"Cancel","cropCancelButton",cropCancel,false);
    ui::addCommandPill(bar,"Apply Crop","cropApplyButton",cropApply,true);
    auto*background=bar->addAction("Background Color");background->setVisible(false);bindCommand(background,"Tools","Background",[this]{
        QColor initial=background_;
        if(tool_==Tool::Shape)if(const auto* layer=active();layer&&!layer->shapeJson.empty()){const auto stored=editing::decodeShapeStyle(layer->shapeJson);initial=QColor::fromRgbF(stored.red,stored.green,stored.blue);}
        const auto color=QColorDialog::getColor(initial,this,"Background color");
        if(!color.isValid())return;
        background_=color;
        if(tool_==Tool::Shape){finishShapeStyleEdit();applyShapeStyleToSelection(std::nullopt,color);finishShapeStyleEdit();}
        refreshGradient();refresh(false,false);
    });commands_->releaseShortcut(background);
}
namespace {
struct PlacedShape {Document document;std::string layerId;editing::ShapeStyle style;};
std::optional<PlacedShape> placeShape(const Document& source,const std::string& activeId,editing::Rect rect,editing::ShapeStyle style,const QColor& fill,std::string name,const std::string& layerId,double rasterScale){
    if(style.kind==editing::ShapeKind::Line?(rect.width<1&&rect.height<1):(rect.width<1||rect.height<1))return {};
    if(style.kind==editing::ShapeKind::Line){
        const double padding=std::ceil(style.lineWidth/std::sqrt(2.)+1);
        const double sx=rect.x+style.startX*rect.width,sy=rect.y+style.startY*rect.height,ex=rect.x+style.endX*rect.width,ey=rect.y+style.endY*rect.height;
        rect={rect.x-padding,rect.y-padding,std::ceil(rect.width+2*padding)+1,std::ceil(rect.height+2*padding)+1};
        style.startX=(sx-rect.x)/(rect.width-1);style.startY=(sy-rect.y)/(rect.height-1);style.endX=(ex-rect.x)/(rect.width-1);style.endY=(ey-rect.y)/(rect.height-1);
    }
    style.red=fill.redF();style.green=fill.greenF();style.blue=fill.blueF();
    auto layer=editing::createShapeLayer(rect,style,std::move(name),rasterScale);
    if(!layer)return {};
    if(!layerId.empty())layer->id=layerId;
    // SelectionClipboard.addPixelLayer inserts immediately above the active
    // record, including a folder's record; it keeps the existing selection.
    PlacedShape placed{source,layer->id,editing::decodeShapeStyle(layer->shapeJson)};
    auto& next=placed.document;const auto at=std::find_if(next.layers.begin(),next.layers.end(),[&](const Layer& value){return value.id==activeId;});
    const auto insertion=at==next.layers.end()?next.layers.size():size_t(at-next.layers.begin())+1;
    if(at!=next.layers.end())layer->parentId=at->group?at->id:at->parentId;
    next.layers.insert(next.layers.begin()+insertion,std::move(*layer));layers::adoptClipping(next,placed.layerId);validateDocument(next);
    return placed;
}
}
void MainWindow::refreshShapePreview(){
    auto* project=current();if(!project||!project->canvas)return;
    std::shared_ptr<const Document> preview;
    if(const auto rect=visibleShapeDraft();rect&&project->document){
        const double longest=std::max({rect->width,rect->height,1.});
        try{
            if(auto placed=placeShape(*project->document,project->active,*rect,shapeDraftStyle_,foreground_,"Shape preview",shapeDraftId_,std::min({1.,project->canvas->zoom,2048/longest})))
                preview=std::make_shared<const Document>(std::move(placed->document));
        }catch(const std::exception& error){statusBar()->showMessage(error.what());}
    }
    if(!preview&&!project->shapePreview)return;
    project->shapePreview=std::move(preview);project->canvas->invalidateComposite();
}
bool MainWindow::beginDrawing(Point point,Qt::KeyboardModifiers modifiers){
    if(tool_!=Tool::Gradient&&tool_!=Tool::Shape&&tool_!=Tool::Crop)return false;auto*p=current();if(!p||!p->document)return true;press_=point;
    if(tool_==Tool::Crop){
        if(!std::isfinite(point.x)||!std::isfinite(point.y))return true;
        const editing::Rect full{0,0,double(p->document->width),double(p->document->height)};
        editing::CropDrag drag;drag.start=point;drag.original=cropDraft_.value_or(full);
        const auto hit=NativeCanvas::cropResizeHandle(drag.original,canvas()->viewMapping().toView(point),canvas()->viewMapping());
        if(hit){drag.mode=editing::CropDrag::Mode::Resize;drag.handle=*hit;}
        else if(cropDraft_&&*cropDraft_!=full&&point.x>=cropDraft_->x&&point.x<cropDraft_->x+cropDraft_->width&&point.y>=cropDraft_->y&&point.y<cropDraft_->y+cropDraft_->height)drag.mode=editing::CropDrag::Mode::Move;
        const bool hadDraft=cropDraft_.has_value();
        if(drag.mode==editing::CropDrag::Mode::Create)cropDraft_.reset();
        cropDrag_=drag;
        if(snapPolicy_.enabled)cropSnap_=editing::cropSnapTargets(*p->document,visibleSnapPolicy(),canvas()->layoutGrid(),8/std::max(canvas()->pointsPerPixel(),.0001));
        if(hadDraft&&!cropDraft_)refresh(false,false);
        return true;
    }
    if(tool_==Tool::Gradient){beginGradient(point);return true;}
    if(!canEditLayers()||!std::isfinite(point.x)||!std::isfinite(point.y))return true;
    const auto anchor=snapGesturePoint(point,modifiers);
    press_={std::round(anchor.x),std::round(anchor.y)};shapeDraftId_=newId();shapeDraftStyle_=shapeStyle_;
    if(shapeDraftStyle_.kind!=editing::ShapeKind::Rectangle)shapeDraftStyle_.smoothing=false;
    if(shapeDraftStyle_.kind==editing::ShapeKind::Ellipse)shapeDraftStyle_.cornerRadius=0;
    if(shapeDraftStyle_.kind==editing::ShapeKind::Line)shapeDraftStyle_.strokeEnabled=false;
    shapeDraftRect_=editing::Rect{press_.x,press_.y,0,0};shapeDraftPoint_=press_;refresh(false,false);return true;
}
bool MainWindow::updateDrawing(Point point,Qt::KeyboardModifiers modifiers,bool finish){
    if(tool_!=Tool::Gradient&&tool_!=Tool::Shape&&tool_!=Tool::Crop)return false;auto*p=current();if(!p||!p->document)return true;
    if(tool_==Tool::Crop){
        if(!cropDrag_)return true;
        const auto previous=cropDraft_;
        if(std::isfinite(point.x)&&std::isfinite(point.y)){
            const auto ratio=cropRatio();const bool symmetric=modifiers.testFlag(Qt::AltModifier);
            auto next=cropDrag_->updated(point,ratio,symmetric);
            if(cropSnap_&&!modifiers.testFlag(Qt::ControlModifier))next=cropSnap_->apply(next,*cropDrag_,point,ratio,symmetric);
            if(editing::validCrop(next))cropDraft_=next;
        }
        if(finish){cropDrag_.reset();cropSnap_.reset();}
        if(previous.has_value()!=cropDraft_.has_value())refresh(false,false);
        else if(previous!=cropDraft_){
            const auto& next=*cropDraft_;
            auto* view=p->canvas;
            const auto bounds=view->viewportBounds();
            if(bounds.valid){
                const auto samples=[&](editing::Rect crop){
                    return ui::cropViewportSamples(p->document->width,p->document->height,crop,bounds.x,bounds.y,bounds.width,bounds.height,bounds.units);
                };
                if(samples(*previous)!=samples(next))view->invalidateComposite();
            }
            if(int(previous->width)!=int(next.width)||int(previous->height)!=int(next.height))
                if(auto* label=findChild<QLabel*>("cropDimensions"))label->setText(cropDimensionsText(next));
            view->setCropOverlay(next);
        }
        return true;
    }
    if(tool_==Tool::Gradient){updateGradient(point,modifiers,finish);return true;}
    if(shapeDraftId_.empty()||!std::isfinite(point.x)||!std::isfinite(point.y))return true;
    // Snapping runs before dragBox so Shift's square and Alt's centered constraints still hold on the final geometry.
    const auto corner=snapGesturePoint(point,modifiers);shapeDraftPoint_=corner;
    shapeDraftRect_=editing::dragBox(press_,corner,modifiers.testFlag(Qt::ShiftModifier),modifiers.testFlag(Qt::AltModifier));
    if(shapeDraftStyle_.kind==editing::ShapeKind::Line){shapeDraftStyle_.startX=corner.x<press_.x?1:0;shapeDraftStyle_.endX=1-shapeDraftStyle_.startX;shapeDraftStyle_.startY=corner.y<press_.y?1:0;shapeDraftStyle_.endY=1-shapeDraftStyle_.startY;}
    if(!finish){refresh(false,false);return true;}
    const auto rect=*shapeDraftRect_;const auto style=shapeDraftStyle_;cancelShape();
    if(!canEditLayers()){refresh(false,false);return true;}
    auto placed=placeShape(*p->document,p->active,rect,style,foreground_,editing::nextShapeName(*p->document,style.kind),{},1);
    if(!placed){refresh(false,false);return true;}
    auto next=std::move(placed->document);auto activeId=std::move(placed->layerId);
    auto selected=std::vector<std::string>{activeId};
    const auto committedStyle=std::move(placed->style);
    auto previousSelected=p->selected;const bool previousMask=p->maskSelected;finishOpacityEdit();finishShapeStyleEdit();
    // Keep the tool preferences and remember the actual committed style separately.
    shapeStyleLayer_=activeId;shapeStyleSynced_=committedStyle;
    try{edit(style.kind==editing::ShapeKind::Rectangle?"Rectangle":style.kind==editing::ShapeKind::Ellipse?"Ellipse":"Line",[&](Document& document){document=std::move(next);p->active=std::move(activeId);p->selected=std::move(selected);p->maskSelected=false;});}
    catch(...){p->selected=std::move(previousSelected);p->maskSelected=previousMask;throw;}
    return true;
}
std::optional<editing::Rect> MainWindow::visibleShapeDraft() const {
    if(tool_!=Tool::Shape||shapeDraftId_.empty()||!shapeDraftRect_)return {};
    const auto& rect=*shapeDraftRect_;
    if(shapeDraftStyle_.kind==editing::ShapeKind::Line?(rect.width>0||rect.height>0):(rect.width>0&&rect.height>0))return rect;
    return {};
}
void MainWindow::cancelShape(){
    const bool hadDraft=!shapeDraftId_.empty();
    shapeDraftId_.clear();shapeDraftRect_.reset();
    for(const auto& project:projects_)if(project->shapePreview){project->shapePreview.reset();if(project->canvas){project->canvas->invalidateComposite();project->canvas->update();}}
    if(hadDraft){refreshShapeControls();refreshStatusInfo();}
    if(canvas()){
        if(!hadDraft)canvas()->setShapeDraft({});
        canvas()->setSnapGuides();canvas()->setDragSize({});
    }
}
void MainWindow::refreshShapeControls(){
    const auto* layer=active();
    const bool shapeLayer=layer&&!layer->shapeJson.empty();
    if(shapeLayer){const auto stored=editing::decodeShapeStyle(layer->shapeJson);if(layer->id!=shapeStyleLayer_||stored!=shapeStyleSynced_){shapeStyle_=stored;shapeStyleLayer_=layer->id;shapeStyleSynced_=stored;}}
    else shapeStyleLayer_.clear();
    auto* bar=findChild<QToolBar*>("drawingOptions");
    // One group of the bar per tool: the Gradient tool owns the gradient options, Crop its own, and a shape owns the rest.
    const bool gradientTool=tool_==Tool::Gradient;
    for(const char* name:{"gradientTitle","gradientShape","gradientSwatch","gradientStyle","gradientReverse","gradientOpacityGroup","gradientSpacer","gradientCancelButton","gradientApplyButton"})if(auto* control=findChild<QWidget*>(name))setToolbarControlVisible(bar,control,gradientTool);
    if(auto* swatch=dynamic_cast<ui::GradientSwatch*>(findChild<QWidget*>("gradientSwatch"))){
        const bool maskTarget=current()&&current()->maskSelected;
        QColor from=maskTarget?(maskPaintWhite_?Qt::white:Qt::black):foreground_,to=maskTarget?(maskPaintWhite_?Qt::black:Qt::white):background_;
        if(gradientSettings_.style==editing::GradientStyle::ForegroundToTransparent)to=QColor(from.red(),from.green(),from.blue(),0);
        if(gradientSettings_.reversed)std::swap(from,to);
        swatch->setColors(from,to);
    }
    const bool controls=tool_==Tool::Shape||(shapeLayer&&!gradientTool&&tool_!=Tool::Crop);
    for(const char* name:{"shapeTitle","shapeFillGroup","shapeRestyleButton"})if(auto* control=findChild<QWidget*>(name))setToolbarControlVisible(bar,control,controls);
    if(auto* fill=dynamic_cast<ui::ColorWell*>(findChild<QAbstractButton*>("shapeFillColor")))fill->setColor(shapeLayer?QColor::fromRgbF(shapeStyle_.red,shapeStyle_.green,shapeStyle_.blue):foreground_);
    if(auto* kind=ui::findSegmentedControl(this,"shapeKind")){kind->setCurrentIndex(int(shapeStyle_.kind));setToolbarControlVisible(bar,kind,controls);}
    const bool rectangleControls=controls&&shapeStyle_.kind==editing::ShapeKind::Rectangle;
    const bool lineControls=controls&&shapeStyle_.kind==editing::ShapeKind::Line;
    const auto syncSlider=[this](const char* name,double value){if(auto* slider=findChild<QSlider*>(name)){const QSignalBlocker block(slider);slider->setValue(int(std::lround(std::min<double>(value,slider->maximum()))));}};
    if(auto* width=findChild<QDoubleSpinBox*>("shapeLineWidth")){const QSignalBlocker block(width);ui::synchronizeNumber(width,shapeStyle_.lineWidth);}
    syncSlider("shapeLineWidthSlider",shapeStyle_.lineWidth);
    if(auto* group=findChild<QWidget*>("shapeLineWidthGroup"))setToolbarControlVisible(bar,group,lineControls);
    if(auto* style=findChild<QComboBox*>("shapeLineStyle")){const QSignalBlocker block(style);style->setCurrentIndex(int(shapeStyle_.lineStyle));}
    if(auto* group=findChild<QWidget*>("shapeLineStyleGroup"))setToolbarControlVisible(bar,group,lineControls);
    if(auto* cap=findChild<QComboBox*>("shapeLineCap")){const QSignalBlocker block(cap);cap->setCurrentIndex(int(shapeStyle_.lineCap));}
    if(auto* group=findChild<QWidget*>("shapeLineCapGroup"))setToolbarControlVisible(bar,group,lineControls);
    if(auto* radius=findChild<QDoubleSpinBox*>("shapeCornerRadius")){const QSignalBlocker block(radius);ui::synchronizeNumber(radius,shapeStyle_.cornerRadius);}
    syncSlider("shapeCornerRadiusSlider",shapeStyle_.cornerRadius);
    if(auto* group=findChild<QWidget*>("shapeCornerRadiusGroup"))setToolbarControlVisible(bar,group,rectangleControls);
    if(auto* smoothing=findChild<QCheckBox*>("shapeSmoothing")){
        const QSignalBlocker block(smoothing);
        const bool selectedRectangle=shapeLayer&&shapeStyleSynced_.kind==editing::ShapeKind::Rectangle&&shapeDraftId_.empty();
        smoothing->setChecked(selectedRectangle?shapeStyleSynced_.smoothing:shapeStyle_.smoothing);
        smoothing->setEnabled(shapeStyle_.cornerRadius>0);
        setToolbarControlVisible(bar,smoothing,rectangleControls);
    }
    const bool strokable=controls&&shapeStyle_.kind!=editing::ShapeKind::Line;
    if(auto* stroke=findChild<QCheckBox*>("shapeStroke")){const QSignalBlocker block(stroke);stroke->setChecked(shapeStyle_.strokeEnabled);setToolbarControlVisible(bar,stroke,strokable);}
    if(auto* width=findChild<QDoubleSpinBox*>("shapeStrokeWidth")){const QSignalBlocker block(width);ui::synchronizeNumber(width,shapeStyle_.strokeWidth);}
    syncSlider("shapeStrokeWidthSlider",shapeStyle_.strokeWidth);
    if(auto* color=dynamic_cast<ui::ColorWell*>(findChild<QAbstractButton*>("shapeStrokeColor")))color->setColor(QColor::fromRgbF(shapeStyle_.strokeRed,shapeStyle_.strokeGreen,shapeStyle_.strokeBlue));
    if(auto* group=findChild<QWidget*>("shapeStrokeGroup"))setToolbarControlVisible(bar,group,strokable&&shapeStyle_.strokeEnabled);
    if(auto* well=findChild<QAbstractButton*>("shapeStrokeColor"))setToolbarControlVisible(bar,well,strokable&&shapeStyle_.strokeEnabled);
    if(!canvas())return;std::optional<NativeCanvas::ShapeDraftOverlay> overlay;
    if(const auto rect=visibleShapeDraft())
        overlay=NativeCanvas::ShapeDraftOverlay{*rect,shapeDraftStyle_};
    canvas()->setShapeDraft(std::move(overlay));
    refreshShapePreview();
}
// Bar controls edit a selected shape directly and keep its fill, unlike Update Shape Style.
// fill is only for a confirmed background colour while the Shape tool is active.
void MainWindow::applyShapeStyleToSelection(std::optional<bool> smoothing,std::optional<QColor> fill){
    if(!shapeDraftId_.empty()||!active()||active()->shapeJson.empty()||!canEditLayers())return;
    const auto stored=editing::decodeShapeStyle(active()->shapeJson);
    const bool smoothingOnly=!fill&&smoothing.has_value()&&shapeStyle_.kind==stored.kind;
    auto style=fill||smoothingOnly?stored:shapeStyle_;
    if(fill){style.red=fill->redF();style.green=fill->greenF();style.blue=fill->blueF();}
    else{style.red=stored.red;style.green=stored.green;style.blue=stored.blue;}
    if(style.kind==editing::ShapeKind::Line&&stored.kind==editing::ShapeKind::Line){style.startX=stored.startX;style.startY=stored.startY;style.endX=stored.endX;style.endY=stored.endY;}
    if(style.kind!=editing::ShapeKind::Rectangle)style.smoothing=false;
    else if(stored.kind==editing::ShapeKind::Rectangle)style.smoothing=smoothing.value_or(stored.smoothing);
    if(style.kind==editing::ShapeKind::Line)style.strokeEnabled=false;
    if(style==stored)return;
    auto* project=current();
    if(shapeStyleOwner_!=project)finishShapeStyleEdit();
    if(!shapeStyleOwner_){project->history.begin("Shape Style",project->document,project->active);shapeStyleOwner_=project;}
    shapeStyleSynced_=style;// Set before the refresh: it must not reload the bar over the style the user just chose.
    try{*active()=editing::restyleShape(*active(),style);validateDocument(*project->document);}
    catch(...){shapeStyleOwner_=nullptr;if(auto snapshot=project->history.cancel()){project->document=std::move(snapshot->document);project->active=std::move(snapshot->activeLayer);}throw;}
    refresh();
}
// Ends the open Shape Style transaction so consecutive spin-box steps become one undo step.
void MainWindow::finishShapeStyleEdit(){
    auto* owner=shapeStyleOwner_;shapeStyleOwner_=nullptr;if(!owner)return;
    try{owner->history.end(owner->document,owner->active);}
    catch(...){if(auto snapshot=owner->history.cancel()){owner->document=std::move(snapshot->document);owner->active=std::move(snapshot->activeLayer);}throw;}
    refresh(false,false);// Undo is disabled while the transaction is open; refresh recomputes its state.
}
std::optional<double> MainWindow::cropRatio() {
    if(cropRatioChoice_=="Canvas"){auto* p=current();if(p&&p->document)return double(p->document->width)/p->document->height;}
    else if(cropRatioChoice_=="1:1")return 1.;else if(cropRatioChoice_=="4:3")return 4./3.;else if(cropRatioChoice_=="3:4")return 3./4.;else if(cropRatioChoice_=="16:9")return 16./9.;else if(cropRatioChoice_=="9:16")return 9./16.;else if(cropRatioChoice_=="2.39:1")return 2.39;
    return parseCropRatio(cropRatioChoice_);
}
void MainWindow::changeCropRatio(){
    auto* p=current();if(tool_!=Tool::Crop||!p||!p->document)return;auto ratio=cropRatio();if(!ratio)return;
    const auto rect=cropDraft_.value_or(editing::Rect{0,0,double(p->document->width),double(p->document->height)});const double height=std::clamp(rect.width / *ratio,1.,maxCropSide),width=height * *ratio;
    auto next=editing::snappedCrop({rect.x,rect.y+rect.height/2-height/2,width,height});if(editing::validCrop(next))cropDraft_=next;refresh(false,false);
}
void MainWindow::cancelCrop(){cropDraft_.reset();cropDrag_.reset();cropSnap_.reset();refresh(false,false);}
void MainWindow::refreshCropControls(){
    auto* project=current();const bool visible=tool_==Tool::Crop&&project&&project->document;const bool enabled=project&&project->document&&!project->projectBusy&&!project->importing;
    auto* cropBar=findChild<QToolBar*>("drawingOptions");
    for(const char* name:{"cropTitle","cropRatioLabel","cropSpacer","cropCancelButton","cropApplyButton"})
        setToolbarControlVisible(cropBar,findChild<QWidget*>(name),visible);
    if(auto* ratio=findChild<QComboBox*>("cropRatioChoice")){
        QSignalBlocker block(ratio);const int marker=ratio->findData("crop-custom-choice",Qt::UserRole);const auto custom=customCropRatioChoice(cropRatioChoice_)?cropRatioChoice_:QString{};
        if(marker>=0&&ratio->itemText(marker)!=custom)ratio->removeItem(marker);
        if(!custom.isEmpty()&&ratio->findData("crop-custom-choice",Qt::UserRole)<0){const int action=ratio->findData("crop-custom-action",Qt::UserRole);ratio->insertItem(action,custom);ratio->setItemData(action,"crop-custom-choice",Qt::UserRole);ratio->setItemData(action,true,Qt::UserRole+1);}
        // Exactly one group break sits before the custom ratio, or before Custom… when there is none.
        if(const int action=ratio->findData("crop-custom-action",Qt::UserRole);action>=0)ratio->setItemData(action,ratio->findData("crop-custom-choice",Qt::UserRole)<0,Qt::UserRole+1);
        ratio->setCurrentText(cropRatioChoice_);setToolbarControlVisible(findChild<QToolBar*>("drawingOptions"),ratio,visible);ratio->setEnabled(enabled);
    }
    if(auto* label=findChild<QLabel*>("cropDimensions")){setToolbarControlVisible(findChild<QToolBar*>("drawingOptions"),label,visible&&cropDraft_.has_value());label->setText(cropDraft_?cropDimensionsText(*cropDraft_):QString{});}
    for(auto* item:findChildren<QAction*>()){const auto id=item->property("commandId").toString();if(id=="crop.apply"||id=="crop.cancel")item->setVisible(visible);}
    if(canvas()){std::optional<editing::Rect> rect;if(visible&&project&&project->document)rect=cropDraft_.value_or(editing::Rect{0,0,double(project->document->width),double(project->document->height)});canvas()->setCropOverlay(rect);}
}
void MainWindow::applyCrop(){if(!current()||!current()->document||!cropDraft_||!editing::validCrop(*cropDraft_))return;const auto rect=*cropDraft_;edit("Crop",[&](Document&d){d=editing::cropDocument(d,rect);});cancelCrop();canvas()->fit();}
}
