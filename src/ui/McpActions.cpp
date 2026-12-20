#include "MainWindow.h"
#include "mcp/McpBridge.h"
#include "core/DocumentExport.h"
#include "persistence/ProjectStore.h"
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace compositor {
namespace {
using mcp::Failure;
constexpr int previewLongSide=960;
constexpr int maxDimension=30000;
constexpr std::size_t maxLayers=10000;

QString layerKind(const Layer& layer){
    if(layer.group)return "group";
    if(!layer.adjustmentJson.empty())return "adjustment";
    if(!layer.shapeJson.empty())return "shape";
    if(layer.text)return "text";
    return "pixel";
}
QJsonObject layerJson(const Layer& layer){
    return {{"id",QString::fromStdString(layer.id)},{"name",QString::fromStdString(layer.name)},{"kind",layerKind(layer)},
        {"parent_id",QString::fromStdString(layer.parentId)},{"visible",layer.visible},{"opacity",layer.opacity},
        {"blend_mode",QString::fromLatin1(blendNames[size_t(layer.blend)])},{"has_mask",layer.mask.has_value()},
        {"transform",QJsonObject{{"x",layer.transform.x},{"y",layer.transform.y},{"width",layer.transform.width},{"height",layer.transform.height},
            {"rotation",layer.transform.rotation},{"flip_x",layer.transform.flipX},{"flip_y",layer.transform.flipY}}}};
}
Layer* findLayer(Document& document,const std::string& id){
    for(auto& layer:document.layers)if(layer.id==id)return &layer;
    return nullptr;
}
std::string layerId(const QJsonObject& arguments){
    const auto value=arguments.value("layer_id");
    if(!value.isString()||value.toString().isEmpty())throw Failure("Provide layer_id.");
    return value.toString().toStdString();
}
QString requiredString(const QJsonObject& arguments,const char* name){
    const auto value=arguments.value(name);
    if(!value.isString()||value.toString().isEmpty())throw Failure(std::string("Provide ")+name+".");
    return value.toString();
}
constexpr double maxTransformMagnitude=1'000'000;
double finiteNumber(const QJsonValue& value,const char* name){
    if(!value.isDouble()||!std::isfinite(value.toDouble()))throw Failure(std::string(name)+" must be a finite number.");
    return value.toDouble();
}
double boundedNumber(const QJsonValue& value,const char* name){
    const double number=finiteNumber(value,name);
    if(std::abs(number)>maxTransformMagnitude)throw Failure(std::string(name)+" must be between -1000000 and 1000000.");
    return number;
}
int dimension(const QJsonObject& arguments,const char* name){
    const auto value=arguments.value(name);
    const double number=value.toDouble(-1);
    if(!value.isDouble()||number!=std::floor(number)||number<1||number>maxDimension)
        throw Failure(std::string(name)+" must be a whole number from 1 to 30000.");
    return int(number);
}
std::vector<std::string> layerOrder(const Document& document){
    std::vector<std::string> ids;ids.reserve(document.layers.size());
    for(const auto& layer:document.layers)ids.push_back(layer.id);
    return ids;
}
std::filesystem::path nativeOf(const QString& path){return std::filesystem::path(QDir::toNativeSeparators(path).toStdWString());}
imaging::ExportOptions exportOptions(const Document& document){imaging::ExportOptions options;options.dpi=document.resolution;return options;}
imaging::StreamExportLimits exportLimits(){imaging::StreamExportLimits limits;limits.previewWidth=limits.previewHeight=0;return limits;}
}

bool MainWindow::startMcpBridge(const QString& pipeName){
    if(!mcpBridge_){
        mcp::Bridge::Host host;
        host.askConsent=[this]{return askMcpConsent();};
        host.perform=[this](const QString& action,const QJsonObject& arguments){return performMcp(action,arguments);};
        mcpBridge_=new mcp::Bridge(std::move(host),this);
    }
    return mcpBridge_->listen(pipeName);
}
QByteArray MainWindow::handleMcpRequest(const QByteArray& line){
    if(!mcpBridge_)return mcp::failureReply({},"The MCP bridge is not started.");
    return mcpBridge_->handle(line);
}
mcp::Access MainWindow::askMcpConsent(){
    if(managingProjectOpen_||QApplication::activeModalWidget())return mcp::Access::Undecided;
    QMessageBox box(QMessageBox::Question,"Allow MCP control?",
        "Local MCP clients can view and edit open projects, save and export files, and run any editor command that is available, including ones that open files or close projects. You can change this under Help > MCP Control.",
        QMessageBox::NoButton,this);
    box.setProperty("studioChrome",true);
    auto* allow=box.addButton("Allow",QMessageBox::AcceptRole);
    auto* deny=box.addButton("Don't Allow",QMessageBox::RejectRole);
    box.setDefaultButton(deny);box.setEscapeButton(deny);
    activateWindow();raise();
    box.exec();
    return box.clickedButton()==allow?mcp::Access::Allowed:mcp::Access::Denied;
}
QJsonObject MainWindow::mcpProjectSummary(EditorProject& project){
    QJsonObject summary{{"project_id",project.mcpId},{"title",tabs_->tabText(tabs_->indexOf(project.page))},{"active",&project==current()},
        {"has_document",project.document.has_value()},{"modified",project.history.modified()},{"path",project.path}};
    if(!project.document)return summary;
    const auto& document=*project.document;
    QJsonArray layers;for(const auto& layer:document.layers)layers.append(layerJson(layer));
    QJsonArray blends;for(const auto* name:blendNames)blends.append(QString::fromLatin1(name));
    summary.insert("width",document.width);summary.insert("height",document.height);summary.insert("resolution",document.resolution);
    summary.insert("layers",layers);summary.insert("active_layer_id",QString::fromStdString(project.active));
    summary.insert("can_undo",project.history.canUndo());summary.insert("can_redo",project.history.canRedo());
    summary.insert("blend_modes",blends);
    return summary;
}
EditorProject& MainWindow::mcpTargetProject(const QJsonObject& arguments,bool editing){
    auto* project=current();
    if(!project||!project->document)throw Failure("Open or create a project first.");
    if(arguments.value("project_id").toString()!=project->mcpId)throw Failure("The active tab changed. Call select_project before continuing.");
    if(editing&&!canEditLayers())throw Failure("Compositor is busy with another tool or dialog. Finish it in the app and try again.");
    return *project;
}
QJsonObject MainWindow::performMcp(const QString& action,const QJsonObject& arguments){
    if(action=="list_projects"){
        QJsonArray list;
        for(auto& project:projects_)list.append(QJsonObject{{"project_id",project->mcpId},{"title",tabs_->tabText(tabs_->indexOf(project->page))},
            {"active",project.get()==current()},{"modified",project->history.modified()},{"has_document",project->document.has_value()}});
        return {{"projects",list}};
    }
    if(action=="new_project"){
        if(!canSwitchProjects())throw Failure("Compositor is busy with another tool or dialog.");
        const int width=dimension(arguments,"width"),height=dimension(arguments,"height");
        if(std::uint64_t(width)*std::uint64_t(height)>maxRasterPixels)throw Failure("The canvas must not exceed 100 megapixels.");
        Document document;document.id=newId();document.width=width;document.height=height;
        Layer layer;layer.id=newId();layer.name="Layer 1";layer.transform={0,0,double(width),double(height)};
        document.layers.push_back(layer);
        auto& project=addProject(std::move(document),QString("Untitled %1").arg(nextProjectNumber_++),false);
        if(project.canvas)project.canvas->fit();
        return mcpProjectSummary(project);
    }
    if(action=="open_project"){
        if(!canSwitchProjects())throw Failure("Compositor is busy with another tool or dialog.");
        const auto path=requiredString(arguments,"path");
        if(const auto problem=mcp::validateExistingProjectPath(path);!problem.isEmpty())throw Failure(problem.toStdString());
        {
            const auto update=qScopeGuard([this]{refresh(false,false);});
            QScopedValueRollback<bool> managing(managingProjectOpen_,true);refresh(false,false);
            loadProjectDirectory(path);
        }
        auto* project=current();if(!project)throw Failure("Compositor could not open the project.");
        return mcpProjectSummary(*project);
    }
    if(action=="select_project"){
        if(!canSwitchProjects())throw Failure("Compositor is busy with another tool or dialog.");
        const auto id=requiredString(arguments,"project_id");
        for(std::size_t index=0;index<projects_.size();++index)if(projects_[index]->mcpId==id){
            tabs_->setCurrentIndex(int(index));
            if(current()!=projects_[index].get())throw Failure("Compositor could not switch to that tab.");
            return mcpProjectSummary(*projects_[index]);
        }
        throw Failure("Project tab was not found.");
    }
    if(action=="get_project")return mcpProjectSummary(mcpTargetProject(arguments,false));
    if(action=="list_commands"){
        mcpTargetProject(arguments,false);commands_->refresh();
        QJsonArray list;for(const auto& item:commands_->listCommands())list.append(QJsonObject{{"id",item.id},{"menu",item.menu},{"title",item.label},{"enabled",item.enabled}});
        return {{"commands",list}};
    }
    if(action=="run_command"){
        mcpTargetProject(arguments,false);
        const auto id=requiredString(arguments,"command_id");
        if(commandState().modalDialog)throw Failure("Close the current dialog first.");
        commands_->refresh();
        bool enabled=false,found=false;
        for(const auto& item:commands_->listCommands())if(item.id==id){found=true;enabled=item.enabled;}
        if(!found)throw Failure("Unknown command ID.");
        if(!enabled)throw Failure("That command is not available right now.");
        QTimer::singleShot(0,this,[this,id]{commands_->invoke(id);});
        return {{"started",true}};
    }
    if(action=="preview"){
        auto& project=mcpTargetProject(arguments,false);
        QTemporaryDir directory;if(!directory.isValid())throw Failure("No temporary folder is available.");
        const auto path=directory.filePath("preview.png");
        exportDocumentAtomic(*project.document,nativeOf(path),exportOptions(*project.document),exportLimits());
        QImage image(path);
        if(image.isNull())throw Failure("A preview is not available for this canvas size.");
        if(std::max(image.width(),image.height())>previewLongSide)image=image.scaled(previewLongSide,previewLongSide,Qt::KeepAspectRatio,Qt::SmoothTransformation);
        QByteArray png;QBuffer buffer(&png);buffer.open(QIODevice::WriteOnly);
        if(!image.save(&buffer,"PNG"))throw Failure("The preview could not be encoded.");
        return {{"image_png_base64",QString::fromLatin1(png.toBase64())},{"width",image.width()},{"height",image.height()}};
    }
    if(action=="save_project"){
        auto& project=mcpTargetProject(arguments,true);
        if(project.path.isEmpty())throw Failure("This project has no file yet. Use save_project_copy, then open the copy.");
        if(!project.saveJob.isNull())throw Failure("A save is already in progress.");
        if(!saveProject())throw Failure("The project was not saved.");
        if(!waitForProjectSave(project))throw Failure(project.saveError.toStdString());
        return mcpProjectSummary(project);
    }
    if(action=="save_project_copy"){
        auto& project=mcpTargetProject(arguments,true);
        const auto path=requiredString(arguments,"path");
        if(const auto problem=mcp::validateNewOutputPath(path,".comp");!problem.isEmpty())throw Failure(problem.toStdString());
        ProjectStore store(makeWicProjectCodec());store.save(nativeOf(path),*project.document,project.active);
        return {{"path",path}};
    }
    if(action=="export_png"){
        auto& project=mcpTargetProject(arguments,true);
        const auto path=requiredString(arguments,"path");
        if(const auto problem=mcp::validateNewOutputPath(path,".png");!problem.isEmpty())throw Failure(problem.toStdString());
        exportDocumentAtomic(*project.document,nativeOf(path),exportOptions(*project.document),exportLimits());
        return {{"path",path}};
    }
    if(action=="undo"||action=="redo"){
        auto& project=mcpTargetProject(arguments,true);
        const bool undoing=action=="undo";
        if(textSession_||drawingOriginal_||!ui::canUseHistory(commandState()))throw Failure("Compositor is busy with another tool or dialog.");
        if(!(undoing?project.history.canUndo():project.history.canRedo()))throw Failure(undoing?"Nothing to undo.":"Nothing to redo.");
        auto snapshot=undoing?project.history.undo():project.history.redo();
        if(!snapshot)throw Failure("The history step could not be applied.");
        restoreHistorySnapshot(std::move(*snapshot));
        return mcpProjectSummary(project);
    }
    auto& project=mcpTargetProject(arguments,true);
    if(action=="add_layer"){
        if(project.document->layers.size()>=maxLayers)throw Failure("The document has reached its layer limit.");
        const auto kind=arguments.value("kind").toString("pixel");
        if(kind!="pixel"&&kind!="group")throw Failure("Use pixel or group for kind.");
        const auto before=project.document->layers.size();
        if(kind=="pixel")newBlankLayer();else layerCommand(0);
        if(project.document->layers.size()==before)throw Failure("The layer could not be added.");
        return mcpProjectSummary(project);
    }
    const auto id=layerId(arguments);
    auto* layer=findLayer(*project.document,id);
    if(!layer)throw Failure("Layer was not found in the active project.");
    const auto select=[&]{project.active=id;project.selected={id};project.maskSelected=false;refresh(false,true);};
    if(action=="select_layer"){select();return mcpProjectSummary(project);}
    if(action=="edit_layer"){
        std::optional<std::string> name;std::optional<bool> visible;std::optional<double> opacity;std::optional<Blend> blend;std::optional<QJsonObject> placement;
        if(arguments.contains("name")){
            const auto text=requiredString(arguments,"name");if(text.size()>200)throw Failure("The layer name is too long.");
            name=text.toStdString();
        }
        if(arguments.contains("visible")){if(!arguments.value("visible").isBool())throw Failure("visible must be true or false.");visible=arguments.value("visible").toBool();}
        if(arguments.contains("opacity")){const auto value=finiteNumber(arguments.value("opacity"),"opacity");if(value<0||value>1)throw Failure("opacity must be from 0 to 1.");opacity=value;}
        if(arguments.contains("blend_mode")){
            const auto text=requiredString(arguments,"blend_mode");bool matched=false;
            for(size_t index=0;index<blendNames.size();++index)if(text.compare(QString::fromLatin1(blendNames[index]),Qt::CaseInsensitive)==0){blend=Blend(index);matched=true;}
            if(!matched)throw Failure("Unknown blend_mode. get_project lists the supported names.");
        }
        if(arguments.contains("transform")){if(!arguments.value("transform").isObject())throw Failure("transform must be an object.");placement=arguments.value("transform").toObject();}
        if(!name&&!visible&&!opacity&&!blend&&!placement)throw Failure("Provide at least one property to change.");
        Transform transform=layer->transform;
        if(placement){
            for(auto it=placement->begin();it!=placement->end();++it){
                const auto key=it.key();
                if(key=="x")transform.x=boundedNumber(it.value(),"x");
                else if(key=="y")transform.y=boundedNumber(it.value(),"y");
                else if(key=="width")transform.width=boundedNumber(it.value(),"width");
                else if(key=="height")transform.height=boundedNumber(it.value(),"height");
                else if(key=="rotation")transform.rotation=boundedNumber(it.value(),"rotation");
                else if(key=="flip_x"||key=="flip_y"){
                    if(!it.value().isBool())throw Failure(key.toStdString()+" must be true or false.");
                    (key=="flip_x"?transform.flipX:transform.flipY)=it.value().toBool();
                }else throw Failure("Unknown transform field: "+key.toStdString());
            }
            if(!transform.valid())throw Failure("The transform is not valid. Width and height must be positive.");
        }
        try{
            edit("Edit Layer",[&](Document& document){
                auto* target=findLayer(document,id);if(!target)throw Failure("Layer was not found.");
                if(name)target->name=*name;
                if(visible)target->visible=*visible;
                if(opacity)target->opacity=*opacity;
                if(blend)target->blend=*blend;
                if(placement)target->transform=transform;
            });
        }catch(const Failure&){throw;}
        catch(const std::exception& error){throw Failure(error.what());}
        return mcpProjectSummary(project);
    }
    if(action=="duplicate_layer"){
        if(project.document->layers.size()>=maxLayers)throw Failure("The document has reached its layer limit.");
        const auto before=layerOrder(*project.document);
        select();layerCommand(3);
        if(layerOrder(*project.document)==before)throw Failure("The layer could not be duplicated.");
        return mcpProjectSummary(project);
    }
    if(action=="move_layer"){
        const auto direction=arguments.value("direction").toString();
        if(direction!="up"&&direction!="down")throw Failure("Use up or down for direction.");
        const int offset=direction=="up"?1:-1;
        if(!layers::canMoveSibling(*project.document,id,offset))throw Failure("The layer cannot move further in that direction.");
        const auto before=layerOrder(*project.document);
        select();layerCommand(offset>0?4:5);
        if(layerOrder(*project.document)==before)throw Failure("The layer could not be moved.");
        return mcpProjectSummary(project);
    }
    if(action=="delete_layer"){
        const auto plan=layers::deletionPlan(*project.document,layers::normalizeSelection(*project.document,{{id},id}));
        if(!plan.dependents.empty())throw Failure("Other layers use this layer as a clipping source. Use run_command to choose how to delete it.");
        const auto before=layerOrder(*project.document);
        select();layerCommand(6);
        if(layerOrder(*project.document)==before)throw Failure("The layer could not be deleted.");
        return mcpProjectSummary(project);
    }
    throw Failure("Unknown tool.");
}
void MainWindow::openMcpControl(){
    if(!mcpBridge_||!mcpBridge_->listening())startMcpBridge(mcp::pipeName());
    QDialog dialog(this);dialog.setWindowTitle("MCP Control");dialog.setProperty("studioChrome",true);dialog.setMinimumWidth(520);
    auto* layout=new QVBoxLayout(&dialog);
    auto* allow=new QCheckBox("Allow MCP control");
    allow->setChecked(mcp::loadAccess(QSettings())==mcp::Access::Allowed);
    layout->addWidget(allow);
    auto* status=new QLabel;status->setWordWrap(true);layout->addWidget(status);
    const auto refreshStatus=[this,allow,status]{
        const auto access=mcp::loadAccess(QSettings());
        QString text=access==mcp::Access::Allowed?"Access: allowed.":access==mcp::Access::Denied?"Access: not allowed. Requests are rejected.":"Access: not decided. Compositor asks on the first request.";
        text+=mcpBridge_&&mcpBridge_->listening()?" Listening for local MCP clients.":" Not listening: another Compositor window already holds the connection.";
        if(mcpBridge_&&mcpBridge_->lastRequestSeconds()>0)text+=" Last request: "+QDateTime::fromSecsSinceEpoch(mcpBridge_->lastRequestSeconds()).toString("HH:mm:ss")+".";
        status->setText(text);
        QSignalBlocker block(allow);allow->setChecked(access==mcp::Access::Allowed);
    };
    connect(allow,&QCheckBox::toggled,&dialog,[refreshStatus](bool checked){QSettings settings;mcp::storeAccess(settings,checked?mcp::Access::Allowed:mcp::Access::Denied);refreshStatus();});
    refreshStatus();
    auto* intro=new QLabel("Add this server to your MCP client's configuration. The client starts it and talks to it over stdio; it makes no network connection and only reaches this Compositor window under your Windows account.");
    intro->setWordWrap(true);layout->addWidget(intro);
    const auto companion=QDir::toNativeSeparators(QApplication::applicationDirPath()+"/CompositorMcp.exe");
    const QJsonObject configuration{{"mcpServers",QJsonObject{{"compositor",QJsonObject{{"command",companion}}}}}};
    const auto snippet=QString::fromUtf8(QJsonDocument(configuration).toJson(QJsonDocument::Indented));
    auto* text=new QPlainTextEdit(snippet);text->setObjectName("mcpConfiguration");text->setReadOnly(true);text->setMaximumHeight(130);layout->addWidget(text);
    auto* copy=new QPushButton("Copy configuration");copy->setProperty("pill",true);
    connect(copy,&QPushButton::clicked,&dialog,[snippet]{QApplication::clipboard()->setText(snippet);});
    layout->addWidget(copy,0,Qt::AlignLeft);
    auto* disconnect=new QLabel("To disconnect, remove the server in your MCP client. Turning off Allow MCP control also blocks new requests from clients that are still running.");
    disconnect->setWordWrap(true);layout->addWidget(disconnect);
    auto* close=new QPushButton("Close");close->setProperty("pill",true);close->setProperty("primary",true);close->setDefault(true);
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    layout->addWidget(close,0,Qt::AlignRight);
    dialog.exec();
    if(commands_)commands_->refresh();
}
}
