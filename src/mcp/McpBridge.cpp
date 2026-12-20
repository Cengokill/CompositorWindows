#include "McpBridge.h"
#include <QDateTime>
#include <QLocalSocket>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTimer>

namespace compositor::mcp {
Bridge::Bridge(Host host,QObject* parent):QObject(parent),host_(std::move(host)),server_(this){
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_,&QLocalServer::newConnection,this,&Bridge::accept);
}
bool Bridge::listen(const QString& name){
    QLocalServer::removeServer(name);
    return server_.listen(name);
}
void Bridge::accept(){
    while(auto* socket=server_.nextPendingConnection()){
        auto buffer=std::make_shared<QByteArray>();
        connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
        auto* idle=new QTimer(socket);
        idle->setSingleShot(true);
        connect(idle,&QTimer::timeout,socket,&QLocalSocket::disconnectFromServer);
        idle->start(idleConnectionMilliseconds);
        connect(socket,&QLocalSocket::readyRead,this,[this,socket,buffer,idle]{
            *buffer+=socket->readAll();
            const auto end=buffer->indexOf('\n');
            if(end<0&&buffer->size()<=maxMessageBytes)return;
            idle->stop();
            const QByteArray line=end<0?*buffer:buffer->left(end);
            buffer->clear();
            QPointer<QLocalSocket> guard(socket);
            const auto reply=handle(line);
            if(!guard)return;
            guard->write(reply);
            guard->flush();
            guard->disconnectFromServer();
        });
    }
}
QByteArray Bridge::handle(const QByteArray& line){
    const auto now=host_.now?host_.now():QDateTime::currentSecsSinceEpoch();
    Request request;QString error;
    if(!parseRequest(line,now,request,error))return failureReply(request.id,error);
    if(!guard_.admit(request.id))return failureReply(request.id,"This request ID was already used.");
    if(handling_)return failureReply(request.id,"Compositor is handling another request. Try again when it finishes.");
    handling_=true;lastRequest_=now;
    const auto release=qScopeGuard([this]{handling_=false;});
    try{
        QSettings settings;
        auto access=loadAccess(settings);
        if(access==Access::Undecided&&host_.askConsent){
            access=host_.askConsent();
            if(access!=Access::Undecided){QSettings store;storeAccess(store,access);}
        }
        if(access==Access::Undecided)return failureReply(request.id,"Close the current dialog and try the MCP request again.");
        if(access!=Access::Allowed)return failureReply(request.id,"MCP control is off. Enable Allow MCP control in Compositor under Help > MCP Control.");
        const auto after=host_.now?host_.now():QDateTime::currentSecsSinceEpoch();
        if(after>request.deadline)return failureReply(request.id,"The MCP request expired. Send it again.");
        return successReply(request.id,host_.perform(request.action,request.arguments));
    }catch(const std::exception& failure){
        return failureReply(request.id,QString::fromUtf8(failure.what()));
    }
}
}
