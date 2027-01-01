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

//
// WARNING: AI generated crap to workaround a problem I have little interest in.
//

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"UnrealPlug"

#ifdef _M_AMD64
# include <../depends/src/SKinHook/hde/hde64.h>
#endif

// diagnostics/crash_handler.cpp
extern LONG
SK_Crash_HandleException ( _In_ struct _EXCEPTION_POINTERS *ExceptionInfo,
                                                      bool  final );

//
// Crash Reporter
//
//  The engine runs its main loop and its threads inside of __try / __except, so
//    their exceptions are all handled and never reach a top-level filter.
//
//  * The filter expressions of those guards call ReportCrash (EXCEPTION_POINTERS *),
//      which has no exported name, but can be reached from the exception tables
//        that every 64-bit executable must have:
//
//          .pdata -> Unwind Info -> __except Filters -> Functions They Call
//
//       Some builds (e.g. Wuchang: Fallen Feathers on Xbox / Microsoft Store) have a
//         small wrapper between the filter and ReportCrash, which has to be followed.
//
//    -> It is told apart from anything else that a filter may call by the counter
//         that makes it report only the first crash.
//
//  * Modular builds (e.g. Satisfactory) have the guards in the executable, but the
//      function is in the engine's Core DLL, and that one does export it by name.
//
#ifdef _M_AMD64
struct SK_PE_ScopeTable {
  DWORD Count;
  struct {
    DWORD BeginAddress;
    DWORD EndAddress;
    DWORD HandlerAddress; // Filter, or EXCEPTION_EXECUTE_HANDLER
    DWORD JumpTarget;     // 0 = __finally
  } ScopeRecord [1];
};

static const RUNTIME_FUNCTION*
SK_PE_FindFunction ( const RUNTIME_FUNCTION *pFuncs, DWORD count, DWORD rva )
{
  DWORD lo = 0,
        hi = count;

  while (lo < hi)
  {
    const DWORD mid =
      lo + (hi - lo) / 2;

    if      (rva <  pFuncs [mid].BeginAddress) hi = mid;
    else if (rva >= pFuncs [mid].EndAddress)   lo = mid + 1;
    else return    &pFuncs [mid];
  }

  return nullptr;
}

static bool
SK_UE_IsReportCrash (const BYTE *pFunc, const BYTE *pEnd)
{
  constexpr size_t _MaxLength = 0x100;

  if (pEnd < pFunc + _MaxLength)
    return false;

  for ( size_t i = 0 ; i < 0x60 ; ++i )
  {
    const BYTE* p =
      pFunc + i;

    //   lock xadd dword ptr [ReportCrashCallCount], eax
    //   inc  eax
    //   cmp  eax, 1
    //   jne  ...
    if ( p [ 0] == 0xF0 && p [ 1] == 0x0F && p [ 2] == 0xC1 && p [3] == 0x05 &&
         p [ 8] == 0xFF && p [ 9] == 0xC0 &&
         p [10] == 0x83 && p [11] == 0xF8 && p [12] == 0x01 && p [13] == 0x75 )
    {
      // GetCurrentThreadId, GetCurrentThread and SetEvent
      int imported_calls = 0;

      for ( const BYTE* q = p + 14 ; q < p + 14 + 0x40 ; ++q )
      {
        if (q [0] == 0xFF && q [1] == 0x15)
        {
          ++imported_calls;
          q += 5;
        }
      }

      return
        imported_calls >= 3;
    }
  }

  return false;
}

// Looks for calls to ReportCrash in the function (or filter) at the given RVA, and in
//   the functions that it calls if max_depth > 0.
//
//  Returns false if there is more than one candidate.
static bool
SK_UE_FindReportCrashCalls ( const BYTE             *pImage, DWORD dwImageSize,
                             const RUNTIME_FUNCTION *pFuncs, DWORD count,
                                   DWORD             start,  int   max_depth,
                                   DWORD            *pFound )
{
  const auto* pFunc =
    SK_PE_FindFunction (pFuncs, count, start);

  if (pFunc == nullptr)
    return true;

  const DWORD dwEnd =
    std::min (pFunc->EndAddress, start + 0x100UL);

  for ( DWORD rva = start ; rva < dwEnd ; )
  {
    hde64s            disasm = { };
    hde64_disasm (pImage + rva, &disasm);

    if (disasm.len == 0 || (disasm.flags & F_ERROR))
      break;

    rva += disasm.len;

    // call rel32, or jmp rel32 (tail call)
    if (disasm.opcode != 0xE8 && disasm.opcode != 0xE9)
      continue;

    const DWORD target =
      rva + disasm.imm.imm32;

    if (target == *pFound || target >= dwImageSize)
      continue;

    const auto* pTarget =
      SK_PE_FindFunction (pFuncs, count, target);

    // Also rules out any jmp that stays inside of the function
    if (pTarget == nullptr || pTarget->BeginAddress != target)
      continue;

    if (SK_UE_IsReportCrash (pImage + target, pImage + dwImageSize))
    {
      if (*pFound != 0)
        return false; // Ambiguous

      *pFound = target;
    }

    else if ( max_depth > 0 &&
              (! SK_UE_FindReportCrashCalls ( pImage, dwImageSize, pFuncs, count,
                                                target, max_depth - 1, pFound )) )
      return false;
  }

  return true;
}

// Returns the RVA of ReportCrash, or 0 if there is not exactly one candidate
static DWORD
SK_UE_FindReportCrash (const BYTE *pImage)
{
  DWORD found = 0;

  __try
  {
    const auto* pDosHdr =
      reinterpret_cast <const IMAGE_DOS_HEADER *> (pImage);
    const auto* pNtHdrs =
      reinterpret_cast <const IMAGE_NT_HEADERS *> (pImage + pDosHdr->e_lfanew);

    const DWORD dwImageSize =
      pNtHdrs->OptionalHeader.SizeOfImage;

    const auto& dir =
      pNtHdrs->OptionalHeader.DataDirectory [IMAGE_DIRECTORY_ENTRY_EXCEPTION];

    if ( dir.VirtualAddress == 0           ||
         dir.VirtualAddress >= dwImageSize ||
         dir.Size           >  dwImageSize - dir.VirtualAddress )
      return 0;

    const auto* pFuncs =
      reinterpret_cast <const RUNTIME_FUNCTION *> (pImage + dir.VirtualAddress);

    // Unused space at the end of the table is zero-filled
    DWORD  count = dir.Size / sizeof (RUNTIME_FUNCTION);
    while (count > 0 && pFuncs [count - 1].BeginAddress == 0)
         --count;

    for ( DWORD i = 0 ; i < count ; ++i )
    {
      const auto& func =
        pFuncs [i];

      if (func.UnwindData >= dwImageSize - 0x400)
        continue;

      const BYTE* pUnwind =
        pImage + func.UnwindData;

      if (((pUnwind [0] >> 3) & UNW_FLAG_EHANDLER) == 0)
        continue;

      // Header, unwind codes (padded to an even number), handler
      const auto* pScopes =
        reinterpret_cast <const SK_PE_ScopeTable *> (
          pUnwind + 4 + 2 * ((pUnwind [2] + 1) & ~1) + sizeof (DWORD)
        );

      // This is not a scope table at all if the handler is not for C exceptions
      if (pScopes->Count == 0 || pScopes->Count > 16)
        continue;

      bool valid = true;

      for ( DWORD j = 0 ; j < pScopes->Count && valid ; ++j )
      {
        const auto& scope =
          pScopes->ScopeRecord [j];

        valid =
          ( scope.BeginAddress >= func.BeginAddress  &&
            scope.EndAddress   >= scope.BeginAddress &&
            scope.EndAddress   <= func.EndAddress    &&
            scope.JumpTarget   <  dwImageSize );
      }

      if (! valid)
        continue;

      for ( DWORD j = 0 ; j < pScopes->Count ; ++j )
      {
        const auto& scope =
          pScopes->ScopeRecord [j];

        if (scope.JumpTarget == 0 || scope.HandlerAddress <= 1)
          continue;

        // Filter -> ReportCrash, or Filter -> Wrapper -> ReportCrash
        if (! SK_UE_FindReportCrashCalls ( pImage, dwImageSize, pFuncs, count,
                                             scope.HandlerAddress, 1, &found ))
          return 0; // Ambiguous
      }
    }
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return 0;
  }

  return found;
}

// Modular builds only: Returns the address of the ReportCrash that is exported by
//   one of the DLLs the executable imports, or nullptr
static BYTE*
SK_UE_FindExportedReportCrash (const BYTE *pImage)
{
  __try
  {
    const auto* pDosHdr =
      reinterpret_cast <const IMAGE_DOS_HEADER *> (pImage);
    const auto* pNtHdrs =
      reinterpret_cast <const IMAGE_NT_HEADERS *> (pImage + pDosHdr->e_lfanew);

    const DWORD dwImageSize =
      pNtHdrs->OptionalHeader.SizeOfImage;

    const auto& dir =
      pNtHdrs->OptionalHeader.DataDirectory [IMAGE_DIRECTORY_ENTRY_IMPORT];

    if (dir.VirtualAddress == 0 || dir.VirtualAddress >= dwImageSize)
      return nullptr;

    for ( const auto* pImport =
            reinterpret_cast <const IMAGE_IMPORT_DESCRIPTOR *> (pImage + dir.VirtualAddress) ;
                      pImport->Name != 0 && pImport->Name < dwImageSize ;
                    ++pImport )
    {
      const HMODULE hModule =
        GetModuleHandleA (reinterpret_cast <const char *> (pImage + pImport->Name));

      if (hModule == nullptr)
        continue;

      // int ReportCrash (EXCEPTION_POINTERS *)
      if ( auto pReportCrash =
             SK_GetProcAddress (hModule, "?ReportCrash@@YAHPEAU_EXCEPTION_POINTERS@@@Z") ;
                pReportCrash != nullptr )
      {
        return
          reinterpret_cast <BYTE *> (pReportCrash);
      }
    }
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }

  return nullptr;
}

using SK_UE_ReportCrash_pfn = int (*)(EXCEPTION_POINTERS *);
static SK_UE_ReportCrash_pfn
       SK_UE_ReportCrash_Original = nullptr;

static bool
SK_UE_IsFatal (const EXCEPTION_POINTERS *ExceptionInfo)
{
  __try
  {
    // The engine raises 0x1 for a failed ensure (...), which is not a crash
    return
      ( ExceptionInfo->ContextRecord->Rip             != 0 ||
        ExceptionInfo->ContextRecord->Rsp             != 0 ) &&
        ExceptionInfo->ExceptionRecord->ExceptionCode >  0x1;
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

static int
SK_UE_ReportCrash_Detour (EXCEPTION_POINTERS *ExceptionInfo)
{
  static volatile LONG crashed_tid = 0;

  if (   config.system.handle_crashes       &&
         ReadAcquire (&__SK_DLL_Ending) == 0 &&
      (! SK_IsDebuggerPresent ())           &&
         SK_UE_IsFatal (ExceptionInfo) )
  {
    // Crash suppression resumes the thread and never returns here, so
    //   it must not leave anything claimed.
    if (config.system.suppress_crashes)
      SK_Crash_HandleException (ExceptionInfo, true);

    else
    {
      const LONG tid =
        static_cast <LONG> (GetCurrentThreadId ());
      const LONG owner =
        InterlockedCompareExchange (&crashed_tid, tid, 0);

      if (owner == 0)
        SK_Crash_HandleException (ExceptionInfo, true);

      // The process is about to end, do not let the engine beat us to it
      else if (owner != tid)
        SK_SleepEx (60000UL, FALSE);

      // else: The crash handler crashed, leave this one to the engine
    }
  }

  return
    SK_UE_ReportCrash_Original (ExceptionInfo);
}
#endif

void
SK_UE_HookCrashReporter (void)
{
#ifdef _M_AMD64
  if (! config.system.handle_crashes)
    return;

  // All versions of Unreal Engine with this nasty crash handler use -Shipping
  //   for the shipped executable name, this is the simplest test to avoid doing
  //     unnecessary work.
  if (! StrStrIW (SK_GetHostApp (), L"-Shipping"))
    return;

  // This is called again once the game has a window, because its code may not
  //   have been unpacked yet the first time; that is the game's own thread, so
  //     never wait for anything here.
  static volatile LONG hooked = FALSE;

  if (InterlockedCompareExchange (&hooked, TRUE, FALSE) != FALSE)
    return;

  auto* pImage =
    reinterpret_cast <BYTE *> (GetModuleHandleW (nullptr));

  BYTE* pReportCrash =
    SK_UE_FindExportedReportCrash (pImage);

  if (pReportCrash == nullptr)
  {
    const DWORD rva =
      SK_UE_FindReportCrash (pImage);

    if (rva != 0)
      pReportCrash = pImage + rva;
  }

  if (pReportCrash == nullptr || ReadAcquire (&__SK_DLL_Ending) != 0)
  {
    InterlockedExchange (&hooked, FALSE);
    return;
  }

  const HMODULE hModule =
    SK_GetModuleFromAddr (pReportCrash);
  const DWORD   rva     =
    static_cast <DWORD> (pReportCrash - reinterpret_cast <BYTE *> (hModule));

  if ( MH_OK ==
         SK_CreateFuncHook (      L"UnrealEngine::ReportCrash",
                                     pReportCrash,
                                    SK_UE_ReportCrash_Detour,
           static_cast_p2p <void> (&SK_UE_ReportCrash_Original) ) &&
       MH_OK == MH_EnableHook (      pReportCrash) )
  {
    SK_LOG0 ( ( L"Hooked Unreal Engine's crash reporter (%ws+%08xh)",
                  SK_GetModuleName (hModule).c_str (), rva ),
                __SK_SUBSYSTEM__ );
  }

  else
  {
    SK_LOG0 ( ( L"Failed to hook Unreal Engine's crash reporter (%ws+%08xh)",
                  SK_GetModuleName (hModule).c_str (), rva ),
                __SK_SUBSYSTEM__ );
  }
#endif
}
