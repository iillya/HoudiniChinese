#include "../../source/utf8_text.h"

#include <iostream>
#include <string>

namespace {

bool check(bool condition, const char *message) {
    if (!condition)
        std::cerr << "FAILED: " << message << '\n';
    return condition;
}

} // namespace

int main() {
    const QString text = QString::fromUtf8(
        "Curly \xE2\x80\x9Cquote\xE2\x80\x9D \xF0\x9F\x98\x80");
    const std::string utf8 = text.toUtf8().toStdString();
    const HoudiniChineseUtf8::Stats stats =
        HoudiniChineseUtf8::stats(text, 0, text.size());

    if (!check(stats.length == utf8.size(), "UTF-8 byte length matches Qt") ||
        !check(HoudiniChineseUtf8::equals(
                   text, 0, text.size(), utf8.data(), utf8.size()),
               "non-ASCII and supplementary text compares exactly") ||
        !check(!HoudiniChineseUtf8::equals(
                   text, 0, text.size(), "different", 9),
               "different UTF-8 text does not compare equal")) {
        return 1;
    }

    std::cout << "utf8_text_test: OK\n";
    return 0;
}
