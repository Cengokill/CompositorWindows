#include "PaletteDialog.h"
#include <QPainter>
#include <QAccessibleWidget>
#include <QKeyEvent>
#include <mutex>
#include <QMouseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSpinBox>
#include <QLineEdit>
#include <QLabel>
#include <QPainterPath>
#include <QAbstractButton>
#include "AccentColor.h"
#include <QDialogButtonBox>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>
namespace compositor {
using namespace effects_tools;
namespace {
QColor rgb(PaletteColor c){return QColor::fromRgbF(c.red,c.green,c.blue);}
// Scalar controls use real QObject lifetimes, so a removed picker cannot
// mutate a dead widget through a retained value pattern. The strict Windows
// UIA may substitute a default for unsupported reads; clients can query
// without defaults. The superseded exact-HRESULT failure is retained.
class PaletteValueWidget : public QWidget {
public:
    std::function<double()> read;
    std::function<void(double)> write;
    double maximum{100};
    QString unit{QStringLiteral(" percent")};
    bool scalar{};
    using QWidget::QWidget;
    double valueNumber() const { return read ? read() : 0; }
    void setValueNumber(double next) {
        if(isEnabled() && write && std::isfinite(next))write(std::clamp(next,0.,maximum));
    }
    void notifyValue() {
        if(QAccessible::isActive()){QAccessibleValueChangeEvent event(this,valueNumber());QAccessible::updateAccessibility(&event);}
    }
};
class AccessiblePaletteValue final : public QAccessibleWidget, public QAccessibleValueInterface {
public:
    explicit AccessiblePaletteValue(PaletteValueWidget* field):QAccessibleWidget(field,QAccessible::Slider){}
    PaletteValueWidget* field() const { return static_cast<PaletteValueWidget*>(widget()); }
    void* interface_cast(QAccessible::InterfaceType type) override {
        return type==QAccessible::ValueInterface ? static_cast<QAccessibleValueInterface*>(this) : QAccessibleWidget::interface_cast(type);
    }
    QVariant currentValue() const override { return field()->valueNumber(); }
    QVariant minimumValue() const override { return 0.; }
    QVariant maximumValue() const override { return field()->maximum; }
    QVariant minimumStepSize() const override { return 1.; }
    void setCurrentValue(const QVariant& input) override {
        bool valid=false;const auto next=input.toDouble(&valid);if(valid)field()->setValueNumber(next);
    }
    QString text(QAccessible::Text type) const override {
        return type==QAccessible::Value ? QString::number(std::round(field()->valueNumber()))+field()->unit : QAccessibleWidget::text(type);
    }
    QStringList actionNames() const override {
        auto actions=QStringList{increaseAction(),decreaseAction()};
        if(field()->focusPolicy()!=Qt::NoFocus)actions.append(setFocusAction());
        return actions;
    }
    void doAction(const QString& action) override {
        if(!field()->isEnabled())return;
        if(action==increaseAction())field()->setValueNumber(field()->valueNumber()+1);
        else if(action==decreaseAction())field()->setValueNumber(field()->valueNumber()-1);
        else QAccessibleWidget::doAction(action);
    }
    QStringList keyBindingsForAction(const QString& action) const override {
        if(field()->focusPolicy()!=Qt::NoFocus){
            if(action==increaseAction())return {QStringLiteral("Up")};
            if(action==decreaseAction())return {QStringLiteral("Down")};
        }
        return QAccessibleWidget::keyBindingsForAction(action);
    }
};
void installPaletteAccessibility() {
    static std::once_flag installed;
    std::call_once(installed,[]{QAccessible::installFactory([](const QString&,QObject* object)->QAccessibleInterface*{
        if(auto* field=dynamic_cast<PaletteValueWidget*>(object);field&&field->scalar)return new AccessiblePaletteValue(field);
        return nullptr;
    });});
}
class ColorField:public PaletteValueWidget {
public:
    PickerHSB value;bool hue{};std::function<void(double,double)> changed;
    // Components are assigned directly to the retained HSB value. A gray or
    // black color must not erase the hue/saturation chosen through a control.
    std::function<void(int,double)> componentChanged;
    std::array<PaletteValueWidget*,2> axes{};
    ColorField(bool strip,QWidget*parent):PaletteValueWidget(parent),hue(strip){
        installPaletteAccessibility();scalar=hue;setFixedSize(hue?32:256,256);setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(hue?"Hue":"Saturation and brightness");
        if(hue){
            scalar=true;maximum=360;unit=QStringLiteral(" degrees");
            read=[this]{return value.hue;};write=[this](double next){if(componentChanged)componentChanged(0,next);};
            setAccessibleDescription("Up and Down change hue by one degree. Hold Shift for ten degrees.");
        }else{
            setAccessibleDescription("Left and Right change saturation. Up and Down change brightness. Hold Shift for ten percent.");
            for(size_t index=0;index<axes.size();++index){
                auto* axis=axes[index]=new PaletteValueWidget(this);axis->scalar=true;
                axis->setAccessibleName(index==0?"Saturation":"Brightness");
                axis->setObjectName(index==0?"paletteSaturation":"paletteBrightness");
                axis->setGeometry(rect());axis->setAttribute(Qt::WA_TransparentForMouseEvents);axis->setAttribute(Qt::WA_NoSystemBackground);axis->setFocusPolicy(Qt::NoFocus);
                axis->read=[this,index]{return (index==0?value.saturation:value.brightness)*100;};
                axis->write=[this,index](double next){if(componentChanged)componentChanged(int(index)+1,next/100);};
            }
        }
    }
    void changedValues(PickerHSB next){
        const auto old=value;value=next;update();
        if(hue){if(old.hue!=value.hue)notifyValue();}
        else{if(old.saturation!=value.saturation)axes[0]->notifyValue();if(old.brightness!=value.brightness)axes[1]->notifyValue();}
    }
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        if(hue){
            // A slim rounded strip with a pointer on each side, so the chosen hue is readable at the ends too.
            const QRectF strip(9,0.5,width()-18,height()-1);QPainterPath clip;clip.addRoundedRect(strip,6,6);
            QLinearGradient gradient(0,0,0,height());for(int i=0;i<=6;++i)gradient.setColorAt(i/6.,rgb(PickerHSB{360-i*60.,1,1}.rgb()));
            p.fillPath(clip,gradient);p.setPen(QColor(0,0,0,140));p.drawPath(clip);
            const double y=(1-value.hue/360)*height();
            for(const bool left:{true,false}){
                const double edge=left?strip.left()-1:strip.right()+1,tip=left?edge+7:edge-7;
                QPainterPath pointer;pointer.moveTo(edge,y-5);pointer.lineTo(tip,y);pointer.lineTo(edge,y+5);pointer.closeSubpath();
                p.setPen(QPen(QColor(0,0,0,200),1.5));p.setBrush(Qt::white);p.drawPath(pointer);
            }
        }else{
            QPainterPath clip;clip.addRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);
            QLinearGradient horizontal(0,0,width(),0);horizontal.setColorAt(0,Qt::white);horizontal.setColorAt(1,rgb(PickerHSB{value.hue,1,1}.rgb()));p.fillPath(clip,horizontal);
            QLinearGradient vertical(0,0,0,height());vertical.setColorAt(0,QColor(0,0,0,0));vertical.setColorAt(1,Qt::black);p.fillPath(clip,vertical);
            p.setPen(QColor(0,0,0,140));p.setBrush(Qt::NoBrush);p.drawPath(clip);
            // The marker is filled with the selected color; a dark outer ring and a white ring keep it legible on any field color.
            const QPointF at(std::clamp(value.saturation,0.,1.)*width(),(1-std::clamp(value.brightness,0.,1.))*height());
            p.setBrush(rgb(value.rgb()));p.setPen(QPen(QColor(0,0,0,170),4.5));p.drawEllipse(at,7,7);
            p.setPen(QPen(Qt::white,2.5));p.drawEllipse(at,7,7);
        }
        if(hasFocus()){p.setBrush(Qt::NoBrush);p.setPen(QPen(QColor(ui::accentBlue),2));p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),hue?6:7.5,hue?6:7.5);}
    }
    void choose(QPointF point){if(changed)changed(std::clamp(point.x()/width(),0.,1.),std::clamp(point.y()/height(),0.,1.));}
    void mousePressEvent(QMouseEvent*event)override{if(event->button()==Qt::LeftButton)choose(event->position());}
    void mouseMoveEvent(QMouseEvent*event)override{if(event->buttons()&Qt::LeftButton)choose(event->position());}
    void focusInEvent(QFocusEvent* event)override{QWidget::focusInEvent(event);update();}
    void focusOutEvent(QFocusEvent* event)override{QWidget::focusOutEvent(event);update();}
    void keyPressEvent(QKeyEvent* event)override{
        if(event->modifiers() & ~Qt::ShiftModifier){QWidget::keyPressEvent(event);return;}
        const double step=event->modifiers().testFlag(Qt::ShiftModifier)?10.:1.;
        if(hue&&(event->key()==Qt::Key_Up||event->key()==Qt::Key_Down))setValueNumber(value.hue+(event->key()==Qt::Key_Up?step:-step));
        else if(!hue&&(event->key()==Qt::Key_Left||event->key()==Qt::Key_Right))axes[0]->setValueNumber(value.saturation*100+(event->key()==Qt::Key_Right?step:-step));
        else if(!hue&&(event->key()==Qt::Key_Up||event->key()==Qt::Key_Down))axes[1]->setValueNumber(value.brightness*100+(event->key()==Qt::Key_Up?step:-step));
        else {QWidget::keyPressEvent(event);return;}
        event->accept();
    }
};
// The New swatch only displays; the Current swatch is a button that restores the color the picker opened with.
// Neither is a QPushButton, so the dialog chrome does not turn them into its capsules.
class ColorSwatch final : public QAbstractButton {
public:
    QColor color;
    ColorSwatch(bool interactive,QWidget* parent):QAbstractButton(parent){
        setFixedSize(96,32);
        if(interactive){setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);}
        else{setFocusPolicy(Qt::NoFocus);setAttribute(Qt::WA_TransparentForMouseEvents);}
    }
    // Enter activates the focused swatch, as on any button, instead of accepting the dialog.
    void keyPressEvent(QKeyEvent* event)override{
        if(event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter){click();event->accept();}
        else QAbstractButton::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const QRectF box=QRectF(rect()).adjusted(.5,.5,-.5,-.5);
        p.setBrush(color);p.setPen(QColor(0,0,0,140));p.drawRoundedRect(box,8,8);
        if(focusPolicy()!=Qt::NoFocus&&(hasFocus()||underMouse())){
            p.setBrush(Qt::NoBrush);p.setPen(QPen(hasFocus()?QColor(ui::accentBlue):QColor(255,255,255,140),2));p.drawRoundedRect(box.adjusted(1.5,1.5,-1.5,-1.5),7,7);
        }
    }
};
class PaletteChannel final : public QSpinBox {
    void keyPressEvent(QKeyEvent* event)override{
        if(event->key()==Qt::Key_Up||event->key()==Qt::Key_Down){
            const int step=event->modifiers().testFlag(Qt::ShiftModifier)?10:1;
            setValue(value()+(event->key()==Qt::Key_Up?step:-step));event->accept();
        }else QSpinBox::keyPressEvent(event);
    }
};
}
struct PaletteDialog::Impl {
    PaletteDialog* owner;PickerHSB hsb;PaletteColor original;bool restored{};ColorField *field,*hue;std::array<QSpinBox*,3> channels{};QLineEdit*hex;ColorSwatch *newSwatch,*currentSwatch;
    Impl(PaletteDialog*dialog,PaletteColor start):owner(dialog),original(start){hsb.setRGB(start);auto*page=new QVBoxLayout(owner);auto*row=new QHBoxLayout;page->addLayout(row);field=new ColorField(false,owner);field->setObjectName("paletteField");hue=new ColorField(true,owner);hue->setObjectName("paletteHue");row->addWidget(field);row->addWidget(hue);auto*side=new QVBoxLayout;row->addLayout(side);newSwatch=new ColorSwatch(false,owner);newSwatch->setObjectName("paletteNew");newSwatch->setAccessibleName("New color");currentSwatch=new ColorSwatch(true,owner);currentSwatch->setObjectName("paletteCurrent");currentSwatch->setAccessibleName("Current color");currentSwatch->setAccessibleDescription("Restores the color the picker opened with.");currentSwatch->setToolTip("Restore the current color");currentSwatch->color=rgb(original);auto*swatches=new QGridLayout;side->addLayout(swatches);swatches->addWidget(newSwatch,0,0);swatches->addWidget(new QLabel("New"),0,1);swatches->addWidget(currentSwatch,1,0);swatches->addWidget(new QLabel("Current"),1,1);side->addStretch(1);connect(currentSwatch,&QAbstractButton::clicked,owner,[this]{hsb.setRGB(original);restored=true;sync();});auto*grid=new QGridLayout;side->addLayout(grid);const char*labels[]{"Red","Green","Blue"};for(int i=0;i<3;++i){auto*spin=new PaletteChannel;channels[i]=spin;spin->setRange(0,255);spin->setObjectName(QString("paletteRGB%1").arg(i));spin->setAccessibleName(labels[i]);auto*name=new QLabel(labels[i]);name->setBuddy(spin);grid->addWidget(name,i,0);grid->addWidget(spin,i,1);connect(spin,&QSpinBox::valueChanged,owner,[this,i](int v){auto color=hsb.rgb().quantized();double*component[]{&color.red,&color.green,&color.blue};*component[i]=v/255.;hsb.setRGB(color);sync();});}hex=new QLineEdit;hex->setObjectName("paletteHex");hex->setAccessibleName("Hex color");grid->addWidget(new QLabel("#"),3,0);grid->addWidget(hex,3,1);connect(hex,&QLineEdit::editingFinished,owner,[this]{if(auto color=PaletteColor::fromHex(hex->text().toStdString()))hsb.setRGB(*color);sync();});auto*footer=new QHBoxLayout;page->addLayout(footer);auto*hint=new QLabel("Click the canvas to sample");hint->setObjectName("paletteHint");footer->addWidget(hint,1);auto*buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);footer->addWidget(buttons);connect(buttons,&QDialogButtonBox::accepted,owner,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,owner,&QDialog::reject);field->changed=[this](double x,double y){hsb.saturation=x;hsb.brightness=1-y;sync();};hue->changed=[this](double,double y){hsb.hue=(1-y)*360;sync();};field->componentChanged=hue->componentChanged=[this](int component,double next){if(component==0)hsb.hue=next;else if(component==1)hsb.saturation=next;else hsb.brightness=next;sync();};}
    void sync(){auto color=hsb.rgb().quantized();if(color!=original.quantized())restored=false;const double values[]{color.red,color.green,color.blue};for(int i=0;i<3;++i){QSignalBlocker block(channels[i]);channels[i]->setValue(int(std::round(values[i]*255)));}if(!hex->hasFocus()){QSignalBlocker block(hex);hex->setText(QString::fromStdString(color.hex()));}field->changedValues(hsb);hue->changedValues(hsb);newSwatch->color=rgb(color);newSwatch->update();if(owner->onPreview)owner->onPreview(color);}
};
PaletteDialog::PaletteDialog(PaletteColor original,const QString&title,QWidget*parent):QDialog(parent,Qt::Tool),impl_(std::make_unique<Impl>(this,original)){impl_->sync();setWindowTitle(title);setModal(false);setSizeGripEnabled(false);}
// The studio chrome wraps the layout when the window is polished, so the fixed size is set on the layout in place at show time.
void PaletteDialog::showEvent(QShowEvent*event){layout()->setSizeConstraint(QLayout::SetFixedSize);QDialog::showEvent(event);}
PaletteDialog::~PaletteDialog()=default;
PaletteColor PaletteDialog::color()const{return impl_->hsb.rgb().quantized();}
bool PaletteDialog::restored()const{return impl_->restored;}
void PaletteDialog::sample(PaletteColor color){impl_->hsb.setRGB(color);impl_->sync();}
}
