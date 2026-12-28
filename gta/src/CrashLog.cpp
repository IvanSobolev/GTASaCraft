// When GTA crashes: where, into GtaCraft.log, and a minidump (SkyCraft's CrashLog.cpp).
#include "CrashLog.h"

#include "Common.h"

#include <DbgHelp.h>

#include <cstdio>

#pragma comment(lib, "dbghelp.lib")

namespace gtacraft::CrashLog
{
	namespace
	{
		LPTOP_LEVEL_EXCEPTION_FILTER previous = nullptr;
		std::atomic<bool>            handled{ false };

		// Walks the stack from the crash context. GTA is built without frame pointers in places, so
		// DbgHelp's walker (with the modules' unwind data) rather than a plain EBP chain. No C++
		// objects here: it runs under __try.
		int Walk(CONTEXT a_context, DWORD* a_out, int a_max)
		{
			int n = 0;
			__try {
				HANDLE       process = ::GetCurrentProcess();
				STACKFRAME64 frame{};
				frame.AddrPC.Offset = a_context.Eip;
				frame.AddrPC.Mode = AddrModeFlat;
				frame.AddrFrame.Offset = a_context.Ebp;
				frame.AddrFrame.Mode = AddrModeFlat;
				frame.AddrStack.Offset = a_context.Esp;
				frame.AddrStack.Mode = AddrModeFlat;
				::SymInitialize(process, nullptr, TRUE);
				while (n < a_max && ::StackWalk64(IMAGE_FILE_MACHINE_I386, process, ::GetCurrentThread(), &frame, &a_context, nullptr, ::SymFunctionTableAccess64,
										::SymGetModuleBase64, nullptr)) {
					if (frame.AddrPC.Offset == 0) {
						break;
					}
					a_out[n++] = static_cast<DWORD>(frame.AddrPC.Offset);
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			return n;
		}

		void Where(DWORD a_address, char* a_out, std::size_t a_size)
		{
			HMODULE module = nullptr;
			if (!::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(a_address), &module) ||
				!module) {
				std::snprintf(a_out, a_size, "0x%08lX", a_address);
				return;
			}
			char path[MAX_PATH]{};
			::GetModuleFileNameA(module, path, MAX_PATH);
			const char* name = std::strrchr(path, '\\');
			std::snprintf(a_out, a_size, "%s+0x%lX (0x%08lX)", name ? name + 1 : path, a_address - reinterpret_cast<DWORD>(module), a_address);
		}

		LONG WINAPI Filter(EXCEPTION_POINTERS* a_info)
		{
			if (!handled.exchange(true) && a_info && a_info->ExceptionRecord && a_info->ContextRecord) {
				const auto* record = a_info->ExceptionRecord;
				char        where[MAX_PATH + 64];
				Where(reinterpret_cast<DWORD>(record->ExceptionAddress), where, sizeof(where));
				Log("CRASH: exception 0x%08lX at %s (thread %lu)", record->ExceptionCode, where, ::GetCurrentThreadId());
				if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
					Log("CRASH: %s address 0x%08lX", record->ExceptionInformation[0] ? "writing" : "reading", static_cast<DWORD>(record->ExceptionInformation[1]));
				}
				DWORD     frames[48];
				const int count = Walk(*a_info->ContextRecord, frames, 48);
				for (int i = 0; i < count; ++i) {
					Where(frames[i], where, sizeof(where));
					Log("CRASH:   %2d %s", i, where);
				}
				const std::string file = ModuleDir() + "\\GtaCraft_crash.dmp";
				HANDLE            handle = ::CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (handle != INVALID_HANDLE_VALUE) {
					MINIDUMP_EXCEPTION_INFORMATION info{ ::GetCurrentThreadId(), a_info, FALSE };
					::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), handle,
						MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules), &info, nullptr, nullptr);
					::CloseHandle(handle);
					Log("CRASH: minidump written to %s", file.c_str());
				}
			}
			return previous ? previous(a_info) : EXCEPTION_CONTINUE_SEARCH;
		}

		// A C++ throw (MSVC's 0xE06D7363), seen before anyone handles it: its type and who threw it.
		// One that nobody catches ends the game, and by then another module's filter may have
		// replaced ours (it once did: no crash log, only Windows' report). The first few only.
		constexpr DWORD kCppException = 0xE06D7363;
		std::atomic<int> cppLogged{ 0 };

		const char* ThrownType(const EXCEPTION_RECORD* a_record)
		{
			__try {
				if (a_record->NumberParameters < 3 || !a_record->ExceptionInformation[2]) {
					return "?";
				}
				// x86 ThrowInfo: attributes, unwind, forward compat, CatchableTypeArray*; that: count,
				// CatchableType*[]; each: properties, TypeDescriptor* (vftable, spare, decorated name).
				const auto* info = reinterpret_cast<const DWORD*>(a_record->ExceptionInformation[2]);
				const auto* types = reinterpret_cast<const DWORD*>(info[3]);
				if (!types || types[0] == 0) {
					return "?";
				}
				const auto* type = reinterpret_cast<const DWORD*>(types[1]);
				return reinterpret_cast<const char*>(type[1] + 8);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return "?";
			}
		}

		DWORD ReadDword(DWORD a_address)
		{
			__try {
				return *reinterpret_cast<DWORD*>(a_address);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return 0;
			}
		}

		LONG CALLBACK Thrown(EXCEPTION_POINTERS* a_info)
		{
			const auto* record = a_info ? a_info->ExceptionRecord : nullptr;
			// A jump to address 0 (a null function pointer): the unhandled filter may be replaced by
			// then, so it's logged here, with the caller found at the top of the stack.
			if (record && record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && a_info->ContextRecord && a_info->ContextRecord->Eip < 0x10000 && !handled.exchange(true)) {
				CONTEXT context = *a_info->ContextRecord;
				Log("CRASH: jump to address 0x%lX (bad function pointer), thread %lu", a_info->ContextRecord->Eip, ::GetCurrentThreadId());
				const DWORD ret = ReadDword(context.Esp);
				char where[MAX_PATH + 64];
				Where(ret, where, sizeof(where));
				Log("CRASH:   return address %s", where);
				context.Eip = ret;
				context.Esp += 4;
				DWORD     frames[48];
				const int count = Walk(context, frames, 48);
				for (int i = 0; i < count; ++i) {
					Where(frames[i], where, sizeof(where));
					Log("CRASH:   %2d %s", i, where);
				}
				const std::string file = ModuleDir() + "\\GtaCraft_crash.dmp";
				HANDLE            handle = ::CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (handle != INVALID_HANDLE_VALUE) {
					MINIDUMP_EXCEPTION_INFORMATION info{ ::GetCurrentThreadId(), a_info, FALSE };
					::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), handle,
						MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules), &info, nullptr, nullptr);
					::CloseHandle(handle);
				}
				return EXCEPTION_CONTINUE_SEARCH;
			}
			if (!record || record->ExceptionCode != kCppException || cppLogged.fetch_add(1) >= 20) {
				return EXCEPTION_CONTINUE_SEARCH;
			}
			Log("C++ exception %s thrown (thread %lu)", ThrownType(record), ::GetCurrentThreadId());
			DWORD     frames[12];
			const int count = Walk(*a_info->ContextRecord, frames, 12);
			char      where[MAX_PATH + 64];
			for (int i = 0; i < count; ++i) {
				Where(frames[i], where, sizeof(where));
				Log("  thrown from %2d %s", i, where);
			}
			return EXCEPTION_CONTINUE_SEARCH;
		}
	}

	void Install()
	{
		const auto old = ::SetUnhandledExceptionFilter(Filter);
		if (old != Filter) {
			previous = old;
		}
		static bool vectored = false;
		if (!std::exchange(vectored, true)) {
			::AddVectoredExceptionHandler(1, Thrown);
		}
	}
}
