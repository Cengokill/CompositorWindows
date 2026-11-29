#include "AutomationSettings.h"
#include <QSettings>
#include <stdexcept>

namespace compositor::ui {
std::unique_ptr<QTemporaryDir> isolateAutomationSettings(const QStringList& arguments){
    if(!arguments.contains("--ui-test"))return nullptr;
    auto directory=std::make_unique<QTemporaryDir>();
    if(!directory->isValid())throw std::runtime_error("Cannot create the settings folder for --ui-test");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    for(const auto scope:{QSettings::UserScope,QSettings::SystemScope})QSettings::setPath(QSettings::IniFormat,scope,directory->path());
    return directory;
}
}
