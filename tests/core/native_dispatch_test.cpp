#include "../../source/hooks/native_dispatch_hook.h"
#include <cassert>
#include <iostream>

namespace {
using Function = int (*)();
__declspec(noinline) int target() { return 41; }
__declspec(noinline) int replacement() { return 42; }

struct Page final {
    void **table = static_cast<void **>(VirtualAlloc(nullptr, 4096,
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    Page() {
        assert(table);
        table[0] = reinterpret_cast<void *>(&target);
        table[1] = nullptr; // Stop at the table boundary.
        DWORD previous = 0;
        assert(VirtualProtect(table, 4096, PAGE_READONLY, &previous));
    }
    ~Page() { assert(VirtualFree(table, 0, MEM_RELEASE)); }
    Page(const Page &) = delete;
    Page &operator=(const Page &) = delete;
};

// Reproduce a permission race after validation and before the atomic write.
// This is local fixture memory; the previous implementation raised an AV here.
struct RevokeDuringWrite final {
    static BOOL change(void *address, SIZE_T size, DWORD protection, DWORD *previous) {
        return VirtualProtect(address, size,
            protection == PAGE_READWRITE ? PAGE_NOACCESS : protection, previous);
    }
};
struct FailRestore final {
    static BOOL change(void *address, SIZE_T size, DWORD protection, DWORD *previous) {
        if (protection != PAGE_READWRITE) {
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        return VirtualProtect(address, size, protection, previous);
    }
};
} // namespace

int main() {
    using namespace HoudiniChineseDispatch;
    {
        Page page;
        Function original = nullptr;
        std::size_t patched = 0;
        DWORD restoreError = 0;
        assert(patchVtable(page.table, &target, &replacement, original, patched, &restoreError));
        assert(original && original() == 41 && patched == 1 && restoreError == 0);
        assert(reinterpret_cast<Function>(page.table[0])() == 42);
        MEMORY_BASIC_INFORMATION info{};
        assert(VirtualQuery(page.table, &info, sizeof(info)) == sizeof(info));
        assert(info.Protect == PAGE_READONLY);
        assert(patchVtable(page.table, &target, &replacement, original, patched));
        assert(patched == 1); // Repeat installation is idempotent.
    }
    {
        Page page;
        Function original = nullptr;
        std::size_t patched = 0;
        DWORD restoreError = 0;
        assert(!detail::patchVtableWithProtection<RevokeDuringWrite>(
            page.table, &target, &replacement, original, patched, &restoreError));
        assert(!original && !patched && !restoreError);
        assert(reinterpret_cast<Function>(page.table[0])() == 41);
    }
    {
        Page page;
        Function original = nullptr;
        std::size_t patched = 0;
        DWORD restoreError = 0;
        assert(detail::patchVtableWithProtection<FailRestore>(
            page.table, &target, &replacement, original, patched, &restoreError));
        assert(original && original() == 41 && patched == 1);
        assert(restoreError == ERROR_ACCESS_DENIED);
        assert(reinterpret_cast<Function>(page.table[0])() == 42);
    }
    std::cout << "PASS: native dispatch, idempotence, permission race and callable original after restore failure\n";
}
