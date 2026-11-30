#include "editing_transform/LayerDistances.h"
#include <algorithm>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace compositor;
using namespace compositor::editing_transform;
namespace {
// Sorted "axis from-to@across" entries, so a failure prints the lines that were returned.
std::string text(const std::vector<DistanceLine>& lines){
    std::vector<std::string> parts;
    for(const auto& line:lines){std::ostringstream out;out<<(line.horizontal?"x ":"y ")<<line.from<<'-'<<line.to<<'@'<<line.across;parts.push_back(out.str());}
    std::sort(parts.begin(),parts.end());std::string result;for(const auto& part:parts)result+="["+part+"]";return result;
}
void expect(const std::vector<DistanceLine>& lines,const std::string& wanted){if(text(lines)!=wanted)throw std::runtime_error("expected "+wanted+" got "+text(lines));}
const Point canvas{1000,800};
const Rect box{100,50,300,200};
}
int main(){int failed=0;
    auto test=[&](const char* name,const std::function<void()>& run){try{run();std::cout<<"PASS "<<name<<'\n';}catch(const std::exception& error){++failed;std::cout<<"FAIL "<<name<<": "<<error.what()<<'\n';}};
    test("moving_box_measures_to_the_canvas_edges",[]{
        expect(movingDistances(box,{},canvas),"[x 0-100@150][x 400-1000@150][y 0-50@250][y 250-800@250]");
    });
    test("moving_box_measures_to_the_nearest_level_neighbor",[]{
        // One box level on the right, one that is not level, and a full-canvas background whose edges are the canvas's.
        const std::vector<Rect> others{{700,100,100,100},{500,600,50,50},{0,0,1000,800}};
        expect(movingDistances(box,others,canvas),"[x 0-100@150][x 400-700@150][y 0-50@250][y 250-800@250]");
    });
    test("touching_spans_are_not_level",[]{
        // The neighbor starts exactly where the moving box ends vertically.
        const std::vector<Rect> others{{500,250,100,100}};
        expect(movingDistances(box,others,canvas),"[x 0-100@150][x 400-1000@150][y 0-50@250][y 250-800@250]");
    });
    test("moving_box_inside_a_neighbor_measures_its_insets",[]{
        const std::vector<Rect> others{{60,20,400,300}};
        expect(movingDistances(box,others,canvas),"[x 400-460@150][x 60-100@150][y 20-50@250][y 250-320@250]");
    });
    test("gaps_below_half_a_pixel_are_hidden",[]{
        expect(movingDistances({.4,.5,999.2,799},{},canvas),"[y 0-0.5@500][y 799.5-800@500]");
    });
    test("a_box_off_the_canvas_across_has_no_canvas_gap_on_that_axis",[]{
        // Entirely above the canvas: nothing is level horizontally, and only the canvas is below it.
        expect(movingDistances({100,-300,200,100},{},canvas),"[y -200-0@200]");
    });
    test("separate_boxes_show_only_the_gap_between_them",[]{
        expect(distancesBetween({100,100,300,100},{700,150,100,100}),"[x 400-700@175]");
        expect(distancesBetween({700,150,100,100},{100,100,300,100}),"[x 400-700@175]");
    });
    test("diagonal_boxes_show_both_gaps",[]{
        expect(distancesBetween({0,0,100,100},{150,180,50,50}),"[x 100-150@50][y 100-180@50]");
    });
    test("touching_boxes_show_a_zero_gap",[]{
        expect(distancesBetween({0,0,100,100},{100,0,100,100}),"[x 100-100@50]");
    });
    test("a_contained_box_shows_each_inset",[]{
        expect(distancesBetween(box,{0,0,1000,800}),"[x 0-100@150][x 400-1000@150][y 0-50@250][y 250-800@250]");
    });
    test("matching_sides_have_no_inset",[]{
        expect(distancesBetween({0,0,100,50},{0,0,100,80}),"[y 50-80@50]");
    });
    test("partly_overlapping_neighbor_measures_its_outer_edge",[]{
        // The neighbor covers the box's left side. Its outer edge is the nearest one facing the box, and its inner edge lies inside the box's span.
        const std::vector<Rect> others{{0,100,200,100}};
        expect(movingDistances(box,others,canvas),"[x 0-100@150][x 400-1000@150][y 0-50@250][y 250-800@250]");
    });
    return failed?1:0;
}
