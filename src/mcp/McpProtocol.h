#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <deque>
#include <set>
class QSettings;

namespace compositor::mcp {
inline constexpr qsizetype maxMessageBytes=256*1024;
inline constexpr qint64 maxDeadlineSeconds=300;
inline constexpr int idleConnectionMilliseconds=5000;
inline constexpr std::size_t rememberedRequests=256;
inline constexpr auto accessKey="mcp/access";

struct Request {
    QString id,action;
    QJsonObject arguments;
    qint64 deadline{};
};

bool parseRequest(const QByteArray& line,qint64 nowSeconds,Request& request,QString& error);
QByteArray successReply(const QString& id,const QJsonObject& result);
QByteArray failureReply(const QString& id,const QString& message);

class DuplicateGuard {
public:
    bool admit(const QString& id);
private:
    std::deque<QString> order_;
    std::set<QString> seen_;
};

enum class Access { Undecided,Allowed,Denied };
Access loadAccess(const QSettings&);
void storeAccess(QSettings&,Access);

QString pipeName();

QString validateNewOutputPath(const QString& path,const QString& extension);
QString validateExistingProjectPath(const QString& path);

QJsonArray toolDefinitions();
}
