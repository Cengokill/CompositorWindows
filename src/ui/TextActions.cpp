#include "MainWindow.h"
#include "NumberScrub.h"
#include "EditorIcons.h"
#include "LayerPanelTokens.h"
#include "LayerPanelWidgets.h"
#include "PaletteDialog.h"
#include "PropertyControls.h"
#include "SegmentedControl.h"
#include "ToolbarControls.h"
#include "text/TextStyle.h"
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QAbstractItemView>
#include <QFont>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QScreen>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QButtonGroup>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QClipboard>
#include <QGuiApplication>
#include <QStatusBar>
#include <QInputMethodEvent>
#include <QFontMetrics>
#include <QRegularExpression>
#include <QStringList>
#include <QVariant>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>

namespace compositor {
namespace {
constexpr const char* kPlaceholderText="Lorem Ipsum";
QString unitsOf(const std::string& value){return QString::fromUtf8(value.data(),int(value.size()));}
int previousUnit(const QString& text,int index){if(index<=0)return 0;const int previous=index-1;if(previous>0&&text.at(previous).isLowSurrogate()&&text.at(previous-1).isHighSurrogate())return previous-1;return previous;}
int nextUnit(const QString& text,int index){if(index>=text.size())return text.size();if(text.at(index).isHighSurrogate()&&index+1<text.size()&&text.at(index+1).isLowSurrogate())return index+2;return index+1;}
int lineEdge(const text::TextLayout& layout,int index,bool start){
    if(layout.carets.empty())return 0;
    index=std::clamp(index,0,int(layout.carets.size())-1);
    const int line=layout.carets[size_t(index)].line;
    int edge=index;
    for(int caret=0;caret<int(layout.carets.size());++caret)if(layout.carets[size_t(caret)].line==line&&(start?caret<edge:caret>edge))edge=caret;
    return edge;
}
int adjacentLine(const text::TextLayout& layout,int index,int direction){
    if(layout.carets.empty())return 0;
    index=std::clamp(index,0,int(layout.carets.size())-1);
    const int line=layout.carets[size_t(index)].line;
    const float x=layout.carets[size_t(index)].x;
    int neighbor=direction<0?-1:1000000;
    for(const auto& caret:layout.carets){if(direction<0&&caret.line<line)neighbor=std::max(neighbor,caret.line);if(direction>0&&caret.line>line)neighbor=std::min(neighbor,caret.line);}
    if(neighbor<0||neighbor>100000)return index;
    int best=index;float distance=1e30f;
    for(int caret=0;caret<int(layout.carets.size());++caret)if(layout.carets[size_t(caret)].line==neighbor){const float delta=std::abs(layout.carets[size_t(caret)].x-x);if(delta<distance){distance=delta;best=caret;}}
    return best;
}
std::string layerNameFor(const std::string& value){
    auto text=unitsOf(value);text.replace('\n',' ');text.replace('\r',' ');
    const auto name=text.split(QRegularExpression("\\s+"),Qt::SkipEmptyParts).join(' ');
    auto trimmed=name.isEmpty()?QString("Text"):name;
    if(trimmed.size()>80)trimmed.truncate(80);
    return trimmed.toUtf8().toStdString();
}
bool containsText(const Transform& transform,Point point){
    if(!(transform.width>0)||!(transform.height>0))return false;
    const auto unit=transform.toUnit(point);
    return unit.x>=-0.02&&unit.y>=-0.02&&unit.x<=1.02&&unit.y<=1.02;
}
bool shown(const Document& document,const std::string& id){const auto entries=layers::entries(document);return std::any_of(entries.begin(),entries.end(),[&](const layers::Entry& entry){return entry.id==id&&entry.visible;});}
Transform textFrame(EditorProject* owner,const std::string& layerId,double originX,double originY,int layoutWidth,int layoutHeight){
    Transform placed{originX,originY,double(std::max(layoutWidth,1)),double(std::max(layoutHeight,1))};
    if(layerId.empty()||!owner||!owner->document)return placed;
    auto found=std::find_if(owner->document->layers.begin(),owner->document->layers.end(),[&](const Layer& layer){return layer.id==layerId;});
    if(found==owner->document->layers.end())return placed;
    placed=found->transform;
    placed.x=originX;placed.y=originY;
    const double scaleX=found->raster&&found->raster->width?found->transform.width/found->raster->width:1;
    const double scaleY=found->raster&&found->raster->height?found->transform.height/found->raster->height:1;
    placed.width=std::max(1.,layoutWidth*scaleX);placed.height=std::max(1.,layoutHeight*scaleY);
    return placed;
}
void alignTextOrigin(double& originX,double& originY,const TextContent& style,const text::TextLayout& layout,const Layer& layer){
    if(!layer.raster||!layout.raster||layer.raster->width<=0||layer.raster->height<=0||layout.raster->width<=0||layout.raster->height<=0)return;
    const double scaleX=layer.transform.width/layer.raster->width,scaleY=layer.transform.height/layer.raster->height;
    if(!(scaleX>0)||!(scaleY>0))return;
    auto anchor=[&](const Raster& raster)->std::optional<std::pair<int,int>>{
        const int band=std::clamp(int(std::ceil(std::max(style.fontSize,1.))),1,raster.height);
        int top=-1;
        for(int y=0;y<raster.height&&top<0;++y)for(int x=0;x<raster.width;++x)if(raster.pixel(x,y).a>16){top=y;break;}
        if(top<0)return std::nullopt;
        int left=raster.width;
        const int bottom=std::min(raster.height,top+band);
        for(int y=top;y<bottom;++y)for(int x=0;x<raster.width;++x)if(raster.pixel(x,y).a>16)left=std::min(left,x);
        if(left>=raster.width)return std::nullopt;
        return std::pair<int,int>{left,top};
    };
    const auto layerInk=anchor(*layer.raster),layoutInk=anchor(*layout.raster);
    if(!layerInk||!layoutInk)return;
    originX=layer.transform.x+(layerInk->first-layoutInk->first)*scaleX;
    originY=layer.transform.y+(layerInk->second-layoutInk->second)*scaleY;
}
bool wordUnit(const QString& text,int index);
int wordForward(const QString& text,int index){
    while(index<text.size()&&wordUnit(text,index))index=nextUnit(text,index);
    while(index<text.size()&&!wordUnit(text,index))index=nextUnit(text,index);
    return index;
}
int wordBackward(const QString& text,int index){
    if(index<=0)return 0;
    index=previousUnit(text,index);
    while(index>0&&!wordUnit(text,index))index=previousUnit(text,index);
    while(index>0&&wordUnit(text,previousUnit(text,index)))index=previousUnit(text,index);
    return index;
}
bool hitsVisibleText(const Document& document,Point point){
    for(auto layer=document.layers.rbegin();layer!=document.layers.rend();++layer){
        if(layer->group||!layer->text||!shown(document,layer->id)||!containsText(layer->transform,point))continue;
        return true;
    }
    return false;
}
int lineAt(const text::TextLayout& layout,float y){
    if(layout.carets.empty())return 0;
    for(const auto& caret:layout.carets)if(y>=caret.top&&y<caret.top+std::max(caret.height,1.f))return caret.line;
    int line=layout.carets.front().line;float best=1e30f;
    for(const auto& caret:layout.carets){const float delta=std::abs(caret.top+caret.height*.5f-y);if(delta<best){best=delta;line=caret.line;}}
    return line;
}
int caretIndex(const text::TextLayout& layout,float x,float y){
    if(layout.carets.empty())return 0;
    const int line=lineAt(layout,y);
    int best=0;float distance=1e30f;
    for(int index=0;index<int(layout.carets.size());++index)if(layout.carets[size_t(index)].line==line){const float delta=std::abs(layout.carets[size_t(index)].x-x);if(delta<distance){distance=delta;best=index;}}
    return best;
}
int characterIndex(const text::TextLayout& layout,float x,float y){
    const int boundary=caretIndex(layout,x,y);
    const int line=layout.carets.empty()?0:layout.carets[size_t(std::clamp(boundary,0,int(layout.carets.size())-1))].line;
    for(int index=0;index+1<int(layout.carets.size());++index){
        const auto& left=layout.carets[size_t(index)];const auto& right=layout.carets[size_t(index+1)];
        if(left.line!=line||right.line!=line)continue;
        const float lo=std::min(left.x,right.x),hi=std::max(left.x,right.x);
        if(x>=lo&&x<hi)return index;
    }
    return boundary>0?boundary-1:boundary;
}
bool wordUnit(const QString& text,int index){if(index<0||index>=text.size())return false;const auto character=text.at(index);if(character.isLowSurrogate())return false;return character.isLetterOrNumber()||character==QLatin1Char('_')||character==QLatin1Char('\'');}
void openComboOnFieldClick(QComboBox* combo){
    if(!combo)return;
    auto* opener=new QObject(combo);
    opener->setObjectName("comboFieldPopup");
    auto press=[=](QObject* watched,QEvent* event)->bool{
        if(event->type()!=QEvent::MouseButtonPress)return false;
        auto* mouse=static_cast<QMouseEvent*>(event);
        if(mouse->button()!=Qt::LeftButton||!combo->isEnabled())return false;
        if(combo->view()&&combo->view()->isVisible())return false;
        if(watched==combo->lineEdit()||watched==combo){
            QTimer::singleShot(0,combo,[combo]{
                if(!combo->isEnabled())return;
                combo->setProperty("typePopupQuiet",true);
                combo->showPopup();
                combo->setProperty("typePopupQuiet",false);
            });
            return watched==combo->lineEdit();
        }
        return false;
    };
    struct Filter final:QObject{
        std::function<bool(QObject*,QEvent*)> handle;
        using QObject::QObject;
        bool eventFilter(QObject* watched,QEvent* event) override {return handle&&handle(watched,event)?true:QObject::eventFilter(watched,event);}
    };
    auto* filter=new Filter(opener);filter->handle=press;
    combo->installEventFilter(filter);
    if(combo->lineEdit())combo->lineEdit()->installEventFilter(filter);
}
text::FontFace textFaceAt(const TextContent& content,int start,int length){
    if(length>0){
        auto family=text::uniformFont(content,start,length);
        if(family.empty())return {};
        return {std::move(family),text::styleAt(content,start)};
    }
    const int index=std::max(0,start-1);
    return {text::fontAt(content,index),text::styleAt(content,index)};
}
bool sameFontName(const std::string& left,const std::string& right){
    return unitsOf(left).compare(unitsOf(right),Qt::CaseInsensitive)==0;
}
QString fontSearchKey(QString name){
    static const QRegularExpression marks("\\p{M}");
    return name.normalized(QString::NormalizationForm_D).toCaseFolded().remove(marks);
}
class TextFontPopup final:public QWidget{
public:
    TextFontPopup(QWidget* parent,QToolButton* anchor)
        :QWidget(parent,Qt::Popup),anchor_(anchor){
        setObjectName("textFontPopup");
        // The same Liquid Glass panel as the capsule drop-down lists, with the chosen face as a blue capsule.
        ui::makeGlassPopup(this);
        setStyleSheet(QString(R"(
            QListWidget#textFontResults { background:transparent; border:0; outline:0; }
            QListWidget#textFontResults::item { padding:4px 8px; min-height:20px; border-radius:14px; }
            QListWidget#textFontResults::item:selected { background:%1; color:white; }
        )").arg(ui::layer_panel::accent));
        auto* layout=new QVBoxLayout(this);
        layout->setContentsMargins(10,10,10,10);
        search_=new QLineEdit(this);
        search_->setObjectName("textFontSearch");
        search_->setProperty("glassSearch",true);
        search_->setAccessibleName("Search fonts");
        search_->setPlaceholderText("Search fonts");
        search_->setClearButtonEnabled(true);
        results_=new QListWidget(this);
        results_->setObjectName("textFontResults");
        results_->setAccessibleName("Installed font faces");
        results_->setFocusPolicy(Qt::NoFocus);
        results_->setMouseTracking(true);
        results_->setUniformItemSizes(true);
        empty_=new QLabel("No matching fonts",this);
        empty_->setAlignment(Qt::AlignCenter);
        layout->addWidget(search_);
        layout->addWidget(results_,1);
        layout->addWidget(empty_,1);
        search_->installEventFilter(this);
        previewTimer_.setSingleShot(true);
        previewTimer_.setInterval(80);
        connect(&previewTimer_,&QTimer::timeout,this,[this]{
            if(open_&&results_->currentItem())onPreview(faceAt(results_->currentItem()));
        });
        connect(search_,&QLineEdit::textChanged,this,[this](const QString& query){
            previewTimer_.stop();
            onPreview(nullptr);
            refill(query);
        });
        connect(results_,&QListWidget::itemEntered,this,[this](QListWidgetItem* item){highlight(results_->row(item));});
        connect(results_,&QListWidget::itemClicked,this,[this](QListWidgetItem* item){choose(item);});
    }
    void open(const text::FontFace& selected){
        if(open_||!anchor_)return;
        const auto catalog=text::installedFontFaces(true);
        if(faces_!=catalog){
            faces_=catalog;
            labels_.clear();
            keys_.clear();
            for(const auto& face:*faces_){
                labels_.push_back(unitsOf(face.family)+" — "+unitsOf(face.style));
                keys_.push_back(fontSearchKey(labels_.back()));
            }
        }
        initialFace_=text::installedFontFace(selected);
        {
            const QSignalBlocker block(search_);
            search_->clear();
        }
        refill({});
        const QPoint top=anchor_->mapToGlobal(QPoint(0,0));
        const QPoint bottom=anchor_->mapToGlobal(QPoint(0,anchor_->height()));
        const QRect area=anchor_->screen()->availableGeometry();
        const int roomBelow=area.bottom()+1-bottom.y(),roomAbove=top.y()-area.top();
        const bool below=roomBelow>=240||roomBelow>=roomAbove;
        const int height=std::clamp(below?roomBelow:roomAbove,1,std::min(380,area.height()));
        resize(std::min(340,area.width()),height);
        move(std::clamp(top.x(),area.left(),area.right()+1-width()),
             std::clamp(below?bottom.y():top.y()-this->height(),area.top(),std::max(area.top(),area.bottom()+1-this->height())));
        open_=true;
        show();
        search_->setFocus(Qt::PopupFocusReason);
        if(results_->currentItem())results_->scrollToItem(results_->currentItem(),QAbstractItemView::PositionAtCenter);
    }
    std::function<void(const text::FontFace*)> onPreview;
    std::function<void(const text::FontFace*)> onClosed;
    std::function<void()> onReturnFocus;
protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==search_&&event->type()==QEvent::KeyPress){
            auto* key=static_cast<QKeyEvent*>(event);
            switch(key->key()){
            case Qt::Key_Up:
            case Qt::Key_Down:
                if(results_->count())highlight(std::clamp(results_->currentRow()+(key->key()==Qt::Key_Up?-1:1),0,results_->count()-1));
                return true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                if(key->modifiers()==Qt::NoModifier||key->modifiers()==Qt::KeypadModifier)choose(results_->currentItem());
                return true;
            case Qt::Key_Escape:
                if(search_->text().isEmpty())closeFromPicker(nullptr);else search_->clear();
                return true;
            default: break;
            }
        }
        return QWidget::eventFilter(watched,event);
    }
    void mousePressEvent(QMouseEvent* event)override{
        if(anchor_&&anchor_->rect().contains(anchor_->mapFromGlobal(event->globalPosition().toPoint())))
            setAttribute(Qt::WA_NoMouseReplay);
        QWidget::mousePressEvent(event);
    }
    void hideEvent(QHideEvent* event)override{
        QWidget::hideEvent(event);
        if(!std::exchange(open_,false))return;
        previewTimer_.stop();
        onClosed(std::exchange(chosen_,nullptr));
    }
private:
    const text::FontFace* faceAt(const QListWidgetItem* item)const{
        return &(*faces_)[item->data(Qt::UserRole).toULongLong()];
    }
    void refill(const QString& query){
        static const QRegularExpression whitespace("\\s+",QRegularExpression::UseUnicodePropertiesOption);
        const auto terms=fontSearchKey(query).split(whitespace,Qt::SkipEmptyParts);
        results_->clear();
        int current=-1;
        for(qsizetype i=0;i<labels_.size();++i){
            if(!std::all_of(terms.cbegin(),terms.cend(),[&](const QString& word){return keys_[i].contains(word);}))continue;
            const auto& face=(*faces_)[size_t(i)];
            if(terms.isEmpty()&&face==initialFace_)current=results_->count();
            auto* item=new QListWidgetItem(labels_[i],results_);
            item->setData(Qt::UserRole,QVariant::fromValue(qulonglong(i)));
            QFont font=results_->font();
            font.setFamily(unitsOf(face.family));
            font.setStyleName(unitsOf(face.style));
            item->setFont(font);
        }
        const bool hasResults=results_->count()>0;
        results_->setVisible(hasResults);
        empty_->setVisible(!hasResults);
        results_->setCurrentRow(hasResults&&!terms.isEmpty()?0:current);
    }
    void highlight(int row){
        results_->setCurrentRow(row);
        results_->scrollToItem(results_->currentItem());
        previewTimer_.start();
    }
    void choose(QListWidgetItem* item){
        if(item)closeFromPicker(faceAt(item));
    }
    void closeFromPicker(const text::FontFace* face){
        chosen_=face;
        hide();
        onReturnFocus();
    }
    QPointer<QToolButton> anchor_;
    std::shared_ptr<const std::vector<text::FontFace>> faces_;
    text::FontFace initialFace_;
    QStringList labels_,keys_;
    QLineEdit* search_{};
    QListWidget* results_{};
    QLabel* empty_{};
    QTimer previewTimer_;
    const text::FontFace* chosen_{};
    bool open_{};
};
std::pair<int,int> wordRange(const QString& text,int index){
    if(text.isEmpty())return {0,0};
    index=std::clamp(index,0,int(text.size())-1);
    if(text.at(index).isLowSurrogate())index=previousUnit(text,index);
    int start=index,end=nextUnit(text,index);
    if(wordUnit(text,index)){while(start>0&&wordUnit(text,previousUnit(text,start)))start=previousUnit(text,start);while(end<text.size()&&wordUnit(text,end))end=nextUnit(text,end);}
    else if(text.at(index).isSpace()){while(start>0&&text.at(previousUnit(text,start)).isSpace())start=previousUnit(text,start);while(end<text.size()&&text.at(end).isSpace())end=nextUnit(text,end);}
    return {start,end};
}
}
// Four lines of text of alternating length, flush left, centered or flush right.
static QIcon alignmentIcon(int alignment){
    QIcon icon;
    for(const auto mode:{QIcon::Normal,QIcon::Disabled}){
        const QColor color=QColor(mode==QIcon::Normal?ui::layer_panel::primary:ui::layer_panel::controlTextDisabled);
        QPixmap pixmap(32,32);pixmap.setDevicePixelRatio(2);pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);painter.setPen(QPen(color,1.4,Qt::SolidLine,Qt::RoundCap));
        for(int line=0;line<4;++line){
            const double width=line%2==0?14:9,y=2.5+line*3.6;
            const double x=alignment==0?1:alignment==1?(16-width)/2:15-width;
            painter.drawLine(QPointF(x,y),QPointF(x+width-1,y));
        }
        icon.addPixmap(pixmap,mode);
    }
    return icon;
}
void MainWindow::setupTypeControls(){
    auto* bar=addToolBar("Type Options");bar->setObjectName("typeOptions");
    auto* fonts=new ui::CapsuleButton;fonts->setObjectName("textFont");fonts->setAccessibleName("Text font");fonts->setFixedWidth(180);
    fonts->setFocusPolicy(Qt::StrongFocus);
    auto* styles=new ui::CapsuleDropdown;styles->setObjectName("textStyle");styles->setAccessibleName("Text style");styles->setFixedWidth(120);
    styles->setEditable(true);styles->lineEdit()->setReadOnly(true);styles->lineEdit()->setPlaceholderText("Multiple");
    // The editable field sits inside the capsule, so it draws nothing of its own.
    styles->setStyleSheet(styles->styleSheet()+"QComboBox QLineEdit { background: transparent; border: 0; padding: 0; }");
    styles->useGlassPopup();
    openComboOnFieldClick(styles);
    textStyleBox_=styles;
    auto* size=ui::makeNumberField(1,1000,textDefaults_.fontSize,"Text size");size->setObjectName("textSize");
    size->releaseFocus=[this]{focusTextCanvas();};
    auto* color=new ui::ColorWell;color->setObjectName("textColor");color->setAccessibleName("Text color");
    auto* align=new ui::SegmentedControl({"Left","Center","Right"});align->setObjectName("textAlign");align->setAccessibleName("Text alignment");
    for(int i=0;i<3;++i){
        auto* segment=align->segment(i);segment->setObjectName(i==0?"textAlignLeft":i==1?"textAlignCenter":"textAlignRight");
        // Lines of text drawn left, centered or right, as on Mac; the name stays as the accessible name and tooltip.
        segment->setToolTip(QString("Align %1").arg(segment->text().toLower()));segment->setIcon(alignmentIcon(i));segment->setIconSize({16,16});segment->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    align->changed=[this](int index){if(!refreshing_)applyTextAlignment(TextAlignment(index));};
    auto* tracking=ui::makeNumberField(-100,1000,0,"Tracking");tracking->setObjectName("textTracking");tracking->releaseFocus=[this]{focusTextCanvas();};
    ui::setScrubDefault(size,TextContent{}.fontSize);ui::setScrubDefault(tracking,TextContent{}.tracking);
    auto* leading=new QLineEdit;leading->setObjectName("textLeading");leading->setAccessibleName("Leading");leading->setPlaceholderText("Auto");ui::styleAsNumberField(leading);
    auto* applyForeground=new QAction("Apply Text Color",this);applyForeground->setObjectName("textApplyForeground");
    // The commands stay in the bar for their object names; the pills below are what shows.
    auto* cancel=bar->addAction("Cancel");cancel->setObjectName("textCancel");cancel->setVisible(false);
    auto* done=bar->addAction("Done");done->setObjectName("textDone");done->setVisible(false);
    ui::addToolbarTitle(bar,"Type","typeTitle");
    bar->addWidget(fonts);bar->addWidget(styles);
    // The field widths follow the Mac bar: Size and Leading 52, Tracking 45, and Size has no unit.
    size->setFixedWidth(52);tracking->setFixedWidth(45);leading->setFixedWidth(52);
    ui::addToolbarGroup(bar,{ui::makeCaption("Size"),size},"textSizeGroup");
    ui::addToolbarGroup(bar,{ui::makeCaption("Color"),color},"textColorGroup");
    bar->addSeparator();
    bar->addWidget(align);
    ui::addToolbarGroup(bar,{ui::makeCaption("Tracking"),tracking},"textTrackingGroup");
    ui::addToolbarGroup(bar,{ui::makeCaption("Leading"),leading},"textLeadingGroup");
    auto* typeSpacer=new QWidget;typeSpacer->setObjectName("typeSpacer");typeSpacer->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);bar->addWidget(typeSpacer);
    ui::addCommandPill(bar,"Cancel","textCancelButton",cancel,false);ui::addCommandPill(bar,"Done","textDoneButton",done,true);
    connect(fonts,&QToolButton::clicked,this,[this,fonts]{
        auto* popup=static_cast<TextFontPopup*>(textFontPopup_.data());
        if(!popup){
            popup=new TextFontPopup(this,fonts);
            textFontPopup_=popup;
            popup->onPreview=[this](const text::FontFace* face){
                if(face)setTextFontFace(*face,true);else endTextFontPreview();
            };
            popup->onClosed=[this](const text::FontFace* face){
                if(face)setTextFontFace(*face,false);else endTextFontPreview();
            };
            popup->onReturnFocus=[this]{
                // Hiding a popup can leave its owner inactive until Qt processes the focus change.
                activateWindow();
                focusTextCanvas();
            };
        }
        const bool editing=textSession_&&textSession_->owner==current();
        const int start=editing?std::min(textSession_->caret,textSession_->anchor):0;
        const int length=editing?std::abs(textSession_->caret-textSession_->anchor):0;
        popup->open(textFaceAt(editing?textSession_->style:textDefaults_,start,length));
        refreshTypeControls();
    });
    auto* styleTimer=new QTimer(styles);styleTimer->setObjectName("textStylePreviewTimer");styleTimer->setSingleShot(true);styleTimer->setInterval(80);
    connect(styles,&QComboBox::highlighted,this,[styles,styleTimer](int index){if(index<0||styles->property("typePopupQuiet").toBool()||!styles->view()||!styles->view()->isVisible()||index==styles->currentIndex())return;styleTimer->setProperty("style",styles->itemText(index));styleTimer->start();});
    connect(styleTimer,&QTimer::timeout,this,[this,styles,styleTimer]{if(!styles->view()||!styles->view()->isVisible())return;setTextStyle(styleTimer->property("style").toString().toStdString(),true);});
    connect(styles,qOverload<int>(&QComboBox::activated),this,[this,styles,styleTimer](int index){
        if(index<0)return;
        styleTimer->stop();
        if(!refreshing_)setTextStyle(styles->itemText(index).toStdString(),false);
        QTimer::singleShot(0,this,[this]{focusTextCanvas();});
    });
    connect(size,qOverload<double>(&QDoubleSpinBox::valueChanged),this,[this](double value){if(!refreshing_)applyTextSize(value);});
    connect(tracking,qOverload<double>(&QDoubleSpinBox::valueChanged),this,[this](double value){if(!refreshing_)applyTextTracking(value);});
    connect(leading,&QLineEdit::editingFinished,this,[this,leading]{if(refreshing_)return;auto typed=leading->text().trimmed();applyTextLeading(typed.isEmpty()?0:typed.toDouble());focusTextCanvas();});
    connect(color,&QAbstractButton::clicked,this,[this]{
        if(!textSession_){
            // Without a text being edited, the well sets the color of the next text, in the same Windows color dialog as the other bars.
            if(tool_!=Tool::Text)return;
            const auto chosen=QColorDialog::getColor(QColor::fromRgbF(textDefaults_.red,textDefaults_.green,textDefaults_.blue),this,"Text color");
            if(!chosen.isValid()||textSession_)return;
            textDefaults_.red=chosen.redF();textDefaults_.green=chosen.greenF();textDefaults_.blue=chosen.blueF();
            refreshTypeControls();return;
        }
        endTextFontPreview();
        const int start=std::min(textSession_->caret,textSession_->anchor),length=std::abs(textSession_->caret-textSession_->anchor);
        double red=0,green=0,blue=0;text::colorAt(textSession_->style,length>0?start:std::max(0,start-1),red,green,blue);
        colorBeforePicker_=textSession_->style;
        auto* dialog=new PaletteDialog({red,green,blue},"Text Color",this);
        // Gives every character its own color back. Text typed or restyled while the picker is open stays.
        auto restoreColors=[this]{
            auto before=*colorBeforePicker_;auto& style=textSession_->style;
            if(before.value!=style.value){
                const auto from=QString::fromUtf8(before.value),to=QString::fromUtf8(style.value);
                int head=0,tail=0;const int shared=int(std::min(from.size(),to.size()));
                while(head<shared&&from[head]==to[head])++head;
                while(tail<shared-head&&from[from.size()-1-tail]==to[to.size()-1-tail])++tail;
                text::replaceText(before,head,int(from.size())-head-tail,to.mid(head,to.size()-head-tail).toUtf8().toStdString());
            }
            style.red=before.red;style.green=before.green;style.blue=before.blue;style.colorRuns=before.colorRuns;
        };
        dialog->onPreview=[this,dialog,restoreColors](effects_tools::PaletteColor color){
            // Current gives back every character its own color, not the one the picker opened with.
            if(dialog->restored()&&textSession_&&colorBeforePicker_){restoreColors();publishTextEdit();}
            else previewTextColor(color.red,color.green,color.blue);
        };
        connect(dialog,&QDialog::finished,this,[this,dialog,restoreColors](int result){
            if(textSession_&&colorBeforePicker_){
                restoreColors();
                if(result==QDialog::Accepted&&!dialog->restored())applyTextColor(dialog->color().red,dialog->color().green,dialog->color().blue);
                else publishTextEdit();
            }
            colorBeforePicker_.reset();dialog->deleteLater();focusTextCanvas();
        });
        dialog->show();
    });
    connect(applyForeground,&QAction::triggered,this,[this]{applyTextColor(foreground_.redF(),foreground_.greenF(),foreground_.blueF());});
    connect(cancel,&QAction::triggered,this,[this]{cancelText();});
    connect(done,&QAction::triggered,this,[this]{finishText();});
    addAction(applyForeground);
}
void MainWindow::refreshTypeControls(){
    auto* fonts=findChild<QToolButton*>("textFont");auto* styles=textStyleBox_.data();auto* size=findChild<QDoubleSpinBox*>("textSize");auto* color=dynamic_cast<ui::ColorWell*>(findChild<QAbstractButton*>("textColor"));
    auto* tracking=findChild<QDoubleSpinBox*>("textTracking");auto* leading=findChild<QLineEdit*>("textLeading");
    auto* previousFocus=QApplication::focusWidget();
    const bool editingTypeField=previousFocus&&(previousFocus==fonts||(textFontPopup_&&textFontPopup_->isAncestorOf(previousFocus))||(styles&&(previousFocus==styles||styles->isAncestorOf(previousFocus)))||(size&&(previousFocus==size||size->isAncestorOf(previousFocus)))||(tracking&&(previousFocus==tracking||tracking->isAncestorOf(previousFocus)))||leading==previousFocus);
    const bool editing=textSession_&&textSession_->owner==current();
    const bool available=tool_==Tool::Text||editing;
    if(!available&&textFontPopup_)textFontPopup_->hide();
    const TextContent& style=editing?(textSession_->fontPreviewOriginal?*textSession_->fontPreviewOriginal:textSession_->style):textDefaults_;
    const int start=editing?std::min(textSession_->caret,textSession_->anchor):0,length=editing?std::abs(textSession_->caret-textSession_->anchor):0;
    const auto face=textFaceAt(style,start,length);
    if(fonts){
        const QString label=face.family.empty()?QString("Multiple"):unitsOf(face.family);
        fonts->setText(fonts->fontMetrics().elidedText(label,Qt::ElideRight,fonts->width()-42));
        const QString description=face.style.empty()?label:label+" — "+unitsOf(face.style);
        fonts->setToolTip(description);
        fonts->setAccessibleDescription(description);
        fonts->setEnabled(available);
    }
    if(styles){
        const QSignalBlocker block(styles);
        if(available){
            const QString family=unitsOf(face.family);
            const auto catalog=text::installedFontFaces();
            if(textStylesFamily_!=family||textStylesCatalog_!=catalog){
                styles->clear();
                if(!family.isEmpty())for(const auto& installed:*catalog){
                    if(sameFontName(face.family,installed.family))styles->addItem(unitsOf(installed.style));
                }
                textStylesFamily_=family;
                textStylesCatalog_=catalog;
            }
            const QString wanted=face.family.empty()||face.style.empty()?QString("Multiple"):unitsOf(face.style);
            styles->setCurrentIndex(face.family.empty()? -1:styles->findText(wanted,Qt::MatchFixedString));
            if(styles->currentIndex()<0){
                // The project may refer to a face that is absent on this machine.
                styles->lineEdit()->setText(wanted);
                styles->setAccessibleDescription(wanted);
            }else styles->setAccessibleDescription(QString());
        }
        styles->setEnabled(available&&styles->count()>0);
    }
    if(size){const QSignalBlocker block(size);size->setValue(style.fontSize);size->setEnabled(tool_==Tool::Text||editing);}
    if(color){double red=style.red,green=style.green,blue=style.blue;if(editing)text::colorAt(style,length>0?start:std::max(0,start-1),red,green,blue);color->setEnabled(available);color->setColor(QColor::fromRgbF(red,green,blue));}
    if(auto* align=ui::findSegmentedControl(this,"textAlign")){align->setCurrentIndex(int(style.alignment));align->setEnabled(editing);}
    if(tracking){const QSignalBlocker block(tracking);tracking->setValue(style.tracking);tracking->setEnabled(editing);}
    if(leading&&previousFocus!=leading){const QSignalBlocker block(leading);leading->setText(style.leading>0?QString::number(style.leading):QString());leading->setEnabled(editing);}
    for(const char* name:{"textCancel","textDone"})if(auto* action=findChild<QAction*>(name))action->setEnabled(editing);
    for(const char* name:{"textCancelButton","textDoneButton"})ui::setToolbarControlVisible(findChild<QToolBar*>("typeOptions"),findChild<QWidget*>(name),editing);
    if(previousFocus&&!editingTypeField&&previousFocus!=QApplication::focusWidget())previousFocus->setFocus(Qt::OtherFocusReason);
    if(auto* view=canvas();view&&tool_==Tool::Text&&!spaceHeld_)view->setCursor(Qt::IBeamCursor);
}
bool MainWindow::publishTextEdit(){
    if(!textSession_||!textSession_->owner)return false;
    auto& session=*textSession_;
    TextContent shown=session.style;
    if(!session.preedit.empty()){auto withMark=shown;if(text::replaceText(withMark,session.caret,0,session.preedit))shown=std::move(withMark);}
    const auto previousRaster=session.layout.raster;const int previousWidth=session.layout.width,previousHeight=session.layout.height;
    try{session.layout=text::layoutText(shown);}catch(const std::exception& error){statusBar()->showMessage(error.what());return false;}
    const bool glyphsChanged=session.layout.raster!=previousRaster||session.layout.width!=previousWidth||session.layout.height!=previousHeight;
    const auto& layout=session.layout;
    Layer* existing=nullptr;
    Transform placed=textFrame(session.owner,session.layerId,session.originX,session.originY,layout.width,layout.height);
    if(!session.layerId.empty()&&session.owner->document){
        auto found=std::find_if(session.owner->document->layers.begin(),session.owner->document->layers.end(),[&](const Layer& layer){return layer.id==session.layerId;});
        if(found!=session.owner->document->layers.end())existing=&*found;
    }
    auto map=[&](float x,float y){return placed.fromUnit({layout.width?double(x)/layout.width:0,layout.height?double(y)/layout.height:0});};
    NativeCanvas::TextCaretOverlay overlay;
    overlay.originX=placed.x;overlay.originY=placed.y;overlay.width=placed.width;overlay.height=placed.height;
    if(!existing)overlay.raster=layout.raster;
    const int visualCaret=std::clamp(session.caret+text::utf16Length(session.preedit),0,std::max(0,int(layout.carets.size())-1));
    overlay.caret=visualCaret;
    for(const auto& caret:layout.carets){const auto top=map(caret.x,caret.top),bottom=map(caret.x,caret.top+caret.height);overlay.carets.push_back({top.x,top.y,bottom.x,bottom.y});}
    const int start=std::min(session.caret,session.anchor),end=std::max(session.caret,session.anchor);
    if(end>start){
        for(const auto& cluster:layout.clusters){
            if(cluster.start+cluster.length<=start||cluster.start>=end)continue;
            const int clusterEnd=cluster.start+std::max(cluster.length,1);
            const int overlapStart=std::max(start,cluster.start),overlapEnd=std::min(end,clusterEnd);
            if(overlapEnd<=overlapStart)continue;
            const float span=float(std::max(cluster.length,1));
            const float left=cluster.x+cluster.width*float(overlapStart-cluster.start)/span;
            const float right=std::max(left+1.f,cluster.x+cluster.width*float(overlapEnd-cluster.start)/span);
            const float top=cluster.top,bottom=top+std::max(cluster.height,1.f);
            const auto a=map(left,top),b=map(right,top),c=map(right,bottom),d=map(left,bottom);
            overlay.selection.push_back({a.x,a.y,b.x,b.y,c.x,c.y,d.x,d.y});
        }
        if(overlay.selection.empty()&&!layout.carets.empty()){
            const int limit=std::max(0,int(layout.carets.size())-1);
            int index=std::clamp(start,0,limit);const int stop=std::clamp(end,0,limit);
            while(index<stop){
                const int line=layout.carets[size_t(index)].line;int last=index;
                while(last<stop&&last+1<=limit&&layout.carets[size_t(last+1)].line==line)++last;
                const auto& from=layout.carets[size_t(index)];const auto& to=layout.carets[size_t(last)];
                float left=std::min(from.x,to.x),right=std::max(from.x,to.x);
                if(last==index&&index<end){for(const auto& caret:layout.carets)if(caret.line==line)right=std::max(right,caret.x);if(right<=left+0.5f)right=left+std::max(from.height*.4f,1.f);}
                if(right>left+0.5f){
                    const float top=from.top,bottom=top+std::max(from.height,1.f);
                    const auto a=map(left,top),b=map(right,top),c=map(right,bottom),d=map(left,bottom);
                    overlay.selection.push_back({a.x,a.y,b.x,b.y,c.x,c.y,d.x,d.y});
                }
                if(last+1<=index)break;index=last+1;
            }
        }
    }
    if(!overlay.selection.empty())overlay.selectedGlyphs=layout.raster;
    overlay.showFrame=true;
    const Point corners[4]={placed.fromUnit({0,0}),placed.fromUnit({1,0}),placed.fromUnit({1,1}),placed.fromUnit({0,1})};
    for(int i=0;i<4;++i)overlay.frame[size_t(i)]=corners[i];
    const auto mid=[](Point a,Point b){return Point{(a.x+b.x)*.5,(a.y+b.y)*.5};};
    overlay.handles={corners[0],mid(corners[0],corners[1]),corners[1],mid(corners[1],corners[2]),corners[2],mid(corners[2],corners[3]),corners[3],mid(corners[3],corners[0])};
    if(existing){
        const Transform canonical=existing->transform;
        auto preview=std::make_shared<LayerRenderPreview>();preview->layer=*existing;preview->layer.transform=placed;preview->layer.text=session.style;
        preview->layer.raster=layout.raster?layout.raster:Raster::filled(1,1,{0,0,0,0});
        static const auto emptyIdentity=std::make_shared<int>(0);
        preview->identity=layout.raster?std::shared_ptr<const void>(layout.raster):emptyIdentity;
        preview->damageComparedWith=[raster=layout.raster,placed,canonical](const LayerRenderPreview* previous)->std::optional<std::vector<LayerRenderPreview::Damage>>{
            auto box=[](const Transform& frame){double left=INFINITY,top=INFINITY,right=-INFINITY,bottom=-INFINITY;for(Point unit:std::array<Point,4>{{{0,0},{1,0},{1,1},{0,1}}}){auto p=frame.fromUnit(unit);left=std::min(left,p.x);top=std::min(top,p.y);right=std::max(right,p.x);bottom=std::max(bottom,p.y);}return LayerRenderPreview::Damage{left-1,top-1,right+1,bottom+1};};
            if(previous&&previous->layer.raster==raster&&previous->layer.transform==placed)return std::vector<LayerRenderPreview::Damage>{};
            return std::vector<LayerRenderPreview::Damage>{box(previous?previous->layer.transform:canonical),box(placed)};
        };
        preview->damageCoversCanonical=true;
        session.owner->textPreview=std::move(preview);
    }else session.owner->textPreview.reset();
    if(session.owner->canvas)session.owner->canvas->setTextOverlay(std::move(overlay));
    if(session.fontPreviewOriginal){if(session.owner->canvas){session.owner->canvas->invalidateComposite();session.owner->canvas->update();}return true;}
    const int selStart=std::min(session.caret,session.anchor),selLength=std::abs(session.caret-session.anchor);
    const auto face=textFaceAt(session.style,selStart,selLength);
    const bool toolbarChanged=face.family!=session.toolbarFace||face.style!=session.toolbarVariant;
    session.toolbarFace=face.family;session.toolbarVariant=face.style;
    if(session.owner==current()){if(glyphsChanged)refresh(true,false);else if(toolbarChanged)refresh(false,false);}
    return true;
}
void MainWindow::beginText(Point point,bool forceNew,bool extend,int clickCount){
    if(!canEditLayers()||!current()||!current()->document)return;
    auto place=[&](TextSession& session)->bool{
        const auto text=unitsOf(session.style.value);
        const auto unit=textFrame(session.owner,session.layerId,session.originX,session.originY,session.layout.width,session.layout.height).toUnit(point);
        const float x=float(unit.x*std::max(session.layout.width,1)),y=float(unit.y*std::max(session.layout.height,1));
        session.preedit.clear();
        if(clickCount>=2&&!text.isEmpty()){
            if(clickCount>=3){const int index=caretIndex(session.layout,x,y);session.anchor=lineEdge(session.layout,index,true);session.caret=lineEdge(session.layout,index,false);}
            else{const auto range=wordRange(text,characterIndex(session.layout,x,y));session.anchor=range.first;session.caret=range.second;}
            return false;
        }
        const int index=session.layout.carets.empty()?0:caretIndex(session.layout,x,y);session.caret=index;if(!extend)session.anchor=index;
        return clickCount<2&&!text.isEmpty();
    };
    auto publish=[&](bool selecting){auto* owner=current();if(canvas())canvas()->setFocus();publishTextEdit();textSelecting_=selecting;if(selecting)pointerOwner_=owner;};
    if(textSession_&&textSession_->owner==current()&&!forceNew){
        const auto placed=textFrame(textSession_->owner,textSession_->layerId,textSession_->originX,textSession_->originY,textSession_->layout.width,textSession_->layout.height);
        if(containsText(placed,point)&&!textSession_->layout.carets.empty()){publish(place(*textSession_));return;}
    }
    textSelecting_=false;
    if(textSession_&&!finishText())return;
    auto* project=current();if(!project||!project->document)return;
    TextSession session;session.owner=project;session.anchorLayerId=project->active;session.originX=point.x;session.originY=point.y;session.style=textDefaults_;
    if(!forceNew){
        for(auto layer=project->document->layers.rbegin();layer!=project->document->layers.rend();++layer){
            if(layer->group||!layer->text||!shown(*project->document,layer->id)||!containsText(layer->transform,point))continue;
            session.layerId=layer->id;session.style=*layer->text;session.originX=layer->transform.x;session.originY=layer->transform.y;
            project->active=layer->id;project->selected={layer->id};project->maskSelected=false;break;
        }
    }
    if(session.layerId.empty()){session.style.value.clear();session.style.colorRuns.clear();session.style.fontRuns.clear();session.style.red=foreground_.redF();session.style.green=foreground_.greenF();session.style.blue=foreground_.blueF();session.style.alpha=foreground_.alphaF();session.style.value=kPlaceholderText;}
    try{session.layout=text::layoutText(session.style);}catch(const std::exception& error){statusBar()->showMessage(error.what());return;}
    if(!session.layerId.empty()){
        auto found=std::find_if(project->document->layers.begin(),project->document->layers.end(),[&](const Layer& layer){return layer.id==session.layerId;});
        if(found!=project->document->layers.end())alignTextOrigin(session.originX,session.originY,session.style,session.layout,*found);
    }
    session.homeOriginX=session.originX;session.homeOriginY=session.originY;
    const bool selecting=session.layerId.empty()?false:place(session);
    if(session.layerId.empty()){session.anchor=0;session.caret=text::utf16Length(session.style.value);}
    textSession_=std::move(session);tool_=Tool::Text;publish(selecting);
}
bool MainWindow::editTextAt(Point point,int clickCount){
    if(!canEditLayers()||!current()||!current()->document)return false;
    if(transformSession_){if(transformSession_->persistent||transformSession_->corners)return false;cancelTransformSession();}
    const Layer* hit=nullptr;
    for(auto layer=current()->document->layers.rbegin();layer!=current()->document->layers.rend();++layer){
        if(layer->group||!layer->text||!shown(*current()->document,layer->id)||!containsText(layer->transform,point))continue;
        hit=&*layer;break;
    }
    if(!hit)return false;
    if(textSession_&&!finishText())return false;
    const auto id=hit->id;current()->active=id;current()->selected={id};current()->maskSelected=false;
    beginText(point,false,false,clickCount);
    return textSession_&&textSession_->layerId==id;
}
void MainWindow::beginTextPointer(Point point,Qt::KeyboardModifiers modifiers,int clickCount){
    if(!canEditLayers()||!current()||!current()->document)return;
    textHandle_=hitTextHandle(point);
    if(textHandle_>=0){textResizeStart_=textFrame(textSession_->owner,textSession_->layerId,textSession_->originX,textSession_->originY,textSession_->layout.width,textSession_->layout.height);textResizeChanged_=false;textArmPoint_=point;pointerOwner_=current();return;}
    const bool extend=modifiers.testFlag(Qt::ShiftModifier);
    const bool inside=textSession_&&textSession_->owner==current()&&containsText(textFrame(textSession_->owner,textSession_->layerId,textSession_->originX,textSession_->originY,textSession_->layout.width,textSession_->layout.height),point);
    if(clickCount>=2||extend||inside||hitsVisibleText(*current()->document,point)){beginText(point,false,extend,clickCount);return;}
    textArming_=true;textArmPoint_=point;pointerOwner_=current();
}
void MainWindow::updateTextPointer(Point point,bool finish){
    if(textHandle_>=0){if(!finish)resizeTextBox(point);else{textHandle_=-1;textResizeChanged_=false;textResizeBaseStyle_.reset();textResizeDragSize_.reset();if(auto* view=canvas())view->setDragSize({});}return;}
    if(textArming_){
        if(!finish)return;
        textArming_=false;
        if(std::hypot(point.x-textArmPoint_.x,point.y-textArmPoint_.y)>=4)beginParagraph(textArmPoint_,point);
        else beginText(textArmPoint_,false,false,1);
        return;
    }
    if(finish)textSelecting_=false;
    else if(textSelecting_)updateTextCaret(point);
}
int MainWindow::hitTextHandle(Point point){
    if(!textSession_||textSession_->owner!=current()||textSession_->layout.width<=0)return -1;
    const auto placed=textFrame(textSession_->owner,textSession_->layerId,textSession_->originX,textSession_->originY,textSession_->layout.width,textSession_->layout.height);
    const Point corners[4]={placed.fromUnit({0,0}),placed.fromUnit({1,0}),placed.fromUnit({1,1}),placed.fromUnit({0,1})};
    const auto mid=[](Point a,Point b){return Point{(a.x+b.x)*.5,(a.y+b.y)*.5};};
    const Point handles[8]={corners[0],mid(corners[0],corners[1]),corners[1],mid(corners[1],corners[2]),corners[2],mid(corners[2],corners[3]),corners[3],mid(corners[3],corners[0])};
    // The same 8 view pixels as the pointer shape, expressed in document units.
    const double reach=8*(canvas()?canvas()->pointsPerPixel():1.);
    int hit=-1;double best=reach;
    for(int index=0;index<8;++index){const double distance=std::hypot(point.x-handles[index].x,point.y-handles[index].y);if(distance<=best){best=distance;hit=index;}}
    return hit;
}
void MainWindow::resizeTextBox(Point point){
    if(!textSession_||textHandle_<0)return;
    double scaleX=1,scaleY=1;
    if(!textSession_->layerId.empty()&&textSession_->owner&&textSession_->owner->document){
        auto found=std::find_if(textSession_->owner->document->layers.begin(),textSession_->owner->document->layers.end(),[&](const Layer& layer){return layer.id==textSession_->layerId;});
        if(found!=textSession_->owner->document->layers.end()&&found->raster&&found->raster->width&&found->raster->height){scaleX=found->transform.width/found->raster->width;scaleY=found->transform.height/found->raster->height;}
    }
    const double fullWidth=std::max(16.,textResizeStart_.width/std::max(1e-6,scaleX)),fullHeight=std::max(16.,textResizeStart_.height/std::max(1e-6,scaleY));
    const int handle=textHandle_;
    // A corner scales the text itself, so it is redrawn sharp at the new size; a side handle resizes the frame and reflows the text.
    const bool cornerHandle=handle==0||handle==2||handle==4||handle==6;
    if(!textResizeChanged_){
        textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();
        textResizeBaseStyle_=textSession_->style;
        if(!cornerHandle&&!text::hasTextBox(textSession_->style)){textSession_->style.boxWidth=fullWidth;textSession_->style.boxHeight=fullHeight;}
        textResizeChanged_=true;
    }
    const auto local=textResizeStart_.toUnit(point);
    const bool west=handle==0||handle==6||handle==7,east=handle==2||handle==3||handle==4,north=handle==0||handle==1||handle==2,south=handle==4||handle==5||handle==6;
    const double minU=std::min(.9,16./fullWidth),minV=std::min(.9,16./fullHeight);
    double left=0,top=0,right=1,bottom=1;
    if(west)left=std::clamp(local.x,-4.,1.-minU);
    if(east)right=std::clamp(local.x,minU,5.);
    if(north)top=std::clamp(local.y,-4.,1.-minV);
    if(south)bottom=std::clamp(local.y,minV,5.);
    if(right-left<minU){if(west)left=right-minU;else right=left+minU;}
    if(bottom-top<minV){if(north)top=bottom-minV;else bottom=top+minV;}
    double shownWidth=0,shownHeight=0;
    if(cornerHandle&&textResizeBaseStyle_){
        // Uniform scale from the pointer, with the opposite corner held in place.
        const double factor=std::clamp(std::sqrt((right-left)*(bottom-top)),.05,40.);
        const auto& base=*textResizeBaseStyle_;auto& style=textSession_->style;
        style=base;style.fontSize=std::clamp(base.fontSize*factor,1.,1000.);
        const double applied=style.fontSize/std::max(base.fontSize,1e-6);
        style.tracking=base.tracking*applied;if(base.leading>0)style.leading=std::clamp(base.leading*applied,0.,5000.);
        for(auto& run:style.fontRuns)if(run.hasFont)run.fontSize=std::clamp(run.fontSize*applied,1.,1000.);
        if(text::hasTextBox(base)){style.boxWidth=std::clamp(base.boxWidth.value_or(fullWidth)*applied,16.,30000.);style.boxHeight=std::clamp(base.boxHeight.value_or(fullHeight)*applied,16.,30000.);}
        const auto origin=textResizeStart_.fromUnit({west?1.-applied:0.,north?1.-applied:0.});
        textSession_->originX=origin.x;textSession_->originY=origin.y;
        shownWidth=fullWidth*applied*scaleX;shownHeight=fullHeight*applied*scaleY;
    }else{
        const auto origin=textResizeStart_.fromUnit({left,top});
        textSession_->originX=origin.x;textSession_->originY=origin.y;
        textSession_->style.boxWidth=std::clamp((right-left)*fullWidth,16.,30000.);
        textSession_->style.boxHeight=std::clamp((bottom-top)*fullHeight,16.,30000.);
        shownWidth=textSession_->style.boxWidth.value_or(0)*scaleX;shownHeight=textSession_->style.boxHeight.value_or(0)*scaleY;
    }
    publishTextEdit();
    textResizeDragSize_=editing::resizeDragOutSize(shownWidth,shownHeight,point);if(auto* view=canvas())view->setDragSize(textResizeDragSize_);
}
void MainWindow::beginParagraph(Point start,Point end){
    if(!canEditLayers()||!current()||!current()->document)return;
    if(textSession_&&!finishText())return;
    auto* project=current();if(!project||!project->document)return;
    TextSession session;session.owner=project;session.anchorLayerId=project->active;session.originX=std::min(start.x,end.x);session.originY=std::min(start.y,end.y);session.style=textDefaults_;
    session.style.value.clear();session.style.colorRuns.clear();session.style.fontRuns.clear();session.style.value=kPlaceholderText;
    session.style.red=foreground_.redF();session.style.green=foreground_.greenF();session.style.blue=foreground_.blueF();session.style.alpha=foreground_.alphaF();
    session.style.boxWidth=std::clamp(std::abs(end.x-start.x),16.,30000.);session.style.boxHeight=std::clamp(std::abs(end.y-start.y),16.,30000.);
    try{session.layout=text::layoutText(session.style);}catch(const std::exception& error){statusBar()->showMessage(error.what());return;}
    session.homeOriginX=session.originX;session.homeOriginY=session.originY;
    session.anchor=0;session.caret=text::utf16Length(session.style.value);textSession_=std::move(session);tool_=Tool::Text;
    if(canvas())canvas()->setFocus();publishTextEdit();
}
void MainWindow::updateTextCaret(Point point){
    if(!textSelecting_||!textSession_||textSession_->owner!=current()||textSession_->layout.carets.empty())return;
    const auto unit=textFrame(textSession_->owner,textSession_->layerId,textSession_->originX,textSession_->originY,textSession_->layout.width,textSession_->layout.height).toUnit(point);
    const int index=caretIndex(textSession_->layout,float(unit.x*std::max(textSession_->layout.width,1)),float(unit.y*std::max(textSession_->layout.height,1)));
    if(index==textSession_->caret)return;
    textSession_->caret=index;textSession_->preedit.clear();
    auto* owner=current();publishTextEdit();textSelecting_=true;pointerOwner_=owner;
}
bool MainWindow::finishText(){
    textSelecting_=false;
    if(textFontPopup_)textFontPopup_->hide();
    if(!textSession_)return true;
    endTextFontPreview();
    auto session=std::move(*textSession_);textSession_.reset();
    auto* project=session.owner;
    auto clear=[&]{if(project){project->textPreview.reset();if(project->canvas)project->canvas->setTextOverlay({});}};
    if(!project||!project->document){clear();return true;}
    const bool blank=unitsOf(session.style.value).trimmed().isEmpty();
    auto commit=[&](const char* name,const std::function<void(Document&)>& change){
        project->history.begin(name,project->document,project->active);
        try{change(*project->document);validateDocument(*project->document);project->history.end(project->document,project->active);}
        catch(...){if(auto snapshot=project->history.cancel()){project->document=std::move(snapshot->document);project->active=std::move(snapshot->activeLayer);}textSession_=std::move(session);publishTextEdit();throw;}
    };
    try{
        if(session.layerId.empty()){
            if(blank){clear();if(project==current())refresh(false,false);return true;}
            if(!text::textRunsValid(session.style))throw std::runtime_error("Invalid text");
            auto drawn=text::rasterize(session.style);
            commit("New Text Layer",[&](Document& document){Layer layer;layer.id=newId();layer.name=layerNameFor(session.style.value);layer.text=session.style;layer.raster=drawn.raster;layer.transform={session.originX,session.originY,double(drawn.width),double(drawn.height)};const auto [insertion,parent]=layers::insertionAbove(document,session.anchorLayerId);layer.parentId=parent;const auto id=layer.id;document.layers.insert(document.layers.begin()+insertion,std::move(layer));layers::adoptClipping(document,id);project->active=id;project->selected={id};project->maskSelected=false;});
        }else{
            auto found=std::find_if(project->document->layers.begin(),project->document->layers.end(),[&](const Layer& layer){return layer.id==session.layerId;});
            if(found==project->document->layers.end()){clear();if(project==current())refresh(false,false);return true;}
            if(blank){const auto id=session.layerId;commit("Edit Text",[&](Document& document){auto layer=std::find_if(document.layers.begin(),document.layers.end(),[&](const Layer& item){return item.id==id;});if(layer!=document.layers.end())document.layers.erase(layer);if(project->active==id){project->active=document.layers.empty()?"":document.layers.back().id;project->selected={project->active};}});}
            else{
                const bool sameText=found->text&&*found->text==session.style;
                const bool sameOrigin=std::abs(session.homeOriginX-session.originX)<1e-4&&std::abs(session.homeOriginY-session.originY)<1e-4;
                if(sameText&&sameOrigin){clear();if(project==current())refresh(false,false);return true;}
                if(!text::textRunsValid(session.style))throw std::runtime_error("Invalid text");
                auto drawn=text::rasterize(session.style);
                const double scaleX=found->raster&&found->raster->width?found->transform.width/found->raster->width:1;
                const double scaleY=found->raster&&found->raster->height?found->transform.height/found->raster->height:1;
                const auto id=session.layerId;
                const double width=std::max(1.,drawn.width*scaleX),height=std::max(1.,drawn.height*scaleY);
                commit("Edit Text",[&](Document& document){auto layer=std::find_if(document.layers.begin(),document.layers.end(),[&](const Layer& item){return item.id==id;});if(layer==document.layers.end())return;layer->text=session.style;layer->raster=drawn.raster;layer->transform.x=session.originX;layer->transform.y=session.originY;layer->transform.width=width;layer->transform.height=height;});
            }
        }
        textDefaults_.fontFamily=session.style.fontFamily;textDefaults_.fontStyle=session.style.fontStyle;textDefaults_.fontSize=session.style.fontSize;
        clear();if(project==current())refresh();return true;
    }catch(const std::exception& error){if(!textSession_)textSession_=std::move(session);statusBar()->showMessage(error.what());if(textSession_)publishTextEdit();return false;}
}
void MainWindow::cancelText(){
    textSelecting_=false;
    if(textFontPopup_)textFontPopup_->hide();
    if(!textSession_)return;auto* project=textSession_->owner;textSession_.reset();
    if(project){project->textPreview.reset();if(project->canvas)project->canvas->setTextOverlay({});}
    if(project==current())refresh(false,false);
}
bool MainWindow::undoTextTyping(bool redo){
    if(!textSession_)return false;
    endTextFontPreview();
    auto& from=redo?textSession_->redo:textSession_->undo;auto& to=redo?textSession_->undo:textSession_->redo;
    if(from.empty())return true;
    to.push_back({textSession_->style,textSession_->caret,textSession_->anchor});
    const auto step=from.back();from.pop_back();
    textSession_->style=step.style;textSession_->caret=step.caret;textSession_->anchor=step.anchor;textSession_->preedit.clear();
    publishTextEdit();return true;
}
void MainWindow::endTextFontPreview(){
    if(!textSession_||!textSession_->fontPreviewOriginal)return;
    textSession_->style=std::move(*textSession_->fontPreviewOriginal);textSession_->fontPreviewOriginal.reset();publishTextEdit();
}
void MainWindow::setTextFontFace(const text::FontFace& face,bool preview){
    if(face.family.empty()||face.style.empty())return;
    if(!textSession_){
        if(!preview){
            text::setTextFont(textDefaults_,face.family,face.style,0,0);
            refreshTypeControls();
        }
        return;
    }
    auto& session=*textSession_;
    if(session.owner!=current())return;
    const bool hadPreview=session.fontPreviewOriginal.has_value();
    const auto& original=hadPreview?*session.fontPreviewOriginal:session.style;
    auto next=original;
    const int start=std::min(session.caret,session.anchor),length=std::abs(session.caret-session.anchor);
    text::setTextFont(next,face.family,face.style,start,length);
    if(next==original){
        endTextFontPreview();
        return;
    }
    if(!text::textRunsValid(next)){
        if(!preview)endTextFontPreview();
        return;
    }
    auto previous=std::exchange(session.style,std::move(next));
    if(preview){
        if(!hadPreview)session.fontPreviewOriginal=previous;
        if(!publishTextEdit()){
            session.style=std::move(previous);
            if(!hadPreview)session.fontPreviewOriginal.reset();
        }
        return;
    }
    auto before=hadPreview?std::move(*session.fontPreviewOriginal):std::move(previous);
    session.fontPreviewOriginal.reset();
    if(!publishTextEdit()){
        session.style=std::move(before);
        publishTextEdit();
        return;
    }
    session.undo.push_back({std::move(before),session.caret,session.anchor});
    session.redo.clear();
}
void MainWindow::setTextStyle(const std::string& style,bool preview){
    if(style.empty())return;
    const auto& original=textSession_?(textSession_->fontPreviewOriginal?*textSession_->fontPreviewOriginal:textSession_->style):textDefaults_;
    const int start=textSession_?std::min(textSession_->caret,textSession_->anchor):0;
    const int length=textSession_?std::abs(textSession_->caret-textSession_->anchor):0;
    setTextFontFace({textFaceAt(original,start,length).family,style},preview);
}
void MainWindow::applyTextSize(double size){
    if(!textSession_){text::setTextSize(textDefaults_,size);return;}
    endTextFontPreview();
    auto next=textSession_->style;text::setTextSize(next,size);
    if(next.fontSize==textSession_->style.fontSize&&next.fontRuns==textSession_->style.fontRuns)return;
    textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();
    textSession_->style=std::move(next);publishTextEdit();
}
void MainWindow::applyTextColor(double red,double green,double blue){
    if(!textSession_)return;
    endTextFontPreview();
    auto next=textSession_->style;
    text::setTextColor(next,red,green,blue,std::min(textSession_->caret,textSession_->anchor),std::abs(textSession_->caret-textSession_->anchor));
    if(next==textSession_->style)return;
    if(!text::textRunsValid(next))return;
    textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();
    textSession_->style=std::move(next);publishTextEdit();
}
void MainWindow::previewTextColor(double red,double green,double blue){
    if(!textSession_)return;
    text::setTextColor(textSession_->style,red,green,blue,std::min(textSession_->caret,textSession_->anchor),std::abs(textSession_->caret-textSession_->anchor));
    publishTextEdit();
}
void MainWindow::applyTextAlignment(TextAlignment alignment){if(!textSession_){textDefaults_.alignment=alignment;return;}endTextFontPreview();if(textSession_->style.alignment==alignment)return;textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->style.alignment=alignment;publishTextEdit();}
void MainWindow::applyTextTracking(double tracking){if(!textSession_)return;endTextFontPreview();tracking=std::clamp(tracking,-100.,1000.);if(textSession_->style.tracking==tracking)return;textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->style.tracking=tracking;publishTextEdit();}
void MainWindow::applyTextLeading(double leading){if(!textSession_)return;endTextFontPreview();leading=std::clamp(leading,0.,5000.);if(textSession_->style.leading==leading)return;textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->style.leading=leading;publishTextEdit();}
void MainWindow::focusTextCanvas(){if(canvas())canvas()->setFocus(Qt::OtherFocusReason);}
void MainWindow::showTextPointer(){while(QApplication::overrideCursor()&&QApplication::overrideCursor()->shape()==Qt::BlankCursor)QApplication::restoreOverrideCursor();if(auto* view=canvas())view->setCursor(Qt::IBeamCursor);}
void MainWindow::handleTextInput(QInputMethodEvent* event){
    if(!textSession_||!event)return;
    if(!event->commitString().isEmpty()){
        const auto committed=event->commitString().toUtf8().toStdString();
        textSession_->preedit.clear();
        textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();
        const int start=std::min(textSession_->caret,textSession_->anchor),length=std::abs(textSession_->caret-textSession_->anchor);
        if(!text::replaceText(textSession_->style,start,length,committed))textSession_->undo.pop_back();
        else textSession_->caret=textSession_->anchor=start+text::utf16Length(committed);
    }
    textSession_->preedit=event->preeditString().toUtf8().toStdString();
    publishTextEdit();
}
bool MainWindow::handleTextKey(QKeyEvent* event){
    if(!textSession_||!event||textSession_->owner!=current())return false;
    showTextPointer();
    const auto key=event->key();const auto modifiers=event->modifiers();
    const bool shift=modifiers.testFlag(Qt::ShiftModifier),control=modifiers.testFlag(Qt::ControlModifier),alt=modifiers.testFlag(Qt::AltModifier);
    auto move=[&](int index){textSession_->caret=index;if(!shift)textSession_->anchor=index;textSession_->preedit.clear();publishTextEdit();};
    if(key==Qt::Key_Escape){cancelText();return true;}
    if((key==Qt::Key_Return||key==Qt::Key_Enter)&&control&&!alt){finishText();return true;}
    if(control&&!alt&&!shift&&(key==Qt::Key_Z||key==Qt::Key_Y)){undoTextTyping(key==Qt::Key_Y);return true;}
    if(control&&!alt&&shift&&key==Qt::Key_Z){undoTextTyping(true);return true;}
    const auto text=unitsOf(textSession_->style.value);
    if(control&&!alt&&key==Qt::Key_A){textSession_->anchor=0;textSession_->caret=text.size();textSession_->preedit.clear();publishTextEdit();return true;}
    if(control&&!alt&&(key==Qt::Key_C||key==Qt::Key_X||key==Qt::Key_V)){
        const int start=std::min(textSession_->caret,textSession_->anchor),length=std::abs(textSession_->caret-textSession_->anchor);
        if(key!=Qt::Key_V)QGuiApplication::clipboard()->setText(text.mid(start,length));
        if(key==Qt::Key_C)return true;
        const auto pasted=key==Qt::Key_V?QGuiApplication::clipboard()->text():QString();
        textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->preedit.clear();
        if(!text::replaceText(textSession_->style,start,length,pasted.toUtf8().toStdString()))textSession_->undo.pop_back();
        else textSession_->caret=textSession_->anchor=start+text::utf16Length(pasted.toUtf8().toStdString());
        publishTextEdit();return true;
    }
    if(alt&&!control&&(key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Up||key==Qt::Key_Down)){
        const double step=shift?10.:1.;
        if(key==Qt::Key_Left||key==Qt::Key_Right)applyTextTracking(textSession_->style.tracking+(key==Qt::Key_Right?step:-step));
        else{const double current=textSession_->style.leading>0?textSession_->style.leading:text::lineHeight(textSession_->style);applyTextLeading(key==Qt::Key_Up?std::max(1.,current-step):std::min(5000.,current+step));}
        showTextPointer();return true;
    }
    if(control&&!alt&&(key==Qt::Key_Left||key==Qt::Key_Right)){move(key==Qt::Key_Left?wordBackward(text,textSession_->caret):wordForward(text,textSession_->caret));showTextPointer();return true;}
    if(key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Up||key==Qt::Key_Down||key==Qt::Key_Home||key==Qt::Key_End){
        int index=textSession_->caret;
        if(key==Qt::Key_Left)index=previousUnit(text,index);
        else if(key==Qt::Key_Right)index=nextUnit(text,index);
        else if(key==Qt::Key_Up)index=adjacentLine(textSession_->layout,index,-1);
        else if(key==Qt::Key_Down)index=adjacentLine(textSession_->layout,index,1);
        else if(key==Qt::Key_Home)index=lineEdge(textSession_->layout,index,true);
        else index=lineEdge(textSession_->layout,index,false);
        move(index);return true;
    }
    if(key==Qt::Key_Backspace||key==Qt::Key_Delete){
        int start=std::min(textSession_->caret,textSession_->anchor),length=std::abs(textSession_->caret-textSession_->anchor);
        if(length==0){if(key==Qt::Key_Backspace){const int previous=previousUnit(text,textSession_->caret);length=textSession_->caret-previous;start=previous;}else length=nextUnit(text,textSession_->caret)-textSession_->caret;}
        if(length<=0)return true;
        textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->preedit.clear();
        if(!text::replaceText(textSession_->style,start,length,{}))textSession_->undo.pop_back();
        else textSession_->caret=textSession_->anchor=start;
        publishTextEdit();return true;
    }
    if((key==Qt::Key_Return||key==Qt::Key_Enter)&&!control){
        textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->preedit.clear();
        const int start=std::min(textSession_->caret,textSession_->anchor);
        if(!text::replaceText(textSession_->style,start,std::abs(textSession_->caret-textSession_->anchor),"\n"))textSession_->undo.pop_back();
        else textSession_->caret=textSession_->anchor=start+1;
        publishTextEdit();return true;
    }
    QString typed=event->text();
    if(typed.isEmpty()&&!control&&!alt){
        if(key>=Qt::Key_A&&key<=Qt::Key_Z)typed=QChar(shift?key:key-Qt::Key_A+'a');
        else if(key>=Qt::Key_0&&key<=Qt::Key_9)typed=QChar('0'+key-Qt::Key_0);
        else if(key==Qt::Key_Space)typed=QChar(' ');
    }
    if(!control&&!alt&&!typed.isEmpty()){
        if(typed.at(0).isPrint()||typed==QString(QChar('\t'))){
            textSession_->undo.push_back({textSession_->style,textSession_->caret,textSession_->anchor});textSession_->redo.clear();textSession_->preedit.clear();
            const int start=std::min(textSession_->caret,textSession_->anchor);
            const auto utf8=typed.toUtf8().toStdString();
            if(!text::replaceText(textSession_->style,start,std::abs(textSession_->caret-textSession_->anchor),utf8))textSession_->undo.pop_back();
            else textSession_->caret=textSession_->anchor=start+text::utf16Length(utf8);
            publishTextEdit();return true;
        }
    }
    return false;
}
}
