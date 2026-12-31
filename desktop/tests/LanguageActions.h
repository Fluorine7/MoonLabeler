// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QAction>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QStringList>
#include <QVariant>

namespace language_actions {
inline QStringList codes() { return {"zh_CN","zh_TW","en"}; }

// A complete menu has one visible, checkable action per locale and one selection.
inline QString checked(QMainWindow &window) {
    auto *menu=window.menuBar()->findChild<QMenu *>("language");
    if (!menu) return {};
    auto missing=codes();
    QString current;
    for (auto *action : menu->actions()) {
        const auto code=action->data().toString();
        if (!missing.removeOne(code) || !action->isVisible() || !action->isCheckable()) return {};
        if (action->isChecked()) {
            if (!current.isEmpty()) return {};
            current=code;
        }
    }
    return missing.isEmpty() ? current : QString();
}

inline bool select(QMainWindow &window,const QString &code) {
    auto *menu=window.menuBar()->findChild<QMenu *>("language");
    if (!menu || code.isEmpty()) return false;
    for (auto *action : menu->actions()) {
        if (action->data().toString()!=code) continue;
        if (!action->isEnabled()) return false;
        action->trigger();
        // The switch rebuilds the entire menu bar synchronously.
        return checked(window)==code;
    }
    return false;
}
} // namespace language_actions
