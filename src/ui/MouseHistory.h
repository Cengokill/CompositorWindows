#pragma once
#include <QPoint>
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace compositor::ui {
struct MouseHistoryPoint {QPoint position;uint32_t time{};};
inline std::vector<QPoint> mousePathBetween(std::span<const MouseHistoryPoint> newestFirst,MouseHistoryPoint previous,bool previousIsPress) {
    std::vector<QPoint> path;
    if(newestFirst.empty())return path;
    QPoint following=newestFirst.front().position;
    for(const auto& point:newestFirst.subspan(1)){
        const auto elapsed=int32_t(point.time-previous.time);
        if(elapsed<0||(elapsed==0&&(previousIsPress||point.position==previous.position)))break;
        if(point.position!=following)path.push_back(point.position);
        following=point.position;
    }
    std::reverse(path.begin(),path.end());
    return path;
}
}
