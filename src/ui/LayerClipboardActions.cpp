#include "MainWindow.h"
#include "ProjectLayerDrag.h"
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QMimeData>
#include <QStatusBar>
#include <QVariant>
#include <algorithm>
#include <cmath>

namespace compositor {
namespace {
std::shared_ptr<const Raster> trimmed(const std::shared_ptr<const Raster>& raster){
    const auto bytes=raster->rgba();
    int left=raster->width,top=raster->height,right=0,bottom=0;
    for(int y=0;y<raster->height;++y)for(int x=0;x<raster->width;++x)if(bytes[(size_t(y)*raster->width+x)*4+3]){left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+1);bottom=std::max(bottom,y+1);}
    if(right<=left||bottom<=top)return {};
    if(left==0&&top==0&&right==raster->width&&bottom==raster->height)return raster;
    return Raster::fromRgba(right-left,bottom-top,bytes.data()+(size_t(top)*raster->width+left)*4,size_t(raster->width)*4);
}
QImage rasterImage(const Raster& raster){
    const auto bytes=raster.rgba();
    return QImage(bytes.data(),raster.width,raster.height,raster.width*4,QImage::Format_RGBA8888_Premultiplied).copy();
}
QByteArray encodedPng(const QImage& image){
    QByteArray png;QBuffer buffer(&png);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"PNG");return png;
}
class LayerClipboardData final:public QMimeData{
    std::optional<Document> picture_;
    mutable std::optional<QImage> image_;
    const QImage& image()const{
        if(!image_){
            image_.emplace();
            try{if(const auto copied=editing::copyPixels(*picture_,std::nullopt,SoftwareRenderer(),nullptr,false))if(const auto merged=trimmed(copied->raster))image_=rasterImage(*merged);}
            catch(const std::exception& error){qWarning("Copied layers have no image for other applications: %s",error.what());}
        }
        return *image_;
    }
public:
    LayerClipboardData(const Document& document,const QByteArray& token){
        setData(ui::layerClipboardMime,token);
        const auto shown=shownLayerIds(document);
        if(std::any_of(document.layers.begin(),document.layers.end(),[&](const Layer& layer){return layer.raster&&shown.contains(layer.id);}))picture_=document;
    }
    QStringList formats()const override{
        auto listed=QMimeData::formats();if(picture_)listed<<"application/x-qt-image"<<"image/png";return listed;
    }
protected:
    QVariant retrieveData(const QString& type,QMetaType preferred)const override{
        if(picture_&&(type=="application/x-qt-image"||type=="image/png")){
            if(image().isNull())return {};
            if(type=="image/png")return encodedPng(image());
            return image();
        }
        return QMimeData::retrieveData(type,preferred);
    }
};
}

QMimeData* MainWindow::imageClipboardData(const Raster& raster){
    const auto image=rasterImage(raster);
    auto* mime=new QMimeData;mime->setImageData(image);mime->setData("image/png",encodedPng(image));
    return mime;
}

bool MainWindow::holdsCopiedLayers() const{
    if(!layerClip_)return false;
    const auto* mime=QApplication::clipboard()->mimeData();
    return mime&&mime->data(ui::layerClipboardMime)==layerClipToken_;
}

std::optional<QSize> MainWindow::copiedLayersSize() const{
    const auto& document=layerClip_->document;const auto bounds=layers::pixelBounds(document,true);if(!bounds)return {};
    const int left=std::max(0,int(std::floor(bounds->left+.001))),top=std::max(0,int(std::floor(bounds->top+.001)));
    const int right=std::min(document.width,int(std::ceil(bounds->right-.001))),bottom=std::min(document.height,int(std::ceil(bounds->bottom-.001)));
    if(right<=left||bottom<=top)return {};
    return QSize(right-left,bottom-top);
}

void MainWindow::releaseReplacedLayers(){
    const auto* mime=QApplication::clipboard()->mimeData();
    if(!layerClip_||!mime||mime->formats().isEmpty()||holdsCopiedLayers())return;
    layerClip_.reset();layerClipToken_.clear();
}

void MainWindow::copyLayers(){
    auto* project=current();if(!project||!project->document||!canEditLayers())return;
    auto clip=layers::extractLayers(*project->document,layerSelection());
    if(clip.roots.empty())return;
    const auto token=QByteArray::fromStdString(newId());
    auto* mime=new LayerClipboardData(clip.document,token);
    layerClip_=std::move(clip);layerClipToken_=token;
    QApplication::clipboard()->setMimeData(mime);
}

void MainWindow::pasteCopiedLayers(bool inPlace){
    auto* project=current();if(!project||!project->document||!canEditLayers())return;
    std::size_t released=0;
    auto pasted=layers::pasteLayers(*layerClip_,*project->document,project->active,inPlace,{},&released);
    if(!pasted.changed)return;
    edit(pasted.action.c_str(),[&](Document& document){
        document=std::move(pasted.document);document.selection.reset();
        project->active=pasted.selection.primary;project->selected=pasted.selection.ids;project->maskSelected=false;
        for(const auto& layer:document.layers)if(layer.id==project->active)project->collapsedGroups.erase(layer.parentId);
    },true,true);
    if(released)statusBar()->showMessage("Pasted without clipping: the adjustment's base layer is not beside it",5000);
}
}
