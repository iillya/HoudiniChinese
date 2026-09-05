#pragma once

#include <QtCore/QRect>
#include <algorithm>
#include <vector>

namespace HoudiniChineseMenuRow {

// Read-only adapter. Resolve again each time; never retain Houdini's pointers.
struct Api {
    void *(*parent)(void *);
    int (*count)(void *);
    void *(*child)(void *, int);
    bool (*isType)(void *, const char *);
    QRect (*rect)(void *);
};

inline void *findMenu(void *root, const Api &api) {
    struct Visit { void *node; int depth; };
    std::vector<Visit> pending{{root, 0}};
    for (int visited = 0; !pending.empty() && visited < 256; ++visited) {
        const auto visit = pending.back();
        pending.pop_back();
        if (!visit.node || visit.depth > 12)
            continue;
        const QRect rect = api.rect(visit.node);
        if (rect.isEmpty() || rect.top() > 100)
            continue;
        if (api.isType(visit.node, ".?AVUI_MenuBar@@"))
            return visit.node;
        const int count = (std::min)(api.count(visit.node), 64);
        for (int i = count - 1; i >= 0; --i)
            pending.push_back({api.child(visit.node, i), visit.depth + 1});
    }
    return nullptr;
}

inline QRect availableSpace(void *root, const Api &api) {
    void *menu = findMenu(root, api);
    if (!menu)
        return {};
    const QRect menuRect = api.rect(menu);
    void *row = menu;
    for (int level = 0; level < 6 && row; ++level) {
        row = api.parent(row);
        if (!row)
            break;
        const int count = api.count(row);
        if (count < 2 || count > 32)
            continue;
        for (int i = 0; i < count; ++i) {
            void *group = api.child(row, i);
            const QRect bounds = api.rect(group);
            if (bounds.isEmpty() || bounds.left() <= menuRect.right() ||
                bounds.top() != menuRect.top() || bounds.height() != menuRect.height())
                continue;
            int dropdowns = 0;
            int occupiedRight = bounds.left();
            const int members = api.count(group);
            if (members < 2 || members > 16)
                continue;
            // The verified Desktop/Take group has two wrapper children, each
            // containing one UI_DropDownMenu. Other visible siblings reserve
            // their own space and must never be covered by the Qt container.
            for (int j = 0; j < members; ++j) {
                void *member = api.child(group, j);
                const QRect memberRect = api.rect(member);
                if (memberRect.isEmpty())
                    continue;
                occupiedRight = (std::max)(occupiedRight, memberRect.right() + 1);
                const int nested = api.count(member);
                if (nested != 1)
                    continue;
                void *dropdown = api.child(member, 0);
                if (api.isType(dropdown, ".?AVUI_DropDownMenu@@") &&
                    !api.rect(dropdown).isEmpty())
                    ++dropdowns;
            }
            if (dropdowns == 2) {
                const int gap = (std::max)(4, bounds.height() / 6);
                const int left = occupiedRight + gap;
                return QRect(left, bounds.top(), bounds.right() + 1 - gap - left,
                             bounds.height());
            }
        }
    }
    return {};
}

} // namespace HoudiniChineseMenuRow
