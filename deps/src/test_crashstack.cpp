// test_crashstack.cpp -- compiled into the TEST library only (gmtvtk_test, Windows; deps/CMakeLists.txt).
//
// A CRASH IN THE GUI TIER PRINTS ITS WHOLE NATIVE STACK. Julia's own handler names only the faulting
// frame ("QWidget::windowHandle at Qt6Widgets.dll"), which says nothing about who called it. A
// first-chance vectored handler walks the stack and names every frame through the PDBs beside the DLLs
// (dbghelp), then lets the exception go on to Julia's handler. Its own translation unit: <windows.h>
// cannot meet the viewer's single TU, which declares the few Win32 calls it makes by hand.
// dbghelp is loaded only WHEN a crash happens: linked in, it is mapped at start-up and moves every
// later allocation, which is enough to hide the use-after-free this exists to catch.
// test/runtests.jl switches it on for every GUI run.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#include <cstring>

static const char *moduleOf(const void *addr, char *buf, DWORD cap) {
	HMODULE hm = nullptr;
	buf[0] = '\0';
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        static_cast<LPCSTR>(addr), &hm))
		return nullptr;
	GetModuleFileNameA(hm, buf, cap);
	const char *b = std::strrchr(buf, '\\');
	return b ? b + 1 : buf;
}

using SymSetOptionsFn = DWORD(WINAPI *)(DWORD);
using SymInitializeFn = BOOL(WINAPI *)(HANDLE, PCSTR, BOOL);
using StackWalk64Fn = BOOL(WINAPI *)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64, PVOID, PREAD_PROCESS_MEMORY_ROUTINE64,
                                      PFUNCTION_TABLE_ACCESS_ROUTINE64, PGET_MODULE_BASE_ROUTINE64,
                                      PTRANSLATE_ADDRESS_ROUTINE64);
using SymFromAddrFn = BOOL(WINAPI *)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
using SymGetLineFromAddr64Fn = BOOL(WINAPI *)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINE64);

static LONG CALLBACK crashStackHandler(EXCEPTION_POINTERS *ep) {
	if (!ep || !ep->ExceptionRecord || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
		return EXCEPTION_CONTINUE_SEARCH;
	// Julia raises access violations ON PURPOSE (GC safepoints, in JIT code or libjulia): only a fault in
	// a loaded module that is not Julia's own is a crash worth a stack.
	char fmod[MAX_PATH];
	const char *fb = moduleOf(ep->ExceptionRecord->ExceptionAddress, fmod, MAX_PATH);
	if (!fb || _strnicmp(fb, "libjulia", 8) == 0 || _strnicmp(fb, "sys.", 4) == 0)
		return EXCEPTION_CONTINUE_SEARCH;
	static bool busy = false;
	if (busy)
		return EXCEPTION_CONTINUE_SEARCH;
	busy = true;
	HMODULE dh = LoadLibraryA("dbghelp.dll");
	auto symSetOptions = dh ? reinterpret_cast<SymSetOptionsFn>(GetProcAddress(dh, "SymSetOptions")) : nullptr;
	auto symInitialize = dh ? reinterpret_cast<SymInitializeFn>(GetProcAddress(dh, "SymInitialize")) : nullptr;
	auto stackWalk = dh ? reinterpret_cast<StackWalk64Fn>(GetProcAddress(dh, "StackWalk64")) : nullptr;
	auto symFromAddr = dh ? reinterpret_cast<SymFromAddrFn>(GetProcAddress(dh, "SymFromAddr")) : nullptr;
	auto symLine = dh ? reinterpret_cast<SymGetLineFromAddr64Fn>(GetProcAddress(dh, "SymGetLineFromAddr64")) : nullptr;
	auto fnTable = dh ? reinterpret_cast<PFUNCTION_TABLE_ACCESS_ROUTINE64>(GetProcAddress(dh, "SymFunctionTableAccess64")) : nullptr;
	auto modBase = dh ? reinterpret_cast<PGET_MODULE_BASE_ROUTINE64>(GetProcAddress(dh, "SymGetModuleBase64")) : nullptr;
	std::fprintf(stderr, "\n[test] ACCESS VIOLATION in %s, native stack:\n", fb);
	if (!symSetOptions || !symInitialize || !stackWalk || !symFromAddr || !symLine || !fnTable || !modBase) {
		std::fprintf(stderr, "  (dbghelp.dll not available)\n");
		std::fflush(stderr);
		busy = false;
		return EXCEPTION_CONTINUE_SEARCH;
	}
	HANDLE proc = GetCurrentProcess();
	symSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
	// the PDBs sit beside the DLLs in deps/build, which is where this DLL itself lives
	char here[MAX_PATH];
	moduleOf(reinterpret_cast<const void *>(&crashStackHandler), here, MAX_PATH);
	if (char *slash = std::strrchr(here, '\\'))
		*slash = '\0';
	symInitialize(proc, here, TRUE);
	CONTEXT ctx = *ep->ContextRecord;
	STACKFRAME64 sf = {};
	sf.AddrPC.Offset = ctx.Rip;    sf.AddrPC.Mode = AddrModeFlat;
	sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
	sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
	alignas(SYMBOL_INFO) char symbuf[sizeof(SYMBOL_INFO) + 512];
	for (int i = 0; i < 64; ++i) {
		if (!stackWalk(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &sf, &ctx, nullptr, fnTable, modBase, nullptr) ||
		    !sf.AddrPC.Offset)
			break;
		const DWORD64 pc = sf.AddrPC.Offset;
		char mod[MAX_PATH];
		const char *mb = moduleOf(reinterpret_cast<const void *>(pc), mod, MAX_PATH);
		auto *si = reinterpret_cast<SYMBOL_INFO *>(symbuf);
		si->SizeOfStruct = sizeof(SYMBOL_INFO);
		si->MaxNameLen = 511;
		DWORD64 disp = 0;
		const bool hasSym = symFromAddr(proc, pc, &disp, si) != 0;
		IMAGEHLP_LINE64 ln = {};
		ln.SizeOfStruct = sizeof(ln);
		DWORD ldisp = 0;
		const bool hasLine = symLine(proc, pc, &ldisp, &ln) != 0;
		HMODULE hm = nullptr;
		GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		                   reinterpret_cast<LPCSTR>(pc), &hm);
		std::fprintf(stderr, "  #%02d %s+0x%llx %s+0x%llx", i, mb ? mb : "?",
		             (unsigned long long)(pc - reinterpret_cast<DWORD64>(hm)), hasSym ? si->Name : "?",
		             (unsigned long long)disp);
		if (hasLine)
			std::fprintf(stderr, "  %s:%lu", ln.FileName, ln.LineNumber);
		std::fprintf(stderr, "\n");
	}
	std::fflush(stderr);
	busy = false;
	return EXCEPTION_CONTINUE_SEARCH;
}

extern "C" __declspec(dllexport) int gmtvtk_crash_stack_test(int on) {
	static PVOID h = nullptr;
	if (on && !h)
		h = AddVectoredExceptionHandler(1, crashStackHandler);
	else if (!on && h) {
		RemoveVectoredExceptionHandler(h);
		h = nullptr;
	}
	return h ? 1 : 0;
}
