#include "../../source/runtime_compatibility.h"

#include <cassert>
#include <iostream>

int main() {
    using namespace HoudiniChineseCompatibility;

    assert(isSupportedRelease(20, 5));
    assert(isSupportedRelease(21, 0));
    assert(isSupportedRelease(22, 0));
    assert(!isSupportedRelease(20, 0));
    assert(!isSupportedRelease(22, 5));
    assert(!isSupportedRelease(23, 0));

    assert(isMatchingHdkApi(22000368u, 22000368u));
    assert(!isMatchingHdkApi(22000368u, 21000000u));
    assert(!isMatchingHdkApi(0u, 0u));
    assert(isQt6Major(6));
    assert(!isQt6Major(5));

    std::cout << "runtime_compatibility_test: OK\n";
    return 0;
}
