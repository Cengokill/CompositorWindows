#pragma once
#include "McpProtocol.h"
#include <QLocalServer>
#include <QObject>
#include <functional>
#include <stdexcept>

namespace compositor::mcp {
struct Failure:std::runtime_error {using std::runtime_error::runtime_error;};

class Bridge final:public QObject {
public:
    struct Host {
        std::function<Access()> askConsent;
        std::function<QJsonObject(const QString& action,const QJsonObject& arguments)> perform;
        std::function<qint64()> now;
    };
    Bridge(Host,QObject* parent=nullptr);
    bool listen(const QString& name);
    QByteArray handle(const QByteArray& line);
    bool busy()const{return handling_;}
    bool listening()const{return server_.isListening();}
    qint64 lastRequestSeconds()const{return lastRequest_;}
private:
    void accept();
    Host host_;
    QLocalServer server_;
    DuplicateGuard guard_;
    bool handling_{};
    qint64 lastRequest_{};
};
}
