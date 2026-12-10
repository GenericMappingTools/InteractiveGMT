// crashreport.cpp -- what a crash on a USER'S machine leaves behind (Windows). Own translation unit:
// it needs <windows.h>, which cannot meet the viewer's single TU (gmtvtk.cpp).
//
// Three things, all written into ONE session folder the host names (src/crashreport.jl):
//
//   trail.txt  the last TRAIL_SLOTS user actions (clicks, menus, dialogs, Qt errors), a ring in a
//              MEMORY-MAPPED file. Every write is a memcpy into the page cache, and the system writes
//              those pages to disk even when the process dies a death no handler sees (heap
//              corruption, __fastfail): the trail survives every kind of crash.
//   stack.txt  the faulting thread's native stack, module+offset per frame (user machines have no
//              PDBs; offsets are matched to the release DLL's PDB here), plus the module list.
//   crash.dmp  a minidump of the process at the fault.
//
// The catcher is a FIRST vectored handler: it runs before Julia's own (which prints a banner and calls
// jl_exit(1) on a Julia thread, so a filter behind it never runs) and on threads Julia does not know
// (Qt, VTK, TBB, GDAL workers). A first-chance exception may still be handled further on, so this
// writes once per process and DECIDES NOTHING: the host keeps the folder only if the process then exits
// with a non-zero code. Faults in Julia's own code and JIT frames are Julia's business (GC safepoints
// raise access violations ON PURPOSE) and are skipped. Cost while nothing crashes: none.

#include <cstdio>
#include <cstring>
#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <winevt.h>
#include <psapi.h>

static wchar_t g_dir[MAX_PATH] = L"";

// Set while THIS thread is inside the catcher: a fault raised by the catcher's own work (a trail page
// that cannot be read back, see igmt_trail_add) is then left to that work's own __except, never caught
// again by the catcher it happened in.
static thread_local bool t_inCatch = false;

// --------------------------------------------------------------------------------------- trail
static const int  TRAIL_SLOTS = 200;
static const int  TRAIL_SLOT  = 256;           // bytes per line, '\n' included
static char         *g_trail = nullptr;
static volatile LONG g_trailSeq = 0;

static void wpath(wchar_t *out, size_t cap, const wchar_t *name) {
	_snwprintf(out, cap, L"%ls\\%ls", g_dir, name);
	out[cap - 1] = 0;
}

static bool trailOpen() {
	wchar_t p[MAX_PATH];
	wpath(p, MAX_PATH, L"trail.txt");
	HANDLE f = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                       nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) return false;
	const DWORD size = TRAIL_SLOTS * TRAIL_SLOT;
	HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, size, nullptr);
	CloseHandle(f);                            // the mapping keeps the file
	if (!m) return false;
	g_trail = static_cast<char *>(MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, size));
	CloseHandle(m);                            // the view keeps the mapping
	if (!g_trail) return false;
	for (int i = 0; i < TRAIL_SLOTS; ++i) {    // blank lines until written: the file reads as text
		std::memset(g_trail + i * TRAIL_SLOT, ' ', TRAIL_SLOT - 1);
		g_trail[i * TRAIL_SLOT + TRAIL_SLOT - 1] = '\n';
	}
	return true;
}

// One line: "<seq> <hh:mm:ss.mmm> <text>". The host sorts by seq. Any thread may call it.
extern "C" void igmt_trail_add(const char *text) {
	if (!g_trail || !text) return;
	const LONG seq = InterlockedIncrement(&g_trailSeq);
	SYSTEMTIME t;
	GetLocalTime(&t);
	char line[TRAIL_SLOT];
	int n = std::snprintf(line, sizeof(line), "%ld %02d:%02d:%02d.%03d %s", (long)seq, t.wHour, t.wMinute, t.wSecond,
	                      t.wMilliseconds, text);
	if (n < 0) return;
	if (n > TRAIL_SLOT - 1) n = TRAIL_SLOT - 1;
	for (int i = 0; i < n; ++i)
		if (line[i] == '\n' || line[i] == '\r') line[i] = ' ';
	char *slot = g_trail + ((seq - 1) % TRAIL_SLOTS) * TRAIL_SLOT;
	// The trail is a mapped FILE: when its folder is on a share that stopped answering, touching a page
	// Windows had dropped raises EXCEPTION_IN_PAGE_ERROR. A trail line is never worth the process.
	__try {
		std::memset(slot, ' ', TRAIL_SLOT - 1);
		std::memcpy(slot, line, n);
	}
	__except(GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
	}
}

// ---------------------------------------------------------------------------------- the catcher
using MiniDumpWriteDumpFn     = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                               PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
using SymSetOptionsFn         = DWORD(WINAPI *)(DWORD);
using SymInitializeFn         = BOOL(WINAPI *)(HANDLE, PCSTR, BOOL);
using StackWalk64Fn           = BOOL(WINAPI *)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64, PVOID, PREAD_PROCESS_MEMORY_ROUTINE64,
                                               PFUNCTION_TABLE_ACCESS_ROUTINE64, PGET_MODULE_BASE_ROUTINE64,
                                               PTRANSLATE_ADDRESS_ROUTINE64);
using SymFromAddrFn           = BOOL(WINAPI *)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);

static const char *moduleOf(DWORD64 addr, char *buf, DWORD cap, DWORD64 *base) {
	HMODULE hm = nullptr;
	buf[0] = '\0';
	if (base) *base = 0;
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        reinterpret_cast<LPCSTR>(addr), &hm))
		return nullptr;
	GetModuleFileNameA(hm, buf, cap);
	if (base) *base = reinterpret_cast<DWORD64>(hm);
	const char *b = std::strrchr(buf, '\\');
	return b ? b + 1 : buf;
}

// The PE header's link time stamp: names the exact build of a module, which is what matches a PDB.
static DWORD moduleStamp(DWORD64 base) {
	if (!base) return 0;
	auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
	auto *nt  = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	return nt->FileHeader.TimeDateStamp;
}

struct CrashJob {
	EXCEPTION_POINTERS *ep;
	DWORD               tid;
	HANDLE              thread;
};

static const char *codeName(DWORD c) {
	switch (c) {
		case EXCEPTION_ACCESS_VIOLATION:      return "ACCESS_VIOLATION";
		case EXCEPTION_ILLEGAL_INSTRUCTION:   return "ILLEGAL_INSTRUCTION";
		case EXCEPTION_PRIV_INSTRUCTION:      return "PRIV_INSTRUCTION";
		case EXCEPTION_IN_PAGE_ERROR:         return "IN_PAGE_ERROR";
		case EXCEPTION_STACK_OVERFLOW:        return "STACK_OVERFLOW";
		case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "INT_DIVIDE_BY_ZERO";
		case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "ARRAY_BOUNDS_EXCEEDED";
		default:                              return "?";
	}
}

static BOOL CALLBACK listModule(PCSTR name, DWORD64 base, ULONG size, PVOID ctx) {
	std::fprintf(static_cast<FILE *>(ctx), "  %016llx %8lx %08lx %s\n", (unsigned long long)base, (unsigned long)size,
	             (unsigned long)moduleStamp(base), name);
	return TRUE;
}
using EnumLoadedModules64Fn = BOOL(WINAPI *)(HANDLE, PENUMLOADED_MODULES_CALLBACK64, PVOID);

// ------------------------------------------------------------------ a page that cannot be read back
// EXCEPTION_IN_PAGE_ERROR is not a bug in the code that faulted: Windows had dropped a page of a MAPPED
// FILE (a DLL's code, a memory-mapped data file) from memory and could not read it back from where the
// file lies. On a network share that stopped answering (crash report 2026-12-10: Qt6Core.dll on a lab's
// roaming-profile share, five idle minutes, then a click) the very next instruction kills the process.
// The page may well be readable again a moment later, and re-running the faulting instruction is exactly
// how Windows reads it: so the catcher RETRIES — quietly for a moment, then by asking the user, who can
// wait for the network and press Retry, or choose to quit. Only then is it a crash (and reported as one).
static const char *ntStatusName(ULONG_PTR st) {
	switch ((DWORD)st) {
		case 0xC000020C: return "STATUS_CONNECTION_DISCONNECTED";
		case 0xC000020D: return "STATUS_CONNECTION_RESET";
		case 0xC00000C9: return "STATUS_NETWORK_NAME_DELETED";
		case 0xC000013C: return "STATUS_REMOTE_DISCONNECT";
		case 0xC00000B5: return "STATUS_IO_TIMEOUT";
		case 0xC00000BE: return "STATUS_BAD_NETWORK_PATH";
		case 0xC00000CC: return "STATUS_BAD_NETWORK_NAME";
		case 0xC000009D: return "STATUS_DEVICE_NOT_CONNECTED";
		case 0xC0000185: return "STATUS_IO_DEVICE_ERROR";
		case 0xC000009C: return "STATUS_DEVICE_DATA_ERROR";
		case 0xC000000E: return "STATUS_NO_SUCH_DEVICE";
		case 0xC0000022: return "STATUS_ACCESS_DENIED";
		default:         return "";
	}
}

// The file the page belongs to: a module's own path for a DLL/EXE (\\server\share\... when it was loaded
// from there), else the mapped file's device path with \Device\Mup\ turned back into \\.
static void pageFileOf(ULONG_PTR addr, wchar_t *out, DWORD cap) {
	out[0] = 0;
	HMODULE hm = nullptr;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                       reinterpret_cast<LPCWSTR>(addr), &hm) && GetModuleFileNameW(hm, out, cap))
		return;
	wchar_t dev[MAX_PATH];
	if (!K32GetMappedFileNameW(GetCurrentProcess(), reinterpret_cast<LPVOID>(addr), dev, MAX_PATH)) {
		_snwprintf(out, cap, L"(a mapped file at 0x%llx)", (unsigned long long)addr);
		out[cap - 1] = 0;
		return;
	}
	const wchar_t *mup = L"\\Device\\Mup\\";
	const size_t nm = wcslen(mup);
	if (_wcsnicmp(dev, mup, nm) == 0) _snwprintf(out, cap, L"\\\\%ls", dev + nm);
	else                              _snwprintf(out, cap, L"%ls", dev);
	out[cap - 1] = 0;
}

struct InPageAsk {
	wchar_t text[2048];
	int     answer;
};

// The question runs on a thread of its own, with no window of the app's: a message box on the faulting
// thread would pump THAT thread's messages, re-entering Qt (or whatever faulted) half-way through the
// function that faulted. The faulting thread just waits; the app's windows stay frozen meanwhile, and
// the box, topmost, says why.
static DWORD WINAPI inPageAskThread(LPVOID p) {
	auto *a = static_cast<InPageAsk *>(p);
	a->answer = MessageBoxW(nullptr, a->text, L"i'GMT \x2014 a file it runs from stopped answering",
	                        MB_RETRYCANCEL | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
	return 0;
}

static volatile LONG g_inPageAsking = 0;   // a question is on screen (one at a time, for every thread)
static volatile LONG g_inPageGiveUp = 0;   // the user chose to quit: every thread's fault is then a crash
static const DWORD   IN_PAGE_QUIET_MS = 1500;   // quiet retries before asking: a share hiccup answers in that

// EXCEPTION_CONTINUE_EXECUTION = run the faulting instruction again (Windows retries the read);
// EXCEPTION_CONTINUE_SEARCH = give up, it is a crash.
static LONG inPageRecover(const EXCEPTION_RECORD *er) {
	if (g_inPageGiveUp) return EXCEPTION_CONTINUE_SEARCH;
	const ULONG_PTR addr = er->NumberParameters >= 2 ? er->ExceptionInformation[1] : 0;
	const ULONG_PTR st   = er->NumberParameters >= 3 ? er->ExceptionInformation[2] : 0;
	// Per thread: the same page failing again and again since `t0` is one episode.
	static thread_local ULONG_PTR lastPage = 0;
	static thread_local DWORD     t0 = 0;
	const DWORD now = GetTickCount();
	const ULONG_PTR page = addr & ~static_cast<ULONG_PTR>(0xfff);
	if (page != lastPage || now - t0 > 60000) {
		lastPage = page;
		t0 = now;
	}
	if (now - t0 < IN_PAGE_QUIET_MS) {
		Sleep(100);
		return EXCEPTION_CONTINUE_EXECUTION;
	}
	if (InterlockedCompareExchange(&g_inPageAsking, 1, 0) != 0) {    // another thread is asking: wait with it
		Sleep(200);
		return g_inPageGiveUp ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_CONTINUE_EXECUTION;
	}
	static InPageAsk ask;
	wchar_t file[MAX_PATH];
	pageFileOf(addr, file, MAX_PATH);
	const char *sn = ntStatusName(st);
	_snwprintf(ask.text, 2048,
	           L"i'GMT could not read part of a file it is running from:\n\n%ls\n\n"
	           L"Windows: status 0x%08lX %hs\n\n"
	           L"The disk or network folder that holds it did not answer. Nothing is lost yet: when the "
	           L"network is back, press Retry and i'GMT carries on where it was.\n\n"
	           L"Cancel closes i'GMT.\n\n"
	           L"This happens when i'GMT (or its depot folder) is installed on a network share. Installed "
	           L"on a local disk, it cannot happen.",
	           file, (unsigned long)st, sn);
	ask.text[2047] = 0;
	ask.answer = IDCANCEL;
	if (HANDLE t = CreateThread(nullptr, 1 << 16, inPageAskThread, &ask, 0, nullptr)) {
		WaitForSingleObject(t, INFINITE);
		CloseHandle(t);
	}
	const bool retry = (ask.answer == IDRETRY);
	if (!retry) InterlockedExchange(&g_inPageGiveUp, 1);
	InterlockedExchange(&g_inPageAsking, 0);
	if (!retry) return EXCEPTION_CONTINUE_SEARCH;
	t0 = GetTickCount();                                            // a fresh quiet spell, then ask again
	return EXCEPTION_CONTINUE_EXECUTION;
}

// Runs on a FRESH thread: the faulting one may have no stack left (stack overflow), and dbghelp is
// not something to start on a thread that just faulted.
static DWORD WINAPI crashWrite(LPVOID arg) {
	CrashJob *job = static_cast<CrashJob *>(arg);
	EXCEPTION_RECORD *er = job->ep->ExceptionRecord;
	HMODULE dh = LoadLibraryW(L"dbghelp.dll");
	auto dump    = dh ? reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dh, "MiniDumpWriteDump")) : nullptr;
	auto symOpt  = dh ? reinterpret_cast<SymSetOptionsFn>(GetProcAddress(dh, "SymSetOptions")) : nullptr;
	auto symInit = dh ? reinterpret_cast<SymInitializeFn>(GetProcAddress(dh, "SymInitialize")) : nullptr;
	auto walk    = dh ? reinterpret_cast<StackWalk64Fn>(GetProcAddress(dh, "StackWalk64")) : nullptr;
	auto symAddr = dh ? reinterpret_cast<SymFromAddrFn>(GetProcAddress(dh, "SymFromAddr")) : nullptr;
	auto fnTable = dh ? reinterpret_cast<PFUNCTION_TABLE_ACCESS_ROUTINE64>(GetProcAddress(dh, "SymFunctionTableAccess64")) : nullptr;
	auto modBase = dh ? reinterpret_cast<PGET_MODULE_BASE_ROUTINE64>(GetProcAddress(dh, "SymGetModuleBase64")) : nullptr;
	auto enumMod = dh ? reinterpret_cast<EnumLoadedModules64Fn>(GetProcAddress(dh, "EnumerateLoadedModules64")) : nullptr;
	HANDLE proc = GetCurrentProcess();

	wchar_t p[MAX_PATH];
	wpath(p, MAX_PATH, L"stack.txt");
	FILE *f = _wfopen(p, L"w");
	if (f) {
		char mod[MAX_PATH];
		DWORD64 base = 0;
		const char *fm = moduleOf(reinterpret_cast<DWORD64>(er->ExceptionAddress), mod, MAX_PATH, &base);
		std::fprintf(f, "exception %08lX %s in %s+0x%llx (thread %lu)\n", (unsigned long)er->ExceptionCode,
		             codeName(er->ExceptionCode), fm ? fm : "?",
		             (unsigned long long)(reinterpret_cast<DWORD64>(er->ExceptionAddress) - base), (unsigned long)job->tid);
		if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
			std::fprintf(f, "%s address 0x%llx\n", er->ExceptionInformation[0] == 0 ? "reading" :
			             er->ExceptionInformation[0] == 1 ? "writing" : "executing",
			             (unsigned long long)er->ExceptionInformation[1]);
		if (er->ExceptionCode == EXCEPTION_IN_PAGE_ERROR && er->NumberParameters >= 3) {
			wchar_t pf[MAX_PATH];
			pageFileOf(er->ExceptionInformation[1], pf, MAX_PATH);
			std::fprintf(f, "a page of %ls (address 0x%llx) could not be read back: status %08lX %s%s\n", pf,
			             (unsigned long long)er->ExceptionInformation[1], (unsigned long)er->ExceptionInformation[2],
			             ntStatusName(er->ExceptionInformation[2]), g_inPageGiveUp ? " (the user chose Cancel)" : "");
		}
		std::fprintf(f, "\nstack (module+offset, nearest exported symbol):\n");
		if (symOpt && symInit && walk && fnTable && modBase) {
			symOpt(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
			symInit(proc, nullptr, TRUE);
			CONTEXT ctx = *job->ep->ContextRecord;
			STACKFRAME64 sf = {};
			sf.AddrPC.Offset = ctx.Rip;    sf.AddrPC.Mode = AddrModeFlat;
			sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
			sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
			alignas(SYMBOL_INFO) char symbuf[sizeof(SYMBOL_INFO) + 256];
			for (int i = 0; i < 64; ++i) {
				if (!walk(IMAGE_FILE_MACHINE_AMD64, proc, job->thread, &sf, &ctx, nullptr, fnTable, modBase, nullptr) ||
				    !sf.AddrPC.Offset)
					break;
				const DWORD64 pc = sf.AddrPC.Offset;
				DWORD64 b = 0;
				const char *mb = moduleOf(pc, mod, MAX_PATH, &b);
				auto *si = reinterpret_cast<SYMBOL_INFO *>(symbuf);
				si->SizeOfStruct = sizeof(SYMBOL_INFO);
				si->MaxNameLen = 255;
				DWORD64 disp = 0;
				const bool sym = symAddr && symAddr(proc, pc, &disp, si);
				if (mb) std::fprintf(f, "  #%02d %s+0x%llx", i, mb, (unsigned long long)(pc - b));
				else    std::fprintf(f, "  #%02d (JIT code) 0x%llx", i, (unsigned long long)pc);
				if (sym) std::fprintf(f, "  %s+0x%llx", si->Name, (unsigned long long)disp);
				std::fprintf(f, "\n");
			}
		}
		else std::fprintf(f, "  (dbghelp.dll not available)\n");
		if (enumMod) {
			std::fprintf(f, "\nmodules (base, size, link stamp, path):\n");
			enumMod(proc, listModule, f);
		}
		std::fclose(f);
	}
	if (dump) {
		wpath(p, MAX_PATH, L"crash.dmp");
		HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h != INVALID_HANDLE_VALUE) {
			MINIDUMP_EXCEPTION_INFORMATION mei;
			mei.ThreadId = job->tid;
			mei.ExceptionPointers = job->ep;
			mei.ClientPointers = FALSE;
			dump(proc, GetCurrentProcessId(), h,
			     static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
			     &mei, nullptr, nullptr);
			CloseHandle(h);
		}
	}
	return 0;
}

// Julia's own deliberate faults, asked of Julia itself (resolved at install, when libjulia is loaded).
static char  **g_safepoint_pages = nullptr;            // libjulia-internal: jl_safepoint_pages
using safe_restore_fn = void *(*)();
static safe_restore_fn g_safe_restore = nullptr;         // libjulia: jl_get_safe_restore

static void julia_hooks_resolve() {
	if (HMODULE ji = GetModuleHandleW(L"libjulia-internal.dll"))
		g_safepoint_pages = reinterpret_cast<char **>(GetProcAddress(ji, "jl_safepoint_pages"));
	if (HMODULE jl = GetModuleHandleW(L"libjulia.dll"))
		g_safe_restore = reinterpret_cast<safe_restore_fn>(GetProcAddress(jl, "jl_get_safe_restore"));
}

// A read of the GC safepoint pages: how Julia stops its threads for a collection. Julia maps 4 pages;
// 8 are allowed for, nothing else lives there.
static bool julia_safepoint_fault(const EXCEPTION_RECORD *er) {
	if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2 || !g_safepoint_pages ||
	    !*g_safepoint_pages)
		return false;
	const ULONG_PTR a = er->ExceptionInformation[1], b = reinterpret_cast<ULONG_PTR>(*g_safepoint_pages);
	return a >= b && a < b + 8 * 4096;
}

static LONG crashCatchBody(EXCEPTION_POINTERS *ep);

static LONG CALLBACK crashCatch(EXCEPTION_POINTERS *ep) {
	if (!ep || !ep->ExceptionRecord || t_inCatch) return EXCEPTION_CONTINUE_SEARCH;
	t_inCatch = true;
	const LONG r = crashCatchBody(ep);
	t_inCatch = false;
	return r;
}

static LONG crashCatchBody(EXCEPTION_POINTERS *ep) {
	// A page that could not be read back is retried first (see inPageRecover); it becomes a crash, and
	// is reported as one below, only when the user gives up.
	if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_IN_PAGE_ERROR &&
	    inPageRecover(ep->ExceptionRecord) == EXCEPTION_CONTINUE_EXECUTION)
		return EXCEPTION_CONTINUE_EXECUTION;
	switch (ep->ExceptionRecord->ExceptionCode) {
		case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION:
		case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_STACK_OVERFLOW: case EXCEPTION_INT_DIVIDE_BY_ZERO:
		case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
			break;
		default:
			return EXCEPTION_CONTINUE_SEARCH;
	}
	const DWORD code = ep->ExceptionRecord->ExceptionCode;
	if (julia_safepoint_fault(ep->ExceptionRecord)) return EXCEPTION_CONTINUE_SEARCH;
	char mod[MAX_PATH];
	const char *fm = moduleOf(reinterpret_cast<DWORD64>(ep->ExceptionRecord->ExceptionAddress), mod, MAX_PATH, nullptr);
	// Julia code (JIT: no module; the runtime; the sysimage) IS recorded -- the Grid calculator's kernel
	// is JIT code. Only the faults Julia raises ON PURPOSE are left alone: GC safepoints (above), guarded
	// memory reads (safe_restore set), and the traps it turns into DivideError / StackOverflowError.
	const bool injulia = !fm || _strnicmp(fm, "libjulia", 8) == 0 || _strnicmp(fm, "sys.", 4) == 0;
	if (injulia) {
		if (code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW) return EXCEPTION_CONTINUE_SEARCH;
		if (g_safe_restore && g_safe_restore()) return EXCEPTION_CONTINUE_SEARCH;
	}
	// A fault Julia then recovers from (ReadOnlyMemoryError) must not use up the report: the latest fault
	// overwrites, a few times at most.
	static volatile LONG writes = 0;
	if (InterlockedIncrement(&writes) > 4) return EXCEPTION_CONTINUE_SEARCH;
	char line[200];
	std::snprintf(line, sizeof(line), "*** %s in %s", codeName(code), fm ? fm : "Julia JIT code");
	igmt_trail_add(line);
	CrashJob job;
	job.ep  = ep;
	job.tid = GetCurrentThreadId();
	job.thread = nullptr;
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &job.thread, 0, FALSE,
	                DUPLICATE_SAME_ACCESS);
	HANDLE t = CreateThread(nullptr, 1 << 20, crashWrite, &job, 0, nullptr);
	if (t) {
		WaitForSingleObject(t, 60000);
		CloseHandle(t);
	}
	if (job.thread) CloseHandle(job.thread);
	return EXCEPTION_CONTINUE_SEARCH;            // Julia / Windows carry on exactly as before
}

// Start reporting into `dir` (UTF-8; the folder exists). Returns 1 when the catcher is in place.
extern "C" __declspec(dllexport) int gmtvtk_crash_install(const char *dir) {
	static PVOID h = nullptr;
	if (h || !dir || !dir[0]) return h ? 1 : 0;
	if (!MultiByteToWideChar(CP_UTF8, 0, dir, -1, g_dir, MAX_PATH)) return 0;
	trailOpen();
	julia_hooks_resolve();
	ULONG guarantee = 64 * 1024;              // stack kept back so the catcher can run after an overflow
	SetThreadStackGuarantee(&guarantee);
	h = AddVectoredExceptionHandler(1, crashCatch);
	return h ? 1 : 0;
}

extern "C" __declspec(dllexport) void gmtvtk_crash_trail(const char *text) {
	igmt_trail_add(text);
}

// ------------------------------------------------------------------------------- the event log
// The Windows Application log's own crash records ("Application Error" 1000, "Application Hang" 1002)
// for julia.exe over the last 30 days, newest first, as XML, one event per line. Windows writes one for
// EVERY kind of death, those no in-process handler can see included (heap corruption, __fastfail).
// Writes at most cap-1 bytes into out; returns the length.
using EvtQueryFn  = EVT_HANDLE(WINAPI *)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD);
using EvtNextFn   = BOOL(WINAPI *)(EVT_HANDLE, DWORD, EVT_HANDLE *, DWORD, DWORD, PDWORD);
using EvtRenderFn = BOOL(WINAPI *)(EVT_HANDLE, EVT_HANDLE, DWORD, DWORD, PVOID, PDWORD, PDWORD);
using EvtCloseFn  = BOOL(WINAPI *)(EVT_HANDLE);

extern "C" __declspec(dllexport) int gmtvtk_crash_eventlog(char *out, int cap) {
	if (!out || cap <= 0) return 0;
	out[0] = 0;
	HMODULE w = LoadLibraryW(L"wevtapi.dll");
	if (!w) return 0;
	auto q   = reinterpret_cast<EvtQueryFn>(GetProcAddress(w, "EvtQuery"));
	auto nx  = reinterpret_cast<EvtNextFn>(GetProcAddress(w, "EvtNext"));
	auto rn  = reinterpret_cast<EvtRenderFn>(GetProcAddress(w, "EvtRender"));
	auto cl  = reinterpret_cast<EvtCloseFn>(GetProcAddress(w, "EvtClose"));
	int len = 0;
	if (q && nx && rn && cl) {
		EVT_HANDLE r = q(nullptr, L"Application",
		                 L"*[System[(EventID=1000 or EventID=1002) and TimeCreated[timediff(@SystemTime) <= 2592000000]]]",
		                 EvtQueryChannelPath | EvtQueryReverseDirection);
		if (r) {
			EVT_HANDLE ev[16];
			DWORD got = 0;
			int seen = 0;
			static wchar_t xml[32768], low[32768];
			static char u8[65536];
			while (seen < 200 && nx(r, 16, ev, 1000, 0, &got) && got) {
				for (DWORD i = 0; i < got; ++i, ++seen) {
					DWORD used = 0, props = 0;
					if (rn(nullptr, ev[i], EvtRenderEventXml, sizeof(xml), xml, &used, &props)) {
						wcsncpy(low, xml, 32767);
						low[32767] = 0;
						_wcslwr(low);
						if (wcsstr(low, L"julia.exe")) {
							int n = WideCharToMultiByte(CP_UTF8, 0, xml, -1, u8, sizeof(u8), nullptr, nullptr);
							if (n > 1 && len + n < cap) {
								std::memcpy(out + len, u8, n - 1);
								len += n - 1;
								out[len++] = '\n';
								out[len] = 0;
							}
						}
					}
					cl(ev[i]);
				}
			}
			cl(r);
		}
	}
	FreeLibrary(w);
	return len;
}

#else   // ------------------------------------------------------------------- not Windows: nothing yet

#define CRASH_API extern "C" __attribute__((visibility("default")))
extern "C" void igmt_trail_add(const char *) {}
CRASH_API int gmtvtk_crash_install(const char *) { return 0; }
CRASH_API void gmtvtk_crash_trail(const char *) {}
CRASH_API int gmtvtk_crash_eventlog(char *out, int cap) {
	if (out && cap > 0) out[0] = 0;
	return 0;
}

#endif
