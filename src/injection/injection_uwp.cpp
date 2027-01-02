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
#include <SpecialK/injection/injection.h>

#include <AclAPI.h>
#include <filesystem>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"GlobalHook"

// Windows does not load the DLLs of global hooks into UWP games, but it does
//   load them if the hook targets a specific thread.
//
//   The injection service watches for new CoreWindows, and hooks the thread of
//     those that belong to a whitelisted game until Special K has been loaded.

struct sk_uwp_injection_s
{
  HHOOK     hook     = nullptr;
  DWORD     pid      = 0;
  DWORD     tid      = 0;
  ULONGLONG deadline = 0;
};

// Only accessed by the listener thread
static std::vector <sk_uwp_injection_s> _pending;

static constexpr DWORD SK_UWP_INJECTION_TIMEOUT = 15000UL;
static constexpr DWORD SK_UWP_INJECTION_POLL    = 50UL;

static LRESULT
CALLBACK
SK_UWP_GetMsgProc (int nCode, WPARAM wParam, LPARAM lParam)
{
  return
    CallNextHookEx (nullptr, nCode, wParam, lParam);
}

// Allows an app container to access a file or directory
static bool
SK_UWP_GrantAccess (const wchar_t* wszPath, PSID pSid, DWORD dwAccess, DWORD dwInheritance)
{
  PACL                 pOldDACL = nullptr;
  PACL                 pNewDACL = nullptr;
  PSECURITY_DESCRIPTOR pSD      = nullptr;

  if ( ERROR_SUCCESS !=
         GetNamedSecurityInfoW ( wszPath, SE_FILE_OBJECT,
                                   DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                     &pOldDACL, nullptr, &pSD ) )
    return false;

  bool bGranted = false;

  if (pOldDACL != nullptr)
  {
    for (WORD i = 0 ; i < pOldDACL->AceCount && (! bGranted) ; ++i)
    {
      ACCESS_ALLOWED_ACE* pAce = nullptr;

      if ( GetAce (pOldDACL, i, reinterpret_cast <LPVOID *> (&pAce)) &&
                                pAce->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
           EqualSid (reinterpret_cast <PSID> (&pAce->SidStart), pSid) )
      {
        bGranted =
          ( (pAce->Mask            & dwAccess)      == dwAccess &&
            (pAce->Header.AceFlags & dwInheritance) == dwInheritance );
      }
    }
  }

  // A null DACL already allows everything
  else
    bGranted = true;

  if (! bGranted)
  {
    EXPLICIT_ACCESSW
      access                      = { };
      access.grfAccessPermissions = dwAccess;
      access.grfAccessMode        = GRANT_ACCESS;
      access.grfInheritance       = dwInheritance;
      access.Trustee.TrusteeForm  = TRUSTEE_IS_SID;
      access.Trustee.TrusteeType  = TRUSTEE_IS_UNKNOWN;
      access.Trustee.ptstrName    = static_cast <LPWSTR> (pSid);

    if (ERROR_SUCCESS == SetEntriesInAclW (1, &access, pOldDACL, &pNewDACL))
    {
      bGranted =
        ( ERROR_SUCCESS ==
            SetNamedSecurityInfoW ( const_cast <LPWSTR> (wszPath), SE_FILE_OBJECT,
                                      DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                        pNewDACL, nullptr ) );
    }
  }

  if (pNewDACL != nullptr) LocalFree (pNewDACL);
  if (pSD      != nullptr) LocalFree (pSD);

  return bGranted;
}

// Special K runs with the permissions of the game once it has been loaded, so
//   anything it needs access to has to be prepared by the injection service.
static bool
SK_UWP_PrepareFiles (const wchar_t* wszGame, PSID pSid)
{
  static constexpr DWORD dwRead      = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
  static constexpr DWORD dwReadWrite = dwRead | FILE_GENERIC_WRITE | DELETE;
  static constexpr DWORD dwInherit   = SUB_CONTAINERS_AND_OBJECTS_INHERIT;

  wchar_t                                       wszDll [MAX_PATH + 2] = { };
  if (0 == GetModuleFileNameW (SK_GetDLL (), wszDll,    MAX_PATH))
    return false;

  if (! SK_UWP_GrantAccess (wszDll, pSid, dwRead, NO_INHERITANCE))
    return false;

  const std::filesystem::path
    install_path = std::filesystem::path (wszDll ).parent_path (),
    profile_path = install_path / L"Profiles" /
                   std::filesystem::path (wszGame).filename    ();

  std::error_code                                  ec;
  std::filesystem::create_directories (profile_path, ec);

  // The game is still playable without these, but Special K would not be able
  //   to save anything, or use the global settings and its fonts.
  SK_UWP_GrantAccess (profile_path.c_str (), pSid, dwReadWrite, dwInherit);

  for (const auto* folder : { L"Global", L"Fonts", L"Assets" })
    SK_UWP_GrantAccess ((install_path / folder).c_str (), pSid, dwRead, dwInherit);

  return true;
}

static void
SK_UWP_InjectThread (HWND hWnd)
{
  DWORD       dwPid = 0;
  const DWORD dwTid =
    SK_GetWindowThreadProcessId (hWnd, &dwPid);

  if (dwTid == 0 || dwPid == 0 || SK_Inject_IsInvadingProcess (dwPid))
    return;

  for (const auto& pending : _pending)
  {
    if (pending.pid == dwPid)
      return;
  }

  SK_AutoHandle hProcess (
    OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, dwPid)
  );

  if (! hProcess.isValid ())
    return;

  wchar_t wszGame [MAX_PATH + 2] = { };
  DWORD   dwLen                  = MAX_PATH;

  if (! QueryFullProcessImageNameW (hProcess, 0, wszGame, &dwLen))
    return;

  if ((! SK_Inject_TestWhitelists (wszGame)) ||
         SK_Inject_TestBlacklists (wszGame))
    return;

  // Let the other service handle games that do not match our bitness
  BOOL bWow64Game = FALSE,
       bWow64Self = FALSE;

  if ( (! IsWow64Process (hProcess,             &bWow64Game)) ||
       (! IsWow64Process (GetCurrentProcess (), &bWow64Self)) ||
                           bWow64Game        !=  bWow64Self )
    return;

  HANDLE hToken_ = nullptr;

  if (! OpenProcessToken (hProcess, TOKEN_QUERY, &hToken_))
    return;

  SK_AutoHandle hToken (hToken_);

  // The global hook already takes care of everything else
  DWORD dwAppContainer = 0;
  if ( (! GetTokenInformation (hToken, TokenIsAppContainer, &dwAppContainer,
                                                      sizeof (dwAppContainer), &dwLen)) ||
                                                              dwAppContainer == 0 )
    return;

  alignas (TOKEN_APPCONTAINER_INFORMATION)
    BYTE sid_buffer [sizeof (TOKEN_APPCONTAINER_INFORMATION) + SECURITY_MAX_SID_SIZE] = { };

  if (! GetTokenInformation (hToken, TokenAppContainerSid, sid_buffer, sizeof (sid_buffer), &dwLen))
    return;

  const PSID pSid =
    reinterpret_cast <TOKEN_APPCONTAINER_INFORMATION *> (sid_buffer)->TokenAppContainer;

  if (pSid == nullptr || (! SK_UWP_PrepareFiles (wszGame, pSid)))
    return;

  const HHOOK hHook =
    SetWindowsHookExW (WH_GETMESSAGE, SK_UWP_GetMsgProc, SK_GetDLL (), dwTid);

  if (hHook == nullptr)
    return;

  // The DLL is loaded when the thread processes its next message
  PostThreadMessageW (dwTid, WM_NULL, 0, 0);

  _pending.push_back (
    { hHook, dwPid, dwTid, GetTickCount64 () + SK_UWP_INJECTION_TIMEOUT }
  );
}

static void
SK_UWP_UpdatePending (void)
{
  for (auto it = _pending.begin () ; it != _pending.end () ; )
  {
    // Special K holds its own reference once it is active in the game, so the
    //   hook is not needed anymore.
    if ( SK_Inject_IsInvadingProcess (it->pid)       ||
         GetTickCount64 () >          it->deadline   ||
      (! PostThreadMessageW          (it->tid, WM_NULL, 0, 0)) )
    {
      UnhookWindowsHookEx (it->hook);

      it =
        _pending.erase (it);
    }

    else
      ++it;
  }
}

static void
CALLBACK
SK_UWP_WinEventProc ( HWINEVENTHOOK, DWORD, HWND hWnd,
                      LONG  idObject, LONG idChild,
                      DWORD,          DWORD )
{
  if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || hWnd == nullptr)
    return;

  wchar_t                         wszClass [64] = { };
  if (RealGetWindowClassW (hWnd,  wszClass, 63) == 0 ||
      _wcsicmp (wszClass, L"Windows.UI.Core.CoreWindow") != 0)
    return;

  // Whitelist patterns are written by users, and might not be valid
  try {
    SK_UWP_InjectThread (hWnd);
  }

  catch (const std::exception&)
  {
  }
}

static DWORD
WINAPI
SK_UWP_InjectionThread (LPVOID)
{
  SK_AutoHandle hTeardown (
    OpenEvent ( SYNCHRONIZE, FALSE,
        SK_RunLHIfBitness (32, LR"(Local\SK_GlobalHookTeardown32)",
                               LR"(Local\SK_GlobalHookTeardown64)") )
  );

  const HWINEVENTHOOK hEventHook = hTeardown.isValid () ?
    SetWinEventHook ( EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr,
                        SK_UWP_WinEventProc, 0, 0,
                          WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS )
                                                          : nullptr;

  if (hEventHook != nullptr)
  {
    const HANDLE hEvents [] = { hTeardown.m_h };

    while ( WAIT_OBJECT_0 !=
              MsgWaitForMultipleObjects ( 1, hEvents, FALSE,
                                            _pending.empty () ? INFINITE
                                                              : SK_UWP_INJECTION_POLL,
                                              QS_ALLINPUT ) )
    {
      MSG                  msg = { };
      while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
      {
        TranslateMessage (&msg);
        DispatchMessageW (&msg);
      }

      SK_UWP_UpdatePending ();
    }

    UnhookWinEvent (hEventHook);

    for (const auto& pending : _pending)
      UnhookWindowsHookEx (pending.hook);

    _pending.clear ();
  }

  SK_Thread_CloseSelf ();

  return 0;
}

void
SK_Inject_SpawnUWPListener (void)
{
  SK_Thread_CreateEx (SK_UWP_InjectionThread, L"[SK_INJECT] UWP Injection Listener");
}