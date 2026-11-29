#include "AdjustmentDialog.h"
#include "EditPanelPlacement.h"
#include "NativeCanvas.h"
#include "DocumentPreview.h"
#include "LevelsPreviewHistogram.h"
#include "AdjustmentAdvancedControls.h"
#include "PropertyControls.h"
#include "LayerPanelTokens.h"
#include "LayerPanelWidgets.h"
#include "NumberScrub.h"
#include "SegmentedControl.h"
#include "ToolbarControls.h"
#include <QEventLoop>
#include "editing/Selection.h"
#include "layers/LayerOperations.h"
#include <QMouseEvent>
#include "effects/Adjustments.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QLabel>
#include <QPushButton>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QSlider>
#include <QSpinBox>
#include <QColorDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QTimer>
#include <QImage>
#include <QPixmap>
#include <QPainter>
#include <algorithm>
#include <atomic>
#include <cmath>

namespace compositor {
namespace {
using Object=QJsonObject;
std::string encoded(const Object&o){return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();}
class AdjustmentPreview final:public QLabel {
public:
    int documentWidth{},documentHeight{};
    std::function<void(Point)> onClick;
    std::function<bool(Point)> onBeginDrag;
    std::function<void(double,bool)> onDrag;
    std::function<void()> onEndDrag;
    AdjustmentPreview(){setObjectName("adjustmentPreview");setAccessibleName("Adjustment preview; click to sample, drag for targeted hue adjustment");}
private:
    bool dragging_{};double anchor_{};
    QRectF imageRect()const{
        auto image=pixmap();if(image.isNull())return {};auto size=image.deviceIndependentSize();double scale=std::min(width()/size.width(),height()/size.height());size*=scale;return {(width()-size.width())/2.,(height()-size.height())/2.,size.width(),size.height()};
    }
    void paintEvent(QPaintEvent*)override{QPainter painter(this);painter.fillRect(rect(),palette().color(QPalette::Window));auto image=pixmap();if(!image.isNull()){painter.setRenderHint(QPainter::SmoothPixmapTransform);painter.drawPixmap(imageRect(),image,QRectF(image.rect()));}}
    std::optional<Point> documentPoint(QPointF position)const{
        auto box=imageRect();if(box.isEmpty()||!box.contains(position))return {};
        return Point{(position.x()-box.left())*documentWidth/box.width(),(position.y()-box.top())*documentHeight/box.height()};
    }
    void mousePressEvent(QMouseEvent* event)override{
        if(event->button()!=Qt::LeftButton)return;auto point=documentPoint(event->position());if(!point)return;
        if(onBeginDrag&&onBeginDrag(*point)){dragging_=true;anchor_=event->position().x();return;}if(onClick)onClick(*point);
    }
    void mouseMoveEvent(QMouseEvent* event)override{if(dragging_&&onDrag)onDrag(event->position().x()-anchor_,event->modifiers().testFlag(Qt::ControlModifier));}
    void mouseReleaseEvent(QMouseEvent* event)override{if(event->button()!=Qt::LeftButton||!dragging_)return;dragging_=false;if(onEndDrag)onEndDrag();}
};
// AdjustmentEditing.swift retains hierarchy and live-mask dependencies. Hidden
// records still supply masks; erasing a flat suffix changes or invalidates input.
Document levelsInput(Document document,const std::string& active,bool existing,const std::string& insertedId){
    std::string cutoff=active;
    if(!existing){auto found=std::find_if(document.layers.begin(),document.layers.end(),[&](const Layer& layer){return layer.id==active;});Layer marker;marker.id=insertedId;marker.adjustmentJson=effects::defaultAdjustmentJson("Levels");marker.transform={0,0,double(document.width),double(document.height)};if(found!=document.layers.end())marker.parentId=found->group?found->id:found->parentId;document.layers.insert(found==document.layers.end()?document.layers.end():found+1,marker);cutoff=marker.id;}
    std::unordered_set<std::string> underneath;for(const auto& entry:layers::entries(document)){if(entry.id==cutoff)break;underneath.insert(entry.id);}
    for(auto& layer:document.layers)if(!layer.group&&!underneath.contains(layer.id))layer.visible=false;
    document.selection.reset();return document;
}
struct HistogramResult {std::shared_ptr<const Raster> sample;std::shared_ptr<const Document> composite;Transform transform;effects_tools::LevelsHistogram bins{};QString error;};
struct PreviewResult { std::optional<AdjustmentDialogResult> value; QImage image; QString error; bool full{}; };
// Levels.swift135 and HueSaturation.swift384 use8000; the shared FilterEdit
// preview uses2048 except full-resolution grain. Drawing samples nearest here,
// matching BrushRaster.draw(.none); full Apply always reads the original.
std::shared_ptr<const Raster> adjustmentPreviewSource(const std::shared_ptr<const Raster>& source,const std::string& json,const std::function<bool()>& cancelled){
    auto check=[&]{if(cancelled&&cancelled())throw std::runtime_error("Adjustment cancelled");};check();
    const auto kind=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object()["kind"].toString();
    if(kind=="Grain")return source;
    const int limit=kind=="Levels"||kind=="Hue/Saturation"?8000:2048;
    const double factor=std::min(1.,double(limit)/std::max(source->width,source->height));if(factor==1)return source;
    const int width=std::max(1,int(source->width*factor)),height=std::max(1,int(source->height*factor));
    std::vector<Pixel> pixels(size_t(width)*height);
    for(int y=0;y<height;++y){check();for(int x=0;x<width;++x)
        pixels[size_t(y)*width+x]=source->pixel(std::min(source->width-1,int((x+.5)*source->width/width)),std::min(source->height-1,int((y+.5)*source->height/height)));}
    check();
    return Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),size_t(width)*4);
}
PreviewResult makePreview(Document doc,std::string active,const std::string&json,bool live,bool existing,const std::string&newId,bool showPreview,bool full,bool thumbnail,const std::function<bool()>& cancelled){
    auto check=[&]{if(cancelled&&cancelled())throw std::runtime_error("Adjustment cancelled");};
    PreviewResult result;result.full=full;const Document before=doc;
    try{
        check();auto found=std::find_if(doc.layers.begin(),doc.layers.end(),[&](const Layer&l){return l.id==active;});
        if(live){
            if(existing){if(found==doc.layers.end()||found->adjustmentJson.empty())throw std::runtime_error("Adjustment layer no longer exists");found->adjustmentJson=json;}
            else {Layer layer;layer.id=newId;layer.name=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object()["kind"].toString().toStdString();layer.adjustmentJson=json;layer.transform={0,0,double(doc.width),double(doc.height)};
                if(found!=doc.layers.end())layer.parentId=found->group?found->id:found->parentId;
                doc.layers.insert(found==doc.layers.end()?doc.layers.end():found+1,layer);active=layer.id;}
        }else{
            if(found==doc.layers.end()||!found->raster)throw std::runtime_error("Select an image layer");
            if(found->deep){
                // Preview and Apply both start from the retained pixels. The
                // reduced draft uses the same preview-size limit as SDR edits.
                if(!full){auto reduced=adjustmentPreviewSource(found->raster,json,cancelled);if(reduced->width!=found->deep->width||reduced->height!=found->deep->height){auto image=makeDeep(reduced->width,reduced->height,found->deep->format);for(int y=0;y<image->height;++y){check();for(int x=0;x<image->width;++x)image->setPixel(x,y,found->deep->pixel(std::min(found->deep->width-1,int((x+.5)*found->deep->width/image->width)),std::min(found->deep->height-1,int((y+.5)*found->deep->height/image->height))));}found->deep=image;found->raster=reduced;}}
                auto selection=editing::mappedCoverage(doc,found->transform,found->deep->width,found->deep->height);
                auto changed=effects::applyAdjustment(found->deep,json,selection.get(),{},cancelled);
                if(changed!=found->deep){found->deep=changed;found->raster=rasterFromDeep(*changed);found->shapeJson.clear();found->text.reset();}
            }else{
            if(!full)found->raster=adjustmentPreviewSource(found->raster,json,cancelled);
            auto selection=editing::mappedCoverage(doc,found->transform,found->raster->width,found->raster->height);
            auto changed=effects::applyAdjustment(found->raster,json,selection.get(),{},cancelled);if(changed!=found->raster){found->raster=changed;found->deep.reset();found->shapeJson.clear();found->text.reset();}
            }
        }
        check();validateDocument(doc);
        if(thumbnail)result.image=fittedDocumentPreview(showPreview?doc:before,{600,460});
        check();result.value=AdjustmentDialogResult{std::move(doc),std::move(active)};
    }catch(const std::exception&e){result.error=e.what();}
    return result;
}
}

namespace {
class AdjustmentWindow final:public QDialog {
public:
    using QDialog::QDialog;std::function<bool()> mayReject;
    void reject()override{if(!mayReject||mayReject())QDialog::reject();}
};
class AdjustmentPanel final:public ui::EditPanelSession {
    Document original;
    std::string active;
    QString kind;
    bool live{},existing{},modal{},committing_{},closed_{},targetDragging_{},loadingSettings_{},progressiveDragging_{},rgbDragging_{};
    double targetAnchor_{};
    AdjustmentDialogOptions options;
    Object settings;
    AdjustmentWindow dialog;
    QHBoxLayout layout;
    QWidget fields;
    QFormLayout form;
    QWidget right;
    QVBoxLayout rightLayout;
    AdjustmentPreview preview;
    QLabel status;
    QCheckBox previewEnabled;
    QDialogButtonBox buttons;
    QPushButton* apply{};
    QTimer debounce;
    QFutureWatcher<PreviewResult> watcher;
    QFutureWatcher<HistogramResult> histogramWatcher;
    std::optional<AdjustmentDialogResult> completed;
    uint64_t revision{},runningRevision{};
    bool pending{},closing{};
    std::shared_ptr<std::atomic_bool> previewCancelled=std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> histogramCancelled=std::make_shared<std::atomic_bool>(false);
    std::string insertedId=newId();
    std::function<void()> changed,start;
    std::vector<std::function<void()>> reloadControls;
    LevelsAdvancedControls* levelsControls{};
    QString balanceTone{"midtones"};
    HueAdvancedControls* hueControls{};
    QPointer<QColorDialog> colorWindow_;
    // The Stroke Color window (QColorDialog without options), held as an instance so that the canvas follows the choice.
    // apply receives each color shown and the confirmed one, or nothing after Cancel so that the previous color returns.
    void chooseColor(const QColor& initial,const QString& title,const std::function<void(const std::optional<QColor>&)>& apply){
        if(colorWindow_||closed_||committing_)return;
        const QPointer<QColorDialog> window=new QColorDialog(initial,&dialog);colorWindow_=window;window->setWindowTitle(title);
        bool edited=false;
        QObject::connect(window.data(),&QColorDialog::currentColorChanged,window.data(),[&edited,apply](const QColor& color){edited=true;apply(color);});
        const bool accepted=window->exec()==QDialog::Accepted;
        if(!window)return;
        // A confirmation without a change keeps the stored color exactly, which may be finer than the window's 8 bits.
        if(edited)apply(accepted?std::optional(window->currentColor()):std::nullopt);
        window->deleteLater();colorWindow_=nullptr;
    }
    void retire(){if(closed_&&!watcher.isRunning()&&!histogramWatcher.isRunning())deleteLater();}
    void finish(int answer){
        if(closed_)return;closed_=true;closing=true;previewCancelled->store(true);histogramCancelled->store(true);debounce.stop();
        if(QDialog* window=colorWindow_.data())window->done(answer);
        if(!modal)ui::rememberEditPanel(&dialog);
        try{if(answer==QDialog::Accepted&&completed&&(!host_.valid||host_.valid())&&host_.commit)host_.commit({std::move(completed->document),std::move(completed->active),false});}
        catch(const std::exception& error){if(host_.error)host_.error(QString::fromUtf8(error.what()));}
        if(auto* canvas=dynamic_cast<NativeCanvas*>(host_.canvas.data()))canvas->setCameraRawGuides({});
        if(host_.preview)host_.preview({});if(host_.closed)host_.closed();host_={};retire();
    }
    static QJsonArray jsonPoint(Point p){return QJsonArray{p.x,p.y};}
    static Point readPoint(const QJsonValue& value,Point fallback){
        if(value.isArray()&&value.toArray().size()==2)return {value.toArray()[0].toDouble(),value.toArray()[1].toDouble()};
        if(value.isObject())return {value.toObject()["x"].toDouble(),value.toObject()["y"].toDouble()};
        return fallback;
    }
    Object filterLayer(){auto o=settings["filterLayerSettings"].toObject();if(o.isEmpty()){o=Object{{"progressiveFrom",0},{"progressiveTo",20},{"progressiveRadial",false},{"progressiveInverted",false},{"bloomAmount",40},{"bloomRadius",24},{"rgbSplitDistance",10},{"rgbSplitBlur",0},{"rgbSplitAngle",0},{"rgbSplitRadial",false},{"rgbSplitReach",1000}};settings["filterLayerSettings"]=o;}return o;}
    void writeFilterLayer(Object o){settings["filterLayerSettings"]=o;}
    Object vignetteSettings(){auto layer=filterLayer();if(layer["vignette"].isNull()||layer["vignette"].isUndefined()){layer["vignette"]=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Vignette"))).object()["filterLayerSettings"].toObject()["vignette"];writeFilterLayer(layer);}return layer["vignette"].toObject();}
    void writeVignette(Object value){auto layer=filterLayer();layer["vignette"]=value;writeFilterLayer(layer);}
    Object tonalSettings(){auto layer=filterLayer();if(layer["tonal"].isNull()||layer["tonal"].isUndefined()){layer["tonal"]=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Tonal Contrast"))).object()["filterLayerSettings"].toObject()["tonal"];writeFilterLayer(layer);}return layer["tonal"].toObject();}
    void writeTonal(Object value){auto layer=filterLayer();layer["tonal"]=value;writeFilterLayer(layer);}
    Object noiseSettings(){return filterLayer()["reduceNoise"].toObject();}
    void writeNoise(Object value){auto layer=filterLayer();layer["reduceNoise"]=value;writeFilterLayer(layer);}
    Object sharpenSettings(){return filterLayer()["sharpen"].toObject();}
    void writeSharpen(Object value){auto layer=filterLayer();layer["sharpen"]=value;writeFilterLayer(layer);}
    Object lensSettings(){return filterLayer()["lens"].toObject();}
    void writeLens(Object value){auto layer=filterLayer();layer["lens"]=value;writeFilterLayer(layer);}
    void syncGuideOverlay(){
        auto* canvas=dynamic_cast<NativeCanvas*>(host_.canvas.data());if(!canvas)return;
        if(kind!="Progressive Blur"&&kind!="RGB Split"){canvas->setCameraRawGuides({});return;}
        const auto layer=filterLayer();
        if(kind=="Progressive Blur"){
            canvas->setCameraRawGuides({{readPoint(layer["progressiveStart"],{original.width/2.,original.height*.35}),readPoint(layer["progressiveEnd"],{original.width/2.,double(original.height)})}});
            return;
        }
        if(kind=="RGB Split"&&layer["rgbSplitRadial"].toBool()){
            const auto c=readPoint(layer["rgbSplitCenter"],{original.width/2.,original.height/2.});
            canvas->setCameraRawGuides({{{c.x-12,c.y},{c.x+12,c.y}},{{c.x,c.y-12},{c.x,c.y+12}}});
            return;
        }
        canvas->setCameraRawGuides({});
    }
    void initialize(const QString& requestedKind){
    if(existing){auto it=std::find_if(original.layers.begin(),original.layers.end(),[&](const Layer&l){return l.id==active;});if(it==original.layers.end())throw std::runtime_error("Adjustment layer no longer exists");settings=QJsonDocument::fromJson(QByteArray::fromStdString(it->adjustmentJson)).object();}
    else settings=QJsonDocument::fromJson(QByteArray::fromStdString(!live&&!options.initialAdjustmentJson.empty()?options.initialAdjustmentJson:effects::defaultAdjustmentJson(requestedKind.toStdString()))).object();
    kind=settings["kind"].toString();kind_=kind=="Levels"?Kind::Levels:kind=="Hue/Saturation"?Kind::Hue:Kind::Filter;
    if(kind=="Exposure"&&!settings.contains("exposureSettings"))settings["exposureSettings"]=Object{{"exposure",0},{"offset",0},{"gamma",1}};
    if(kind=="Gradient Map"&&!settings.contains("gradientMapSettings"))settings["gradientMapSettings"]=Object{{"shadows",Object{{"red",0},{"green",0},{"blue",0}}},{"highlights",Object{{"red",1},{"green",1},{"blue",1}}},{"reversed",false}};
    if(kind=="Grain"&&!settings.contains("grainSettings"))settings["grainSettings"]=Object{{"amount",25},{"size",1.5},{"roughness",50},{"seed",0}};
    if(kind=="Color Balance"&&!settings.contains("colorBalanceSettings")){const Object zero{{"cyanRed",0},{"magentaGreen",0},{"yellowBlue",0}};settings["colorBalanceSettings"]=Object{{"shadows",zero},{"midtones",zero},{"highlights",zero}};}
    if(kind=="Black & White"&&!settings.contains("blackWhiteSettings"))settings["blackWhiteSettings"]=Object{{"reds",40},{"yellows",60},{"greens",40},{"cyans",60},{"blues",20},{"magentas",80}};
    if((kind=="Gaussian Blur"||kind=="Motion Blur"||kind=="Add Noise")&&!settings.contains("filterSettings"))settings["filterSettings"]=Object{{"radius",kind=="Gaussian Blur"?8.:0.},{"angle",0},{"distance",kind=="Motion Blur"?16.:0.},{"amount",kind=="Add Noise"?20.:0.},{"gaussian",false},{"monochromatic",false}};
    if((kind=="Progressive Blur"||kind=="Bloom / Glow"||kind=="RGB Split")&&!settings.contains("filterLayerSettings")){
        Object layer{{"progressiveFrom",0},{"progressiveTo",20},{"progressiveRadial",false},{"progressiveInverted",false},{"bloomAmount",40},{"bloomRadius",24},{"rgbSplitDistance",10},{"rgbSplitBlur",0},{"rgbSplitAngle",0},{"rgbSplitRadial",false},{"rgbSplitReach",std::max(1.,std::hypot(original.width,original.height)/2)}};
        if(kind=="Progressive Blur"){layer["progressiveStart"]=jsonPoint({original.width/2.,original.height*.35});layer["progressiveEnd"]=jsonPoint({original.width/2.,double(original.height)});}
        if(kind=="RGB Split")layer["rgbSplitCenter"]=jsonPoint({original.width/2.,original.height/2.});
        settings["filterLayerSettings"]=layer;
    }
    dialog.mayReject=[this]{return !committing_;};dialog.setObjectName("adjustmentDialog");dialog.setWindowTitle(kind);dialog.resize(840,560);
    layout.addWidget(&fields);
    preview.documentWidth=original.width;preview.documentHeight=original.height;preview.setMinimumSize(400,300);preview.setAlignment(Qt::AlignCenter);rightLayout.addWidget(&preview,1);status.setWordWrap(true);rightLayout.addWidget(&status);
    previewEnabled.setObjectName("adjustmentPreviewEnabled");previewEnabled.setChecked(true);rightLayout.addWidget(&previewEnabled);
    // An adjustment layer is compared with its eye, so its preview stays on. Unchecking could only show the settings the panel opened with.
    if(live)previewEnabled.hide();
    rightLayout.addWidget(&buttons);layout.addWidget(&right,1);
    apply=buttons.button(QDialogButtonBox::Apply);apply->setEnabled(false);apply->setDefault(true);buttons.button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    debounce.setSingleShot(true);debounce.setInterval(kind=="Lens Effects"?32:100);
    changed=[this]{++revision;if(watcher.isRunning())previewCancelled->store(true);apply->setEnabled(false);if(!previewEnabled.isChecked()&&host_.preview)host_.preview({});status.setText("Updating preview…");if(kind!="Lens Effects"||!debounce.isActive())debounce.start();};
    QObject::connect(&previewEnabled,&QCheckBox::toggled,&dialog,changed);
    // Dragging a value's name left or right changes it, as in the options bars.
    auto scrubLabel=[](QLabel* name,QAbstractSpinBox* value){name->setMinimumHeight(ui::layer_panel::controlHeight);ui::attachScrub(name,value);};
    auto dropdown=[](const char* name,const QStringList& items){auto* box=new ui::CapsuleDropdown;box->useGlassPopup();box->setObjectName(name);box->addItems(items);return box;};
    // Moves the original value of the row built last, for a name and its slider alike.
    std::function<void(double)> rowDefault;
    // The factory values of a filter adjustment; the stored ones are those the dialog opened on.
    auto factory=[](const char* name,const char* group){return QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson(name))).object()["filterLayerSettings"].toObject()[group].toObject();};
    auto number=[&](const QString&label,double value,double lo,double hi,int decimals,double fallback,std::function<void(double)>setter){
        const int stepDecimals=kind=="Grain"?(label=="Size"?1:0):kind=="Hue/Saturation"?0:kind=="Levels"&&label!="Gamma"?0:decimals;
        auto*spin=new ui::PropertyNumber;ui::styleAsPanelNumberField(spin);spin->setSingleStep(std::pow(10.,-stepDecimals));spin->setRange(lo,hi);spin->setDecimals(decimals);spin->setValue(value);spin->setAccessibleName(label);
        if(kind=="Sharpen")spin->setSuffix(label=="Amount"?" %":" px");
        else if(kind=="Reduce Noise")spin->setSuffix(" %");
        const bool filterLike=kind=="Sharpen"||kind=="Reduce Noise"||kind=="Lens Effects"||kind=="Tonal Contrast"||kind=="Vignette"||kind=="Progressive Blur"||kind=="Bloom / Glow"||kind=="RGB Split";
        if(kind!="Levels"){
            auto* row=new QWidget;auto* rowLayout=new QHBoxLayout(row);rowLayout->setContentsMargins(0,0,0,0);auto* slider=new ui::OptionSlider(Qt::Horizontal);slider->setRange(0,10000);slider->setAccessibleName(label+" slider");
            // The blur and noise ranges start at zero, so their logarithmic scale is shifted by one.
            const bool shifted=kind=="Gaussian Blur"||kind=="Motion Blur"||kind=="Add Noise";const double shift=shifted&&label!="Angle"?1:0;
            const bool logarithmic=shift>0||(filterLike?((label=="Radius"||label=="Distance"||label=="Amount")&&lo>0):(label=="Gamma"||label=="Size"));const double first=logarithmic?std::log(lo+shift):lo,last=logarithmic?std::log(hi+shift):hi;
            auto position=[first,last,logarithmic,shift](double v){return int(std::lround(((logarithmic?std::log(v+shift):v)-first)/(last-first)*10000));};
            slider->setValue(position(spin->value()));rowDefault=[spin,slider,position](double v){slider->setDefaultValue(position(v));ui::setScrubDefault(spin,v);};rowDefault(fallback);slider->setMinimumWidth(170);rowLayout->addWidget(slider,1);rowLayout->addWidget(spin);form.addRow(label,row);scrubLabel(qobject_cast<QLabel*>(form.labelForField(row)),spin);
            if(kind=="Hue/Saturation"){
                const auto stops=label=="Hue"?"stop:0 #db6868, stop:0.17 #d5c46b, stop:0.33 #7bb878, stop:0.5 #6bbcc3, stop:0.67 #738cda, stop:0.83 #c879c5, stop:1 #db6868":label=="Saturation"?"stop:0 #777b84, stop:1 #629ee9":"stop:0 #17181c, stop:1 #edf0f4";
                slider->setStyleSheet(QString("QSlider::groove:horizontal { height: 6px; border-radius: 3px; background: qlineargradient(x1:0,y1:0,x2:1,y2:0,%1); } QSlider::sub-page:horizontal { background: transparent; }").arg(stops));
            }
            QObject::connect(slider,&QSlider::valueChanged,&dialog,[spin,first,last,logarithmic,shift,stepDecimals](int v){const double normalized=first+(last-first)*v/10000.;const double factor=std::pow(10.,stepDecimals);spin->setValue(std::round((logarithmic?std::exp(normalized)-shift:normalized)*factor)/factor);});
            QObject::connect(spin,&QDoubleSpinBox::valueChanged,&dialog,[slider,position](double v){QSignalBlocker block(slider);slider->setValue(position(v));});
        }else{form.addRow(label,spin);ui::setScrubDefault(spin,fallback);}
        QObject::connect(spin,&QDoubleSpinBox::valueChanged,&dialog,[&,setter](double v){if(loadingSettings_)return;setter(v);changed();});return spin;};
    auto flag=[&](const QString&label,bool value,std::function<void(bool)>setter){auto*box=new QCheckBox(label);box->setChecked(value);form.addRow(box);QObject::connect(box,&QCheckBox::toggled,&dialog,[&,setter](bool v){if(loadingSettings_)return;setter(v);changed();});return box;};
    auto property=[&](const QString&group,const QString&key,const QString&label,double fallback,double lo,double hi,int decimals){auto* spin=number(label,settings[group].toObject().value(key).toDouble(fallback),lo,hi,decimals,fallback,[&,group,key](double v){auto o=settings[group].toObject();o[key]=v;settings[group]=o;});reloadControls.push_back([this,spin,group,key,fallback]{spin->setValue(settings[group].toObject().value(key).toDouble(fallback));});return spin;};
    if(kind=="Exposure"){
        property("exposureSettings","exposure","Exposure",0,-20,20,2);property("exposureSettings","offset","Offset",0,-.5,.5,4);property("exposureSettings","gamma","Gamma",1,.01,9.99,2);
    }else if(kind=="Lens Effects"){
        const QStringList modes{"Anamorphic Flare","Starburst","Mist","Prism","Bokeh"};
        auto* mode=dropdown("lensEffectMode",modes);
        mode->setCurrentText(lensSettings()["effect"].toString());form.addRow("Effect",mode);
        QObject::connect(mode,&QComboBox::currentTextChanged,&dialog,[this](const QString& value){auto v=lensSettings();v["effect"]=value;writeLens(v);changed();});
        std::array<std::pair<int,int>,5> rows{};
        auto add=[&](int group,const char* key,const char* label,double lo,double hi,int decimals){
            if(rows[group].first==0)rows[group].first=form.rowCount();
            const QString field=key;const auto value=lensSettings()[field].toDouble();
            auto* spin=number(label,value,lo,hi,decimals,factory("Lens Effects","lens")[field].toDouble(),[this,field](double next){auto v=lensSettings();v[field]=next;writeLens(v);});
            reloadControls.push_back([this,spin,field]{spin->setValue(lensSettings()[field].toDouble());});
            rows[group].second=form.rowCount();
        };
        add(0,"threshold","Threshold",50,100,1);add(0,"flareAmount","Strength",0,100,1);add(0,"flareLength","Length",1,100,1);add(0,"flareBlue","Blue",0,100,1);
        add(1,"threshold","Threshold",50,100,1);add(1,"starAmount","Star strength",0,100,1);add(1,"starLength","Star length",2,40,1);add(1,"starAngle","Star angle",-180,180,1);
        auto* points=dropdown("lensStarPoints",{"4","6","8","12","14"});points->setCurrentText(QString::number(lensSettings()["starPoints"].toInt()));form.addRow("Points",points);rows[1].second=form.rowCount();
        QObject::connect(points,&QComboBox::currentTextChanged,&dialog,[this](const QString& value){auto v=lensSettings();v["starPoints"]=value.toInt();writeLens(v);changed();});
        add(2,"mistStrength","Mist strength",0,100,1);add(2,"mistSize","Size",0,100,1);
        add(3,"prismAmount","Prism strength",0,100,1);add(3,"prismCopies","Copies",1,8,0);add(3,"prismOffset","Offset",0,50,1);add(3,"prismAngle","Prism angle",-180,180,1);add(3,"prismBlur","Blur",0,100,1);
        flag("Both ways",lensSettings()["prismBothWays"].toBool(),[this](bool value){auto v=lensSettings();v["prismBothWays"]=value;writeLens(v);});rows[3].second=form.rowCount();
        add(4,"bokehRadius","Radius",.5,6,1);add(4,"bokehBrightness","Brightness",0,100,1);add(4,"bokehRing","Ring",0,100,1);
        auto* shape=dropdown("lensBokehShape",{"Round","Hexagon","Oval","Cat's Eye"});shape->setCurrentText(lensSettings()["bokehShape"].toString());form.addRow("Shape",shape);rows[4].second=form.rowCount();
        QObject::connect(shape,&QComboBox::currentTextChanged,&dialog,[this](const QString& value){auto v=lensSettings();v["bokehShape"]=value;writeLens(v);changed();});
        auto show=[this,rows](int current){for(int group=0;group<5;++group)for(int row=rows[group].first;row<rows[group].second;++row)form.setRowVisible(row,group==current);};
        show(mode->currentIndex());QObject::connect(mode,&QComboBox::currentIndexChanged,&dialog,show);
    }else if(kind=="Sharpen"){
        for(const auto& item:std::array<std::pair<const char*,const char*>,2>{{{"amount","Amount"},{"radius","Radius"}}}){
            const QString key=item.first,label=item.second;const bool radius=key=="radius";const double fallback=radius?1:100;
            auto* spin=number(label,sharpenSettings()[key].toDouble(fallback),radius?.1:0,radius?20:300,radius?1:0,fallback,[this,key](double value){auto v=sharpenSettings();v[key]=value;writeSharpen(v);});
            reloadControls.push_back([this,spin,key,fallback]{spin->setValue(sharpenSettings()[key].toDouble(fallback));});
        }
    }else if(kind=="Reduce Noise"){
        for(const auto& item:std::array<std::pair<const char*,const char*>,3>{{{"strength","Strength"},{"details","Preserve Details"},{"color","Color Noise"}}}){
            const QString key=item.first,label=item.second;
            auto* spin=number(label,noiseSettings()[key].toDouble(50),0,100,0,50,[this,key](double value){auto v=noiseSettings();v[key]=value;writeNoise(v);});
            reloadControls.push_back([this,spin,key]{spin->setValue(noiseSettings()[key].toDouble(50));});
        }
    }else if(kind=="Tonal Contrast"){
        const auto values=tonalSettings();
        for(const auto& item:std::array<std::pair<const char*,const char*>,5>{{{"amount","Amount"},{"radius","Radius"},{"shadows","Shadows"},{"midtones","Midtones"},{"highlights","Highlights"}}}){
            const QString key=item.first,label=item.second;const double fallback=factory("Tonal Contrast","tonal")[key].toDouble();
            auto* spin=number(label,values[key].toDouble(),key=="radius"?1:key=="amount"?0:-100,100,1,fallback,[this,key](double value){auto v=tonalSettings();v[key]=value;writeTonal(v);});
            reloadControls.push_back([this,spin,key]{spin->setValue(tonalSettings()[key].toDouble());});
        }
    }else if(kind=="Vignette"){
        const auto values=vignetteSettings();
        for(const auto& item:std::array<std::pair<const char*,const char*>,5>{{{"amount","Amount"},{"midpoint","Midpoint"},{"roundness","Roundness"},{"feather","Feather"},{"highlights","Highlights"}}}){
            const QString key=item.first,label=item.second;const double fallback=factory("Vignette","vignette")[key].toDouble();
            auto* spin=number(label,values[key].toDouble(),key=="roundness"?-100:0,100,1,fallback,[this,key](double value){auto v=vignetteSettings();v[key]=value;writeVignette(v);});
            reloadControls.push_back([this,spin,key]{spin->setValue(vignetteSettings()[key].toDouble());});
        }
        auto* color=new ui::ColorWell;color->setObjectName("vignetteColor");color->setAccessibleName("Vignette color");color->setFixedSize(color->sizeHint());
        auto update=[this,color]{auto c=vignetteSettings()["color"].toObject();const auto shown=QColor::fromRgbF(c["red"].toDouble(),c["green"].toDouble(),c["blue"].toDouble());color->setColor(shown);color->setToolTip(shown.name());color->setAccessibleDescription(shown.name());};
        update();reloadControls.push_back(update);form.addRow("Color",color);
        QObject::connect(color,&QAbstractButton::clicked,&dialog,[this,update]{
            const auto c=vignetteSettings()["color"].toObject();
            auto store=[owner=QPointer<AdjustmentPanel>(this),update](effects_tools::PaletteColor color){if(!owner||owner->closed_||owner->committing_)return;auto v=owner->vignetteSettings();v["color"]=Object{{"red",color.red},{"green",color.green},{"blue",color.blue}};owner->writeVignette(v);update();owner->changed();};
            chooseColor(QColor::fromRgbF(c["red"].toDouble(),c["green"].toDouble(),c["blue"].toDouble()),"Vignette Color",[store,c](const std::optional<QColor>& picked){if(picked)store({picked->redF(),picked->greenF(),picked->blueF()});else store({c["red"].toDouble(),c["green"].toDouble(),c["blue"].toDouble()});});
        });
    }else if(kind=="Grain"){
        property("grainSettings","amount","Amount",25,0,100,1);property("grainSettings","size","Size",1.5,.5,20,2);property("grainSettings","roughness","Roughness",50,0,100,1);
    }else if(kind=="Color Balance"){
        // Mirrors the reference layout: Color Levels readouts, three opposing sliders, and a tone selector.
        const QStringList channelKeys{"cyanRed","magentaGreen","yellowBlue"};
        const QStringList leftLabels{"Cyan","Magenta","Yellow"},rightLabels{"Red","Green","Blue"};
        auto write=[this](const QString& channel,double value){auto group=settings["colorBalanceSettings"].toObject();auto band=group[balanceTone].toObject();band[channel]=value;group[balanceTone]=band;settings["colorBalanceSettings"]=group;};
        auto* levels=new QWidget;auto* levelsLayout=new QHBoxLayout(levels);levelsLayout->setContentsMargins(0,0,0,0);
        levelsLayout->addWidget(new QLabel("Color Levels:"));
        std::array<QSpinBox*,3> levelBoxes{};std::array<ui::TrackSlider*,3> sliders{};
        auto* sliderArea=new QWidget;auto* grid=new QGridLayout(sliderArea);grid->setContentsMargins(0,10,0,0);grid->setVerticalSpacing(10);
        for(int i=0;i<3;++i){
            const QString pairName=leftLabels[i]+"-"+rightLabels[i];
            levelBoxes[size_t(i)]=new QSpinBox;levelBoxes[size_t(i)]->setRange(-100,100);levelBoxes[size_t(i)]->setObjectName(QString("colorLevel%1").arg(i));levelBoxes[size_t(i)]->setAccessibleName(pairName+" value");ui::styleAsPanelNumberField(levelBoxes[size_t(i)]);levelsLayout->addWidget(levelBoxes[size_t(i)]);
            sliders[size_t(i)]=new ui::OptionSlider(Qt::Horizontal);sliders[size_t(i)]->setRange(-100,100);sliders[size_t(i)]->setDefaultValue(0);ui::setScrubDefault(levelBoxes[size_t(i)],0);sliders[size_t(i)]->setObjectName(QString("colorBalanceSlider%1").arg(i));sliders[size_t(i)]->setAccessibleName(pairName+" slider");
            // Same muted palette as the Hue/Saturation sliders.
            const char* gradient[]{"#6bbcc3, stop:1 #db6868","#c879c5, stop:1 #7bb878","#d5c46b, stop:1 #738cda"};
            sliders[size_t(i)]->setStyleSheet(QString("QSlider::groove:horizontal { height: 6px; border-radius: 3px; background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 %1); } QSlider::sub-page:horizontal { background: transparent; }").arg(gradient[i]));
            auto* leftName=new QLabel(leftLabels[i]);auto* rightName=new QLabel(rightLabels[i]);scrubLabel(leftName,levelBoxes[size_t(i)]);scrubLabel(rightName,levelBoxes[size_t(i)]);
            grid->addWidget(leftName,i,0);grid->addWidget(sliders[size_t(i)],i,1);grid->addWidget(rightName,i,2);
        }
        levelsLayout->addStretch();
        auto sync=[this,levelBoxes,sliders,channelKeys]{
            const auto values=settings["colorBalanceSettings"].toObject()[balanceTone].toObject();
            for(size_t i=0;i<3;++i){const int value=int(std::lround(values.value(channelKeys[int(i)]).toDouble()));QSignalBlocker spin(levelBoxes[i]),slider(sliders[i]);levelBoxes[i]->setValue(value);sliders[i]->setValue(value);}
        };
        for(int i=0;i<3;++i){
            const QString channel=channelKeys[i];
            QObject::connect(sliders[size_t(i)],&QSlider::valueChanged,&dialog,[&,write,sync,channel](int value){if(loadingSettings_)return;write(channel,value);sync();changed();});
            QObject::connect(levelBoxes[size_t(i)],&QSpinBox::valueChanged,&dialog,[&,write,sync,channel](int value){if(loadingSettings_)return;write(channel,value);sync();changed();});
        }
        const QStringList toneKeys{"shadows","midtones","highlights"};
        auto* tones=new ui::SegmentedControl({"Shadows","Midtones","Highlights"});tones->setObjectName("colorBalanceTone");tones->setAccessibleName("Tone balance");
        for(int i=0;i<3;++i)tones->segment(i)->setObjectName("colorBalanceTone_"+toneKeys[i]);
        tones->setCurrentIndex(int(toneKeys.indexOf(balanceTone)));tones->changed=[this,sync,toneKeys](int index){balanceTone=toneKeys[index];sync();};
        auto* toneRow=new QWidget;auto* toneLayout=new QVBoxLayout(toneRow);toneLayout->setContentsMargins(0,4,0,0);toneLayout->setSpacing(6);toneLayout->addWidget(ui::makeCaption("Tone Balance"));toneLayout->addWidget(tones,0,Qt::AlignHCenter);
        form.addRow(levels);form.addRow(sliderArea);form.addRow(toneRow);
        reloadControls.push_back(sync);sync();
    }else if(kind=="Black & White"){
        property("blackWhiteSettings","reds","Reds",40,-200,300,0);property("blackWhiteSettings","yellows","Yellows",60,-200,300,0);property("blackWhiteSettings","greens","Greens",40,-200,300,0);
        property("blackWhiteSettings","cyans","Cyans",60,-200,300,0);property("blackWhiteSettings","blues","Blues",20,-200,300,0);property("blackWhiteSettings","magentas","Magentas",80,-200,300,0);
    }else if(kind=="Gradient Map"){
        for(const QString key:{"shadows","highlights"}){const QString name=key=="shadows"?"Shadows":"Highlights";auto*button=new ui::ColorWell;button->setObjectName("gradientMap"+name);button->setAccessibleName(name+" color");button->setFixedSize(button->sizeHint());auto* hex=ui::makeCaption({});auto update=[&,button,hex,key]{auto c=settings["gradientMapSettings"].toObject()[key].toObject();const auto shown=QColor::fromRgbF(c["red"].toDouble(key=="highlights"),c["green"].toDouble(key=="highlights"),c["blue"].toDouble(key=="highlights"));button->setColor(shown);hex->setText(shown.name());button->setToolTip(shown.name());button->setAccessibleDescription(shown.name());};update();reloadControls.push_back(update);
            auto* colorRow=new QWidget;auto* colorLayout=new QHBoxLayout(colorRow);colorLayout->setContentsMargins(0,0,0,0);colorLayout->setSpacing(10);colorLayout->addWidget(button);colorLayout->addWidget(hex,1);form.addRow(name,colorRow);form.labelForField(colorRow)->setMinimumHeight(ui::layer_panel::controlHeight);
            QObject::connect(button,&QAbstractButton::clicked,&dialog,[this,button,key,update]{const auto c=settings["gradientMapSettings"].toObject()[key].toObject();
                chooseColor(button->color(),key=="highlights"?"Highlights Color":"Shadows Color",[owner=QPointer<AdjustmentPanel>(this),key,update,c](const std::optional<QColor>& picked){if(!owner||owner->closed_||owner->committing_)return;auto next=owner->settings["gradientMapSettings"].toObject();const auto value=picked?Object{{"red",picked->redF()},{"green",picked->greenF()},{"blue",picked->blueF()}}:c;if(next[key].toObject()==value)return;next[key]=value;owner->settings["gradientMapSettings"]=next;update();owner->changed();});});}
        auto* reverse=flag("Reverse",settings["gradientMapSettings"].toObject()["reversed"].toBool(),[&](bool v){auto o=settings["gradientMapSettings"].toObject();o["reversed"]=v;settings["gradientMapSettings"]=o;});reloadControls.push_back([this,reverse]{reverse->setChecked(settings["gradientMapSettings"].toObject()["reversed"].toBool());});
    }else if(kind=="Levels"){
        auto* channel=dropdown("levelsChannel",{"RGB","Red","Green","Blue"});channel->setAccessibleName("Channel");
        auto* reset=new QPushButton("Reset");reset->setObjectName("levelsReset");reset->setAccessibleName("Reset Levels");
        auto* channelRow=new QWidget;auto* channelLayout=new QHBoxLayout(channelRow);channelLayout->setContentsMargins(0,0,0,0);channelLayout->addWidget(channel);channelLayout->addStretch();channelLayout->addWidget(reset);
        form.addRow("Channel",channelRow);form.labelForField(channelRow)->setMinimumHeight(ui::layer_panel::controlHeight);
        auto* controls=new LevelsAdvancedControls;levelsControls=controls;controls->setAdjustmentJson(encoded(settings));form.addRow(controls);
        std::array<QDoubleSpinBox*,5> values{};const QStringList labels{"Input black","Gamma","Input white","Output black","Output white"};
        const auto neutral=effects_tools::levelsFromAdjustmentJson(effects::defaultAdjustmentJson("Levels")).ranges[0];
        const double originals[]{neutral.black,neutral.gamma,neutral.white,neutral.outputBlack,neutral.outputWhite};
        for(int i=0;i<5;++i){values[size_t(i)]=number(labels[i],originals[i],i==1?.1:0,i==1?9.99:255,i==1?2:1,originals[i],[&,controls,i](double value){auto typed=effects_tools::levelsFromAdjustmentJson(encoded(settings));auto& range=typed.ranges[size_t(typed.channel)];double* fields[]{&range.black,&range.gamma,&range.white,&range.outputBlack,&range.outputWhite};*fields[i]=value;settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withLevelsSettings(encoded(settings),typed))).object();controls->setAdjustmentJson(encoded(settings));});values[size_t(i)]->setObjectName(QString("levelsValue%1").arg(i));}
        for(auto* value:values){auto row=form.takeRow(value);if(row.labelItem)delete row.labelItem->widget();delete row.labelItem;delete row.fieldItem;}
        for(int startIndex:{0,3}){
            auto* row=new QWidget;auto* columns=new QHBoxLayout(row);columns->setContentsMargins(0,0,0,0);columns->setSpacing(12);
            for(int i=startIndex;i<(startIndex==0?3:5);++i){auto* column=new QVBoxLayout;column->setSpacing(5);auto* label=ui::makeCaption(labels[i]);scrubLabel(label,values[size_t(i)]);values[size_t(i)]->setMaximumWidth(QWIDGETSIZE_MAX);column->addWidget(label);column->addWidget(values[size_t(i)]);columns->addLayout(column,1);}
            form.addRow(row);
        }
        auto load=[&,channel,values,controls]{auto typed=effects_tools::levelsFromAdjustmentJson(encoded(settings));QSignalBlocker block(channel);channel->setCurrentIndex(int(typed.channel));auto range=typed.ranges[size_t(typed.channel)].normalized();const double inputs[]{range.black,range.gamma,range.white,range.outputBlack,range.outputWhite};for(int i=0;i<5;++i){QSignalBlocker spin(values[size_t(i)]);values[size_t(i)]->setValue(inputs[i]);}controls->setAdjustmentJson(encoded(settings));};load();reloadControls.push_back(load);
        QObject::connect(channel,&QComboBox::currentIndexChanged,&dialog,[&,channel,load]{auto typed=effects_tools::levelsFromAdjustmentJson(encoded(settings));typed.channel=effects_tools::LevelsChannel(channel->currentIndex());settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withLevelsSettings(encoded(settings),typed))).object();load();changed();});
        for(auto* spin:values)QObject::connect(spin,&QDoubleSpinBox::valueChanged,&dialog,[load]{load();});
        controls->onChanged=[&,load](const std::string& json){settings=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();load();changed();};
        QObject::connect(reset,&QPushButton::clicked,&dialog,[&,load]{settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withLevelsSettings(encoded(settings),{}))).object();load();changed();});
        auto sample=std::make_shared<HistogramResult>();
        controls->onSampleModeChanged=[&](auto mode){preview.setCursor(mode?Qt::CrossCursor:Qt::ArrowCursor);};
        preview.onClick=[&,controls,sample](Point point){if(!controls->sampleMode())return;try{auto rgb=sample->composite?sampleDocumentOriginalRGB(*sample->composite,point):sample->sample?effects_tools::sampleOriginalRGB(*sample->sample,sample->transform,point,original.width,original.height):std::nullopt;if(rgb)controls->applySample(*rgb);}catch(const std::exception& error){status.setText(error.what());}};
        QObject::connect(&histogramWatcher,&QFutureWatcher<HistogramResult>::finished,&dialog,[&,controls,sample]{if(closing){retire();return;}*sample=histogramWatcher.result();if(!sample->error.isEmpty()){status.setText(sample->error);return;}controls->setHistogram(sample->bins);});
        histogramWatcher.setFuture(QtConcurrent::run([original=original,active=active,live=live,existing=existing,insertedId=insertedId,histogramCancelled=histogramCancelled]{HistogramResult result;try{result.transform={0,0,double(original.width),double(original.height)};auto found=std::find_if(original.layers.begin(),original.layers.end(),[&](const Layer& layer){return layer.id==active;});if(!live){if(found==original.layers.end()||!found->raster)throw std::runtime_error("Select an image layer");result.sample=found->raster;result.transform=found->transform;result.bins=levelsPreviewHistogram(*result.sample,result.transform,original,[histogramCancelled]{return histogramCancelled->load();}).bins;}else{result.composite=std::make_shared<const Document>(levelsInput(original,active,existing,insertedId));result.bins=documentLevelsPreviewHistogram(*result.composite,[histogramCancelled]{return histogramCancelled->load();});}}catch(const std::exception& error){result.error=error.what();}return result;}));
    }else if(kind=="Curves"){
        auto* channel=dropdown("curvesChannel",{"RGB","Red","Green","Blue"});channel->setCurrentIndex(int(effects_tools::curvesFromAdjustmentJson(encoded(settings)).channel));form.addRow("Channel",channel);form.labelForField(channel)->setMinimumHeight(ui::layer_panel::controlHeight);
        auto* controls=new CurvesAdvancedControls;controls->setAdjustmentJson(encoded(settings));form.addRow(controls);
        reloadControls.push_back([this,channel,controls]{QSignalBlocker block(channel);channel->setCurrentIndex(int(effects_tools::curvesFromAdjustmentJson(encoded(settings)).channel));controls->setAdjustmentJson(encoded(settings));});
        controls->onChanged=[&](const std::string& json){settings=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();changed();};
        QObject::connect(channel,&QComboBox::currentIndexChanged,&dialog,[&,channel,controls]{auto typed=effects_tools::curvesFromAdjustmentJson(encoded(settings));typed.channel=effects_tools::LevelsChannel(channel->currentIndex());settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withCurvesSettings(encoded(settings),typed))).object();controls->setAdjustmentJson(encoded(settings));changed();});
    }else if(kind=="Hue/Saturation"){
        settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withHueSettings(encoded(settings),effects_tools::hueFromAdjustmentJson(encoded(settings))))).object();
        auto* range=dropdown("hueRange",{"Master","Reds","Yellows","Greens","Cyans","Blues","Magentas"});form.addRow("Range",range);form.labelForField(range)->setMinimumHeight(ui::layer_panel::controlHeight);
        auto* controls=new HueAdvancedControls;hueControls=controls;controls->setAdjustmentJson(encoded(settings));
        std::array<QDoubleSpinBox*,3> spins{};std::array<std::function<void(double)>,3> hueDefaults;const QStringList labels{"Hue","Saturation","Lightness"};
        for(int i=0;i<3;++i){spins[size_t(i)]=number(labels[i],0,i==0?-180:-100,i==0?180:100,1,0,[&,controls,i](double value){auto typed=effects_tools::hueFromAdjustmentJson(encoded(settings));auto& adjustment=typed.adjustments[size_t(typed.range)];if(i==0)adjustment.hue=value;else if(i==1)adjustment.saturation=value;else adjustment.lightness=value;settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withHueSettings(encoded(settings),typed))).object();controls->setAdjustmentJson(encoded(settings));});spins[size_t(i)]->setObjectName(QString("hueValue%1").arg(i));hueDefaults[size_t(i)]=rowDefault;}
        form.addRow(controls);auto* outside=new QCheckBox("Apply outside this range instead");outside->setObjectName("hueInvertRange");form.addRow(outside);auto* colorize=new QCheckBox("Colorize");colorize->setObjectName("hueColorize");form.addRow(colorize);
        auto load=[&,range,controls,spins,hueDefaults,outside,colorize]{auto typed=effects_tools::hueFromAdjustmentJson(encoded(settings));const auto start=(typed.colorize?effects_tools::HueSettings::colorizeStart():effects_tools::HueSettings{}).adjustments[0];const double originals[]{start.hue,start.saturation,start.lightness};for(size_t i=0;i<3;++i)hueDefaults[i](originals[i]);QSignalBlocker rangeBlock(range),outsideBlock(outside),colorizeBlock(colorize);range->setCurrentIndex(int(typed.range));range->setEnabled(!typed.colorize);outside->setChecked(typed.invertRange);outside->setVisible(typed.range!=effects_tools::ColorRange::Master&&!typed.colorize);colorize->setChecked(typed.colorize);auto value=typed.adjustments[size_t(typed.range)];double inputs[]{value.hue,value.saturation,value.lightness};for(int i=0;i<3;++i){QSignalBlocker spin(spins[size_t(i)]);spins[size_t(i)]->setRange(i==0?(typed.colorize?0:-180):i==1&&typed.colorize?0:-100,i==0?(typed.colorize?360:180):100);spins[size_t(i)]->setValue(inputs[i]);}controls->setAdjustmentJson(encoded(settings));};load();reloadControls.push_back(load);
        auto store=[&,load](const effects_tools::HueSettings& typed){settings=QJsonDocument::fromJson(QByteArray::fromStdString(effects_tools::withHueSettings(encoded(settings),typed))).object();load();changed();};
        QObject::connect(range,&QComboBox::currentIndexChanged,&dialog,[&,range,store]{auto typed=effects_tools::hueFromAdjustmentJson(encoded(settings));typed.range=effects_tools::ColorRange(range->currentIndex());store(typed);});
        QObject::connect(outside,&QCheckBox::toggled,&dialog,[&,store](bool value){auto typed=effects_tools::hueFromAdjustmentJson(encoded(settings));typed.invertRange=value;store(typed);});
        QObject::connect(colorize,&QCheckBox::toggled,&dialog,[store](bool value){store(value?effects_tools::HueSettings::colorizeStart():effects_tools::HueSettings{});});
        auto* reset=new QPushButton("Reset Hue/Saturation");reset->setObjectName("hueReset");form.addRow(reset);QObject::connect(reset,&QPushButton::clicked,&dialog,[&,store]{store(effects_tools::hueFromAdjustmentJson(encoded(settings)).colorize?effects_tools::HueSettings::colorizeStart():effects_tools::HueSettings{});});
        controls->onChanged=[&,load](const std::string& json){settings=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();load();changed();};
        auto cursor=[&,controls]{preview.setCursor(controls->sampleMode()||controls->targeting()?Qt::CrossCursor:Qt::ArrowCursor);};controls->onSampleModeChanged=[cursor](auto){cursor();};controls->onTargetingChanged=[cursor](bool){cursor();};
        auto colorAt=[&](Point point)->std::optional<effects_tools::PaletteColor>{try{if(host_.sampleComposite)return host_.sampleComposite(point);return effects_tools::sampleCompositeColor(previewEnabled.isChecked()&&completed?completed->document:original,point,SoftwareRenderer());}catch(const std::exception& error){status.setText(error.what());return {};}};
        preview.onClick=[controls,colorAt](Point point){if(controls->sampleMode())if(auto color=colorAt(point))controls->applySample(*color);};
        preview.onBeginDrag=[controls,colorAt](Point point){if(!controls->targeting())return false;if(auto color=colorAt(point))return controls->beginTarget(*color);return false;};
        preview.onDrag=[controls](double delta,bool hue){controls->dragTarget(delta,hue);};preview.onEndDrag=[controls]{controls->endTarget();};
    }else if(kind=="Gaussian Blur"){
        property("filterSettings","radius","Radius",8,0,250,1);
    }else if(kind=="Motion Blur"){
        property("filterSettings","angle","Angle",0,-90,90,1);property("filterSettings","distance","Distance",16,0,2000,1);
    }else if(kind=="Add Noise"){
        property("filterSettings","amount","Amount",20,0,400,1);
        auto* gaussian=flag("Gaussian",settings["filterSettings"].toObject()["gaussian"].toBool(),[&](bool v){auto o=settings["filterSettings"].toObject();o["gaussian"]=v;settings["filterSettings"]=o;});
        auto* mono=flag("Monochromatic",settings["filterSettings"].toObject()["monochromatic"].toBool(),[&](bool v){auto o=settings["filterSettings"].toObject();o["monochromatic"]=v;settings["filterSettings"]=o;});
        reloadControls.push_back([this,gaussian,mono]{const auto o=settings["filterSettings"].toObject();gaussian->setChecked(o["gaussian"].toBool());mono->setChecked(o["monochromatic"].toBool());});
    }else if(kind=="Progressive Blur"||kind=="Bloom / Glow"||kind=="RGB Split"){
        auto layer=filterLayer();
        if(kind=="Progressive Blur"){
            property("filterLayerSettings","progressiveFrom","From",0,0,250,1);property("filterLayerSettings","progressiveTo","To",20,0,250,1);
            auto* radial=flag("Radial",layer["progressiveRadial"].toBool(),[&](bool v){auto o=filterLayer();o["progressiveRadial"]=v;writeFilterLayer(o);syncGuideOverlay();});
            auto* invert=flag("Invert",layer["progressiveInverted"].toBool(),[&](bool v){auto o=filterLayer();o["progressiveInverted"]=v;writeFilterLayer(o);});
            reloadControls.push_back([this,radial,invert]{const auto o=filterLayer();radial->setChecked(o["progressiveRadial"].toBool());invert->setChecked(o["progressiveInverted"].toBool());syncGuideOverlay();});
        }else if(kind=="Bloom / Glow"){
            property("filterLayerSettings","bloomAmount","Amount",40,0,100,1);property("filterLayerSettings","bloomRadius","Radius",24,1,150,1);
        }else{
            property("filterLayerSettings","rgbSplitDistance","Distance",10,0,200,1);property("filterLayerSettings","rgbSplitBlur","Blur",0,0,400,1);property("filterLayerSettings","rgbSplitAngle","Angle",0,-180,180,1);
            auto* radial=flag("Radial",layer["rgbSplitRadial"].toBool(),[&](bool v){auto o=filterLayer();o["rgbSplitRadial"]=v;writeFilterLayer(o);syncGuideOverlay();});
            radial->setObjectName("rgbSplitRadial");
            reloadControls.push_back([this,radial]{radial->setChecked(filterLayer()["rgbSplitRadial"].toBool());syncGuideOverlay();});
        }
        syncGuideOverlay();
    }
    for(auto* button:fields.findChildren<QPushButton*>())ui::markDialogPill(button);
    ui::markDialogPill(apply,true);ui::markDialogPill(buttons.button(QDialogButtonBox::Cancel));
    start=[this]{if(closing)return;if(watcher.isRunning()){pending=true;previewCancelled->store(true);return;}pending=false;previewCancelled=std::make_shared<std::atomic_bool>(false);runningRevision=revision;const auto json=encoded(settings);const bool showPreview=previewEnabled.isChecked(),full=committing_,thumbnail=(kind!="Lens Effects"&&kind!="Reduce Noise")||modal;status.setText(full?"Applying adjustment…":"Updating preview…");watcher.setFuture(QtConcurrent::run([original=original,active=active,json,live=live,existing=existing,insertedId=insertedId,showPreview,full,thumbnail,previewCancelled=previewCancelled]{return makePreview(original,active,json,live,existing,insertedId,showPreview,full,thumbnail,[previewCancelled]{return previewCancelled->load();});}));};
    QObject::connect(&debounce,&QTimer::timeout,&dialog,start);
    QObject::connect(&watcher,&QFutureWatcher<PreviewResult>::finished,&dialog,[&]{if(closing){retire();return;}auto result=watcher.result();if(pending||runningRevision!=revision){start();return;}if(!result.error.isEmpty()){status.setText(result.error);apply->setEnabled(false);if(result.full){if(host_.error)host_.error(result.error);committing_=false;dialog.reject();}return;}completed=std::move(result.value);if(host_.valid&&!host_.valid()){committing_=false;cancel();return;}if(result.full){dialog.accept();return;}if(host_.preview)host_.preview(previewEnabled.isChecked()?std::make_shared<const Document>(completed->document):nullptr);preview.setPixmap(QPixmap::fromImage(result.image));status.setText(previewEnabled.isChecked()?"":"Original image");apply->setEnabled(true);});
    QObject::connect(apply,&QPushButton::clicked,&dialog,[&]{
        if(host_.valid&&!host_.valid()){cancel();return;}
        if(colorWindow_)colorWindow_->accept();
        if(!live){
            const auto exposure=settings["exposureSettings"].toObject(),grain=settings["grainSettings"].toObject();
            if((kind=="Exposure"&&exposure.value("exposure").toDouble()==0&&exposure.value("offset").toDouble()==0&&exposure.value("gamma").toDouble(1)==1)||(kind=="Grain"&&grain.value("amount").toDouble(25)==0)){dialog.reject();return;}
            const auto layer=settings["filterLayerSettings"].toObject();
            if((kind=="Progressive Blur"&&layer.value("progressiveFrom").toDouble()==0&&layer.value("progressiveTo").toDouble()==0)||(kind=="Bloom / Glow"&&layer.value("bloomAmount").toDouble()==0)||(kind=="RGB Split"&&layer.value("rgbSplitDistance").toDouble()==0&&layer.value("rgbSplitBlur").toDouble()==0)){dialog.reject();return;}
            if(options.onApply)options.onApply(encoded(settings));
        }
        committing_=true;apply->setEnabled(false);buttons.button(QDialogButtonBox::Cancel)->setEnabled(false);fields.setEnabled(false);previewEnabled.setEnabled(false);debounce.stop();
        if(host_.preview)host_.preview(previewEnabled.isChecked()&&completed?std::make_shared<const Document>(completed->document):nullptr);
        start();
    });QObject::connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(&dialog,&QDialog::finished,this,[this](int answer){finish(answer);});
    if(modal){dialog.setWindowModality(Qt::WindowModal);}else{
        dialog.setWindowFlags(Qt::Tool|Qt::WindowTitleHint|Qt::WindowCloseButtonHint);dialog.setWindowModality(Qt::NonModal);preview.hide();
        layout.setDirection(QBoxLayout::TopToBottom);layout.setContentsMargins(18,16,18,16);layout.setSpacing(12);layout.setStretch(1,0);
        fields.setMinimumWidth(360);form.setContentsMargins(0,0,0,0);form.setVerticalSpacing(12);form.setHorizontalSpacing(16);
        rightLayout.setContentsMargins(0,0,0,0);rightLayout.removeWidget(&previewEnabled);rightLayout.removeWidget(&buttons);
        auto* footer=new QHBoxLayout;footer->addWidget(&previewEnabled);footer->addStretch();footer->addWidget(&buttons);rightLayout.addLayout(footer);
        status.setStyleSheet("color: #989ba3; font-size: 11px;");status.setMinimumHeight(16);
        dialog.resize(dialog.sizeHint());ui::placeEditPanel(&dialog,host_.canvas);
    }
    syncGuideOverlay();
    start();dialog.show();dialog.raise();dialog.activateWindow();
    if(auto* first=dialog.findChild<QDoubleSpinBox*>())first->setFocus(Qt::ActiveWindowFocusReason);
    else if(!live)previewEnabled.setFocus(Qt::ActiveWindowFocusReason);
    else dialog.setFocus(Qt::ActiveWindowFocusReason);

    }
public:
    AdjustmentPanel(QWidget* parent,const Document& input,const std::string& id,const QString& requestedKind,bool isLive,bool isExisting,const AdjustmentDialogOptions& initial,ui::EditPanelHost host,bool compatibility)
        :EditPanelSession(parent,requestedKind=="Levels"?Kind::Levels:requestedKind=="Hue/Saturation"?Kind::Hue:Kind::Filter,isLive,std::move(host)),
        original(input),active(id),live(isLive),existing(isExisting),modal(compatibility),options(initial),dialog(parent),layout(&dialog),form(&fields),rightLayout(&right),previewEnabled("Preview"),buttons(QDialogButtonBox::Apply|QDialogButtonBox::Cancel){initialize(requestedKind);kind_=kind=="Levels"?Kind::Levels:kind=="Hue/Saturation"?Kind::Hue:Kind::Filter;}
    ~AdjustmentPanel()override{if(auto* canvas=dynamic_cast<NativeCanvas*>(host_.canvas.data()))canvas->setCameraRawGuides({});closing=true;previewCancelled->store(true);histogramCancelled->store(true);QObject::disconnect(&watcher,nullptr,&dialog,nullptr);QObject::disconnect(&histogramWatcher,nullptr,&dialog,nullptr);watcher.waitForFinished();histogramWatcher.waitForFinished();}
    QDialog* panel()const override{return const_cast<AdjustmentWindow*>(&dialog);}
    bool committing()const override{return committing_;}
    void cancel()override{if(!committing_&&!closed_)dialog.reject();}
    std::string adjustmentSettings()const override{return encoded(settings);}
    std::optional<std::string> originalAdjustmentSettings()const override{
        if(closed_||!live)return {};
        auto found=std::find_if(original.layers.begin(),original.layers.end(),[this](const Layer& layer){return layer.id==active;});
        if(found==original.layers.end()||found->adjustmentJson.empty())return {};
        return found->adjustmentJson;
    }
    bool updateAdjustmentSettings(const std::string& json,bool previewState)override{
        if(closed_||committing_)return false;
        effects::validateAdjustmentJson(json);
        auto next=QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
        if(next["kind"].toString()!=kind)return false;
        // A complete state replacement keeps the ordinary control observers,
        // debounced worker revision and eventual Apply/history transaction.
        settings=std::move(next);
        {QScopedValueRollback<bool> loading(loadingSettings_,true);for(const auto& reload:reloadControls)reload();QSignalBlocker block(previewEnabled);previewEnabled.setChecked(live||previewState);}
        syncGuideOverlay();changed();return true;
    }
    bool samplePress(Point point,double viewX,Qt::KeyboardModifiers)override{
        if(closed_||committing_)return false;
        if(kind=="Progressive Blur"){auto o=filterLayer();o["progressiveStart"]=jsonPoint(point);o["progressiveEnd"]=jsonPoint(point);writeFilterLayer(o);progressiveDragging_=true;syncGuideOverlay();changed();return true;}
        if(kind=="RGB Split"&&filterLayer()["rgbSplitRadial"].toBool()){auto o=filterLayer();o["rgbSplitCenter"]=jsonPoint(point);writeFilterLayer(o);rgbDragging_=true;syncGuideOverlay();changed();return true;}
        if((levelsControls&&levelsControls->sampleMode())||(hueControls&&hueControls->sampleMode())){if(preview.onClick)preview.onClick(point);dialog.activateWindow();return true;}
        if(hueControls&&hueControls->targeting()&&preview.onBeginDrag&&preview.onBeginDrag(point)){targetDragging_=true;targetAnchor_=viewX;return true;}return false;
    }
    bool sampleMove(Point point,double viewX,Qt::KeyboardModifiers modifiers,bool finish)override{
        if(progressiveDragging_){auto o=filterLayer();o["progressiveEnd"]=jsonPoint(point);writeFilterLayer(o);syncGuideOverlay();changed();if(finish){progressiveDragging_=false;dialog.activateWindow();}return true;}
        if(rgbDragging_){auto o=filterLayer();o["rgbSplitCenter"]=jsonPoint(point);writeFilterLayer(o);syncGuideOverlay();changed();if(finish){rgbDragging_=false;dialog.activateWindow();}return true;}
        if(!targetDragging_)return false;if(preview.onDrag)preview.onDrag(viewX-targetAnchor_,modifiers.testFlag(Qt::ControlModifier));if(finish){targetDragging_=false;if(preview.onEndDrag)preview.onEndDrag();}return true;
    }
};
}
ui::EditPanelSession* openAdjustmentPanel(QWidget* parent,const Document& original,const std::string& active,const QString& kind,bool live,bool existing,const AdjustmentDialogOptions& options,ui::EditPanelHost host){
    return new AdjustmentPanel(parent,original,active,kind,live,existing,options,std::move(host),false);
}
std::optional<AdjustmentDialogResult> showAdjustmentDialog(QWidget* parent,const Document& original,const std::string& active,const QString& kind,bool live,bool existing,const AdjustmentDialogOptions& options){
    QEventLoop loop;std::optional<AdjustmentDialogResult> result;ui::EditPanelHost host;
    host.commit=[&](ui::EditPanelResult value){result=AdjustmentDialogResult{std::move(value.document),std::move(value.active)};};host.closed=[&]{loop.quit();};
    new AdjustmentPanel(parent,original,active,kind,live,existing,options,std::move(host),true);loop.exec();return result;
}
}
