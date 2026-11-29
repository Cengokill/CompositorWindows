#pragma once
#include <QStringList>
#include <QTemporaryDir>
#include <memory>

namespace compositor::ui {
// --ui-test saves and opens projects through the production routes. This sends every
// default-constructed QSettings to a throwaway folder, so the run neither reads nor
// writes the user's preferences, including File > Open Recent. Returns null for any
// other launch and throws if the folder cannot be created. The folder must outlive
// the main window.
std::unique_ptr<QTemporaryDir> isolateAutomationSettings(const QStringList& arguments);
}
