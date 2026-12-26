#pragma once
#include "Selection.h"
#include <string>

namespace compositor::editing {
// Selection.swift and EditorCanvas.swift at the pinned upstream revision.
enum class LassoKind { Freehand, Polygonal, Rectangle, Ellipse };
struct LassoDraft {
    std::vector<Point> points;
    std::optional<Point> cursor;
    SelectionMode mode{SelectionMode::Replace};
    LassoKind kind{LassoKind::Freehand};
    std::optional<Point> anchor;
};
struct SelectionGestureResult {
    std::optional<SelectionOutline> selection;
    std::string historyName;
    // False for a degenerate Add/Subtract or subtracting from absent selection.
    // A host still suppresses an edit whose resulting selection equals its input.
    bool requestsEdit{};
};
enum class PolygonPressResult { Ignored, Extended, FinishRequested };
class SelectionGesture {
public:
    void begin(Point, LassoKind, SelectionMode, bool shiftAtPress = false);
    const std::optional<LassoDraft>& draft() const { return draft_; }
    bool active() const { return draft_.has_value(); }
    bool marquee() const;
    SelectionMode cursorMode(bool shift, bool option, SelectionMode choice) const;
    // Drag events: freehand extends, polygon updates only its rubber endpoint,
    // marquee uses the fresh-Shift latch and always fromCenter=false.
    void move(Point, bool shift = false);
    void moveCursor(std::optional<Point>);
    void modifiersChanged(bool shift);
    // Space held mid-drag. Until endMarqueeMove(), move() takes unsnapped pointers and
    // translates the Marquee by their whole-pixel offset from this one, keeping its size.
    void beginMarqueeMove(Point pointer);
    void endMarqueeMove() { marqueeMove_.reset(); }
    bool movingMarquee() const { return marqueeMove_.has_value(); }
    // Use VIEW-space distance from the mapped first point, in logical points.
    // A click within 8 points of the first corner closes only when the polygon has
    // three corners and an earlier corner lay outside that radius, so dense corners
    // near the start do not close it. A double click is an ordinary corner here.
    // A closing click is not appended; call finish() for FinishRequested.
    PolygonPressResult polygonPress(Point, double viewDistanceFromFirst);
    bool extend(Point);
    // Direct session operation preserves the source's programmatic centered box.
    // Canvas code calls move() instead because Option means Subtract there.
    void dragMarquee(Point, bool square, bool fromCenter);
    void removeLast();
    void cancel();
    // Focus loss keeps polygonal drafts; cancels freehand and marquee drafts.
    void interrupt();
    SelectionOutline outline(bool antialiased = true) const;
    // Pure geometry until this operation; neither this class nor finish allocates
    // canvas coverage, mutates a Document, or opens a History transaction.
    std::optional<SelectionGestureResult> finish(const std::optional<SelectionOutline>& current,
        int canvasWidth, int canvasHeight, bool antialiased = true);
private:
    // The Marquee as it was when the move began; each move offsets from it so no fraction accumulates.
    struct MarqueeMove {
        Point pointer;
        Point anchor;
        std::vector<Point> points;
        std::optional<Point> dragPoint;
    };
    std::optional<LassoDraft> draft_;
    std::optional<Point> marqueeDragPoint_;
    std::optional<MarqueeMove> marqueeMove_;
    // View distance from the first corner at which each polygon corner was placed.
    std::vector<double> viewDistances_;
    bool constrainArmed_{};
};
// Source dragSelection: Shift chooses the largest axis, choosing X on ties.
// Final whole-pixel rounding belongs to moveSelectionCoverage/outline.moved.
Point selectionMoveOffset(Point start, Point current, bool shift);
// Source autoscroll: 12-point margin, 2+0.4*overshoot, cap40 points/frame.
// Host calls at60Hz, pans, then re-maps its stationary VIEW pointer to document.
Point selectionAutoscrollDelta(Rect visibleView, Point pointerInView);
struct SelectionStatusSize {
    int width{}, height{};
    bool operator==(const SelectionStatusSize&) const = default;
};
// The two halves of Source EditorSession.selectionSize; the draft's size wins when it has one.
// A dragged Marquee's rounded size, not clipped. Nothing for any other draft.
std::optional<SelectionStatusSize> marqueeDraftSize(const std::optional<LassoDraft>&);
// The selection's bounds within the canvas, expanded to whole pixels.
// Nothing for no selection, an empty one, or one wholly off the canvas.
std::optional<SelectionStatusSize> committedSelectionSize(const std::optional<Selection>&,
    int canvasWidth, int canvasHeight);
// Source EditorSession.selectionFeather: the selection's total feather in whole pixels, at least 1.
// Nothing for no selection, a hard edge, or while a new outline is being drawn.
std::optional<int> selectionStatusFeather(const std::optional<Selection>&, bool drafting);
// Source EditorSession.dragOutSize: the label beside the pointer while something is dragged out, and the
// document point it sits beside. Overlay text only; it never reaches the document or its history.
struct DragOutSize {
    std::string text;
    Point corner;
    bool operator==(const DragOutSize&) const = default;
};
// A shape's box: its width and height at the corner on the dragged point's side of the press, so a reversed or
// centered drag labels the corner being dragged. A line: the length between the box's opposite corners, at that end.
std::optional<DragOutSize> boxDragOutSize(Point anchor, Point dragged, Rect box, bool line = false);
// A dragged Marquee's size at its dragged corner. Nothing for any other draft.
std::optional<DragOutSize> marqueeDragOutSize(const std::optional<LassoDraft>&);
// A Move tool resize: the layer's whole-pixel size, beside the pointer.
DragOutSize resizeDragOutSize(double width, double height, Point pointer);
DragOutSize rotationDragOutSize(double degrees, Point pointer);
// Source drawDragOutSize: a label of this view size 14 points above and right of the corner, flipped to the
// other side within 4 points of the view's right or top edge, then kept 4 points inside the view.
Rect dragOutLabelBox(Point corner, double width, double height, Rect view);
}
