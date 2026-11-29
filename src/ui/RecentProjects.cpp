#include "RecentProjects.h"
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <Windows.h>

namespace compositor::ui {
namespace {
QString normalizedPath(const QString& path){
    if(path.trimmed().isEmpty()||!QDir::isAbsolutePath(path))return {};
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}
bool contains(const QStringList& paths,const QString& path){
    for(const auto& item:paths)if(item.compare(path,Qt::CaseInsensitive)==0)return true;
    return false;
}
// Menu-show checks run on the UI thread. Only local fixed drives answer quickly and
// reliably; UNC, mapped, removable and absent drives may stall or be briefly offline,
// so those entries are kept and only fail, with an error, when chosen.
bool canCheckWithoutBlocking(const QString& path){
    if(path.size()<3||!path[0].isLetter()||path[1]!=':'||path[2]!='/')return false;
    const wchar_t root[]{wchar_t(path[0].unicode()),L':',L'\\',L'\0'};
    return GetDriveTypeW(root)==DRIVE_FIXED;
}
constexpr qsizetype labelPartLimit=60;
QString elideMiddle(const QString& text){
    if(text.size()<=labelPartLimit)return text;
    auto head=(labelPartLimit-1)/2;
    auto tail=text.size()-(labelPartLimit-1-head);
    if(text[head-1].isHighSurrogate())--head;
    if(text[tail].isLowSurrogate())++tail;
    return text.left(head)+QChar(0x2026)+text.mid(tail);
}
// Keeps the drive or network share and as many closing folders as fit.
QString shortLocation(const QString& location){
    if(location.size()<=labelPartLimit)return location;
    const auto parts=location.split('\\');
    const qsizetype rootParts=location.startsWith("\\\\")?4:1;
    const auto root=parts.mid(0,rootParts).join('\\')+'\\';
    QString closing;
    for(auto index=parts.size()-1;index>=rootParts;--index){
        const auto longer='\\'+parts[index]+closing;
        if(root.size()+1+longer.size()>labelPartLimit)break;
        closing=longer;
    }
    return closing.isEmpty()?elideMiddle(location):root+QChar(0x2026)+closing;
}
void store(QSettings& settings,const QStringList& paths){
    if(paths.isEmpty())settings.remove(recentProjectsKey);else settings.setValue(recentProjectsKey,paths);
    settings.sync();
}
}
QStringList recentProjects(QSettings& settings){
    const auto value=settings.value(recentProjectsKey);
    QStringList stored;
    if(value.typeId()==QMetaType::QStringList)stored=value.toStringList();
    else if(value.typeId()==QMetaType::QString)stored={value.toString()};
    QStringList result;
    for(const auto& item:stored){
        const auto path=normalizedPath(item);
        if(path.isEmpty()||contains(result,path))continue;
        result.push_back(path);
        if(result.size()==recentProjectLimit)break;
    }
    return result;
}
void recordRecentProject(QSettings& settings,const QString& path){
    const auto normalized=normalizedPath(path);
    if(normalized.isEmpty())return;
    QStringList paths{normalized};
    for(const auto& item:recentProjects(settings))if(item.compare(normalized,Qt::CaseInsensitive)!=0)paths.push_back(item);
    store(settings,paths.mid(0,recentProjectLimit));
}
QStringList pruneRecentProjects(QSettings& settings){
    const auto stored=recentProjects(settings);
    QStringList existing;
    for(const auto& path:stored)if(!canCheckWithoutBlocking(path)||QFileInfo(path).isDir())existing.push_back(path);
    if(existing!=stored||settings.value(recentProjectsKey).toStringList()!=stored)store(settings,existing);
    return existing;
}
void clearRecentProjects(QSettings& settings){store(settings,{});}
QStringList recentProjectLabels(const QStringList& paths){
    const auto separator=QString::fromUtf8(" \u2014 ");
    QStringList shortened,full;
    for(const auto& path:paths){
        const QFileInfo info(path);
        const auto location=QDir::toNativeSeparators(info.absolutePath());
        shortened.push_back(elideMiddle(info.fileName())+separator+shortLocation(location));
        full.push_back(info.fileName()+separator+location);
    }
    QStringList labels;
    for(qsizetype index=0;index<paths.size();++index){
        int matches=0;
        for(const auto& other:shortened)if(other.compare(shortened[index],Qt::CaseInsensitive)==0)++matches;
        auto label=matches>1?full[index]:shortened[index];
        labels.push_back(label.replace('&',"&&"));
    }
    return labels;
}
}