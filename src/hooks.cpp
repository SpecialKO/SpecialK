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
#include <winternl.h>

#include <boost/container/static_vector.hpp>

#include <SpecialK/plugin/plugin_hooks.h>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"HookEngine"

#define _L2(w)  L ## w
#define  _L(w) _L2(w)


void
WINAPI
SK_InitUnicodeString ( PUNICODE_STRING_SK DestinationString,
                       PCWSTR             SourceString )
{
  typedef void (WINAPI *RtlInitUnicodeString_pfn)
  ( PUNICODE_STRING_SK DestinationString,
    PCWSTR             SourceString                );

  static RtlInitUnicodeString_pfn
        _RtlInitUnicodeString =
        (RtlInitUnicodeString_pfn)SK_GetProcAddress ( L"NtDll",
        "RtlInitUnicodeString"                   );

  if (_RtlInitUnicodeString != nullptr)
      _RtlInitUnicodeString (DestinationString, SourceString);
}

void
WINAPI
SK_FreeUnicodeString ( PUNICODE_STRING_SK UnicodeString )
{
  typedef void (WINAPI *RtlFreeUnicodeString_pfn)
  ( PUNICODE_STRING_SK UnicodeString );

  static RtlFreeUnicodeString_pfn
        _RtlFreeUnicodeString =
        (RtlFreeUnicodeString_pfn)SK_GetProcAddress ( L"NtDll",
        "RtlFreeUnicodeString"                   );

  if (_RtlFreeUnicodeString != nullptr)
      _RtlFreeUnicodeString (UnicodeString);
}

NTSTATUS
NTAPI
LdrGetDllHandle ( _In_opt_  PWSTR              DllPath,
                  _In_opt_  PULONG             DllCharacteristics,
                  _In_      PUNICODE_STRING_SK DllName,
                  _Out_     HMODULE           *DllHandle )
{
  static LdrGetDllHandle_pfn
        _LdrGetDllHandle =
        (LdrGetDllHandle_pfn)SK_GetProcAddress ( L"NtDll",
        "LdrGetDllHandle"                   );

  if (     _LdrGetDllHandle != nullptr)
    return _LdrGetDllHandle ( DllPath, DllCharacteristics,
                              DllName, DllHandle );

  return
    E_NOTIMPL;
}

HMODULE
SK_GetModuleHandleW (PCWSTR lpModuleName)
{
  return
    GetModuleHandleW (lpModuleName);
}

static volatile DWORD SK_MinHook_HooksActive   = 0;
static volatile DWORD SK_MinHook_HooksEnqueued = 0;

MH_STATUS
WINAPI
SK_QueueEnableHook (LPVOID pTarget)
{
  InterlockedIncrement (&SK_MinHook_HooksEnqueued);
  InterlockedIncrement (&SK_MinHook_HooksQueuedButNotApplied);

  return
    MH_QueueEnableHookEx (pTarget, 0);
}



#define SK_LOG_MINHOOK_(status, msg)          \
  SK_LOG0 ( ( msg LR"( (Status: "%hs"))",     \
              MH_StatusToString ((status)) ), \
                  L" Min Hook " );

#define SK_LOG_MINHOOK(status, msg, ...)      \
  SK_LOG0 ( ( msg LR"( (Status: "%hs"))",     \
              ##__VA_ARGS__,                  \
              MH_StatusToString ((status)) ), \
                  L" Min Hook " );

//TODO: Deprecate, then Remove
//SK_LazyGlobal <concurrency::concurrent_unordered_map <HMODULE, MODULEINFO>> SK_KnownModules;

std::wstring
sk_hook_target_s::serialize_ini (void)
{
  return
    SK_FormatStringW ( L"%s?%x", module_path, offset );
}

std::wstring
sk_hook_target_s::deserialize_ini (const std::wstring& serial_data)
{
  wchar_t wszPath [MAX_PATH + 2] = { };

  std::swscanf ( serial_data.c_str (),
                   L"%260[^?]?%tx",
                     wszPath,
                    &offset );

  HMODULE hModLib =
    SK_GetModuleHandle (wszPath);

  if (hModLib == nullptr)
  {
    hModLib =
      SK_Modules->LoadLibraryLL (wszPath);
  }

  MODULEINFO mod_info = { };

  if ( GetModuleInformation ( GetCurrentProcess (),
                                hModLib, &mod_info,
                                  sizeof (MODULEINFO) ) )
  {
    //if (SK_LoadLibrary_PinModule <wchar_t> (wszPath))
    {
       wcscpy_s (module_path, MAX_PATH, wszPath);
      _wcslwr_s (module_path, MAX_PATH);

      addr =
        (LPVOID)((uintptr_t)hModLib + offset);

      return
        SK_GetDLLVersionStr (module_path);
    }
  }

  addr = nullptr;

  return L"";
}

bool
SK_Hook_PredictTarget (       sk_hook_cache_record_s &cache,
                        const wchar_t                *wszSectionName,
                              iSK_INI                *ini )
{
  if (ini == nullptr)
    return false;

  if (ini->contains_section (wszSectionName))
  {
    iSK_INISection& hook_cfg =
      ini->get_section (wszSectionName);

    std::wstring wide_symbol (
      SK_ANSIToWideChar (cache.target.symbol_name)
    );

    if (hook_cfg.contains_key (wide_symbol.c_str ()))
    {
      std::wstring ver_str =
        cache.target.deserialize_ini (
          hook_cfg.get_value (wide_symbol.c_str ())
        );

      if ( hook_cfg.contains_key (cache.target.module_path) &&
             ver_str._Equal (
               hook_cfg.get_value (
                          cache.target.module_path
                                  )
                            )
         )
      {
        return true;
      }
    }
  }

  return false;
};

void
SK_Hook_RemoveTarget (       sk_hook_cache_record_s &cache,
                       const wchar_t                *wszSectionName,
                             iSK_INI                *ini )
{
  if (ini == nullptr)
    return;

  if (ini->contains_section (wszSectionName))
  {
    iSK_INISection& hook_cfg =
      ini->get_section (wszSectionName);

    hook_cfg.remove_key (SK_ANSIToWideChar (cache.target.symbol_name).c_str ());

  // The INI parser can take as many as 1-2 ms to complete this operation,
  //    so don't bother immediately flushing.
  //
  // --> We'll take care of this after we draw our first frame.
  //------------------------------------
  //ini->write ( ini->get_filename () );
  }
}

void
SK_Hook_ResolveTarget ( sk_hook_cache_record_s &cache )
{
  HMODULE hModBase =
    SK_GetModuleFromAddr (cache.target.addr);

  if (hModBase != INVALID_HANDLE_VALUE)
  {
    cache.target.offset =
      (uint64_t)cache.target.addr -
      (uint64_t)hModBase;

    wcsncpy_s ( cache.target.module_path, MAX_PATH,
                SK_GetModuleFullNameFromAddr (cache.target.addr).c_str (),
                  _TRUNCATE );
    _wcslwr_s ( cache.target.module_path, MAX_PATH );

    MODULEINFO mod_info = { };

    if ( GetModuleInformation ( GetCurrentProcess (),
                                  hModBase, &mod_info,
                                    sizeof (MODULEINFO) ) )
    {
      cache.target.image_size = mod_info.SizeOfImage;
    }
  }

  else
  {
    cache.target.offset = 0;
  }
}

void
SK_Hook_CacheTarget (       sk_hook_cache_record_s &cache,
                      const wchar_t                *wszSectionName,
                            iSK_INI                *ini )
{
  if (ini == nullptr)
    return;


  SK_Hook_ResolveTarget (cache);

  if (cache.target.offset != 0)
  {
    cache.hits++;

    const char* szSymbol =
      cache.target.symbol_name;

    //SK_LOG0 ( ( L" DXGI_HOOK <%64hs> [ %s # %li ]",
    //                        szSymbol,
    //  SK_MakePrettyAddress (cache.target.target_addr).c_str (),
    //                        cache.hits ),
    //           L"Hook Cache" );
    std::wstring wide_symbol (SK_ANSIToWideChar (szSymbol));
    std::wstring serialized  (cache.target.serialize_ini ());

    if (cache.active && wszSectionName)
    {
      iSK_INISection& hook_cfg =
        ini->get_section (wszSectionName);

      if (hook_cfg.contains_key (wide_symbol.c_str ()))
      {
        std::wstring& val =
          hook_cfg.get_value (wide_symbol.c_str ());

        if (val != serialized)
            val  = serialized;
      }

      else
      {
        hook_cfg.add_key_value ( wide_symbol.c_str  (),
                                   serialized.c_str () );
      }

      std::wstring ver_str =
        SK_GetDLLVersionStr (cache.target.module_path);

      if (hook_cfg.contains_key (cache.target.module_path))
      {
        std::wstring& val =
          hook_cfg.get_value (cache.target.module_path);

        if (! val._Equal (ver_str))
        {
          ini->get_section (hook_cfg.name.c_str ()).set_name (L"Invalid.Section.DoNotFlush");
          ini->write       ();

          val = ver_str;
        }
      }

      else
      {
        hook_cfg.add_key_value ( cache.target.module_path,
                                   ver_str.c_str () );
      }
    }

    //if (wszSectionName)
    //  ini->write ( ini->get_filename () );
  }
};


#ifdef _WIN64
# include <../depends/src/SKinHook/hde/hde64.h>
#else
# include <../depends/src/SKinHook/hde/hde32.h>
#endif

bool
SKX_IsHotPatchableAddr (LPVOID addr)
{
  if (! SK_IsAddressExecutable (addr))
    return false;

#ifdef _WIN64
  hde64s               disasm = { };
  hde64_disasm (addr, &disasm);
#else
  hde32s               disasm = { };
  hde32_disasm (addr, &disasm);
#endif

  return disasm.len > 2 && (disasm.flags & ( F_ERROR | F_IMM16 | F_IMM8 )) == 0;
}

// Addresses in the DLL's shared data segment come from a different process,
//   where the target DLL may have been loaded at a different base address.
//
//  * The address is only valid if it is still the same offset into the same DLL.
static bool
SK_Hook_IsGlobalTargetValid (const sk_hook_target_s& global_target)
{
  if (SK_GetModuleFromAddr (global_target.addr) == nullptr)
    return false;

  sk_hook_cache_record_s
    resolved             = { };
    resolved.target.addr = global_target.addr;

  SK_Hook_ResolveTarget (resolved);

  return
    resolved.target.offset     == global_target.offset     &&
    resolved.target.image_size == global_target.image_size &&
    0 == _wcsicmp ( resolved.target.module_path,
                      global_target.module_path );
}


sk_hook_cache_enablement_s
SK_Hook_PreCacheModule ( const wchar_t             *wszModuleName,
                               sk_hook_cache_array &local_cache,
                               sk_hook_cache_array &global_cache,
                               iSK_INI             *ini )
{
  if (ini == nullptr)
    return {};

  if (__SK_bypass)
    return sk_hook_cache_enablement_s { };

  UNREFERENCED_PARAMETER (global_cache);

  std::wstring               ini_name     = std::wstring (wszModuleName) +
                                            L".Hooks";
  sk_hook_cache_enablement_s cache_state =
    SK_Hook_IsCacheEnabled (ini_name.c_str (), ini);

  // This first pass will iterate over any records in the DLL's shared
  //   data segment (for global injection).
  //
  if ( SK_IsInjected () && cache_state.use_cached_addresses.global )
  {
    auto it_global = global_cache.begin ();

    for ( auto& it : local_cache )
    {
      it->active = false;

      if ((*it_global)->target.addr != nullptr)
      {
        LPVOID target_addr = (*it_global)->target.addr;

        it->target.addr = nullptr;

        if (SK_Modules->LoadLibraryLL (it->target.module_path))
        {
          if (! SK_Hook_IsGlobalTargetValid ((*it_global)->target))
          {
            SK_LOG0 ( ( L"Discarding global address for '%50hs' :: '%72s'"
                        L" { Expected '%s' + %Ixh }",
                                    it->target.symbol_name,
              SK_MakePrettyAddress (    target_addr).c_str (),
                 SK_ConcealUserDir (
                      std::wstring ((*it_global)->target.module_path).data ()),
                                    (*it_global)->target.offset ),
                        L"Hook Cache" );

            ++it_global;

            continue;
          }

          // If hot-patched, then don't bother
          if (! SKX_IsHotPatchableAddr (target_addr))
          {
            SK_LOG1 ( ( L"Discarding global address for '%50hs' (not hot patched)",
                        it->target.symbol_name ),
                        L"Hook Cache" );

            ++it_global;

            continue;
          }

          SK_LOG0 ( ( L"Trying global address for '%50hs' :: '%72s'"
                      L" { Last seen in '%s' }",
                                  it->target.symbol_name,
            SK_MakePrettyAddress (    target_addr).c_str (),
               SK_ConcealUserDir (
                    std::wstring (it->target.module_path).data ()) ),
                      L"Hook Cache" );

          SK_PlugInHooks_MakeWay (target_addr);

          if ( MH_CreateHook ( target_addr,
                               it->detour,
                               it->trampoline
                             ) == MH_OK )
          {
            if (SK_QueueEnableHook (target_addr) == MH_OK)
            {
              it->hits        = 1;
              it->active      = true;
              it->target.addr = target_addr;

              ++cache_state.hooks_loaded.from_shared_dll;
            }
          }
        }
      }

      ++it_global;
    }
  }

  // After trying the shared data segment, examine the current game's
  //   INI for any cached addresses and try to load those if needed.
  //
  if ( (SK_IsInjected () && cache_state.use_cached_addresses.global) ||
                            cache_state.use_cached_addresses.local )
  {
    for ( auto& it : local_cache )
    {
      if (! it->active)
      {
        it->target.addr = nullptr;

        if ( SK_Hook_PredictTarget ( *it, ini_name.c_str () ) )
        {
          // If hot-patched, then don't bother
          if (! SKX_IsHotPatchableAddr (it->target.addr))
          {
            SK_LOG1 ( ( L"Discarding  local address for '%50hs' (not hot patched)",
                        it->target.symbol_name ),
                        L"Hook Cache" );
            continue;
          }

          SK_LOG0 ( ( L"Trying  local address for '%50hs' :: '%72s'"
                      L" { Last seen in '%s' }",
                                  it->target.symbol_name,
            SK_MakePrettyAddress (it->target.addr).c_str (),
               SK_ConcealUserDir (
                    std::wstring (it->target.module_path).data ()) ),
                      L"Hook Cache");

          SK_PlugInHooks_MakeWay (it->target.addr);

          if ( MH_CreateHook ( it->target.addr,
                               it->detour,
                               it->trampoline
                             ) == MH_OK )
          {
            if (SK_QueueEnableHook (it->target.addr) == MH_OK)
            {
              it->active = true;
              ++cache_state.hooks_loaded.from_game_ini;
            }
          }
        }
        else
        {
          it->active = false;
        }
      }
    }
  }

  // It is the calling function's responsibility to do this.
  //if ( cache_state.hooks_loaded.from_game_ini +
  //     cache_state.hooks_loaded.from_shared_dll > 0 )
  //{
  //  SK_ApplyQueuedHooks ();
  //}

  return cache_state;
};


sk_hook_cache_enablement_s
SK_Hook_IsCacheEnabled ( const wchar_t *wszSecName,
                               iSK_INI *ini )
{
  if (ini == nullptr)
    return { };

  sk_hook_cache_enablement_s ret;

  struct cache_pool_s {
    const std::wstring_view kName;
          bool*             pEnable;
  } pools [] = { { L"Global", &ret.use_cached_addresses.global },
                 { L"Local",  &ret.use_cached_addresses.local  } };

  if (ini->contains_section (wszSecName))
  {
    iSK_INISection& cfg_sec =
      ini->get_section (wszSecName);

    static wchar_t wszKeyName [64] = { };

    for ( auto& it : pools )
    {
      std::wstring_view         key_name (wszKeyName, 64);
                                         *wszKeyName = L'\0';
      SK_FormatStringViewW (    key_name, L"Enable%sCache", it.kName.data ());

      if (cfg_sec.contains_key (key_name.data ()))
      {
        *(it.pEnable) = config.system.global_inject_delay > 0.0f ||
          SK_IsTrue (cfg_sec.get_value (key_name.data ()).c_str ());
      }

      else
      {
        if ((! _wcsicmp (wszSecName, L"D3D11.Hooks")) && (! SK_IsInjected ()) )
        {
          *(it.pEnable) = true;
        }

        else
          *(it.pEnable) = (! _wcsicmp (it.kName.data (), L"Global"));

        cfg_sec.add_key_value ( key_name.data (),
                                  *(it.pEnable) ? L"true" :
                                                  L"false" );

        //ini->write (ini->get_filename ());
      }

      // Don't use hook caching in this emulator
      if (SK_GetCurrentGameID () == SK_GAME_ID::yuzu)
        *(it.pEnable) = false;
    }

    cfg_sec.add_key_value ( L"RunOnce", L"true" );
  }

  return ret;
};









MH_STATUS
__stdcall
SK_CreateFuncHook ( const wchar_t  *pwszFuncName,
                          void     *pTarget,
                          void     *pDetour,
                          void    **ppOriginal )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }
  
  SK_RunOnce (SK_MinHook_Init ());

  SK_PlugInHooks_MakeWay (pTarget);

  MH_STATUS status =
    MH_CreateHook ( pTarget,
                      pDetour,
                        ppOriginal );

  if (status != MH_OK && status != MH_ERROR_ALREADY_CREATED)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%s' "
                       L"[Address: %04ph]! ",
                         pwszFuncName, pTarget );
  }

  else if (status == MH_ERROR_ALREADY_CREATED)
  {
    if (MH_OK == (status = MH_RemoveHook (pTarget)))
    {
      dll_log->Log ( L"[HookEngine] Removing Corrupted Hook for '%s'... software "
                     L"is probably going to explode!", pwszFuncName );

      return SK_CreateFuncHook (pwszFuncName, pTarget, pDetour, ppOriginal);
    } else
    {
      SK_LOG_MINHOOK ( status,
                         L"Failed to Uninstall Hook for '%s' [Address: %04ph]!",
                           pwszFuncName, pTarget );
    }
  }

  return status;
}

MH_STATUS
__stdcall
SK_CreateFuncHookEx ( const wchar_t *pwszFuncName,
                            void    *pTarget,
                            void    *pDetour,
                            void   **ppOriginal,
                            UINT     idx )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  MH_STATUS status =
    MH_CreateHookEx ( pTarget,
                        pDetour,
                          ppOriginal,
                            idx );

  if (status != MH_OK && status != MH_ERROR_ALREADY_CREATED)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook (idx=%lu) for '%s' [Address: %04ph]!",
                         idx, pwszFuncName, pTarget );
  }

  else if (status == MH_ERROR_ALREADY_CREATED)
  {
    if (MH_OK == (status = MH_RemoveHookEx (pTarget, idx)))
    {
      dll_log->Log ( L"[HookEngine] Removing Corrupted Hook for '%s'... software "
                     L"is probably going to explode!", pwszFuncName );

      return SK_CreateFuncHookEx (pwszFuncName, pTarget, pDetour, ppOriginal, idx);
    } else
    {
      SK_LOG_MINHOOK ( status,
                         L"Failed to Uninstall Hook for '%s' [Address: %04ph]!",
                           pwszFuncName, pTarget );
    }
  }

  return status;
}

bool
__stdcall
SK_ValidateHookAddress ( const wchar_t * /*wszModuleName*/,
                         const wchar_t * /*wszHookName*/,
                               HMODULE   /*hModule*/,
                               void    * /*pHookAddr*/ ) noexcept
{

  ///MODULEINFO mod_info = { };
  ///bool       known    = false;
  ///
  ///
  ///if (SK_KnownModules.count (hModule))
  ///{
  ///  mod_info = SK_KnownModules [hModule];
  ///  known    = true;
  ///}
  ///
  ///else
  ///{
  ///  using K32GetModuleInformation_pfn = BOOL (WINAPI *)(HANDLE, HMODULE, LPMODULEINFO, DWORD);
  ///
  ///  static K32GetModuleInformation_pfn K32GetModuleInformation =
  ///    reinterpret_cast <K32GetModuleInformation_pfn> (
  ///      SK_GetProcAddress ( L"kernel32",
  ///                           "K32GetModuleInformation" )
  ///      );
  ///
  ///  known =
  ///    K32GetModuleInformation ( GetCurrentProcess (), hModule,
  ///                                       &mod_info, sizeof MODULEINFO );
  ///
  ///  if (known)
  ///    SK_KnownModules [hModule] = mod_info;
  ///}
  ///
  ///
  ///if (known)
  ///{
  ///  auto hook_addr  =
  ///    reinterpret_cast <uintptr_t> (
  ///                         pHookAddr
  ///  );
  ///  auto base_addr =
  ///    reinterpret_cast <uintptr_t> (
  ///                         mod_info.lpBaseOfDll
  ///  );
  ///  uintptr_t end_addr   =
  ///            base_addr  + mod_info.SizeOfImage;
  ///
  ///
  ///  if ( hook_addr < base_addr || hook_addr > end_addr )
  ///  {
  ///    dll_log.Log ( L"[HookEngine] Function address for '%s' points to module '%s'; expected '%s'",
  ///                  wszHookName,
  ///                    SK_StripUserNameFromPathW (SK_GetModuleFullName ((HMODULE)hook_addr).data ()),
  ///                      wszModuleName );
  ///    return false;
  ///  }
  ///}
  ///
  ///else
  ///  return false;

  return true;
}

HMODULE
SK_GetModuleFromAddr (void* pAddr) noexcept
{
  __try {
    HMODULE hModRet = nullptr;

    if ( TRUE ==
           GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  (LPCWSTR)pAddr,
                                    &hModRet )
       )
    {
      return hModRet;
    }
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }

  return nullptr;
}

bool
__stdcall
SK_ValidateVFTableAddress ( const wchar_t *wszHookName,
                                  void    *pVFTable,
                                  void    *pVFAddr ) noexcept
{ 
  HMODULE hModVFTable = SK_GetModuleFromAddr (pVFTable);
  HMODULE hModVFAddr  = SK_GetModuleFromAddr (pVFAddr);

  const HMODULE hModAppHelp =
    SK_GetModuleHandle (L"apphelp.dll");

  if (hModAppHelp != nullptr)
  {
    // Windows compatibility shims replace individual VFTable entries, and may not do
    //   so for every instance; hooks on a shim could miss calls from other instances.
    if (hModVFAddr == hModAppHelp)
    {
      SK_LOGi0 (
        L"VFTable Entry for '%ws' is a Windows compatibility shim (apphelp.dll); "
        L"calls that bypass the shim will not be hooked!", wszHookName
      );

      return false;
    }

    // Only the table's first entry is shimmed, this one is the normal function.
    if (hModVFTable == hModAppHelp)
      return true;
  }

  if (hModVFTable != hModVFAddr)
  {
    SK_LOGi0 (
      L"VFTable Entry for '%ws' found in '%ws'; expected '%ws'",
        wszHookName,
          SK_StripUserNameFromPathW (  SK_GetModuleFullName (hModVFAddr).data  ()),
            SK_StripUserNameFromPathW (SK_GetModuleFullName (hModVFTable).data ())
    );
  
    return false;
  }

  return true;
}

// Looks up the function a VFTable entry had before anything patched it.
//
//   The original pointer is read from the DLL that owns the VFTable (on disk),
//     and rebased to wherever that DLL is currently loaded.
//
//  * Returns nullptr if the original function cannot be determined.
void*
__stdcall
SK_GetOriginalVFTableEntry ( void  **ppVFTable,
                             DWORD   dwIndex )
{
  HMODULE hModVFTable =
    SK_GetModuleFromAddr (ppVFTable);

  // VFTable was dynamically allocated
  if (hModVFTable == nullptr)
    return nullptr;

  const auto* pBase =
    reinterpret_cast <const uint8_t *> (hModVFTable);

  const auto* pLoadedNt =
    reinterpret_cast <const IMAGE_NT_HEADERS *> (
      pBase + reinterpret_cast <const IMAGE_DOS_HEADER *> (pBase)->e_lfanew
    );

  SK_AutoHandle hFile (
    CreateFileW ( SK_GetModuleFullName (hModVFTable).c_str (),
                    GENERIC_READ,  FILE_SHARE_READ | FILE_SHARE_DELETE,
                      nullptr,     OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, nullptr )
  );

  if (! hFile.isValid ())
    return nullptr;

  auto _ReadAt = [&](LONGLONG offset, void* pDest, DWORD dwSize) -> bool
  {
    LARGE_INTEGER liOffset = { };
                  liOffset.QuadPart = offset;
    DWORD         dwRead   = 0;

    return
      SetFilePointerEx (hFile.m_h, liOffset, nullptr, FILE_BEGIN) &&
      ReadFile         (hFile.m_h, pDest, dwSize, &dwRead, nullptr) &&
                                          dwSize == dwRead;
  };

  IMAGE_DOS_HEADER dos = { };
  IMAGE_NT_HEADERS nt  = { };

  if (! (_ReadAt (0,            &dos, sizeof (dos)) && dos.e_magic  == IMAGE_DOS_SIGNATURE &&
         _ReadAt (dos.e_lfanew, &nt,  sizeof (nt))  && nt.Signature == IMAGE_NT_SIGNATURE))
    return nullptr;

  // The file may have been replaced (i.e. Windows Update) since it was loaded
  if ( nt.OptionalHeader.Magic       != pLoadedNt->OptionalHeader.Magic       ||
       nt.OptionalHeader.SizeOfImage != pLoadedNt->OptionalHeader.SizeOfImage ||
       nt.OptionalHeader.CheckSum    != pLoadedNt->OptionalHeader.CheckSum    ||
       nt.FileHeader.TimeDateStamp   != pLoadedNt->FileHeader.TimeDateStamp )
    return nullptr;

  std::vector <IMAGE_SECTION_HEADER>
    sections (nt.FileHeader.NumberOfSections);

  if ( sections.empty () ||
       (! _ReadAt ( static_cast <LONGLONG> (dos.e_lfanew) +
                      FIELD_OFFSET (IMAGE_NT_HEADERS, OptionalHeader) +
                                 nt.FileHeader.SizeOfOptionalHeader,
                      sections.data (),
                        static_cast <DWORD> (sections.size () *
                                             sizeof (IMAGE_SECTION_HEADER)) )) )
    return nullptr;

  const uintptr_t entry_rva =
    reinterpret_cast <uintptr_t> (&ppVFTable [dwIndex]) -
    reinterpret_cast <uintptr_t> (pBase);

  uintptr_t func_va = 0;

  for (const auto& section : sections)
  {
    if ( entry_rva                      >= section.VirtualAddress &&
         entry_rva + sizeof (uintptr_t) <= static_cast <uintptr_t> (section.VirtualAddress) +
                                                                    section.SizeOfRawData )
    {
      if (! _ReadAt ( static_cast <LONGLONG> (section.PointerToRawData) +
                                 (entry_rva - section.VirtualAddress),
                        &func_va, sizeof (func_va) ))
        return nullptr;

      break;
    }
  }

  // Pointers in the file are relative to the DLL's preferred base address
  if (func_va <= nt.OptionalHeader.ImageBase)
    return nullptr;

  const uintptr_t func_rva =
    func_va - static_cast <uintptr_t> (nt.OptionalHeader.ImageBase);

  for (const auto& section : sections)
  {
    if ( (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 &&
         func_rva >= section.VirtualAddress                     &&
         func_rva <  static_cast <uintptr_t> (section.VirtualAddress) +
                                              section.Misc.VirtualSize )
    {
      return
        const_cast <uint8_t *> (pBase + func_rva);
    }
  }

  return nullptr;
}

MH_STATUS
__stdcall
SK_CreateDLLHook ( const wchar_t  *pwszModule, const char  *pszProcName,
                         void     *pDetour,          void **ppOriginal,
                         void    **ppFuncAddr )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  HMODULE hMod = nullptr;

  if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_PIN, pwszModule, &hMod))
  {
    // In the future, establish queueing capabilities, for now, just pull the DLL in.
    //
    //  >> Pass the library load through the original (now hooked) function so that
    //       anything else that hooks this DLL on-load does not miss its initial load.
    //
    hMod =
      SK_Modules->LoadLibrary (pwszModule);

    if (hMod != skModuleRegistry::INVALID_MODULE)

      GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_PIN |
                           GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (wchar_t *)hMod, &hMod );
  }

  void      *pFuncAddr = nullptr;
  MH_STATUS  status    = MH_OK;

  if (hMod == nullptr)
    status = MH_ERROR_MODULE_NOT_FOUND;

  else
  {
    pFuncAddr =
      SK_GetProcAddress (pwszModule, pszProcName);

    SK_PlugInHooks_MakeWay (pFuncAddr);

    status =
      MH_CreateHook ( pFuncAddr,
                        pDetour,
                          ppOriginal );
  }


  if (status != MH_OK)
  {
    // Win32 Quirk  (Procedure Name Strings)
    // ===========   ----------------------
    //
    // If the procedure address fits in the lowest 16-bits, we're referencing it
    //   by ordinal rather than name.
    //
    //   Uninitialized pointers will tend to be reported as ordinals; almost no
    //     modern game is going to be throwing around DLL ordinals...
    //
    const   uintptr_t         ordinal = reinterpret_cast <uintptr_t> (pszProcName);
    char    szProcName [         128] = { };
    wchar_t wszModName [MAX_PATH + 2] = { };

    if (ordinal > 65535)
      strncpy_s (  szProcName, 127,
                  pszProcName, _TRUNCATE );
    else
      snprintf  ( szProcName, 127, "Ordinal%u",
                    sk::narrow_cast <WORD> ( ordinal & 0xFFFFU ) );

    wcsncpy_s         ( wszModName,  MAX_PATH,
                        pwszModule, _TRUNCATE );
    SK_ConcealUserDir ( wszModName );


    if (status == MH_ERROR_ALREADY_CREATED)
    {
      if (ppOriginal == nullptr)
      {
        SH_Introspect ( pFuncAddr,
                          SH_TRAMPOLINE,
                            ppOriginal );

        SK_LOG_MINHOOK ( status,
                           L"WARNING: Hook Already Exists for '%hs' in '%s'!",
                             szProcName,
                               wszModName );

        return status;
      }

      else if (MH_OK == (status = MH_RemoveHook (pFuncAddr)))
      {
        dll_log->Log ( L"[HookEngine] Removing Corrupted Hook for '%hs'... software "
                       L"is probably going to explode!", szProcName );

        return SK_CreateDLLHook (pwszModule, pszProcName, pDetour, ppOriginal, ppFuncAddr);
      }

      else
      {
        SK_LOG_MINHOOK ( status,
                           L"Failed to Uninstall Hook for '%hs' "
                           L"[Address: %04ph]! ",
                             szProcName,
                              wszModName );
      }
    }

    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%hs' in '%s'!",
                        szProcName,
                          wszModName );

    if (ppFuncAddr != nullptr)
       *ppFuncAddr  = nullptr;
  }

  else
  {
    //HMODULE hModTest = nullptr;
    //
    //GetModuleHandleExW (
    //  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
    //    pwszModule,
    //      &hModTest );
    //
    //SK_ValidateHookAddress (
    //  pwszModule,
    //    SK_ANSIToWideChar (proc_name).c_str (),
    //      hModTest,
    //        pFuncAddr );

    if (ppFuncAddr != nullptr)
      *ppFuncAddr = pFuncAddr;
    else
      SK_EnableHook (pFuncAddr);
  }

  return status;
}

MH_STATUS
__stdcall
SK_DisableDLLHook ( const wchar_t *pwszModule,
                    const char    *pszProcName )
{
  LPVOID pFuncAddr =
    SK_GetProcAddress ( pwszModule,
                          pszProcName );

  if (pFuncAddr == nullptr)
    return MH_ERROR_FUNCTION_NOT_FOUND;

  return
    MH_DisableHook (pFuncAddr);
}

MH_STATUS
__stdcall
SK_QueueDisableDLLHook ( const wchar_t *pwszModule,
                         const char    *pszProcName )
{
  LPVOID pFuncAddr =
    SK_GetProcAddress ( pwszModule, pszProcName );

  if (pFuncAddr == nullptr)
    return MH_ERROR_FUNCTION_NOT_FOUND;

  return
    MH_QueueDisableHook (pFuncAddr);
}

// If other software has hot-patched a function (short jump at its entry point,
//   to a long jump written into the padding above it), returns the address of
//     that long jump; otherwise returns nullptr.
//
//  * MinHook needs 5 bytes at the entry point, or 5 bytes of unused padding above
//      it. A hot-patched function has neither, but its long jump can be hooked.
static void*
SK_Hook_FindHotPatchJump (void* pFuncAddr) noexcept
{
  __try
  {
    const auto* pEntry =
      static_cast <const uint8_t *> (pFuncAddr);

    // JMP rel8
    if (pEntry == nullptr || pEntry [0] != 0xEB)
      return nullptr;

    const int offset =
      2 + static_cast <int8_t> (pEntry [1]);

    // Only consider jumps into the padding immediately above the function
    if (offset > -5 || offset < -16)
      return nullptr;

    const uint8_t* pJump =
      pEntry + offset;

    const bool long_jump =
      (pJump [0] == 0xE9) ||                                       // JMP rel32
      (pJump [0] == 0xFF && pJump [1] == 0x25 && offset <= -6);    // JMP [mem]

    if (long_jump)
      return const_cast <uint8_t *> (pJump);
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }

  return nullptr;
}

MH_STATUS
__stdcall
SK_CreateDLLHook2 ( const wchar_t  *pwszModule, const char  *pszProcName,
                          void     *pDetour,          void **ppOriginal,
                          void    **ppFuncAddr )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  HMODULE hMod = nullptr;

  if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_PIN, pwszModule, &hMod))
  {
    // Log this because there are some loader lock issues lingering in the code.
    SK_LOGi0 (
      L"Module: %ws was not loaded before calling SK_CreateDLLHook2 (...); "
      L"deadlock may occur...", pwszModule
    );
    
    char szSymbol [512] = { };

    SK_GetSymbolNameFromModuleAddr (
                         SK_GetCallingDLL (),
                (uintptr_t)_ReturnAddress (),
                                    szSymbol, 511 );

    SK_LOGi0 (L"Source of Hook Request: %hs", szSymbol);

    // In the future, establish queuing capabilities, for now, just pull the DLL in.
    //
    //  >> Pass the library load through the original (now hooked) function so that
    //       anything else that hooks this DLL on-load does not miss its initial load.
    //
    hMod =
      SK_Modules->LoadLibrary (pwszModule);

    if (hMod != skModuleRegistry::INVALID_MODULE)
      GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_PIN |
                           GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (wchar_t *)hMod, &hMod );
  }

  void      *pFuncAddr = nullptr;
  MH_STATUS  status    = MH_OK;

  if (hMod == nullptr)
    status = MH_ERROR_MODULE_NOT_FOUND;

  else
  {
    pFuncAddr =
      SK_GetProcAddress (pwszModule, pszProcName);

    // Do not warn about kernel functions being in the wrong place
    if (! StrStrIW (pwszModule, L"kernel"))
    {
      SK_Module_IsProcAddrLocal (
        hMod, pszProcName, (FARPROC)pFuncAddr
      );
    }

    SK_PlugInHooks_MakeWay (pFuncAddr);

    status =
      MH_CreateHook ( pFuncAddr,
                        pDetour,
                          ppOriginal );

    // Something else (e.g. DxWrapper) may have hot-patched this function already,
    //   hook its long jump instead and that software's hook will run after ours.
    if (status == MH_ERROR_UNSUPPORTED_FUNCTION)
    {
      if (void *pHotPatch  = SK_Hook_FindHotPatchJump (pFuncAddr);
                pHotPatch != nullptr)
      {
        const MH_STATUS hotpatch_status =
          MH_CreateHook ( pHotPatch,
                            pDetour,
                              ppOriginal );

        if ( hotpatch_status == MH_OK ||
             hotpatch_status == MH_ERROR_ALREADY_CREATED )
        {
          // The hook must be enabled / removed using this address
          pFuncAddr = pHotPatch;
          status    = hotpatch_status;

          if (status == MH_OK)
          {
            SK_LOGi0 (
              L"Function '%hs' in '%ws' was already hot-patched by other "
              L"software; chaining hook at %p.", pszProcName, pwszModule,
                                                 pHotPatch
            );
          }
        }
      }
    }
  }


  if (status != MH_OK)
  {
    // Win32 Quirk  (Procedure Name Strings)
    // ===========   ----------------------
    //
    // If the procedure address fits in the lowest 16-bits, we're referencing it
    //   by ordinal rather than name.
    //
    //   Uninitialized pointers will tend to be reported as ordinals; almost no
    //     modern game is going to be throwing around DLL ordinals...
    //
    const   uintptr_t         ordinal = reinterpret_cast <uintptr_t> (pszProcName);
    char    szProcName [         128] = { };
    wchar_t wszModName [MAX_PATH + 2] = { };

    if (ordinal > 65535)
      strncpy_s (  szProcName, 127,
                  pszProcName, _TRUNCATE );
    else
      snprintf  ( szProcName, 127, "Ordinal%u",
                    sk::narrow_cast <WORD> ( ordinal & 0xFFFFU ) );

    wcsncpy_s         ( wszModName, MAX_PATH,
                        pwszModule, _TRUNCATE );
    SK_ConcealUserDir ( wszModName );


    if (status == MH_ERROR_ALREADY_CREATED)
    {
      if (ppOriginal == nullptr)
      {
        SH_Introspect ( pFuncAddr,
                          SH_TRAMPOLINE,
                            ppOriginal );

        SK_LOG_MINHOOK ( status,
                           L"WARNING: Hook Already Exists for '%hs' in '%s'!",
                             szProcName,
                               wszModName );

        return status;
      }

      else if (MH_OK == (status = MH_RemoveHook (pFuncAddr)))
      {
        dll_log->Log ( L"[HookEngine] Removing Corrupted Hook for '%hs'... software "
                       L"is probably going to explode!", szProcName );

        return SK_CreateDLLHook2 (pwszModule, pszProcName, pDetour, ppOriginal, ppFuncAddr);
      }

      else
      {
        SK_LOG_MINHOOK ( status,
                           L"Failed to Uninstall Hook for '%hs' "
                           L"[Address: %04ph]! ",
                             szProcName,
                               pFuncAddr );
      }
    }

    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%hs' in '%s'!",
                         szProcName,
                           wszModName );

    if (ppFuncAddr != nullptr)
       *ppFuncAddr  = nullptr;
  }

  else
  {
    //HMODULE hModTest = nullptr;
    //
    //GetModuleHandleExW (
    //  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
    //    pwszModule,
    //      &hModTest );
    //
    //SK_ValidateHookAddress (
    //  pwszModule,
    //    SK_ANSIToWideChar (proc_name).c_str (),
    //      hModTest,
    //        pFuncAddr );

    if (ppFuncAddr != nullptr)
       *ppFuncAddr  = pFuncAddr;

    SK_QueueEnableHook (pFuncAddr);
  }

  return status;
}

MH_STATUS
__stdcall
SK_CreateDLLHook3 ( const wchar_t  *pwszModule, const char  *pszProcName,
                          void     *pDetour,          void **ppOriginal,
                          void    **ppFuncAddr )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  HMODULE hMod = nullptr;

  if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_PIN, pwszModule, &hMod))
  {
    // In the future, establish queueing capabilities, for now, just pull the DLL in.
    //
    //  >> Pass the library load through the original (now hooked) function so that
    //       anything else that hooks this DLL on-load does not miss its initial load.
    //
    hMod =
      SK_Modules->LoadLibrary (pwszModule);

    if (hMod != skModuleRegistry::INVALID_MODULE)
      GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_PIN |
                           GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (wchar_t *)hMod, &hMod );
  }

  void      *pFuncAddr = nullptr;
  MH_STATUS  status    = MH_OK;

  if (hMod == nullptr)
    status = MH_ERROR_MODULE_NOT_FOUND;

  else {
    pFuncAddr =
      SK_GetProcAddress (pwszModule, pszProcName);

    SK_PlugInHooks_MakeWay (pFuncAddr);

    status =
      MH_CreateHook ( pFuncAddr,
                        pDetour,
                          ppOriginal );
  }


  if (status != MH_OK)
  {
    // Win32 Quirk  (Procedure Name Strings)
    // ===========   ----------------------
    //
    // If the procedure address fits in the lowest 16-bits, we're referencing it
    //   by ordinal rather than name.
    //
    //   Uninitialized pointers will tend to be reported as ordinals; almost no
    //     modern game is going to be throwing around DLL ordinals...
    //
    const   uintptr_t         ordinal = reinterpret_cast <uintptr_t> (pszProcName);
    char    szProcName [         128] = { };
    wchar_t wszModName [MAX_PATH + 2] = { };

    if (ordinal > 65535)
      strncpy_s (  szProcName, 127,
                  pszProcName, _TRUNCATE );
    else
      snprintf  ( szProcName, 127, "Ordinal%u",
                    sk::narrow_cast <WORD> ( ordinal & 0xFFFFU ) );

    wcsncpy_s         ( wszModName, MAX_PATH,
                        pwszModule, _TRUNCATE );
    SK_ConcealUserDir ( wszModName );


    // Silently ignore this problem
    if (status == MH_ERROR_ALREADY_CREATED && ppOriginal != nullptr)
    {
      if (ppFuncAddr != nullptr)
         *ppFuncAddr  = pFuncAddr;

      return MH_OK;
    }

    if (status == MH_ERROR_ALREADY_CREATED)
    {
      if (ppOriginal == nullptr)
      {
        SH_Introspect ( pFuncAddr,
                          SH_TRAMPOLINE,
                            ppOriginal );

        SK_LOG_MINHOOK ( status,
                           L"WARNING: Hook Already Exists for '%hs' in '%s'!",
                             szProcName,
                               wszModName );

        return status;
      }
    }

    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%hs' in '%s'!",
                         szProcName,
                           wszModName );
  }

  else
  {
    //SK_ValidateHookAddress (
    //       pwszModule,
    //         proc_name.c_str (),
    //           GetModuleHandleW (pwszModule),
    //             pFuncAddr
    //     );

    if (ppFuncAddr != nullptr)
      *ppFuncAddr = pFuncAddr;

    SK_QueueEnableHook (pFuncAddr);
  }

  return status;
}


MH_STATUS
__stdcall
SK_CreateUser32Hook ( const char  *pszProcName,
                         void     *pDetour,          void **ppOriginal,
                         void    **ppFuncAddr )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  // Win32u is faster on systems that dispatch system calls through it
  //
  static sk_import_test_s win32u_test [] = { { "win32u.dll", false } };
  static bool             tested         =                   false;

  if (! std::exchange (tested, true))
  {
    SK_TestImports (
      SK_GetModuleHandle (L"user32"),
                             win32u_test,
                     sizeof (win32u_test) /
                  sizeof (sk_import_test_s)
    );

    if (! win32u_test [0].used)
    {
      SK_LOG0 ( (L" *** WARNING: System's user32.dll does not dispatch system calls through Win32U.DLL ***"),
                 L"HookEngine" );
    }
  }

  char    proc_name   [128] = { };
  wchar_t module_name [128] = L"Win32U.DLL";

  if (win32u_test [0].used)
  {
    strncpy (proc_name, pszProcName, 127);
  }

  else
  {
    wcscpy (module_name, L"user32");

    if (StrStrIA (pszProcName, "NtUser"))
      strncpy_s (proc_name, 127, pszProcName + 6, _TRUNCATE);
    else
      strncpy_s (proc_name, 127, pszProcName,     _TRUNCATE);
  }

  return
    SK_CreateDLLHook2 ( module_name,
                          proc_name,
                            pDetour,
                         ppOriginal,
                         ppFuncAddr );
}



MH_STATUS
__stdcall
SK_CreateVFTableHook ( const wchar_t  *pwszFuncName,
                             void    **ppVFTable,
                             DWORD     dwOffset,
                             void     *pDetour,
                             void    **ppOriginal )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  MH_STATUS status =
    MH_ERROR_NOT_EXECUTABLE;

  if (ppVFTable != nullptr)
  {
    status =
      SK_CreateFuncHook (
        pwszFuncName,
          ppVFTable [dwOffset],
            pDetour,
              ppOriginal );

    if (status == MH_OK)
    {
      SK_ValidateVFTableAddress (pwszFuncName, *ppVFTable, ppVFTable [dwOffset]);

      status =
        SK_EnableHook (ppVFTable [dwOffset]);
    }
  }

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%s' [VFTable Index: %lu]! ",
                         pwszFuncName, dwOffset );
  }

  return status;
}

MH_STATUS
__stdcall
SK_CreateVFTableHookEx ( const wchar_t  *pwszFuncName,
                               void    **ppVFTable,
                               DWORD     dwOffset,
                               void     *pDetour,
                               void    **ppOriginal,
                               UINT      idx )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  MH_STATUS status =
    MH_ERROR_NOT_EXECUTABLE;

  if (ppVFTable != nullptr)
  {
    status =
      SK_CreateFuncHookEx (
        pwszFuncName,
          ppVFTable [dwOffset],
            pDetour,
              ppOriginal,
                idx );

    if (status == MH_OK)
    {
      SK_ValidateVFTableAddress (pwszFuncName, *ppVFTable, ppVFTable [dwOffset]);

      status =
        SK_EnableHookEx (ppVFTable [dwOffset], idx);
    }
  }

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%s' [VFTable Index: %lu]! ",
                         pwszFuncName, dwOffset );
  }

  return status;
}

MH_STATUS
__stdcall
SK_CreateVFTableHook2 ( const wchar_t  *pwszFuncName,
                              void    **ppVFTable,
                              DWORD     dwOffset,
                              void     *pDetour,
                              void    **ppOriginal )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  MH_STATUS status =
    MH_ERROR_NOT_EXECUTABLE;

  if (ppVFTable != nullptr)
  {
    status =
      SK_CreateFuncHook (
        pwszFuncName,
          ppVFTable [dwOffset],
            pDetour,
              ppOriginal );

    if (status == MH_OK)
    {
      SK_ValidateVFTableAddress (pwszFuncName, *ppVFTable, ppVFTable [dwOffset]);

      status =
        SK_QueueEnableHook (ppVFTable [dwOffset]);
    }
  }

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%s' [VFTable Index: %lu]! ",
                         pwszFuncName, dwOffset );
  }

  return status;
}

MH_STATUS
__stdcall
SK_CreateVFTableHook3 ( const wchar_t  *pwszFuncName,
                              void    **ppVFTable,
                              DWORD     dwOffset,
                              void     *pDetour,
                              void    **ppOriginal )
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  SK_RunOnce (SK_MinHook_Init ());

  MH_STATUS status =
    MH_ERROR_NOT_EXECUTABLE;

  if (ppVFTable != nullptr)
  {
    status =
      SK_CreateFuncHook (
        pwszFuncName,
          ppVFTable [dwOffset],
            pDetour,
              ppOriginal );

    if (status == MH_OK)
    {
      SK_ValidateVFTableAddress (pwszFuncName, *ppVFTable, ppVFTable [dwOffset]);

      //status =
      //  SK_QueueEnableHook (ppVFTable [dwOffset]);
    }
  }

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK ( status,
                       L"Failed to Install Hook for '%s' [VFTable Index: %lu]! ",
                         pwszFuncName, dwOffset );
  }

  return status;
}

#ifdef _DEBUG
#define SK_IsDebug() true
#else
#define SK_IsDebug() false
#endif

struct {
  struct {
    bool enabled = false;
  } ApplyQueuedHooks;
} SKinHookCtx;

bool SK_CanQueuedHooksBeApplied (void)
{
  return SKinHookCtx.ApplyQueuedHooks.enabled;
}

// For completeness; nothing uses this
bool SK_DisableApplyQueuedHooks (void)
{
  bool bBefore =
    SKinHookCtx.ApplyQueuedHooks.enabled;

  SKinHookCtx.ApplyQueuedHooks.enabled = false;

  return bBefore;
}

bool SK_EnableApplyQueuedHooks (void)
{
  bool bBefore =
    SKinHookCtx.ApplyQueuedHooks.enabled;

  SKinHookCtx.ApplyQueuedHooks.enabled = true;

////SK_ApplyQueuedHooks ();

  return bBefore;
}

volatile DWORD SK_MinHook_HooksQueuedButNotApplied = 0;

MH_STATUS
__stdcall
SK_ApplyQueuedHooks (void)
{
  if (! SKinHookCtx.ApplyQueuedHooks.enabled)
  {
    return MH_OK;
  }

  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }


  UINT                         uiHookCount = 0;
  if ( MH_OK == SH_HookCount (&uiHookCount) )
  {  SK_LOG1 ( ( L" -> Installed Hook Count: %lu  "
                     L"[ Queue Initiated by: %ws ]",
                                uiHookCount,
                             SK_SummarizeCaller ().c_str () ),
                                L"HookEngine" );
  }


#ifdef _DEBUG
  SK_LOG_CALL (" Min Hook ");
#else
  if (config.system.log_level > 0) SK_LOG_CALL (" Min Hook ");
#endif

  const DWORD dwStart =
    SK_timeGetTime ();

  ULONG     ldrState  = LDR_LOCK_LOADER_LOCK_DISPOSITION_INVALID;
  ULONG_PTR ldrCookie = 0x0;

  if (ReadULongAcquire (&SK_MinHook_HooksEnqueued) > 0)
    SK_NtLdr_LockLoaderLock (LDR_LOCK_LOADER_LOCK_FLAG_TRY_ONLY, &ldrState, &ldrCookie);

  MH_STATUS status =
    MH_ApplyQueued ();

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK_ ( status, L"Failed to Enable 1 or More Deferred Hooks!" );
  }

  const int lvl =
    SK_IsDebug () ? 0 : 1;

  if (ldrState == LDR_LOCK_LOADER_LOCK_DISPOSITION_LOCK_ACQUIRED)
    SK_NtLdr_UnlockLoaderLock (0x0, ldrCookie);

  SK_LOG ((L" >> %lu ms", SK_timeGetTime () - dwStart), lvl, L" Min Hook ");

  // Regardless the status, we're not going to try to re-install failed hooks...
  //if (status == MH_OK)
  {
    auto enqueued =
      ReadULongAcquire (&SK_MinHook_HooksEnqueued);

    InterlockedExchangeSubtract (
    &SK_MinHook_HooksQueuedButNotApplied,
                                enqueued);
    InterlockedExchangeAdd (
    &SK_MinHook_HooksActive,    enqueued);
    InterlockedExchangeSubtract (
    &SK_MinHook_HooksEnqueued,  enqueued);
  }

  SK_PlugInHooks_Applied (true);

  return status;
}

MH_STATUS
__stdcall
SK_EnableHook (void *pTarget)
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }


  const MH_STATUS status =
    MH_EnableHook (pTarget);

  if (status != MH_OK && status != MH_ERROR_ENABLED)
  {
    if (pTarget != MH_ALL_HOOKS)
    {
      SK_LOG_MINHOOK ( status,
                         L"Failed to Enable Hook with Address: %04ph!",
                           pTarget );
    }

    else
    {
      SK_LOG_MINHOOK_ ( status, L"Failed to Enable All Hooks!" );
    }
  }

  else
  {
    UINT                         uiHookCount = 0;
    if ( MH_OK == SH_HookCount (&uiHookCount) )
    {  SK_LOG1 ( ( L" -> Enabled non-Queued Hook, Count: %lu  "
                            L"[ Inefficient Hooker: %ws ]",
                                  uiHookCount,
                               SK_SummarizeCaller ().c_str () ),
                                  L"HookEngine" );
    }
  }

  SK_PlugInHooks_Applied (false);

  return status;
}

MH_STATUS
__stdcall
SK_EnableHookEx (void *pTarget, UINT idx)
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }


  const MH_STATUS status =
    MH_EnableHookEx (pTarget, idx);

  if (status != MH_OK && status != MH_ERROR_ENABLED)
  {
    if (pTarget != MH_ALL_HOOKS)
    {
      SK_LOG_MINHOOK ( status,
                         L"Failed to Enable Hook (Idx=%lu) with "
                         L"Address: %04ph!",
                           idx, pTarget );
    }

    else
    {
      SK_LOG_MINHOOK ( status, L"Failed to Enable All (Idx=%lu) Hooks!", idx );
    }
  }

  return status;
}

MH_STATUS
__stdcall
SK_DisableHook (void *pTarget)
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }


  const MH_STATUS status =
    MH_DisableHook (pTarget);

  if (status != MH_OK && status != MH_ERROR_DISABLED)
  {
    if (pTarget != MH_ALL_HOOKS)
    {
      SK_LOG_MINHOOK ( status, L"Failed to Disable Hook with Address: %08"
                               _L(PRIxPTR) L"h!",
                         (uintptr_t)pTarget );
    }

    else
    {
      SK_LOG_MINHOOK_ ( status, L"Failed to Disable All Hooks!" );
    }
  }

  return status;
}

MH_STATUS
__stdcall
SK_RemoveHook (void *pTarget)
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }


  const MH_STATUS status =
    MH_RemoveHook (pTarget);

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK ( status, L"Failed to Remove Hook with Address: %08"
                             _L(PRIxPTR) L"h!",
                       (uintptr_t)pTarget );
  }

  return status;
}

MH_STATUS
__stdcall
SK_MinHook_Init (void)
{
  if (   ReadAcquire (&__SK_DLL_Ending  ) ||
      (! ReadAcquire (&__SK_DLL_Attached))  )
  {
    return MH_ERROR_DISABLED;
  }

  const MH_STATUS status =
    MH_Initialize ();

  if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
  {
    SK_RunOnce (
      SK_LOG_MINHOOK_ ( status, L"Failed to Initialize MinHook Library!" )
    );
  }

  return status;
}

MH_STATUS
__stdcall
SK_MinHook_UnInit (void)
{
#ifdef __FULL_UNLOAD
  if (! ReadAcquire (&__SK_DLL_Ending))
#endif
  {
    if (! ReadAcquire (&__SK_DLL_Attached))
    {
      return MH_ERROR_NOT_INITIALIZED;
    }
  }


  const MH_STATUS status =
    MH_Uninitialize ();

  if (status != MH_OK)
  {
    SK_LOG_MINHOOK_ ( status, L"Failed to Uninitialize MinHook Library!" );
  }

  LoadLibraryW_Original       = nullptr;
  LoadLibraryA_Original       = nullptr;
  LoadLibraryExA_Original     = nullptr;
  LoadLibraryExW_Original     = nullptr;
  FreeLibrary_Original        = nullptr;
  SleepEx_Original            = nullptr;
  Sleep_Original              = nullptr;
  GetProcAddress_Original     = nullptr;
  SetLastError_Original       = nullptr;
  RaiseException_Original     = nullptr;
  NtTerminateProcess_Original = nullptr;
  RtlExitUserThread_Original  = nullptr;
  ExitThread_Original         = nullptr;
  _endthreadex_Original       = nullptr;
  TerminateThread_Original    = nullptr;
  TerminateProcess_Original   = nullptr;
  ExitProcess_Original        = nullptr;
  OutputDebugStringA_Original = nullptr;
  OutputDebugStringW_Original = nullptr;

  CloseHandle_Original        = nullptr;

  GlobalAlloc_Original        = nullptr;
  GlobalFree_Original         = nullptr;
  LocalAlloc_Original         = nullptr;
  LocalFree_Original          = nullptr;
  VirtualAlloc_Original       = nullptr;
  VirtualFree_Original        = nullptr;
  RtlAllocateHeap_Original    = nullptr;
  HeapFree_Original           = nullptr;

  GetCommandLineW_Original    = nullptr;
  GetCommandLineA_Original    = nullptr;

  SHGetKnownFolderPath_Original = nullptr;

  SK_Window_UninitHooks ();

  // ... Many, many more...

  return status;
}


#define SK_LEGACY_DEPRECATE_PUBLIC_API(old_fn,new_fn)                     \
  SK_LOG0 ( ( L"WARNING: '%ws' is deprecated, please use: '%ws' instead.",\
              ##old_fn, ##new_fn ),                                       \
              L"Deprecated" );                                            \
            return new_fn

extern "C"
SK_API
MH_STATUS
__stdcall
SK_UnInit_MinHook (void)
{
  SK_LEGACY_DEPRECATE_PUBLIC_API (__FUNCTIONW__, SK_MinHook_UnInit ());
}

extern "C"
SK_API
MH_STATUS
__stdcall
SK_Init_MinHook (void)
{
  SK_LEGACY_DEPRECATE_PUBLIC_API (__FUNCTIONW__, SK_MinHook_Init ());
}