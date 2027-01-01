/**
 * This file is part of Special K.
 *
 * Special K is free software : you can redistribute it
 * and/or modify it under the terms of the GNU General Public License
 * as published by The Free Software Foundation, either version 3 of
 * the License, or (at your option) any later version.
 *
 * Special K is distributed in the hope that it will be useful,
 *
 * But WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Special K.
 *
 *   If not, see <http://www.gnu.org/licenses/>.
 *
**/

#include <SpecialK/stdafx.h>
#include <SpecialK/resource.h>

#include <SpecialK/render/d3d11/d3d11_tex_mgr.h>
#include <SpecialK/diagnostics/live_patch.h>

#define _L2(w)  L ## w
#define  _L(w) _L2(w)

#ifdef _M_AMD64
# define SK_DBGHELP_STUB(__proto) __proto##64
#else
# define SK_DBGHELP_STUB(__proto) __proto
#endif
#define SK_DBGHELP_STUB_(__proto) __proto

#ifndef  EXCEPTION_MSVC_CPP
# define EXCEPTION_MSVC_CPP 0xE06D7363
#endif

#define SK_StackWalk          SK_DBGHELP_STUB  (StackWalk)
#define SK_SymLoadModule      SK_DBGHELP_STUB  (SymLoadModule)
#define SK_SymUnloadModule    SK_DBGHELP_STUB  (SymUnloadModule)
#define SK_SymGetModuleBase   SK_DBGHELP_STUB  (SymGetModuleBase)
#define SK_SymGetLineFromAddr SK_DBGHELP_STUB  (SymGetLineFromAddr)
#define SK_SymGetTypeInfo     SK_DBGHELP_STUB_ (SymGetTypeInfo)

extern const wchar_t*
__stdcall
SK_GetDebugSymbolPath (void);

std::string
SK_GetSymbolNameFromModuleAddr (HMODULE hMod, uintptr_t addr);

void
SK_SymSetOpts_Once (void)
{
  DWORD dwSymFlags =
    SYMOPT_LOAD_LINES           | SYMOPT_NO_PROMPTS        |
    SYMOPT_UNDNAME              | SYMOPT_DEFERRED_LOADS    |
    SYMOPT_OMAP_FIND_NEAREST    | SYMOPT_FAVOR_COMPRESSED  |
    SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_UNQUALIFIED_LOADS |
    SYMOPT_LOAD_ANYTHING;

  SymSetSearchPathW ( GetCurrentProcess (), SK_GetDebugSymbolPath () );
  SymSetOptions     ( dwSymFlags );

  if (! config.system.handle_crashes)
    SymSetExtendedOption (SYMOPT_EX_NEVERLOADSYMBOLS, TRUE);

  //
  // Avoid deferred loads, they have the potential to deadlock if other threads are
  //   calling LoadLibrary (...) at the same time as symbols in a deferred module
  //     are used for the first time.
  //
}
void
SK_SymSetOpts (void)
{
  if (cs_dbghelp != nullptr && cs_dbghelp2 != nullptr)
  {
    SK_RunOnce (SK_SymSetOpts_Once ());
  }

  else SK_LOG0 ( ( L"SK_SymSetOpts (...) called before initializing "
                   L"critical section!" ),
                   L"CrashHandle" );
}


// Set to true during abnormal program termination;
//   used primarily for prognostics in the global injector.
static volatile LONG __SK_Crashed = 0;

bool SK_Debug_IsCrashing (void)
{
  bool ret = true;

  __try {
    ret =
      ReadAcquire (&__SK_Crashed) != 0;
  }

  __except (EXCEPTION_EXECUTE_HANDLER) {
  }

  return ret;
}


struct sk_crash_sound_s {
  HGLOBAL               ref        = nullptr;
  uint8_t*              buf        = nullptr;
  SK_ISimpleAudioVolume volume_ctl = nullptr;

  bool play (void);
};

SK_LazyGlobal <sk_crash_sound_s> crash_sound;


bool
SK_Crash_PlaySound (void)
{
  if (SK_GetFramesDrawn () == 0)
    return true;

  bool ret = false;

  // Rare WinMM (SDL/DOSBox) crashes may prevent this from working, so...
  //   don't create another top-level exception.
  __try {
    extern bool SK_ImGui_WantExit;          // Mute crash sound while exiting
    if (0 == ReadAcquire (&__SK_DLL_Ending) && (! SK_ImGui_WantExit))
    {
      if ((SK_GetAsyncKeyState (VK_MENU)  & 0x8000) == 0x0 &&
          (SK_GetAsyncKeyState (VK_LMENU) & 0x8000) == 0x0 &&
          (SK_GetAsyncKeyState (VK_RMENU) & 0x8000) == 0x0 &&
          (SK_GetAsyncKeyState (VK_F4)    & 0x8000) == 0x0)
      {
        SK_PlaySound ( reinterpret_cast <LPCWSTR> (crash_sound->buf),
                         nullptr,
                           SND_SYNC |
                           SND_MEMORY );
      }
    }

    ret = true;
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }

  return ret;
}

bool
sk_crash_sound_s::play (void)
{
  // Reverse Volume Ducking the stupid way ;)
  //
  //  * Crash sound is quite loud and PlaySound has no means of volume modulation
  //
  if (volume_ctl == nullptr)
  {
    volume_ctl =
      SK_WASAPI_GetVolumeControl (GetCurrentProcessId ());
  }

  BOOL  muted       = FALSE;
  float orig_volume = 1.0f;

  if (volume_ctl != nullptr)
  {
    if (SUCCEEDED (volume_ctl->GetMasterVolume (&orig_volume))) {
                   volume_ctl->GetMute         (&muted);
                   volume_ctl->SetMasterVolume (0.4f, nullptr);

      // < 0.1% is effectively muted
      muted = ( muted || orig_volume < 0.001f );
    }
  }

  bool played_sound =
    (! muted) && SK_Crash_PlaySound ();

  if (volume_ctl != nullptr)
  {
      volume_ctl->SetMasterVolume (orig_volume, nullptr);
      volume_ctl = nullptr;
  }

  return played_sound;
}


LONG
WINAPI
SK_TopLevelExceptionFilter ( _In_ struct _EXCEPTION_POINTERS *ExceptionInfo );

using namespace SK::Diagnostics;

using SetUnhandledExceptionFilter_pfn = LPTOP_LEVEL_EXCEPTION_FILTER (WINAPI *)(
    _In_opt_ LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter
);
      SetUnhandledExceptionFilter_pfn
      SetUnhandledExceptionFilter_Original = nullptr;

LPTOP_LEVEL_EXCEPTION_FILTER
WINAPI
SetUnhandledExceptionFilter_Detour (_In_opt_ LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter)
{
  UNREFERENCED_PARAMETER (lpTopLevelExceptionFilter);

  //SetUnhandledExceptionFilter_Original (lpTopLevelExceptionFilter);

  return
    SetUnhandledExceptionFilter_Original (SK_TopLevelExceptionFilter);
}


#include <WerApi.h>

void
CrashHandler::Reinstall (void)
{
  if (! config.system.handle_crashes)
    return;

  if (ReadAcquire (&__SK_DLL_Ending))
    return;

  // Install the SetUnhandledExceptionFilter hook exactly once.
  //
  //   This function is called on every first-chance exception (from
  //     RaiseException_Detour), so it must stay cheap.  Removing and
  //       re-creating the hook here freezes every thread in the process
  //         twice per call, which caused multi-second hitches in games
  //           that throw many C++ exceptions (e.g. Unity/il2cpp titles).
  static volatile LONG installed = FALSE;

  if (! InterlockedCompareExchange (&installed, TRUE, FALSE))
  {
    LPVOID pHook = nullptr;

    if ( MH_OK ==
           SK_CreateDLLHook   (       L"kernel32",
                                       "SetUnhandledExceptionFilter",
                                        SetUnhandledExceptionFilter_Detour,
               static_cast_p2p <void> (&SetUnhandledExceptionFilter_Original),
                                       &pHook) )
    {
      MH_EnableHook (pHook);
    }

    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOALIGNMENTFAULTEXCEPT);
    WerSetFlags  (WER_FAULT_REPORTING_NO_UI);
  }


  // Re-assert our top-level filter (cheap); bypass the hook if we have a trampoline
  //
  if (SetUnhandledExceptionFilter_Original != nullptr)
      SetUnhandledExceptionFilter_Original (SK_TopLevelExceptionFilter);

  else
    SetUnhandledExceptionFilter (SK_TopLevelExceptionFilter);
}


static void SK_Crash_InitMiniDump    (void);
extern void SK_UE_HookCrashReporter  (void); // plugins/unreal.cpp

void
CrashHandler::Init (void)
{
  static volatile LONG init = FALSE;

  if (FALSE == InterlockedCompareExchange (&init, TRUE, FALSE))
  {
    SK_Thread_CreateEx (
      [](LPVOID) ->
        DWORD
        {
          InitSyms ();

          SetThreadPriority (SK_GetCurrentThread (), THREAD_PRIORITY_LOWEST);

          HRSRC   default_sound =
            FindResource (SK_GetDLL (), MAKEINTRESOURCE (IDR_CRASH), L"WAVE");

          if (default_sound != nullptr)
          {
            crash_sound->ref   =
              LoadResource (SK_GetDLL (), default_sound);

            if (crash_sound->ref != nullptr)
            {
              crash_sound->buf =
                static_cast <uint8_t *> (LockResource (crash_sound->ref));
            }
          }

          if (! crash_log->initialized)
          {
            crash_log->flush_freq = 0;
            crash_log->lockless   = true;
            crash_log->init       (L"logs/crash.log", L"wt+,ccs=UTF-8");
          }

          Reinstall ();

          SK_Crash_InitMiniDump ();

          InterlockedIncrement (&init);

          SK_UE_HookCrashReporter ();

          SK_Thread_CloseSelf ();

          return 0;
        },
      L"[SK] Crash Handler Init"
    );

    // If user is not intentionally debugging, then disable breakpoint exceptions.
    if ((! config.system.wait_for_debugger) && (! SK_IsDebuggerPresent ()))
    {
      SK_AddVectoredExceptionHandler (1, [](_EXCEPTION_POINTERS *ExceptionInfo)->LONG
      {
        bool continuable = false;

        if (ExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT)
        { 
          continuable = true;

          PVOID SKX_GetNextInstruction (LPVOID addr);
      
#ifdef _M_AMD64
          ExceptionInfo->ContextRecord->Rip =
            (DWORD64)SKX_GetNextInstruction ((void *)ExceptionInfo->ContextRecord->Rip);
#else
          ExceptionInfo->ContextRecord->Eip =
            (DWORD)SKX_GetNextInstruction ((void *)ExceptionInfo->ContextRecord->Eip);
#endif

          SK_RunOnce (
            SK_LOGs0 (L"CrashAvoid", L"Breakpoint Exception Ignored (!!)")
          );
        }
      
        return
          ( continuable ? EXCEPTION_CONTINUE_EXECUTION
                        : EXCEPTION_CONTINUE_SEARCH );
      });
    }
  }
}

void
CrashHandler::Shutdown (void)
{
  SymCleanup (GetCurrentProcess ());

  // Strip the blank line and cause empty-file deletion to happen
  if (crash_log->lines <= 4)
      crash_log->lines  = 0;

  crash_log->close ();
}



std::string
SK_GetSymbolNameFromModuleAddr (HMODULE hMod, uintptr_t addr)
{
  if (cs_dbghelp == nullptr || cs_dbghelp2 == nullptr)
    return "UNKNOWN";

  std::string ret;

  HANDLE hProc =
    SK_GetCurrentProcess ();

  MODULEINFO mod_info = { };

  GetModuleInformation (
    hProc,  hMod,
            &mod_info,
     sizeof (mod_info)
  );

#ifdef _M_AMD64
  auto BaseAddr = (DWORD64)mod_info.lpBaseOfDll;
#else /* _M_IX86 */
  auto BaseAddr   = (DWORD)  mod_info.lpBaseOfDll;
#endif

  char                      szModName [MAX_PATH + 2] = { };
  GetModuleFileNameA (hMod, szModName, MAX_PATH);

  std::string szDupName (szModName);
  char*    pszShortName = szDupName.data ();

  PathStripPathA (pszShortName);

  if ( dbghelp_callers.find (hMod) ==
       dbghelp_callers.cend (    ) && cs_dbghelp != nullptr && cs_dbghelp2 != nullptr )
  {
    std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

    if ( dbghelp_callers.find (hMod) ==
         dbghelp_callers.cend (    )  )
    {
      if (! SK_SymLoadModule ( hProc,
                                 nullptr,
                                   szModName,
                                     nullptr,
                                       BaseAddr,
                                         mod_info.SizeOfImage )
         )
      {
        //if (GetLastError () != ERROR_SUCCESS)
          //return 0;
      }

      dbghelp_callers.insert (hMod);
    }
  }

  SYMBOL_INFO_PACKAGE sip                 = {                };
                      sip.si.SizeOfStruct = sizeof SYMBOL_INFO;
                      sip.si.MaxNameLen   = sizeof sip.name;

  DWORD64 Displacement = 0;

  std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

  if ( SymFromAddr ( hProc,
         static_cast <DWORD64> (addr),
                         &Displacement,
                           &sip.si ) )
  {
    ret = sip.si.Name;
  }

  else
  {
    ret = "UNKNOWN";
  }

  return ret;
}


enum BasicType  // Stolen from CVCONST.H in the DIA 2.0 SDK
{
  btNoType = 0,
  btVoid = 1,
  btChar = 2,
  btWChar = 3,
  btInt = 6,
  btUInt = 7,
  btFloat = 8,
  btBCD = 9,
  btBool = 10,
  btLong = 13,
  btULong = 14,
  btCurrency = 25,
  btDate = 26,
  btVariant = 27,
  btComplex = 28,
  btBit = 29,
  btBSTR = 30,
  btHresult = 31,
};

enum SymbolType
{
	stParameter = 0x1,
	stLocal = 0x2,
	stGlobal = 0x4
};

enum SymTagEnum // Stolen from DIA SDK
{
  SymTagNull,
  SymTagExe,
  SymTagCompiland,
  SymTagCompilandDetails,
  SymTagCompilandEnv,
  SymTagFunction,
  SymTagBlock,
  SymTagData,
  SymTagAnnotation,
  SymTagLabel,
  SymTagPublicSymbol,
  SymTagUDT,
  SymTagEnum,
  SymTagFunctionType,
  SymTagPointerType,
  SymTagArrayType,
  SymTagBaseType,
  SymTagTypedef,
  SymTagBaseClass,
  SymTagFriend,
  SymTagFunctionArgType,
  SymTagFuncDebugStart,
  SymTagFuncDebugEnd,
  SymTagUsingNamespace,
  SymTagVTableShape,
  SymTagVTable,
  SymTagCustom,
  SymTagThunk,
  SymTagCustomType,
  SymTagManagedType,
  SymTagDimension
};

BasicType
GetBasicType (DWORD typeIndex, DWORD64 modBase)
{
  HANDLE    hProc     = GetCurrentProcess ();
  BasicType basicType = { };

  if ( SK_SymGetTypeInfo ( hProc, modBase, typeIndex,
                             TI_GET_BASETYPE, &basicType ) )
  {
    return basicType;
  }

  DWORD typeId = { };

  if ( SK_SymGetTypeInfo (hProc, modBase, typeIndex, TI_GET_TYPEID, &typeId) )
  {
    if ( SK_SymGetTypeInfo ( hProc, modBase, typeId, TI_GET_BASETYPE,
                               &basicType ) )
    {
      return basicType;
    }
  }

  return btNoType;
}

//
// DbgHelp entry points used by the crash stack walk that Special K does not wrap;
//   these all come from the isolated DbgHelp DLL and the caller must hold
//     cs_dbghelp and cs_dbghelp2 while using them.
//
static struct {
  decltype (&::StackWalkEx)                 StackWalkEx                 = nullptr;
  decltype (&::SymFromInlineContext)        SymFromInlineContext        = nullptr;
  decltype (&::SymGetLineFromInlineContext) SymGetLineFromInlineContext = nullptr;
  decltype (&::SymFunctionTableAccess64)    SymFunctionTableAccess64    = nullptr;
  decltype (&::SymGetModuleBase64)          SymGetModuleBase64          = nullptr;
  decltype (&::SymLoadModuleExW)            SymLoadModuleExW            = nullptr;
  decltype (&::UnDecorateSymbolName)        UnDecorateSymbolName        = nullptr;
  decltype (&::MiniDumpWriteDump)           MiniDumpWriteDump           = nullptr;
} SK_Crash_DbgHelp;

static void
SK_Crash_ResolveDbgHelp (void)
{
  static const bool
    resolved = []
    {
      const HMODULE hModDbgHelp =
        SK_Debug_LoadHelper ();

      SK_Crash_DbgHelp.StackWalkEx                 = (decltype (&::StackWalkEx))                SK_GetProcAddress (hModDbgHelp, "StackWalkEx");
      SK_Crash_DbgHelp.SymFromInlineContext        = (decltype (&::SymFromInlineContext))       SK_GetProcAddress (hModDbgHelp, "SymFromInlineContext");
      SK_Crash_DbgHelp.SymGetLineFromInlineContext = (decltype (&::SymGetLineFromInlineContext))SK_GetProcAddress (hModDbgHelp, "SymGetLineFromInlineContext");
      SK_Crash_DbgHelp.SymFunctionTableAccess64    = (decltype (&::SymFunctionTableAccess64))   SK_GetProcAddress (hModDbgHelp, "SymFunctionTableAccess64");
      SK_Crash_DbgHelp.SymGetModuleBase64          = (decltype (&::SymGetModuleBase64))         SK_GetProcAddress (hModDbgHelp, "SymGetModuleBase64");
      SK_Crash_DbgHelp.SymLoadModuleExW            = (decltype (&::SymLoadModuleExW))           SK_GetProcAddress (hModDbgHelp, "SymLoadModuleExW");
      SK_Crash_DbgHelp.UnDecorateSymbolName        = (decltype (&::UnDecorateSymbolName))       SK_GetProcAddress (hModDbgHelp, "UnDecorateSymbolName");
      SK_Crash_DbgHelp.MiniDumpWriteDump           = (decltype (&::MiniDumpWriteDump))          SK_GetProcAddress (hModDbgHelp, "MiniDumpWriteDump");

      return true;
    } ();

  std::ignore = resolved;
}

//
// Minidumps
//
//  Everything needed to write one is prepared in advance, nothing may be created
//    while crashing: SK's NtCreateThreadEx hook takes the DbgHelp locks, and new
//      threads cannot start if the crashed thread owns the loader lock.
//
//  * MiniDumpWriteDump suspends all threads except for its caller, including the
//      one that crashed, so that thread CANNOT enforce a time limit by itself.
//
//    -> The watchdog is excluded from the dump, which also means that DbgHelp
//         does not suspend it, and it terminates the game if a dump gets stuck.
//
static constexpr DWORD SK_MINIDUMP_START_TIMEOUT =  2000UL;
static constexpr DWORD SK_MINIDUMP_WRITE_TIMEOUT = 10000UL;

enum SK_MiniDump_State : LONG {
  Idle      = 0,
  Requested = 1,
  Writing   = 2,
  Cancelled = 3
};

static struct {
  HANDLE                         hRequest      = nullptr; // Crashed thread -> Writer
  HANDLE                         hStarted      = nullptr; // Writer -> Crashed thread, Watchdog
  HANDLE                         hFinished     = nullptr; // Writer -> Crashed thread, Watchdog
  HANDLE                         hFile         = INVALID_HANDLE_VALUE;
  MINIDUMP_EXCEPTION_INFORMATION exception     = { };
  DWORD                          dwWriterTid   = 0;
  DWORD                          dwWatchdogTid = 0;
  DWORD                          dwError       = ERROR_SUCCESS;
  BOOL                           bSuccess      = FALSE;
  volatile LONG                  ready         = 0;       // Number of parked threads
  volatile LONG                  state         = Idle;
} SK_Crash_MiniDump;

static BOOL
CALLBACK
SK_Crash_MiniDumpCallback ( PVOID,
                            PMINIDUMP_CALLBACK_INPUT  pInput,
                            PMINIDUMP_CALLBACK_OUTPUT )
{
  // Threads that are not included in the dump are not suspended
  if (pInput->CallbackType == IncludeThreadCallback)
  {
    return
      ( pInput->IncludeThread.ThreadId != SK_Crash_MiniDump.dwWatchdogTid &&
        pInput->IncludeThread.ThreadId != SK_Crash_MiniDump.dwWriterTid );
  }

  return TRUE;
}

static void
SK_Crash_CallMiniDumpWriteDump (void)
{
  auto& dump = SK_Crash_MiniDump;

  MINIDUMP_CALLBACK_INFORMATION
    callback                 = {                       };
    callback.CallbackRoutine = SK_Crash_MiniDumpCallback;

  __try
  {
    dump.bSuccess =
      SK_Crash_DbgHelp.MiniDumpWriteDump (
        GetCurrentProcess (), GetCurrentProcessId (), dump.hFile,
          static_cast <MINIDUMP_TYPE> ( MiniDumpWithThreadInfo                 |
                                        MiniDumpWithUnloadedModules            |
                                        MiniDumpWithIndirectlyReferencedMemory |
                                        MiniDumpIgnoreInaccessibleMemory       |
                                        MiniDumpWithHandleData                 |
                                        MiniDumpWithProcessThreadData ),
            &dump.exception, nullptr, &callback );

    if (! dump.bSuccess)
      dump.dwError = GetLastError ();
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    // The rest of the game's threads are most likely still suspended
    SK_TerminateProcess (0x3);
  }
}

static DWORD
WINAPI
SK_Crash_MiniDumpWriterThread (LPVOID)
{
  auto& dump = SK_Crash_MiniDump;

  SK_Crash_ResolveDbgHelp ();

  if (SK_Crash_DbgHelp.MiniDumpWriteDump != nullptr)
  {
    dump.dwWriterTid = GetCurrentThreadId ();

    InterlockedIncrement (&dump.ready);

    const HANDLE hEvents [] = { dump.hRequest, __SK_DLL_TeardownEvent };

    if (WAIT_OBJECT_0 == WaitForMultipleObjects (2, hEvents, FALSE, INFINITE))
    {
      std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

      // The crashed thread may have given up while this was waiting for the locks
      if ( Requested ==
             InterlockedCompareExchange (&dump.state, Writing, Requested) )
      {
        SetEvent (dump.hStarted);
        SK_Crash_CallMiniDumpWriteDump ();
        SetEvent (dump.hFinished);
      }
    }
  }

  SK_Thread_CloseSelf ();

  return 0;
}

// Must not allocate memory or take any locks, the threads that own them are suspended
static DWORD
WINAPI
SK_Crash_MiniDumpWatchdogThread (LPVOID)
{
  auto& dump = SK_Crash_MiniDump;

  dump.dwWatchdogTid = GetCurrentThreadId ();

  InterlockedIncrement (&dump.ready);

  const HANDLE hEvents [] = { dump.hStarted, __SK_DLL_TeardownEvent };

  if (WAIT_OBJECT_0 == WaitForMultipleObjects (2, hEvents, FALSE, INFINITE))
  {
    if (WAIT_OBJECT_0 != WaitForSingleObject (dump.hFinished, SK_MINIDUMP_WRITE_TIMEOUT))
      SK_TerminateProcess (0x3);
  }

  SK_Thread_CloseSelf ();

  return 0;
}

static void
SK_Crash_InitMiniDump (void)
{
  if (! (config.system.handle_crashes && config.system.write_minidumps))
    return;

  if ( cs_dbghelp  == nullptr ||
       cs_dbghelp2 == nullptr || __SK_DLL_TeardownEvent == nullptr )
    return;

  auto& dump = SK_Crash_MiniDump;

  dump.hRequest  = CreateEventW (nullptr, TRUE, FALSE, nullptr);
  dump.hStarted  = CreateEventW (nullptr, TRUE, FALSE, nullptr);
  dump.hFinished = CreateEventW (nullptr, TRUE, FALSE, nullptr);

  if ( dump.hRequest  == nullptr ||
       dump.hStarted  == nullptr ||
       dump.hFinished == nullptr )
    return;

  SK_Thread_CreateEx (SK_Crash_MiniDumpWatchdogThread, L"[SK] Minidump Watchdog");
  SK_Thread_CreateEx (SK_Crash_MiniDumpWriterThread,   L"[SK] Minidump Writer");
}

// Writes crash.dmp to wszOutDir (which must end in a backslash), at most once.
//
//  * Does not return if writing the dump gets stuck, the process is terminated.
//
static void
SK_Crash_WriteMiniDump ( _In_ struct _EXCEPTION_POINTERS *ExceptionInfo,
                         _In_ const  wchar_t             *wszOutDir )
{
  auto& dump = SK_Crash_MiniDump;

  // Both threads exit once teardown begins
  if (ReadAcquire (&dump.ready) != 2 || ReadAcquire (&__SK_DLL_Ending))
    return;

  if (Idle != InterlockedCompareExchange (&dump.state, Requested, Idle))
  {
    // Another thread crashed first, do not terminate the game while it is busy
    WaitForSingleObject ( dump.hFinished, SK_MINIDUMP_START_TIMEOUT +
                                          SK_MINIDUMP_WRITE_TIMEOUT );
    return;
  }

  wchar_t   wszDumpPath [MAX_PATH * 2 + 1] = { };
  wcscpy_s (wszDumpPath, wszOutDir);
  wcscat_s (wszDumpPath, L"crash.dmp");

  SK_CreateDirectoriesEx (wszDumpPath, false);

  dump.hFile =
    CreateFileW ( wszDumpPath, GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );

  if (dump.hFile == INVALID_HANDLE_VALUE)
  {
    crash_log->Log (L"Could not create minidump file (Error=%d)", GetLastError ());

    SetEvent (dump.hFinished);
    return;
  }

  // Have Windows delete the file unless it is finished, so that terminating
  //   the process part-way through does not leave a truncated dump behind.
  FILE_DISPOSITION_INFO                              disposition = { TRUE };
  SetFileInformationByHandle (dump.hFile, FileDispositionInfo,
                                                    &disposition, sizeof (disposition));

  // DbgHelp needs the original exception, or the dump will blame this filter
  dump.exception.ThreadId          = GetCurrentThreadId ();
  dump.exception.ExceptionPointers = ExceptionInfo;
  dump.exception.ClientPointers    = FALSE;

  SetEvent (dump.hRequest);

  if ( WAIT_OBJECT_0 != WaitForSingleObject (dump.hStarted, SK_MINIDUMP_START_TIMEOUT) &&
           Requested == InterlockedCompareExchange (&dump.state, Cancelled, Requested) )
  {
    // Nothing has been suspended yet, so it is safe to continue without a dump
    crash_log->Log (L"Minidump cancelled, the DbgHelp locks are not available");
  }

  else
  {
    // No timeout, because this thread is suspended (see watchdog)
    WaitForSingleObject (dump.hFinished, INFINITE);

    if (dump.bSuccess)
    {
      disposition.DeleteFile = FALSE;
      SetFileInformationByHandle (dump.hFile, FileDispositionInfo,
                                             &disposition, sizeof (disposition));

      crash_log->Log (L"Minidump written to crash.dmp");
    }

    else
      crash_log->Log (L"Minidump failed (Error=%x)", dump.dwError);
  }

  CloseHandle (dump.hFile);
               dump.hFile = INVALID_HANDLE_VALUE;

  SetEvent (dump.hFinished);
  fflush   (crash_log->fLog);
}

// Directory (ending in a backslash) that logs and minidumps are stored in after a crash
static void
SK_Crash_GetOutputDir (wchar_t (&wszOutDir) [MAX_PATH * 2 + 1])
{
  wchar_t wszTime [MAX_PATH + 1] = { };

         time_t now    = { };
  struct tm     now_tm = { };

                  time (&now);
  localtime_s (&now_tm, &now);

  wcsftime (wszTime, MAX_PATH, L"%Y-%m-%d__%H'%M'%S\\", &now_tm);

  *wszOutDir = L'\0';

  lstrcatW (wszOutDir, SK_GetConfigPath ());
  lstrcatW (wszOutDir, LR"(logs\crash\)");
  lstrcatW (wszOutDir, wszTime);
}

// Returns the base of the module containing addr, loading the module into DbgHelp
//   (by its full path) if DbgHelp does not already know about it.
//
//  * The dbghelp_callers cache cannot be trusted here; modules are added to it even
//      when SymLoadModule fails, and they are never retried after that.
static DWORD64
SK_Crash_EnsureSymModule (HANDLE hProc, DWORD64 addr)
{
  if (SK_Crash_DbgHelp.SymGetModuleBase64 == nullptr)
    return 0;

  if (const DWORD64 base = SK_Crash_DbgHelp.SymGetModuleBase64 (hProc, addr))
    return base;

  HMODULE hMod = nullptr;

  if (! GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast <LPCWSTR> (static_cast <uintptr_t> (addr)),
                                 &hMod ) )
    return 0;

  MODULEINFO mod_info = { };

  if (! GetModuleInformation (hProc, hMod, &mod_info, sizeof (mod_info)))
    return 0;

  wchar_t                    wszModPath [MAX_PATH + 2] = { };
  GetModuleFileNameW (hMod,  wszModPath, MAX_PATH);

  if (SK_Crash_DbgHelp.SymLoadModuleExW != nullptr)
  {
    SK_Crash_DbgHelp.SymLoadModuleExW ( hProc, nullptr, wszModPath, nullptr,
                                          reinterpret_cast <DWORD64> (mod_info.lpBaseOfDll),
                                                                      mod_info.SizeOfImage,
                                            nullptr, 0 );
  }

  return
    SK_Crash_DbgHelp.SymGetModuleBase64 (hProc, addr);
}

static PVOID
CALLBACK
SK_Crash_FunctionTableAccess (HANDLE hProc, DWORD64 addr)
{
#ifdef _M_AMD64
  // The OS's own lookup also finds function tables registered at runtime
  //   (RtlAddFunctionTable / RtlInstallFunctionTableCallback) by JIT compilers,
  //     which DbgHelp knows nothing about.
  DWORD64 image_base = 0;

  if (PRUNTIME_FUNCTION pFunc = RtlLookupFunctionEntry (addr, &image_base, nullptr))
    return pFunc;
#endif

  SK_Crash_EnsureSymModule (hProc, addr);

  return SK_Crash_DbgHelp.SymFunctionTableAccess64 != nullptr ?
         SK_Crash_DbgHelp.SymFunctionTableAccess64 (hProc, addr) : nullptr;
}

static DWORD64
CALLBACK
SK_Crash_GetModuleBase (HANDLE hProc, DWORD64 addr)
{
  if (const DWORD64 base = SK_Crash_EnsureSymModule (hProc, addr))
    return base;

#ifdef _M_AMD64
  // Code outside of any module (JIT); the unwind data returned by
  //   SK_Crash_FunctionTableAccess is relative to the function table's base.
  DWORD64 image_base = 0;

  if (RtlLookupFunctionEntry (addr, &image_base, nullptr))
    return image_base;
#endif

  return 0;
}

static BOOL
SK_Crash_SafeStackWalk (HANDLE hProc, HANDLE hThread, STACKFRAME_EX* pFrame, CONTEXT* pCtx)
{
  const DWORD MachineType =
    SK_RunLHIfBitness ( 32, IMAGE_FILE_MACHINE_I386,
                            IMAGE_FILE_MACHINE_AMD64 );

  __try
  {
    // StackWalkEx also produces frames for inlined functions
    if (SK_Crash_DbgHelp.StackWalkEx != nullptr)
    {
      return
        SK_Crash_DbgHelp.StackWalkEx ( MachineType, hProc, hThread, pFrame, pCtx, nullptr,
                                         SK_Crash_FunctionTableAccess,
                                         SK_Crash_GetModuleBase, nullptr, SYM_STKWALK_DEFAULT );
    }

    // STACKFRAME_EX begins with the layout of STACKFRAME64
    return
      StackWalk64 ( MachineType, hProc, hThread,
                      reinterpret_cast <LPSTACKFRAME64> (pFrame), pCtx, nullptr,
                        SK_Crash_FunctionTableAccess,
                        SK_Crash_GetModuleBase, nullptr );
  }

  __except ( GetExceptionCode () == EXCEPTION_ACCESS_VIOLATION ?
                                    EXCEPTION_EXECUTE_HANDLER  : EXCEPTION_CONTINUE_SEARCH )
  {
    return FALSE;
  }
}

static BOOL
SK_Crash_SafeSymbolizeFrame ( HANDLE           hProc,
                              DWORD64          addr,
                              ULONG            inline_ctx,
                              bool             inline_frame,
                              PSYMBOL_INFO     pSymbol,
                              PIMAGEHLP_LINE64 pLine,
                              BOOL*            pbFileAndLine )
{
  DWORD64 Displacement = 0;
  DWORD   Disp         = 0;
  BOOL    bSymbol      = FALSE;

  *pbFileAndLine = FALSE;

  __try
  {
    if (inline_frame && SK_Crash_DbgHelp.SymFromInlineContext        != nullptr
                     && SK_Crash_DbgHelp.SymGetLineFromInlineContext != nullptr)
    {
      bSymbol =
        SK_Crash_DbgHelp.SymFromInlineContext (hProc, addr, inline_ctx, &Displacement, pSymbol);

      if (bSymbol)
        *pbFileAndLine =
          SK_Crash_DbgHelp.SymGetLineFromInlineContext (hProc, addr, inline_ctx, 0, &Disp, pLine);
    }

    else
    {
      bSymbol =
        SymFromAddr (hProc, addr, &Displacement, pSymbol);

      if (bSymbol)
        *pbFileAndLine =
          SymGetLineFromAddr64 (hProc, addr, &Disp, pLine);
    }
  }

  __except ( GetExceptionCode () == EXCEPTION_ACCESS_VIOLATION ?
                                    EXCEPTION_EXECUTE_HANDLER  : EXCEPTION_CONTINUE_SEARCH )
  {
    bSymbol        = FALSE;
    *pbFileAndLine = FALSE;
  }

  return bSymbol;
}

//
// MSVC C++ exception (0xE06D7363) throw information; see
//   https://devblogs.microsoft.com/oldnewthing/20100730-00/?p=13273
//
//  * On x64, the int fields are RVAs relative to ExceptionInformation [3];
//      on x86 they are absolute addresses (and the image base is 0).
//
#pragma pack (push, 4)
struct SK_MSVC_TypeDescriptor     { const void* pVFTable; void* spare; char name [1]; };
struct SK_MSVC_PMD                { int mdisp; int pdisp; int vdisp;                  };
struct SK_MSVC_CatchableType      { unsigned int properties;    int         pType;
                                    SK_MSVC_PMD  thisDisplacement;
                                    int          sizeOrOffset;  int         copyFunction; };
struct SK_MSVC_CatchableTypeArray { int nCatchableTypes; int arrayOfCatchableTypes [1]; };
struct SK_MSVC_ThrowInfo          { unsigned int attributes;    int         pmfnUnwind;
                                    int          pForwardCompat;
                                    int          pCatchableTypeArray;                 };
#pragma pack (pop)

// Undocumented UnDecorateSymbolName (...) flags, these are what type_info::name (...) uses
#define SK_UNDNAME_TYPE_ONLY 0x2000
#define SK_UNDNAME_NO_ECSU   0x8000 // No "class", "struct", "union" or "enum"

// Caller must hold cs_dbghelp and cs_dbghelp2
static bool
SK_SEH_DecodeCxxException ( const EXCEPTION_RECORD* pRecord,
                                  char*             szType, size_t type_len,
                                  char*             szWhat, size_t what_len,
                                  bool*             pbByPointer )
{
  *szType      = '\0';
  *szWhat      = '\0';
  *pbByPointer = false;

  if (pRecord->ExceptionCode != EXCEPTION_MSVC_CPP || pRecord->NumberParameters < 3)
    return false;

  const ULONG_PTR magic = pRecord->ExceptionInformation [0];

  if (magic != 0x19930520 && magic != 0x19930521 && magic != 0x19930522)
    return false;

  const ULONG_PTR base =
    pRecord->NumberParameters >= 4 ? pRecord->ExceptionInformation [3] : 0;

  const auto pObject    =
    reinterpret_cast <      uint8_t           *> (pRecord->ExceptionInformation [1]);
  const auto pThrowInfo =
    reinterpret_cast <const SK_MSVC_ThrowInfo *> (pRecord->ExceptionInformation [2]);

  if (pThrowInfo == nullptr)
    return false;

  __try
  {
    const auto pTypeArray =
      reinterpret_cast <const SK_MSVC_CatchableTypeArray *> (base + pThrowInfo->pCatchableTypeArray);

    for ( int i = 0 ; i < pTypeArray->nCatchableTypes ; ++i )
    {
      const auto pCatchable =
        reinterpret_cast <const SK_MSVC_CatchableType *>  (base + pTypeArray->arrayOfCatchableTypes [i]);
      const auto pType      =
        reinterpret_cast <const SK_MSVC_TypeDescriptor *> (base + pCatchable->pType);

      // The first catchable type is the type of the thrown object, the rest are its bases
      if (i == 0 && SK_Crash_DbgHelp.UnDecorateSymbolName != nullptr)
      {
        // Skip the leading '.' to get the decorated type name (i.e. ".PEAVCResourceException@@")
        if ( SK_Crash_DbgHelp.UnDecorateSymbolName ( &pType->name [1], szType, static_cast <DWORD> (type_len),
                                                       UNDNAME_32_BIT_DECODE | SK_UNDNAME_TYPE_ONLY |
                                                                               SK_UNDNAME_NO_ECSU ) == 0 )
        {
          strncpy_s (szType, type_len, pType->name, _TRUNCATE);
        }

        // UNDNAME_NO_PTR64 is ignored by DbgHelp
        if (char* pszPtr64 = strstr (szType, " __ptr64"))
          memmove (pszPtr64, pszPtr64 + 8, strlen (pszPtr64 + 8) + 1);

        const size_t len = strlen (szType);

        if (len > 2 && strcmp (&szType [len - 2], " *") == 0)
        {
          szType [len - 2] = '\0';
          *pbByPointer     = true;
        }
      }

      // Call what () if this can be caught as std::exception (or std::exception *)
      const bool by_value   = strcmp (pType->name, ".?AVexception@std@@")  == 0;
      const bool by_pointer = strcmp (pType->name, SK_RunLHIfBitness (64, ".PEAVexception@std@@",
                                                                          ".PAVexception@std@@")) == 0;

      if ((by_value || by_pointer) && pObject != nullptr && *szWhat == '\0')
      {
        uint8_t* pThis =
          by_pointer ? *reinterpret_cast <uint8_t **> (pObject)
                     :                                 pObject;

        if (pThis != nullptr)
        {
          const SK_MSVC_PMD& pmd =
            pCatchable->thisDisplacement;

          if (pmd.pdisp >= 0) // Virtual base
          {
            const int* vbtable = *reinterpret_cast <int **> (pThis + pmd.pdisp);
            pThis             += pmd.pdisp + vbtable [pmd.vdisp / sizeof (int)];
          }

          pThis += pmd.mdisp;

          if (const char* szExceptionWhat = reinterpret_cast <std::exception *> (pThis)->what ())
            strncpy_s (szWhat, what_len, szExceptionWhat, _TRUNCATE);
        }
      }
    }
  }

  __except ( GetExceptionCode () == EXCEPTION_ACCESS_VIOLATION ?
                                    EXCEPTION_EXECUTE_HANDLER  : EXCEPTION_CONTINUE_SEARCH )
  {
  }

  return *szType != '\0';
}

std::string
SK_DbgHlp_StackFrame::describe (void) const
{
  if (has_symbol)
    return
      SK_FormatString ("%s%s", inline_frame ? "[Inline] " : "", symbol_name);

  if (hModule != nullptr)
    return
      SK_FormatString ( "+0x%llx", static_cast <unsigned long long> (
                          address - reinterpret_cast <uintptr_t> (hModule) ) );

  return
    SK_FormatString ("0x%llx", static_cast <unsigned long long> (address));
}

size_t
SK_DbgHlp_WalkStack ( HANDLE                               hThread,
                      const CONTEXT&                       context,
                      std::vector <SK_DbgHlp_StackFrame>&  frames,
                      size_t                               max_frames )
{
  frames.clear ();

  if (! ( config.system.handle_crashes && cs_dbghelp  != nullptr
                                       && cs_dbghelp2 != nullptr && ReadAcquire (&__SK_DLL_Refs) > 0 ))
  {
    return 0;
  }

  SK_Crash_ResolveDbgHelp ();
  SK_SymSetOpts           ();

  HANDLE  hProc = SK_GetCurrentProcess ();
  CONTEXT ctx (context);

  STACKFRAME_EX stackframe = { };
                stackframe.StackFrameSize   = sizeof (STACKFRAME_EX);
#ifdef _M_AMD64
                stackframe.AddrPC.Offset    = ctx.Rip;
                stackframe.AddrStack.Offset = ctx.Rsp;
                stackframe.AddrFrame.Offset = ctx.Rbp;
#else /* _M_IX86 */
                stackframe.AddrPC.Offset    = ctx.Eip;
                stackframe.AddrStack.Offset = ctx.Esp;
                stackframe.AddrFrame.Offset = ctx.Ebp;
#endif

  stackframe.AddrPC.Mode    = AddrModeFlat;
  stackframe.AddrStack.Mode = AddrModeFlat;
  stackframe.AddrFrame.Mode = AddrModeFlat;

  std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

  // Return addresses point to the instruction after the call, which may belong to
  //   a different line (or function); look those frames up using the call itself.
  bool caller_frame = false;

  // The size limit guards against endless walks through a corrupted stack
  while ( frames.size () < max_frames &&
            SK_Crash_SafeStackWalk (hProc, hThread, &stackframe, &ctx) )
  {
    const DWORD64 addr =
      stackframe.AddrPC.Offset;

    if (addr == 0)
      break;

    // INLINE_FRAME_CONTEXT (DbgEng.h): { BYTE FrameId; BYTE FrameType; WORD FrameSignature; }
    static constexpr BYTE _STACK_FRAME_TYPE_INLINE = 0x02;

    const ULONG inline_ctx =
      stackframe.InlineFrameContext;

    auto& frame =
      frames.emplace_back ();

    frame.address      = addr;
    frame.inline_frame =
      ( inline_ctx != INLINE_FRAME_CONTEXT_IGNORE &&
        (static_cast <BYTE> (inline_ctx >> 8) & _STACK_FRAME_TYPE_INLINE) );

    if ( GetModuleHandleExA ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
              reinterpret_cast <LPCSTR> (static_cast <uintptr_t> (addr)),
                                  &frame.hModule ) )
    {
      char                              szModName [MAX_PATH + 2] = { };
      GetModuleFileNameA (frame.hModule, szModName, MAX_PATH);

      strncpy_s ( frame.module_name, MAX_PATH,
                    PathFindFileNameA (szModName), _TRUNCATE );
    }

    // Make sure DbgHelp has this frame's module loaded before symbolizing it
    SK_Crash_EnsureSymModule (hProc, addr);

    const DWORD64 lookup_addr =
      caller_frame ? addr - 1 : addr;

    SYMBOL_INFO_PACKAGE sip = { };

    sip.si.SizeOfStruct = sizeof SYMBOL_INFO;
    sip.si.MaxNameLen   = sizeof sip.name;

    IMAGEHLP_LINE64 ihl              = {                    };
                    ihl.SizeOfStruct = sizeof IMAGEHLP_LINE64;

    BOOL bFileAndLine = FALSE;
    BOOL bSymbol      =
      SK_Crash_SafeSymbolizeFrame ( hProc, lookup_addr, inline_ctx,
                                      frame.inline_frame, &sip.si, &ihl, &bFileAndLine );

    if ((! bSymbol) && lookup_addr != addr)
    {
      bSymbol =
        SK_Crash_SafeSymbolizeFrame ( hProc, addr, inline_ctx,
                                        frame.inline_frame, &sip.si, &ihl, &bFileAndLine );
    }

    if (bSymbol)
    {
      frame.has_symbol = true;

      strncpy_s ( frame.symbol_name, sizeof (frame.symbol_name),
                    sip.si.Name, _TRUNCATE );

      if (bFileAndLine && ihl.FileName != nullptr)
      {
        strncpy_s ( frame.file_name, MAX_PATH,
                      ihl.FileName, _TRUNCATE );

        frame.line_number = ihl.LineNumber;
      }
    }

    if (! frame.inline_frame)
      caller_frame = true;
  }

  return
    frames.size ();
}

std::wstring
SK_SEH_SummarizeException (_In_ struct _EXCEPTION_POINTERS* ExceptionInfo, bool crash_handled)
{
  if (ExceptionInfo == nullptr)
    return L"(nullptr)";

  std::wstring
    log_entry;
    log_entry.reserve (16384);

  HMODULE hModSource               = nullptr;
  char    szModName [MAX_PATH + 2] = { };
  HANDLE  hProc                    = SK_GetCurrentProcess ();

#ifdef _M_AMD64
  DWORD64  ip = ExceptionInfo->ContextRecord->Rip;
#else /* _M_IX86 */
  DWORD    ip = ExceptionInfo->ContextRecord->Eip;
#endif

  if (GetModuleHandleEx ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCWSTR)ip,
                              &hModSource )) {
    GetModuleFileNameA (hModSource, szModName, MAX_PATH);
  }

#ifdef _M_AMD64
  DWORD64 BaseAddr =
#else /* _M_IX86 */
  DWORD   BaseAddr =
#endif
    SK_SymGetModuleBase ( hProc, ip );

  char       szDupName [MAX_PATH + 2] = { };
  strncpy_s (szDupName, MAX_PATH, szModName, _TRUNCATE);
  char* pszShortName =
             szDupName;

  PathStripPathA (pszShortName);

#define log_entry_format log_entry.append (SK_FormatStringW

  if (crash_handled)
  {
#ifdef _M_IX86
    if (config.compatibility.auto_large_address_patch)
    {
      if (! SK_PE32_IsLargeAddressAware ())
      {     SK_PE32_MakeLargeAddressAwareCopy ();

        // Turn this off to prevent a deathloop of unsuccessful patches in games with launchers :)
        config.compatibility.auto_large_address_patch = false;

        SK_SaveConfig  ();
        SK_MessageBox  ( L"Applied 32-bit LAA (Large Address Aware) Patch in Response to Crash",
                           L"[Special K Patch]", MB_ICONEXCLAMATION | MB_APPLMODAL | MB_OK );
        SK_RestartGame ();
      }
    }
#endif
    const wchar_t* desc = L"";

    switch (ExceptionInfo->ExceptionRecord->ExceptionCode)
    {
      case EXCEPTION_ACCESS_VIOLATION:
        desc = L"\t<< EXCEPTION_ACCESS_VIOLATION >>";
               //L"The thread tried to read from or write to a virtual address "
               //L"for which it does not have the appropriate access.";
        break;

      case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        desc = L"\t<< EXCEPTION_ARRAY_BOUNDS_EXCEEDED >>";
               //L"The thread tried to access an array element that is out of "
               //L"bounds and the underlying hardware supports bounds checking.";
        break;

      case EXCEPTION_BREAKPOINT:
        desc = L"\t<< EXCEPTION_BREAKPOINT >>";
               //L"A breakpoint was encountered.";
        break;

      case EXCEPTION_DATATYPE_MISALIGNMENT:
        desc = L"\t<< EXCEPTION_DATATYPE_MISALIGNMENT >>";
               //L"The thread tried to read or write data that is misaligned on "
               //L"hardware that does not provide alignment.";
        break;

      case EXCEPTION_FLT_DENORMAL_OPERAND:
        desc = L"\t<< EXCEPTION_FLT_DENORMAL_OPERAND >>";
               //L"One of the operands in a floating-point operation is denormal.";
        break;

      case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        desc = L"\t<< EXCEPTION_FLT_DIVIDE_BY_ZERO >>";
               //L"The thread tried to divide a floating-point value by a "
               //L"floating-point divisor of zero.";
        break;

      case EXCEPTION_FLT_INEXACT_RESULT:
        desc = L"\t<< EXCEPTION_FLT_INEXACT_RESULT >>";
               //L"The result of a floating-point operation cannot be represented "
               //L"exactly as a decimal fraction.";
        break;

      case EXCEPTION_FLT_INVALID_OPERATION:
        desc = L"\t<< EXCEPTION_FLT_INVALID_OPERATION >>";
        break;

      case EXCEPTION_FLT_OVERFLOW:
        desc = L"\t<< EXCEPTION_FLT_OVERFLOW >>";
               //L"The exponent of a floating-point operation is greater than the "
               //L"magnitude allowed by the corresponding type.";
        break;

      case EXCEPTION_FLT_STACK_CHECK:
        desc = L"\t<< EXCEPTION_FLT_STACK_CHECK >>";
               //L"The stack overflowed or underflowed as the result of a "
               //L"floating-point operation.";
        break;

      case EXCEPTION_FLT_UNDERFLOW:
        desc = L"\t<< EXCEPTION_FLT_UNDERFLOW >>";
               //L"The exponent of a floating-point operation is less than the "
               //L"magnitude allowed by the corresponding type.";
        break;

      case EXCEPTION_ILLEGAL_INSTRUCTION:
        desc = L"\t<< EXCEPTION_ILLEGAL_INSTRUCTION >>";
               //L"The thread tried to execute an invalid instruction.";
        break;

      case EXCEPTION_IN_PAGE_ERROR:
        desc = L"\t<< EXCEPTION_IN_PAGE_ERROR >>";
               //L"The thread tried to access a page that was not present, "
               //L"and the system was unable to load the page.";
        break;

      case EXCEPTION_INT_DIVIDE_BY_ZERO:
        desc = L"\t<< EXCEPTION_INT_DIVIDE_BY_ZERO >>";
               //L"The thread tried to divide an integer value by an integer "
               //L"divisor of zero.";
        break;

      case EXCEPTION_INT_OVERFLOW:
        desc = L"\t<< EXCEPTION_INT_OVERFLOW >>";
               //L"The result of an integer operation caused a carry out of the "
               //L"most significant bit of the result.";
        break;

      case EXCEPTION_INVALID_DISPOSITION:
        desc = L"\t<< EXCEPTION_INVALID_DISPOSITION >>";
               //L"An exception handler returned an invalid disposition to the "
               //L"exception dispatcher.";
        break;

      case EXCEPTION_NONCONTINUABLE_EXCEPTION:
        desc = L"\t<< EXCEPTION_NONCONTINUABLE_EXCEPTION >>";
               //L"The thread tried to continue execution after a noncontinuable "
               //L"exception occurred.";
        break;

      case EXCEPTION_PRIV_INSTRUCTION:
        desc = L"\t<< EXCEPTION_PRIV_INSTRUCTION >>";
               //L"The thread tried to execute an instruction whose operation is "
               //L"not allowed in the current machine mode.";
        break;

      case EXCEPTION_SINGLE_STEP:
        desc = L"\t<< EXCEPTION_SINGLE_STEP >>";
               //L"A trace trap or other single-instruction mechanism signaled "
               //L"that one instruction has been executed.";
        break;

      case EXCEPTION_STACK_OVERFLOW:
        desc = L"\t<< EXCEPTION_STACK_OVERFLOW >>";
               //L"The thread used up its stack.";
        break;

      case EXCEPTION_MSVC_CPP:
        desc = L"\t<< EXCEPTION_MSVC_CPP >>";
               //L"A Microsoft C++ exception occurred.";
        break;
    }

    log_entry.append (L"--------------------------------------------------------------------------------------------------\n");
    if (*desc != L'\0') log_entry_format (L"[! Except !] %s\n", desc));
    else                log_entry_format (L"[! Except !] Non-SEH Exception:\t%08x\n",
                                ExceptionInfo->ExceptionRecord->ExceptionCode));

    if ( ExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_MSVC_CPP &&
         cs_dbghelp != nullptr && cs_dbghelp2 != nullptr )
    {
      char szType [512] = { };
      char szWhat [512] = { };
      bool bByPointer   = false;

      SK_Crash_ResolveDbgHelp ();

      std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

      if ( SK_SEH_DecodeCxxException ( ExceptionInfo->ExceptionRecord,
                                         szType, sizeof (szType),
                                         szWhat, sizeof (szWhat), &bByPointer ) )
      {
        log_entry.append (L"--------------------------------------------------------------------------------------------------\n");

        log_entry_format (L"[ CxxThrow ]  ~ Type.....: %hs%ws\n", szType,
                                             bByPointer ? L" (thrown by pointer)" : L""));

        if (*szWhat != '\0')
          log_entry_format (L"[ CxxThrow ]  # what ()..: \"%hs\"\n", szWhat));
      }
    }

    log_entry.append (L"--------------------------------------------------------------------------------------------------\n");

    if (hModSource)
      SK_FreeLibrary (hModSource);
  }

  wchar_t* wszThreadDescription = nullptr;

  if (SUCCEEDED (GetCurrentThreadDescription (&wszThreadDescription)))
  {
    if ( wszThreadDescription     != nullptr &&
         wszThreadDescription [0] != L'\0' )
    {
      log_entry_format ( L"[  Thread  ]  ~ Name.....: \"%s\"\n",
                           wszThreadDescription));
    }
  }

  LocalFree (wszThreadDescription);

  log_entry_format (L"[ FaultMod ]  # File.....: '%hs'\n",  szModName));
#ifdef _M_IX86
  log_entry_format (L"[ FaultMod ]  * EIP Addr.: %hs+%08Xh\n", pszShortName, ip-BaseAddr));

  log_entry_format ( L"[StackFrame] <-> Eip=%08xh, Esp=%08xh, Ebp=%08xh\n",
                       ip,
                         ExceptionInfo->ContextRecord->Esp,
                         ExceptionInfo->ContextRecord->Ebp ));
  log_entry_format ( L"[StackFrame] >-< Esi=%08xh, Edi=%08xh\n",
                       ExceptionInfo->ContextRecord->Esi,
                         ExceptionInfo->ContextRecord->Edi ));

  log_entry_format ( L"[  GP Reg  ]   eax:    0x%08x    ebx:    0x%08x\n",
                     ExceptionInfo->ContextRecord->Eax,
                     ExceptionInfo->ContextRecord->Ebx ));
  log_entry_format ( L"[  GP Reg  ]   ecx:    0x%08x    edx:    0x%08x\n",
                     ExceptionInfo->ContextRecord->Ecx,
                     ExceptionInfo->ContextRecord->Edx ));
  log_entry_format ( L"[ GP Flags ]   EFlags: 0x%08x\n",
                     ExceptionInfo->ContextRecord->EFlags ));
#else /* _M_AMD64 */
  log_entry_format ( L"[ FaultMod ]  * RIP Addr.: %hs+%ph\n",
                       pszShortName, (LPVOID)((uintptr_t)ip-(uintptr_t)BaseAddr)));

  log_entry_format ( L"[StackFrame] <-> Rip=%016llxh, Rsp=%016llxh, Rbp=%016llxh\n",
                     ip,
                       ExceptionInfo->ContextRecord->Rsp,
                       ExceptionInfo->ContextRecord->Rbp ));
  log_entry_format ( L"[StackFrame] >-< Rsi=%016llxh, Rdi=%016llxh\n",
                     ExceptionInfo->ContextRecord->Rsi,
                     ExceptionInfo->ContextRecord->Rdi ));

  log_entry_format ( L"[  GP Reg  ]   rax:    0x%016llx    rbx:    0x%016llx\n",
                     ExceptionInfo->ContextRecord->Rax,
                     ExceptionInfo->ContextRecord->Rbx ));
  log_entry_format ( L"[  GP Reg  ]   rcx:    0x%016llx    rdx:    0x%016llx\n",
                     ExceptionInfo->ContextRecord->Rcx,
                     ExceptionInfo->ContextRecord->Rdx ));
  log_entry_format ( L"[  GP Reg  ]   r8:     0x%016llx    r9:     0x%016llx\n",
                     ExceptionInfo->ContextRecord->R8,
                     ExceptionInfo->ContextRecord->R9 ));
  log_entry_format ( L"[  GP Reg  ]   r10:    0x%016llx    r11:    0x%016llx\n",
                     ExceptionInfo->ContextRecord->R10,
                     ExceptionInfo->ContextRecord->R11 ));
  log_entry_format ( L"[  GP Reg  ]   r12:    0x%016llx    r13:    0x%016llx\n",
                     ExceptionInfo->ContextRecord->R12,
                     ExceptionInfo->ContextRecord->R13 ));
  log_entry_format ( L"[  GP Reg  ]   r14:    0x%016llx    r15:    0x%016llx\n",
                     ExceptionInfo->ContextRecord->R14,
                     ExceptionInfo->ContextRecord->R15 ));
  log_entry_format ( L"[ GP Flags ]   EFlags: 0x%08x\n",
                  ExceptionInfo->ContextRecord->EFlags ));

  if ( ExceptionInfo->ContextRecord->Dr0 != 0x0 ||
       ExceptionInfo->ContextRecord->Dr1 != 0x0 )
  {
    log_entry_format ( L"[ DebugReg ]   dr0:    0x%016llx    dr1:    0x%016llx\n",
                    ExceptionInfo->ContextRecord->Dr0,
                    ExceptionInfo->ContextRecord->Dr1 ));
  }

  if ( ExceptionInfo->ContextRecord->Dr2 != 0x0 ||
       ExceptionInfo->ContextRecord->Dr3 != 0x0 )
  {
    log_entry_format ( L"[ DebugReg ]   dr2:    0x%016llx    dr3:    0x%016llx\n",
                    ExceptionInfo->ContextRecord->Dr2,
                    ExceptionInfo->ContextRecord->Dr3 ));
  }

  if ( ExceptionInfo->ContextRecord->Dr6 != 0x0 ||
       ExceptionInfo->ContextRecord->Dr7 != 0x0 )
  {
    log_entry_format ( L"[ DebugReg ]   dr6:    0x%016llx    dr7:    0x%016llx\n",
                    ExceptionInfo->ContextRecord->Dr6,
                    ExceptionInfo->ContextRecord->Dr7 ));
  }
#endif

  log_entry.append (
    L"--------------------------------------------------------------------------------------------------\n");

  size_t max_symbol_len = 0,
         max_module_len = 0,
         max_file_len   = 0;

  struct stack_entry_s {
    stack_entry_s ( const char* szShortName, const char* szSymbolName,
                    const char* szFileName,        int   uiLineNum )
    {
      strncpy_s ( short_mod_name, 64,
                  szShortName,    _TRUNCATE );
      strncpy_s ( symbol_name,    512,
                  szSymbolName,   _TRUNCATE );
      strncpy_s ( file_name,      MAX_PATH,
                  szFileName,     _TRUNCATE );

      mod_len  = strlen (short_mod_name);
      sym_len  = strlen (symbol_name);
      file_len = strlen (file_name);

      line_number = uiLineNum;
    }

    stack_entry_s ( const char* szShortName, const char* szSymbolName )
    {
      strncpy_s ( short_mod_name, 64,
                  szShortName,    _TRUNCATE );
      strncpy_s ( symbol_name,    512,
                  szSymbolName,   _TRUNCATE );

      mod_len  = strlen (short_mod_name);
      sym_len  = strlen (symbol_name);

     *file_name   = '\0';
      file_len    = 0;
      line_number = 0;
    }

    char     short_mod_name [64]           = { }; size_t mod_len  = 0;
    char     symbol_name    [512]          = { }; size_t sym_len  = 0;
    char     file_name      [MAX_PATH + 2] = { }; size_t file_len = 0;
    unsigned line_number                   =  0 ;
  };

  std::vector <stack_entry_s> stack_entries;
  stack_entries.reserve (64);

  std::vector <SK_DbgHlp_StackFrame> frames;

  SK_DbgHlp_WalkStack ( SK_GetCurrentThread (),
                          *ExceptionInfo->ContextRecord, frames );

  for ( const auto& frame : frames )
  {
    const std::string symbol_name =
      frame.describe ();

    const char* szModule =
      frame.hModule != nullptr ? frame.module_name
                               : "Unknown Module";

    if (frame.line_number != 0)
    {
      stack_entries.emplace_back (
        szModule, symbol_name.c_str (),
          frame.file_name, static_cast <int> (frame.line_number)
      );
    }

    else
    {
      stack_entries.emplace_back (
        szModule, symbol_name.c_str ()
      );
    }

    auto& entry =
      stack_entries.back ();

    max_symbol_len =
      std::max (entry.sym_len,  max_symbol_len);
    max_module_len =
      std::max (entry.mod_len,  max_module_len);
    max_file_len =
      std::max (entry.file_len, max_file_len);
  }

  for (auto& stack_entry : stack_entries)
  {
    if (stack_entry.line_number == 0)
    {
      log_entry_format ( L" %*hs >  %*hs\n",
                           max_module_len,
                           stack_entry.short_mod_name,
                             max_symbol_len,
                             stack_entry.symbol_name ));
    }

    else
    {
      log_entry_format
              ( L" %*hs >  %*hs  <%*hs:%lu>\n",
               max_module_len,   stack_entry.short_mod_name,
                 max_symbol_len, stack_entry.symbol_name,
                    max_file_len, stack_entry.file_name,
                      stack_entry.line_number ));
    }
  }

  log_entry.append (L"--------------------------------------------------------------------------------------------------\n\n");

  return log_entry;
}

#ifdef _WIN64
# include <../depends/src/SKinHook/hde/hde64.h>
#else
# include <../depends/src/SKinHook/hde/hde32.h>
#endif

LPVOID
SKX_GetNextInstruction (LPVOID addr)
{
#ifdef _WIN64
  hde64s               disasm = { };
  hde64_disasm (addr, &disasm);
#else
  hde32s               disasm = { };
  hde32_disasm (addr, &disasm);
#endif

  if (    ( disasm.flags & (F_ERROR | F_ERROR_LENGTH) ) ||
       0 == disasm.len
     )      disasm.len = 1;

  return
    (LPVOID)((uintptr_t)addr + disasm.len);
}

// final:  The exception will not be raised again if this returns, so do not wait
//           for it to repeat before ending the process.
LONG
SK_Crash_HandleException ( _In_ struct _EXCEPTION_POINTERS *ExceptionInfo,
                                                      bool  final )
{
  const bool ending =
    ReadAcquire (&__SK_DLL_Ending) != 0;
  // Sadly, if this ever happens, there's no way to report the problem, so just
  //   terminate with exit code = -666.
  if (ending)
  {
    if (SK_IsDebuggerPresent ())
    {
      __debugbreak ();
    }

    else
    {
      // Notify anything that was waiting for injection into this game,
      //   we didn't quite live that long :)
      SK_RunOnce (SK_Inject_BroadcastExitNotify ());
    }
  }

  SK_TLS* pTLS =
    SK_TLS_Bottom ();

  ////CONTEXT          last_ctx = pTLS != nullptr ? pTLS->debug.last_ctx : CONTEXT          { };
  ////EXCEPTION_RECORD last_exc = pTLS != nullptr ? pTLS->debug.last_exc : EXCEPTION_RECORD { };


  //if ( (ExceptionInfo->ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) &&
  //     SK_IsDebuggerPresent () )
  //{
  //  __debugbreak ();
  //}

  // At the top, and once more if something was patched since the last (suppressed) crash
  static std::atomic <const wchar_t *> last_summary = nullptr;

  if ( const wchar_t* wszSummary  = SK_LivePatch_GetSummary ();
                      wszSummary != nullptr && last_summary.exchange (wszSummary) != wszSummary )
  {
    crash_log->LogEx (false, L"\n%ws", wszSummary);
  }

  SK_RunOnce (
  {
    std::wstring hw_status =
      L"==================================================================================================\n";

    MEMORYSTATUSEX
      msex          = {           };// Mmmm, sex.
      msex.dwLength = sizeof (msex);

    GlobalMemoryStatusEx (&msex);

    PROCESS_MEMORY_COUNTERS_EX
      pmc_ex    = {             };
      pmc_ex.cb = sizeof (pmc_ex);

/*
#if   0
    if (SK_WMI_CPUStats->num_cpus > 1)
    {
      log_entry.append (
        SK_FormatStringW (
          L"<+> Aggregate CPU Load: %lu%%", ReadAcquire (&SK_WMI_CPUStats->cpus [SK_WMI_CPUStats->num_cpus].
          )
        )
      );

      double dTemp = (double)
        SK_WMI_CPUStats->cpus [SK_WMI_CPUStats->num_cpus].temp_c;s

      if (dTemp > 0.0)
      {
        extern std::string
        SK_FormatTemperature (double in_temp, SK_UNITS in_unit, SK_UNITS out_unit, SK_TLS* pTLS);

        log_entry.append (
          std::wstring (L", Temperature: ") +
            SK_UTF8ToWideChar (
              SK_FormatTemperature (
                dTemp,
                  Celsius,
                    config.system.prefer_fahrenheit ? Fahrenheit :
                                                      Celsius, pTLS )
            )
        );
      }

      log_entry.append (L"\n");
    }
#endif
*/

    if ( GetProcessMemoryInfo (
           GetCurrentProcess ( ), (PROCESS_MEMORY_COUNTERS *)&pmc_ex,
                                                              pmc_ex.cb ) )
    {
      hw_status.append (
        SK_FormatStringW (
          L" <+> System Memory Load....: %lu%%\n", msex.dwMemoryLoad
        )
      );

      hw_status.append (
        SK_FormatStringW (
          L"  # Current Working Set....: %6.3f GiB  (Max Used: %6.3f GiB out of Total Physical: %6.3f GiB)\n",
            (float)((double)pmc_ex.WorkingSetSize     / (1024.0 * 1024.0 * 1024.0)),
            (float)((double)pmc_ex.PeakWorkingSetSize / (1024.0 * 1024.0 * 1024.0)),
            (float)((double)msex.ullTotalPhys         / (1024.0 * 1024.0 * 1024.0))
        )
      );
      hw_status.append (
        SK_FormatStringW (
          L"  # Current Virtual Memory.: %6.3f GiB  (Max Used: %6.3f GiB)\n\n",
            (float)((double)pmc_ex.PrivateUsage      / (1024.0 * 1024.0 * 1024.0)),
            (float)((double)pmc_ex.PeakPagefileUsage  / (1024.0 * 1024.0 * 1024.0))
        )
      );

      if (SK_GPU_GetVRAMUsed (0) > 0)
      {
        if (SK_GPU_GetGPULoad (0) > 0.0f)
        {
          hw_status.append (
            SK_FormatStringW (
              L" <+> GPU0 Load.............: %5.2f%%", SK_GPU_GetGPULoad (0)
            )
          );
          if (SK_GPU_GetTempInC (0) > 0.0f)
          {
            hw_status.append (
              SK_FormatStringW (
                L" at %5.2f°C", SK_GPU_GetTempInC (0)
              )
            );
          }
          hw_status.append (L"\n");
        }
        if (config.textures.d3d11.cache && SK_D3D11_Textures->Entries_2D.load () > 0)
        {
          hw_status.append (
            SK_FormatStringW (
              L"  - D3D11 Textures Cached..: %lu (%6.3f GiB Used, Quota: %6.3f GiB); %lu Evictions / %lu Hits\n",
                        SK_D3D11_Textures->Entries_2D.load        (),
        (float)((double)SK_D3D11_Textures->AggregateSize_2D.load  () / (1024.0 * 1024.0 * 1024.0)),
        (float)((double)config.textures.cache.max_size               / (                  1024.0)),
                        SK_D3D11_Textures->Evicted_2D.load        (),
                        SK_D3D11_Textures->RedundantLoads_2D.load ()
            )
          );
        }
        hw_status.append (
          SK_FormatStringW (
            L"  - Current VRAM In Use....: %6.3f GiB / Max Useable VRAM: %6.3f GiB\n",
            (float)((double)SK_GPU_GetVRAMUsed   (0) / (1024.0 * 1024.0 * 1024.0)),
            (float)((double)SK_GPU_GetVRAMBudget (0) / (1024.0 * 1024.0 * 1024.0))
          )
        );
      }
    }

    hw_status.append (
      L"=================================================================================================="
    );

    crash_log->LogEx (false, L"\n%ws\n\n", hw_status.c_str ());
  });

#ifdef    _M_AMD64
#  define _IP       Rip
#  define _IP_TEXT "RIP"
#else
#  define _IP       Eip
#  define _IP_TEXT "EIP"
#endif

  // Without thread-local storage, the history has to be shared by all threads;
  //   that is imprecise, but with no history at all an exception that keeps
  //     happening would never be recognized as a repeat, and would be retried
  //       (and written to the log) forever.
  static CONTEXT          dummy_ctx = { };
  static EXCEPTION_RECORD dummy_exc = { };
  static LONG             dummy_seq =  0 ;

  // The exception code is what says whether anything was recorded, the
  //   instruction pointer cannot be used for that; it is legitimately zero
  //     when the fault is a call through a null function pointer, and that
  //       exception would look like the thread's first every time.
  bool first_time_for_tid =
    ( pTLS != nullptr ? pTLS->debug.last_exc.ExceptionCode == 0
                      :            dummy_exc.ExceptionCode == 0 );

  auto& last_ctx        = pTLS != nullptr ? pTLS->debug.last_ctx          : dummy_ctx;
  auto& last_exc        = pTLS != nullptr ? pTLS->debug.last_exc          : dummy_exc;
  auto& repeat_sequence = pTLS != nullptr ? pTLS->debug.exception_repeats : dummy_seq;

  bool  repeated        = false;

  if (first_time_for_tid)
  {
    last_ctx        = *ExceptionInfo->ContextRecord;
    last_exc        = *ExceptionInfo->ExceptionRecord;
    repeat_sequence = 0;
  }

  else
  {
    repeated =
      ( last_exc.ExceptionAddress/*_IP*/ == ExceptionInfo->ExceptionRecord->ExceptionAddress/*ContextRecord->_IP*/ );
  }

  // On second chance it's pretty clear that no exception handler exists,
  //   terminate the software.
//const bool repeated = ( 0 == memcmp (&last_ctx, ExceptionInfo->ContextRecord,   sizeof CONTEXT)         ) &&
//                      ( 0 == memcmp (&last_exc, ExceptionInfo->ExceptionRecord, sizeof EXCEPTION_RECORD) );
  const bool non_continue =                      (ExceptionInfo->ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) ==
                                                                                                   EXCEPTION_NONCONTINUABLE;

  repeat_sequence =
    ( repeated ? ++repeat_sequence
               :   0 );

  if (ExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_MSVC_CPP)
  {
    // Immediately crash out rather than returning execution to the [[noreturn]] function that raised this exception.
    repeat_sequence = 2;
  }

  last_ctx = *ExceptionInfo->ContextRecord;
  last_exc = *ExceptionInfo->ExceptionRecord;

  if (config.system.suppress_crashes && repeat_sequence < 64 && pTLS != nullptr)
  {
    LPVOID pExceptionAddr =
      *reinterpret_cast <LPVOID *> (&ExceptionInfo->ContextRecord->_IP);

    bool new_exception =
        pTLS->debug.suppressed_addrs.emplace (pExceptionAddr).second;

    if (pTLS->debug.suppressed_addrs.size () > 3)
      SK_RunOnce (MessageBeep (MB_ICONEXCLAMATION));

    ExceptionInfo->ExceptionRecord->
      ExceptionFlags &= ~EXCEPTION_NONCONTINUABLE;

    if (new_exception)
    {
      auto base_addr =
        static_cast <uintptr_t> (
          SK_SymGetModuleBase (GetCurrentProcess (), (DWORD_PTR)pExceptionAddr)
        );

      std::wstring callsite =
        SK_FormatStringW (L"Unhandled Exception ("
                     _L(_IP_TEXT)  L": %ws+%08xh) Ignored; "//  < Best Guess Symbol Name: \"%hs\" >"
                          "Safety Not Guaranteed (!!)",
                          SK_GetModuleName (
                            SK_GetModuleFromAddr (pExceptionAddr) ).c_str (),
                    reinterpret_cast <uintptr_t> (pExceptionAddr) - base_addr//,
//SK_GetSymbolNameFromModuleAddr (SK_GetModuleFromAddr (pExceptionAddr),
                        //reinterpret_cast <uintptr_t> (pExceptionAddr) - base_addr).c_str ()
        );

      crash_log->Log   (        L"   Unhandled Top-Level Exception (%x):\n",
                                   ExceptionInfo->ExceptionRecord->ExceptionCode );
      crash_log->LogEx ( false, L"%ws",
        SK_SEH_SummarizeException (ExceptionInfo, true).c_str ()
                       );

      fflush (crash_log->fLog);

      SK_ImGui_Warning (callsite.c_str ());
    }

    struct thread_rewrite_s
    {
    public:
      thread_rewrite_s (PCONTEXT pContext)
      {
        context = *pContext;

        auto* _InstPtr =
          reinterpret_cast <uintptr_t*> (
            &pContext->_IP
          );

        using  NtContinue_pfn = NTSTATUS (NTAPI*)(PCONTEXT, BOOLEAN);
        static NtContinue_pfn
               NtContinue = (NtContinue_pfn)SK_GetProcAddress (L"NtDll", "NtContinue");

        if (NT_SUCCESS (NtContinue (&context, FALSE)))
                        *pContext =  context;
        else
        {
          *_InstPtr =
            reinterpret_cast <std::remove_pointer <decltype       ( _InstPtr)>::type>
              ( SKX_GetNextInstruction (reinterpret_cast <LPVOID> (*_InstPtr)) );
        }

#if 1
        if ( DuplicateHandle ( GetCurrentProcess (), GetCurrentThread (),
                               GetCurrentProcess (), &hThread, THREAD_SUSPEND_RESUME |
                                                               THREAD_SET_CONTEXT,
                                                                 FALSE, 0x0
                             )
           )
        {
          WritePointerRelease (
            (volatile PVOID *)&_this, this
          );                          this->context =
                                          *pContext;

          static std::atomic_intmax_t
                   __ignored_exceptions;

          HANDLE
            hContextManipulator =
              SK_Thread_CreateEx
              ([](LPVOID user) -> DWORD
                {
                  auto *pRewrite =
                    static_cast <thread_rewrite_s *> (user);

                  if (pRewrite->hThread != 0)
                  {
                    CONTEXT origContext = {};

                    SuspendThread    (pRewrite->hThread);

                    if (GetThreadContext (pRewrite->hThread, &origContext))
                        SetThreadContext (pRewrite->hThread, &pRewrite->context);

                    delete
                      (thread_rewrite_s *)ReadPointerAcquire ((volatile PVOID *)&pRewrite->_this);

                    ResumeThread   (pRewrite->hThread);
                    SK_CloseHandle (pRewrite->hThread);

                    ++__ignored_exceptions;
                  }

                  SK_Thread_CloseSelf ();

                  return 0;
                }, SK_FormatStringW (
                      L"[SK] Crash Suppressor ([%02lu]::tid=%x)",
                        __ignored_exceptions.load (),
                            SK_GetCurrentThreadId ()
                                    )   .   c_str (),
                this
              );

         // Suspend ourself and expect to magically jump somewhere, as if nothing happend ;)

          //  This Code Never Finishes
          // --------------------------
          //
          //   Context is re-written while this thread is suspended in order to move execution out
          //     of here and back into the original call site that raised the unhandled exception.
          //
          SK_WaitForSingleObject (hContextManipulator, 1500);

          // Failed?!  Wake up in 33 ms and briefly leak memory ( ...leak ends with a crash! :P )

          DWORD                                        dwExitCode = DWORD_MAX;
          if (GetExitCodeThread (hContextManipulator, &dwExitCode))
          {
            // Is thread still active for some reason?
            if (dwExitCode == STILL_ACTIVE)
              WritePointerRelease ((volatile LPVOID *)&_this, nullptr); // Do not delete this
          }

          //  ==>  Sayonara, time to die.  ( Memory Leak Solved In Firey Explosion, hurrah! )
          *pContext = context;
        }
#else
        context = *pContext;

        if (pExceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_NONCONTINUABLE_EXCEPTION)
        {
          using  NtContinue_pfn = NTSTATUS (NTAPI*)(PCONTEXT, BOOLEAN);
          static NtContinue_pfn
                 NtContinue = (NtContinue_pfn)SK_GetProcAddress (L"NtDll", "NtContinue");

          if (NT_SUCCESS (NtContinue (&context, FALSE)))
                          *pContext =  context;
          else
          {
            auto* _InstPtr =
              reinterpret_cast <uintptr_t*> (
                &pExceptionInfo->ContextRecord->_IP
              );

            *_InstPtr =
              reinterpret_cast <std::remove_pointer <decltype       ( _InstPtr)>::type>
                ( SKX_GetNextInstruction (reinterpret_cast <LPVOID> (*_InstPtr)) );
          }
        }
#endif
      }

    private :
      CONTEXT  context;
      HANDLE   hThread = INVALID_HANDLE_VALUE;
      volatile  thread_rewrite_s*
              _this    = nullptr;
      DWORD    dwTid   = SK_Thread_GetCurrentId ();
    };

    ////// Leaks memory if rewrite's spawned crash suppression thread fails
    auto rewrite =
      new thread_rewrite_s (
        ExceptionInfo->ContextRecord
      );

    UNREFERENCED_PARAMETER (rewrite);

    // ... if execution reaches here, it is well and truly Game Over! :(
    return
      EXCEPTION_CONTINUE_EXECUTION;
  }


  crash_log->Log   (        L"   Unhandled Top-Level Exception (%x):\n",
                               ExceptionInfo->ExceptionRecord->ExceptionCode );
  crash_log->LogEx ( false, L"%ws",
    SK_SEH_SummarizeException (ExceptionInfo, true).c_str ()
                   );

  fflush (crash_log->fLog);


  if ( final                                 ||
       (non_continue && repeat_sequence > 1) ||
                        repeat_sequence > 2 ) /*&&
      (ExceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT)*/ //)
  {
    // Stop injection on crash
    if (SK_GetFramesDrawn () > 1)
    { 
      SK_Inject_BroadcastExitNotify ();
    }

    if ( ExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_PRIV_INSTRUCTION ||
         ExceptionInfo->ExceptionRecord->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION )
    {
      if (
        SK_GetModuleHandleW (
          SK_RunLHIfBitness (64, L"RTSSHooks64.dll",
                                 L"RTSSHooks.dll") )
         )
      {
        SK_RunOnce (
          SK_MessageBox (
            L"The game has crashed, and the suspected cause is RivaTuner Statistics Server.\r\n\r\n"
            L"\tPlease ensure that RTSS is configured to use 'Detours Compatible' mode.",
              L"Illegal / Privileged Instruction", MB_OK | MB_ICONWARNING
          )
        );
      }
    }

    if (! config.system.handle_crashes)
    {
      SK_TerminateProcess (0xdeadbeef);
    }

    if (pTLS != nullptr)
        pTLS->debug.last_chance = true;

    // Hide the game window before doing anything slow, or attempting to display
    //   any messages for the user...
    //
    //  * This works even if the window's thread is hung or has crashed.
    //
    SK_DWM_HideWindow (game_window.hWnd);

    wchar_t                wszOutDir [MAX_PATH * 2 + 1] = { };
    SK_Crash_GetOutputDir (wszOutDir);

    // Must happen before relocating logs, which takes locks, and before
    //   SK_SelfDestruct (...), which changes the state being dumped.
    SK_Crash_WriteMiniDump (ExceptionInfo, wszOutDir);

    wchar_t   wszFindPattern [MAX_PATH * 2 + 1] = { };
    lstrcatW (wszFindPattern, SK_GetConfigPath ());
    lstrcatW (wszFindPattern,    LR"(logs\*.log)");

    WIN32_FIND_DATA fd    = { };
    HANDLE          hFind =
      FindFirstFileW (wszFindPattern, &fd);

    if (hFind != INVALID_HANDLE_VALUE)
    {
      wchar_t wszBaseDir [MAX_PATH * 2 + 1] = { };

      lstrcatW (wszBaseDir, SK_GetConfigPath ( ));
      lstrcatW (wszBaseDir, LR"(logs\)");

      wchar_t wszOrigPath [MAX_PATH + 2] = { };
      wchar_t wszDestPath [MAX_PATH + 2] = { };

      size_t files = 0UL;

      do
      {
        if (fd.dwFileAttributes != INVALID_FILE_ATTRIBUTES)
        {
          *wszOrigPath = L'\0';
          *wszDestPath = L'\0';

          lstrcatW (wszOrigPath, wszBaseDir);
          lstrcatW (wszOrigPath, fd.cFileName);

          lstrcatW (wszDestPath, wszOutDir);
          lstrcatW (wszDestPath, fd.cFileName);

          SK_CreateDirectoriesEx (wszDestPath, false);

          if (! StrStrIW (wszOrigPath, L"installer.log"))
          {
            iSK_Logger*       log_file = nullptr;

            std::array <iSK_Logger *, 7> logs {
              dll_log.getPtr (), steam_log.getPtr (),
                                  epic_log.getPtr (), crash_log.getPtr (),
                                                     game_debug.getPtr (),
                                   tex_log.getPtr (),
                                budget_log.getPtr ()
            };

            for ( auto log : logs )
            {
              if (log->name.find (fd.cFileName) != std::wstring::npos)
              {
                log_file = log;
                break;
              }
            }

            ++files;

            bool locked = false;

            if ( log_file       != nullptr &&
                 log_file->fLog != nullptr &&
                 log_file       != crash_log.getPtr () )
            {
              if (0 == InterlockedCompareExchange (&log_file->relocated, 1, 0))
              {
                                          log_file->lockless = false;
                fflush (log_file->fLog);  log_file->lock ();
                fclose (log_file->fLog);

                locked = true;
              }

              else
                SK_Thread_SpinUntilAtomicMin (&log_file->relocated, 2);
            }

            SK_File_FullCopy         (wszOrigPath, wszDestPath);
            SK_File_SetNormalAttribs (wszDestPath);

            if ( log_file != nullptr &&
                 log_file != crash_log.getPtr () )
            {
              log_file->name = wszDestPath;
              log_file->fLog = _wfopen (log_file->name.c_str (), L"at,ccs=UTF-8");

              if (locked)
              {
                locked = false;
                log_file->unlock ();
              }

              InterlockedIncrement (&log_file->relocated);
            }

            if ( log_file       != nullptr &&
                (log_file->fLog == nullptr ||
                                   locked  ||
                 log_file       == crash_log.getPtr ()) )
            {
              if (locked)
              {
                locked = false;
                log_file->unlock ();
              }
            }
          }

          if (! DeleteFileW (wszOrigPath))
          {
            //SK_File_SetHidden (wszOrigPath, true);
          }
        }
      } while (FindNextFileW (hFind, &fd) != 0);

      FindClose (hFind);
    }

    crash_log->lines++;

    SK_COMPAT_WarnIfRTSSIsIncompatible ();

    if (! config.system.silent_crash && (! ReadAcquire (&__SK_DLL_Ending)))
    {
      if (! crash_sound->play ())
      {
        // If we cannot play the sound, then give a message box so we don't
        //   appear to have vanished without a trace...
        SK_MessageBox ( L"Application Crashed (Unable to Play Sound)!",
                          L"Special K Crash Handler [Abnormal Termination]",
                            MB_OK | MB_ICONERROR );
      }
    }

    InterlockedExchange (&__SK_Crashed, 1);

    crash_log->unlock ();

    // Shutdown the module gracefully
    SK_SelfDestruct     (   );
    SK_TerminateProcess (0x3);

    return EXCEPTION_EXECUTE_HANDLER;
  }

  last_ctx = *ExceptionInfo->ContextRecord;
  last_exc = *ExceptionInfo->ExceptionRecord;

  if (ending)
  {
    SK_SelfDestruct     (   );
    SK_TerminateProcess (0x0);
    SK_ExitProcess      (0x0);
  }

  if ( ExceptionInfo->ExceptionRecord->ExceptionFlags == 0 )
  {
    return EXCEPTION_CONTINUE_EXECUTION;
  }

  else
  {
    // This also ends the process, without ever getting to the code above
    if (config.system.handle_crashes)
    {
      SK_DWM_HideWindow (game_window.hWnd);

      wchar_t                wszOutDir [MAX_PATH * 2 + 1] = { };
      SK_Crash_GetOutputDir (wszOutDir);

      SK_Crash_WriteMiniDump (ExceptionInfo, wszOutDir);
    }

    return EXCEPTION_EXECUTE_HANDLER;
  }
}

LONG
WINAPI
SK_TopLevelExceptionFilter ( _In_ struct _EXCEPTION_POINTERS *ExceptionInfo )
{
  return
    SK_Crash_HandleException (ExceptionInfo, false);
}

ULONG
SK_GetSymbolNameFromModuleAddr (      HMODULE     hMod,   uintptr_t addr,
                                 gsl::span <char> pszOut, ULONG     ulLen )
{
  ULONG ret = 0;

  if ( dbghelp_callers.find (hMod) ==
       dbghelp_callers.cend (    )  )
  {
    MODULEINFO mod_info = { };

    if (! GetModuleInformation (
            GetCurrentProcess (), hMod, &mod_info, sizeof (mod_info) )
       ) return 0;

    const auto BaseAddr =
      (DWORD64)mod_info.lpBaseOfDll;

    char szModName [MAX_PATH + 2] = {  };

    if (!  GetModuleFileNameA ( hMod,
                                  szModName,
                                    MAX_PATH )
       ) return 0;

    if ( dbghelp_callers.find (hMod) ==
         dbghelp_callers.cend (    ) && cs_dbghelp != nullptr && cs_dbghelp2 != nullptr )
    {
      std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

      if (! SymLoadModule64 ( GetCurrentProcess (),
                                nullptr,
                                  szModName,   
                                    nullptr,
                                      BaseAddr,
                                        mod_info.SizeOfImage )
         )
      {
        if (GetLastError () != ERROR_SUCCESS)
          return 0;
      }

      dbghelp_callers.insert (hMod);
    }
  }

  HANDLE hProc =
    SK_GetCurrentProcess ();

  DWORD64                           ip;

  UIntPtrToInt64 (addr, (int64_t *)&ip);

  SYMBOL_INFO_PACKAGE sip                 = {                };
                      sip.si.SizeOfStruct = sizeof SYMBOL_INFO;
                      sip.si.MaxNameLen   = sizeof sip.name;

  DWORD64 Displacement = 0;

  if ( SymFromAddr ( hProc,
                       ip,
                         &Displacement,
                           &sip.si ) )
  {
    pszOut [0] = '\0';

    strncat             ( pszOut.data (), sip.si.Name,
                            std::min (ulLen - 1, sip.si.NameLen) );
    ret =
      sk::narrow_cast <ULONG> (strlen (pszOut.data ()));
  }

  else
  {
    pszOut [0] = '\0';
    ret        = 0;
  }

  return ret;
}

void
WINAPI
SK_SymRefreshModuleList ( HANDLE hProc )
{
  SymRefreshModuleList (hProc);
}

using SteamAPI_SetBreakpadAppID_pfn        = void (__cdecl *)( uint32_t unAppID );
using SteamAPI_UseBreakpadCrashHandler_pfn = void (__cdecl *)( char const *pchVersion, char const *pchDate,
                                                              char const *pchTime,    bool        bFullMemoryDumps,
                                                              void       *pvContext,  LPVOID      m_pfnPreMinidumpCallback );

SteamAPI_SetBreakpadAppID_pfn        SteamAPI_SetBreakpadAppID_NEVER        = nullptr;
SteamAPI_UseBreakpadCrashHandler_pfn SteamAPI_UseBrakepadCrashHandler_NEVER = nullptr;

void
__cdecl
SteamAPI_SetBreakpadAppID_Detour ( uint32_t unAppId )
{
  UNREFERENCED_PARAMETER (unAppId);
}

void
__cdecl
SteamAPI_UseBreakpadCrashHandler_Detour ( char const *pchVersion,
                                          char const *pchDate,
                                          char const *pchTime,
                                          bool        bFullMemoryDumps,
                                          void       *pvContext,
                                               LPVOID m_pfnPreMinidumpCallback )
{
  UNREFERENCED_PARAMETER (pchVersion);
  UNREFERENCED_PARAMETER (pchDate);
  UNREFERENCED_PARAMETER (pchTime);
  UNREFERENCED_PARAMETER (bFullMemoryDumps);
  UNREFERENCED_PARAMETER (pvContext);
  UNREFERENCED_PARAMETER (m_pfnPreMinidumpCallback);
}

void
SK_BypassSteamCrashHandler (void)
{
  if (! config.platform.silent)
  {
    const wchar_t *wszSteamDLL =
      SK_Steam_GetDLLPath ();

    if (PathFileExistsW (wszSteamDLL) && SK::SteamAPI::AppID () > 0)
    {
      if (SK_Modules->LoadLibraryLL (wszSteamDLL))
      {
        crash_log->Log (L"Disabling Steam Breakpad...");

        SK_CreateDLLHook2 (       wszSteamDLL,
                                  "SteamAPI_UseBreakpadCrashHandler",
                                   SteamAPI_UseBreakpadCrashHandler_Detour,
          static_cast_p2p <void> (&SteamAPI_UseBrakepadCrashHandler_NEVER) );

        SK_CreateDLLHook2 (       wszSteamDLL,
                                  "SteamAPI_SetBreakpadAppID",
                                   SteamAPI_SetBreakpadAppID_Detour,
          static_cast_p2p <void> (&SteamAPI_SetBreakpadAppID_NEVER) );
      }
    }
  }
}


extern void SK_DbgHlp_Init (void);

void
CrashHandler::InitSyms (void)
{
  static volatile LONG               init = 0L;
  if (! InterlockedCompareExchange (&init, 1, 0))
  {
    if (config.system.handle_crashes && cs_dbghelp != nullptr && cs_dbghelp2 != nullptr)
    {
      std::scoped_lock auto_lock { *cs_dbghelp, *cs_dbghelp2 };

      SymCleanup    (SK_GetCurrentProcess ());
      SymInitialize (
        SK_GetCurrentProcess (),
          nullptr,
            FALSE );

      SymRefreshModuleList (SK_GetCurrentProcess ());
    }

    Init ();

    //if (config.system.handle_crashes)
    //{
    //  if (! config.platform.silent)
    //    SK_BypassSteamCrashHandler ();
    //}
  }
}