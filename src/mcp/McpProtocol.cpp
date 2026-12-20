#include "McpProtocol.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QUuid>
#include <Windows.h>

namespace compositor::mcp {
namespace {
bool isUuid(const QString& text){return !QUuid::fromString(text).isNull()&&text.size()==36;}
bool hasReparsePoint(const QString& path){
    const auto attributes=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
}
QString validateLocalAbsolute(const QString& path){
    if(path.isEmpty()||path.size()>1024||path.contains(QChar(0)))return "The path is empty, too long or invalid.";
    const auto native=QDir::toNativeSeparators(path);
    if(native.startsWith("\\\\"))return "Network, device and extended-length paths are not accepted.";
    if(!QDir::isAbsolutePath(path)||native.size()<3||native[1]!=QChar(':'))return "Use an absolute path on a local drive.";
    if(path.contains(QRegularExpression("(^|[\\\\/])\\.\\.([\\\\/]|$)")))return "The path must not contain relative segments.";
    if(native.indexOf(QChar(':'),2)>=0)return "Alternate data streams are not accepted.";
    static const QRegularExpression reserved("(^|\\\\)(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(\\.[^\\\\]*)?(\\\\|$)",QRegularExpression::CaseInsensitiveOption);
    if(native.mid(3).contains(reserved))return "Reserved Windows device names are not accepted.";
    const auto root=native.left(3);
    const auto driveType=GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16()));
    if(driveType!=DRIVE_FIXED&&driveType!=DRIVE_REMOVABLE)return "Only fixed and removable local drives are accepted.";
    return {};
}
QJsonObject schema(const QJsonObject& properties,const QStringList& required){
    QJsonArray names;for(const auto& name:required)names.append(name);
    return {{"type","object"},{"properties",properties},{"required",names},{"additionalProperties",false}};
}
QJsonObject text(){return {{"type","string"},{"minLength",1}};}
QJsonObject number(){return {{"type","number"}};}
QJsonObject identifier(){return {{"type","string"},{"format","uuid"}};}
QJsonObject tool(const QString& name,const QString& description,QJsonObject properties,QStringList required,bool project,bool readOnly){
    if(project){properties.insert("project_id",identifier());required.prepend("project_id");}
    return {{"name",name},{"description",description},{"inputSchema",schema(properties,required)},
        {"annotations",QJsonObject{{"readOnlyHint",readOnly},{"openWorldHint",false}}}};
}
}

bool parseRequest(const QByteArray& line,qint64 nowSeconds,Request& request,QString& error){
    if(line.size()>maxMessageBytes){error="The request is too large.";return false;}
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(line,&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject()){error="The request is not a JSON object.";return false;}
    const auto object=document.object();
    const auto id=object.value("id"),action=object.value("action"),arguments=object.value("arguments"),deadline=object.value("deadline");
    if(!id.isString()||!isUuid(id.toString())){error="The request needs a UUID id.";return false;}
    request.id=id.toString();
    if(!action.isString()||action.toString().isEmpty()||action.toString().size()>64){error="The request needs an action.";return false;}
    if(!arguments.isObject()){error="The request needs an arguments object.";return false;}
    if(!deadline.isDouble()){error="The request needs a deadline.";return false;}
    const auto limit=qint64(deadline.toDouble());
    if(limit<nowSeconds){error="The request has expired. Send it again.";return false;}
    if(limit>nowSeconds+maxDeadlineSeconds){error="The deadline is too far away.";return false;}
    request.action=action.toString();request.arguments=arguments.toObject();request.deadline=limit;
    return true;
}
QByteArray successReply(const QString& id,const QJsonObject& result){
    return QJsonDocument(QJsonObject{{"id",id},{"result",result}}).toJson(QJsonDocument::Compact)+'\n';
}
QByteArray failureReply(const QString& id,const QString& message){
    return QJsonDocument(QJsonObject{{"id",id},{"error",message}}).toJson(QJsonDocument::Compact)+'\n';
}
bool DuplicateGuard::admit(const QString& id){
    if(seen_.contains(id))return false;
    seen_.insert(id);order_.push_back(id);
    while(order_.size()>rememberedRequests){seen_.erase(order_.front());order_.pop_front();}
    return true;
}
Access loadAccess(const QSettings& settings){
    const auto value=settings.value(accessKey).toString();
    if(value=="allowed")return Access::Allowed;
    if(value=="denied")return Access::Denied;
    return Access::Undecided;
}
void storeAccess(QSettings& settings,Access access){
    if(access==Access::Undecided)settings.remove(accessKey);
    else settings.setValue(accessKey,access==Access::Allowed?"allowed":"denied");
}
QString pipeName(){
    auto user=qEnvironmentVariable("USERNAME");
    user.replace(QRegularExpression("[^A-Za-z0-9_.-]"),"_");
    return "CompositorMcp-"+user;
}
QString validateNewOutputPath(const QString& path,const QString& extension){
    if(auto problem=validateLocalAbsolute(path);!problem.isEmpty())return problem;
    if(!path.endsWith(extension,Qt::CaseInsensitive))return "The path must end in "+extension+".";
    const QFileInfo info(path);
    if(info.exists()||info.isSymLink()||GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()))!=INVALID_FILE_ATTRIBUTES)
        return "The destination already exists. Choose a new path.";
    const auto parent=info.absoluteDir();
    if(!parent.exists())return "The destination folder does not exist.";
    for(auto folder=parent;;){
        if(hasReparsePoint(folder.absolutePath()))return "The destination folder is behind a link or junction.";
        if(!folder.cdUp())break;
    }
    return {};
}
QString validateExistingProjectPath(const QString& path){
    if(auto problem=validateLocalAbsolute(path);!problem.isEmpty())return problem;
    if(!path.endsWith(".comp",Qt::CaseInsensitive))return "The path must end in .comp.";
    if(!QFileInfo(path).isDir())return "The project folder does not exist.";
    if(hasReparsePoint(path))return "The project folder is a link or junction.";
    return {};
}

QJsonArray toolDefinitions(){
    const QJsonObject dimension{{"type","integer"},{"minimum",1},{"maximum",30000}};
    const QJsonObject transform{{"type","object"},{"properties",QJsonObject{{"x",number()},{"y",number()},{"width",number()},{"height",number()},{"rotation",number()},{"flip_x",QJsonObject{{"type","boolean"}}},{"flip_y",QJsonObject{{"type","boolean"}}}}},{"additionalProperties",false}};
    const QJsonObject layer{{"layer_id",identifier()}};
    QJsonArray tools;
    tools.append(tool("list_projects","List the open Compositor tabs and identify the active one.",{},{},false,true));
    tools.append(tool("new_project","Create a blank canvas in a new tab, up to 30000 pixels per side and 100 megapixels. Returns its project ID and layer IDs.",{{"width",dimension},{"height",dimension}},{"width","height"},false,false));
    tools.append(tool("open_project","Open a local .comp project folder in its own tab.",{{"path",text()}},{"path"},false,false));
    tools.append(tool("select_project","Switch to an existing tab from list_projects.",{{"project_id",identifier()}},{"project_id"},false,false));
    tools.append(tool("get_project","Inspect the active project. Layer order is bottom to top.",{},{},true,true));
    tools.append(tool("list_commands","List the editor commands and whether each is enabled.",{},{},true,true));
    tools.append(tool("run_command","Run an enabled editor command by ID from list_commands. A command that opens a dialog leaves it in the app.",{{"command_id",text()}},{"command_id"},true,false));
    tools.append(tool("preview","Render a flattened PNG preview of the active project, up to 960 pixels on its longer side.",{},{},true,true));
    tools.append(tool("save_project","Save an already named project to its current .comp folder.",{},{},true,false));
    tools.append(tool("save_project_copy","Write a .comp copy to a new local path. The open tab stays attached to its current file.",{{"path",text()}},{"path"},true,false));
    tools.append(tool("export_png","Export the full canvas as a flattened PNG to a new local path.",{{"path",text()}},{"path"},true,false));
    tools.append(tool("add_layer","Add a blank pixel layer or a group above the selection.",{{"kind",QJsonObject{{"enum",QJsonArray{"pixel","group"}}}}},{},true,false));
    tools.append(tool("select_layer","Select a layer by ID.",layer,{"layer_id"},true,false));
    tools.append(tool("edit_layer","Edit a layer's name, visibility, opacity, blend mode and placement in one undo step. Coordinates are canvas pixels with a top-left origin; rotation is clockwise degrees.",
        {{"layer_id",identifier()},{"name",text()},{"visible",QJsonObject{{"type","boolean"}}},{"opacity",QJsonObject{{"type","number"},{"minimum",0},{"maximum",1}}},{"blend_mode",text()},{"transform",transform}},{"layer_id"},true,false));
    tools.append(tool("duplicate_layer","Duplicate a layer with the editor's native rules.",layer,{"layer_id"},true,false));
    tools.append(tool("move_layer","Move a layer one position up or down among its siblings.",{{"layer_id",identifier()},{"direction",QJsonObject{{"enum",QJsonArray{"up","down"}}}}},{"layer_id","direction"},true,false));
    tools.append(tool("delete_layer","Delete a layer as an undoable edit.",layer,{"layer_id"},true,false));
    tools.append(tool("undo","Undo the last edit in the active project.",{},{},true,false));
    tools.append(tool("redo","Redo the last undone edit in the active project.",{},{},true,false));
    return tools;
}
}
