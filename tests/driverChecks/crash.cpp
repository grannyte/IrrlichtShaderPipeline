#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma comment(lib,"dbghelp.lib")
static HANDLE gMain;
static void walk(CONTEXT c, HANDLE thread)
{
	HANDLE p = GetCurrentProcess();
	SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
	static const BOOL ready = SymInitialize(p, 0, TRUE);
	(void)ready;
	STACKFRAME64 f = {};
	f.AddrPC.Offset = c.Rip; f.AddrFrame.Offset = c.Rbp; f.AddrStack.Offset = c.Rsp;
	f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
	for (int i = 0; i < 30 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, thread, &f, &c, 0, SymFunctionTableAccess64, SymGetModuleBase64, 0); ++i)
	{
		char b[sizeof(SYMBOL_INFO) + 512] = {}; SYMBOL_INFO* s = (SYMBOL_INFO*)b; s->SizeOfStruct = sizeof(SYMBOL_INFO); s->MaxNameLen = 500;
		DWORD64 d = 0; DWORD ld = 0; IMAGEHLP_LINE64 l = {}; l.SizeOfStruct = sizeof(l);
		SymFromAddr(p, f.AddrPC.Offset, &d, s);
		bool hl = SymGetLineFromAddr64(p, f.AddrPC.Offset, &ld, &l) != 0;
		printf("  %s %s:%lu\n", s->Name, hl ? l.FileName : "?", hl ? l.LineNumber : 0);
	}
	fflush(stdout);
}
volatile long gProgress = 0;
static LONG WINAPI onCrash(EXCEPTION_POINTERS* e)
{
	// Two threads at once where they got in each other's way: dbghelp can only be used by one, and both matter.
	static SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	printf("CRASH %08lx\n", e->ExceptionRecord->ExceptionCode);
	walk(*e->ContextRecord, GetCurrentThread());
	ReleaseSRWLockExclusive(&lock);
	Sleep(1000);
	TerminateProcess(GetCurrentProcess(), 139);
	return EXCEPTION_EXECUTE_HANDLER;
}
static DWORD WINAPI watchdog(void*)
{
	// 60 s without a finished check, not 60 s in all: with many of these programs at once, opening the
	// adapter alone can take more than 20 s
	for (LONG seen = -1, idle = 0; idle < 60; ++idle)
	{
		if (seen != gProgress) { seen = gProgress; idle = 0; }
		Sleep(1000);
	}
	SuspendThread(gMain);
	CONTEXT c = {}; c.ContextFlags = CONTEXT_FULL;
	GetThreadContext(gMain, &c);
	printf("HANG\n");
	walk(c, gMain);
	TerminateProcess(GetCurrentProcess(), 124);
	return 0;
}
struct SInstall
{
	SInstall()
	{
		SetUnhandledExceptionFilter(onCrash);
		DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &gMain, 0, FALSE, DUPLICATE_SAME_ACCESS);
		CreateThread(0, 0, watchdog, 0, 0, 0);
	}
} gInstall;
