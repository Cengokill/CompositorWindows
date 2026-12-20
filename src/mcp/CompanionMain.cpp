#include "McpCompanion.h"
#include "McpProtocol.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QUuid>
#include <cstdio>
#include <iostream>
#include <string>

namespace {
constexpr int requestSeconds=60;
QJsonObject forward(const QString& action,const QJsonObject& arguments){
    using namespace compositor::mcp;
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto now=QDateTime::currentSecsSinceEpoch();
    const QByteArray request=QJsonDocument(QJsonObject{{"id",id},{"action",action},{"arguments",arguments},{"deadline",double(now+requestSeconds)}}).toJson(QJsonDocument::Compact)+'\n';
    if(request.size()>maxMessageBytes)return {{"error","The request is too large."}};
    QLocalSocket socket;
    socket.connectToServer(pipeName());
    if(!socket.waitForConnected(2000))return {{"error","Compositor is not running, or its window is not accepting local connections. Start Compositor and try again."}};
    socket.write(request);
    if(!socket.waitForBytesWritten(5000))return {{"error","The request could not be sent to Compositor."}};
    QByteArray reply;
    const auto limit=now+requestSeconds+5;
    while(!reply.contains('\n')){
        if(QDateTime::currentSecsSinceEpoch()>limit||reply.size()>64*1024*1024)return {{"error","Compositor did not answer in time. Inspect the project before retrying."}};
        if(!socket.waitForReadyRead(1000)&&socket.state()!=QLocalSocket::ConnectedState&&socket.bytesAvailable()==0)break;
        reply+=socket.readAll();
    }
    const auto document=QJsonDocument::fromJson(reply.left(reply.indexOf('\n')));
    if(!document.isObject()||document.object().value("id").toString()!=id)return {{"error","Compositor sent an unexpected answer."}};
    return document.object();
}
}

int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    std::string line;
    while(std::getline(std::cin,line)){
        if(line.empty())continue;
        const auto answer=compositor::mcp::answerMessage(QByteArray::fromStdString(line),forward);
        if(!answer)continue;
        std::fwrite(answer->constData(),1,size_t(answer->size()),stdout);
        std::fputc('\n',stdout);
        std::fflush(stdout);
    }
    return 0;
}
