#pragma once

#include <algorithm>
#include <cstddef>
#include <unordered_set>
#include <vector>

namespace HoudiniChineseNativeTree {

// Houdini's SI_Tree is not a QTreeView. The functions below are resolved from
// libSI at runtime so its model can be walked without changing expansion state.
struct Api final {
    using GetParentFn = void *(*)(void *node);
    using GetChildCountFn = int (*)(void *node);
    using GetChildFn = void *(*)(void *node, int index);
    using GetTextFn = const char *(*)(void *node);

    GetParentFn getParent = nullptr;
    GetChildCountFn getChildCount = nullptr;
    GetChildFn getChild = nullptr;
    GetTextFn getText = nullptr;

    explicit operator bool() const noexcept {
        return getParent && getChildCount && getChild && getText;
    }
};

struct Result final {
    std::size_t roots = 0;
    std::size_t nodes = 0;
    std::size_t texts = 0;
    bool truncated = false;
};

template <typename TextSink>
Result captureFromVisibleNodes(void *const *visibleNodes,
                               std::size_t visibleNodeCount, const Api &api,
                               TextSink &&textSink,
                               std::size_t maxNodes = 1000000) {
    Result result;
    if (!visibleNodes || visibleNodeCount == 0 || !api || maxNodes == 0)
        return result;

    // Rendering gives us one or more currently visible nodes. Climb each one
    // to the model root first; this makes collapsed siblings reachable too.
    std::vector<void *> roots;
    roots.reserve(visibleNodeCount);
    std::unordered_set<void *> uniqueRoots;
    uniqueRoots.reserve(visibleNodeCount);
    for (std::size_t index = 0; index < visibleNodeCount; ++index) {
        void *node = visibleNodes[index];
        if (!node)
            continue;
        std::unordered_set<void *> parentChain;
        parentChain.reserve(32);
        bool reachedRoot = false;
        for (std::size_t depth = 0; depth < maxNodes; ++depth) {
            if (!parentChain.insert(node).second) {
                result.truncated = true;
                break;
            }
            void *parent = api.getParent(node);
            if (!parent || parent == node) {
                reachedRoot = true;
                break;
            }
            node = parent;
        }
        if (!reachedRoot)
            result.truncated = true;
        if (uniqueRoots.insert(node).second)
            roots.push_back(node);
    }
    result.roots = roots.size();

    std::vector<void *> pending;
    pending.reserve(roots.size());
    for (auto root = roots.rbegin(); root != roots.rend(); ++root)
        pending.push_back(*root);

    std::unordered_set<void *> visited;
    visited.reserve((std::min)(maxNodes, std::size_t{8192}));
    while (!pending.empty() && result.nodes < maxNodes) {
        void *node = pending.back();
        pending.pop_back();
        if (!node || !visited.insert(node).second)
            continue;

        ++result.nodes;
        const char *text = api.getText(node);
        if (text && *text) {
            textSink(text);
            ++result.texts;
        }

        // Houdini's getNumChildNodes/getChildNode create lazy children before
        // returning them, so folded branches are followed through the model.
        int childCount = api.getChildCount(node);
        if (childCount < 0)
            childCount = 0;
        const std::size_t scheduled = pending.size();
        const std::size_t remaining = maxNodes - result.nodes;
        const std::size_t available =
            scheduled < remaining ? remaining - scheduled : 0;
        if (static_cast<std::size_t>(childCount) > available) {
            childCount = static_cast<int>(available);
            result.truncated = true;
        }
        for (int childIndex = childCount - 1; childIndex >= 0; --childIndex) {
            if (void *child = api.getChild(node, childIndex))
                pending.push_back(child);
        }
    }
    result.truncated = result.truncated || !pending.empty();
    return result;
}

} // namespace HoudiniChineseNativeTree
