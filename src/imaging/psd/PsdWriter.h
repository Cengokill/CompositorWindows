#pragma once
#include "core/Document.h"
#include "imaging/stream_export.h"
#include <filesystem>
#include <string>
#include <vector>

namespace compositor::imaging {
std::vector<std::string> psdExportNotes(const Document&);
StreamingExportResult exportPsdAtomic(const Document&, const std::filesystem::path&, ExportOptions = {},
    const StreamExportLimits& = {}, const ExportProgress& = {});
}
