#include "PsdWriter.h"
#include "core/DeepImage.h"
#include "core/DocumentExport.h"
#include "graphics/MaskSampling.h"
#include "imaging/export_temporary_file.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>
#include <limits>
#include <string_view>

namespace compositor::imaging {
namespace {
constexpr std::array<std::string_view, 24> blendKeys{"norm", "mul ", "scrn", "over", "dark", "lite", "diff", "div ", "idiv", "hue ", "sat ", "colr",
    "lum ", "lbrn", "lddg", "sLit", "hLit", "vLit", "lLit", "pLit", "hMix", "smud", "fsub", "fdiv"};
constexpr int bandRows = 256;
constexpr std::uint64_t maxSectionBytes = 0xFFFFFFFFULL;

struct Rect {
    int left{}, top{}, right{}, bottom{};
    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool empty() const { return width() <= 0 || height() <= 0; }
};
using Sample = std::array<std::uint16_t, 4>;
using Sampler = std::function<Sample(int, int)>;
using RowValues = std::function<void(int, std::vector<std::uint16_t>&)>;

class Output {
    std::ofstream file_;
public:
    explicit Output(const std::filesystem::path& path) : file_(path, std::ios::binary | std::ios::trunc) {
        if (!file_) throw std::runtime_error("Cannot open the temporary PSD file");
        file_.exceptions(std::ios::failbit | std::ios::badbit);
    }
    std::uint64_t tell() { return std::uint64_t(file_.tellp()); }
    void seek(std::uint64_t at) { file_.seekp(std::streamoff(at)); }
    void bytes(const void* data, std::size_t size) { if (size) file_.write(static_cast<const char*>(data), std::streamsize(size)); }
    void u8(unsigned value) { const char byte = char(value); bytes(&byte, 1); }
    void u16(unsigned value) { u8(value >> 8); u8(value); }
    void u32(std::uint64_t value) { u16(unsigned(value >> 16)); u16(unsigned(value)); }
    void ascii(std::string_view text) { bytes(text.data(), text.size()); }
    void zeros(std::size_t count) { for (; count; --count) u8(0); }
    void patch32(std::uint64_t at, std::uint64_t value) { const auto back = tell(); seek(at); u32(value); seek(back); }
    void patchRect(std::uint64_t at, const Rect& rect) {
        const auto back = tell();
        seek(at);
        for (const int edge : {rect.top, rect.left, rect.bottom, rect.right}) u32(std::uint32_t(edge));
        seek(back);
    }
    void patch8(std::uint64_t at, unsigned value) { const auto back = tell(); seek(at); u8(value); seek(back); }
    void close() { file_.close(); }
};

void packBits(const std::vector<std::uint8_t>& row, std::vector<std::uint8_t>& out) {
    const auto size = row.size();
    for (std::size_t i = 0; i < size;) {
        std::size_t run = 1;
        while (i + run < size && run < 128 && row[i + run] == row[i]) ++run;
        if (run >= 3) {
            out.push_back(std::uint8_t(257 - run));
            out.push_back(row[i]);
            i += run;
            continue;
        }
        auto end = i;
        while (end < size && end - i < 128) {
            if (end + 2 < size && row[end] == row[end + 1] && row[end] == row[end + 2]) break;
            ++end;
        }
        out.push_back(std::uint8_t(end - i - 1));
        out.insert(out.end(), row.begin() + std::ptrdiff_t(i), row.begin() + std::ptrdiff_t(end));
        i = end;
    }
}
struct PackedPlane {
    std::vector<std::uint16_t> counts;
    std::vector<std::uint8_t> data, narrow;
    void append(const std::vector<std::uint16_t>& row) {
        narrow.resize(row.size());
        for (std::size_t i = 0; i < row.size(); ++i) narrow[i] = std::uint8_t(row[i]);
        const auto before = data.size();
        packBits(narrow, data);
        counts.push_back(std::uint16_t(data.size() - before));
    }
    void writeCounts(Output& out) const { for (const auto count : counts) out.u16(count); }
    void writeData(Output& out) const { out.bytes(data.data(), data.size()); }
};
void writeBigEndian(Output& out, const std::vector<std::uint16_t>& row, std::vector<std::uint8_t>& bytes) {
    bytes.resize(row.size() * 2);
    for (std::size_t i = 0; i < row.size(); ++i) { bytes[i * 2] = std::uint8_t(row[i] >> 8); bytes[i * 2 + 1] = std::uint8_t(row[i]); }
    out.bytes(bytes.data(), bytes.size());
}
std::uint64_t writeChannel(Output& out, int width, int height, bool deep, const RowValues& values) {
    const auto start = out.tell();
    std::vector<std::uint16_t> row(static_cast<std::size_t>(width));
    if (deep) {
        out.u16(0);
        std::vector<std::uint8_t> bytes;
        for (int y = 0; y < height; ++y) { values(y, row); writeBigEndian(out, row, bytes); }
    } else {
        PackedPlane plane;
        for (int y = 0; y < height; ++y) { values(y, row); plane.append(row); }
        out.u16(1);
        plane.writeCounts(out);
        plane.writeData(out);
    }
    return out.tell() - start;
}

std::uint16_t straight(std::uint32_t value, std::uint32_t alpha, std::uint32_t maximum) {
    return std::uint16_t(alpha ? std::min(maximum, (value * maximum + alpha / 2) / alpha) : 0);
}
Sample wideSample(const std::array<float, 4>& pixel) {
    const float alpha = std::clamp(pixel[3], 0.f, 1.f);
    const auto scale = [](float value) { return std::uint16_t(std::lround(value * 65535)); };
    return {scale(std::clamp(pixel[0], 0.f, alpha)), scale(std::clamp(pixel[1], 0.f, alpha)), scale(std::clamp(pixel[2], 0.f, alpha)), scale(alpha)};
}

struct Entry {
    const Layer* layer{};
    int section{};
    bool clipped{}, baked{}, hidden{};
    std::uint64_t rectAt{}, maskAt{};
    std::vector<std::uint64_t> lengthAt{};
};
bool hasPsdMask(const Entry& entry) {
    const auto* layer = entry.layer;
    if (!layer || !layer->mask || !layer->mask->raster) return false;
    return entry.section != 0 || !layer->effects.active() || !layer->mask->enabled;
}
bool photoshopClips(const std::vector<const Layer*>& members, std::size_t index) {
    const auto& base = members[index]->maskSourceId;
    for (std::size_t i = index; i-- > 0;) {
        const auto& below = *members[i];
        if (below.id == base) return !below.group && below.maskSourceId.empty();
        if (below.group || below.maskSourceId != base) return false;
    }
    return false;
}
void collect(const Document& document, const std::string& parent, std::vector<Entry>& entries, int depth) {
    if (depth > 64) return;
    std::vector<const Layer*> members;
    for (const auto& layer : document.layers) if (layer.parentId == parent && layer.adjustmentJson.empty()) members.push_back(&layer);
    for (std::size_t i = 0; i < members.size(); ++i) {
        const auto& layer = *members[i];
        Entry entry{&layer};
        entry.hidden = !layer.visible;
        if (layer.group) {
            entries.push_back({nullptr, 3});
            collect(document, layer.id, entries, depth + 1);
            entry.section = 1;
        } else if (!layer.maskSourceId.empty()) {
            entry.clipped = photoshopClips(members, i);
            entry.baked = !entry.clipped;
            for (std::size_t below = 0; entry.baked && below < i; ++below)
                if (members[below]->id == layer.maskSourceId && !members[below]->visible) entry.hidden = true;
        }
        entries.push_back(entry);
    }
}

std::wstring utf16(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(std::max(length, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), result.data(), length);
    return result;
}
void writeRecord(Output& out, Entry& entry) {
    const auto name = utf16(entry.layer ? entry.layer->name : std::string("</Layer group>"));
    entry.rectAt = out.tell();
    out.zeros(16);
    const bool mask = hasPsdMask(entry);
    out.u16(mask ? 5 : 4);
    for (const int id : {0, 1, 2, -1, -2}) {
        if (id == -2 && !mask) break;
        out.u16(std::uint16_t(id));
        entry.lengthAt.push_back(out.tell());
        out.u32(0);
    }
    out.ascii("8BIM");
    out.ascii(entry.section == 1 ? std::string_view("pass") : entry.section == 3 ? std::string_view("norm") : blendKeys[std::size_t(entry.layer->blend)]);
    out.u8(entry.layer ? unsigned(std::lround(std::clamp(entry.layer->opacity, 0., 1.) * 255)) : 255);
    out.u8(entry.clipped ? 1 : 0);
    out.u8((entry.hidden ? 2 : 0) | (entry.section ? 8 | 16 : 0));
    out.u8(0);
    const auto extraAt = out.tell();
    out.u32(0);
    if (mask) {
        out.u32(20);
        entry.maskAt = out.tell();
        out.zeros(17);
        out.u8((entry.layer->mask->linked ? 0 : 1) | (entry.layer->mask->enabled ? 0 : 2));
        out.zeros(2);
    } else out.u32(0);
    out.u32(0);
    std::string shortName;
    for (std::size_t i = 0; i < name.size() && shortName.size() < 255; ++i) shortName.push_back(name[i] >= 32 && name[i] < 127 ? char(name[i]) : '?');
    out.u8(unsigned(shortName.size()));
    out.ascii(shortName);
    out.zeros((4 - (shortName.size() + 1) % 4) % 4);
    const auto unicodeBytes = 4 + name.size() * 2;
    const auto padded = (unicodeBytes + 3) / 4 * 4;
    out.ascii("8BIMluni");
    out.u32(padded);
    out.u32(name.size());
    for (const auto unit : name) out.u16(unsigned(unit));
    out.zeros(padded - unicodeBytes);
    if (entry.section == 3) { out.ascii("8BIMlsct"); out.u32(4); out.u32(3); }
    else if (entry.section == 1) { out.ascii("8BIMlsct"); out.u32(12); out.u32(1); out.ascii("8BIMpass"); }
    out.patch32(extraAt, out.tell() - extraAt - 4);
}

Rect canvasBounds(const Document& document, const Transform& transform, int pad) {
    double minX = std::numeric_limits<double>::infinity(), minY = minX, maxX = -minX, maxY = -minX;
    for (const Point corner : {Point{0, 0}, Point{1, 0}, Point{0, 1}, Point{1, 1}}) {
        const auto point = transform.fromUnit(corner);
        minX = std::min(minX, point.x); maxX = std::max(maxX, point.x); minY = std::min(minY, point.y); maxY = std::max(maxY, point.y);
    }
    const auto x = [&](double value) { return int(std::clamp(value, 0., double(document.width))); };
    const auto y = [&](double value) { return int(std::clamp(value, 0., double(document.height))); };
    return {x(std::floor(minX) - pad), y(std::floor(minY) - pad), x(std::ceil(maxX) + pad), y(std::ceil(maxY) + pad)};
}
int spread(const Layer& layer) {
    if (!layer.effects.active()) return 4;
    const auto& stroke = layer.effects.stroke;
    return 82 + (stroke.enabled ? int(std::ceil(std::clamp(stroke.size, 0., 2048.))) + 2 : 0);
}
bool pixelAligned(const Transform& transform, int width, int height) {
    return transform.rotation == 0 && !transform.flipX && !transform.flipY && transform.x == std::floor(transform.x) &&
        transform.y == std::floor(transform.y) && transform.width == width && transform.height == height;
}
Document alone(const Document& document, const Layer& source) {
    Document result;
    result.id = document.id; result.width = document.width; result.height = document.height; result.resolution = document.resolution;
    result.layers = {source};
    auto& layer = result.layers.front();
    layer.parentId.clear();
    layer.maskSourceId.clear();
    layer.visible = true;
    layer.blend = Blend::Normal;
    return result;
}
void check(const ExportOptions& options) { if (options.cancelled && options.cancelled()) throw ExportCancelled(); }

struct LayerExport {
    const Document& document;
    const ExportOptions& options;
    const bool deep;
    std::size_t peakBytes{}, heldBytes{};
    std::uint32_t maximum() const { return deep ? 65535U : 255U; }
    void plane(Output& out, std::uint64_t lengthAt, const Rect& rect, const RowValues& values) {
        const auto length = writeChannel(out, rect.width(), rect.height(), deep, values);
        out.patch32(lengthAt, length);
        if (!deep) peakBytes = std::max(peakBytes, heldBytes + std::size_t(length));
    }
    Sampler rendered(const Document& single, const Rect& area) {
        const auto& layer = single.layers.front();
        if (deep && layer.deep && !layer.mask && !layer.effects.active() && layer.opacity == 1 &&
            pixelAligned(layer.transform, layer.deep->width, layer.deep->height)) {
            return [image = layer.deep, left = int(layer.transform.x), top = int(layer.transform.y)](int x, int y) {
                const int sx = x - left, sy = y - top;
                return sx < 0 || sy < 0 || sx >= image->width || sy >= image->height ? Sample{} : wideSample(image->pixel(sx, sy));
            };
        }
        SoftwareRenderer renderer;
        const bool wide = deep && layer.deep;
        std::vector<std::shared_ptr<const Raster>> rasters;
        std::vector<std::shared_ptr<const DeepImage>> images;
        for (int top = area.top; top < area.bottom; top += bandRows) {
            check(options);
            const int rows = std::min(bandRows, area.bottom - top);
            if (wide) images.push_back(renderer.renderDeep(single, area.left, top, area.width(), rows, options.cancelled));
            else rasters.push_back(renderer.render(single, area.left, top, area.width(), rows));
        }
        heldBytes += std::size_t(area.width()) * std::size_t(area.height()) * (wide ? 8 : 4);
        peakBytes = std::max(peakBytes, heldBytes);
        if (wide) return [images = std::move(images), area](int x, int y) {
            const int row = y - area.top;
            return wideSample(images[std::size_t(row / bandRows)]->pixel(x - area.left, row % bandRows));
        };
        return [rasters = std::move(rasters), area, promote = deep](int x, int y) {
            const int row = y - area.top;
            const auto pixel = rasters[std::size_t(row / bandRows)]->pixel(x - area.left, row % bandRows);
            if (promote) return Sample{promote8(pixel.r), promote8(pixel.g), promote8(pixel.b), promote8(pixel.a)};
            return Sample{pixel.r, pixel.g, pixel.b, pixel.a};
        };
    }
    Sampler clippedBySources(Sampler sample, const Layer& layer, const Rect& area) {
        std::string id = layer.maskSourceId;
        for (std::size_t steps = 0; !id.empty() && steps < document.layers.size(); ++steps) {
            const auto source = std::find_if(document.layers.begin(), document.layers.end(), [&](const Layer& other) { return other.id == id; });
            if (source == document.layers.end()) break;
            if (source->group || !source->raster) return [](int, int) { return Sample{}; };
            auto single = alone(document, *source);
            single.layers.front().effects = {};
            auto cover = rendered(single, area);
            sample = [sample = std::move(sample), cover = std::move(cover), full = maximum()](int x, int y) {
                auto value = sample(x, y);
                const std::uint32_t alpha = cover(x, y)[3];
                for (auto& channel : value) channel = std::uint16_t((std::uint32_t(channel) * alpha + full / 2) / full);
                return value;
            };
            id = source->maskSourceId;
        }
        return sample;
    }
    Rect pixels(Output& out, const Entry& entry) {
        const auto& layer = *entry.layer;
        Rect rect;
        Sampler sample;
        heldBytes = 0;
        const auto area = layer.raster ? canvasBounds(document, layer.transform, spread(layer)) : Rect{};
        if (!area.empty()) {
            auto single = alone(document, layer);
            single.layers.front().opacity = 1;
            if (!layer.effects.active()) single.layers.front().mask.reset();
            sample = rendered(single, area);
            if (entry.baked) sample = clippedBySources(std::move(sample), layer, area);
            rect = {area.right, area.bottom, area.left, area.top};
            for (int y = area.top; y < area.bottom; ++y) {
                check(options);
                for (int x = area.left; x < area.right; ++x) if (sample(x, y)[3]) {
                    rect.left = std::min(rect.left, x); rect.top = std::min(rect.top, y);
                    rect.right = std::max(rect.right, x + 1); rect.bottom = std::max(rect.bottom, y + 1);
                }
            }
        }
        if (rect.empty()) {
            rect = {0, 0, 1, 1};
            sample = [](int, int) { return Sample{}; };
        }
        for (std::size_t channel = 0; channel < 4; ++channel) {
            check(options);
            plane(out, entry.lengthAt[channel], rect, [&](int y, std::vector<std::uint16_t>& row) {
                for (int x = 0; x < rect.width(); ++x) {
                    const auto value = sample(rect.left + x, rect.top + y);
                    row[std::size_t(x)] = channel == 3 ? value[3] : straight(value[channel], value[3], maximum());
                }
            });
        }
        out.patchRect(entry.rectAt, rect);
        return rect;
    }
    void mask(Output& out, const Entry& entry, const Rect& layerRect) {
        const auto& layer = *entry.layer;
        const auto& mask = *layer.mask;
        Transform placement = layer.transform;
        std::uint8_t exterior = 0, outside = 0;
        Rect rect;
        if (entry.section) rect = canvasBounds(document, placement, 0);
        else if (mask.placement) {
            placement = *mask.placement;
            exterior = outside = graphics::cachedMaskBackground(mask.raster);
            rect = canvasBounds(document, placement, 0);
        } else {
            rect = layerRect;
            outside = 255;
        }
        if (rect.empty()) rect = {0, 0, 1, 1};
        heldBytes = 0;
        plane(out, entry.lengthAt[4], rect, [&](int y, std::vector<std::uint16_t>& row) {
            check(options);
            for (int x = 0; x < rect.width(); ++x) {
                const auto unit = placement.toUnit({rect.left + x + .5, rect.top + y + .5});
                row[std::size_t(x)] = std::uint16_t(std::lround(graphics::sampleMask(*mask.raster, unit, placement.sampling, exterior) * maximum()));
            }
        });
        out.patchRect(entry.maskAt, rect);
        out.patch8(entry.maskAt + 16, outside);
    }
    void channels(Output& out, const Entry& entry) {
        Rect rect;
        if (entry.section) for (std::size_t channel = 0; channel < 4; ++channel) {
            out.u16(0);
            out.patch32(entry.lengthAt[channel], 2);
        } else rect = pixels(out, entry);
        if (hasPsdMask(entry)) mask(out, entry, rect);
    }
};

class Preview {
    std::uint32_t documentWidth_, documentHeight_, width_{}, height_{};
    std::vector<std::uint64_t> sums_, counts_;
public:
    Preview(const Document& document, const StreamExportLimits& limits)
        : documentWidth_(std::uint32_t(document.width)), documentHeight_(std::uint32_t(document.height)) {
        const auto size = detail::fitPreview(documentWidth_, documentHeight_, limits.previewWidth, limits.previewHeight);
        width_ = size.first; height_ = size.second;
        sums_.resize(std::size_t(width_) * height_ * 4);
        counts_.resize(std::size_t(width_) * height_);
    }
    void add(int x, int y, const Sample& value) {
        if (counts_.empty()) return;
        const auto cell = std::size_t(std::uint64_t(y) * height_ / documentHeight_) * width_ + std::size_t(std::uint64_t(x) * width_ / documentWidth_);
        for (std::size_t c = 0; c < 4; ++c) sums_[cell * 4 + c] += value[c];
        ++counts_[cell];
    }
    RgbaImage image(std::uint32_t maximum) const {
        RgbaImage result{width_, height_, std::size_t(width_) * 4, std::vector<std::uint8_t>(sums_.size())};
        for (std::size_t i = 0; i < sums_.size(); ++i) {
            const auto total = counts_[i / 4] * maximum;
            result.pixels[i] = std::uint8_t(total ? (sums_[i] * 255 + total / 2) / total : 0);
        }
        return result;
    }
};
std::size_t writeComposite(Output& out, const Document& document, bool deep, const ExportOptions& options, const StreamExportLimits& limits,
    Preview& preview, const std::function<void(std::uint32_t)>& advance) {
    const auto width = std::uint32_t(document.width), height = std::uint32_t(document.height);
    std::vector<std::uint16_t> row(width);
    if (!deep) {
        const auto source = canvasRows(document, options);
        const std::size_t stride = std::size_t(width) * 4;
        std::vector<std::uint8_t> stripe(stride * std::min(limits.stripeRows, height));
        std::array<PackedPlane, 4> planes;
        for (std::uint32_t top = 0; top < height; top += limits.stripeRows) {
            check(options);
            const auto rows = std::min(limits.stripeRows, height - top);
            source(top, rows, std::span(stripe).first(stride * rows), stride);
            for (std::uint32_t y = 0; y < rows; ++y) {
                const auto* pixels = stripe.data() + stride * y;
                for (std::size_t c = 0; c < 4; ++c) {
                    for (std::uint32_t x = 0; x < width; ++x) row[x] = c == 3 ? pixels[x * 4 + 3] : straight(pixels[x * 4 + c], pixels[x * 4 + 3], 255);
                    planes[c].append(row);
                }
                for (std::uint32_t x = 0; x < width; ++x) preview.add(int(x), int(top + y), {pixels[x * 4], pixels[x * 4 + 1], pixels[x * 4 + 2], pixels[x * 4 + 3]});
            }
            advance(rows);
        }
        const auto start = out.tell();
        out.u16(1);
        for (const auto& plane : planes) plane.writeCounts(out);
        for (const auto& plane : planes) plane.writeData(out);
        return stripe.size() + std::size_t(out.tell() - start);
    }
    out.u16(0);
    const auto base = out.tell();
    const bool aligned = std::all_of(document.layers.begin(), document.layers.end(), [](const Layer& layer) {
        return !layer.raster || pixelAligned(layer.transform, layer.raster->width, layer.raster->height);
    });
    const auto flat = aligned ? flatDeepCanvas(document, options) : nullptr;
    SoftwareRenderer renderer;
    std::vector<std::uint8_t> bytes;
    std::size_t pixelBytes = flat ? flat->samples.size() * sizeof(std::uint16_t) : 0;
    for (std::uint32_t top = 0; top < height; top += limits.stripeRows) {
        check(options);
        const auto rows = std::min(limits.stripeRows, height - top);
        std::shared_ptr<const DeepImage> stripe;
        if (!flat) {
            stripe = renderer.renderDeep(document, 0, int(top), int(width), int(rows), options.cancelled);
            pixelBytes = std::max(pixelBytes, stripe->samples.size() * sizeof(std::uint16_t));
        }
        const auto sample = [&](std::uint32_t x, std::uint32_t y) {
            if (!flat) return wideSample(stripe->pixel(int(x), int(y)));
            const auto* value = flat->at(int(x), int(top + y));
            return Sample{value[0], value[1], value[2], value[3]};
        };
        for (std::size_t c = 0; c < 4; ++c) {
            out.seek(base + (std::uint64_t(c) * height + top) * width * 2);
            for (std::uint32_t y = 0; y < rows; ++y) {
                for (std::uint32_t x = 0; x < width; ++x) {
                    const auto value = sample(x, y);
                    row[x] = c == 3 ? value[3] : straight(value[c], value[3], 65535);
                    if (c == 3) preview.add(int(x), int(top + y), value);
                }
                writeBigEndian(out, row, bytes);
            }
        }
        advance(rows);
    }
    out.seek(base + std::uint64_t(height) * width * 8);
    return pixelBytes;
}
void writeResources(Output& out, double resolution) {
    const auto at = out.tell();
    out.u32(0);
    const auto fixed = std::uint32_t(std::clamp(resolution, 1., 9600.) * 65536);
    out.ascii("8BIM");
    out.u16(1005); out.u16(0); out.u32(16);
    for (int axis = 0; axis < 2; ++axis) { out.u32(fixed); out.u16(1); out.u16(1); }
    const auto profile = detail::srgbProfile();
    out.ascii("8BIM");
    out.u16(1039); out.u16(0); out.u32(profile.size());
    out.bytes(profile.data(), profile.size());
    out.zeros(profile.size() % 2);
    out.patch32(at, out.tell() - at - 4);
}
void addNote(std::vector<std::string>& lines, const char* title, const std::vector<std::string>& names) {
    if (names.empty()) return;
    std::string line = std::string(title) + ": ";
    for (std::size_t i = 0; i < std::min<std::size_t>(names.size(), 3); ++i) {
        if (i) line += ", ";
        line += "\xE2\x80\x9C" + names[i] + "\xE2\x80\x9D";
    }
    if (names.size() > 3) line += " and " + std::to_string(names.size() - 3) + " more";
    lines.push_back(std::move(line));
}
}

std::vector<std::string> psdExportNotes(const Document& document) {
    std::vector<Entry> entries;
    collect(document, {}, entries, 0);
    std::vector<std::string> text, shapes, effects, adjustments, clipping, lines;
    bool hdr = false;
    for (auto layer = document.layers.rbegin(); layer != document.layers.rend(); ++layer) {
        hdr = hdr || (layer->deep && layer->deep->isHdr());
        if (!layer->adjustmentJson.empty()) { adjustments.push_back(layer->name); continue; }
        if (layer->group) continue;
        if (layer->text) text.push_back(layer->name);
        if (!layer->shapeJson.empty()) shapes.push_back(layer->name);
        if (layer->effects.active()) effects.push_back(layer->name);
        if (std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.baked && entry.layer == &*layer; }))
            clipping.push_back(layer->name);
    }
    addNote(lines, "Text drawn as pixels", text);
    addNote(lines, "Shapes drawn as pixels", shapes);
    addNote(lines, "Effects drawn into the pixels", effects);
    addNote(lines, "Adjustment layers left out", adjustments);
    addNote(lines, "Clipping drawn into the pixels", clipping);
    if (hdr) lines.push_back("HDR values brighter than white are clipped");
    return lines;
}

StreamingExportResult exportPsdAtomic(const Document& document, const std::filesystem::path& path, ExportOptions options,
    const StreamExportLimits& limits, const ExportProgress& progress) {
    validateExportExtent(std::uint32_t(document.width), std::uint32_t(document.height));
    validateDocument(document);
    if (!limits.stripeRows) throw std::invalid_argument("PSD export needs at least one row a stripe");
    check(options);
    const bool deep = std::any_of(document.layers.begin(), document.layers.end(), [](const Layer& layer) { return bool(layer.deep); });
    std::vector<Entry> entries;
    collect(document, {}, entries, 0);
    if (entries.size() > 32767) throw std::runtime_error("The document has too many layers for a PSD file.");
    const auto total = std::uint32_t(entries.size()) + std::uint32_t(document.height);
    std::uint32_t completed = 0;
    const auto advance = [&](std::uint32_t steps) { completed += steps; if (progress) progress(completed, total); };
    StreamingExportResult result;
    result.stripeRows = limits.stripeRows;
    detail::TemporaryFile temporary(path);
    try {
        Output out(temporary.path);
        out.ascii("8BPS"); out.u16(1); out.zeros(6); out.u16(4);
        out.u32(std::uint32_t(document.height)); out.u32(std::uint32_t(document.width));
        out.u16(deep ? 16 : 8); out.u16(3); out.u32(0);
        writeResources(out, document.resolution);
        const auto sectionAt = out.tell();
        out.u32(0);
        if (deep) { out.u32(0); out.u32(0); out.ascii("8BIMLr16"); }
        const auto infoAt = out.tell();
        out.u32(0);
        out.u16(std::uint16_t(-int(entries.size())));
        for (auto& entry : entries) writeRecord(out, entry);
        LayerExport layers{document, options, deep};
        for (const auto& entry : entries) {
            check(options);
            layers.channels(out, entry);
            if (out.tell() - sectionAt > maxSectionBytes) throw std::runtime_error("The layers are too large for a PSD file, which holds up to 4 GB of them.");
            advance(1);
        }
        while ((out.tell() - infoAt - 4) % (deep ? 4 : 2)) out.u8(0);
        out.patch32(infoAt, out.tell() - infoAt - 4);
        if (!deep) out.u32(0);
        out.patch32(sectionAt, out.tell() - sectionAt - 4);
        Preview preview(document, limits);
        const auto compositeBytes = writeComposite(out, document, deep, options, limits, preview, advance);
        result.encodedBytes = out.tell();
        out.close();
        result.preview = preview.image(deep ? 65535 : 255);
        result.maxRenderPixelBytes = std::max(layers.peakBytes, compositeBytes);
        result.peakOwnedPixelBytes = result.maxRenderPixelBytes + result.preview.pixels.size();
    } catch (const ExportCancelled&) {
        throw;
    } catch (...) {
        check(options);
        throw;
    }
    temporary.replace(path, options.cancelled);
    return result;
}
}
