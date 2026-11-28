#include "NumberScrub.h"
#include "LayerPanelTokens.h"
#include "PropertyControls.h"
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSpinBox>
#include <QStyle>
#include <QToolBar>
#include <algorithm>
#include <cmath>
#include <utility>

namespace compositor::ui {
namespace {
constexpr int dragThreshold = 3;
constexpr double fineFactor = .1, coarseFactor = 10;
constexpr const char* defaultProperty = "scrubDefault";
constexpr const char* afterResetProperty = "scrubAfterReset";

class Scrubber final : public QObject {
public:
    Scrubber(QLabel* label, QAbstractSpinBox* field, ScrubHistory history, double stepPerPixel)
        : QObject(label), label_(label), field_(field), history_(std::move(history)), stepPerPixel_(stepPerPixel) {
        label->installEventFilter(this);
        label->setCursor(Qt::SplitHCursor);
    }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == label_) return labelEvent(event);
        // While a drag runs, Escape anywhere cancels it.
        if (dragging_ && event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            cancel();
            return true;
        }
        return false;
    }
private:
    bool usable() const { return field_ && field_->isEnabled() && !field_->isReadOnly(); }
    double value() const {
        if (auto* real = qobject_cast<QDoubleSpinBox*>(field_)) return real->value();
        return static_cast<QSpinBox*>(field_)->value();
    }
    void setValue(double next) {
        if (auto* real = qobject_cast<QDoubleSpinBox*>(field_)) real->setValue(next);
        else static_cast<QSpinBox*>(field_)->setValue(int(std::lround(next)));
    }
    int decimals() const { auto* real = qobject_cast<QDoubleSpinBox*>(field_); return real ? real->decimals() : 0; }
    void setHover(bool on) {
        if (label_->property("scrubHover").toBool() == on) return;
        label_->setProperty("scrubHover", on);
        label_->style()->unpolish(label_);
        label_->style()->polish(label_);
        label_->update();
    }
    // By default, drag by 1 for whole numbers or by the next-to-last decimal. Shift divides by 10 (not below the last decimal), Ctrl multiplies by 10.
    double pixelStep(Qt::KeyboardModifiers modifiers) const {
        const double unit = std::pow(10., -decimals());
        double step = decimals() == 0 ? 1. : unit * 10;
        if (stepPerPixel_ > 0) step = stepPerPixel_;
        if (modifiers.testFlag(Qt::ShiftModifier)) step = std::max(unit, step * fineFactor);
        else if (modifiers.testFlag(Qt::ControlModifier)) step *= coarseFactor;
        return step;
    }
    void drag(QMouseEvent* event) {
        const double x = event->globalPosition().x();
        if (!dragging_) {
            if (std::abs(x - pressX_) < dragThreshold) return;
            dragging_ = true;
            depthBefore_ = history_.depth ? history_.depth() : -1;
            qApp->installEventFilter(this);
        }
        // Changing the modifier mid-drag rescales only from the current position, so the value never jumps.
        if (event->modifiers() != lastModifiers_) { startValue_ = value(); rebaseX_ = x; lastModifiers_ = event->modifiers(); }
        setValue(startValue_ + (x - rebaseX_) * pixelStep(event->modifiers()));
    }
    bool labelEvent(QEvent* event) {
        switch (event->type()) {
        case QEvent::Enter:
            if (usable()) { setHover(true); label_->setCursor(Qt::SplitHCursor); }
            else label_->unsetCursor();
            break;
        case QEvent::Leave:
            if (!pressed_) setHover(false);
            break;
        case QEvent::MouseButtonPress: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton || !usable()) return false;
            pressed_ = true; dragging_ = false;
            pressX_ = rebaseX_ = mouse->globalPosition().x();
            startValue_ = originalValue_ = value();
            lastModifiers_ = mouse->modifiers();
            return true;
        }
        case QEvent::MouseButtonDblClick: {
            // The click before it only focused the field, so the double-click itself holds at most one edit: the reset.
            auto* mouse = static_cast<QMouseEvent*>(event);
            return mouse->button() == Qt::LeftButton && usable() && reset();
        }
        case QEvent::MouseMove:
            if (!pressed_) return false;
            drag(static_cast<QMouseEvent*>(event));
            return true;
        case QEvent::MouseButtonRelease: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton || !pressed_) return false;
            const bool moved = dragging_;
            finish();
            if (moved) {
                // The field commits on editingFinished, so a drag is one edit, like typing a value and pressing Enter.
                emit field_->editingFinished();
            } else {
                focusField();
            }
            setHover(label_->underMouse());
            return true;
        }
        case QEvent::Paint:
            return paint(event);
        default:
            break;
        }
        return false;
    }
    void focusField() {
        field_->setFocus(Qt::MouseFocusReason);
        if (auto* edit = field_->findChild<QLineEdit*>()) edit->selectAll();
    }
    bool reset() {
        const auto original = field_->property(defaultProperty);
        if (!original.isValid()) return false;
        // Arrow keys and the wheel leave their edit open on a focused field; close it so that the reset is a step of its own.
        emit field_->editingFinished();
        const double before = value();
        setValue(original.toDouble());
        // Committed like a typed value; an unchanged value opens no edit.
        if (value() != before) emit field_->editingFinished();
        // A field of an options bar hands the focus back: while focused it keeps its text over the model's, and Ctrl+Z must show.
        if (auto* property = dynamic_cast<PropertyNumber*>(field_); property && property->releaseFocus) {
            property->clearFocus();
            property->releaseFocus();
        } else focusField();
        if (const auto after = field_->property(afterResetProperty).value<std::function<void()>>()) after();
        return true;
    }
    void finish() {
        pressed_ = false;
        if (dragging_) { dragging_ = false; qApp->removeEventFilter(this); }
    }
    void cancel() {
        finish();
        if (value() != originalValue_) setValue(originalValue_);
        // Closes whatever edit the live values opened, now that the value is back where it was.
        emit field_->editingFinished();
        if (history_.undo && depthBefore_ >= 0 && history_.depth() > depthBefore_) history_.undo();
        setHover(label_->underMouse());
    }
    // The label paints itself, then a flat double arrow sits under the text while the pointer is over it.
    bool paint(QEvent* event) {
        static_cast<QObject*>(label_)->event(event);
        if (!label_->property("scrubHover").toBool()) return true;
        QPainter painter(label_);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor color(layer_panel::primary);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const double cx = label_->width() / 2., y = label_->height() - 3.5, half = 5, head = 2.5;
        QPainterPath arrows;
        arrows.moveTo(cx - half, y); arrows.lineTo(cx - half + head, y - head); arrows.lineTo(cx - half + head, y + head); arrows.closeSubpath();
        arrows.moveTo(cx + half, y); arrows.lineTo(cx + half - head, y - head); arrows.lineTo(cx + half - head, y + head); arrows.closeSubpath();
        painter.drawPath(arrows);
        painter.setPen(QPen(color, 1));
        painter.drawLine(QPointF(cx - half + head, y), QPointF(cx + half - head, y));
        return true;
    }
    QLabel* label_;
    QAbstractSpinBox* field_;
    ScrubHistory history_;
    double stepPerPixel_;
    bool pressed_{}, dragging_{};
    double pressX_{}, rebaseX_{}, startValue_{}, originalValue_{};
    int depthBefore_{-1};
    Qt::KeyboardModifiers lastModifiers_;
};

bool isNumberBox(QWidget* widget) { return qobject_cast<QSpinBox*>(widget) || qobject_cast<QDoubleSpinBox*>(widget); }
// The number field a widget is or holds (the host made by addNumberField wraps one).
QAbstractSpinBox* fieldIn(QWidget* widget) {
    if (!widget) return nullptr;
    if (isNumberBox(widget)) return static_cast<QAbstractSpinBox*>(widget);
    for (auto* child : widget->children())
        if (auto* box = qobject_cast<QWidget*>(child); box && isNumberBox(box)) return static_cast<QAbstractSpinBox*>(box);
    return nullptr;
}
bool isCaption(QWidget* widget) {
    auto* label = qobject_cast<QLabel*>(widget);
    return label && label->property("optionCaption").toBool() && !label->text().isEmpty() && label->text().front().isLetter();
}
void pair(const QList<QWidget*>& siblings, const ScrubHistory& history) {
    for (int i = 0; i < siblings.size(); ++i) {
        if (!isCaption(siblings[i])) continue;
        // A slider may sit between a caption and its field; anything else means the caption belongs to another control.
        for (int j = i + 1; j < siblings.size(); ++j) {
            if (auto* box = fieldIn(siblings[j])) { attachScrub(static_cast<QLabel*>(siblings[i]), box, history); break; }
            if (!qobject_cast<QAbstractSlider*>(siblings[j])) break;
        }
    }
}
}

void attachScrub(QLabel* label, QAbstractSpinBox* field, ScrubHistory history, double stepPerPixel) {
    if (!label || !field || label->findChild<QObject*>("numberScrub")) return;
    auto* scrubber = new Scrubber(label, field, std::move(history), stepPerPixel);
    scrubber->setObjectName("numberScrub");
}

void setScrubDefault(QAbstractSpinBox* field, double value, std::function<void()> afterReset) {
    if (!field) return;
    field->setProperty(defaultProperty, value);
    field->setProperty(afterResetProperty, QVariant::fromValue(std::move(afterReset)));
}

void installNumberScrubbing(QMainWindow* window, ScrubHistory hooks) {
    for (auto* bar : window->findChildren<QToolBar*>()) {
        // Captions placed straight on the bar, then those inside the groups the bar holds.
        QList<QWidget*> direct;
        for (auto* action : bar->actions())
            if (auto* widget = bar->widgetForAction(action)) direct << widget;
        pair(direct, hooks);
        for (auto* host : bar->findChildren<QWidget*>()) {
            auto* row = qobject_cast<QHBoxLayout*>(host->layout());
            if (!row) continue;
            QList<QWidget*> items;
            for (int i = 0; i < row->count(); ++i)
                if (auto* widget = row->itemAt(i)->widget()) items << widget;
            pair(items, hooks);
        }
    }
    // The Zoom bar has no caption: its bold title is the handle.
    if (auto* title = window->findChild<QLabel*>("zoomTitle"))
        if (auto* field = window->findChild<QDoubleSpinBox*>("zoomPercent")) attachScrub(title, field, hooks);
}
}
