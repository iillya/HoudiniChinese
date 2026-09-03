#include "../../source/translation_lookup_cache.h"

#include <cassert>
#include <iostream>

int main() {
    HoudiniChineseLookupCache::DirectMapped<4> cache;
    int resolutions = 0;

    const auto resolveHello = [&] {
        ++resolutions;
        return QStringLiteral("你好");
    };
    assert(cache.lookup(QStringLiteral("Hello"), resolveHello) ==
           QStringLiteral("你好"));
    assert(cache.lookup(QStringLiteral("Hello"), resolveHello) ==
           QStringLiteral("你好"));
    assert(resolutions == 1);

    const auto resolveMissing = [&] {
        ++resolutions;
        return QString{};
    };
    assert(cache.lookup(QStringLiteral("Missing"), resolveMissing).isEmpty());
    assert(cache.lookup(QStringLiteral("Missing"), resolveMissing).isEmpty());
    assert(resolutions == 2);

    cache.clear();
    assert(cache.lookup(QStringLiteral("Hello"), resolveHello) ==
           QStringLiteral("你好"));
    assert(resolutions == 3);

    std::cout << "translation_lookup_cache_test: OK\n";
    return 0;
}
