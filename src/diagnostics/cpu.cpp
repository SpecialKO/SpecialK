// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: https://pvs-studio.com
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

#include <SpecialK/diagnostics/cpu.h>

typedef void (WINAPI *GetSystemInfo_pfn)(LPSYSTEM_INFO);
                      GetSystemInfo_pfn
                      GetSystemInfo_Original = nullptr;

typedef BOOL (WINAPI *GetLogicalProcessorInformation_pfn)(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION,PDWORD);
                      GetLogicalProcessorInformation_pfn
                      GetLogicalProcessorInformation_Original = nullptr;

typedef BOOL (WINAPI *GetLogicalProcessorInformationEx_pfn)(LOGICAL_PROCESSOR_RELATIONSHIP,PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX,PDWORD);
                       GetLogicalProcessorInformationEx_pfn
                       GetLogicalProcessorInformationEx_Original = nullptr;

size_t
SK_CPU_CountPhysicalCores (void);

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"  CPUMgr  "

BOOL
WINAPI
GetLogicalProcessorInformation_Detour (
  PSYSTEM_LOGICAL_PROCESSOR_INFORMATION Buffer,
  PDWORD                                ReturnedLength )
{
  SK_LOG_FIRST_CALL

  static const
    std::vector <uintptr_t>& pairs =
      SK_CPU_GetLogicalCorePairs ();

  BOOL bRet =
    GetLogicalProcessorInformation_Original ( Buffer, ReturnedLength );

  if ( bRet != FALSE && ReturnedLength != nullptr )
  {
    struct {
      int physical = 0;
      int logical  = 0;
    } cores;

    if (config.render.framerate.override_num_cpus != SK_NoPreference)
    {
      PSYSTEM_LOGICAL_PROCESSOR_INFORMATION ptr        = Buffer;
      DWORD                                 byteOffset = 0;

      while (byteOffset + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) <= *ReturnedLength)
      {
        switch (ptr->Relationship)
        {
          case RelationProcessorCore:
          {
            cores.physical++;
            cores.logical += CountSetBits (ptr->ProcessorMask);

            if (     cores.physical > config.render.framerate.override_num_cpus)
              ptr->Relationship = RelationAll;
            else if (cores.logical  > config.render.framerate.override_num_cpus)
              ptr->ProcessorMask = 0x0;
          } break;

          default:
            break;
        }

        byteOffset += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
        ptr++;
      }
    }
  }

  return
    bRet;
}

BOOL
WINAPI
GetLogicalProcessorInformationEx_Detour (
  LOGICAL_PROCESSOR_RELATIONSHIP           RelationshipType,
  PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX Buffer,
  PDWORD                                   ReturnedLength )
{
  SK_LOG_FIRST_CALL

  static const
    int core_count =
      static_cast <int> (SK_CPU_CountPhysicalCores ());

  int extra_cores =
    config.render.framerate.override_num_cpus == SK_NoPreference ? 0 :
    config.render.framerate.override_num_cpus - core_count;

  if (config.render.framerate.override_num_cpus != SK_NoPreference)
    dll_log->Log (L"Allocating %lu extra CPU cores", extra_cores);

  if (extra_cores > 0 && RelationshipType == RelationAll)
  {
    auto getFakeProcessorCount = []() -> std::pair <char*, DWORD>
    {
      int extra_cores =
        config.render.framerate.override_num_cpus - core_count;

      DWORD len    = 0;
      char* buffer = NULL;

      if (FALSE == GetLogicalProcessorInformationEx_Original (RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buffer, &len))
      {
        if (GetLastError () == ERROR_INSUFFICIENT_BUFFER)
        {
          size_t extraAlloc = 0;
          size_t extraCores = extra_cores;

          buffer =
            (char *)malloc (len);

          if ( buffer != nullptr &&
               GetLogicalProcessorInformationEx_Original (
                 RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buffer,
                   &len )
             )
          {
            char* ptr = buffer;

            while (ptr != nullptr && ptr < buffer + len)
            {
              PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX pi = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)ptr;

              if (pi->Relationship == RelationProcessorCore)
              {
                while (extraCores > 0)
                {
                  extraCores--;
                  extraAlloc += pi->Size;
                }
              }
              ptr            += (size_t)pi->Size;
            }
          }

          std::free   (buffer);
                       buffer = (char *)
          std::malloc (len + extraAlloc);

          if ( buffer != nullptr &&
               GetLogicalProcessorInformationEx_Original (
                 RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buffer,
                   &len )
             )
          {
            auto cores_ =
              (char *)malloc (extraAlloc),
                 ptr    = buffer;

            if (cores_ != nullptr)
            {
              extraCores = extra_cores;

              while (ptr < buffer + len)
              {
                PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX pi =
               (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)ptr;

                if (pi->Relationship == RelationProcessorCore)
                {
                  char *pExtra =
                    cores_;

                  while (extraCores > 0)
                  {
                    memcpy (pExtra, pi,       pi->Size);
                            pExtra += (size_t)pi->Size;

                    extraCores--;
                  }
                }

                ptr += (size_t)pi->Size;
              }

              memcpy (ptr, cores_, extraAlloc);

              len += (DWORD)extraAlloc;
            }
          }

          return std::make_pair (buffer, len);
        }
      }

      return std::make_pair (nullptr, 0);
    };

    static std::pair <char *, DWORD> spoof =
      getFakeProcessorCount ();

    if ( ReturnedLength != nullptr && *ReturnedLength < spoof.second )
    {
      SetLastError (ERROR_INSUFFICIENT_BUFFER);

      *ReturnedLength = spoof.second;

      return FALSE;
    }

    else if ( ReturnedLength != nullptr && *ReturnedLength >= spoof.second )
    {
      if (Buffer != nullptr)
      {
        memcpy (Buffer, spoof.first, spoof.second);
             *ReturnedLength =       spoof.second;

#ifdef LOG_CORE_DISTRIBUTION
        size_t cores   = 0;
        size_t logical = 0;
#endif

        char*  ptr = (char *)Buffer;
        while (ptr < (char *)Buffer + spoof.second)
        {
          PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX pi = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)ptr;

          if (pi->Relationship == RelationProcessorCore)
          {
#ifdef LOG_CORE_DISTRIBUTION
            cores++;
#endif

            for (size_t g = 0; g < pi->Processor.GroupCount; ++g)
            {
#ifdef LOG_CORE_DISTRIBUTION
              logical +=
                CountSetBits (pi->Processor.GroupMask [g].Mask);
#endif
            }
          }
          ptr += (size_t)pi->Size;
        }

#ifdef LOG_CORE_DISTRIBUTION
        dll_log->Log (L"Returning %lu cores, %lu logical", cores, logical);
#endif
      }

      return TRUE;
    }
  }

  return
    GetLogicalProcessorInformationEx_Original ( RelationshipType, Buffer, ReturnedLength );
}

void
WINAPI
GetSystemInfo_Detour (
  _Out_ LPSYSTEM_INFO lpSystemInfo )
{
  GetSystemInfo_Original (lpSystemInfo);

  if (config.render.framerate.override_num_cpus == SK_NoPreference)
    return;

  lpSystemInfo->dwActiveProcessorMask = 0x0;

  for ( uintptr_t i = 0 ; i < (uintptr_t)config.render.framerate.override_num_cpus; ++i )
  {
    lpSystemInfo->dwActiveProcessorMask |= (((uintptr_t)1) << i);
  }

  lpSystemInfo->dwNumberOfProcessors = config.render.framerate.override_num_cpus;
}

void
SK_GetSystemInfo (LPSYSTEM_INFO lpSystemInfo)
{
  if (GetSystemInfo_Original != nullptr)
  {
    return
      GetSystemInfo_Original (lpSystemInfo);
  }

  // We haven't hooked that function yet, so call the original.
  return
    GetSystemInfo (lpSystemInfo);
}


void
SK_CPU_InstallHooks (void)
{
  SK_PROFILE_FIRST_CALL

  SK_CreateDLLHook2 (      L"Kernel32",
                            "GetLogicalProcessorInformation",
                             GetLogicalProcessorInformation_Detour,
    static_cast_p2p <void> (&GetLogicalProcessorInformation_Original) );

  SK_CreateDLLHook2 (      L"Kernel32",
                            "GetLogicalProcessorInformationEx",
                             GetLogicalProcessorInformationEx_Detour,
    static_cast_p2p <void> (&GetLogicalProcessorInformationEx_Original) );

  SK_CreateDLLHook2 (     L"Kernel32",
                            "GetSystemInfo",
                             GetSystemInfo_Detour,
    static_cast_p2p <void> (&GetSystemInfo_Original) );
}


size_t
SK_CPU_CountPhysicalCores (void)
{
  static std::set <ULONG_PTR> logical_proc_siblings;

  if (! logical_proc_siblings.empty ())
    return logical_proc_siblings.size ();

  DWORD dwNeededBytes = 0;

  SYSTEM_LOGICAL_PROCESSOR_INFORMATION* pLogProcInfo = nullptr;

  // We're not hooking anything, so use the regular import
  if (! GetLogicalProcessorInformation_Original)
        GetLogicalProcessorInformation_Original = GetLogicalProcessorInformation;

  if (! GetLogicalProcessorInformation_Original (nullptr, &dwNeededBytes))
  {
    if (GetLastError () == ERROR_INSUFFICIENT_BUFFER)
    {
      try {
        pLogProcInfo = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION *)
          new uint8_t [(size_t)dwNeededBytes];
      }

      catch (const std::bad_alloc&)
      {
                          pLogProcInfo  = nullptr;
        SK_ReleaseAssert (pLogProcInfo != nullptr);
      }

      if (pLogProcInfo != nullptr)
      {
        if (GetLogicalProcessorInformation_Original (pLogProcInfo, &dwNeededBytes))
        {
          PSYSTEM_LOGICAL_PROCESSOR_INFORMATION lpi =
            pLogProcInfo;

          size_t dwOffset = 0;
          while (dwOffset + sizeof (SYSTEM_LOGICAL_PROCESSOR_INFORMATION) <= (size_t)dwNeededBytes)
          {
            switch (lpi->Relationship)
            {
              case RelationProcessorCore:
              {
                logical_proc_siblings.emplace (lpi->ProcessorMask);
              } break;

              default:
                break;
            }

            dwOffset +=
              sizeof (SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
            lpi++;
          }
        }

        delete [] (uint8_t *)pLogProcInfo;
      }
    }
  }

  return
    logical_proc_siblings.size ();
}

const std::vector <uintptr_t>&
SK_CPU_GetLogicalCorePairs (void)
{
  static std::vector <uintptr_t> logical_proc_siblings;

  if (! logical_proc_siblings.empty ())
    return logical_proc_siblings;

  DWORD dwNeededBytes = 0;

  // We're not hooking anything, so use the regular import
  if (! GetLogicalProcessorInformation_Original)
        GetLogicalProcessorInformation_Original = GetLogicalProcessorInformation;

  if (! GetLogicalProcessorInformation_Original (nullptr, &dwNeededBytes))
  {
    if (GetLastError () == ERROR_INSUFFICIENT_BUFFER)
    {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION *pLogProcInfo =
       (SYSTEM_LOGICAL_PROCESSOR_INFORMATION *)
                              new uint8_t [(size_t)dwNeededBytes] { };

      if (GetLogicalProcessorInformation_Original (pLogProcInfo, &dwNeededBytes))
      {
        size_t                                dwOffset = 0;
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION lpi      = pLogProcInfo;

        while (dwOffset + sizeof (SYSTEM_LOGICAL_PROCESSOR_INFORMATION) <= (size_t)dwNeededBytes)
        {
          switch (lpi->Relationship)
          {
            case RelationProcessorCore:
            {
#if defined (_WIN64) && defined (_DEBUG)
              // Don't want to bother with server hardware! No gaming machine needs this many cores (2018)
              ////assert ((lpi->ProcessorMask & 0xFFFFFFFF00000000) == 0);
#endif
              logical_proc_siblings.push_back (lpi->ProcessorMask);
            } break;

            default:
              break;
          }

          dwOffset +=
            sizeof (SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
          lpi++;
        }
      }

      delete [] pLogProcInfo;
    }
  }

  return logical_proc_siblings;
}

size_t
SK_CPU_CountLogicalCores (void)
{
  static size_t
    logical_cores = 0;
  static BOOL
    has_logical_processors = 2;

  if (has_logical_processors == 2)
  {
    auto& pairs =
      SK_CPU_GetLogicalCorePairs ();

    for ( auto it : pairs )
    {
      int cores_in_set =
        CountSetBits (it);

      if (cores_in_set > 1)
      {
        has_logical_processors = TRUE;
        logical_cores += cores_in_set;
      }
    }

    if (has_logical_processors == 2)
    {
      logical_cores          = 0;
      has_logical_processors = FALSE;
    }
  }

  if ( has_logical_processors )
    return logical_cores;

  return 0;
}

void
SK_FPU_LogPrecision (void)
{
  UINT x87_control_word = 0x0,
      sse2_control_word = 0x0;

#ifdef _M_IX86
  __control87_2 ( 0, 0, &x87_control_word,
                       &sse2_control_word );
#else
  x87_control_word  =
    _control87 (0, 0);
  sse2_control_word =
   x87_control_word;
#endif

  auto _LogPrecision = [&](UINT cw, LPCWSTR name)
  {
    SK_LOG0 ( ( L" %s FPU Control Word: %s", name,
                  (cw & _PC_24) == _PC_24 ? L"Single Precision (24-bit)" :
                  (cw & _PC_53) == _PC_53 ? L"Double Precision (53-bit)" :
                  (cw & _PC_64) == _PC_64 ? L"Double Extended Precision (64-bit)" :
                      SK_FormatStringW ( L"Unknown (cw=%x)",
                                    cw ).c_str ()
              ), L" FPU Mode " );
  };

  _LogPrecision (x87_control_word,  L" x87");
  _LogPrecision (sse2_control_word, L"SSE2");
}

SK_FPU_ControlWord
SK_FPU_SetControlWord (UINT mask, SK_FPU_ControlWord *pNewControl)
{
  SK_FPU_ControlWord orig_cw = { };

  #ifdef _M_IX86
  __control87_2 (0, 0, &orig_cw.x87, &orig_cw.sse2);
  __control87_2 (pNewControl->x87,  mask, &pNewControl->x87, nullptr);
  __control87_2 (pNewControl->sse2, mask, nullptr,           &pNewControl->sse2);
#else
  orig_cw.sse2 = _control87 (0, 0);
  orig_cw.x87  = orig_cw.sse2;
  _control87 (pNewControl->x87, mask);
#endif

  return orig_cw;
};

SK_FPU_ControlWord
SK_FPU_SetPrecision (UINT precision)
{
  SK_FPU_ControlWord cw_to_set = {
    precision, precision
  };

  return
    SK_FPU_SetControlWord (_MCW_PC, &cw_to_set);
};


std::atomic <EFFECTIVE_POWER_MODE> SK_Power_EffectiveMode = (EFFECTIVE_POWER_MODE)EffectivePowerModeNone;

VOID
WINAPI
SK_Power_EffectiveModeCallback (
  _In_     EFFECTIVE_POWER_MODE  Mode,
  _In_opt_ VOID                 *Context )
{
  UNREFERENCED_PARAMETER (Context);

  SK_Power_EffectiveMode.store (Mode);
};

EFFECTIVE_POWER_MODE
SK_Power_GetCurrentEffectiveMode (void)
{
  return
    SK_Power_EffectiveMode.load ();
}

const char*
SK_Power_GetEffectiveModeStr (EFFECTIVE_POWER_MODE mode)
{
  switch (mode)
  {
    case EffectivePowerModeBatterySaver:
      return "Battery Saver";

    case EffectivePowerModeBetterBattery:
      return "Better Battery";

    case EffectivePowerModeBalanced:
      return "Balanced";

    case EffectivePowerModeHighPerformance:
      return "High Performance";

    case EffectivePowerModeMaxPerformance:
      return "Max Performance";

    case EffectivePowerModeGameMode:
      return "Game Mode";

    case EffectivePowerModeMixedReality:
      return "Mixed Reality";

    default:
      return "Unknown Mode";
  }
}

void* SK_Power_EffectiveMode_Notification = nullptr;

using PowerUnregisterFromEffectivePowerModeNotifications_pfn =
  HRESULT (WINAPI *)(VOID *RegistrationHandle);

   PowerUnregisterFromEffectivePowerModeNotifications_pfn
SK_PowerUnregisterFromEffectivePowerModeNotifications = nullptr;

bool
SK_Power_StopEffectiveModeCallbacks (void)
{
  // WINE will no doubt complain that these are stubs and crash...
  if (config.compatibility.using_wine)
    return false;

  // Already shutdown
  if (SK_Power_EffectiveMode_Notification == nullptr)
    return true;

  if (SK_PowerUnregisterFromEffectivePowerModeNotifications != nullptr)
  {
    HRESULT hr =
      SK_PowerUnregisterFromEffectivePowerModeNotifications (SK_Power_EffectiveMode_Notification);

    if (SUCCEEDED (hr))
    {
      SK_Power_EffectiveMode_Notification = nullptr;
      return true;
    }
  }

  return false;
}

bool
SK_Power_InitEffectiveModeCallbacks (void)
{
  // WINE will no doubt complain that these are stubs and crash...
  if (config.compatibility.using_wine)
    return false;

  // Already initialized
  if (SK_Power_EffectiveMode_Notification != nullptr)
    return true;

  using PowerRegisterForEffectivePowerModeNotifications_pfn =
    HRESULT (WINAPI *)( ULONG                          Version,
                        EFFECTIVE_POWER_MODE_CALLBACK *Callback,
                        VOID                          *Context,
                        VOID                         **RegistrationHandle );

  static PowerRegisterForEffectivePowerModeNotifications_pfn
      SK_PowerRegisterForEffectivePowerModeNotifications =
        (PowerRegisterForEffectivePowerModeNotifications_pfn)GetProcAddress (LoadLibraryEx (L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32),
        "PowerRegisterForEffectivePowerModeNotifications");

  if (SK_PowerRegisterForEffectivePowerModeNotifications      != nullptr)
  {
    SK_PowerUnregisterFromEffectivePowerModeNotifications =
      (PowerUnregisterFromEffectivePowerModeNotifications_pfn)GetProcAddress (LoadLibraryEx (L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32),
      "PowerUnregisterFromEffectivePowerModeNotifications");

    if (SK_PowerUnregisterFromEffectivePowerModeNotifications != nullptr)
    {
      HRESULT hr =
        SK_PowerRegisterForEffectivePowerModeNotifications ( EFFECTIVE_POWER_MODE_V2,
                                                          SK_Power_EffectiveModeCallback, nullptr,
                                                         &SK_Power_EffectiveMode_Notification );

      if (SUCCEEDED (hr))
      {
        return true;
      }
    }
  }

  return false;
}


// State for the MWAITX probe's exception handler.
static volatile DWORD SK_CPU_MWAITXProbeTid   = 0;
static volatile bool  SK_CPU_MWAITXProbeFault = false;

// Skips exactly the two instructions the probe executes, on the probing thread;
//   every other exception in the process belongs to somebody else.
static
LONG
CALLBACK
SK_CPU_MWAITXProbeHandler (_EXCEPTION_POINTERS *ExceptionInfo)
{
  if (ExceptionInfo->ExceptionRecord->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION ||
                             GetCurrentThreadId ()  != SK_CPU_MWAITXProbeTid)
  {
    return EXCEPTION_CONTINUE_SEARCH;
  }

#ifdef _M_AMD64
  auto& ip = ExceptionInfo->ContextRecord->Rip;
#else
  auto& ip = ExceptionInfo->ContextRecord->Eip;
#endif

  const auto* insn =
    reinterpret_cast <const BYTE *> (ip);

  // MONITORX = 0F 01 FA, MWAITX = 0F 01 FB
  if (insn [0] != 0x0F || insn [1] != 0x01 || (insn [2] != 0xFA && insn [2] != 0xFB))
    return EXCEPTION_CONTINUE_SEARCH;

  SK_CPU_MWAITXProbeFault = true;

  ip += 3; // Skip the entire instruction, not into the middle of it

  return EXCEPTION_CONTINUE_EXECUTION;
}

// Some CPUIDs are lying about their capabilities,
//   try the instruction and see if it's illegal...
//
//  * Software that uses a Vectored Continue Handler can see this exception even
//      though it is handled (e.g. Wargaming Game Center thinks it has crashed).
static
__declspec (noinline)
bool
SK_CPU_TestForMWAITX (void)
{
  SK_CPU_MWAITXProbeTid   = GetCurrentThreadId ();
  SK_CPU_MWAITXProbeFault = false;

  // Vectored handler rather than SEH to workaround CAPCOM DRM
  auto handler =
    SK_AddVectoredExceptionHandler (1, SK_CPU_MWAITXProbeHandler);

  if (handler == nullptr)
    return false;

  static alignas(64)
        uint64_t monitor = 0ULL;
  _mm_monitorx (&monitor, 0, 0);
  _mm_mwaitx   (0x2,      0, 1);

  RemoveVectoredExceptionHandler (handler);

  SK_CPU_MWAITXProbeTid = 0;

  return
    (! SK_CPU_MWAITXProbeFault);
}

bool
SK_DLL_IsAttached (void) noexcept;

void
SK_CPU_DetectMWAITX (void)
{
  // CPUID was already checked during construction of sk_config_t
  if (SK_CPU_HasMWAITX)
    return;

  // Stay out of any process SK is not fully attached to (i.e. not whitelisted)
  if (! SK_DLL_IsAttached () || SK_GetCurrentGameID () == SK_GAME_ID::Launcher)
    return;

  if (IsProcessorFeaturePresent (PF_MONITORX_INSTRUCTION_AVAILABLE))
  {
    SK_CPU_HasMWAITX = true;
    return;
  }

  // Executing the instruction can only be informative on Zen-based CPUs,
  //   everything else is guaranteed to raise an exception.
  const bool amd =
    InstructionSet::Vendor () == "AuthenticAMD" ||
    InstructionSet::Vendor () == "HygonGenuine";

  if (amd && InstructionSet::Family    () == 0x0F
          && InstructionSet::ExtFamily () >= 0x08) // Family 17h+
  {
    SK_RunOnce (
      SK_CPU_HasMWAITX = SK_CPU_TestForMWAITX ()
    );
  }
}

// The underlying API is only available on Windows 10, but SK still supports Windows 8.1, so load this function at runtime (if available)
BOOL
WINAPI
SK_GetSystemCpuSetInformation (_Out_writes_bytes_to_opt_(BufferLength, *ReturnedLength) PSYSTEM_CPU_SET_INFORMATION Information, _In_ ULONG BufferLength, _Always_(_Out_) PULONG ReturnedLength, _In_opt_ HANDLE Process, _Reserved_ ULONG Flags)
{
  using  GetSystemCpuSetInformation_pfn = BOOL (WINAPI *)(PSYSTEM_CPU_SET_INFORMATION,ULONG,PULONG,HANDLE,ULONG);
  static GetSystemCpuSetInformation_pfn
        _GetSystemCpuSetInformation =
        (GetSystemCpuSetInformation_pfn)SK_GetProcAddress (L"kernel32.dll", "GetSystemCpuSetInformation");

  if (! _GetSystemCpuSetInformation)
    return FALSE;

  return
    _GetSystemCpuSetInformation (Information, BufferLength, ReturnedLength, Process, Flags);
}