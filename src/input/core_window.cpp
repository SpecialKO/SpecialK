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
#include <SpecialK/input/core_window.h>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"CoreWindow"

// Conflicts with a method in Windows.UI.Xaml
#ifdef  GetCurrentTime
#undef  GetCurrentTime
#endif

#include <wrl.h>
#include <CoreWindow.h>
#include <windows.ui.core.h>
#include <windows.ui.xaml.h>
#include <windows.ui.xaml.controls.h>
#include <windows.ui.xaml.controls.primitives.h>
#include <windows.applicationmodel.core.h>

namespace WRL   = Microsoft::WRL;
namespace WF    = ABI::Windows::Foundation;
namespace WUC   = ABI::Windows::UI::Core;
namespace WUI   = ABI::Windows::UI::Input;
namespace WUX   = ABI::Windows::UI::Xaml;
namespace WUXC  = ABI::Windows::UI::Xaml::Controls;
namespace WUXI  = ABI::Windows::UI::Xaml::Input;
namespace WUXM  = ABI::Windows::UI::Xaml::Media;
namespace WAC   = ABI::Windows::ApplicationModel::Core;

extern volatile DWORD SK_ImGui_LastKeyboardProcMessageTime;

static struct {
  std::atomic <HWND> hWnd    = nullptr;
  std::atomic_bool   ready   = false;
  std::atomic_bool   down [256] = { };

  // Key state is polled once per-frame, so a key that is pressed and released
  //   in-between two frames has to stay down until it has been seen.
  std::atomic <ULONG64> down_frame   [256] = { };
  std::atomic_bool      release_late [256] = { };
  std::atomic_bool      any_late           = false;

  // Written by the init thread before ready is set, then never released;
  //   ICoreDispatcher is agile, the other interfaces are not.
  WUC::ICoreDispatcher* dispatcher = nullptr;

  // * Only to be accessed on the CoreWindow's thread
  WRL::ComPtr <WUC::ICoreWindow> window;

  // A transparent popup covering the entire game while Special K wants mouse
  //   input. XAML consumes pointer events before CoreWindow handlers see them,
  //     so this is both how we get mouse input and how the game does not.
  //
  //  * Only to be accessed on the CoreWindow's thread
  struct {
    WRL::ComPtr <WUXC::Primitives::IPopup> popup;
    WRL::ComPtr <WUX::IFrameworkElement>   surface;
    bool                                   unsupported = false;
  } mouse;

  std::atomic_bool mouse_shield = false;
} sk_core_window;

static bool
SK_CoreWindow_IsAppContainer (void) noexcept
{
  static const bool
    bAppContainer = []
    {
      SK_AutoHandle hToken (INVALID_HANDLE_VALUE);
      DWORD         dwIsAppContainer = 0,
                    dwLen            = 0;

      return
        OpenProcessToken    (GetCurrentProcess (), TOKEN_QUERY, &hToken.m_h) &&
        GetTokenInformation (hToken.m_h, TokenIsAppContainer, &dwIsAppContainer,
                                               sizeof (DWORD), &dwLen)       &&
                                                               dwIsAppContainer != 0;
    } ();

  return bAppContainer;
}

template <typename _Tp>
static HRESULT
SK_CoreWindow_GetFactory (const wchar_t* wszClass, _Tp** ppFactory)
{
  HSTRING_HEADER header = { };
  HSTRING        hClass = nullptr;

  HRESULT hr =
    SK_WindowsCreateStringReference (
      wszClass, static_cast <UINT32> (wcslen (wszClass)), &header, &hClass );

  return
    FAILED (hr) ? hr :
      SK_RoGetActivationFactory (hClass, __uuidof (_Tp), (void **)ppFactory);
}

template <typename _Tp>
static HRESULT
SK_CoreWindow_Activate (const wchar_t* wszClass, _Tp** ppInstance)
{
  WRL::ComPtr <IActivationFactory> pFactory;
  WRL::ComPtr <IInspectable>       pInstance;

  HRESULT hr =
    SK_CoreWindow_GetFactory (wszClass, pFactory.GetAddressOf ());

  if (SUCCEEDED (hr)) hr = pFactory->ActivateInstance (&pInstance);
  if (SUCCEEDED (hr)) hr = pInstance.CopyTo           (ppInstance);

  return hr;
}

template <typename _Fn>
static HRESULT
SK_CoreWindow_RunOnWindowThread (_Fn&& fn)
{
  auto pHandler =
    WRL::Callback <
      WRL::Implements < WRL::RuntimeClassFlags <WRL::ClassicCom>,
                          WUC::IDispatchedHandler, WRL::FtmBase > > (
      [fn](void) -> HRESULT { fn (); return S_OK; }
    );

  if (pHandler == nullptr)
    return E_OUTOFMEMORY;

  WRL::ComPtr <WF::IAsyncAction> pAction;

  return
    sk_core_window.dispatcher->RunAsync (
      WUC::CoreDispatcherPriority_Normal, pHandler.Get (), &pAction );
}

static void
SK_CoreWindow_SetKey (int vKey, bool bDown)
{
  vKey &= 0xFF;

  const bool bWasDown =
    sk_core_window.down [vKey].exchange (bDown);

  // ImGui's mouse buttons are polled, only the keyboard is event-based
  if (vKey != VK_CANCEL && vKey < VK_BACK)
    return;

  if (SK_GImDefaultContext ())
  {
    ImGui::GetIO ().KeysDown [vKey] =
      bDown && SK_IsGameWindowActive ();
  }

  if (bDown != bWasDown)
  {
    if (bDown) SK_Console::getInstance ()->KeyDown ((BYTE)vKey, MAXDWORD);
    else       SK_Console::getInstance ()->KeyUp   ((BYTE)vKey, MAXDWORD);
  }
}

static void
SK_CoreWindow_KeyEvent (int vKey, bool bDown)
{
  vKey &= 0xFF;

  const ULONG64 ullFrame =
    SK_GetFramesDrawn ();

  if (bDown)
  {
    sk_core_window.release_late [vKey] = false;

    // Ignore key repeat
    if (! sk_core_window.down   [vKey])
      sk_core_window.down_frame [vKey] = ullFrame;
  }

  else if (sk_core_window.down [vKey] && ullFrame < sk_core_window.down_frame [vKey] + 2)
  {
    sk_core_window.release_late [vKey] = true;
    sk_core_window.any_late            = true;
    return;
  }

  SK_CoreWindow_SetKey (vKey, bDown);
}

// Pointer events arrive later than key events, so a modifier key that was held
//   during a mouse click may have been released already.
static void
SK_CoreWindow_HoldModifier (int vKey)
{
  if (sk_core_window.down [vKey] && (! sk_core_window.release_late [vKey]))
    return;

  sk_core_window.down_frame   [vKey] = SK_GetFramesDrawn ();
  sk_core_window.release_late [vKey] = true;
  sk_core_window.any_late            = true;

  SK_CoreWindow_SetKey (vKey, true);
}

static void
SK_CoreWindow_ReleaseLateKeys (void)
{
  if (! sk_core_window.any_late.exchange (false))
    return;

  const ULONG64 ullFrame =
    SK_GetFramesDrawn ();

  for (int i = 0; i < 256; ++i)
  {
    if (! sk_core_window.release_late [i])
      continue;

    if (ullFrame < sk_core_window.down_frame [i] + 2)
      sk_core_window.any_late = true;

    else if (sk_core_window.release_late [i].exchange (false))
      SK_CoreWindow_SetKey (i, false);
  }
}

static void
SK_CoreWindow_ReleaseMouseButtons (void)
{
  for ( auto vKey : { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 } )
  {
    sk_core_window.release_late [vKey] = false;
    sk_core_window.down         [vKey] = false;
  }
}

// Key presses that are hidden from the game never produce CharacterReceived
//   events, so text input in Special K's UI has to be translated from them.
static void
SK_CoreWindow_TranslateKey (int vKey, UINT uiScanCode)
{
  if (! (SK_GImDefaultContext () && SK_ImGui_Active ()))
    return;

  BYTE keys [256] = { };

  for (int i = 0; i < 256; ++i)
    keys [i] = sk_core_window.down [i] ? 0x80 : 0x00;

  WUC::CoreVirtualKeyStates caps_state = WUC::CoreVirtualKeyStates_None;

  if ( sk_core_window.window != nullptr &&
       SUCCEEDED (sk_core_window.window->GetKeyState (ABI::Windows::System::VirtualKey_CapitalLock, &caps_state)) )
  {
    if ((caps_state & WUC::CoreVirtualKeyStates_Locked) != 0)
      keys [VK_CAPITAL] |= 0x01;
  }

  wchar_t wszChars [8] = { };

  const int num_chars =
    ToUnicodeEx (vKey, uiScanCode, keys, wszChars, 8, 0x0, GetKeyboardLayout (0));

  // Negative for dead keys, which are combined with the next key
  for (int i = 0; i < num_chars; ++i)
    ImGui::GetIO ().AddInputCharacterUTF16 (wszChars [i]);
}

static HRESULT
SK_CoreWindow_OnAcceleratorKey (WUC::ICoreDispatcher*, WUC::IAcceleratorKeyEventArgs* pArgs)
{
  WUC::CoreAcceleratorKeyEventType type   = { };
  WUC::CorePhysicalKeyStatus       status = { };
  ABI::Windows::System::VirtualKey key    = { };

  if ( FAILED (pArgs->get_EventType  (&type))   ||
       FAILED (pArgs->get_VirtualKey (&key))    ||
       FAILED (pArgs->get_KeyStatus  (&status)) )
  {
    return S_OK;
  }

  bool bDown = false;

  switch (type)
  {
    case WUC::CoreAcceleratorKeyEventType_KeyDown:
    case WUC::CoreAcceleratorKeyEventType_SystemKeyDown:
      bDown = true;
      break;

    case WUC::CoreAcceleratorKeyEventType_KeyUp:
    case WUC::CoreAcceleratorKeyEventType_SystemKeyUp:
      break;

    default:
      return S_OK;
  }

  // This is a working message pump, no need for backup input polling
  WriteULongRelease (&SK_ImGui_LastKeyboardProcMessageTime, SK::ControlPanel::current_time);

  const int vKey =
    static_cast <int> (key);

  SK_CoreWindow_KeyEvent (vKey, bDown);

  // Modifier keys are reported without left / right distinction
  switch (vKey)
  {
    case VK_CONTROL:
      SK_CoreWindow_KeyEvent (status.IsExtendedKey ? VK_RCONTROL : VK_LCONTROL, bDown);
      break;
    case VK_MENU:
      SK_CoreWindow_KeyEvent (status.IsExtendedKey ? VK_RMENU    : VK_LMENU,    bDown);
      break;
    case VK_SHIFT:
      SK_CoreWindow_KeyEvent (status.ScanCode == 0x36 ? VK_RSHIFT : VK_LSHIFT,  bDown);
      break;
  }

  // Always let the game see key release, or it may end up with stuck keys
  if (bDown && SK_ImGui_WantKeyboardCapture ())
  {
    WRL::ComPtr <WUC::ICoreWindowEventArgs>              pEventArgs;
    if ( SUCCEEDED (pArgs->QueryInterface (IID_PPV_ARGS (&pEventArgs))) &&
         SUCCEEDED (pEventArgs->put_Handled             (TRUE)) )
    {
      SK_CoreWindow_TranslateKey (vKey, status.ScanCode);
    }
  }

  return S_OK;
}

static HRESULT
SK_CoreWindow_OnCharacter (WUC::ICoreWindow*, WUC::ICharacterReceivedEventArgs* pArgs)
{
  UINT32 uiChar = 0;

  if (SUCCEEDED (pArgs->get_KeyCode (&uiChar)) && uiChar > 0 && uiChar < 0x10000)
  {
    if (SK_GImDefaultContext () && SK_ImGui_Active ())
      ImGui::GetIO ().AddInputCharacter (uiChar);
  }

  return S_OK;
}

static HRESULT
SK_CoreWindow_OnActivated (WUC::ICoreWindow*, WUC::IWindowActivatedEventArgs* pArgs)
{
  WUC::CoreWindowActivationState                  state = { };
  if (FAILED (pArgs->get_WindowActivationState (&state)))
    return S_OK;

  const bool bActive =
    ( state != WUC::CoreWindowActivationState_Deactivated );

  // We are not told about keys released while a different window is active
  if (! bActive)
  {
    for (int i = 0; i < 256; ++i)
    {
      sk_core_window.release_late [i] = false;

      if (sk_core_window.down [i])
        SK_CoreWindow_SetKey (i, false);
    }
  }

  ActivateWindow (sk_core_window.hWnd, bActive);

  return S_OK;
}

static HRESULT
SK_CoreWindow_OnPointer (IInspectable* pSender, WUXI::IPointerRoutedEventArgs* pArgs)
{
  pArgs->put_Handled (TRUE);

  WRL::ComPtr <WUI::IPointerPoint>           pPoint;
  WRL::ComPtr <WUI::IPointerPointProperties> pProps;

  if ( FAILED (pArgs->GetCurrentPoint (nullptr, &pPoint)) ||
       FAILED (pPoint->get_Properties (&pProps)) )
  {
    return S_OK;
  }

  boolean bLeft = FALSE, bRight = FALSE, bMiddle = FALSE,
          bX1   = FALSE, bX2    = FALSE;

  pProps->get_IsLeftButtonPressed   (&bLeft);
  pProps->get_IsRightButtonPressed  (&bRight);
  pProps->get_IsMiddleButtonPressed (&bMiddle);
  pProps->get_IsXButton1Pressed     (&bX1);
  pProps->get_IsXButton2Pressed     (&bX2);

  SK_CoreWindow_KeyEvent (VK_LBUTTON,  bLeft   != FALSE);
  SK_CoreWindow_KeyEvent (VK_RBUTTON,  bRight  != FALSE);
  SK_CoreWindow_KeyEvent (VK_MBUTTON,  bMiddle != FALSE);
  SK_CoreWindow_KeyEvent (VK_XBUTTON1, bX1     != FALSE);
  SK_CoreWindow_KeyEvent (VK_XBUTTON2, bX2     != FALSE);

  if (bLeft || bRight || bMiddle || bX1 || bX2)
  {
    ABI::Windows::System::VirtualKeyModifiers modifiers =
    ABI::Windows::System::VirtualKeyModifiers_None;

    if (SUCCEEDED (pArgs->get_KeyModifiers (&modifiers)))
    {
      if ((modifiers & ABI::Windows::System::VirtualKeyModifiers_Control) != 0) SK_CoreWindow_HoldModifier (VK_CONTROL);
      if ((modifiers & ABI::Windows::System::VirtualKeyModifiers_Shift)   != 0) SK_CoreWindow_HoldModifier (VK_SHIFT);
      if ((modifiers & ABI::Windows::System::VirtualKeyModifiers_Menu)    != 0) SK_CoreWindow_HoldModifier (VK_MENU);
    }
  }

  // Keep receiving input if the cursor is dragged outside of the window
  if (bLeft || bRight || bMiddle)
  {
    WRL::ComPtr <WUX::IUIElement> pElement;
    WRL::ComPtr <WUXI::IPointer>  pPointer;

    if ( SUCCEEDED (pSender->QueryInterface (IID_PPV_ARGS (&pElement))) &&
         SUCCEEDED (pArgs->get_Pointer                    (&pPointer)) )
    {
      boolean                                     bCaptured = FALSE;
      pElement->CapturePointer (pPointer.Get (), &bCaptured);
    }
  }

  return S_OK;
}

static HRESULT
SK_CoreWindow_OnPointerWheel (IInspectable*, WUXI::IPointerRoutedEventArgs* pArgs)
{
  pArgs->put_Handled (TRUE);

  WRL::ComPtr <WUI::IPointerPoint>           pPoint;
  WRL::ComPtr <WUI::IPointerPointProperties> pProps;

  INT32   iDelta      = 0;
  boolean bHorizontal = FALSE;

  if ( SUCCEEDED (pArgs->GetCurrentPoint       (nullptr, &pPoint)) &&
       SUCCEEDED (pPoint->get_Properties                (&pProps)) &&
       SUCCEEDED (pProps->get_MouseWheelDelta           (&iDelta)) &&
       SUCCEEDED (pProps->get_IsHorizontalMouseWheel    (&bHorizontal)) &&
                  SK_GImDefaultContext () )
  {
    auto& io =
      ImGui::GetIO ();

    (bHorizontal ? io.MouseWheelH : io.MouseWheel) +=
      static_cast <float> (iDelta) / static_cast <float> (WHEEL_DELTA);
  }

  return S_OK;
}

static HRESULT
SK_CoreWindow_OnPointerLost (IInspectable*, WUXI::IPointerRoutedEventArgs*)
{
  // Also happens after every normal button release
  for ( auto vKey : { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 } )
    SK_CoreWindow_KeyEvent (vKey, false);

  return S_OK;
}

static HRESULT
SK_CoreWindow_CreateMouseShield (void)
{
  WRL::ComPtr <WUXC::IBorder>          pBorder;
  WRL::ComPtr <WUXM::ISolidColorBrush> pSolidBrush;
  WRL::ComPtr <WUXM::IBrush>           pBrush;
  WRL::ComPtr <WUX::IUIElement>        pElement;
  WRL::ComPtr <WUX::IFrameworkElement> pSurface;
  WRL::ComPtr <WUXC::Primitives::IPopup>
                                       pPopup;
  EventRegistrationToken token = { };

  using Pointer_pfn = WUXI::IPointerEventHandler;

  HRESULT
      hr = SK_CoreWindow_Activate (RuntimeClass_Windows_UI_Xaml_Controls_Border,           pBorder.    GetAddressOf ());
  if (SUCCEEDED (hr))
      hr = SK_CoreWindow_Activate (RuntimeClass_Windows_UI_Xaml_Media_SolidColorBrush,     pSolidBrush.GetAddressOf ());
  if (SUCCEEDED (hr))
      hr = SK_CoreWindow_Activate (RuntimeClass_Windows_UI_Xaml_Controls_Primitives_Popup, pPopup.     GetAddressOf ());

  // Must have a background, even if it is fully transparent, to be hit-testable
  if (SUCCEEDED (hr)) hr = pSolidBrush->put_Color      ({ 0, 0, 0, 0 });
  if (SUCCEEDED (hr)) hr = pSolidBrush.As              (&pBrush);
  if (SUCCEEDED (hr)) hr = pBorder->put_Background     (pBrush.Get ());
  if (SUCCEEDED (hr)) hr = pBorder.As                  (&pElement);
  if (SUCCEEDED (hr)) hr = pBorder.As                  (&pSurface);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerMoved        (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointer).     Get (), &token);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerPressed      (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointer).     Get (), &token);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerReleased     (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointer).     Get (), &token);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerWheelChanged (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointerWheel).Get (), &token);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerCanceled     (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointerLost). Get (), &token);
  if (SUCCEEDED (hr)) hr = pElement->add_PointerCaptureLost  (WRL::Callback <Pointer_pfn> (SK_CoreWindow_OnPointerLost). Get (), &token);
  if (SUCCEEDED (hr)) hr = pPopup->put_Child           (pElement.Get ());

  if (SUCCEEDED (hr))
  {
    sk_core_window.mouse.popup   = pPopup;
    sk_core_window.mouse.surface = pSurface;
  }

  return hr;
}

static void
SK_CoreWindow_ShowMouseShield (bool bShow)
{
  auto& mouse =
    sk_core_window.mouse;

  if (mouse.unsupported)
    return;

  HRESULT hr = S_OK;

  if (bShow)
  {
    WRL::ComPtr <WUX::IWindowStatics> pWindowStatics;
    WRL::ComPtr <WUX::IWindow>        pWindow;
    WF::Rect                          bounds = { };

    hr = SK_CoreWindow_GetFactory (RuntimeClass_Windows_UI_Xaml_Window, pWindowStatics.GetAddressOf ());

    if (SUCCEEDED (hr)) hr = pWindowStatics->get_Current (&pWindow);
    if (SUCCEEDED (hr)) hr = pWindow != nullptr ? pWindow->get_Bounds (&bounds) : E_NOINTERFACE;
    if (SUCCEEDED (hr) && mouse.popup == nullptr)
                        hr = SK_CoreWindow_CreateMouseShield ();
    if (SUCCEEDED (hr)) hr = mouse.surface->put_Width    (bounds.Width);
    if (SUCCEEDED (hr)) hr = mouse.surface->put_Height   (bounds.Height);
  }

  if (SUCCEEDED (hr) && mouse.popup != nullptr)
    hr = mouse.popup->put_IsOpen (bShow);

  if (! bShow)
    SK_CoreWindow_ReleaseMouseButtons ();

  if (FAILED (hr))
  {
    // Most likely the game does not use XAML
    mouse.unsupported = true;

    SK_LOGi0 (L"Mouse input is unavailable in this UWP game (hr=%08x)", hr);
  }
}

static HRESULT
SK_CoreWindow_Attach (void)
{
  WRL::ComPtr <WUC::ICoreWindowStatic>   pStatics;
  WRL::ComPtr <WUC::ICoreWindow>         pWindow;
  WRL::ComPtr <WUC::ICoreAcceleratorKeys>
                                         pKeys;
  WRL::ComPtr <ICoreWindowInterop>       pInterop;
  HWND                                   hWnd  = nullptr;
  EventRegistrationToken                 token = { };

  // Must be retrieved on this thread; an ICoreWindow from any other thread
  //   only produces RPC_E_WRONG_THREAD
  HRESULT             hr = SK_CoreWindow_GetFactory (RuntimeClass_Windows_UI_Core_CoreWindow, pStatics.GetAddressOf ());
  if (SUCCEEDED (hr)) hr = pStatics->GetForCurrentThread (&pWindow);
  if (SUCCEEDED (hr)) hr = pWindow != nullptr ? pWindow.As (&pInterop) : E_NOINTERFACE;
  if (SUCCEEDED (hr)) hr = pInterop->get_WindowHandle    (&hWnd);
  if (SUCCEEDED (hr)) hr = sk_core_window.dispatcher->QueryInterface (IID_PPV_ARGS (&pKeys));

  if (FAILED (hr))
    return hr;

  sk_core_window.hWnd   = hWnd;
  sk_core_window.window = pWindow;

  // Composition SwapChains have no HWND, so nothing has done this yet
  if (game_window.hWnd == nullptr || (! IsWindow (game_window.hWnd)))
    SK_InstallWindowHook (hWnd);

                      hr = pKeys->add_AcceleratorKeyActivated (
    WRL::Callback <WF::ITypedEventHandler <WUC::CoreDispatcher*, WUC::AcceleratorKeyEventArgs*>> (
      SK_CoreWindow_OnAcceleratorKey).Get (), &token );
  if (SUCCEEDED (hr)) hr = pWindow->add_CharacterReceived (
    WRL::Callback <WF::ITypedEventHandler <WUC::CoreWindow*, WUC::CharacterReceivedEventArgs*>> (
      SK_CoreWindow_OnCharacter).Get (), &token );
  if (SUCCEEDED (hr)) hr = pWindow->add_Activated (
    WRL::Callback <WF::ITypedEventHandler <WUC::CoreWindow*, WUC::WindowActivatedEventArgs*>> (
      SK_CoreWindow_OnActivated).Get (), &token );

  if (SUCCEEDED (hr))
  {
    sk_core_window.ready = true;

    // The game was probably activated before we began listening
    ActivateWindow (hWnd, SK_GetForegroundWindow () == hWnd);

    SK_LOGi0 (L"Using CoreWindow (%p) events for keyboard and mouse input", hWnd);
  }

  return hr;
}

static DWORD
WINAPI
SK_CoreWindow_InitThread (LPVOID)
{
  // Event handlers in this DLL are never unregistered
  HMODULE                                           hModPinned = nullptr;
  GetModuleHandleExW (
    GET_MODULE_HANDLE_EX_FLAG_PIN |
    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
      (LPCWSTR)&SK_CoreWindow_InitThread, &hModPinned);

  SK_AutoCOMInit _(COINIT_MULTITHREADED);

  WRL::ComPtr <WAC::ICoreImmersiveApplication> pApp;

  HRESULT hr =
    SK_CoreWindow_GetFactory (RuntimeClass_Windows_ApplicationModel_Core_CoreApplication, pApp.GetAddressOf ());

  // The view exists before its window does
  for (int tries = 0; SUCCEEDED (hr) && tries < 240; ++tries)
  {
    WRL::ComPtr <WAC::ICoreApplicationView> pView;
    WRL::ComPtr <WUC::ICoreWindow>          pWindow;

    if ( SUCCEEDED (pApp->get_MainView    (&pView))   && pView   != nullptr &&
         SUCCEEDED (pView->get_CoreWindow (&pWindow)) && pWindow != nullptr )
    {
      hr = pWindow->get_Dispatcher (&sk_core_window.dispatcher);
      break;
    }

    SK_Sleep (250UL);
  }

  if (SUCCEEDED (hr) && sk_core_window.dispatcher != nullptr)
  {
    hr = SK_CoreWindow_RunOnWindowThread ([]
    {
      HRESULT hrAttach =
        SK_CoreWindow_Attach ();

      if (FAILED (hrAttach))
        SK_LOGi0 (L"Unable to attach to the game's CoreWindow (hr=%08x)", hrAttach);
    });
  }

  if (FAILED (hr) || sk_core_window.dispatcher == nullptr)
    SK_LOGi0 (L"Unable to find the game's CoreWindow (hr=%08x)", hr);

  SK_Thread_CloseSelf ();

  return 0;
}

void
SK_CoreWindow_Update (void)
{
  if (! SK_CoreWindow_IsAppContainer ())
    return;

  SK_RunOnce (
    SK_Thread_CreateEx (SK_CoreWindow_InitThread, L"[SK] CoreWindow Init Thread", nullptr)
  );

  if (! sk_core_window.ready)
    return;

  SK_CoreWindow_ReleaseLateKeys ();

  // Do not give the mouse back to the game in the middle of dragging something
  const bool bDragging =
    sk_core_window.down [VK_LBUTTON] ||
    sk_core_window.down [VK_RBUTTON] ||
    sk_core_window.down [VK_MBUTTON];

  const bool bWantShield =
    SK_IsGameWindowActive () && (SK_ImGui_WantMouseCapture () || bDragging);

  if (sk_core_window.mouse_shield.exchange (bWantShield) != bWantShield)
  {
    SK_CoreWindow_RunOnWindowThread ([]
    {
      // Several changes may be queued, only the most recent matters
      SK_CoreWindow_ShowMouseShield (sk_core_window.mouse_shield);
    });
  }
}

bool
SK_CoreWindow_IsInputSource (void) noexcept
{
  return sk_core_window.ready;
}

SHORT
SK_CoreWindow_GetKeyState (int vKey) noexcept
{
  return
    sk_core_window.down [vKey & 0xFF] ? static_cast <SHORT> (0x8000) : 0;
}

HWND
SK_CoreWindow_ResolveForeground (HWND hWndForeground) noexcept
{
  const HWND hWndCore =
    sk_core_window.hWnd;

  if ( hWndCore != nullptr && hWndForeground != nullptr &&
       hWndCore != hWndForeground                       &&
       hWndForeground == GetAncestor (hWndCore, GA_ROOT) )
  {
    return hWndCore;
  }

  return hWndForeground;
}

HWND
SK_CoreWindow_GetAncestor (HWND hWnd, UINT gaFlags) noexcept
{
  const HWND hWndAncestor =
    GetAncestor (hWnd, gaFlags);

  if (hWndAncestor == nullptr || hWndAncestor == hWnd || (! SK_CoreWindow_IsAppContainer ()))
    return hWndAncestor;

  DWORD                                   dwPidWindow   = 0,
                                          dwPidAncestor = 0;
  SK_GetWindowThreadProcessId (hWnd,         &dwPidWindow);
  SK_GetWindowThreadProcessId (hWndAncestor, &dwPidAncestor);

  // The ancestor is ApplicationFrameHost's window; hooking its window procedure
  //   or treating it as the game's window will crash the game.
  if (dwPidWindow == GetCurrentProcessId () && dwPidAncestor != dwPidWindow)
    return gaFlags == GA_PARENT ? nullptr : hWnd;

  return hWndAncestor;
}
