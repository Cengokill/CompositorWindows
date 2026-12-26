#include "ui/MainWindow.h"
#include "mcp/McpBridge.h"
#include "mcp/McpCompanion.h"
#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <iostream>
#include <map>

using namespace compositor;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
QString newUuid(){return QUuid::createUuid().toString(QUuid::WithoutBraces);}
QByteArray requestLine(const QString& action,const QJsonObject& arguments,double deadlineOffset=30,const QString& id={}){
    return QJsonDocument(QJsonObject{{"id",id.isEmpty()?newUuid():id},{"action",action},{"arguments",arguments},{"deadline",double(QDateTime::currentSecsSinceEpoch())+deadlineOffset}}).toJson(QJsonDocument::Compact);
}
QJsonObject parse(const QByteArray& reply){return QJsonDocument::fromJson(reply).object();}
struct Isolated {
    QTemporaryDir directory;
    Isolated(){
        require(directory.isValid(),"temporary folder");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("settings"));
    }
};
void allow(mcp::Access access){QSettings settings;mcp::storeAccess(settings,access);}
struct Editor {
    Isolated isolated;
    MainWindow window{true};
    Editor(){allow(mcp::Access::Allowed);window.startMcpBridge("CompositorMcpTest-"+newUuid());}
    QJsonObject call(const QString& action,QJsonObject arguments={}){return parse(window.handleMcpRequest(requestLine(action,arguments)));}
    QJsonObject ok(const QString& action,QJsonObject arguments={}){
        const auto reply=call(action,arguments);
        if(!reply.contains("result"))throw std::runtime_error(action.toStdString()+" failed: "+reply.value("error").toString().toStdString());
        return reply.value("result").toObject();
    }
    QString fail(const QString& action,QJsonObject arguments={}){
        const auto reply=call(action,arguments);require(reply.contains("error")&&!reply.contains("result"),"request should fail");
        return reply.value("error").toString();
    }
    QString create(int width=64,int height=48){return ok("new_project",{{"width",width},{"height",height}}).value("project_id").toString();}
    QJsonObject project(const QString& id){return ok("get_project",{{"project_id",id}});}
    QString currentId(){for(const auto& item:ok("list_projects").value("projects").toArray())if(item.toObject().value("active").toBool())return item.toObject().value("project_id").toString();return {};}
};

void frame_rejections(){
    mcp::Request request;QString error;const auto now=QDateTime::currentSecsSinceEpoch();
    require(!mcp::parseRequest(QByteArray(mcp::maxMessageBytes+1,'x'),now,request,error)&&error.contains("too large"),"oversized request");
    require(!mcp::parseRequest("not json",now,request,error),"malformed request");
    require(!mcp::parseRequest("[1]",now,request,error),"array request");
    require(!mcp::parseRequest(requestLine("undo",{},-5),now,request,error)&&error.contains("expired"),"expired request");
    require(!mcp::parseRequest(requestLine("undo",{},mcp::maxDeadlineSeconds+60),now,request,error),"distant deadline");
    require(!mcp::parseRequest(requestLine("undo",{},30,"not-a-uuid"),now,request,error),"identifier must be a UUID");
    QJsonObject missing{{"id",newUuid()},{"action","undo"},{"deadline",double(now+10)}};
    require(!mcp::parseRequest(QJsonDocument(missing).toJson(),now,request,error),"arguments are required");
    require(mcp::parseRequest(requestLine("undo",{{"project_id","x"}}),now,request,error)&&request.action=="undo"&&request.arguments.contains("project_id"),"valid request");
}
void duplicate_ids(){
    Editor editor;const auto id=newUuid();
    require(parse(editor.window.handleMcpRequest(requestLine("list_projects",{},30,id))).contains("result"),"first use");
    require(parse(editor.window.handleMcpRequest(requestLine("list_projects",{},30,id))).value("error").toString().contains("already used"),"duplicate id");
}
void bridge_authorization(){
    Isolated isolated;
    int asked=0;std::vector<QString> order;
    mcp::Access answer=mcp::Access::Allowed;
    mcp::Bridge::Host host;
    host.askConsent=[&]{++asked;return answer;};
    host.perform=[&](const QString& action,const QJsonObject&){order.push_back(action);return QJsonObject{{"done",action}};};
    mcp::Bridge bridge(host);
    require(!parse(bridge.handle("garbage")).contains("result"),"malformed request fails");
    require(parse(bridge.handle(requestLine("first",{}))).contains("result")&&asked==1,"first use asks and allows");
    require(parse(bridge.handle(requestLine("second",{}))).contains("result")&&asked==1,"decision is remembered");
    require(order==std::vector<QString>({"first","second"}),"requests run in order");
    allow(mcp::Access::Denied);
    require(parse(bridge.handle(requestLine("third",{}))).value("error").toString().contains("off")&&order.size()==2,"revocation rejects later requests");
    allow(mcp::Access::Undecided);answer=mcp::Access::Denied;
    require(parse(bridge.handle(requestLine("fourth",{}))).contains("error")&&mcp::loadAccess(QSettings())==mcp::Access::Denied&&order.size()==2,"denial is stored and rejects");
    require(parse(bridge.handle(requestLine("fifth",{}))).contains("error")&&asked==2,"a denial is not asked again");
    allow(mcp::Access::Undecided);answer=mcp::Access::Undecided;
    require(parse(bridge.handle(requestLine("sixth",{}))).contains("error")&&mcp::loadAccess(QSettings())==mcp::Access::Undecided,"an unanswerable consent changes nothing");
}
void bridge_serializes(){
    Isolated isolated;allow(mcp::Access::Allowed);
    mcp::Bridge* self=nullptr;QString nested;
    mcp::Bridge::Host host;
    host.perform=[&](const QString&,const QJsonObject&){nested=parse(self->handle(requestLine("inner",{}))).value("error").toString();return QJsonObject{};};
    mcp::Bridge bridge(host);self=&bridge;
    require(parse(bridge.handle(requestLine("outer",{}))).contains("result"),"outer request");
    require(nested.contains("another request"),"a request during another is refused");
    require(!bridge.busy(),"busy flag is released");
}
void bridge_deadline(){
    Isolated isolated;allow(mcp::Access::Undecided);
    qint64 clock=QDateTime::currentSecsSinceEpoch();bool performed=false;
    mcp::Bridge::Host host;host.now=[&]{return clock;};
    host.askConsent=[&]{clock+=120;return mcp::Access::Allowed;};
    host.perform=[&](const QString&,const QJsonObject&){performed=true;return QJsonObject{};};
    mcp::Bridge bridge(host);
    require(parse(bridge.handle(requestLine("late",{},30))).value("error").toString().contains("expired")&&!performed,"a request that expires while waiting is not performed");
    require(parse(bridge.handle(requestLine("fresh",{},250))).contains("result")&&performed,"a fresh request is performed");
}
void path_validation(){
    QTemporaryDir directory;require(directory.isValid(),"temp");
    const auto base=directory.path();
    require(!mcp::validateNewOutputPath("relative.png",".png").isEmpty(),"relative path");
    require(!mcp::validateNewOutputPath("\\\\server\\share\\a.png",".png").isEmpty(),"network path");
    require(!mcp::validateNewOutputPath(base+"/../escape.png",".png").isEmpty(),"parent segment");
    require(!mcp::validateNewOutputPath(base+"/missing/a.png",".png").isEmpty(),"missing folder");
    require(!mcp::validateNewOutputPath(base+"/a.jpg",".png").isEmpty(),"wrong extension");
    QFile existing(base+"/exists.png");require(existing.open(QIODevice::WriteOnly),"fixture");existing.close();
    require(!mcp::validateNewOutputPath(base+"/exists.png",".png").isEmpty(),"existing file");
    require(mcp::validateNewOutputPath(base+"/new.png",".png").isEmpty(),"new file");
    require(!mcp::validateNewOutputPath(base+"/exists.png:hidden.png",".png").isEmpty(),"alternate data stream");
    require(!mcp::validateNewOutputPath(base+"/NUL.png",".png").isEmpty(),"reserved device name");
    require(!mcp::validateNewOutputPath(base+"/com1/a.png",".png").isEmpty(),"reserved folder name");
    require(!mcp::validateNewOutputPath("Z:/a.png",".png").isEmpty(),"drive that is not a local fixed or removable drive");
    QDir().mkdir(base+"/real");
    QProcess link;link.start("cmd.exe",{"/c","mklink","/J",QDir::toNativeSeparators(base+"/junction"),QDir::toNativeSeparators(base+"/real")});
    require(link.waitForFinished(10000)&&link.exitCode()==0,"junction fixture");
    require(!mcp::validateNewOutputPath(base+"/junction/a.png",".png").isEmpty(),"junction parent");
    require(!mcp::validateExistingProjectPath(base+"/nothing.comp").isEmpty(),"missing project");
    QDir().mkdir(base+"/p.comp");
    require(mcp::validateExistingProjectPath(base+"/p.comp").isEmpty(),"existing project folder");
}
void companion_protocol(){
    std::vector<QString> forwarded;
    const mcp::Forward forward=[&](const QString& action,const QJsonObject& arguments){
        forwarded.push_back(action);
        if(action=="preview")return QJsonObject{{"result",QJsonObject{{"image_png_base64","AAAA"},{"width",1}}}};
        if(action=="undo")return QJsonObject{{"error","Nothing to undo."}};
        return QJsonObject{{"result",QJsonObject{{"echo",arguments}}}};
    };
    const auto answer=[&](const QByteArray& line){return parse(*mcp::answerMessage(line,forward));};
    const auto initialized=answer(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26"}})");
    require(initialized.value("result").toObject().value("protocolVersion").toString()=="2025-03-26","negotiated version");
    require(answer(R"({"jsonrpc":"2.0","id":2,"method":"initialize","params":{"protocolVersion":"1999"}})").value("result").toObject().value("protocolVersion").toString()=="2025-11-25","unknown version falls back");
    require(!mcp::answerMessage(R"({"jsonrpc":"2.0","method":"notifications/initialized"})",forward).has_value(),"notification has no reply");
    require(answer(R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})").value("result").toObject().value("tools").toArray().size()>=18,"tool list");
    require(answer(R"({"jsonrpc":"2.0","id":4,"method":"nope"})").value("error").toObject().value("code").toInt()==-32601,"unknown method");
    require(answer("{broken").value("error").toObject().value("code").toInt()==-32700,"parse error");
    require(answer(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"missing"}})").contains("error")&&forwarded.empty(),"unknown tool is not forwarded");
    const auto preview=answer(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"preview","arguments":{}}})").value("result").toObject();
    require(preview.value("content").toArray().at(0).toObject().value("type").toString()=="image"&&!preview.value("isError").toBool(),"image content");
    const auto failed=answer(R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"undo","arguments":{}}})").value("result").toObject();
    require(failed.value("isError").toBool()&&forwarded.size()==2,"tool errors are reported as errors");
    require(!mcp::answerMessage(QByteArray(mcp::maxMessageBytes+1,' '),forward)->isEmpty(),"oversized message answered with an error");
}
void companion_process(){
    QProcess process;process.start(QCoreApplication::applicationDirPath()+"/CompositorMcp.exe");
    require(process.waitForStarted(10000),"companion starts");
    process.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\"}}\n{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\n");
    QByteArray output;
    for(int i=0;i<100&&output.count('\n')<2;++i){process.waitForReadyRead(100);output+=process.readAll();}
    process.closeWriteChannel();require(process.waitForFinished(10000),"companion exits at end of input");
    output+=process.readAll();
    const auto lines=output.split('\n');
    require(lines.size()>=2&&parse(lines[0]).value("result").toObject().contains("capabilities")&&parse(lines[1]).value("result").toObject().contains("tools"),"companion answers over stdio");
}
void socket_round_trip(){
    Isolated isolated;allow(mcp::Access::Allowed);
    MainWindow window(true);const auto name="CompositorMcpTest-"+newUuid();
    require(window.startMcpBridge(name),"bridge listens");
    QLocalSocket socket;socket.connectToServer(name);require(socket.waitForConnected(5000),"client connects");
    socket.write(requestLine("list_projects",{})+"\n");
    QByteArray reply;
    for(int i=0;i<100&&!reply.contains('\n');++i){QTest::qWait(50);reply+=socket.readAll();}
    require(parse(reply).value("result").toObject().contains("projects"),"reply over the local socket");
    QLocalSocket big;big.connectToServer(name);require(big.waitForConnected(5000),"second client");
    big.write(QByteArray(mcp::maxMessageBytes+10,'x'));
    QByteArray rejected;
    for(int i=0;i<100&&!rejected.contains('\n');++i){QTest::qWait(50);rejected+=big.readAll();}
    require(parse(rejected).value("error").toString().contains("too large"),"oversized frame is refused");
}
void idle_connection(){
    Isolated isolated;allow(mcp::Access::Allowed);
    MainWindow window(true);const auto name="CompositorMcpTest-"+newUuid();
    require(window.startMcpBridge(name),"bridge listens");
    QLocalSocket silent;silent.connectToServer(name);require(silent.waitForConnected(5000),"client connects");
    silent.write("{\"id\":");
    for(int i=0;i<200&&silent.state()==QLocalSocket::ConnectedState;++i)QTest::qWait(50);
    require(silent.state()!=QLocalSocket::ConnectedState,"a connection that never completes a line is closed");
    QLocalSocket next;next.connectToServer(name);require(next.waitForConnected(5000),"the bridge still accepts clients");
    next.write(requestLine("list_projects",{})+"\n");
    QByteArray reply;
    for(int i=0;i<100&&!reply.contains('\n');++i){QTest::qWait(50);reply+=next.readAll();}
    require(parse(reply).value("result").toObject().contains("projects"),"later clients are served");
}
void edit_undo_redo(){
    Editor editor;const auto id=editor.create();
    auto summary=editor.project(id);
    require(summary.value("width").toInt()==64&&summary.value("layers").toArray().size()==1&&!summary.value("can_undo").toBool(),"new project");
    const auto before=editor.project(id);
    editor.ok("add_layer",{{"project_id",id}});
    summary=editor.project(id);require(summary.value("layers").toArray().size()==2,"layer added");
    const auto layer=summary.value("active_layer_id").toString();
    editor.ok("edit_layer",{{"project_id",id},{"layer_id",layer},{"name","Sky"},{"opacity",0.5},{"blend_mode","multiply"},{"visible",false},{"transform",QJsonObject{{"x",3},{"y",4},{"width",20},{"height",10},{"rotation",15}}}});
    const auto edited=editor.project(id);
    const auto top=edited.value("layers").toArray().last().toObject();
    require(top.value("name").toString()=="Sky"&&top.value("opacity").toDouble()==0.5&&top.value("blend_mode").toString()=="Multiply"&&!top.value("visible").toBool(),"properties applied");
    require(top.value("transform").toObject().value("width").toDouble()==20&&top.value("transform").toObject().value("rotation").toDouble()==15,"transform applied");
    editor.ok("undo",{{"project_id",id}});
    const auto undone=editor.project(id).value("layers").toArray().last().toObject();
    require(undone.value("name").toString()!="Sky"&&undone.value("opacity").toDouble()==1,"one undo step reverts the whole edit");
    editor.ok("redo",{{"project_id",id}});
    require(editor.project(id).value("layers").toArray().last().toObject()==top,"redo reapplies the edit");
    editor.ok("undo",{{"project_id",id}});editor.ok("undo",{{"project_id",id}});
    require(editor.project(id).value("layers")==before.value("layers"),"undoing every step restores the original layers");
    require(editor.fail("undo",{{"project_id",id}}).contains("Nothing to undo"),"history end");
}
void edit_rejections(){
    Editor editor;const auto id=editor.create();
    editor.ok("add_layer",{{"project_id",id}});
    const auto summary=editor.project(id);const auto layer=summary.value("active_layer_id").toString();
    const auto before=summary.value("layers");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",layer}}).isEmpty(),"no property");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",layer},{"opacity",2}}).isEmpty(),"opacity range");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",layer},{"blend_mode","nonsense"}}).isEmpty(),"blend name");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",layer},{"transform",QJsonObject{{"width",-4}}}}).isEmpty(),"transform validity");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",layer},{"transform",QJsonObject{{"x",1e300}}}}).isEmpty(),"transform magnitude");
    require(editor.fail("new_project",{{"width",30000},{"height",30000}}).contains("100 megapixels"),"canvas above the pixel budget");
    require(!editor.fail("edit_layer",{{"project_id",id},{"layer_id",newUuid()},{"name","x"}}).isEmpty(),"unknown layer");
    require(editor.project(id).value("layers")==before,"rejected edits change nothing");
}
void stale_project(){
    Editor editor;const auto first=editor.create();const auto second=editor.create();
    require(first!=second&&editor.currentId()==second,"second tab is active");
    const auto before=editor.project(second);
    require(editor.fail("add_layer",{{"project_id",first}}).contains("active tab changed"),"stale id on edit");
    require(editor.fail("get_project",{{"project_id",first}}).contains("active tab changed"),"stale id on read");
    require(editor.project(second)==before,"the wrong document is not changed");
    editor.ok("select_project",{{"project_id",first}});
    require(editor.currentId()==first,"select_project switches the tab");
    require(editor.fail("select_project",{{"project_id",newUuid()}}).contains("not found"),"unknown tab");
}
void busy_editor(){
    Editor editor;editor.create();
    Document document;document.id=newId();document.width=32;document.height=32;
    Layer layer;layer.id=newId();layer.name="Base";layer.transform={0,0,32,32};layer.raster=Raster::filled(32,32,{10,20,30,255});document.layers={layer};
    auto& project=editor.window.addProject(document,"Busy",false);
    const auto id=project.mcpId;const auto before=editor.project(id);
    for(const bool importing:{false,true}){
        project.projectBusy=!importing;project.importing=importing;
        require(editor.fail("add_layer",{{"project_id",id}}).contains("busy"),"edit while busy");
        require(editor.fail("undo",{{"project_id",id}}).contains("busy")||editor.fail("undo",{{"project_id",id}}).contains("Nothing"),"history while busy");
        require(editor.fail("new_project",{{"width",8},{"height",8}}).contains("busy")||importing,"new project while busy");
        require(editor.project(id)==before,"busy editor is unchanged");
    }
    project.projectBusy=false;project.importing=false;
    editor.ok("add_layer",{{"project_id",id}});
    require(editor.project(id).value("layers").toArray().size()==2,"editing resumes");
}
void project_files(){
    Editor editor;const auto id=editor.create();
    QTemporaryDir output;require(output.isValid(),"temp");
    editor.ok("add_layer",{{"project_id",id}});
    const auto layer=editor.project(id).value("active_layer_id").toString();
    editor.ok("edit_layer",{{"project_id",id},{"layer_id",layer},{"name","Kept"}});
    const auto copy=output.filePath("copy.comp"),png=output.filePath("flat.png");
    editor.ok("save_project_copy",{{"project_id",id},{"path",copy}});
    require(QFileInfo(copy).isDir(),"project copy written");
    require(editor.fail("save_project_copy",{{"project_id",id},{"path",copy}}).contains("exists"),"copy refuses to replace");
    editor.ok("export_png",{{"project_id",id},{"path",png}});
    QImage image(png);require(!image.isNull()&&image.width()==64&&image.height()==48,"exported pixels have the canvas size");
    require(editor.fail("export_png",{{"project_id",id},{"path",png}}).contains("exists"),"export refuses to replace");
    require(!editor.fail("export_png",{{"project_id",id},{"path","relative.png"}}).isEmpty(),"relative export path");
    require(editor.fail("save_project",{{"project_id",id}}).contains("no file yet"),"untitled project cannot be saved in place");
    const auto opened=editor.ok("open_project",{{"path",copy}});
    require(opened.value("project_id").toString()!=id,"the copy opens in its own tab");
    const auto layers=opened.value("layers").toArray();
    require(layers.size()==2&&layers.last().toObject().value("name").toString()=="Kept","saved edit survives reopen");
    editor.ok("edit_layer",{{"project_id",opened.value("project_id").toString()},{"layer_id",layers.last().toObject().value("id").toString()},{"name","Saved again"}});
    editor.ok("save_project",{{"project_id",opened.value("project_id").toString()}});
    require(!editor.project(opened.value("project_id").toString()).value("modified").toBool(),"saved project is clean");
    require(!editor.fail("open_project",{{"path",output.filePath("missing.comp")}}).isEmpty(),"missing project");
}
void preview_png(){
    Editor editor;const auto id=editor.create(2000,1000);
    const auto result=editor.ok("preview",{{"project_id",id}});
    const auto bytes=QByteArray::fromBase64(result.value("image_png_base64").toString().toLatin1());
    QImage image;require(image.loadFromData(bytes,"PNG"),"preview decodes");
    require(image.width()==960&&image.height()==480,"preview is bounded to 960 pixels");
}
void layer_commands(){
    Editor editor;const auto id=editor.create();
    editor.ok("add_layer",{{"project_id",id}});editor.ok("add_layer",{{"project_id",id},{"kind","group"}});
    auto layers=editor.project(id).value("layers").toArray();
    require(layers.size()==3,"layer and group added");
    const auto first=layers.at(0).toObject().value("id").toString();
    editor.ok("duplicate_layer",{{"project_id",id},{"layer_id",first}});
    require(editor.project(id).value("layers").toArray().size()==4,"duplicate");
    editor.ok("select_layer",{{"project_id",id},{"layer_id",first}});
    require(editor.project(id).value("active_layer_id").toString()==first,"selection");
    require(!editor.fail("move_layer",{{"project_id",id},{"layer_id",first},{"direction","sideways"}}).isEmpty(),"direction check");
    editor.ok("delete_layer",{{"project_id",id},{"layer_id",first}});
    require(editor.project(id).value("layers").toArray().size()==3,"delete");
    editor.ok("undo",{{"project_id",id}});
    require(editor.project(id).value("layers").toArray().size()==4,"undo restores the deleted layer");
}
void commands(){
    Editor editor;const auto id=editor.create();
    const auto list=editor.ok("list_commands",{{"project_id",id}}).value("commands").toArray();
    require(list.size()>50,"command inventory");
    require(!editor.fail("run_command",{{"project_id",id},{"command_id","no.such.command"}}).isEmpty(),"unknown command");
    require(editor.ok("run_command",{{"project_id",id},{"command_id","layer.new"}}).value("started").toBool(),"known command starts");
    for(int i=0;i<50&&editor.project(id).value("layers").toArray().size()<2;++i)QTest::qWait(20);
    require(editor.project(id).value("layers").toArray().size()==2,"the native command ran in the editor");
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);app.setOrganizationName("Compositor Windows Test");app.setApplicationName("CompositorMcpTests");
    std::cout<<std::unitbuf;
    const std::map<std::string,void(*)()> cases{{"frame_rejections",frame_rejections},{"duplicate_ids",duplicate_ids},{"bridge_authorization",bridge_authorization},{"bridge_serializes",bridge_serializes},{"bridge_deadline",bridge_deadline},
        {"path_validation",path_validation},{"companion_protocol",companion_protocol},{"companion_process",companion_process},{"socket_round_trip",socket_round_trip},{"idle_connection",idle_connection},{"edit_undo_redo",edit_undo_redo},
        {"edit_rejections",edit_rejections},{"stale_project",stale_project},{"busy_editor",busy_editor},{"project_files",project_files},{"preview_png",preview_png},{"layer_commands",layer_commands},{"commands",commands}};
    try{require(argc==2&&cases.contains(argv[1]),"provide named case");std::cout<<"START "<<argv[1]<<'\n';cases.at(argv[1])();std::cout<<"PASS "<<argv[1]<<'\n';return 0;}
    catch(const std::exception& e){std::cerr<<"FAIL "<<(argc>1?argv[1]:"")<<": "<<e.what()<<'\n';return 1;}
}
