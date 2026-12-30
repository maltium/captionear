// Lets the program start without vulkan-1.dll, which comes with the drivers of
// graphics cards. It is loaded when first used; this takes over if that fails.
// ggml then finds no Vulkan and works on the processor.
#include <windows.h>
// After windows.h, which it builds on.
#include <delayimp.h>

namespace {

/// Takes the place of every function. The one ggml calls first looks up the
/// others, and this says it can't find them.
void* WINAPI nothing() { return nullptr; }

FARPROC WINAPI on_failure(unsigned event, DelayLoadInfo* info) {
    if (_stricmp(info->szDll, "vulkan-1.dll") != 0) return nullptr;
    if (event == dliFailLoadLib) return reinterpret_cast<FARPROC>(GetModuleHandleW(nullptr));  // any will do
    if (event == dliFailGetProc) return reinterpret_cast<FARPROC>(&nothing);
    return nullptr;
}

}  // namespace

extern "C" const PfnDliHook __pfnDliFailureHook2 = on_failure;
