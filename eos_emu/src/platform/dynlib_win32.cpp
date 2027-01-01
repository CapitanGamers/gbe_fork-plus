#include "platform/dynlib.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <windows.h>

namespace eosr {
namespace platform {

dynamic_library::dynamic_library() : handle_(0) {
}

dynamic_library::~dynamic_library() {
    close();
}

bool dynamic_library::open(const char* path) {
    close();
    if (path == 0) {
        return false;
    }
    handle_ = LoadLibraryA(path);
    if (handle_ == 0) {
        // Fall back to the bare file name, which searches the loading executable's directory.
        const char* base = path;
        for (const char* p = path; *p != '\0'; p++) {
            if (*p == '/' || *p == '\\') {
                base = p + 1;
            }
        }
        if (base != path) {
            handle_ = LoadLibraryA(base);
        }
    }
    return handle_ != 0;
}

void dynamic_library::close() {
    if (handle_ != 0) {
        FreeLibrary(reinterpret_cast<HMODULE>(handle_));
        handle_ = 0;
    }
}

void* dynamic_library::symbol(const char* name) {
    if (handle_ == 0 || name == 0 || name[0] == '\0') {
        return 0;
    }
    HMODULE mod = reinterpret_cast<HMODULE>(handle_);
    FARPROC proc = GetProcAddress(mod, name);
#if defined(_M_IX86) || defined(__i386__)
    if (proc == 0 && name[0] != '_') {
        // Official 32-bit EOSSDK-Win32-Shipping.dll uses __stdcall decoration (_EOS_Foo@N).
        char buf[256];
        for (unsigned bytes = 0; bytes <= 96 && proc == 0; bytes += 4) {
            int n = std::snprintf(buf, sizeof(buf), "_%s@%u", name, bytes);
            if (n > 0 && static_cast<size_t>(n) < sizeof(buf)) {
                proc = GetProcAddress(mod, buf);
            }
        }
    }
#endif
    return reinterpret_cast<void*>(proc);
}

} // namespace platform
} // namespace eosr
