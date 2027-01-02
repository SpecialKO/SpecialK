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

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"Compat Sys"

volatile LONG __SK_TaskDialogActive = FALSE;

HWND WINAPI SK_GetForegroundWindow (bool flush);
HWND WINAPI SK_GetFocus            (void);

HRESULT WINAPI
SK_TaskDialogIndirect ( _In_      const TASKDIALOGCONFIG* pTaskConfig,
                        _Out_opt_       int*              pnButton,
                        _Out_opt_       int*              pnRadioButton,
                        _Out_opt_       BOOL*             pfVerificationFlagChecked );

HRESULT
CALLBACK
TaskDialogCallback (
  _In_ HWND     hWnd,
  _In_ UINT     uNotification,
  _In_ WPARAM   wParam,
  _In_ LPARAM   lParam,
  _In_ LONG_PTR dwRefData
)
{
  UNREFERENCED_PARAMETER (dwRefData);
  UNREFERENCED_PARAMETER (wParam);

  if (uNotification == TDN_TIMER)
  {
    if (SK_GetForegroundWindow () != hWnd &&
        SK_GetFocus            () != hWnd)
    {
      SK_RealizeForegroundWindow (hWnd);
    }

    SetForegroundWindow      (hWnd);
    SetWindowPos             (hWnd, HWND_TOPMOST, 0, 0, 0, 0,
                              SWP_ASYNCWINDOWPOS | SWP_SHOWWINDOW   |
                              SWP_NOSIZE         | SWP_NOMOVE       |
                              SWP_NOSENDCHANGING   );
    SetActiveWindow          (hWnd);

    SK_SetWindowLongPtrW     (hWnd, GWL_EXSTYLE,
     ( (SK_GetWindowLongPtrW (hWnd, GWL_EXSTYLE) | (WS_EX_TOPMOST))));
  }

  if (uNotification == TDN_HYPERLINK_CLICKED)
  {
    SK_ShellExecuteW (nullptr, L"open",
      reinterpret_cast <wchar_t *>(lParam), nullptr, nullptr, SW_SHOW);
    return S_OK;
  }

  // It's important to keep the compatibility menu always on top, far more important than even
  //   the "Always On Top" window style can give us.
  if (uNotification == TDN_DIALOG_CONSTRUCTED)
  {
    InterlockedExchange (&__SK_TaskDialogActive, TRUE);

    SK_RealizeForegroundWindow
                             (hWnd);
       SetForegroundWindow   (hWnd);
    SK_SetWindowPos          (hWnd, HWND_TOPMOST, 0, 0, 0, 0,
                              SWP_ASYNCWINDOWPOS | SWP_SHOWWINDOW   |
                              SWP_NOSIZE         | SWP_NOMOVE       |
                              SWP_NOSENDCHANGING   );
    SK_SetActiveWindow       (hWnd);
       SetFocus              (hWnd);

    SK_SetWindowLongPtrW     (hWnd, GWL_EXSTYLE,
     ( (SK_GetWindowLongPtrW (hWnd, GWL_EXSTYLE) | (WS_EX_TOPMOST))));
  }

  if (uNotification == TDN_CREATED)
  {
  }

  if (uNotification == TDN_DESTROYED)
  {
    InterlockedExchange   (&__SK_TaskDialogActive, FALSE);
  }

  return S_OK;
}

HRESULT
__stdcall
SK_TaskBoxWithConfirm ( wchar_t* wszMainInstruction,
                        PCWSTR   wszMainIcon,
                        wchar_t* wszContent,
                        wchar_t* wszConfirmation,
                        wchar_t* wszFooter,
                        PCWSTR   wszFooterIcon,
                        wchar_t* wszVerifyText,
                        BOOL*    verify )
{
  // TODO
  UNREFERENCED_PARAMETER (wszConfirmation);

#ifdef _HAS_TIMER
  const bool timer = true;
#endif

  static const std::wstring ver_str =
    SK_FormatStringW ( L"Special K Compatibility Layer (v %ws)",
                         SK_GetVersionStrW () );

  int              nButtonPressed = 0;
  TASKDIALOGCONFIG task_config    = { };

  task_config.cbSize              = sizeof (task_config);
  task_config.hInstance           = __SK_hModHost;
  task_config.hwndParent          = nullptr;
  task_config.pszWindowTitle      = ver_str.c_str ();
  task_config.dwCommonButtons     = TDCBF_OK_BUTTON;
  task_config.pButtons            = nullptr;
  task_config.cButtons            = 0;
  task_config.dwFlags             = 0x00;
  task_config.pfCallback          = TaskDialogCallback;
  task_config.lpCallbackData      = 0;

  task_config.pszMainInstruction  = wszMainInstruction;

  task_config.pszMainIcon         = wszMainIcon;
  task_config.pszContent          = wszContent;

  task_config.pszFooterIcon       = wszFooterIcon;
  task_config.pszFooter           = wszFooter;

  task_config.pszVerificationText = wszVerifyText;

  if (verify != nullptr && *verify)
    task_config.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;

#ifdef _HAS_TIMER
  if (timer)
#endif
    task_config.dwFlags |= TDF_CALLBACK_TIMER;

  HRESULT hr =
    SK_TaskDialogIndirect ( &task_config,
                             &nButtonPressed,
                               nullptr,
                                 verify );

  return hr;
}

HRESULT
__stdcall
SK_TaskBoxWithConfirmEx ( wchar_t* wszMainInstruction,
                          PCWSTR   wszMainIcon,
                          wchar_t* wszContent,
                          wchar_t* wszConfirmation,
                          wchar_t* wszFooter,
                          PCWSTR   wszFooterIcon,
                          wchar_t* wszVerifyText,
                          BOOL*    verify,
                          wchar_t* wszCommand )
{
  UNREFERENCED_PARAMETER (wszConfirmation);

#ifdef _HAS_TIMER
  const bool timer = true;
#endif

  static const std::wstring ver_str =
    SK_FormatStringW ( L"Special K Compatibility Layer (v %ws)",
                         SK_GetVersionStrW () );

  int              nButtonPressed =   0;
  TASKDIALOGCONFIG task_config    = {   };

  task_config.cbSize              = sizeof (task_config);
  task_config.hInstance           = SK_Modules->HostApp ();
  task_config.hwndParent          = nullptr;
  task_config.pszWindowTitle      = ver_str.c_str ();
  task_config.dwCommonButtons     = TDCBF_OK_BUTTON;

  TASKDIALOG_BUTTON button;
  button.nButtonID               = 0xdead01ae;
  button.pszButtonText           = wszCommand;

  task_config.pButtons           = &button;
  task_config.cButtons           = 1;

  task_config.dwFlags            = 0x00;
  task_config.dwFlags           |= TDF_USE_COMMAND_LINKS | TDF_SIZE_TO_CONTENT |
                                   TDF_POSITION_RELATIVE_TO_WINDOW;

  task_config.pfCallback         = TaskDialogCallback;
  task_config.lpCallbackData     = 0;

  task_config.pszMainInstruction = wszMainInstruction;

  task_config.pszMainIcon        = wszMainIcon;
  task_config.pszContent         = wszContent;

  task_config.pszFooterIcon      = wszFooterIcon;
  task_config.pszFooter          = wszFooter;

  task_config.pszVerificationText = wszVerifyText;

  if (verify != nullptr && *verify)
    task_config.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;

#ifdef _HAS_TIMER
  if (timer)
#endif
    task_config.dwFlags |= TDF_CALLBACK_TIMER;

  HRESULT hr =
    SK_TaskDialogIndirect ( &task_config,
                             &nButtonPressed,
                               nullptr,
                                 verify );

  return hr;
}

enum {
  SK_BYPASS_UNKNOWN    = 0x0,
  SK_BYPASS_ACTIVATE   = 0x1,
  SK_BYPASS_DEACTIVATE = 0x2
};

volatile LONG SK_BypassResult = SK_BYPASS_UNKNOWN;

struct sk_bypass_s {
  constexpr sk_bypass_s (void) = default;

  BOOL    disable                 = FALSE;
  wchar_t wszBlacklist [MAX_PATH] = {   };
} __bypass;



LPVOID pfnGetClientRect    = nullptr;
LPVOID pfnGetWindowRect    = nullptr;
LPVOID pfnGetSystemMetrics = nullptr;

DWORD
WINAPI
SK_Bypass_CRT (LPVOID)
{
  SetCurrentThreadDescription (L"[SK] Compatibility Layer Dialog");

  static BOOL     disable      = __bypass.disable;
         wchar_t* wszBlacklist = __bypass.wszBlacklist;

  bool timer = true;

  int              nButtonPressed = 0;
  TASKDIALOGCONFIG task_config    = { };

  enum {
    BUTTON_INSTALL         = 0,
    BUTTON_UNINSTALL       = 0,
    BUTTON_OK              = 1,
    BUTTON_DISABLE_PLUGINS = 2,
    BUTTON_RESET_CONFIG    = 3,
  };

  // The global injector; local wrapper not installed for the current game
  const TASKDIALOG_BUTTON  buttons_global [] = {  { BUTTON_INSTALL,         L"Install Wrapper DLL" },
                                                  { BUTTON_DISABLE_PLUGINS, L"Disable Plug-Ins"    },
                                                  { BUTTON_RESET_CONFIG,    L"Reset Config"        },
                                               };

  // Wrapper installation in system containing global version of Special K
  const TASKDIALOG_BUTTON  buttons_local  [] = {  { BUTTON_UNINSTALL,       L"Uninstall Wrapper DLL" },
                                                  { BUTTON_DISABLE_PLUGINS, L"Disable Plug-Ins"      },
                                                  { BUTTON_RESET_CONFIG,    L"Reset Config"          },
                                               };

  // Standalone Special K mod; no global injector detected
  const TASKDIALOG_BUTTON  buttons_standalone  [] = {  { BUTTON_UNINSTALL,       L"Uninstall Mod"    },
                                                       { BUTTON_DISABLE_PLUGINS, L"Disable Plug-Ins" },
                                                       { BUTTON_RESET_CONFIG,    L"Reset Config"     },
                                                    };

  bool gl     = false,
       vulkan = false,
       d3d9   = false,
       d3d8   = false,
       dxgi   = false,
       ddraw  = false,
       d3d11  = false,
       d3d12  = false,
       glide  = false;

  SK_TestRenderImports (__SK_hModHost, &gl, &vulkan, &d3d9, &dxgi, &d3d11, &d3d12, &d3d8, &ddraw, &glide);

  const bool no_imports = !(gl || vulkan || d3d9 || d3d8 || ddraw || d3d11 || d3d12 || glide);

  auto dgVoodoo_Check = [](void) ->
    bool
    {
      return
        GetFileAttributesA (
          SK_FormatString ( R"(%ws\PlugIns\ThirdParty\dgVoodoo\d3dimm.dll)",
                              SK_GetInstallPath ()
                          ).c_str ()
        ) != INVALID_FILE_ATTRIBUTES;
    };

  auto dgVoodoo_Nag = [&](void) ->
    bool
    {
      while (
        MessageBox (HWND_DESKTOP, L"dgVoodoo is required for Direct3D8 / DirectDraw support\r\n\t"
                                  L"Please install its DLLs to 'Documents\\My Mods\\Special K\\PlugIns\\ThirdParty\\dgVoodoo'",
                                    L"Third-Party Plug-In Required",
                                      MB_ICONSTOP | MB_RETRYCANCEL) == IDRETRY && (! dgVoodoo_Check ())
            ) ;

      return dgVoodoo_Check ();
    };

#ifdef _M_IX86
  const bool has_dgvoodoo = dgVoodoo_Check ();
#endif

  const wchar_t* wszAPI = SK_GetBackend ();

  if (config.apis.last_known != SK_RenderAPI::Reserved)
  {
    switch (static_cast <SK_RenderAPI> (config.apis.last_known))
    {
      case SK_RenderAPI::D3D8:
      case SK_RenderAPI::D3D8On11:
      case SK_RenderAPI::D3D8On12:
        wszAPI = L"d3d8";
        SK_SetDLLRole (DLL_ROLE::D3D8);
        break;
      case SK_RenderAPI::DDraw:
      case SK_RenderAPI::DDrawOn11:
      case SK_RenderAPI::DDrawOn12:
        wszAPI = L"ddraw";
        SK_SetDLLRole (DLL_ROLE::DDraw);
        break;
      case SK_RenderAPI::D3D10:
      case SK_RenderAPI::D3D11:
      case SK_RenderAPI::D3D12:
        wszAPI = L"dxgi";
        SK_SetDLLRole (DLL_ROLE::DXGI);
        break;
      case SK_RenderAPI::D3D9:
      case SK_RenderAPI::D3D9Ex:
        wszAPI = L"d3d9";
        SK_SetDLLRole (DLL_ROLE::D3D9);
        break;
      case SK_RenderAPI::OpenGL:
        wszAPI = L"OpenGL32";
        SK_SetDLLRole (DLL_ROLE::OpenGL);
        break;
      case SK_RenderAPI::Vulkan:
        wszAPI = L"vulkan-1";
        SK_SetDLLRole (DLL_ROLE::Vulkan);
        break;
    }
  }

  static wchar_t wszAPIName [128] = { L"Auto-Detect   " };
       lstrcatW (wszAPIName, L"(");
       lstrcatW (wszAPIName, wszAPI);
       lstrcatW (wszAPIName, L")");

  if (no_imports && config.apis.last_known == SK_RenderAPI::Reserved)
    lstrcatW (wszAPIName, L"  { Import Address Table FAIL -> Detected API May Be Wrong }");

  const TASKDIALOG_BUTTON rbuttons [] = {  { 0, wszAPIName          },
                                           { 1, L"Enable All APIs"  },
#ifdef _M_IX86
                                           { 7, L"Direct3D8"        },
                                           { 8, L"DirectDraw"       },
#endif
                                           { 2, L"Direct3D9{Ex}"    },
                                           { 3, L"Direct3D11"       },
                                           { 4, L"Direct3D12"       },
                                           { 5, L"OpenGL"           },
#ifdef _M_AMD64
                                           { 6, L"Vulkan"           }
#endif
                                       };
  static const std::wstring ver_str =
    SK_FormatStringW ( L"Special K Compatibility Layer (v %ws)",
                         SK_GetVersionStrW () );

  task_config.cbSize              = sizeof (task_config);
  task_config.hInstance           = __SK_hModHost;
  task_config.hwndParent          = nullptr;
  task_config.pszWindowTitle      = ver_str.c_str ();
  task_config.dwCommonButtons     = TDCBF_OK_BUTTON;
  task_config.pRadioButtons       = rbuttons;
  task_config.cRadioButtons       = ARRAYSIZE (rbuttons);

  if (SK_IsInjected ())
  {
    task_config.pButtons          =            buttons_global;
    task_config.cButtons          = ARRAYSIZE (buttons_global);
  }

  else
  {
    if (SK_HasGlobalInjector ())
    {
      task_config.pButtons        =            buttons_local;
      task_config.cButtons        = ARRAYSIZE (buttons_local);
    }

    else
    {
      task_config.pButtons        =            buttons_standalone;
      task_config.cButtons        = ARRAYSIZE (buttons_standalone);
    }
  }

  task_config.dwFlags             = 0x00;
  task_config.pfCallback          = TaskDialogCallback;
  task_config.lpCallbackData      = 0;
  task_config.nDefaultButton      = TDCBF_OK_BUTTON;

  task_config.pszMainInstruction  = L"Special K Injection Compatibility Options";

  task_config.pszMainIcon         = TD_SHIELD_ICON;
  task_config.pszContent          = L"Compatibility Mode has been Activated by Pressing and "
                                    L"Holding Ctrl + Shift"
                                    L"\n\nUse this menu to troubleshoot problems caused by"
                                    L" the software";

  if (SK_IsInjected ())
  {
    task_config.pszFooterIcon       = TD_INFORMATION_ICON;
    task_config.pszFooter           = L"WARNING: Installing the wrong API wrapper may require "
                                      L"manual recovery; if in doubt, use AUTO.";
    task_config.pszVerificationText = L"Disable Global Injection for this Game";
  }

  else
  {
    task_config.pszFooter           = nullptr;
    task_config.pszVerificationText = nullptr;
  }

  if (__bypass.disable)
    task_config.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;

  if (timer) //-V547
    task_config.dwFlags |= TDF_CALLBACK_TIMER;

  int nRadioPressed = 0;


  HRESULT hr =
    SK_TaskDialogIndirect ( &task_config,
                             &nButtonPressed,
                               &nRadioPressed,
                                 SK_IsInjected () ? &disable : nullptr );


  extern iSK_INI* dll_ini;
  const  wchar_t* wszConfigName = L"";

  if (SK_IsInjected ())
    wszConfigName = L"SpecialK";

  else
  {
    wszConfigName = dll_ini != nullptr       ?
                    dll_ini->get_filename () :
                            SK_GetBackend ();
  }

  std::wstring temp_dll;


  SK_LoadConfig (wszConfigName);

  SK_ReleaseAssert (dll_ini != nullptr);

  config.apis.d3d9.hook       = false;
  config.apis.d3d9ex.hook     = false;
  config.apis.dxgi.d3d11.hook = false;
  config.apis.dxgi.d3d12.hook = false;

  config.apis.OpenGL.hook     = false;

#ifdef _M_AMD64
  config.apis.Vulkan.hook     = false;
#else /* _M_IX86 */
  config.apis.d3d8.hook       = false;
  config.apis.ddraw.hook      = false;
#endif

  if (SUCCEEDED (hr))
  {
    if (nRadioPressed == 0)
    {
      if (SK_GetDLLRole () & DLL_ROLE::DXGI)
      {
        config.apis.dxgi.d3d11.hook = true;
        config.apis.dxgi.d3d12.hook = true;
      }

      if (SK_GetDLLRole () & DLL_ROLE::D3D9)
      {
        config.apis.d3d9.hook   = true;
        config.apis.d3d9ex.hook = true;
      }

      if (SK_GetDLLRole () & DLL_ROLE::OpenGL)
      {
        config.apis.OpenGL.hook = true;
      }

#ifdef _M_IX86
      if (SK_GetDLLRole () & DLL_ROLE::D3D8)
      {
        config.apis.d3d8.hook       = true;
        config.apis.dxgi.d3d11.hook = true;
        config.apis.dxgi.d3d12.hook = true;
      }

      if (SK_GetDLLRole () & DLL_ROLE::DDraw)
      {
        config.apis.ddraw.hook      = true;
        config.apis.dxgi.d3d11.hook = true;
        config.apis.dxgi.d3d12.hook = true;
      }
#else
#endif
    }

    switch (nRadioPressed)
    {
      case 0:
        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ()) SK_Inject_SwitchToRenderWrapperEx (SK_GetDLLRole ());
          else
          {
            SK_Inject_SwitchToGlobalInjector ();

            temp_dll = std::wstring (
                         SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
            }
        }
        break;

      case 1:
        config.apis.d3d9.hook       = true;
        config.apis.d3d9ex.hook     = true;

        config.apis.dxgi.d3d11.hook = true;
        config.apis.dxgi.d3d12.hook = true;

        config.apis.OpenGL.hook     = true;

#ifdef _M_IX86
        config.apis.d3d8.hook       = true;
        config.apis.ddraw.hook      = true;
#else /* _M_AMD64 */
        config.apis.Vulkan.hook     = true;
#endif

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ()) SK_Inject_SwitchToRenderWrapperEx  (SK_GetDLLRole ());
          else
          {
            SK_Inject_SwitchToGlobalInjector ();

            temp_dll = std::wstring (
                         SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
            }
        }
        break;

      case 2:
        config.apis.d3d9.hook       = true;
        config.apis.d3d9ex.hook     = true;

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ())
          {
            //temp_dll = L"d3d9.dll";
            SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::D3D9);
          }

          else
          {
            temp_dll = SK_UTF8ToWideChar (
                         SK_FormatString ( R"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
            SK_Inject_SwitchToGlobalInjector ();
          }
        }
        break;

      case 3:
        config.apis.dxgi.d3d11.hook = true;

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ())
          {
            //temp_dll = L"dxgi.dll";
            SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::DXGI);
          }

          else
          {
            SK_Inject_SwitchToGlobalInjector ();

            temp_dll = std::wstring (
                         SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
          }
        }
        break;

      case 4:
        config.apis.dxgi.d3d11.hook = true; // Required by D3D12 code :P
        config.apis.dxgi.d3d12.hook = true;

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ())
          {
            //temp_dll = L"dxgi.dll";
            SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::DXGI);
          }
          else
          {
            SK_Inject_SwitchToGlobalInjector ();

            temp_dll = std::wstring (
                         SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
            }
        }
        break;

      case 5:
        config.apis.OpenGL.hook = true;

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (SK_IsInjected ())
          {
            //temp_dll = L"OpenGL32.dll";
            SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::OpenGL);
          }

          else
          {
            SK_Inject_SwitchToGlobalInjector ();

            temp_dll = std::wstring (
                         SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                           SK_GetInstallPath (),
#ifdef _M_IX86
                             32
#else /* _M_AMD64 */
                             64
#endif
                         )
                      );
          }
        }
        break;

#ifdef _M_AMD64
      case 6:
        config.apis.Vulkan.hook = true;
        break;
#endif

#ifdef _M_IX86
      case 7:
        config.apis.dxgi.d3d11.hook = true;  // D3D8 on D3D11 (not native D3D8)
        config.apis.dxgi.d3d12.hook = true;  // D3D8 on D3D12 (not native D3D8)
        config.apis.d3d8.hook       = true;

        if (has_dgvoodoo || dgVoodoo_Nag ())
        {
          if (nButtonPressed == BUTTON_INSTALL)
          {
            if (SK_IsInjected ())
            {
              SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::D3D8);
            }

            else
            {
              SK_Inject_SwitchToGlobalInjector ();

              temp_dll = std::wstring (
                           SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                             SK_GetInstallPath (),
#ifdef _M_IX86
                               32
#else /* _M_AMD64 */
                               64
#endif
                           )
                        );
            }
          }
        }
        break;

      case 8:
        config.apis.dxgi.d3d11.hook = true;  // DDraw on D3D11 (not native DDraw)
        config.apis.dxgi.d3d12.hook = true;  // DDraw on D3D12 (not native DDraw)
        config.apis.ddraw.hook      = true;

        if (nButtonPressed == BUTTON_INSTALL)
        {
          if (has_dgvoodoo || dgVoodoo_Nag ())
          {
            if (SK_IsInjected ())
              SK_Inject_SwitchToRenderWrapperEx (DLL_ROLE::DDraw);
            else
            {
              SK_Inject_SwitchToGlobalInjector ();

              temp_dll = std::wstring (
                           SK_FormatStringW ( LR"(%ws\SpecialK%lu.dll)",
                             SK_GetInstallPath (),
#ifdef _M_IX86
                               32
#else /* _M_AMD64 */
                               64
#endif
                           )
                        );
            }
          }
        }
        break;
#endif

      default:
        break;
    }


    if (nButtonPressed == BUTTON_DISABLE_PLUGINS)
    {
      // TEMPORARY: There will be a function to disable plug-ins here, for now
      //              just disable ReShade.
#ifdef _M_AMD64
      dll_ini->remove_section (L"Import.ReShade64");
      dll_ini->remove_section (L"Import.ReShade64_Custom");
#else /* _M_IX86 */
      dll_ini->remove_section (L"Import.ReShade32");
      dll_ini->remove_section (L"Import.ReShade32_Custom");
#endif
      dll_ini->write ();
    }

    if (nButtonPressed == BUTTON_RESET_CONFIG)
    {
      std::wstring fname =
        dll_ini->get_filename ();

      // Invalidate, so we don't write the INI we just deleted :)
      dll_ini->rename (L"");

      DeleteFileW     (fname.c_str ());
      SK_DeleteConfig (wszConfigName);

      // Hard-code known plug-in config files -- bad (lack of) design.
      //
      SK_DeleteConfig (L"FAR.ini");   SK_DeleteConfig (L"UnX.ini");   SK_DeleteConfig (L"PPrinny.ini");
      SK_DeleteConfig (L"TBFix.ini"); SK_DeleteConfig (L"TSFix.ini"); SK_DeleteConfig (L"TZFix.ini");
    }

    else if (nButtonPressed != BUTTON_OK)
    {
      SK_SaveConfig   (wszConfigName);
      dll_ini->rename (L"");
    }

    if ( nButtonPressed         == BUTTON_INSTALL &&
         no_imports                               &&
         nRadioPressed          == 0 /* Auto */   &&
         config.apis.last_known == SK_RenderAPI::Reserved )
    {
      MessageBoxA   ( SK_HWND_DESKTOP,
                        SK_FormatString ( "API detection may be incorrect, delete '%ws.dll' "
                                          "manually if Special K does not inject "
                                          "itself.", SK_GetBackend () ).c_str (),
                          "Possible API Detection Problems",
                            MB_ICONINFORMATION | MB_OK
                    );
      SK_ShellExecuteW ( SK_HWND_DESKTOP, L"explore", SK_GetHostPath (), nullptr, nullptr, SW_SHOWNORMAL );
    }

    if (disable)
    {
      FILE* fDeny =
        _wfopen (wszBlacklist, L"w");

      if (fDeny != nullptr)
      {
        fputc  ('\0', fDeny);
        fflush (      fDeny);
        fclose (      fDeny);
      }

      InterlockedExchange (&SK_BypassResult, SK_BYPASS_ACTIVATE);
    }

    else
    {
      DeleteFileW         (wszBlacklist);
      InterlockedExchange (&SK_BypassResult, SK_BYPASS_DEACTIVATE);
    }
  }

  if (nButtonPressed == BUTTON_INSTALL)
  {
    // Wake SKIF up and simulate a successful game launch (as global injection)
    SK_Inject_BroadcastInjectionNotify (true);
    SK_Inject_BroadcastExitNotify      (true);
  }

  if (temp_dll.empty ())
    SK_RestartGame (nullptr);
  else
    SK_RestartGame (temp_dll.c_str ());

  SK_Thread_CloseSelf ();

  ExitProcess (0);

  // The old system to try and restart the bootstrapping process
  //   is impractical, restarting the game works better.
  //
  ///else
  ///{
  ///  dll_ini->write (dll_ini->get_filename ());
  ///  SK_SaveConfig  ();
  ///
  ///  SK_EnumLoadedModules (SK_ModuleEnum::PostLoad);
  ///  SK_ResumeThreads     (suspended_tids);
  ///}

  return 0;
}



std::pair <std::queue <DWORD>, BOOL>
__stdcall
SK_BypassInject (void)
{
  lstrcpyW (__bypass.wszBlacklist, SK_GetBlacklistFilename ());

  __bypass.disable =
    (GetFileAttributesW (__bypass.wszBlacklist) != INVALID_FILE_ATTRIBUTES);

  SK_Thread_Create ( SK_Bypass_CRT, nullptr );

  return
    std::make_pair (std::queue <DWORD> { }, __bypass.disable);
}


std::optional <bool>
SK_COMPAT_IsRTSSUsingDetoursHooking (void)
{
  static constexpr wchar_t *wszRTSSHooksDLLName =
    SK_RunLHIfBitness ( 32,  L"RTSSHooks.dll",
                             L"RTSSHooks64.dll" );

  auto hModRTSSHooks =
    SK_GetModuleHandleW (wszRTSSHooksDLLName);

  if (hModRTSSHooks == 0)
  {
    return std::nullopt;
  }

  static int result  = -1;
  if (       result != -1)
    return ( result !=  FALSE);

  wchar_t              wszPathToRTSS [MAX_PATH + 2] = {};
  wcsncpy_s           (wszPathToRTSS, MAX_PATH,
  SK_GetModuleFullName(     hModRTSSHooks).c_str (), _TRUNCATE);
  PathRemoveFileSpecW (wszPathToRTSS);

  wchar_t     wszAppProfile [MAX_PATH + 2] = {};
  swprintf_s (wszAppProfile, MAX_PATH,
                LR"(%ws\Profiles\%ws.cfg)",
                       wszPathToRTSS, SK_GetHostApp ());

  if (! PathFileExistsW (wszAppProfile))
  {
    wcsncpy_s   (wszAppProfile, MAX_PATH, wszPathToRTSS, _TRUNCATE);
    PathAppendW (wszAppProfile, LR"(Profiles\Global)");
  }
  
  if (PathFileExistsW (wszAppProfile))
  {
    FILE* fRTSSConfig  = _wfopen (wszAppProfile, L"r");
    if (  fRTSSConfig != nullptr )
    {
      auto size = (size_t)
        SK_File_GetSize (wszAppProfile);
  
      auto        rtss_config = 
                 std::make_unique <char []> (size + 1);
      ZeroMemory (rtss_config.get (), size + 1);
      fread      (rtss_config.get (), size,  1, fRTSSConfig);
      fclose     (                              fRTSSConfig);
  
      if (     StrStrA (rtss_config.get (), "UseDetours=0"))
      {
        result = FALSE;
        return   false;
      }

      else if (StrStrA (rtss_config.get (), "UseDetours="))
      {
        result = TRUE;
        return   true;
      }
    }
  }

  SK_LOGi0 (
    L"RTSS is loaded, but cannot determine its configuration for %ws!",
    SK_GetHostApp ()
  );

  return std::nullopt;
}

void
SK_COMPAT_WarnIfRTSSIsIncompatible (void)
{
  auto is_compatible =
    SK_COMPAT_IsRTSSUsingDetoursHooking ();

  if ( is_compatible.has_value () &&
      *is_compatible == false )
  {
    // User only needs 1 warning :)
    SK_RunOnce (
      SK_MessageBox (
        L"RivaTuner Statistics Server is Misconfigured!"
        L"\r\n\r\nPlease enable 'Microsoft Detours API Hooking'",
        L"Special K Has Detected a Serious Software Incompatibility",
          MB_OK | MB_ICONSTOP
      );
    );
  }
}

void
SK_COMPAT_FixUpFullscreen_DXGI (bool Fullscreen)
{
  if (Fullscreen)
  {
    if (SK_GetCurrentGameID () == SK_GAME_ID::WorldOfFinalFantasy)
    {
      ShowCursor    (TRUE);
      ShowWindow    ( SK_GetForegroundWindow (), SW_HIDE );
      MessageBox    ( SK_GetForegroundWindow (),
                        L"Please re-configure this game to run in windowed mode",
                          L"Special K Conflict",
                            MB_OK        | MB_SETFOREGROUND |
                            MB_APPLMODAL | MB_ICONASTERISK );

      SK_ShellExecuteW (HWND_DESKTOP, L"open", L"WOFF_config.exe", nullptr, nullptr, SW_NORMAL);

      while (SK_IsProcessRunning (L"WOFF_config.exe"))
        SK_Sleep (250UL);

      SK_ShellExecuteW (HWND_DESKTOP, L"open", L"WOFF.exe",        nullptr, nullptr, SW_NORMAL);

      ExitProcess   (0x00);
    }

#if 0
    if (config.window.background_render)
    {   config.window.background_render = false;

      SK_ImGui_Warning (L"\"Continue Rendering\" mode has been disabled because game is using Fullscreen Exclusive.");
    }

    // If this were left on, it would cause problems in some games like Dying Light
    if (config.window.fullscreen)
    {   config.window.fullscreen = false;
    }
#endif
  }
}




//
// MSI Nahimic sometimes @#$%s the bed if MMDevAPI.dll is not loaded
//   in the right order, so to make it happy, we need a link-time reference
//     to a function in that DLL that won't be optimized away.
//
//   This causes the kernel to load MMDevAPI before Special K and before
//     Nahimic, and now we don't race to be the first to blow up the program.
//
HRESULT
SK_COMPAT_FixNahimicDeadlock (void)
{
  SK_ComPtr <IActivateAudioInterfaceAsyncOperation> aOp;

  ActivateAudioInterfaceAsync ( L"I don't exist",
                                  __uuidof (IAudioClient),
                                    nullptr, nullptr, &aOp );

  if (SK_GetModuleHandle (L"Nahimic2DevProps.dll"))
    return S_OK;

  return S_FALSE;
}


//
// Volatile engine (vdebug.dll)
//
//   The engine's debug helper remembers the name of every module it has ever
//   seen in a fixed-size table (128 entries of MAX_PATH characters) at the end
//   of its .data section, and adds to it without checking for room. The game
//   refreshes that table each time it loads a DLL.
//
//   On its own the game stays under the limit. Special K brings a few dozen
//   system DLLs into the process with it, and once the 131st module is seen
//   the helper writes past the end of the page and the game crashes (usually
//   at a loading screen, where the game loads more of its own modules).
//
//   The table is only used to print symbol names when the game reports an
//   error of its own, so it is safe to stop updating it when it is nearly full.
//
using VDBG_UpdateLoadedModules_pfn = bool (__cdecl *)(void);
static VDBG_UpdateLoadedModules_pfn
       VDBG_UpdateLoadedModules_Original = nullptr;

static bool
__cdecl
VDBG_UpdateLoadedModules_Detour (void)
{
  // Modules that were unloaded are never removed from the table, so
  //   leave some room between this and the table's capacity of 128.
  static constexpr DWORD _MaxSafeModules = 112;

  HMODULE hModUnused = nullptr;
  DWORD   cbNeeded   = 0;

  // A buffer that is too small is not an error; the size needed for
  //   every module in the process is still reported.
  if ( EnumProcessModules ( GetCurrentProcess (), &hModUnused,
                                          sizeof (hModUnused), &cbNeeded ) &&
                           ( cbNeeded / sizeof (HMODULE) ) >= _MaxSafeModules )
  {
    SK_RunOnce (
      SK_LOGi0 ( L"vdebug.dll: %lu modules are loaded, and the game's debug helper only"
                 L" has room to track 128; it will not be told about any more.",
                   static_cast <ULONG> (cbNeeded / sizeof (HMODULE)) )
    );

    // What the helper returns when it succeeds
    return true;
  }

  return
    VDBG_UpdateLoadedModules_Original ();
}

void
SK_COMPAT_FixVolatileDebugHelper (void)
{
  if (SK_GetModuleHandleW (L"vdebug.dll") == nullptr)
    return;

  // Other software may use the same name for an unrelated DLL
  if ( SK_GetProcAddress (L"vdebug.dll", "VDBG_UpdateLoadedModules") == nullptr ||
       SK_GetProcAddress (L"vdebug.dll", "VDBG_ShowCallstack")       == nullptr )
  {
    return;
  }

  void* pTarget = nullptr;

  if ( MH_OK ==
         SK_CreateDLLHook2 (      L"vdebug.dll",
                                   "VDBG_UpdateLoadedModules",
                                    VDBG_UpdateLoadedModules_Detour,
           static_cast_p2p <void> (&VDBG_UpdateLoadedModules_Original),
                                 &pTarget ) && pTarget != nullptr )
  {
    SK_EnableHook (pTarget);

    SK_LOGi0 (L"vdebug.dll: Limiting the number of modules the game's debug helper tracks.");
  }
}


bool
SK_COMPAT_IsSystemDllInstalled (const wchar_t* wszDll, bool* locally)
{
  if (GetFileAttributesW (wszDll) != INVALID_FILE_ATTRIBUTES)
  {
    if (locally != nullptr) *locally = true;
  }

  else if (locally != nullptr) *locally = false;

  wchar_t wszSystemDir [MAX_PATH + 2] = { };

#ifdef _M_AMD64
  GetSystemDirectoryW (wszSystemDir, MAX_PATH);
#else /* _M_IX86 */
  BOOL bWoW64 = FALSE;
  if (IsWow64Process (SK_GetCurrentProcess (), &bWoW64) && bWoW64)
    GetSystemWow64DirectoryW (wszSystemDir, MAX_PATH);
  else
    GetSystemDirectoryW      (wszSystemDir, MAX_PATH);
#endif

  PathAppendW (wszSystemDir, wszDll);

  return
    GetFileAttributesW (wszSystemDir) != INVALID_FILE_ATTRIBUTES;
};


void
SK_COMPAT_UnloadFraps (void)
{
#ifdef _M_AMD64
  if (SK_GetModuleHandle (L"fraps64.dll"))
  {
       UnhookWindowsHookEx ((HHOOK) SK_GetProcAddress (L"fraps64.dll", "FrapsProcCBT"));
    SK_FreeLibrary (               SK_GetModuleHandle (L"fraps64.dll"));
  }
#else /* _M_IX86 */
  if (SK_GetModuleHandle (L"fraps.dll"))
  {
       UnhookWindowsHookEx ((HHOOK) SK_GetProcAddress (L"fraps.dll", "FrapsProcCBT"));
    SK_FreeLibrary (               SK_GetModuleHandle (L"fraps.dll"));
  }
#endif
}

bool
SK_COMPAT_IsFrapsPresent (void)
{
#ifdef _M_AMD64
  if (SK_GetModuleHandle (L"fraps64.dll") != nullptr)
#else /* _M_IX86 */
  if (SK_GetModuleHandle (L"fraps.dll") != nullptr)
#endif
  {
    SK_ImGui_Warning (L"FRAPS has been detected, expect weird things to happen until you uninstall it.");
    return true;
  }

  return false;
}

bool SK_COMPAT_IgnoreDxDiagnCall (LPCVOID pReturn)
{
  return
    (! config.compatibility.allow_dxdiagn) &&
    (! _wcsicmp (SK_GetCallerName (pReturn).c_str (),
                                L"dxdiagn.dll"));
}

bool SK_COMPAT_IgnoreNvCameraCall (LPCVOID pReturn)
{
  return
    ( config.nvidia.bugs.bypass_ansel) &&
    ( StrStrIW (SK_GetCallerName (pReturn).c_str (),
                                L"NvCamera"));
}

bool SK_COMPAT_IgnoreEOSOVHCall (LPCVOID pReturn)
{
  return
    (! _wcsicmp ( SK_GetCallerName (pReturn).c_str (),
       SK_RunLHIfBitness ( 32, L"EOSOVH-Win32-Shipping.dll",
                               L"EOSOVH-Win64-Shipping.dll" ) ) );
}

void
SK_COMPAT_ApplyHIDAttachFixUps (void)
{
  // Game will not respond to gamepad input until the user clicks the mouse...
  if (SK_IsCurrentGame (SK_GAME_ID::DOOMTheDarkAges))
  {
    SK_LOGi0 (L"Applying HID input fixup for DOOM The Dark Ages...");

    INPUT             input            = {         };
                      input.type       = INPUT_MOUSE;
                      input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE;
                      input.mi.dx      = game_window.actual.window.left + (game_window.actual.window.right  - game_window.actual.window.left) / 2;
                      input.mi.dy      = game_window.actual.window.top  + (game_window.actual.window.bottom - game_window.actual.window.top ) / 2;
    SK_SendInput (1, &input, sizeof (INPUT));
                      input.mi.dwFlags = MOUSEEVENTF_LEFTUP   | MOUSEEVENTF_ABSOLUTE;
    SK_SendInput (1, &input, sizeof (INPUT));
  }
}

bool
SK_COMPAT_IsIncompatibleWinHTTP (void)
{
  static bool incompatible = false;

  SK_RunOnce (
    wchar_t               wszWorkingDir [MAX_PATH + 2] = {};
    wchar_t               wszSystemDir  [MAX_PATH + 2] = {};
    GetSystemDirectoryW  (wszSystemDir,  MAX_PATH);
    GetCurrentDirectoryW (               MAX_PATH,
                          wszWorkingDir);

    std::error_code ec;

    if (  std::filesystem::exists     (std::filesystem::path (wszWorkingDir) / L"winhttp.dll", ec) &&
        ! std::filesystem::equivalent (std::filesystem::path (wszSystemDir)  / L"winhttp.dll",
                                       std::filesystem::path (wszWorkingDir) / L"winhttp.dll", ec))
    {
      incompatible = true;
    }
  );

  return incompatible;
}

// WinINet delay-loads winhttp.dll by name, and the loader satisfies that using
//   whichever winhttp.dll was loaded first. Proxy DLLs (i.e. BepInEx) usually do
//     not export the undocumented functions WinINet needs, so InternetOpen fails.
//
//  * Point WinINet's imports at the system's DLL; the proxy itself is unaffected.
//
//  * WinINet never recovers from a failed InternetOpen, even one made by the game,
//      so this should be called as early as possible.
bool
SK_COMPAT_FixWinINetImports (void)
{
  static std::atomic_bool finished = false;

  if (finished)
    return true;

  // Do not load the system's DLL until something else has loaded a winhttp.dll,
  //   or a proxy that is loaded by name later on would never be loaded at all.
  //
  //  * Without a proxy, WinINet finds the system's DLL on its own.
  if (SK_GetModuleHandleW (L"winhttp.dll") == nullptr)
    return true;

  wchar_t           wszSystemWinHTTP [MAX_PATH + 2] = {};
  SK_PathCombineW ( wszSystemWinHTTP,
                      SK_GetSystemDirectory (), L"winhttp.dll" );

  // This reference is intentionally never released
  const HMODULE hModSystem  = SK_LoadLibraryW     (wszSystemWinHTTP);
  const HMODULE hModWinINet = SK_GetModuleHandleW (L"wininet.dll");

  if (hModSystem == nullptr || hModWinINet == nullptr)
  {
    SK_LOGi0 (L"Unable to load WinHTTP (%p) or WinINet (%p)", hModSystem, hModWinINet);
    return false;
  }

  // The system's DLL was loaded first, WinINet will use it without any help.
  if (SK_GetModuleHandleW (L"winhttp.dll") == hModSystem)
  {
    finished = true;
    return true;
  }

  auto pBase = reinterpret_cast <uint8_t *>          (hModWinINet);
  auto pDOS  = reinterpret_cast <IMAGE_DOS_HEADER *> (pBase);
  auto pNT   = reinterpret_cast <IMAGE_NT_HEADERS *> (pBase + pDOS->e_lfanew);

  const auto& dir =
    pNT->OptionalHeader.DataDirectory [IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];

  if (dir.VirtualAddress == 0 || dir.Size == 0)
    return true;

  // Only guards page protection; never held while calling into the loader
  static SRWLOCK lock = SRWLOCK_INIT;

  int patched = 0,
      failed  = 0;

  for ( auto pDesc = reinterpret_cast <IMAGE_DELAYLOAD_DESCRIPTOR *> (pBase + dir.VirtualAddress);
             pDesc->DllNameRVA != 0;
           ++pDesc )
  {
    if (_stricmp (reinterpret_cast <const char *> (pBase + pDesc->DllNameRVA), "winhttp.dll") != 0)
      continue;

    auto pIAT = reinterpret_cast <IMAGE_THUNK_DATA *> (pBase + pDesc->ImportAddressTableRVA);
    auto pINT = reinterpret_cast <IMAGE_THUNK_DATA *> (pBase + pDesc->ImportNameTableRVA);

    for ( ; pINT->u1.AddressOfData != 0; ++pINT, ++pIAT )
    {
      const char* szFunc =
        IMAGE_SNAP_BY_ORDINAL (pINT->u1.Ordinal) ?
          reinterpret_cast <const char *> (IMAGE_ORDINAL (pINT->u1.Ordinal)) :
          reinterpret_cast <IMAGE_IMPORT_BY_NAME *> (pBase + pINT->u1.AddressOfData)->Name;

      const FARPROC pfnSystem =
        SK_GetProcAddress (hModSystem, szFunc);

      DWORD dwOldProtect = 0;

      AcquireSRWLockExclusive (&lock);

      if ( pfnSystem != nullptr &&
             VirtualProtect (pIAT, sizeof (*pIAT), PAGE_READWRITE, &dwOldProtect) )
      {
        InterlockedExchangePointer (
          reinterpret_cast <PVOID *> (&pIAT->u1.Function),
          reinterpret_cast <PVOID>   (pfnSystem)
        );

        VirtualProtect (pIAT, sizeof (*pIAT), dwOldProtect, &dwOldProtect);

        ++patched;
      }

      else
        ++failed;

      ReleaseSRWLockExclusive (&lock);
    }
  }

  finished = (failed == 0);

  SK_LOGi0 ( L"Proxy winhttp.dll detected; redirected %d WinINet import(s) to %ws (%d failed)",
               patched, wszSystemWinHTTP, failed );

  return
    (failed == 0);
}

HINTERNET
SK_COMPAT_InternetOpen (const wchar_t* wszAgent)
{
  const bool fixed =
    SK_COMPAT_FixWinINetImports ();

  const HINTERNET hInetRoot =
    InternetOpenW (wszAgent, INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0x00);

  if (hInetRoot == nullptr)
  {
    const DWORD dwLastError =
      GetLastError ();

    SK_LOGi0 ( L"InternetOpen (\"%ws\") failed, error=%lu (WinHTTP imports %ws)",
                 wszAgent, dwLastError, fixed ? L"OK" : L"not OK" );

    SetLastError (dwLastError);
  }

  return hInetRoot;
}

#include <imgui/font_awesome.h>

void
SK_COMPAT_WarnIfIncompatibleWinHTTP (void)
{
  if (SK_COMPAT_IsIncompatibleWinHTTP ())
  {
    if (SK_GetModuleHandleW (SK_RunLHIfBitness (64, L"galaxy64.dll",
                                                    L"galaxy.dll")))
    {
      SK_RunOnce (
        SK_ImGui_CreateNotification (
          "WinHTTP.Conflict", SK_ImGui_Toast::Warning,
            "A mod is using winhttp.dll, which prevents GOG Galaxy "
            "(and parts of Special K) from working!\r\n"
            "\r\n"
            "\t " ICON_FA_INFO_CIRCLE
               "  Use an alternate injection DLL, or GOG achievements"
                " will not work.\r\n",
            "Incompatible Injection DLL",
              30000, SK_ImGui_Toast::ShowCaption |
                     SK_ImGui_Toast::ShowTitle   |
                     SK_ImGui_Toast::ShowOnce    |
                     SK_ImGui_Toast::UseDuration );
      );
    }
  }
}