#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <functional>
#include <optional>

namespace compositor::mcp {
using Forward=std::function<QJsonObject(const QString& action,const QJsonObject& arguments)>;
std::optional<QByteArray> answerMessage(const QByteArray& line,const Forward& forward);
}
