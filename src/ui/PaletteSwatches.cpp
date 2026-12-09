#include "PaletteSwatches.h"
#include "LayerPanelTokens.h"
#include "ToolbarControls.h"
#include <QAction>
#include <QPainter>
#include <QPainterPath>
#include <QShowEvent>
#include <QToolButton>

namespace compositor::ui {
namespace {
namespace t=layer_panel;
QPainterPath rounded(QRectF rectangle,double radius){QPainterPath path;path.addRoundedRect(rectangle,radius,radius);return path;}
class SwatchButton final:public QToolButton {
    QColor color_;
    QRectF gap_;
public:
    explicit SwatchButton(QWidget* parent):QToolButton(parent){setFixedSize(24,24);setFocusPolicy(Qt::StrongFocus);setAutoRaise(true);}
    void setColor(QColor value){if(color_!=value){color_=value;update();}}
    // A clear band around the swatch in front, in this button's coordinates, so the front one reads as sitting on top.
    void setGap(QRectF value){gap_=value;update();}
protected:
    bool hitButton(const QPoint& point)const override{return rounded(QRectF(0,0,24,24),t::colorWellRadius).contains(point);}
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        if(!gap_.isEmpty()){QPainterPath visible;visible.addRect(rect());painter.setClipPath(visible.subtracted(rounded(gap_,t::colorWellRadius+2)));}
        paintColorSwatch(painter,QRectF(0,0,24,24),color_,isEnabled(),hasFocus());
    }
};
// Reset and Swap: small icons inside larger click areas.
class UtilityButton final:public QToolButton {
    bool reset_;
public:
    UtilityButton(bool reset,QWidget* parent):QToolButton(parent),reset_(reset){setFixedSize(20,20);setAutoRaise(true);setFocusPolicy(Qt::StrongFocus);}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        if(isEnabled()&&underMouse())painter.fillPath(rounded(QRectF(rect()),4),QColor(isDown()?t::pressed:t::hover));
        painter.setOpacity(isEnabled()?1:.4);
        if(reset_){
            // A square split into black and white, the colors Reset goes back to.
            const QRectF square(6,6,8,8);const auto shape=rounded(square,2);
            painter.fillPath(shape,Qt::white);
            QPainterPath black;black.moveTo(square.topLeft());black.lineTo(square.topRight());black.lineTo(square.bottomLeft());black.closeSubpath();
            painter.fillPath(shape.intersected(black),Qt::black);
            painter.setPen(QPen(QColor(t::swatchOutline),.75));painter.setBrush(Qt::NoBrush);painter.drawPath(rounded(square.adjusted(.375,.375,-.375,-.375),1.625));
        }else{
            // Two opposed arrows: the colors trade places.
            painter.setPen(QPen(QColor(t::secondary),1,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));painter.setBrush(Qt::NoBrush);
            QPainterPath arrows;
            arrows.moveTo(15,7.5);arrows.lineTo(5,7.5);arrows.moveTo(7.5,5);arrows.lineTo(5,7.5);arrows.lineTo(7.5,10);
            arrows.moveTo(5,12.5);arrows.lineTo(15,12.5);arrows.moveTo(12.5,10);arrows.lineTo(15,12.5);arrows.lineTo(12.5,15);
            painter.drawPath(arrows);
        }
        if(hasFocus()){painter.setOpacity(1);painter.setPen(QPen(QColor(t::accent),1));painter.setBrush(Qt::NoBrush);painter.drawPath(rounded(QRectF(.5,.5,19,19),4));}
    }
};
}
PaletteSwatches::PaletteSwatches(const std::array<QAction*,4>& actions,QWidget* parent):QWidget(parent){
    setStyleSheet("QToolButton { padding: 0; border: 0; min-width: 0; min-height: 0; background: transparent; }");setObjectName("paletteSwatches");setAccessibleName("Foreground and background colors");
    // The overlapping swatches, then Reset and Swap side by side beneath them, within the one-column rail's 40 pixels.
    setFixedSize(40,60);
    auto* background=new SwatchButton(this);background->move(14,12);background->setGap(QRectF(-14,-14,28,28));buttons_[1]=background;
    buttons_[0]=new SwatchButton(this);buttons_[0]->move(2,0);
    buttons_[2]=new UtilityButton(false,this);buttons_[2]->move(20,40);
    buttons_[3]=new UtilityButton(true,this);buttons_[3]->move(0,40);
    const std::array<const char*,4> names{"Foreground color","Background color","Swap colors","Default colors"};
    const std::array<const char*,4> tips{"Foreground color","Background color","Swap foreground and background (X)","Default colors (D)"};
    for(size_t index=0;index<buttons_.size();++index){actions[index]->setToolTip(tips[index]);buttons_[index]->setDefaultAction(actions[index]);buttons_[index]->setAccessibleName(names[index]);buttons_[index]->setToolTip(tips[index]);}
    setTabOrder(buttons_[0],buttons_[1]);setTabOrder(buttons_[1],buttons_[3]);setTabOrder(buttons_[3],buttons_[2]);
    buttons_[1]->stackUnder(buttons_[0]);
    buttons_[0]->raise();
    setColors(Qt::black,Qt::white);
}
void PaletteSwatches::showEvent(QShowEvent* event){
    QWidget::showEvent(event);
    buttons_[1]->stackUnder(buttons_[0]);
    buttons_[0]->raise();
}
void PaletteSwatches::setColors(QColor foreground,QColor background){static_cast<SwatchButton*>(buttons_[0])->setColor(foreground);static_cast<SwatchButton*>(buttons_[1])->setColor(background);}
QWidget* PaletteSwatches::swatch(bool background)const{return buttons_[size_t(background)];}
}
