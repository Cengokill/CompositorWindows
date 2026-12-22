#include "MainWindow.h"
#include "imaging/cmyk.h"
#include "AppLogging.h"
#include "PropertyControls.h"
#include "StaWorker.h"
#include "persistence/ProjectStore.h"
#include "imaging/wic_codec.h"
#include "imaging/heif_codec.h"
#include "imaging/gif_codec.h"
#include "imaging/psd/PsdDocument.h"
#include "imaging/psd/PsdWriter.h"
#include <QSlider>
#include "core/DocumentExport.h"
#include "ImportActions.h"
#include "ImportCommit.h"
#include "RawImportDialog.h"
#include "ProjectOpenDialog.h"
#include "RecentProjects.h"
#include "WorkspaceDropQueue.h"
#include "VirtualImageDrop.h"
#include "ProjectLayerDrag.h"
#include "ProjectLayerCopyJob.h"
#include "ExportProgressDialog.h"
#include "ToolbarControls.h"
#include "LayerPanelWidgets.h"
#include "GlassDialog.h"
#include "LayerExportNames.h"
#include "LayerCopyCommit.h"
#include <QDir>
#include <QDialog>
#include <QFrame>
#include <QFileInfo>
#include <QRegularExpression>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QColorDialog>
#include <QBuffer>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QFile>
#include <QApplication>
#include <QTimer>
#include <QStatusBar>
#include <QPushButton>
#include <QCheckBox>
#include <QTabBar>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QProgressDialog>
#include <QStatusBar>
#include <QSignalBlocker>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QSettings>
#include <QSet>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QTabBar>
#include <QMenuBar>
#include <QMenu>
#include <QThread>
#include <QEventLoop>
#include <QScreen>
#include <QStyle>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextOption>
#include <QVBoxLayout>
#include <commdlg.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>
#include <limits>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>

namespace compositor {
#pragma comment(lib, "comdlg32.lib")
static std::filesystem::path nativePath(const QString&s){return std::filesystem::path(s.toStdWString());}
static void reportPickerBusy(MainWindow* window){
    logging::trace("native picker ignored because another picker is active");
    window->statusBar()->showMessage("A file picker is already open",5000);
}
namespace {
void showPdfImportError(QWidget* owner, const QString& title, const QString& error, const char* name = "pdfImportError") {
    QDialog dialog(owner);
    dialog.setObjectName(name);
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    auto* body = new QHBoxLayout;
    layout->addLayout(body);

    auto* icon = new QLabel(&dialog);
    icon->setPixmap(dialog.style()->standardIcon(QStyle::SP_MessageBoxCritical)
        .pixmap(QSize(48, 48), dialog.devicePixelRatioF()));
    body->addWidget(icon, 0, Qt::AlignTop);

    auto* text = new QTextEdit(&dialog);
    text->setReadOnly(true);
    text->setFrameShape(QFrame::NoFrame);
    text->setStyleSheet("QTextEdit { background: transparent; border: none; }");
    text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    text->setPlainText(error);
    text->ensurePolished();
    const auto available = owner->screen()->availableGeometry();
    const int textWidth = std::clamp(available.width() - 120, 1, 520);
    text->setFixedWidth(textWidth);
    text->document()->setTextWidth(textWidth);
    text->setFixedHeight(std::min(int(std::ceil(text->document()->size().height())) + 2, available.height() / 2));
    body->addWidget(text);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    buttons->button(QDialogButtonBox::Ok)->setFocus();
    dialog.exec();
}

template<class Load> bool loadProjectBatch(QWidget* owner,const QStringList& paths,Load&& load){
    bool opened=false;
    for(const auto& path:paths){
        try{opened=load(path)||opened;}
        catch(const std::exception& error){QMessageBox message(QMessageBox::Critical,"Open Compositor Project",QString("Could not open %1.\n\n%2").arg(QDir::toNativeSeparators(path),QString::fromUtf8(error.what())),QMessageBox::Ok,owner);message.setObjectName("projectOpenError");message.exec();}
    }
    return opened;
}
QStringList nativeImportPaths(HWND owner,const QString& directory,bool includePdfs){
    // This function runs outside Qt's GUI thread. Keeping the native modal
    // loop away from Qt prevents qwindows/comdlg re-entry from corrupting
    // Qt's object tree.
    static constexpr wchar_t imageFilter[] =
        L"Images\0*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.gif;*.exr;*.hdr;*.heic;*.heif;*.psd;*.psb;*.svg;*.cr2;*.nef;*.arw;*.dng;*.raw";
    static constexpr wchar_t allFilesFilter[] = L"\0All files\0*.*\0";
    std::wstring filter(imageFilter, std::size(imageFilter) - 1);
    if (includePdfs) filter += L";*.pdf";
    filter.append(allFilesFilter, std::size(allFilesFilter) - 1);
    std::wstring buffer(32768,L'\0');
    const auto initial=directory.toStdWString();
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.lpstrFilter=filter.c_str();
    dialog.lpstrFile=buffer.data();
    dialog.nMaxFile=DWORD(buffer.size());
    dialog.lpstrInitialDir=initial.empty()?nullptr:initial.c_str();
    dialog.lpstrTitle=L"Import Images";
    dialog.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_ALLOWMULTISELECT|OFN_NOCHANGEDIR;
    logging::trace(QString("native picker entered owner=0x%1 directory=%2")
        .arg(quintptr(owner),0,16).arg(QDir::toNativeSeparators(directory)));
    if(!GetOpenFileNameW(&dialog)){
        logging::trace(QString("native picker cancelled error=%1").arg(CommDlgExtendedError()));
        return {};
    }
    QStringList paths;
    const wchar_t* cursor=buffer.c_str();
    const QString first=QString::fromWCharArray(cursor);
    cursor+=first.size()+1;
    if(!*cursor)paths.append(first);
    else while(*cursor){const QString name=QString::fromWCharArray(cursor);paths.append(QDir(first).filePath(name));cursor+=name.size()+1;}
    logging::trace(QString("native picker returned %1 path(s): %2")
        .arg(paths.size()).arg(paths.join(" | ")));
    return paths;
}
QString nativeSavePath(HWND owner,const QString& directory,const QString& suggested,const wchar_t* filter,const wchar_t* title,const wchar_t* defExt){
    std::wstring buffer(32768,L'\0');
    const auto name=ui::saveFieldText(suggested).toStdWString();
    if(!name.empty()&&name.size()+1<buffer.size())std::copy(name.begin(),name.end(),buffer.begin());
    const auto initial=directory.toStdWString();
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.lpstrFilter=filter;
    dialog.lpstrFile=buffer.data();
    dialog.nMaxFile=DWORD(buffer.size());
    dialog.lpstrInitialDir=initial.empty()?nullptr:initial.c_str();
    dialog.lpstrTitle=title;
    dialog.lpstrDefExt=defExt;
    dialog.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT|OFN_NOCHANGEDIR|OFN_HIDEREADONLY;
    logging::trace(QString("native save picker entered owner=0x%1 directory=%2 title=%3")
        .arg(quintptr(owner),0,16).arg(QDir::toNativeSeparators(directory),QString::fromWCharArray(title)));
    if(!GetSaveFileNameW(&dialog)){
        logging::trace(QString("native save picker cancelled error=%1").arg(CommDlgExtendedError()));
        return {};
    }
    QString path=QDir::cleanPath(QString::fromWCharArray(buffer.c_str()));
    logging::trace(QString("native save picker returned %1").arg(QDir::toNativeSeparators(path)));
    return path;
}
QString chooseNativeSaveDestination(MainWindow* window,const QString& directory,const QString& suggested,const wchar_t* filter,const wchar_t* title,const wchar_t* defExt){
    // Where the picker starts; tests read it, since they replace the picker.
    window->setProperty("lastNativeSaveSuggestion",QDir(directory).filePath(suggested));
    const auto override=window->property("testNativeSavePath").toString();
    if(!override.isEmpty())return override;
    if(window->property("nativePickerInProgress").toBool()){
        reportPickerBusy(window);
        return {};
    }
    QPointer<MainWindow> guard(window);
    window->setProperty("nativePickerInProgress",true);
    const auto clearBusy=qScopeGuard([&]{if(guard)guard->setProperty("nativePickerInProgress",false);});
    const auto owner=reinterpret_cast<HWND>(window->winId());
    auto path=std::make_shared<QString>();
    // Save-on-close needs a path before saveProject returns, so this waits.
    // GetSaveFileNameW still runs off the Qt GUI thread; ExcludeUserInputEvents
    // keeps the wait from dispatching close/deleteLater into this stack frame.
    try{
        ui::runOnStaThread([path,owner,directory,suggested,filter,title,defExt]{
            *path=nativeSavePath(owner,directory,suggested,filter,title,defExt);
        });
    }catch(const std::runtime_error&){
        logging::trace("native save picker thread could not be created");
        return {};
    }
    if(!guard)return {};
    return *path;
}
enum class ExportKind {Png,Jpeg,Pdf,Tiff,Exr,ChannelPack,Gif,Psd};
QString withExportSuffix(QString path,ExportKind kind){
    QFileInfo info(path);
    const auto suffix=info.suffix().toLower();
    switch(kind){
    case ExportKind::Jpeg:if(suffix=="jpg"||suffix=="jpeg")return path;break;
    case ExportKind::Png:case ExportKind::ChannelPack:if(suffix=="png")return path;break;
    case ExportKind::Pdf:if(suffix=="pdf")return path;break;
    case ExportKind::Tiff:if(suffix=="tif"||suffix=="tiff")return path;break;
    case ExportKind::Exr:if(suffix=="exr")return path;break;
    case ExportKind::Gif:if(suffix=="gif")return path;break;
    case ExportKind::Psd:if(suffix=="psd")return path;break;
    }
    const auto stem=info.completeBaseName().isEmpty()?QStringLiteral("Untitled"):info.completeBaseName();
    const char* extension=kind==ExportKind::Jpeg?".jpg":kind==ExportKind::Pdf?".pdf":kind==ExportKind::Tiff?".tif":kind==ExportKind::Exr?".exr":kind==ExportKind::Gif?".gif":kind==ExportKind::Psd?".psd":".png";
    return QDir::cleanPath(QDir(info.path()).filePath(stem+extension));
}
QString chooseNativeExportDestination(MainWindow* window,ExportKind kind,const QString& suggested,const wchar_t* title=L"Export Image"){
    static const wchar_t pngFilter[]=L"PNG\0*.png\0All files\0*.*\0";
    static const wchar_t jpegFilter[]=L"JPEG\0*.jpg;*.jpeg\0All files\0*.*\0";
    static const wchar_t pdfFilter[]=L"PDF\0*.pdf\0All files\0*.*\0";
    static const wchar_t tiffFilter[]=L"TIFF\0*.tif;*.tiff\0All files\0*.*\0";
    static const wchar_t exrFilter[]=L"OpenEXR image\0*.exr\0\0";
    static const wchar_t gifFilter[]=L"GIF\0*.gif\0All files\0*.*\0";
    static const wchar_t psdFilter[]=L"Photoshop\0*.psd\0All files\0*.*\0";
    const wchar_t* filter=kind==ExportKind::Psd?psdFilter:kind==ExportKind::Gif?gifFilter:kind==ExportKind::Exr?exrFilter:kind==ExportKind::Jpeg?jpegFilter:kind==ExportKind::Pdf?pdfFilter:kind==ExportKind::Tiff?tiffFilter:pngFilter;
    const wchar_t* defaultExtension=kind==ExportKind::Jpeg?L"jpg":kind==ExportKind::Pdf?L"pdf":kind==ExportKind::Tiff?L"tif":kind==ExportKind::Exr?L"exr":kind==ExportKind::Gif?L"gif":kind==ExportKind::Psd?L"psd":L"png";
    auto path=chooseNativeSaveDestination(window,MainWindow::userDownloadsDirectory(),suggested,filter,title,defaultExtension);
    if(path.isEmpty())return {};
    return withExportSuffix(path,kind);
}
QString chooseNativeProjectDestination(MainWindow* window,const QString& suggested,bool keepFolder){
    static const wchar_t filter[]=L"Compositor project directory\0*.comp\0All files\0*.*\0";
    QFileInfo info(suggested.isEmpty()?"Untitled.comp":suggested);
    QString directory=info.isAbsolute()&&QDir(info.absolutePath()).exists()?info.absolutePath():MainWindow::userDownloadsDirectory();
    auto path=chooseNativeSaveDestination(window,directory,keepFolder?suggested:info.fileName().isEmpty()?QString("Untitled.comp"):info.fileName(),filter,L"Save Compositor Project",L"comp");
    if(path.isEmpty())return {};
    if(!path.endsWith(".comp",Qt::CaseInsensitive))path+=".comp";
    return path;
}
// Where Save starts for a document opened from an image: beside it, or in Downloads once its folder is gone, under its
// name. An existing project is numbered past: the picker steps into a .comp folder instead of offering to replace it.
QString imageProjectSuggestion(const QString& sourceImage){
    const QFileInfo source(sourceImage);
    const bool beside=source.dir().exists();
    const QDir folder=beside?source.dir():QDir(MainWindow::userDownloadsDirectory());
    const auto stem=source.completeBaseName();
    auto name=stem+".comp";
    for(int number=2;folder.exists(name);++number)name=stem+' '+QString::number(number)+".comp";
    return beside?folder.filePath(name):name;
}
// The Format entry that writes a file of this kind back out, or empty when there is none.
QString exportFormatForSuffix(const QString& suffix){
    const auto s=suffix.toLower();
    return s=="png"?"PNG":s=="jpg"||s=="jpeg"?"JPEG":s=="tif"||s=="tiff"?"TIFF":s=="exr"?"OpenEXR":s=="gif"?"GIF":s=="psd"?"PSD":"";
}
// The folder a multi-layer export writes into. Empty when cancelled or when no picker could be shown.
QString chooseNativeExportFolder(MainWindow* window){
    const auto override=window->property("testNativeExportFolder").toString();
    if(!override.isEmpty())return override;
    if(window->property("nativePickerInProgress").toBool()){
        reportPickerBusy(window);
        return {};
    }
    QPointer<MainWindow> guard(window);
    window->setProperty("nativePickerInProgress",true);
    const auto clearBusy=qScopeGuard([&]{if(guard)guard->setProperty("nativePickerInProgress",false);});
    const auto owner=reinterpret_cast<HWND>(window->winId());
    const auto start=MainWindow::userDownloadsDirectory().toStdWString();
    auto folder=std::make_shared<QString>();
    try{
        ui::runOnStaThread([folder,owner,start]{
            using Microsoft::WRL::ComPtr;
            ComPtr<IFileOpenDialog> dialog;
            if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))throw std::runtime_error("Cannot create the folder picker");
            FILEOPENDIALOGOPTIONS options{};
            if(FAILED(dialog->GetOptions(&options))||FAILED(dialog->SetOptions(options|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST)))throw std::runtime_error("Cannot configure the folder picker");
            dialog->SetTitle(L"Export Layers as PNGs");
            dialog->SetOkButtonLabel(L"Export");
            ComPtr<IShellItem> initial;
            if(SUCCEEDED(SHCreateItemFromParsingName(start.c_str(),nullptr,IID_PPV_ARGS(&initial))))dialog->SetFolder(initial.Get());
            const auto shown=dialog->Show(owner);
            if(shown==HRESULT_FROM_WIN32(ERROR_CANCELLED))return;
            if(FAILED(shown))throw std::runtime_error("Cannot show the folder picker");
            ComPtr<IShellItem> item;
            PWSTR text=nullptr;
            if(FAILED(dialog->GetResult(&item))||FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&text)))throw std::runtime_error("Cannot read the chosen folder");
            *folder=QDir::cleanPath(QString::fromWCharArray(text));
            CoTaskMemFree(text);
        });
    }catch(const std::runtime_error& error){
        logging::trace(QString("native folder picker failed: %1").arg(QString::fromUtf8(error.what())));
        if(guard)guard->statusBar()->showMessage("The folder picker could not be opened",5000);
        return {};
    }
    if(!guard)return {};
    return *folder;
}
}
ui::ImportQueue* MainWindow::ensureImportQueue(){
    if(importQueue_)return importQueue_;
    auto project=[this](QObject* target)->EditorProject*{for(auto& p:projects_)if(p->canvas==target)return p.get();return nullptr;};
    ui::ImportQueue::Host host;
    host.snapshot=[project](QObject* target)->std::optional<ui::ImportState>{auto*p=project(target);if(!p)return {};return ui::ImportState{p->document,p->active};};
    host.blocked=[this,project](QObject* target){auto*p=project(target);if(!p||p->projectBusy)return true;if(workspaceDrops_&&workspaceDrops_->waitingFor(target))return false;return !canSwitchProjects()||stroke_||retouch_||transformSession_||drawingOriginal_||cropDraft_||movingSelection_||selectionGesture_.active();};
    host.blockedRequest=[this,project,deferred=host.blocked](QObject* target,const ui::ImportBatch& batch){
        if(batch.openCameraRaw&&(editPanel_||(project(target)!=current()&&!canSwitchProjects())))return true;
        if(batch.origin==ui::ImportBatch::Origin::Explicit){auto*p=project(target);return !p||p->projectBusy;}
        return deferred(target);
    };
    host.busy=[this,project](QObject* target,bool busy){
        auto*p=project(target);if(!p)return;
        if(busy&&current()!=p)for(size_t i=0;i<projects_.size();++i)if(projects_[i].get()==p){tabs_->setCurrentIndex(int(i));break;}
        p->importing=busy;
        if(busy){auto*progress=new QProgressDialog("Importing images…","Cancel",0,0,this);progress->setObjectName("imageImportProgress");progress->setWindowModality(Qt::NonModal);progress->setMinimumDuration(200);progress->setAutoClose(false);progress->setAutoReset(false);connect(progress,&QProgressDialog::canceled,this,[this,target=QPointer<QObject>(target)]{if(importQueue_&&target)importQueue_->cancel(target);});progress->setValue(0);}
        else for(auto*progress:findChildren<QProgressDialog*>("imageImportProgress")){QSignalBlocker blocked(progress);progress->close();progress->deleteLater();}
        refresh(false,false);
    };
    host.commit=[this,project](QObject* target,const ui::ImportResult& result){
        auto*p=project(target);if(!p)throw std::runtime_error("The import destination was closed");
        const bool first=ui::commitPreparedImport(*p,result);
        if(first&&!result.documentSource.empty())p->sourceImage=QFileInfo(QString::fromStdWString(result.documentSource.wstring())).absoluteFilePath();
        // Like Photoshop, a project still carrying its default name takes the name of the first image imported into it.
        static const QRegularExpression untitled("^Untitled( \\d+)?$");
        if(p->path.isEmpty()&&p->document&&untitled.match(p->defaultTitle).hasMatch()){
            const size_t prior=result.before.document?result.before.document->layers.size():size_t(result.addedBackground);
            if(p->document->layers.size()>prior&&!p->document->layers[prior].name.empty())p->defaultTitle=QString::fromStdString(p->document->layers[prior].name);
        }
        p->composite.reset();refresh();if(first&&p->document){p->canvas->setDocumentSize(p->document->width,p->document->height);p->canvas->fit();}
    };
    host.completed=[this,project](QObject* target,const ui::ImportResult& result){
        if(target&&!result.errors.empty()){auto errors=target->property("imageImportErrors").toStringList();errors.append(result.errors);target->setProperty("imageImportErrors",errors);}
        if(result.cancelled)statusBar()->showMessage("Image import cancelled",5000);
        else if(result.imported)statusBar()->showMessage(QString("Imported %1 image(s)").arg(result.imported),5000);
        QTimer::singleShot(0,this,[this]{if(!importQueue_||!importQueue_->idle())return;QStringList errors;for(const auto&p:projects_){errors.append(p->canvas->property("imageImportErrors").toStringList());p->canvas->setProperty("imageImportErrors",{});}if(errors.isEmpty())return;auto*message=new QMessageBox(QMessageBox::Warning,"Import Images","Some images could not be imported.",QMessageBox::Ok,this);message->setObjectName("imageImportErrors");message->setDetailedText(errors.join("\n\n"));message->setAttribute(Qt::WA_DeleteOnClose);message->setWindowModality(Qt::WindowModal);message->show();});
        if(workspaceDrops_)workspaceDrops_->imageFinished(target,result.cancelled);
        if(result.changed()&&!result.cameraRawLayer.empty()){
            auto* p=project(target);
            if(p&&current()==p&&p->document){
                const auto found=std::find_if(p->document->layers.begin(),p->document->layers.end(),[&](const Layer& layer){return layer.id==result.cameraRawLayer;});
                if(found!=p->document->layers.end()){
                    p->active=found->id;p->selected={found->id};p->maskSelected=false;refresh();
                    runFilter(int(filters::Kind::CameraRaw));
                }
            }
        }
    };
    importQueue_=new ui::ImportQueue(std::move(host),this);return importQueue_;
}
ui::WorkspaceDropQueue* MainWindow::ensureWorkspaceDropQueue(){
    if(workspaceDrops_)return workspaceDrops_;
    auto project=[this](QObject* target)->EditorProject*{for(auto& item:projects_)if(item->canvas==target)return item.get();return nullptr;};
    ui::WorkspaceDropQueue::Host host;
    host.canBegin=[this]{return !closingWindow_&&canSwitchProjects()&&(!importQueue_||importQueue_->idle());};
    host.canAdvance=[this]{return !editPanel_&&!QApplication::activeModalWidget()&&(!importQueue_||importQueue_->idle());};
    host.managing=[this](bool active){managingProjectOpen_=active;refresh(false,false);};
    host.project=[this](const QString& path){loadProjectDirectory(path);};
    auto hdrPrepared=std::make_shared<ui::PreparedImages>();
    host.review=[this,hdrPrepared](const QString& path,ui::RawSettings& settings){hdrPrepared->clear();return ui::reviewRawImports(this,{nativePath(path)},settings)&&ui::prepareHdrImports(this,{nativePath(path)},*hdrPrepared)&&ui::prepareCameraRawImport(this,settings.openCameraRaw,settings,*hdrPrepared);};
    auto pdfsPrepared = std::make_shared<ui::PreparedPdfs>();
    host.prepareImage = [this, project, pdfsPrepared](const QString& path, QObject* captured, bool hasDestination) {
        pdfsPrepared->clear();
        if (!ui::isPdfImport(nativePath(path))) return true;
        auto* target = project(captured);
        if (hasDestination && !target) return true;
        if (!ui::preparePdfImports(this, {nativePath(path)},
                                   target ? target->document : std::nullopt, *pdfsPrepared)) return false;
        const auto& pdf = pdfsPrepared->at(nativePath(path));
        if (!pdf.error.isEmpty()) throw std::runtime_error(pdf.error.toStdString());
        return true;
    };
    host.reviewBatch=[this](const QStringList& paths,ui::RawSettings& settings){return reviewCmykImports(paths,settings);};
    host.standalone=[this](const QString& path,const ui::RawSettings& settings)->std::optional<bool>{const auto ext=QFileInfo(path).suffix().toLower();if(ext!="psd"&&ext!="psb")return {};auto profile=settings.cmykProfiles.find(nativePath(path));const QScopedValueRollback<const QObject*> keepDestination(importDestination_,workspaceDrops_->imagesDestination());return importPhotoshop(path,profile==settings.cmykProfiles.end()?nullptr:profile->second)!=PhotoshopResult::Cancelled;};
    host.imageTarget=[this,project](QObject* captured,bool hasDestination)->QObject*{
        QScopedValueRollback<bool> selecting(selectingProjectForOpen_,true);
        // A captured destination that was closed takes its images with it; they must not land in another document.
        auto* target=hasDestination?project(captured):&addEmptyProject();
        if(!target)return nullptr;
        for(size_t i=0;i<projects_.size();++i)if(projects_[i].get()==target){tabs_->setCurrentIndex(int(i));break;}
        return target->canvas;
    };
    host.image=[this,project,hdrPrepared,pdfsPrepared](QObject* canvas,const QString& path,std::optional<Point> point,std::shared_ptr<void> lifetime,const ui::RawSettings& settings){
        auto* target=project(canvas);if(!target)throw std::runtime_error("The drop destination was closed");
        ui::ImportBatch batch;batch.files={nativePath(path)};batch.point=point;batch.lifetime=std::move(lifetime);batch.rawAdjustments=settings;batch.cmykProfiles=settings.cmykProfiles;batch.prepared=std::move(*hdrPrepared);batch.openCameraRaw=settings.openCameraRaw;batch.background=workspaceDrops_->background();
        batch.pdfs = std::move(*pdfsPrepared);
        finishOpacityEdit();cropDraft_.reset();cropDrag_.reset();if(transformSession_)applyTransformSession();
        ensureImportQueue()->enqueue(target->canvas,std::move(batch));
    };
    host.cancelImage=[this](QObject* target){if(importQueue_)importQueue_->cancel(target);};
    host.error=[this](const QString& path,const QString& error){
        const auto text = QString("Could not open %1.\n\n%2").arg(QDir::toNativeSeparators(path), error);
        if (ui::isPdfImport(nativePath(path))) {
            showPdfImportError(this, "Receive Dropped Files", text, "workspaceDropError");
            return;
        }
        QMessageBox message(QMessageBox::Critical, "Receive Dropped Files", text, QMessageBox::Ok, this);
        message.setObjectName("workspaceDropError");
        message.exec();
    };
    workspaceDrops_=new ui::WorkspaceDropQueue(std::move(host),this);return workspaceDrops_;
}
void MainWindow::receiveDropPaths(const QStringList& paths,NativeCanvas* destination,std::optional<Point> point){
    ui::WorkspaceDropRequest request;request.paths=paths;request.destination=destination;request.hasDestination=destination!=nullptr;request.point=point;
    ensureWorkspaceDropQueue()->enqueue(std::move(request));
}
void MainWindow::queueImageImports(const QStringList& paths,EditorProject* target,std::optional<Point> point,const ui::RawSettings& rawSettings,const ui::PreparedImages& prepared, ui::PreparedPdfs pdfs){
    if(paths.isEmpty())return;
    QStringList images;
    for(const auto& path:paths){
        const auto ext=QFileInfo(path).suffix().toLower();
        if(ext=="psd"||ext=="psb"){auto profile=rawSettings.cmykProfiles.find(nativePath(path));if(importPhotoshop(path,profile==rawSettings.cmykProfiles.end()?nullptr:profile->second)==PhotoshopResult::Cancelled)return;}
        else images.append(path);
    }
    if(images.isEmpty())return;
    ui::ImportBatch batch;batch.origin=ui::ImportBatch::Origin::Explicit;batch.point=point;for(const auto& path:images)batch.files.push_back(nativePath(path));
    batch.rawAdjustments=rawSettings;batch.cmykProfiles=rawSettings.cmykProfiles;batch.prepared=prepared;batch.openCameraRaw=rawSettings.openCameraRaw;
    batch.pdfs = std::move(pdfs);
    // EditorSession.importImages finishes an existing stroke, cancels crop and
    // commits transform. Gradient and polygon drafts keep their captured target.
    // Picker focus loss is handled separately by NativeCanvas::pointerInterrupted.
    finishOpacityEdit();
    if(stroke_){updateBrush(lastBrushPoint_.value_or(press_),true);pointerOwner_=nullptr;}
    cropDraft_.reset();cropDrag_.reset();cropSnap_.reset();refreshCropControls();
    if(transformSession_)applyTransformSession();
    if(!target)target=&addEmptyProject();
    if(rawSettings.openCameraRaw&&editPanel_)statusBar()->showMessage("Finish or cancel the current edit to import the image and open Camera Raw.");
    ensureImportQueue()->enqueue(target->canvas,std::move(batch));
}
namespace {
// The selected tab is hit-tested first and its rectangle overlaps the next title.
// A cursor visibly on the other project was therefore still resolved as the source.
int nearestDropTab(const QTabBar* bar,QPoint position){
    if(!bar||bar->count()<1||position.y()<-8||position.y()>bar->height()+7)return -1;
    const QPoint probed(position.x(),std::clamp(position.y(),0,std::max(0,bar->height()-1)));
    int best=-1,bestDistance=std::numeric_limits<int>::max();
    for(int i=0;i<bar->count();++i){
        auto rect=bar->tabRect(i).adjusted(-6,0,6,0);
        rect.setTop(0);rect.setHeight(bar->height());
        if(!rect.contains(probed))continue;
        const int distance=std::abs(probed.x()-bar->tabRect(i).center().x());
        const bool preferOther=distance==bestDistance&&i!=bar->currentIndex()&&best==bar->currentIndex();
        if(distance<bestDistance||preferOther){bestDistance=distance;best=i;}
    }
    return best;
}
}
EditorProject* MainWindow::dropDestinationAt(QPoint location,std::optional<Point>& point){
    point.reset();auto* destination=current();
    if(auto* corner=tabs_->cornerWidget(Qt::TopRightCorner);corner&&corner->rect().contains(corner->mapFrom(this,location)))return nullptr;
    auto* bar=tabs_->tabBar();const auto tabPoint=bar->mapFrom(this,location);
    if(const int index=nearestDropTab(bar,tabPoint);index>=0&&size_t(index)<projects_.size())return projects_[size_t(index)].get();
    if(tabPoint.y()>=0&&tabPoint.y()<bar->height()&&tabPoint.x()>=0&&tabPoint.x()<bar->width())return nullptr;
    // The native menu/new-project chrome is outside ContentView. Editor tools,
    // docks and other content keep the current session with an absent point.
    if(menuBar()->rect().contains(menuBar()->mapFrom(this,location)))return nullptr;
    if(destination&&destination->document&&destination->canvas){const auto canvasPoint=destination->canvas->mapFrom(this,location);if(destination->canvas->rect().contains(canvasPoint)){const auto p=destination->canvas->documentPoint(canvasPoint);point=Point{p.x(),p.y()};}}
    return destination;
}
bool MainWindow::canReceiveLayerDrop(const QMimeData* mime,QPoint location,Qt::KeyboardModifiers modifiers){
    if(!canSwitchProjects()||modifiers.testFlag(Qt::AltModifier))return false;
    const auto payload=ui::projectLayerPayload(mime);if(!payload)return false;
    auto found=std::find_if(projects_.begin(),projects_.end(),[&](const auto& project){return ui::projectLayerIdentity(project->canvas)==payload->session&&(!payload->scoped||payload->owner==project->canvas);});
    const bool external=found==projects_.end();
    if(external){if(!mime->hasFormat(ui::layerTransferMime))return false;}
    else{auto* source=found->get();if(!source->document||!ui::canEditLayers(commandState(source)))return false;for(const auto& id:payload->ids)if(std::none_of(source->document->layers.begin(),source->document->layers.end(),[&](const Layer& layer){return layer.id==id;}))return false;}
    std::optional<Point> point;auto* target=dropDestinationAt(location,point);if(!external&&target==found->get())return false;
    return !target||(ui::canStartProjectOperation(commandState(target))&&(!target->document||ui::canEditLayers(commandState(target))));
}
bool MainWindow::canAcceptIncomingLayer(const QMimeData* mime){
    if(!canSwitchProjects()||!current()||!current()->document||!ui::canEditLayers(commandState(current())))return false;
    const auto payload=ui::projectLayerPayload(mime);if(!payload||payload->ids.empty())return false;
    auto found=std::find_if(projects_.begin(),projects_.end(),[&](const auto& project){return ui::projectLayerIdentity(project->canvas)==payload->session&&(!payload->scoped||payload->owner==project->canvas);});
    if(found==projects_.end())return mime->hasFormat(ui::layerTransferMime);
    return found->get()!=current()&&found->get()->document&&ui::canEditLayers(commandState(found->get()));
}
void MainWindow::activateHoveredProject(const QMimeData* mime,QPoint where){
    if(!mime->hasFormat(ui::projectLayerMime)||!canSwitchProjects())return;
    std::optional<Point> ignored;auto* hovered=dropDestinationAt(where,ignored);
    if(!hovered||hovered==current())return;
    for(size_t index=0;index<projects_.size();++index)if(projects_[index].get()==hovered){if(tabs_->currentIndex()!=int(index))tabs_->setCurrentIndex(int(index));return;}
}
bool MainWindow::receiveLayerDrop(const QMimeData* mime,QPoint location,Qt::KeyboardModifiers modifiers,const layers::Placement* listPlacement){
    if(listPlacement){if(!canAcceptIncomingLayer(mime))return false;}
    else if(!canReceiveLayerDrop(mime,location,modifiers))return false;
    const auto payload=*ui::projectLayerPayload(mime);std::optional<Point> point;auto* destination=listPlacement?current():dropDestinationAt(location,point);
    auto source=std::find_if(projects_.begin(),projects_.end(),[&](const auto& project){return ui::projectLayerIdentity(project->canvas)==payload.session&&(!payload.scoped||payload.owner==project->canvas);});
    std::shared_ptr<const ui::LayerTransfer> external;
    std::vector<std::string> roots=payload.ids;
    if(source==projects_.end()){
        auto loaded=ui::documentFromLayerTransfer(mime->data(ui::layerTransferMime));
        if(!loaded){statusBar()->showMessage("The other window could not provide the dragged layers.");return false;}
        roots=loaded->roots;
        external=std::make_shared<const ui::LayerTransfer>(std::move(*loaded));
    }
    QPointer<QObject> sourceOwner=source==projects_.end()?nullptr:(*source)->canvas,targetOwner=destination?destination->canvas:nullptr;const bool captured=destination!=nullptr;
    auto project=[this](QObject* owner)->EditorProject*{for(auto& item:projects_)if(item->canvas==owner)return item.get();return nullptr;};
    ui::ProjectLayerCopyJob::Host host;
    const layers::Placement heldPlacement=listPlacement?*listPlacement:layers::Placement{};
    const bool placeInList=listPlacement!=nullptr;
    host.prepare=[this,project,sourceOwner,external,targetOwner,captured,point,heldPlacement,placeInList,roots](const std::string& id)->std::optional<ui::LayerCopyWork>{
        const Document* sourceDocument=external?&external->document:nullptr;
        if(!sourceDocument){auto* sourceProject=project(sourceOwner);if(!sourceProject||!sourceProject->document)return {};sourceDocument=&*sourceProject->document;}
        auto* target=captured?project(targetOwner):nullptr;if(captured&&!target)return {};
        if(!target){QScopedValueRollback<bool> selecting(selectingProjectForOpen_,true);target=&addEmptyProject(false);}
        ui::LayerCopyWork work;work.source=*sourceDocument;work.root=id;work.point=point;work.target=target->canvas;work.before={target->document,target->active};
        if(placeInList){work.listPlacement=heldPlacement;for(const auto& root:roots){bool nested=false;for(const auto& other:roots)if(root!=other&&layers::descendants(*sourceDocument,other).contains(root)){nested=true;break;}if(!nested)work.listRoots.push_back(root);}}
        if(target->document)work.destination=*target->document;
        else{work.destination.id=newId();work.destination.width=work.source.width;work.destination.height=work.source.height;Layer blank;blank.id=newId();blank.name="Layer 1";blank.transform={0,0,double(work.source.width),double(work.source.height)};work.destination.layers.push_back(std::move(blank));}
        target->projectBusy=true;try{refresh(false,false);}catch(...){target->projectBusy=false;throw;}return work;
    };
    host.commit=[this,project](const ui::LayerCopyWork& work,layers::CopyResult copy){
        auto* target=project(work.target);if(!target)return;
        const bool first=ui::commitPreparedLayerCopy(*target,work.before.document,work.before.active,copy.edit);target->composite.reset();
        {QScopedValueRollback<bool> selecting(selectingProjectForOpen_,true);for(size_t index=0;index<projects_.size();++index)if(projects_[index].get()==target){tabs_->setCurrentIndex(int(index));break;}}
        refresh();if(first){target->canvas->setDocumentSize(target->document->width,target->document->height);target->canvas->fit();}
    };
    host.settled=[this,project](const ui::LayerCopyWork& work){if(auto* target=project(work.target))target->projectBusy=false;refresh(false,false);};
    host.error=[this](const QString& error){QMessageBox message(QMessageBox::Warning,"Copy Layers from Project",error,QMessageBox::Ok,this);message.setObjectName("projectLayerDropError");message.exec();};
    host.finished=[this,project,sourceOwner]{if(auto* owner=project(sourceOwner))owner->projectBusy=false;managingProjectOpen_=false;refresh();};
    // Construct the worker owner before publishing busy state; it starts via a
    // queued event, so failed allocation cannot leave the workspace locked.
    if(placeInList&&roots.size()>1)roots.resize(1);
    new ui::ProjectLayerCopyJob(std::move(roots),std::move(host),this);
    if(source!=projects_.end())(*source)->projectBusy=true;managingProjectOpen_=true;refresh(false,false);return true;
}
void MainWindow::acceptWorkspaceDrag(QDropEvent* event,QPoint where){
    if(!canSwitchProjects())return;
    if(event->mimeData()->hasFormat(ui::projectLayerMime)){activateHoveredProject(event->mimeData(),where);if(canReceiveLayerDrop(event->mimeData(),where,event->modifiers())){event->setDropAction(Qt::CopyAction);event->accept();}return;}
    if(ui::VirtualDropJob::hasVirtualFiles(*event->mimeData())){event->setDropAction(Qt::CopyAction);event->accept();return;}
    if(event->mimeData()->hasImage()){event->acceptProposedAction();return;}
    for(const auto& url:event->mimeData()->urls())if(url.isLocalFile()){event->acceptProposedAction();return;}
}
void MainWindow::dragEnterEvent(QDragEnterEvent* event){acceptWorkspaceDrag(event,event->position().toPoint());}
void MainWindow::dragMoveEvent(QDragMoveEvent* event){acceptWorkspaceDrag(event,event->position().toPoint());}
void MainWindow::dropEvent(QDropEvent*event){
    // ContentView.swift:102 and ProjectTabs.swift:163 reject pre-blocked UI
    // drops. Already-accepted provider/OS requests use receiveDropPaths and wait.
    if(!canSwitchProjects())return;
    try{
        if(event->mimeData()->hasFormat(ui::projectLayerMime)){if(receiveLayerDrop(event->mimeData(),event->position().toPoint(),event->modifiers())){event->setDropAction(Qt::CopyAction);event->accept();}return;}
        std::optional<Point> point;auto* destination=dropDestinationAt(event->position().toPoint(),point);
        ui::WorkspaceDropRequest request;request.destination=destination?destination->canvas:nullptr;request.hasDestination=destination!=nullptr;request.point=point;
        for(const auto&url:event->mimeData()->urls())if(url.isLocalFile())request.paths.append(url.toLocalFile());
        if(request.paths.isEmpty()&&ui::VirtualDropJob::hasVirtualFiles(*event->mimeData())){
            // Capture the native provider while Drop owns QMimeData. The job
            // marshals an async provider, or copies a synchronous provider here.
            // A foreign blocking GetData/Read cannot be given a cancel deadline.
            QPointer<MainWindow> owner(this);
            QPointer<QProgressDialog> progress=new QProgressDialog("Receiving dropped images…","Cancel",0,0,this);
            progress->setObjectName("virtualImageDropProgress");progress->setWindowModality(Qt::NonModal);
            progress->setAutoClose(false);progress->setAutoReset(false);progress->setMinimumDuration(200);progress->setValue(0);
            try{
                auto* job=ui::VirtualDropJob::start(*event->mimeData(),std::move(request),this,
                    [owner,progress](ui::VirtualDropResult result){
                        if(progress){QSignalBlocker blocked(progress);progress->close();progress->deleteLater();}
                        if(!owner||owner->closingWindow_||result.cancelled)return;
                        const auto error=result.error;const auto captured=result.request.destination;const bool hadDestination=result.request.hasDestination;
                        result.request.completed=[owner,captured,hadDestination,error](bool cancelled){
                            if(cancelled||error.isEmpty()||!owner||owner->closingWindow_||(hadDestination&&!captured))return;
                            auto* message=new QMessageBox(QMessageBox::Warning,"Receive Dropped Images","Some dropped items could not be read.",QMessageBox::Ok,owner);
                            message->setObjectName("virtualImageDropErrors");message->setTextFormat(Qt::PlainText);message->setDetailedText(error);
                            message->setAttribute(Qt::WA_DeleteOnClose);message->setWindowModality(Qt::WindowModal);message->show();
                        };
                        owner->ensureWorkspaceDropQueue()->enqueue(std::move(result.request));
                    },[progress](uint64_t bytes,bool timedOut){
                        if(progress)progress->setLabelText(timedOut?QStringLiteral("Waiting for the image provider to finish cancelling…"):QString("Receiving dropped images… %1 bytes").arg(qulonglong(bytes)));
                    });
                connect(progress,&QProgressDialog::canceled,job,&ui::VirtualDropJob::cancel);
            }catch(...){if(progress){QSignalBlocker blocked(progress);progress->close();progress->deleteLater();}throw;}
            event->setDropAction(Qt::CopyAction);event->accept();return;
        }
        if(request.paths.isEmpty()&&event->mimeData()->hasImage()){
            auto temp=std::make_shared<QTemporaryDir>();if(!temp->isValid())throw std::runtime_error("Cannot create dropped-image temporary storage");
            const auto image=qvariant_cast<QImage>(event->mimeData()->imageData());const auto path=temp->filePath("Dropped Image.png");if(image.isNull()||!image.save(path,"PNG"))throw std::runtime_error("Cannot copy dropped image data");
            request.paths={path};request.lifetime=std::move(temp);
        }
        if(request.paths.isEmpty())return;
        ensureWorkspaceDropQueue()->enqueue(std::move(request));
        event->acceptProposedAction();
    }catch(const std::exception&e){QMessageBox::critical(this,"Import Images",e.what());}
}
void MainWindow::setupRecentProjectsMenu(QMenu* file){
    auto* menu=file->addMenu("Open &Recent");menu->setObjectName("openRecentMenu");
    auto* clear=new QAction("Clear Menu",menu);clear->setObjectName("clearRecentProjects");
    const auto* spec=ui::commandSpec("Open Recent","Clear Menu");
    if(!spec)throw std::logic_error("Clear Menu is not in the command catalog");
    commands_->bind(clear,*spec,[this]{QSettings settings;ui::clearRecentProjects(settings);},[](const ui::CommandState&){QSettings settings;return !ui::recentProjects(settings).isEmpty();});
    // Rebuilt on every show so moved or deleted folders drop out and the order matches settings.
    connect(menu,&QMenu::aboutToShow,this,[this,menu,clear]{
        for(auto* action:menu->actions())if(action!=clear)delete action;
        QSettings settings;const auto paths=ui::pruneRecentProjects(settings);const auto labels=ui::recentProjectLabels(paths);
        const bool available=canSwitchProjects();
        for(qsizetype index=0;index<paths.size();++index){
            auto* item=new QAction(labels[index],menu);item->setObjectName("recentProject");item->setData(paths[index]);
            item->setStatusTip(QDir::toNativeSeparators(paths[index]));item->setEnabled(available);
            connect(item,&QAction::triggered,this,[this,path=paths[index]]{openProjectPaths({path});});
            menu->insertAction(clear,item);
        }
        if(!paths.isEmpty())menu->insertSeparator(clear);
        if(!clear->parent()||!menu->actions().contains(clear))menu->addAction(clear);
        commands_->refresh();
    });
    menu->addAction(clear);
}
void MainWindow::noteRecentProject(const QString& path){QSettings settings;ui::recordRecentProject(settings,path);}
void MainWindow::openProjectDialog(){
    if(!canSwitchProjects())return;
    if(property("nativePickerInProgress").toBool()){
        reportPickerBusy(this);
        return;
    }
    QPointer<MainWindow> guard(this);
    // Destruction order clears the managing flag before refreshing commands.
    const auto update=qScopeGuard([this,guard]{if(guard)refresh(false,false);});
    setProperty("nativePickerInProgress",true);
    const auto clearPicker=qScopeGuard([this,guard]{if(guard)setProperty("nativePickerInProgress",false);});
    const auto managing=qScopeGuard([this,guard]{if(guard)managingProjectOpen_=false;});
    if(!guard)return;
    managingProjectOpen_=true;refresh(false,false);
    try{if(const auto paths=ui::chooseProjectDirectories(this,MainWindow::userDownloadsDirectory())){if(!guard)return;loadProjectBatch(this,*paths,[this](const QString& path){return loadProjectDirectory(path);});}}
    catch(const std::exception& error){if(guard)QMessageBox::critical(this,"Open Compositor Projects",QString::fromUtf8(error.what()));}
}
bool MainWindow::openProjectPaths(const QStringList& paths){
    if(!canSwitchProjects()||paths.isEmpty())return false;
    const auto update=qScopeGuard([this]{refresh(false,false);});
    QScopedValueRollback<bool> managing(managingProjectOpen_,true);refresh(false,false);
    return loadProjectBatch(this,paths,[this](const QString& path){return loadProjectDirectory(path);});
}
bool MainWindow::loadProjectDirectory(const QString& path){
        if(!QFileInfo(path).isDir())throw std::runtime_error("The project path is not an existing directory");
        // ProjectWorkspace.swift:77-80: select an existing resolved project
        // without reloading state; the caller owns the workspace guard.
        const auto supplied=nativePath(path);
        for(size_t index=0;index<projects_.size();++index){
            const auto& project=projects_[index];if(project->path.isEmpty())continue;
            std::error_code error;
            if(std::filesystem::equivalent(supplied,nativePath(project->path),error)&&!error){
                QScopedValueRollback<bool> selecting(selectingProjectForOpen_,true);
                tabs_->setCurrentIndex(int(index));noteRecentProject(path);return true;
            }
        }
        if(transformSession_&&transformSession_->persistent)applyTransformSession();
        ProjectStore store(makeWicProjectCodec());auto opened=store.load(supplied);
        EditorProject* project{};
        {QScopedValueRollback<bool> selecting(selectingProjectForOpen_,true);project=&addProject(std::move(opened.document),QFileInfo(path).fileName(),false);}
        project->path=path;project->active=opened.activeLayer;project->selected={opened.activeLayer};project->history.reset();noteRecentProject(path);refresh(false);return true;
}
void MainWindow::openPath(const QString&path){
    if(QFileInfo(path).isDir()){
        // Direct callers retain exception reporting and the same guard before
        // any preparation or filesystem lookup as the workspace Open command.
        if(!canSwitchProjects())return;
        const auto update=qScopeGuard([this]{refresh(false,false);});
        QScopedValueRollback<bool> managing(managingProjectOpen_,true);refresh(false,false);
        loadProjectDirectory(path);return;
    }
    const auto extension=QFileInfo(path).suffix().toLower();
    const bool photoshop=extension=="psd"||extension=="psb";
    // The RAW review precedes pending-edit commits and tab creation, so cancelling it changes nothing.
    ui::RawSettings rawSettings;
    if(!photoshop){
        // The modal review disables commands while it is open, so refresh them before returning on cancel.
        const bool accepted=ui::reviewRawImports(this,{nativePath(path)},rawSettings);
        refresh(false,false);
        if(!accepted)return;
    }
    if(!reviewCmykImports({path},rawSettings))return;
    if(photoshop){auto profile=rawSettings.cmykProfiles.find(nativePath(path));importPhotoshop(path,profile==rawSettings.cmykProfiles.end()?nullptr:profile->second);return;}
    ui::PreparedImages prepared;if(!ui::prepareHdrImports(this,{nativePath(path)},prepared)||!ui::prepareCameraRawImport(this,rawSettings.openCameraRaw,rawSettings,prepared))return;
    ui::PreparedPdfs pdfs;
    if (!ui::preparePdfImports(this, {nativePath(path)}, std::nullopt, pdfs)) return;
    if (!pdfs.empty() && !pdfs.begin()->second.error.isEmpty()) {
        showPdfImportError(this, "Import PDF", QDir::toNativeSeparators(path) + "\n\n" + pdfs.begin()->second.error);
        return;
    }
    applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();
    const bool reuse=!current()||!importQueue_||!importQueue_->contains(current()->canvas);
    auto& destination=addEmptyProject(reuse);queueImageImports({path},&destination,{},rawSettings,prepared,std::move(pdfs));
}
QString MainWindow::userDownloadsDirectory(){
    PWSTR known=nullptr;
    QString path;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads,KF_FLAG_DEFAULT,nullptr,&known))&&known){
        path=QDir::cleanPath(QString::fromWCharArray(known));
        CoTaskMemFree(known);
    }
    if(path.isEmpty()||!QDir(path).exists())path=QDir::cleanPath(QDir::homePath());
    return path;
}
void MainWindow::importSelectedImages(const QStringList& paths,QObject* destination){
    logging::trace(QString("importSelectedImages begin count=%1 paths=%2")
        .arg(paths.size()).arg(paths.join(" | ")));
    EditorProject* target=current();
    if(destination){
        target=nullptr;
        for(auto& project:projects_)if(project->canvas==destination){target=project.get();break;}
        if(!target){
            logging::trace("import destination was closed");
            return;
        }
    }
    QStringList images,photoshop;
    for(const auto& path:paths){
        auto ext=QFileInfo(path).suffix().toLower();
        if(ext=="psd"||ext=="psb")photoshop.append(path);else images.append(path);
    }
    std::vector<std::filesystem::path> files;
    for(const auto& path:images)files.push_back(nativePath(path));
    // The RAW review precedes every PSD import, so cancelling it leaves the whole batch unimported.
    ui::RawSettings rawSettings;
    if(!ui::reviewRawImports(this,files,rawSettings))return;
    if(!reviewCmykImports(paths,rawSettings))return;
    ui::PreparedImages prepared;if(!ui::prepareHdrImports(this,files,prepared)||!ui::prepareCameraRawImport(this,rawSettings.openCameraRaw,rawSettings,prepared))return;
    ui::PreparedPdfs pdfs;
    QPointer<NativeCanvas> captured = target ? target->canvas : nullptr;
    // An unpinned Photoshop import can establish a new 72 DPI destination.
    const auto pdfDestination = target && (destination || photoshop.isEmpty()) ? target->document : std::nullopt;
    if (!ui::preparePdfImports(this, files, pdfDestination, pdfs, prepared)) return;
    if (target && !captured) return;
    const QScopedValueRollback<const QObject*> keepDestination(importDestination_,destination&&target&&!images.isEmpty()?target->canvas:nullptr);
    for(const auto& path:photoshop){auto profile=rawSettings.cmykProfiles.find(nativePath(path));const auto result=importPhotoshop(path,profile==rawSettings.cmykProfiles.end()?nullptr:profile->second);if(result==PhotoshopResult::Cancelled)return;if(result==PhotoshopResult::Imported&&!destination)target=current();}
    if(images.isEmpty())return;
    QStringList pdfErrors;
    for (const auto& path : images) {
        const auto pdf = pdfs.find(nativePath(path));
        if (pdf == pdfs.end() || pdf->second.error.isEmpty()) break;
        pdfErrors.append(QDir::toNativeSeparators(path) + "\n" + pdf->second.error);
    }
    if (pdfErrors.size() == images.size()) {
        showPdfImportError(this, "Import PDF", pdfErrors.join("\n\n"));
        return;
    }
    queueImageImports(images,target,{},rawSettings,prepared,std::move(pdfs));
}
namespace {
void deferSelectedImageImport(MainWindow* window,QStringList paths,QPointer<QObject> destination,bool pinned){
    if(paths.isEmpty())return;
    QPointer<MainWindow> guard(window);
    QTimer::singleShot(0,window,[guard,paths=std::move(paths),destination,pinned]{
        if(!guard)return;
        if(pinned){
            if(!destination){
                logging::trace("import destination was closed");
                return;
            }
            guard->importSelectedImages(paths,destination);
            return;
        }
        guard->importSelectedImages(paths);
    });
}
// Runs the native multi-select picker off the GUI thread and delivers its paths on the GUI thread.
void pickNativeImages(MainWindow* window,const QString& directory,bool includePdfs,std::function<void(MainWindow*,QStringList)> deliver){
    if(window->property("nativePickerInProgress").toBool()){
        reportPickerBusy(window);
        return;
    }
    window->setProperty("nativePickerInProgress",true);
    const auto owner=reinterpret_cast<HWND>(window->winId());
    auto paths=std::make_shared<QStringList>();
    const auto initial=directory;
    logging::trace(QString("native picker request queued directory=%1").arg(QDir::toNativeSeparators(directory)));
    auto* thread=QThread::create([paths,owner,initial,includePdfs]{
        const HRESULT apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        struct Release{HRESULT hr;~Release(){if(SUCCEEDED(hr))CoUninitialize();}} release{apartment};
        logging::trace(QString("native picker worker started apartment=0x%1").arg(quint32(apartment),0,16));
        *paths=nativeImportPaths(owner,initial,includePdfs);
        logging::trace(QString("native picker worker finished count=%1").arg(paths->size()));
    });
    if(!thread){
        window->setProperty("nativePickerInProgress",false);
        logging::trace("native picker thread could not be created");
        return;
    }
    QObject::connect(thread,&QThread::finished,thread,&QObject::deleteLater);
    QPointer<MainWindow> guard(window);
    QObject::connect(thread,&QThread::finished,window,[guard,paths,deliver=std::move(deliver)]{
        if(!guard)return;
        guard->setProperty("nativePickerInProgress",false);
        logging::trace(QString("native picker result delivered count=%1").arg(paths->size()));
        deliver(guard.data(),std::move(*paths));
    },Qt::QueuedConnection);
    thread->start();
}
void startNativeImport(MainWindow* window,const QString& directory,QObject* destination){
    const auto injected=window->property("testNativeImportPaths");
    if(injected.isValid()){
        deferSelectedImageImport(window,injected.toStringList(),destination,true);
        return;
    }
    QPointer<QObject> target(destination);
    pickNativeImages(window,directory,true,[target](MainWindow* guard,QStringList paths){
        deferSelectedImageImport(guard,std::move(paths),target,true);
    });
}
}
void MainWindow::importWelcomeImage(){interruptPointer();startNativeImport(this,userDownloadsDirectory(),current()?current()->canvas:nullptr);}
namespace {
// Lists layers whose Photoshop vector content stayed pixels or was omitted. Cancel imports nothing from the file.
bool confirmPhotoshopWarnings(QWidget* parent,const QString& file,const std::vector<std::string>& warnings){
    QStringList details;for(const auto& warning:warnings)details<<QString::fromStdString(warning);
    QMessageBox message(QMessageBox::Warning,"Import PSD",QString("%1 import warning(s) in %2.").arg(int(warnings.size())).arg(file),QMessageBox::NoButton,parent);
    message.setObjectName("psdImportWarnings");message.setDetailedText(details.join("\n"));
    auto* proceed=message.addButton("Continue",QMessageBox::AcceptRole);proceed->setObjectName("psdContinueButton");
    auto* cancel=message.addButton("Cancel",QMessageBox::RejectRole);cancel->setObjectName("psdCancelButton");
    message.setDefaultButton(proceed);message.exec();
    return message.clickedButton()==proceed;
}
}
MainWindow::PhotoshopResult MainWindow::importPhotoshop(const QString& path,CmykProfilePtr fallback){
    try{
        auto imported=imaging::readPsd(nativePath(path),std::move(fallback));
        if(!imported.warnings.empty()&&!confirmPhotoshopWarnings(this,QFileInfo(path).fileName(),imported.warnings))return PhotoshopResult::Cancelled;
        applyGradient();if(transformSession_&&transformSession_->persistent)applyTransformSession();
        if(!imported.artboards.empty()){
            for(auto& board:imported.artboards)addProject(std::move(board.document),QString::fromStdString(board.name),false);
            refresh();return PhotoshopResult::Imported;
        }
        auto& project=addProject(std::move(imported.document),QFileInfo(path).fileName(),false);
        if(project.document){project.active=project.document->layers.back().id;project.selected={project.active};project.sourceImage=QFileInfo(path).absoluteFilePath();}
        refresh();project.canvas->fit();
        return PhotoshopResult::Imported;
    }catch(const std::exception& error){
        QMessageBox::critical(this,"Import PSD",error.what());
        return PhotoshopResult::Failed;
    }
}
void MainWindow::importImage(){interruptPointer();startNativeImport(this,userDownloadsDirectory(),current()?current()->canvas:nullptr);}
void MainWindow::focusStackImages(){
    interruptPointer();
    const auto injected=property("testFocusStackPaths");
    if(injected.isValid()){focusStackSelectedImages(injected.toStringList());return;}
    pickNativeImages(this,userDownloadsDirectory(),false,[](MainWindow* window,QStringList paths){window->focusStackSelectedImages(paths);});
}
bool MainWindow::saveProject(bool saveAs){cropDraft_.reset();cropDrag_.reset();if(transformSession_&&transformSession_->persistent)applyTransformSession();auto*p=current();if(!p||!p->document||p->importing||p->projectBusy)return false;if(!p->saveJob.isNull()){statusBar()->showMessage("A save is already in progress",5000);return false;}auto path=p->path;if(path.isEmpty()||saveAs){const auto offered=!path.isEmpty()?path:p->sourceImage.isEmpty()?QString("Untitled.comp"):imageProjectSuggestion(p->sourceImage);path=chooseNativeProjectDestination(this,offered,path.isEmpty()&&QDir::isAbsolutePath(offered));if(path.isEmpty())return false;}for(const auto& other:projects_)if(!other->savePath.isEmpty()&&QDir::cleanPath(other->savePath).compare(QDir::cleanPath(path),Qt::CaseInsensitive)==0){statusBar()->showMessage("Another open project is already saving to this location",5000);return false;}startProjectSave(*p,path);return true;}
void MainWindow::startProjectSave(EditorProject& project,const QString& path){
    // The snapshot is the document value and revision captured here on the UI thread. The
    // worker never reads the live project, and edits after this point stay unsaved.
    const auto revision=project.history.revision();
    const QPointer<NativeCanvas> identity(project.canvas);
    project.saveError.clear();
    project.savePath=path;
    ui::ProjectSaveJob::Host host;
    host.beforeWrite=projectSaveBeforeWrite_;
    host.completed=[this,identity,path,revision](const QString& error){
        EditorProject* owner=nullptr;
        if(identity)for(auto& candidate:projects_)if(candidate->canvas==identity.data()){owner=candidate.get();break;}
        if(!owner){
            if(!error.isEmpty())QMessageBox::critical(this,"Save Project",error);
            return;
        }
        owner->saveJob=nullptr;
        owner->savePath.clear();
        if(error.isEmpty()){
            owner->path=path;
            owner->history.markSavedIfCurrent(revision);
            noteRecentProject(path);
        }
        owner->saveError=error;
        refresh(false,false);
        if(!error.isEmpty())QMessageBox::critical(this,"Save Project",error);
    };
    project.saveJob=new ui::ProjectSaveJob(*project.document,project.active,path,std::move(host),this);
    refresh(false,false);
}
bool MainWindow::waitForProjectSave(EditorProject& project){
    if(project.saveJob.isNull())return project.saveError.isEmpty();
    // The progress dialog is application-modal, so nothing can edit or close the project while the close decision waits.
    QProgressDialog progress("Saving project…",QString(),0,0,this);
    progress.setObjectName("projectSaveWait");progress.setWindowTitle("Save Project");progress.setWindowModality(Qt::ApplicationModal);progress.setCancelButton(nullptr);progress.setMinimumDuration(0);progress.show();
    QEventLoop loop;
    connect(project.saveJob.data(),&QObject::destroyed,&loop,&QEventLoop::quit);
    loop.exec();
    return project.saveError.isEmpty();
}
void MainWindow::exportImage(){
    auto*p=current();if(!p||!p->document||p->importing||p->projectBusy)return;
    imaging::validateExportExtent(uint32_t(p->document->width),uint32_t(p->document->height));
    const Document snapshot=*p->document;
    const auto activeLayer=p->active;
    const auto animated=std::count_if(snapshot.layers.begin(),snapshot.layers.end(),[](const Layer& layer){return layer.animation.has_value();});
    p->projectBusy=true;refresh(false,false);
    struct Restore {std::function<void()> action;~Restore(){action();}} restore{[&]{p->projectBusy=false;refresh(false,false);}};
    QTemporaryDir temp;if(!temp.isValid())throw std::runtime_error("Cannot create image export storage");
    QDialog dialog(this);dialog.setObjectName("imageExportDialog");dialog.setWindowTitle("Export Image");
    // The preview and what describes it on the left, the settings of the chosen format on the right. The widgets below
    // live on the stack and are destroyed before these cards, which the dialog owns.
    auto* root=new QVBoxLayout(&dialog);root->setContentsMargins(18,16,18,16);root->setSpacing(14);
    auto* columns=new QHBoxLayout;columns->setSpacing(14);root->addLayout(columns,1);
    const auto card=[&](const char* name){auto* frame=new QFrame(&dialog);frame->setObjectName(name);frame->setProperty("glassCard",true);return frame;};
    auto* previewCard=card("exportPreviewCard");auto* settingsCard=card("exportSettingsCard");columns->addWidget(previewCard,1);columns->addWidget(settingsCard);
    settingsCard->setMinimumWidth(320);
    auto* previewColumn=new QVBoxLayout(previewCard);previewColumn->setContentsMargins(14,14,14,14);previewColumn->setSpacing(10);
    QFormLayout layout(settingsCard);layout.setContentsMargins(16,16,16,16);layout.setHorizontalSpacing(12);layout.setVerticalSpacing(12);layout.setLabelAlignment(Qt::AlignLeft|Qt::AlignVCenter);
    // A slider followed by the value it stands for.
    const auto valued=[](QSlider& slider,QLabel& value,const QString& suffix){
        auto* row=new QHBoxLayout;row->setContentsMargins(0,0,0,0);row->setSpacing(10);row->addWidget(&slider,1);row->addWidget(&value);
        value.setProperty("optionCaption",true);value.setAlignment(Qt::AlignRight|Qt::AlignVCenter);value.setMinimumWidth(40);
        const auto show=[label=&value,suffix](int next){label->setText(QString::number(next)+suffix);};
        QObject::connect(&slider,&QSlider::valueChanged,&value,show);show(slider.value());
        return row;
    };
    ui::CapsuleDropdown format;format.useGlassPopup();format.setObjectName("exportFormat");
    for(const auto& [name,value]:{std::pair{"PNG",ExportKind::Png},{"JPEG",ExportKind::Jpeg},{"PDF",ExportKind::Pdf},{"TIFF",ExportKind::Tiff},{"OpenEXR",ExportKind::Exr},{"Channel Pack",ExportKind::ChannelPack}})format.addItem(name,int(value));
    if(animated)format.addItem("GIF",int(ExportKind::Gif));format.addItem("PSD",int(ExportKind::Psd));layout.addRow("Format",&format);
    const auto kind=[&]{return ExportKind(format.currentData().toInt());};
    // OpenEXR keeps linear float pixels and ignores the output profile, so CMYK is offered for the other formats only.
    const auto cmykAllowed=[&]{return kind()!=ExportKind::Png&&kind()!=ExportKind::Exr&&kind()!=ExportKind::ChannelPack&&kind()!=ExportKind::Gif&&kind()!=ExportKind::Psd;};
    std::array<ui::CapsuleDropdown,4> channels;
    const std::array<const char*,4> labels{"Red","Green","Blue","Alpha"};
    const std::array<QStringList,4> names{QStringList{"r","red"},QStringList{"g","green"},QStringList{"b","blue"},QStringList{"a","alpha"}};
    for (size_t c=0;c<channels.size();++c) {
        auto& box=channels[c]; box.useGlassPopup(); box.setObjectName(QString("exportChannel%1").arg(labels[c]));
        box.addItem("Black",QString()); box.addItem("White",QString("white"));
        int selected=c==3?1:0;
        for (const auto& layer:snapshot.layers) if (layer.adjustmentJson.empty()) {
            box.addItem(QString::fromStdString(layer.name),QString("L")+QString::fromStdString(layer.id));
            if(names[c].contains(QString::fromStdString(layer.name).trimmed().toLower())) selected=box.count()-1;
        }
        box.setCurrentIndex(selected); layout.addRow(labels[c],&box);
    }
    ui::CapsuleDropdown colorMode;colorMode.useGlassPopup();colorMode.setObjectName("exportColorMode");colorMode.addItems({"RGB","CMYK"});layout.addRow("Color mode",&colorMode);
    CmykProfilePtr outputProfile=snapshot.cmykProfile;
    QPushButton profileButton(outputProfile?QString::fromStdString(outputProfile->name):"Choose CMYK profile…");profileButton.setObjectName("exportCmykProfile");ui::markDialogPill(&profileButton);layout.addRow("Profile",&profileButton);
    // PDF only: the page holds the canvas resampled by this factor, at the document's resolution, so it prints that much larger or smaller.
    ui::CapsuleDropdown scale;scale.useGlassPopup();scale.setObjectName("exportScale");for(const int percent:{25,50,75,100,200})scale.addItem(QString("%1%").arg(percent),percent/100.);scale.setCurrentIndex(3);layout.addRow("Scale",&scale);
    QLabel pageSize;pageSize.setObjectName("exportPageSize");pageSize.setWordWrap(true);layout.addRow("Page",&pageSize);
    QSettings settings;double remembered=settings.value("jpegExportQuality",.85).toDouble();if(!std::isfinite(remembered))remembered=.85;
    QWidget qualityRow;ui::OptionSlider quality(Qt::Horizontal);quality.setObjectName("exportQuality");quality.setAccessibleName("JPEG quality");quality.setRange(0,100);quality.setDefaultValue(85);quality.setValue(int(std::round(std::clamp(remembered,0.,1.)*100)));
    QLabel qualityValue;qualityValue.setObjectName("exportQualityValue");qualityRow.setLayout(valued(quality,qualityValue,{}));layout.addRow("JPEG quality",&qualityRow);
    ui::CapsuleDropdown jpegMode;jpegMode.useGlassPopup();jpegMode.setObjectName("exportJpegMode");jpegMode.setAccessibleName("JPEG encoding mode");jpegMode.addItems({"Standard","Optimized","Progressive"});const auto savedMode=settings.value("jpegExportMode","Standard").toString();const int modeIndex=jpegMode.findText(savedMode,Qt::MatchExactly);jpegMode.setCurrentIndex(modeIndex<0?0:modeIndex);layout.addRow("JPEG mode",&jpegMode);
    QCheckBox transparency("Preserve transparency");transparency.setObjectName("exportPngTransparency");transparency.setChecked(true);layout.addRow("PNG",&transparency);
    QCheckBox interlaced("Interlaced");interlaced.setObjectName("exportPngInterlaced");layout.addRow(QString(),&interlaced);
    // The selected background fills transparent pixels in formats or modes that do not preserve alpha.
    ui::ColorWell matte;matte.setObjectName("exportMatte");matte.setFixedSize(matte.sizeHint());QColor matteColor=Qt::white;layout.addRow("Background",&matte);
    QStringList psdChanges;for(const auto& line:imaging::psdExportNotes(snapshot))psdChanges.append(QString::fromStdString(line));
    QLabel changes(psdChanges.join('\n'));changes.setObjectName("exportChanges");changes.setTextFormat(Qt::PlainText);changes.setWordWrap(true);layout.addRow("Changes",&changes);
    // Start on the format this document was last exported in, else its source image's, else the last one used anywhere.
    const auto sourceImage=p->path.isEmpty()?p->sourceImage:QString();
    int initialFormat=format.findText(p->exportFormat);
    if(initialFormat<0&&!sourceImage.isEmpty())initialFormat=format.findText(exportFormatForSuffix(QFileInfo(sourceImage).suffix()));
    if(initialFormat<0)initialFormat=format.findText(settings.value("lastExportFormat").toString());
    if(initialFormat>0)format.setCurrentIndex(initialFormat);
    auto showMatte=[&]{
        const auto hex=matteColor.name();
        matte.setColor(matteColor);matte.setAccessibleName("Export background color");matte.setAccessibleDescription(hex);matte.setToolTip(hex);
    };
    auto showPageSize=[&]{
        const auto size=imaging::scaledExportSize(uint32_t(snapshot.width),uint32_t(snapshot.height),scale.currentData().toDouble());
        auto inches=[&](uint32_t pixels){auto text=QString::number(pixels/snapshot.resolution,'f',2);while(text.endsWith('0'))text.chop(1);if(text.endsWith('.'))text.chop(1);return text;};
        pageSize.setText(QString("%1 × %2 in at %3 DPI (%4 × %5 px)").arg(inches(size.width),inches(size.height)).arg(qRound(snapshot.resolution)).arg(size.width).arg(size.height));
    };
    showPageSize();layout.setRowVisible(&pageSize,false);
    QLabel preview;preview.setObjectName("exportPreview");preview.setMinimumSize(520,320);preview.setAlignment(Qt::AlignCenter);previewColumn->addWidget(&preview,1);
    ui::OptionSlider previewZoom(Qt::Horizontal);previewZoom.setObjectName("exportPreviewZoom");previewZoom.setAccessibleName("Preview zoom");previewZoom.setRange(25,400);previewZoom.setDefaultValue(100);previewZoom.setValue(100);
    QLabel zoomValue;zoomValue.setObjectName("exportPreviewZoomValue");auto* zoomRow=valued(previewZoom,zoomValue," %");zoomRow->insertWidget(0,ui::makeCaption("Preview zoom"));previewColumn->addLayout(zoomRow);
    QPixmap previewSource;auto showPreview=[&]{if(previewSource.isNull())return;preview.setPixmap(previewSource.scaled(previewSource.size()*previewZoom.value()/100.,Qt::KeepAspectRatio,Qt::SmoothTransformation));};
    auto* resultRow=new QHBoxLayout;resultRow->setSpacing(10);previewColumn->addLayout(resultRow);
    QLabel bytesLabel;bytesLabel.setObjectName("exportEncodedSize");bytesLabel.setWordWrap(true);
    auto* sizeCaption=ui::makeCaption("Encoded size");sizeCaption->setObjectName("exportEncodedSizeCaption");resultRow->addWidget(sizeCaption);resultRow->addWidget(&bytesLabel,1);
    // Only the encoded size is a prominent figure under its caption; progress, instructions and errors are quiet captions.
    const auto showResult=[&](const QString& text,bool size){sizeCaption->setVisible(size);bytesLabel.setProperty("glassFigure",size);bytesLabel.setProperty("optionCaption",!size);bytesLabel.style()->unpolish(&bytesLabel);bytesLabel.style()->polish(&bytesLabel);bytesLabel.setText(text);};
    QPushButton animatedPreview("Play");animatedPreview.setObjectName("exportAnimatedPreview");animatedPreview.setAccessibleName("Animated preview");animatedPreview.setEnabled(false);ui::markDialogPill(&animatedPreview);resultRow->addWidget(&animatedPreview);
    QTimer animationTimer;animationTimer.setSingleShot(true);
    std::vector<std::pair<QImage,int>> previewFrames;size_t previewFrame=0;bool playing=false;
    auto stopAnimation=[&]{animationTimer.stop();playing=false;animatedPreview.setText("Play");};
    auto showFrame=[&]{if(previewFrames.empty())return;previewSource=QPixmap::fromImage(previewFrames[previewFrame].first);showPreview();dialog.setProperty("animatedPreviewFrame",int(previewFrame));};
    connect(&animationTimer,&QTimer::timeout,&dialog,[&]{if(!playing||previewFrames.empty())return;previewFrame=(previewFrame+1)%previewFrames.size();showFrame();animationTimer.start(std::max(20,previewFrames[previewFrame].second));});
    connect(&animatedPreview,&QPushButton::clicked,&dialog,[&]{if(playing){stopAnimation();return;}if(previewFrames.size()<2)return;playing=true;animatedPreview.setText("Pause");animationTimer.start(std::max(20,previewFrames[previewFrame].second));});
    QDialogButtonBox buttons(QDialogButtonBox::Save|QDialogButtonBox::Cancel);buttons.setObjectName("exportButtons");root->addWidget(&buttons);
    ui::markDialogPill(buttons.button(QDialogButtonBox::Save),true);ui::markDialogPill(buttons.button(QDialogButtonBox::Cancel));
    struct Prepared {imaging::StreamingExportResult result;std::vector<std::pair<QImage,int>> frames;QString path,error;bool cancelled{};};
    QFutureWatcher<Prepared> watcher;QTimer debounce,progress;debounce.setSingleShot(true);debounce.setInterval(200);progress.setInterval(80);
    auto cancel=std::make_shared<std::atomic_bool>(false);auto percent=std::make_shared<std::atomic_uint32_t>(0);
    quint64 generation=0,runningGeneration=0;bool running=false,closed=false;QString readyPath;
    std::function<void()> start;
    auto changed=[&]{
        stopAnimation();previewFrames.clear();previewFrame=0;animatedPreview.setEnabled(false);
        ++generation;cancel->store(true);
        if(!readyPath.isEmpty())QFile::remove(readyPath);
        readyPath.clear();dialog.setProperty("readyExportPath",QString());
        previewSource=QPixmap();preview.clear();
        buttons.button(QDialogButtonBox::Save)->setEnabled(false);showResult("Updating preview…",false);debounce.start();
    };
    start=[&]{
        if(running||closed)return;
        if(colorMode.currentIndex()==1&&cmykAllowed()&&!outputProfile){showResult("Choose a CMYK output profile",false);return;}
        running=true;runningGeneration=generation;cancel=std::make_shared<std::atomic_bool>(false);percent->store(0);
        imaging::ExportOptions options;options.format=(kind()==ExportKind::Png||kind()==ExportKind::ChannelPack)?imaging::ImageFormat::Png:kind()==ExportKind::Jpeg?imaging::ImageFormat::Jpeg:kind()==ExportKind::Tiff?imaging::ImageFormat::Tiff:kind()==ExportKind::Exr?imaging::ImageFormat::Exr:imaging::ImageFormat::Pdf;options.cmykProfile=colorMode.currentIndex()==1&&cmykAllowed()?outputProfile:nullptr;options.jpegQuality=quality.value()/100.;
        if(kind()==ExportKind::Jpeg)options.jpegMode=static_cast<imaging::JpegMode>(jpegMode.currentIndex());
        if(kind()==ExportKind::Png){options.pngTransparency=transparency.isChecked();options.pngInterlaced=interlaced.isChecked();}
        if(kind()==ExportKind::Pdf)options.scale=scale.currentData().toDouble();
        options.matteR=uint8_t(matteColor.red());options.matteG=uint8_t(matteColor.green());options.matteB=uint8_t(matteColor.blue());options.cancelled=[flag=cancel]{return flag->load();};
        const bool gif=kind()==ExportKind::Gif;
        const bool pack=kind()==ExportKind::ChannelPack;
        const bool psd=kind()==ExportKind::Psd;
        std::array<std::string,4> sources;for(size_t c=0;c<channels.size();++c)sources[c]=channels[c].currentData().toString().toStdString();
        const auto path=temp.filePath(QString("preview-%1.%2").arg(generation).arg((kind()==ExportKind::Png||pack)?"png":kind()==ExportKind::Jpeg?"jpg":kind()==ExportKind::Tiff?"tif":kind()==ExportKind::Exr?"exr":gif?"gif":psd?"psd":"pdf"));
        watcher.setFuture(QtConcurrent::run([snapshot,path,options,percent,gif,pack,psd,sources,animated,activeLayer]{Prepared out;out.path=path;try{
            if(psd)out.result=imaging::exportPsdAtomic(snapshot,nativePath(path),options,{},[percent](uint32_t done,uint32_t total){percent->store(total?uint32_t(100ULL*done/total):0);});
            else if(pack)out.result=exportChannelPackAtomic(snapshot,nativePath(path),sources,options,{},[percent](uint32_t done,uint32_t total){percent->store(total?uint32_t(100ULL*done/total):0);});
            else if(!gif)out.result=exportDocumentAtomic(snapshot,nativePath(path),options,{},[percent](uint32_t done,uint32_t total){percent->store(total?uint32_t(100ULL*done/total):0);});
            else{
                auto document=snapshot;
                std::vector<size_t> layers;for(size_t i=0;i<document.layers.size();++i)if(document.layers[i].animation)layers.push_back(i);
                if(layers.empty())throw std::runtime_error("No GIF frames to export");
                auto driver=std::find_if(layers.begin(),layers.end(),[&](size_t i){return document.layers[i].id==activeLayer;});
                if(driver!=layers.end())std::iter_swap(layers.begin(),driver);
                auto duration=[](int delayMs)->uint64_t{return delayMs==0?2:std::max<uint64_t>(1,(uint64_t(delayMs)+5)/10);};
                for(auto i:layers)if(document.layers[i].animation->frames.empty())throw std::runtime_error("No GIF frames to export");
                uint64_t end=0;for(const auto& frame:document.layers[layers.front()].animation->frames)end+=duration(frame.delayMs);
                std::vector<size_t> indices(layers.size(),0);std::vector<uint64_t> next;next.reserve(layers.size());
                for(auto i:layers)next.push_back(duration(document.layers[i].animation->frames.front().delayMs));
                const uint64_t pixels=uint64_t(document.width)*document.height;
                imaging::GifAnimation frames;SoftwareRenderer renderer;uint64_t at=0;
                while(at<end){
                    if(options.cancelled&&options.cancelled())throw imaging::ExportCancelled();
                    if(frames.frames.size()>=4096||(pixels&&frames.frames.size()>=imaging::maxExportPixels/pixels))throw std::runtime_error("GIF export exceeds the frame or pixel budget");
                    uint64_t until=end;
                    for(size_t j=0;j<layers.size();++j){auto& layer=document.layers[layers[j]];layer.animation->selectedFrame=indices[j];layer.raster=layer.animation->frames[indices[j]].raster;until=std::min(until,next[j]);}
                    const auto rendered=renderer.render(document,0,0,document.width,document.height);
                    if(!rendered)throw std::runtime_error("Could not render GIF frame");
                    imaging::RgbaImage image{uint32_t(document.width),uint32_t(document.height),size_t(document.width)*4,rendered->rgba()};
                    const auto delay=animated==1?unsigned((document.layers[layers.front()].animation->frames[indices.front()].delayMs+5)/10):unsigned(until-at);
                    frames.frames.push_back({std::move(image),delay});at=until;
                    for(size_t j=0;j<layers.size();++j)if(next[j]==at){const auto& animation=*document.layers[layers[j]].animation;indices[j]=(indices[j]+1)%animation.frames.size();next[j]+=duration(animation.frames[indices[j]].delayMs);}
                    percent->store(uint32_t(90ULL*at/end));
                }
                const auto& first=frames.frames.front().image;
                QImage previewImage(first.pixels.data(),int(first.width),int(first.height),qsizetype(first.stride),QImage::Format_RGBA8888_Premultiplied);
                auto scaled=previewImage.scaled(520,320,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                if(scaled.isNull())throw std::runtime_error("Cannot create GIF preview");
                auto& preview=out.result.preview;preview.width=uint32_t(scaled.width());preview.height=uint32_t(scaled.height());preview.stride=size_t(preview.width)*4;preview.pixels.resize(preview.stride*preview.height);
                for(uint32_t y=0;y<preview.height;++y)std::memcpy(preview.pixels.data()+y*preview.stride,scaled.constScanLine(int(y)),preview.stride);
                // Keep bounded, downscaled copies for animation; the export itself
                // remains the full-resolution encoded file prepared above.
                const double maxPixels=double(32*1024*1024/4)/frames.frames.size();
                const double ratio=std::min({1.,520./document.width,320./document.height,std::sqrt(maxPixels/(double(document.width)*document.height))});
                const int previewWidth=std::max(1,int(document.width*ratio)),previewHeight=std::max(1,int(document.height*ratio));
                out.frames.reserve(frames.frames.size());
                for(const auto& frame:frames.frames){if(options.cancelled&&options.cancelled())throw imaging::ExportCancelled();const auto& image=frame.image;QImage view(image.pixels.data(),int(image.width),int(image.height),qsizetype(image.stride),QImage::Format_RGBA8888_Premultiplied);auto scaledFrame=view.scaled(previewWidth,previewHeight,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);if(scaledFrame.isNull())throw std::runtime_error("Cannot create animated GIF preview");out.frames.emplace_back(scaledFrame.copy(),int(frame.delayCentiseconds)*10);}
                imaging::encodeGif(nativePath(path),frames,options.cancelled);
                out.result.encodedBytes=std::filesystem::file_size(nativePath(path));percent->store(100);
            }
        }catch(const imaging::ExportCancelled&){out.cancelled=true;}catch(const std::exception&e){if(options.cancelled&&options.cancelled())out.cancelled=true;else out.error=QString::fromUtf8(e.what());}return out;}));
    };
    connect(&watcher,&QFutureWatcher<Prepared>::finished,&dialog,[&]{
        running=false;if(closed)return;auto prepared=watcher.result();
        if(runningGeneration!=generation){QFile::remove(prepared.path);if(!debounce.isActive())debounce.start(0);return;}
        if(prepared.cancelled)return;
        if(!prepared.error.isEmpty()){showResult(prepared.error,false);return;}
        const auto&image=prepared.result.preview;
        QImage shown(image.pixels.data(),int(image.width),int(image.height),qsizetype(image.stride),QImage::Format_RGBA8888_Premultiplied);
        if(shown.isNull()){showResult("Cannot display export preview",false);return;}
        previewSource=QPixmap::fromImage(shown.copy());showPreview();readyPath=prepared.path;
        previewFrames=std::move(prepared.frames);previewFrame=0;animatedPreview.setEnabled(kind()==ExportKind::Gif&&previewFrames.size()>1);if(!previewFrames.empty())showFrame();
        const auto size=prepared.result.encodedBytes;
        showResult(size&&size<10000?QStringLiteral("< 0.01 Mb"):QString::number(double(size)/1000000.,'f',2)+" Mb",true);buttons.button(QDialogButtonBox::Save)->setEnabled(true);
        dialog.setProperty("readyExportPath",readyPath);dialog.setProperty("readyExportGeneration",generation);
    });
    connect(&debounce,&QTimer::timeout,&dialog,start);
    connect(&progress,&QTimer::timeout,&dialog,[&]{if(running&&runningGeneration==generation)showResult(QString("Encoding %1%").arg(percent->load()),false);});
    auto applyKind=[&]{for(auto& box:channels)layout.setRowVisible(&box,kind()==ExportKind::ChannelPack);const bool matteUsed=kind()==ExportKind::Jpeg||kind()==ExportKind::Pdf||(kind()==ExportKind::Png&&!transparency.isChecked())||(kind()==ExportKind::Tiff&&colorMode.currentIndex()==1);colorMode.setEnabled(cmykAllowed());profileButton.setEnabled(cmykAllowed()&&colorMode.currentIndex()==1);quality.setEnabled(kind()==ExportKind::Jpeg);matte.setEnabled(matteUsed);layout.setRowVisible(&matte,matteUsed||kind()==ExportKind::Png);scale.setEnabled(kind()==ExportKind::Pdf);layout.setRowVisible(&qualityRow,kind()==ExportKind::Jpeg);layout.setRowVisible(&jpegMode,kind()==ExportKind::Jpeg);layout.setRowVisible(&transparency,kind()==ExportKind::Png);layout.setRowVisible(&interlaced,kind()==ExportKind::Png);layout.setRowVisible(&scale,kind()==ExportKind::Pdf);layout.setRowVisible(&pageSize,kind()==ExportKind::Pdf);layout.setRowVisible(&changes,kind()==ExportKind::Psd&&!psdChanges.isEmpty());animatedPreview.setVisible(kind()==ExportKind::Gif);};
    for(auto& box:channels)connect(&box,&QComboBox::currentIndexChanged,&dialog,changed);
    connect(&colorMode,&QComboBox::currentIndexChanged,&dialog,[&]{applyKind();changed();});
    connect(&profileButton,&QPushButton::clicked,&dialog,[&]{const auto path=chooseNativeCmykProfilePath();if(path.isEmpty())return;try{auto profile=imaging::readCmykProfile(nativePath(path));outputProfile=std::move(profile);profileButton.setText(QString::fromStdString(outputProfile->name));changed();}catch(const std::exception& error){QMessageBox::critical(&dialog,"CMYK profile",error.what());}});
    connect(&format,&QComboBox::currentIndexChanged,&dialog,[&]{applyKind();changed();});
    connect(&scale,&QComboBox::currentIndexChanged,&dialog,[&]{showPageSize();changed();});
    connect(&quality,&QSlider::valueChanged,&dialog,changed);
    connect(&jpegMode,&QComboBox::currentIndexChanged,&dialog,changed);
    connect(&transparency,&QCheckBox::toggled,&dialog,[&]{applyKind();changed();});
    connect(&interlaced,&QCheckBox::toggled,&dialog,changed);
    connect(&previewZoom,&QSlider::valueChanged,&dialog,showPreview);
    connect(&matte,&QAbstractButton::clicked,&dialog,[&]{auto color=QColorDialog::getColor(matteColor,&dialog,"Export background");if(color.isValid()){matteColor=color;showMatte();changed();}});
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{if(!readyPath.isEmpty()&&!running)dialog.accept();});
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    showMatte();applyKind();changed();progress.start();
    ui::makeGlassDialog(&dialog);
    const auto response=dialog.exec();closed=true;stopAnimation();debounce.stop();progress.stop();cancel->store(true);watcher.waitForFinished();
    if(response!=QDialog::Accepted||readyPath.isEmpty())return;
    const auto chosen=kind();
    auto suggested=(p->path.isEmpty()?QString("Untitled"):QFileInfo(p->path).completeBaseName())+((chosen==ExportKind::Png||chosen==ExportKind::ChannelPack)?".png":chosen==ExportKind::Jpeg?".jpg":chosen==ExportKind::Tiff?".tif":chosen==ExportKind::Exr?".exr":chosen==ExportKind::Gif?".gif":chosen==ExportKind::Psd?".psd":".pdf");
    // A document opened from an image goes back beside it, under its name.
    if(!sourceImage.isEmpty()){suggested=withExportSuffix(sourceImage,chosen);if(!QFileInfo(suggested).dir().exists())suggested=QFileInfo(suggested).fileName();}
    const auto destination=chooseNativeExportDestination(this,chosen,suggested);if(destination.isEmpty())return;
    ui::ExportProgressDialog saving(this,"Export Image","Saving image",1);saving.setObjectName("imageExportSaving");saving.setProgress(0,QFileInfo(destination).fileName());
    auto copyCancelled=std::make_shared<std::atomic_bool>(false);QFutureWatcher<QString> copy;
    saving.setCancelHandler([copyCancelled]{copyCancelled->store(true);});
    connect(&copy,&QFutureWatcher<QString>::finished,&saving,&QDialog::accept);
    copy.setFuture(QtConcurrent::run([readyPath,destination,copyCancelled]{try{imaging::copyEncodedAtomic(nativePath(readyPath),nativePath(destination),[copyCancelled]{return copyCancelled->load();});return QString();}catch(const imaging::ExportCancelled&){return QString();}catch(const std::exception&e){return QString::fromUtf8(e.what());}}));
    saving.exec();copy.waitForFinished();if(!copy.result().isEmpty())throw std::runtime_error(copy.result().toStdString());
    if(chosen==ExportKind::Jpeg&&!copyCancelled->load()){settings.setValue("jpegExportQuality",quality.value()/100.);settings.setValue("jpegExportMode",jpegMode.currentText());}
    // Channel Pack is a packing mode: it stays with its document and is not offered to other ones.
    if(!copyCancelled->load()){if(chosen!=ExportKind::ChannelPack)settings.setValue("lastExportFormat",format.currentText());p->exportFormat=format.currentText();}
    // The file that produced the encoded preview is copied exactly. No project/history mutation.
}
void MainWindow::exportLayers(){
    auto*p=current();if(!p||!p->document||p->importing||p->projectBusy)return;
    imaging::validateExportExtent(uint32_t(p->document->width),uint32_t(p->document->height));
    const Document snapshot=*p->document;
    const auto selected=layerSelection().ids;
    struct Target{std::string id;QString name,file,path;};
    std::vector<Target> targets;
    {
        // Front to back, so that when two layers share a name the upper one keeps it.
        QSet<QString> used;
        for(auto layer=snapshot.layers.rbegin();layer!=snapshot.layers.rend();++layer){
            if(std::find(selected.begin(),selected.end(),layer->id)==selected.end())continue;
            const auto stem=ui::layerExportStem(QString::fromStdString(layer->name));
            auto unique=stem;for(int number=2;used.contains(unique.toCaseFolded());++number)unique=stem+' '+QString::number(number);
            used.insert(unique.toCaseFolded());
            targets.push_back({layer->id,QString::fromStdString(layer->name),unique+".png",{}});
        }
    }
    if(targets.empty())return;
    if(targets.size()==1){
        targets[0].path=chooseNativeExportDestination(this,ExportKind::Png,targets[0].file,L"Export Layer as PNG");
        if(targets[0].path.isEmpty())return;
    }else{
        const auto folder=chooseNativeExportFolder(this);if(folder.isEmpty())return;
        QStringList existing;
        for(auto& target:targets){target.path=QDir(folder).filePath(target.file);if(QFileInfo::exists(target.path))existing.append(target.file);}
        if(!existing.isEmpty()){
            const auto listed=existing.mid(0,8).join('\n')+(existing.size()>8?QString("\n… and %1 more").arg(existing.size()-8):QString());
            QMessageBox box(QMessageBox::Warning,"Export Layers as PNGs",QString("%1 of the files already exist in this folder:\n\n%2\n\nReplace them?").arg(existing.size()).arg(listed),QMessageBox::NoButton,this);
            box.setObjectName("layerExportReplace");box.setProperty("studioChrome",true);
            auto* replace=box.addButton("Replace",QMessageBox::AcceptRole);auto* cancel=box.addButton("Cancel",QMessageBox::RejectRole);
            box.setDefaultButton(cancel);box.setEscapeButton(cancel);box.exec();
            if(box.clickedButton()!=replace)return;
        }
    }
    struct Outcome{int written{};QStringList empty,failed;bool cancelled{};};
    const int total=int(targets.size());
    p->projectBusy=true;refresh(false,false);
    struct Restore {std::function<void()> action;~Restore(){action();}} restore{[&]{p->projectBusy=false;refresh(false,false);}};
    ui::ExportProgressDialog progress(this,"Export Layers as PNGs","Saving layer",total);progress.setObjectName("layerExportProgress");progress.setProgress(0,targets[0].file);
    auto cancelled=std::make_shared<std::atomic_bool>(false);QFutureWatcher<Outcome> watcher;
    progress.setCancelHandler([cancelled]{cancelled->store(true);});
    connect(&watcher,&QFutureWatcher<Outcome>::finished,&progress,[&]{const auto done=watcher.result();progress.finish(done.cancelled?-1:done.written+int(done.empty.size())+int(done.failed.size()));});
    auto* dialog=&progress;
    watcher.setFuture(QtConcurrent::run([snapshot,targets,cancelled,dialog,total]{
        Outcome outcome;
        for(int index=0;index<total;++index){
            const auto& target=targets[size_t(index)];
            if(cancelled->load()){outcome.cancelled=true;break;}
            QMetaObject::invokeMethod(dialog,[dialog,index,file=target.file]{dialog->setProgress(index,file);},Qt::QueuedConnection);
            imaging::ExportOptions options;options.cancelled=[cancelled]{return cancelled->load();};
            try{
                if(exportLayerPngAtomic(snapshot,target.id,nativePath(target.path),options))++outcome.written;
                else{outcome.empty.append(target.name);QMetaObject::invokeMethod(dialog,[dialog,index]{dialog->markSkipped(index);},Qt::QueuedConnection);}
            }catch(const imaging::ExportCancelled&){outcome.cancelled=true;break;}
            catch(const std::exception& error){
                outcome.failed.append(QString("%1 (%2)").arg(target.name,QString::fromUtf8(error.what())));
                QMetaObject::invokeMethod(dialog,[dialog,index]{dialog->markSkipped(index);},Qt::QueuedConnection);
            }
        }
        return outcome;
    }));
    progress.exec();watcher.waitForFinished();
    const auto outcome=watcher.result();
    // Only an export that wrote every layer is announced as done; anything else says exactly how many files exist.
    QStringList lines;
    if(outcome.cancelled||!outcome.failed.isEmpty()||!outcome.empty.isEmpty())lines.append(QString(outcome.cancelled?"Export cancelled. %1 of %2 PNG file(s) written.":"%1 of %2 PNG file(s) written.").arg(outcome.written).arg(total));
    if(!outcome.failed.isEmpty())lines.append("Could not write:\n"+outcome.failed.join('\n'));
    if(!outcome.empty.isEmpty())lines.append("Nothing to export, no visible pixels:\n"+outcome.empty.join('\n'));
    if(lines.isEmpty()){statusBar()->showMessage(total==1?QString("Exported %1").arg(QDir::toNativeSeparators(targets[0].path)):QString("Exported %1 layers as PNG files").arg(outcome.written),8000);return;}
    QMessageBox summary(outcome.cancelled||!outcome.failed.isEmpty()?QMessageBox::Warning:QMessageBox::Information,"Export Layers as PNGs",lines.join("\n\n"),QMessageBox::Ok,this);
    summary.setObjectName("layerExportSummary");summary.setProperty("studioChrome",true);summary.exec();
}
}
