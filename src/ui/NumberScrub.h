#pragma once
#include <functional>

class QAbstractSpinBox;
class QLabel;
class QMainWindow;

namespace compositor::ui {
// What a cancelled drag needs from the document: how many undo steps exist, and a way to undo one. A field that edits the document live
// (a shape style, say) leaves a step behind, and Escape takes it back so the drag leaves no trace.
struct ScrubHistory { std::function<int()> depth; std::function<void()> undo; };
// Makes the label a drag target for the value of its number field, as in Photoshop: dragging right raises the value and dragging left lowers it.
// Shift drags in fine steps and Ctrl in coarse ones, Escape restores the value from before the drag, and a click without movement
// focuses the field. The field is a QSpinBox or a QDoubleSpinBox; its own valueChanged and editingFinished signals carry the edit.
// The history hooks belong to this scrubber alone, so they stay with the window that created them.
// A positive stepPerPixel overrides the default drag sensitivity derived from the field's decimals.
void attachScrub(QLabel* label, QAbstractSpinBox* field, ScrubHistory history = {}, double stepPerPixel = 0.);
// The original value of the field's setting. Double-clicking the field's name restores it; a field without one is left alone.
// afterReset runs after each reset, even one that leaves the field's value unchanged, for what that value alone cannot do.
void setScrubDefault(QAbstractSpinBox* field, double value, std::function<void()> afterReset = {});
// Pairs every caption of the options bars with the number field that follows it (and the Zoom title with its field) and attaches the scrub.
void installNumberScrubbing(QMainWindow* window, ScrubHistory history = {});
}
