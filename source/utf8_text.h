#pragma once

#include <QtCore/QString>

#include <cstddef>
#include <cstdint>

namespace HoudiniChineseUtf8 {

constexpr uint64_t kFnvOffset = 1469598103934665603ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

inline uint32_t nextCodePoint(const QString &text, qsizetype &index,
                              qsizetype end) noexcept {
    const uint16_t first = text.at(index++).unicode();
    if (first >= 0xD800 && first <= 0xDBFF && index < end) {
        const uint16_t second = text.at(index).unicode();
        if (second >= 0xDC00 && second <= 0xDFFF) {
            ++index;
            return 0x10000U +
                   ((static_cast<uint32_t>(first) - 0xD800U) << 10U) +
                   (static_cast<uint32_t>(second) - 0xDC00U);
        }
    }
    if (first >= 0xD800 && first <= 0xDFFF)
        return 0xFFFDU;
    return first;
}

template <typename Consumer>
inline void forEachCodePoint(const QString &text, qsizetype begin,
                             qsizetype end, Consumer consume) noexcept {
    qsizetype index = begin;
    while (index < end)
        consume(nextCodePoint(text, index, end));
}

template <typename Consumer>
inline void forEachByte(const QString &text, qsizetype begin, qsizetype end,
                        Consumer consume) noexcept {
    forEachCodePoint(text, begin, end, [&consume](uint32_t value) {
        if (value <= 0x7F) {
            consume(static_cast<unsigned char>(value));
        } else if (value <= 0x7FF) {
            consume(static_cast<unsigned char>(0xC0U | (value >> 6U)));
            consume(static_cast<unsigned char>(0x80U | (value & 0x3FU)));
        } else if (value <= 0xFFFF) {
            consume(static_cast<unsigned char>(0xE0U | (value >> 12U)));
            consume(
                static_cast<unsigned char>(0x80U | ((value >> 6U) & 0x3FU)));
            consume(static_cast<unsigned char>(0x80U | (value & 0x3FU)));
        } else {
            consume(static_cast<unsigned char>(0xF0U | (value >> 18U)));
            consume(
                static_cast<unsigned char>(0x80U | ((value >> 12U) & 0x3FU)));
            consume(
                static_cast<unsigned char>(0x80U | ((value >> 6U) & 0x3FU)));
            consume(static_cast<unsigned char>(0x80U | (value & 0x3FU)));
        }
    });
}

struct Stats final {
    uint64_t hash = kFnvOffset;
    uint32_t length = 0;
};

inline Stats stats(const QString &text, qsizetype begin,
                   qsizetype end) noexcept {
    Stats result;
    forEachByte(text, begin, end, [&result](unsigned char value) {
        result.hash ^= value;
        result.hash *= kFnvPrime;
        ++result.length;
    });
    return result;
}

inline bool equals(const QString &text, qsizetype begin, qsizetype end,
                   const char *utf8, size_t utf8Length) noexcept {
    size_t position = 0;
    bool equal = true;
    forEachByte(text, begin, end,
                [utf8, utf8Length, &position, &equal](unsigned char value) {
                    if (position >= utf8Length ||
                        static_cast<unsigned char>(utf8[position]) != value) {
                        equal = false;
                    }
                    ++position;
                });
    return equal && position == utf8Length;
}

} // namespace HoudiniChineseUtf8
