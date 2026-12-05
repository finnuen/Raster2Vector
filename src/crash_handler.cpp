#include "crash_handler.h"
#include "common.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>

namespace r2v {
namespace {

const char * exception_name(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return "access violation";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return "illegal instruction";
        case EXCEPTION_STACK_OVERFLOW:        return "stack overflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "divide by zero";
        case 0xC000041Du:                     return "fatal exception in a user-mode callback";
        case 0xE06D7363u:                     return "C++ exception";
        default:                              return "unknown";
    }
}

LONG WINAPI on_crash(EXCEPTION_POINTERS * info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    logf("crash: %s (0x%08lx) at %p", exception_name(code), (unsigned long)code,
         info->ExceptionRecord->ExceptionAddress);
    logf("crash: image base %p (subtract this from the addresses below)",
         (void *)GetModuleHandleW(nullptr));

    if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        logf("crash: %s address %p",
             info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
             (void *)info->ExceptionRecord->ExceptionInformation[1]);
    }

    void * frames[32]{};
    const USHORT n = CaptureStackBackTrace(0, 32, frames, nullptr);
    for (USHORT i = 0; i < n; ++i) logf("crash:   #%u %p", i, frames[i]);

    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

void install_crash_handler() {
    SetUnhandledExceptionFilter(on_crash);
}

} // namespace r2v
