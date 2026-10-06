#include "../../source/hooks/hook_lifecycle.h"

#include <cassert>
#include <iostream>

int main() {
    using namespace HoudiniChineseCompatibility;

    assert(isQt6Major(6));
    assert(!isQt6Major(5));
    assert(hasCoreQtCapabilities(true, true, true));
    assert(!hasCoreQtCapabilities(true, true, false));
    assert(isCompatibleRuntime(6, "6.8.3", "6.8.3", true,
                                true, true));
    assert(!isCompatibleRuntime(5, "6.8.3", "6.8.3", true,
                                true, true));
    assert(!isCompatibleRuntime(6, "6.8.3", "6.8.2", true,
                                true, true));
    assert(!isCompatibleRuntime(6, "6.8.3", "6.8.3", true,
                                false, true));

    using namespace HoudiniChineseEngine;
    assert(isCompatibleQtRuntime("6.5.3", "6.5.3"));
    assert(isCompatibleQtRuntime("6.5.3", "6.8.3"));
    assert(isCompatibleQtRuntime("6.5.3", "6.9.0"));
    assert(!isCompatibleQtRuntime("6.5.3", "6.4.3"));
    assert(!isCompatibleQtRuntime("6.5.3", "6.5.2"));
    assert(!isCompatibleQtRuntime("6.5.3", "5.15.2"));
    for (auto invalid : {"", "6.5", "6.5.3-beta", "6.5.3.0", "6.x.3", "65536.1.1"})
        assert(!parseQtVersion(invalid).valid);
    Identity engine;
    engine.hdk = 22000368; engine.qtMajor = 6; engine.qtMinor = 5; engine.qtPatch = 3;
    engine.houdiniMajor = 22; engine.houdiniBuild = 368;
    Identity host = engine;
    host.qtMinor = 8;
    assert(matches(engine, host) && hasMatchingHdkObjects(engine, host));
    host.houdiniMajor = 21; // An HDK number alone cannot authorize object layouts.
    assert(matches(engine, host) && !hasMatchingHdkObjects(engine, host));
    host = engine; host.qtMinor = 8;
    host.hdk = 22000400; host.houdiniBuild = 500;
    assert(matches(engine, host) && !hasMatchingHdkObjects(engine, host));
    host.hdk = 21000000; host.houdiniMajor = 21; host.qtMinor = 5;
    assert(matches(engine, host) && !hasMatchingHdkObjects(engine, host));
    host.hdk = 0;
    assert(matches(engine, host) && !hasMatchingHdkObjects(engine, host));
    host.qtMinor = 4;
    assert(!matches(engine, host));
    host = engine; host.qtMajor = 5;
    assert(!matches(engine, host));
    host = engine; host.machine = 0x14c;
    assert(!matches(engine, host));
    host = engine; host.protocol = 1;
    assert(!matches(engine, host));
    host = engine; host.qtMinor = 65536;
    assert(!matches(engine, host));
    host = engine; host.houdiniPatch = 1;
    assert(!matches(engine, host));
    engine.houdiniPatch = host.houdiniPatch;
    assert(matches(engine, host));
    ++host.houdiniBuild;
    assert(!matches(engine, host));

    std::cout << "runtime_compatibility_test: OK\n";
    return 0;
}
