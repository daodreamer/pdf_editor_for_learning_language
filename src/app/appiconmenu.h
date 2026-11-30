#pragma once
// Right-click menu of the application icon with "New window": the Dock menu on macOS, a jump list
// task on Windows (it starts `LinguaPDF --new-window`, which the running instance turns into a
// window, see SingleInstance). UI thread only, after the first window exists.
#include <QString>
#include <functional>

// newWindow runs on the UI thread when the macOS Dock item is chosen; Windows goes through the
// command line instead. False when the platform has no such menu or it could not be set.
bool installAppIconMenu(const QString& newWindowTitle, std::function<void()> newWindow);
