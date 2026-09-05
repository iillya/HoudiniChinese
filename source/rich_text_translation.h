#pragma once

#include <QtCore/QChar>
#include <QtCore/QString>

namespace HoudiniChineseRichText {

inline qsizetype tagEnd(const QString &html, qsizetype start) {
    if (html.mid(start, 4) == QStringLiteral("<!--")) {
        const qsizetype commentEnd =
            html.indexOf(QStringLiteral("-->"), start + 4);
        return commentEnd < 0 ? -1 : commentEnd + 2;
    }
    if (html.mid(start, 9) == QStringLiteral("<![CDATA[")) {
        const qsizetype cdataEnd =
            html.indexOf(QStringLiteral("]]>"), start + 9);
        return cdataEnd < 0 ? -1 : cdataEnd + 2;
    }
    QChar quote;
    for (qsizetype index = start + 1; index < html.size(); ++index) {
        const QChar current = html.at(index);
        if (!quote.isNull()) {
            if (current == quote)
                quote = QChar();
            continue;
        }
        if (current == QLatin1Char('\'') || current == QLatin1Char('"')) {
            quote = current;
        } else if (current == QLatin1Char('>')) {
            return index;
        }
    }
    return -1;
}

struct TagInfo final {
    QString name;
    bool closing = false;
    bool selfClosing = false;
};

inline TagInfo parseTag(const QString &tag) {
    TagInfo result;
    if (tag.size() < 3 || tag.front() != QLatin1Char('<') ||
        tag.back() != QLatin1Char('>')) {
        return result;
    }

    qsizetype position = 1;
    while (position < tag.size() - 1 && tag.at(position).isSpace())
        ++position;
    if (position < tag.size() - 1 && tag.at(position) == QLatin1Char('/')) {
        result.closing = true;
        ++position;
        while (position < tag.size() - 1 && tag.at(position).isSpace())
            ++position;
    }
    if (position >= tag.size() - 1 || tag.at(position) == QLatin1Char('!') ||
        tag.at(position) == QLatin1Char('?')) {
        return result;
    }

    const qsizetype nameStart = position;
    while (position < tag.size() - 1) {
        const QChar value = tag.at(position);
        if (!(value.isLetterOrNumber() || value == QLatin1Char(':') ||
              value == QLatin1Char('_') || value == QLatin1Char('-'))) {
            break;
        }
        ++position;
    }
    if (position == nameStart)
        return result;
    result.name = tag.mid(nameStart, position - nameStart).toLower();

    qsizetype tail = tag.size() - 2;
    while (tail > position && tag.at(tail).isSpace())
        --tail;
    result.selfClosing = !result.closing && tag.at(tail) == QLatin1Char('/');
    return result;
}

// Replaces only complete text nodes. Markup, attributes and raw style/script
// bodies remain byte-for-byte equivalent in the returned QString. An empty
// result means no text node changed or the markup was incomplete.
template <typename Translate>
QString translateTextNodes(const QString &source, Translate &&translate) {
    QString result;
    result.reserve(source.size());
    bool changed = false;
    QString rawTextElement;
    qsizetype cursor = 0;
    while (cursor < source.size()) {
        if (!rawTextElement.isEmpty()) {
            qsizetype closeStart = cursor;
            for (;;) {
                closeStart = source.indexOf(QStringLiteral("</"), closeStart,
                                            Qt::CaseInsensitive);
                if (closeStart < 0)
                    return {};
                const qsizetype closeEnd = tagEnd(source, closeStart);
                if (closeEnd < 0)
                    return {};
                const TagInfo closeInfo =
                    parseTag(source.mid(closeStart, closeEnd - closeStart + 1));
                if (closeInfo.closing && closeInfo.name == rawTextElement) {
                    result.append(source.constData() + cursor,
                                  closeEnd - cursor + 1);
                    cursor = closeEnd + 1;
                    rawTextElement.clear();
                    break;
                }
                closeStart = closeEnd + 1;
            }
            continue;
        }
        if (source.at(cursor) == QLatin1Char('<')) {
            const qsizetype end = tagEnd(source, cursor);
            if (end < 0)
                return {};
            const QString tag = source.mid(cursor, end - cursor + 1);
            const TagInfo info = parseTag(tag);
            if (!info.closing && !info.selfClosing &&
                (info.name == QStringLiteral("style") ||
                 info.name == QStringLiteral("script"))) {
                rawTextElement = info.name;
            }
            result.append(tag);
            cursor = end + 1;
            continue;
        }

        qsizetype textEnd = source.indexOf(QLatin1Char('<'), cursor);
        if (textEnd < 0)
            textEnd = source.size();
        const QString text = source.mid(cursor, textEnd - cursor);
        const QString translated = translate(text);
        if (!translated.isEmpty() && translated != text) {
            // The callback returns a dictionary's plain text, not trusted
            // markup. Comparison signs and ampersands must remain visible.
            result.append(translated.toHtmlEscaped());
            changed = true;
        } else {
            result.append(text);
        }
        cursor = textEnd;
    }
    if (!rawTextElement.isEmpty())
        return {};
    return changed ? result : QString();
}

} // namespace HoudiniChineseRichText
