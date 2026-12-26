#include "McpCompanion.h"
#include "McpProtocol.h"
#include <QJsonArray>
#include <QJsonDocument>

namespace compositor::mcp {
namespace {
constexpr const char* supported[]={"2025-11-25","2025-06-18","2025-03-26","2024-11-05"};
QByteArray encode(const QJsonObject& object){return QJsonDocument(object).toJson(QJsonDocument::Compact);}
QByteArray failure(const QJsonValue& id,int code,const QString& message){
    return encode({{"jsonrpc","2.0"},{"id",id},{"error",QJsonObject{{"code",code},{"message",message}}}});
}
QByteArray success(const QJsonValue& id,const QJsonObject& result){return encode({{"jsonrpc","2.0"},{"id",id},{"result",result}});}
QJsonObject toolText(const QString& text,bool error){
    return {{"content",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}},{"isError",error}};
}
}

std::optional<QByteArray> answerMessage(const QByteArray& line,const Forward& forward){
    if(line.size()>maxMessageBytes)return failure(QJsonValue::Null,-32600,"The message is too large.");
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(line,&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return failure(QJsonValue::Null,-32700,"Parse error.");
    const auto message=document.object();
    const auto method=message.value("method").toString();
    if(!message.contains("id"))return std::nullopt;
    const auto id=message.value("id");
    if(method=="initialize"){
        const auto wanted=message.value("params").toObject().value("protocolVersion").toString();
        QString chosen=supported[0];
        for(const auto* version:supported)if(wanted==version)chosen=version;
        return success(id,{{"protocolVersion",chosen},{"capabilities",QJsonObject{{"tools",QJsonObject{}}}},
            {"serverInfo",QJsonObject{{"name","compositor-windows"},{"version","1"}}}});
    }
    if(method=="ping")return success(id,{});
    if(method=="tools/list")return success(id,{{"tools",toolDefinitions()}});
    if(method=="tools/call"){
        const auto params=message.value("params").toObject();
        const auto name=params.value("name").toString();
        bool known=false;
        for(const auto& tool:toolDefinitions())if(tool.toObject().value("name").toString()==name)known=true;
        if(!known)return failure(id,-32602,"Unknown tool.");
        if(params.contains("arguments")&&!params.value("arguments").isObject())return failure(id,-32602,"The arguments must be an object.");
        const auto reply=forward(name,params.value("arguments").toObject());
        if(reply.contains("error"))return success(id,toolText(reply.value("error").toString(),true));
        auto result=reply.value("result").toObject();
        QJsonArray content;
        if(result.contains("image_png_base64")){
            content.append(QJsonObject{{"type","image"},{"data",result.value("image_png_base64")},{"mimeType","image/png"}});
            result.remove("image_png_base64");
        }
        content.append(QJsonObject{{"type","text"},{"text",QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))}});
        return success(id,{{"content",content},{"isError",false}});
    }
    return failure(id,-32601,"Method not found.");
}
}
