#pragma once

#include <QtCore/QString>

namespace HoudiniChineseDisplayText {

struct LookupKey final {
    QString text;
    bool modified = false;
};

inline QString removeMnemonicMarkers(const QString &text) {
    if (!text.contains(QLatin1Char('&')))
        return text;
    QString result;
    result.reserve(text.size());
    for (qsizetype index = 0; index < text.size(); ++index) {
        if (text[index] != QLatin1Char('&')) {
            result += text[index];
            continue;
        }
        if (index + 1 < text.size() && text[index + 1] == QLatin1Char('&')) {
            result += QLatin1Char('&');
            ++index;
            continue;
        }
        const bool hasNext = index + 1 < text.size();
        const QChar next = hasNext ? text[index + 1] : QChar();
        const bool likelyMnemonic =
            hasNext && next.isLetterOrNumber() &&
            (index == 0 || text[index - 1].isSpace() || next.isLower());
        if (!likelyMnemonic)
            result += QLatin1Char('&');
    }
    return result;
}

inline LookupKey normalizedFallbackKey(const QString &trimmed) {
    LookupKey result{trimmed, false};
    if (result.text.endsWith(QLatin1Char('*'))) {
        result.text.chop(1);
        result.text = result.text.trimmed();
        result.modified = true;
    }
    result.text = removeMnemonicMarkers(result.text);
    return result;
}

inline QString preserveOuterWhitespace(const QString &source,
                                       const QString &replacement) {
    qsizetype begin = 0;
    qsizetype end = source.size();
    while (begin < end && source[begin].isSpace())
        ++begin;
    while (end > begin && source[end - 1].isSpace())
        --end;
    if (begin == 0 && end == source.size())
        return replacement;
    return source.left(begin) + replacement + source.mid(end);
}

} // namespace HoudiniChineseDisplayText
