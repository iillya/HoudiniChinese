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

    // One slot makes replacement deterministic without depending on Qt's hash.
    HoudiniChineseLookupCache::DirectMapped<1> bounded;
    int boundedResolutions = 0;
    const auto countResolve = [&] {
        ++boundedResolutions;
        return QStringLiteral("cached");
    };
    bounded.lookup(QStringLiteral("small"), countResolve);
    const QString large(HoudiniChineseLookupCache::kMaximumCachedTextLength + 1,
                        QLatin1Char('x'));
    assert(bounded.lookup(large, countResolve) == QStringLiteral("cached"));
    assert(bounded.lookup(large, countResolve) == QStringLiteral("cached"));
    assert(boundedResolutions == 3);
    bounded.lookup(QStringLiteral("small"), countResolve);
    assert(boundedResolutions == 3);
    const auto largeResolve = [&] {
        ++boundedResolutions;
        return large;
    };
    assert(bounded.lookup(QStringLiteral("large result"), largeResolve) == large);
    assert(bounded.lookup(QStringLiteral("large result"), largeResolve) == large);
    assert(boundedResolutions == 5);

    HoudiniChineseLookupCache::DirectMapped<1> borrowed;
    QChar inputBuffer[] = {QLatin1Char('k'), QLatin1Char('e'), QLatin1Char('y')};
    QChar outputBuffer[] = {QLatin1Char('v'), QLatin1Char('a'), QLatin1Char('l')};
    const QString input = QString::fromRawData(inputBuffer, 3);
    borrowed.lookup(input, [&] { return QString::fromRawData(outputBuffer, 3); });
    inputBuffer[0] = QLatin1Char('x');
    outputBuffer[0] = QLatin1Char('x');
    int unexpectedResolutions = 0;
    assert(borrowed.lookup(QStringLiteral("key"), [&] {
               ++unexpectedResolutions;
               return QStringLiteral("unexpected");
           }) == QStringLiteral("val"));
    assert(unexpectedResolutions == 0);

    assert(borrowed.lookup(QStringLiteral("collision"), [] {
               return QStringLiteral("other");
           }) == QStringLiteral("other"));
    assert(borrowed.lookup(QStringLiteral("key"), [] {
               return QStringLiteral("resolved again");
           }) == QStringLiteral("resolved again"));

    std::cout << "translation_lookup_cache_test: OK\n";
    return 0;
}
