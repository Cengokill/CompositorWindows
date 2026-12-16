#pragma once
#include "layers/LayerOperations.h"
#include "editing/Selection.h"
#include <QObject>
#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#endif
#include <QPoint>
#include <QTreeWidget>
#include <QMimeData>
#include <QImage>
#include <QSizeF>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QDrag;
class QPainter;

namespace compositor::ui {
enum class DropZone { Above, IntoGroup, Bottom };
struct DropCue { std::string id; DropZone zone{}; };
enum class MaskCommand { AddReveal, AddHide, RevealAll, HideAll, ToggleEnabled, Delete, ToggleLink, EditImage, EditMask, LoadAlpha, LoadBlack };
struct PanelState {
    const Document* document{};
    layers::SelectionState selection;
    bool maskSelected{};
    std::unordered_set<std::string> collapsed;
};
enum class LayerControlKind { Image, Mask, Link };
struct LayerActionControl {
    QString name, description;
    QRect globalRect;
    bool enabled{}, exposed{};
};
struct LayerVisibilityControl {
    QString name;
    QRect globalRect;
    bool visible{}, enabled{}, exposed{};
};
// All changes are calculated on immutable snapshots before the host starts history.
layers::EditResult dropLayers(const Document&,layers::SelectionState,const std::vector<std::string>&,
    const std::string& target,DropZone,bool copy);
layers::EditResult editMask(const Document&,layers::SelectionState,const std::string&,MaskCommand);
layers::EditResult copyMask(const Document&,layers::SelectionState,const std::string& source,const std::string& target);
std::optional<Selection> loadedSelection(const Document&,const std::string&,bool mask,editing::SelectionMode);
QSize canvasThumbnailSize(QSizeF canvas,double box);
QImage canvasLayerThumbnail(const Raster*,const Transform&,QSizeF canvas,double box=36);
double canvasMaskEdgeTone(const GrayRaster&);
QImage canvasMaskThumbnail(const GrayRaster&,const Transform&,QSizeF canvas,double box=30);

class LayerPanelController final:public QObject
#ifdef Q_OS_WIN
    ,private QAbstractNativeEventFilter
#endif
{
public:
    struct Host {
        std::function<void()> prepare;
        std::function<PanelState()> state;
        std::function<void(layers::SelectionState,bool)> select;
        std::function<void(layers::EditResult,bool)> commit;
        std::function<void(const std::string&,bool)> collapse;
        std::function<void(int)> layerCommand,maskCommand;
        std::function<void(const std::string&,bool,Qt::KeyboardModifiers)> loadSelection;
        std::function<void(const QString&)> error;
        std::function<bool()> canEdit;
        std::function<std::optional<bool>(const std::string&)> beginVisibilitySwipe;
        std::function<void(const std::string&,bool)> setVisibilityInSwipe;
        std::function<void()> endVisibilitySwipe;
        std::function<QObject*()> dragOwner;
        // A layer drag from another project window. The point is global.
        std::function<bool(const QMimeData*,QPoint,Qt::KeyboardModifiers,bool drop)> deliverExternalDrop;
        // Copy a layer from another project into this panel's list. perform is false for the live cursor.
        std::function<bool(const QMimeData*,const std::string&,DropZone,bool perform)> incomingLayerDrop;
        // Thumbnail enablement and target selection have a narrower source
        // guard than structural layer edits. Selection may retain a draft.
        std::function<bool()> targetEnabled;
        std::function<void(const std::string&,bool)> selectTarget;
    };
    LayerPanelController(QTreeWidget*,Host);
    ~LayerPanelController() override;
    void rebuild();
    void updateSelection();
    void scrollSelectionToTop();
    void setFilter(const QString& search, bool selectedOnly);
    void syncVisibilityChrome(const std::string& id, bool visible);
    QMimeData* dragMime(bool maskCopy=false,bool copy=false) const;
    bool accepts(const QMimeData*,const QPoint&,Qt::KeyboardModifiers) const;
    bool performDrop(const QMimeData*,const QPoint&,Qt::KeyboardModifiers);
    std::optional<DropCue> dropCue() const;
    int layerDragShift(const std::string&) const;
    static LayerPanelController* find(QTreeWidget*);
    void finishVisibilitySwipe();
    void refreshCursor(Qt::KeyboardModifiers,const QPoint& viewportPoint);
    std::vector<std::string> exposedVisibilityControls() const;
    std::optional<LayerVisibilityControl> visibilityControl(const std::string& id) const;
    void toggleVisibilityControl(const std::string& id);
    std::vector<std::pair<std::string,LayerControlKind>> exposedActionControls() const;
    std::optional<LayerActionControl> actionControl(const std::string&,LayerControlKind) const;
    void invokeActionControl(std::string,LayerControlKind);
    uint64_t thumbnailRenderCount()const{return thumbnailRenderCount_;}
    std::function<void(QDrag&,Qt::DropActions,Qt::DropAction)> runDrag;
protected:
    bool eventFilter(QObject*,QEvent*) override;
private:
    QTreeWidget* tree_;
    Host host_;
    QByteArray token_;
    QPoint press_;
    std::string pressId_;
    int pressColumn_{};
    Qt::KeyboardModifiers pressModifiers_{};
    bool rebuilding_{},pressed_{},dragging_{},deferSingle_{},clipOnRelease_{};
    QString search_;
    bool selectedOnly_{};
    bool filtering() const;
    bool hasHiddenSelection() const;
    void applyFilter(const PanelState&);
    std::optional<bool> visibilitySwipe_;
    struct ThumbnailCache;
    std::unique_ptr<ThumbnailCache> thumbnailCache_;
    uint64_t thumbnailRenderCount_{};
    bool modifierCursor_{};
    std::optional<int> middleScrollY_;
    void finishMiddleScroll();
#ifdef Q_OS_WIN
    bool nativeEventFilter(const QByteArray&,void*,qintptr*) override;
#endif
    QIcon thumbnail(const Layer&,bool,QSizeF);
    QRect checkRect(const QTreeWidgetItem*)const;
    void contextMenu(const QPoint&);
    void selectionChanged();
    void invoke(const std::function<void()>&);
    struct DragFeedback;
    std::unique_ptr<DragFeedback> drag_;
    void updateDragFeedback(const QMimeData*,const QPoint&,Qt::KeyboardModifiers,bool incoming=false);
    bool incomingLayerDrag(const QMimeData*) const;
    void dismissDragCue();
    void clearDragFeedback();
    void cacheDragRows();
    void paintDragFeedback(QPainter&) const;
    void autoScrollDrag();
    int shownShift(const std::string&) const;
    void armDragGhost(QDrag&,bool maskCopy) const;
};
}
