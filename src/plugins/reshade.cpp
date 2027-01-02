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
#include <SpecialK/plugin/reshade.h>
#include <SpecialK/nvapi.h>
#include <SpecialK/render/dxgi/dxgi_swapchain.h>

BOOL SK_Framerate_ValidateSwapChain (IUnknown *pSwapChain_);

HMODULE
__stdcall
SK_ReShade_GetDLL (void) noexcept
{
  static HMODULE hModReShade =
    sk::narrow_cast <HMODULE> (nullptr);

  static bool tried_once = false;

  if (! tried_once)
  {
    tried_once = true;

    for (int i = 0; i < SK_MAX_IMPORTS; i++)
    {
      auto& import =
        imports->imports [i];

      if (import.hLibrary != nullptr)
      {
        if (StrStrIW (import.filename->get_value_ref ().c_str (), L"ReShade"))
        {
          typedef HMODULE (__stdcall *SK_SHIM_GetReShade_pfn)(void);

          SK_SHIM_GetReShade_pfn SK_SHIM_GetReShade =
            (SK_SHIM_GetReShade_pfn)SK_GetProcAddress (import.hLibrary, "SK_SHIM_GetReShade");

          if (SK_SHIM_GetReShade != nullptr)
          {
            HMODULE hModReal =
              SK_SHIM_GetReShade ();

            if (hModReal)
            {
              hModReShade =
                hModReal;

              break;
            }
          }

          hModReShade =
            import.hLibrary;

          break;
        }
      }
    }
  }

  return
    hModReShade;
};

bool
SK_ReShade_IsLocalDXGIPresent (void)
{
  const wchar_t *wszDLL = L"dxgi.dll";

  wchar_t          wszReShadePath [MAX_PATH] = {};
  SK_PathCombineW (wszReShadePath, SK_GetHostPath (), wszDLL);

  if (PathFileExistsW (wszReShadePath))
  {
    if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
          GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
    {
      config.render.dxgi.use_factory_cache = false;
      __SK_DisableQuickHook                = TRUE;

      return true;
    }
  }

  return false;
}

bool
SK_ReShade_IsLocalDLLPresent (void)
{
  SK_PROFILE_FIRST_CALL

  const wchar_t *wszDLL =
    SK_RunLHIfBitness (64, L"ReShade64.dll",
                           L"ReShade32.dll");

  wchar_t          wszReShadePath [MAX_PATH] = {};
  SK_PathCombineW (wszReShadePath, SK_GetHostPath (), wszDLL);

  bool bLocalRaw =
    PathFileExistsW (wszReShadePath);

  if (! bLocalRaw)
  {
    SK_PathCombineW     (wszReShadePath, SK_GetHostPath (), L"dxgi.dll");
    if (PathFileExistsW (wszReShadePath))
    {
      if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
            GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
      {
        __SK_DisableQuickHook                = TRUE;
        config.render.dxgi.use_factory_cache = false;

        return true;
      }
    }

    SK_PathCombineW     (wszReShadePath, SK_GetHostPath (), L"d3d11.dll");
    if (PathFileExistsW (wszReShadePath))
    {
      if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
            GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
      {
        __SK_DisableQuickHook                = TRUE;
        config.render.dxgi.use_factory_cache = false;

        return true;
      }
    }

    SK_PathCombineW     (wszReShadePath, SK_GetHostPath (), L"d3d12.dll");
    if (PathFileExistsW (wszReShadePath))
    {
      if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
            GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
      {
        __SK_DisableQuickHook                = TRUE;
        config.render.dxgi.use_factory_cache = false;

        return true;
      }
    }

    SK_PathCombineW     (wszReShadePath, SK_GetHostPath (), L"d3d9.dll");
    if (PathFileExistsW (wszReShadePath))
    {
      if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
            GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
      {
        __SK_DisableQuickHook                = TRUE;
        config.render.dxgi.use_factory_cache = false;

        return true;
      }
    }

    SK_PathCombineW     (wszReShadePath, SK_GetHostPath (), L"OpenGL32.dll");
    if (PathFileExistsW (wszReShadePath))
    {
      if ( StrStrIW (SK_GetDLLVersionStr (wszReShadePath).c_str (),   L"ReShade") &&
            GetProcAddress (LoadLibraryW (wszReShadePath), "ReShadeRegisterAddon") )
      {
        __SK_DisableQuickHook                = TRUE;
        config.render.dxgi.use_factory_cache = false;

        return true;
      }
    }
  }

  else
  {
    config.render.dxgi.use_factory_cache = false;
  }

  return bLocalRaw;
}

HMODULE
SK_ReShade_LoadDLL (const wchar_t *wszDllFile, const wchar_t *wszMode);

void
SK_ReShade_LoadIfPresent (void)
{
  if (ReadAcquire (&__SK_DLL_Ending))
    return;

  SK_PROFILE_FIRST_CALL

  const wchar_t *wszDLL =
    SK_RunLHIfBitness (64, L"ReShade64.dll",
                           L"ReShade32.dll");

  wchar_t          wszReShadePath [MAX_PATH] = {};
  SK_PathCombineW (wszReShadePath, SK_GetHostPath (), wszDLL);

  wchar_t          wszReShadeINI [MAX_PATH] = {};
  SK_PathCombineW (wszReShadeINI, SK_GetHostPath (), L"ReShade.ini");

  if (PathFileExistsW (wszReShadePath))
  {
    // If no INI exists already, then behave like a global install.
    if (! PathFileExistsW (wszReShadeINI))
       SK_ReShade_LoadDLL (wszReShadePath, L"Normal");
    else
       SK_LoadLibraryW    (wszReShadePath);
  }

  SK_ReShadeAddOn_Init ();
}

#undef IMGUI_VERSION_NUM

#include <reshade/reshade.hpp>
#include <reshade/reshade_api.hpp>

#include <concurrent_unordered_map.h>

Concurrency::concurrent_unordered_map <HWND, reshade::api::effect_runtime *> ReShadeRuntimes;

void
__cdecl
SK_ReShadeAddOn_InitRuntime (reshade::api::effect_runtime *runtime)
{
  if (ReadAcquire (&__SK_DLL_Ending) || runtime == nullptr)
    return;

  bool bSmoothMotion = SK_NvAPI_IsSmoothingMotion () ||
    SK_RunLHIfBitness (64, SK_IsModuleLoaded (L"NvPresent64.dll"),
                           SK_IsModuleLoaded (L"NvPresent.dll"));
  if (bSmoothMotion){
    SK_LOGs0 (L"ReShadeExt", L"NVIDIA Smooth Motion Detected, ReShade May Crash");
  }

  static SK_Thread_HybridSpinlock                   _init_lock;
  std::scoped_lock <SK_Thread_HybridSpinlock> lock (_init_lock);

  SK_LOGs0 (L"ReShadeExt", L"Runtime Initialized");

#if 0
  size_t search_path_len = 0;

  static char search_path_buf [   MAX_PATH * 16] = { };
  memset (    search_path_buf, 0, MAX_PATH * 16);

  reshade::get_config_value (runtime, "GENERAL", "EffectSearchPaths", nullptr,         &search_path_len);
  reshade::get_config_value (runtime, "GENERAL", "EffectSearchPaths", search_path_buf, &search_path_len);

  static std::filesystem::path install_path (SK_GetInstallPath ());
  static std::filesystem::path shader_path =
    install_path / LR"(Global\ReShade\Shaders\)";
  static std::filesystem::path texture_path =
    install_path / LR"(Global\ReShade\Textures\)";

  if (search_path_len == 0 || !StrStrIA (search_path_buf, (const char *)shader_path.u8string ().data ()))
  {
    ////// Default search path is ".\", we can ignore it
    if (search_path_len <= 3)
        search_path_len = 0;

    // There is a bug in ReShade's INI setter for std::filesystem::path lists, we cannot
    //   append entries to that list without breaking the INI file... so only do this when
    //     initializing ReShade's INI.
    if (search_path_len == 0 && PathFileExistsW (shader_path.c_str ()))
    {
      std::string search_path =
        SK_FormatString ( search_path_len == 0 ? R"(%ws**)"
                                               : R"(%ws**,%*hs)", shader_path.c_str (),
                                                                  search_path_len,
                                                                  search_path_buf );

      reshade::set_config_value (runtime, "GENERAL", "EffectSearchPaths", search_path.c_str ());
      SK_LOGs0 (L"ReShadeExt", L"Updated Global Effect Search Path: %hs", search_path.c_str ());

      changed = true;
    }
  }

  memset (search_path_buf, 0, MAX_PATH * 16);
          search_path_len = 0;

  reshade::get_config_value (runtime, "GENERAL", "TextureSearchPaths", nullptr,         &search_path_len);
  reshade::get_config_value (runtime, "GENERAL", "TextureSearchPaths", search_path_buf, &search_path_len);

  if (search_path_len == 0 || !StrStrIA (search_path_buf, (const char *)texture_path.u8string ().data ()))
  {
    //// Default search path is ".\", we can ignore it
    if (search_path_len <= 3)
        search_path_len = 0;

    // There is a bug in ReShade's INI setter for std::filesystem::path lists, we cannot
    //   append entries to that list without breaking the INI file... so only do this when
    //     initializing ReShade's INI.
    if (search_path_len == 0 && PathFileExistsW (texture_path.c_str ()))
    {
      std::string search_path =
        SK_FormatString ( search_path_len == 0 ? R"(%ws**)"
                                               : R"(%ws**,%*hs)", texture_path.c_str (),
                                                                  search_path_len,
                                                                  search_path_buf );

      reshade::set_config_value (runtime, "GENERAL", "TextureSearchPaths", search_path.c_str ());
      SK_LOGs0 (L"ReShadeExt", L"Updated Global Texture Search Path: %hs", search_path.c_str ());

      changed = true;
    }
  }
#endif

  ReShadeRuntimes [(HWND)runtime->get_hwnd ()] = runtime;

#if 0
  // ReShade doesn't properly handle changes to this without a full restart
  if (changed)
  {
    reshade::set_config_value (runtime, "OVERLAY", "TutorialProgress", "4");

    _flushall ();

    SK_ImGui_Warning (L"ReShade Effect Reload Required for AddOn Setup To Complete");
  }
#endif
}

struct dxgi_rtv_s {
  // Parent Information
  reshade::api::device*       device   = nullptr;

  // Resource and Fence
  reshade::api::resource_view rtv      = { 0 };
  reshade::api::resource_view rtv_srgb = { 0 };
  reshade::api::fence         fence    = { 0 };

  bool isFinished (void) const { return device->get_completed_fence_value (fence) == 1; }
  bool isValid    (void) const { return device       != nullptr &&
                                        rtv.handle   != 0       &&
                                        fence.handle != 0; }
  bool waitForGPU (void) const
  {
    while (device->get_completed_fence_value (fence) < 1)
    {
      SK_Sleep (0);
    }

    return true;
  }
};

Concurrency::concurrent_queue <dxgi_rtv_s> dxgi_rtvs;

reshade::api::effect_runtime*
SK_ReShadeAddOn_GetRuntimeForHWND (HWND hWnd) noexcept
{
  if (hWnd != 0)
  {
    if (     ReShadeRuntimes.count (hWnd))
      return ReShadeRuntimes       [hWnd];
  }

  return nullptr;
}

reshade::api::effect_runtime*
SK_ReShadeAddOn_GetRuntimeForSwapChain (IDXGISwapChain* pSwapChain) noexcept
{
  if (ReadAcquire (&__SK_DLL_Ending) || pSwapChain == nullptr)
    return nullptr;

  if (SK_GetCurrentRenderBackend ().swapchain == nullptr || !SK_Framerate_ValidateSwapChain (pSwapChain))
  {
    SK_LOGi0 (L"SK_ReShadeAddOn_GetRuntimeForSwapChain (...) skipped because passed pointer was invalid.");
    return nullptr;
  }

  SK_ComQIPtr <IDXGISwapChain1>
      pSwapChain1 (pSwapChain);
  if (pSwapChain1 != nullptr)
  {
    HWND                  hWnd = 0;
    pSwapChain1->GetHwnd (&hWnd);

    if (! hWnd)
      return nullptr;

    auto runtime =
      ReShadeRuntimes [hWnd];

    return runtime;
  }

  return nullptr;
}

// The last frame (SK_GetFramesDrawn) that ReShade's Present hook processed, per-window
Concurrency::concurrent_unordered_map <HWND, volatile ULONG64> ReShadeLastPresent;

bool
SK_ReShadeAddOn_HasPresentedThisFrame (IDXGISwapChain* pSwapChain) noexcept
{
  // SK is responsible for presenting hookless runtimes, and always does so after drawing effects.
  if (config.reshade.is_addon_hookless || pSwapChain == nullptr)
    return false;

  SK_ComQIPtr <IDXGISwapChain1>
      pSwapChain1 (pSwapChain);
  if (pSwapChain1 == nullptr)
    return false;

  HWND                  hWnd = 0;
  pSwapChain1->GetHwnd (&hWnd);

  const auto last_present =
    ReShadeLastPresent.find (hWnd);

  return
    last_present != ReShadeLastPresent.end () &&
      ReadULong64Acquire (&last_present->second) == SK_GetFramesDrawn ();
}

void
SK_ReShadeAddOn_CleanupRTVs (reshade::api::device *device, bool must_wait)
{
  if (ReadAcquire (&__SK_DLL_Ending) || device == nullptr)
    return;

  dxgi_rtv_s  dxgi_rtv;
  std::queue <dxgi_rtv_s> busy_rtvs;

  const auto api =
    device->get_api ();

  if (api != reshade::api::device_api::d3d12 &&
      api != reshade::api::device_api::d3d11 &&
      api != reshade::api::device_api::d3d10)
  {
    return;
  }

  if (must_wait)
  {
    _d3d12_rbk->drain_queue ();
  }
  
  while (! dxgi_rtvs.empty ())
  {
    while (! dxgi_rtvs.try_pop (dxgi_rtv))
      ;

    if (dxgi_rtv.isValid ())
    {
      if (dxgi_rtv.isFinished () || (must_wait && dxgi_rtv.waitForGPU ()))
      {
        device->destroy_fence         (dxgi_rtv.fence);
        device->destroy_resource_view (dxgi_rtv.rtv);
        device->destroy_resource_view (dxgi_rtv.rtv_srgb);

        dxgi_rtv.rtv.handle      = 0;
        dxgi_rtv.rtv_srgb.handle = 0;
        dxgi_rtv.fence.handle    = 0;
        dxgi_rtv.device          = nullptr;

        continue;
      }
    }

    if (dxgi_rtv.isValid ())
    {
      busy_rtvs.push (dxgi_rtv);
    }
  }

  while (! busy_rtvs.empty ())
  {
    dxgi_rtvs.push (busy_rtvs.front ());
                    busy_rtvs.pop   ();
  }
}

void
SK_ReShadeAddOn_CleanupRTVs (reshade::api::effect_runtime *runtime, bool must_wait)
{
  if (ReadAcquire (&__SK_DLL_Ending) || runtime == nullptr)
    return;

  const auto device =
    runtime->get_device ();

  if (device == nullptr)
    return;

  const auto api =
    device->get_api ();

  if (api != reshade::api::device_api::d3d12 &&
      api != reshade::api::device_api::d3d11 &&
      api != reshade::api::device_api::d3d10)
  {
    return;
  }

  SK_ReShadeAddOn_CleanupRTVs (device, must_wait);
}

void
__cdecl
SK_ReShadeAddOn_DestroyRuntime (reshade::api::effect_runtime *runtime)
{
  if (ReadAcquire (&__SK_DLL_Ending) || runtime == nullptr)
    return;

  SK_ReShadeAddOn_CleanupRTVs (runtime, true);

  _d3d12_rbk->drain_queue ();

  const auto hwnd =
    (HWND)runtime->get_hwnd ();

  if (hwnd != 0)
  {
    SK_LOGs0 (L"ReShadeExt", L"Runtime Destroyed");
    ReShadeRuntimes [(HWND)runtime->get_hwnd ()] = nullptr;
  }

  else
  {
    SK_LOGs0 (L"ReShadeExt", L"Runtime With No Window Destroyed?!");
  }
}

void
__cdecl
SK_ReShadeAddOn_DestroyDevice (reshade::api::device *device)
{
  if (ReadAcquire (&__SK_DLL_Ending) || device == nullptr)
    return;

  _d3d12_rbk->drain_queue ();

  const auto api =
    device->get_api ();

  switch (api)
  {
    case reshade::api::device_api::d3d10:
    case reshade::api::device_api::d3d11:
    case reshade::api::device_api::d3d12:
    {
      SK_ReShadeAddOn_CleanupRTVs (
        device, true
      );
    } break;

    default:
      // Ignore D3D9, OpenGL and Vulkan
      break;
  }
}

void
__cdecl
SK_ReShadeAddOn_DestroySwapChain (reshade::api::swapchain *swapchain)
{
  if (ReadAcquire (&__SK_DLL_Ending) || swapchain == nullptr)
    return;

  _d3d12_rbk->drain_queue ();

  SK_ReleaseAssert (swapchain->get_device () != nullptr);
  SK_ReleaseAssert (swapchain->get_native () !=       0);

  const auto api =
    swapchain->get_device ()->get_api ();

  switch (api)
  {
    case reshade::api::device_api::d3d10:
    case reshade::api::device_api::d3d11:
    case reshade::api::device_api::d3d12:
    {
      IDXGISwapChain *pSwapChain =
        reinterpret_cast <IDXGISwapChain *> (swapchain->get_native ());

      if (pSwapChain != nullptr)
      {
        SK_ReShadeAddOn_CleanupRTVs (
          SK_ReShadeAddOn_GetRuntimeForSwapChain (pSwapChain), true
        );
      }

    } break;

    default:
      // Ignore D3D9, OpenGL and Vulkan
      break;
  }
}


void
__cdecl
SK_ReShadeAddOn_DestroyCmdQueue (reshade::api::command_queue *queue)
{
  if (ReadAcquire (&__SK_DLL_Ending) || queue == nullptr)
    return;

  const auto device =
    queue->get_device ();

  if (device == nullptr)
    return;

  const auto api =
    device->get_api ();

  if (api != reshade::api::device_api::d3d12 &&
      api != reshade::api::device_api::d3d11 &&
      api != reshade::api::device_api::d3d10)
  {
    return;
  }

  dxgi_rtv_s              dxgi_rtv;
  std::queue <dxgi_rtv_s> busy_rtvs;
  
  while (! dxgi_rtvs.empty ())
  {
    while (! dxgi_rtvs.try_pop (dxgi_rtv))
      ;

    if (dxgi_rtv.isValid ())
    {
      if (dxgi_rtv.isFinished () || dxgi_rtv.waitForGPU ())
      {
        device->destroy_fence         (dxgi_rtv.fence);
        device->destroy_resource_view (dxgi_rtv.rtv);
        device->destroy_resource_view (dxgi_rtv.rtv_srgb);

        dxgi_rtv.rtv.handle      = 0;
        dxgi_rtv.rtv_srgb.handle = 0;
        dxgi_rtv.fence.handle    = 0;
        dxgi_rtv.device          = nullptr;

        continue;
      }
    }

    if (dxgi_rtv.isValid ())
    {
      busy_rtvs.push (dxgi_rtv);
    }
  }

  while (! busy_rtvs.empty ())
  {
    dxgi_rtvs.push (busy_rtvs.front ());
                    busy_rtvs.pop   ();
  }
}

static          bool ReShadeOverlayActive     = false; // Current overlay state
static volatile LONG ReShadeOverlayActivating = 0;     // Allow keyboard activation even if keyboard input is blocked

void
SK_ReShadeAddOn_ActivateOverlay (bool activate)
{
  std::ignore = activate;

  // Early-out if ReShade's not relevant to avoid acquiring and
  //   immediately releasing a reference on the SwapChain.
  if (ReShadeRuntimes.empty ())
    return;

#if 1
  const SK_RenderBackend &rb =
    SK_GetCurrentRenderBackend ();

  if (SK_Framerate_ValidateSwapChain (rb.swapchain))
  {
    SK_ComQIPtr <IDXGISwapChain1> pSwapChain1 (rb.swapchain);

    if (pSwapChain1.p != nullptr)
    {
      HWND                   hWnd = 0;
      pSwapChain1->GetHwnd (&hWnd);

      if (ReShadeRuntimes.count (hWnd))
      {
        InterlockedExchange (&ReShadeOverlayActivating, TRUE);

        //reshade::activate_overlay (ReShadeRuntimes [hWnd], activate, reshade::api::input_source::keyboard);
      }
    }
  }
#endif
}

void
SK_ReShadeAddOn_ToggleOverlay (void)
{
  SK_ReShadeAddOn_ActivateOverlay (!ReShadeOverlayActive);
}

void
__cdecl
SK_ReShadeAddOn_DisplayChange (reshade::api::effect_runtime *runtime, reshade::api::display* display)
{
  std::ignore = runtime;
  std::ignore = display;

#if 0
  auto width    = display != nullptr ? (display->get_desktop_coords ().right-display->get_desktop_coords ().left) : 0;
  auto height   = display != nullptr ? (display->get_desktop_coords ().bottom-display->get_desktop_coords ().top) : 0;
  float refresh = display != nullptr ? (display->get_refresh_rate ().as_float ())                                 : 0.0f;

  SK_ImGui_Warning (
    SK_FormatStringW (L"ReShade Display Change: %ws (%dx%d@%3.1fHz)", display != nullptr ? display->get_display_name () : L"Unknown Monitor", width, height, refresh).c_str ()
  );
#endif
}

bool
__cdecl
SK_ReShadeAddOn_OverlayActivation (reshade::api::effect_runtime *runtime, bool open, reshade::api::input_source source)
{
  std::ignore = runtime;

  // Block Keyboard Activation?
  if (source == reshade::api::input_source::keyboard && ( SK_ImGui_WantKeyboardCapture () ||
                                                          SK_ImGui_WantTextCapture     () ))
  {
    // Allow activation via keyboard if we are expecting it...
    if (! InterlockedCompareExchange (&ReShadeOverlayActivating, FALSE, TRUE))
    {
      if (open)
      {
        return true;
      }
    }
  }

  // Block Gamepad Activation?
  if (source == reshade::api::input_source::gamepad && SK_ImGui_WantGamepadCapture ())
  {
    if (open)
    {
      return true;
    }
  }

  auto& io =
    ImGui::GetIO ();
  
  static bool capture_keys      = io.WantCaptureKeyboard;
  static bool capture_text      = io.WantTextInput;
  static bool capture_mouse     = io.WantCaptureMouse;
  static bool nav_active        = io.NavActive;
  static bool imgui_visible     = SK_ImGui_Visible;
  static bool imgui_vis_changed = false;

  static bool        last_open=!open;
  if (std::exchange (last_open, open) != open)
  {
    // When the overlay activates, stop blocking
    //   input !!
    if (open)
    {
      capture_keys  =
        io.WantCaptureKeyboard;
        io.WantCaptureKeyboard = false;
    
      capture_text  =
        io.WantTextInput;
        io.WantTextInput       = false;
    
      capture_mouse =
        io.WantCaptureMouse;
        io.WantCaptureMouse    = false;
    
      nav_active    =
        io.NavActive;
        io.NavActive           = false;
    
       ImGui::SetWindowFocus (nullptr);

       ReShadeOverlayActive    = true;
    }
    
    else
    {
      io.WantCaptureKeyboard = SK_ImGui_Visible ? capture_keys  : false;
      io.WantCaptureMouse    = SK_ImGui_Visible ? capture_mouse : false;
      io.NavActive           = SK_ImGui_Visible ? nav_active    : false;
    
      ImGui::SetWindowFocus (nullptr);
      io.WantTextInput       = false;//capture_text;

      ReShadeOverlayActive   = false;
    }
  }

  return false;
}

bool SK_ReShadeAddOn_IsOverlayActive (void)
{
  return ReShadeOverlayActive;
}

void
SK_ReShadeAddOn_FinishFrameDXGI (IDXGISwapChain1 *pSwapChain)
{
  if (ReadAcquire (&__SK_DLL_Ending) || pSwapChain == nullptr)
    return;

  if (!SK_Framerate_ValidateSwapChain (pSwapChain))
    return;
  
  HWND                  hWnd = 0;
  pSwapChain->GetHwnd (&hWnd);
  
  if (! hWnd)
    return;
  
  auto runtime =
    ReShadeRuntimes [hWnd];
  
  if (runtime != nullptr)
  {
    SK_ReShadeAddOn_CleanupRTVs (runtime);
  }
}

#include <SpecialK/render/d3d11/d3d11_core.h>
extern SK_LazyGlobal <SK_D3D11_KnownShaders> SK_D3D11_Shaders;

bool
SK_ReShadeAddOn_RenderEffectsD3D11 (IDXGISwapChain1 *pSwapChain)
{
  if (ReadAcquire (&__SK_DLL_Ending) || pSwapChain == nullptr)
    return false;

  if (SK_DXGI_SwapChainDestroyedRecently () || !SK_Framerate_ValidateSwapChain (pSwapChain))
    return false;

  SK_PROFILE_SCOPED_TASK (SK_ReShadeAddOn_RenderEffectsD3D11)

  auto runtime =
    SK_ReShadeAddOn_GetRuntimeForSwapChain (pSwapChain);

  if (runtime != nullptr)
  {
    SK_ReShadeAddOn_CleanupRTVs (runtime, false);

    const bool has_effects =
      runtime->get_effects_state ();

    const auto device =
      runtime->get_device ();

    if (device == nullptr)
      return false;

    const auto cmd_queue =
      runtime->get_command_queue ();

    if (cmd_queue == nullptr)
      return false;

    const auto cmd_list =
      cmd_queue->get_immediate_command_list ();

    if (cmd_list == nullptr)
      return false;

    //
    // We have ReShade triggers, but none of them triggered... pass a null rtv for both
    //   linear and sRGB, and ReShade will skip processing this frame.
    //
    if (SK_D3D11_Shaders->hasReShadeTriggers () && (! SK_D3D11_Shaders->reshade_triggered))
    {
      runtime->render_effects (
        cmd_list, { 0 }, { 0 }
      );

      return false;
    }

    if (has_effects)
    {
      DXGI_SWAP_CHAIN_DESC  swapDesc = { };
      pSwapChain->GetDesc (&swapDesc);

      dxgi_rtv_s dxgi_rtv;

      const auto backbuffer =
        runtime->get_back_buffer (runtime->get_current_back_buffer_index ());

      auto rtvDesc =
        reshade::api::resource_view_desc (static_cast <reshade::api::format> (swapDesc.BufferDesc.Format));

      if (! device->create_fence (0, reshade::api::fence_flags::none, &dxgi_rtv.fence))
        return false;

      if (DirectX::IsSRGB ((DXGI_FORMAT)rtvDesc.format))
      {
        if (! device->create_resource_view (backbuffer, reshade::api::resource_usage::render_target, rtvDesc, &dxgi_rtv.rtv_srgb))
        {
          device->destroy_fence (dxgi_rtv.fence);
          return false;
        }

        rtvDesc.format = reshade::api::format_to_default_typed (rtvDesc.format, 0);

        if (! device->create_resource_view (backbuffer, reshade::api::resource_usage::render_target, rtvDesc, &dxgi_rtv.rtv))
        {
          device->destroy_fence (dxgi_rtv.fence);
          return false;
        }
      }

      else
      {
        if (! device->create_resource_view (backbuffer, reshade::api::resource_usage::render_target, rtvDesc, &dxgi_rtv.rtv))
        {
          device->destroy_fence (dxgi_rtv.fence);
          return false;
        }

        if (DirectX::MakeSRGB (swapDesc.BufferDesc.Format) != swapDesc.BufferDesc.Format)
        {
          rtvDesc.format = reshade::api::format_to_default_typed (rtvDesc.format, 1);

          if (! device->create_resource_view (backbuffer, reshade::api::resource_usage::render_target, rtvDesc, &dxgi_rtv.rtv_srgb))
          {
            device->destroy_fence (dxgi_rtv.fence);
            return false;
          }
        }
      }

      cmd_list->barrier ( backbuffer, reshade::api::resource_usage::present,
                                      reshade::api::resource_usage::render_target );

      runtime->render_effects (
        cmd_list, dxgi_rtv.rtv, dxgi_rtv.rtv_srgb
      );

      cmd_list->barrier ( backbuffer, reshade::api::resource_usage::render_target,
                                      reshade::api::resource_usage::present );

      cmd_queue->flush_immediate_command_list ();

      if (cmd_queue->signal (dxgi_rtv.fence, 1))
      {
        dxgi_rtv.device = device;

        dxgi_rtvs.push (dxgi_rtv);

        return true;
      }

      else
      {
        SK_LOGs0 (L"ReShadeExt", L"Failed to signal RTV's fence!");

        cmd_queue->flush_immediate_command_list ();
        cmd_queue->wait_idle ();

        device->destroy_fence         (dxgi_rtv.fence);
        device->destroy_resource_view (dxgi_rtv.rtv);
        device->destroy_resource_view (dxgi_rtv.rtv_srgb);

        return true;
      }
    }
  }

  return false;
}

bool
SK_ReShadeAddOn_RenderEffectsD3D11Ex ( IDXGISwapChain1        *pSwapChain,
                                       ID3D11RenderTargetView *pRTV,
                                       ID3D11RenderTargetView *pRTV_sRGB )
{
  if (ReadAcquire (&__SK_DLL_Ending) || pSwapChain == nullptr || pRTV == nullptr)
    return false;

  if (SK_DXGI_SwapChainDestroyedRecently () || !pRTV || !SK_Framerate_ValidateSwapChain (pSwapChain))
    return false;

  SK_PROFILE_SCOPED_TASK (SK_ReShadeAddOn_RenderEffectsD3D11Ex)

  auto runtime =
    SK_ReShadeAddOn_GetRuntimeForSwapChain (pSwapChain);

  if (runtime != nullptr)
  {
    const bool has_effects =
      runtime->get_effects_state ();

    const auto cmd_queue =
      runtime->get_command_queue ();

    if (cmd_queue == nullptr)
      return false;

    const auto cmd_list =
      cmd_queue->get_immediate_command_list ();

    if (cmd_list == nullptr)
      return false;


    SK_ReShadeAddOn_CleanupRTVs (runtime, false);



    //
    // We have ReShade triggers, but none of them triggered... pass a null rtv for both
    //   linear and sRGB, and ReShade will skip processing this frame.
    //
    if (SK_D3D11_Shaders->hasReShadeTriggers () && (! SK_D3D11_Shaders->reshade_triggered))
    {
      runtime->render_effects (
        cmd_list, { 0 }, { 0 }
      );

      return false;
    }


    if (has_effects)
    {
      SK_ComPtr <ID3D11Resource> pResource;
             pRTV->GetResource (&pResource.p);

      SK_ComQIPtr <ID3D11Texture2D> pTexture (pResource);

      if (! pTexture.p)
        return false;

      bool bHasTemporaryRTV_sRGB = false;

      if (pRTV_sRGB == nullptr)
      {
        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = { };
        pRTV->GetDesc               (&rtvDesc);

        D3D11_RENDER_TARGET_VIEW_DESC
                           rtvDesc_sRGB = rtvDesc;

        if (rtvDesc_sRGB.Format == DXGI_FORMAT_UNKNOWN)
        {
          D3D11_TEXTURE2D_DESC texDesc = { };
          pTexture->GetDesc  (&texDesc);

          rtvDesc_sRGB.Format = texDesc.Format;
        }

        if (DirectX::IsTypeless        (rtvDesc_sRGB.Format))
                                        rtvDesc_sRGB.Format =
            DirectX::MakeTypelessUNORM (rtvDesc_sRGB.Format);

                             rtvDesc_sRGB.Format =
          DirectX::MakeSRGB (rtvDesc_sRGB.Format);
        if (DirectX::IsSRGB (rtvDesc_sRGB.Format))
        {
          SK_ComPtr <ID3D11Device> pDev;
                 pRTV->GetDevice (&pDev);

          if (pDev.p != nullptr)
          {
            if (
              SUCCEEDED (
                pDev->CreateRenderTargetView (pResource, &rtvDesc_sRGB, &pRTV_sRGB)
                        )
               )
            {
              if (pRTV_sRGB != nullptr)
                bHasTemporaryRTV_sRGB = true;
            }
          }
        }
      }

      runtime->render_effects (
        cmd_list, reshade::api::resource_view { (uint64_t)(uintptr_t)
                                                           pRTV                          },
                                              { (uint64_t)(pRTV_sRGB != nullptr ?
                                                (uintptr_t)pRTV_sRGB            : 0ui64) }
      );

      cmd_queue->flush_immediate_command_list ();

      if (bHasTemporaryRTV_sRGB)
        pRTV_sRGB->Release ();

      return true;
    }
  }

  return false;
}

void
SK_ReShadeAddOn_Present (IDXGISwapChain *pSwapChain)
{
  if (ReadAcquire (&__SK_DLL_Ending) || pSwapChain == nullptr)
    return;

  if (SK_DXGI_SwapChainDestroyedRecently () || !SK_Framerate_ValidateSwapChain (pSwapChain))
    return;

  SK_PROFILE_SCOPED_TASK (SK_ReShadeAddOn_Present)

  auto runtime =
    SK_ReShadeAddOn_GetRuntimeForSwapChain (pSwapChain);

  if (runtime != nullptr)
  {
    runtime->render_effects ( nullptr, { 0 }, { 0 });
  }
}

UINT64
SK_ReShadeAddOn_RenderEffectsD3D12 ( IDXGISwapChain1             *pSwapChain,
                                     ID3D12Resource              *pResource,
                                     ID3D12Fence                 *pFence,
                                     D3D12_CPU_DESCRIPTOR_HANDLE  hRTV,
                                     D3D12_CPU_DESCRIPTOR_HANDLE  hRTV_sRGB )
{
  if (ReadAcquire (&__SK_DLL_Ending) || !_d3d12_rbk.isAllocated ()
                                     ||  _d3d12_rbk->_pReShadeRuntime == nullptr)
  {
    return 0;
  }

  if (SK_DXGI_SwapChainDestroyedRecently () || !pResource || !SK_Framerate_ValidateSwapChain (pSwapChain))
  {
    return 0;
  }

  static volatile LONG64      lLastFrame = 0;
  if (InterlockedExchange64 (&lLastFrame, (LONG64)SK_GetFramesDrawn ()) ==
                                          (LONG64)SK_GetFramesDrawn ())
  {
    return 0;
  }

  SK_PROFILE_SCOPED_TASK (SK_ReShadeAddOn_RenderEffectsD3D12)

  auto runtime =
    SK_ReShadeAddOn_GetRuntimeForSwapChain (pSwapChain);

  if (runtime != nullptr)
  {
    const bool has_effects = runtime->get_effects_state ();
    const auto cmd_queue   = runtime->get_command_queue ();
          auto cmd_list    = (reshade::api::command_list *)nullptr;

    if ( nullptr ==             cmd_queue ||
         nullptr == (cmd_list = cmd_queue->get_immediate_command_list ()) )
    {
      return 0;
    }

    SK_ReShadeAddOn_CleanupRTVs (runtime, pFence == nullptr);

    if (has_effects)
    {
            auto buffer   = reshade::api::resource      { static_cast <uint64_t> (reinterpret_cast <uintptr_t> (pResource)   ) };
      const auto rtv      = reshade::api::resource_view { static_cast <uint64_t> (                              hRTV.     ptr) };
      const auto rtv_srgb = reshade::api::resource_view { static_cast <uint64_t> (                              hRTV_sRGB.ptr) };
      const auto fence    = reshade::api::fence         { static_cast <uint64_t> (reinterpret_cast <uintptr_t> (pFence)      ) };
      const auto device   = runtime->get_device ();

      if (pResource == nullptr && device != nullptr)
      {
        buffer = device->get_resource_from_view (rtv);
      }


      // Barriers won't be needed if we call this from the correct pre-transitioned state
      //cmd_list->barrier ( buffer, reshade::api::resource_usage::present,
      //                            reshade::api::resource_usage::render_target );
      {
        //if (runtime->get_device ()->get_resource_desc (buffer).texture.width  == ImGui::GetIO ().DisplaySize.x &&
        //    runtime->get_device ()->get_resource_desc (buffer).texture.height == ImGui::GetIO ().DisplaySize.y)
        {
          runtime->render_effects (
            cmd_list, rtv, rtv_srgb
          );
        }

        //else
        //{
        //  InterlockedExchange64 (&lLastFrame, (LONG64)SK_GetFramesDrawn () - 1);
        //}
      }
      //cmd_list->barrier ( buffer, reshade::api::resource_usage::render_target,
      //                            reshade::api::resource_usage::present );

      if (pFence != nullptr)
      {
        static volatile UINT64 uiFenceVal = 0;

        const UINT64 uiNextFenceVal =
          InterlockedIncrement (&uiFenceVal);

        if (cmd_queue->signal (fence, uiNextFenceVal))
        {
          cmd_queue->flush_immediate_command_list ();

          return
            uiNextFenceVal;
        }
      }

      SK_LOGs0 (L"ReShadeExt", L"Failed to signal RTV's fence!");

      cmd_queue->flush_immediate_command_list ();
      cmd_queue->wait_idle ();
    }
  }

  return 0;
}

void
SK_ReShadeAddOn_Present (       reshade::api::command_queue *queue,
                                reshade::api::swapchain     *swapchain,
                          const reshade::api::rect          *source_rect,
                          const reshade::api::rect          *dest_rect,
                                uint32_t                     dirty_rect_count,
                          const reshade::api::rect          *dirty_rects )
{
  if (ReadAcquire (&__SK_DLL_Ending) || swapchain == nullptr || swapchain->get_hwnd () == 0)
    return;

  const auto *device =
    swapchain->get_device ();

  if (device == nullptr)
    return;

  const auto api =
    device->get_api ();

  if (api == reshade::api::device_api::d3d12 ||
      api == reshade::api::device_api::d3d11)
  {
    auto runtime =
      SK_ReShadeAddOn_GetRuntimeForHWND ((HWND)swapchain->get_hwnd ());

    if (api == reshade::api::device_api::d3d12)
    {
      SK_ReShadeAddOn_CleanupRTVs (runtime, false);
    }

    // We have ReShade triggers, but none of them triggered... pass a null rtv for both
    //   linear and sRGB, and ReShade will skip processing this frame.
    //
    //  * This must happen before ReShade presents; it does nothing if SK already drew.
    else if (runtime != nullptr && queue != nullptr       &&
             SK_D3D11_Shaders->hasReShadeTriggers ()      &&
          (! SK_D3D11_Shaders->reshade_triggered))
    {
      runtime->render_effects (
        queue->get_immediate_command_list (), { 0 }, { 0 }
      );
    }

    // User wants ReShade to draw after HDR processing, but if ReShade presents before SK does,
    //   then this is the last opportunity to process HDR before ReShade draws.
    if ( config.reshade.is_addon && (! config.reshade.draw_first) &&
                                    (! config.reshade.is_addon_hookless) )
    {
      const auto hWnd =
        (HWND)swapchain->get_hwnd ();

      // Anything ReShade has queued already needs to execute before HDR processing
      if (queue != nullptr)
          queue->flush_immediate_command_list ();

      if (api == reshade::api::device_api::d3d12)
      {
        if (_d3d12_rbk.isAllocated ())
            _d3d12_rbk->process_hdr_early (hWnd);
      }

      else if (_d3d11_rbk.isAllocated ())
               _d3d11_rbk->process_hdr_early (hWnd);
    }

    // ReShade draws its effects and overlay immediately after this event. If that is happening
    //   before SK draws, SK must not render effects or they will be applied to ReShade's overlay.
    WriteULong64Release (
      &ReShadeLastPresent [(HWND)swapchain->get_hwnd ()], SK_GetFramesDrawn ()
    );
  }

  std::ignore = dirty_rects;
  std::ignore = dirty_rect_count;
  std::ignore = dest_rect;
  std::ignore = source_rect;
}

bool SK_ReShadeAddOn_HadLocalINI = true;
bool SK_ReShade_WillRenoDXSeeWarpDevices (void)
{
  if (SK_ReShade_HasRenoDX ())
  {
    static reshade::internal::version version =
      reshade::internal::get_reshade_version ();

    if ((version.major  < 6                                              ) ||
        (version.major == 6 && version.minor  < 9                        ) ||
        (version.major == 6 && version.minor == 9 && version.revision < 2))
    {
      return true;
    }
  }

  return false;
}

BOOL SK_ReShade_HasRenoDX (void)
{
  SK_PROFILE_SCOPED_TASK (SK_ReShade_HasRenoDX)

  auto _= [&](BOOL bRet) -> BOOL
  {
#if 0
    if (bRet && (! config.reshade.allow_unsafe_addons))
    {
      static auto reshade_dll_path =
        SK_GetModuleName (reshade::internal::get_reshade_module_handle ());

      if (StrStrIW (reshade_dll_path.c_str (), L"dxgi")  ||
          StrStrIW (reshade_dll_path.c_str (), L"d3d11") ||
          StrStrIW (reshade_dll_path.c_str (), L"d3d12"))
      {
        if (! (__SK_HDR_10BitSwap || __SK_HDR_16BitSwap))
        {
          SK_ComQIPtr <IDXGISwapChain> pSwapChain (
            SK_Render_GetSwapChain ()
          );

          DXGI_SWAP_CHAIN_DESC swapDesc =
          {
            .BufferDesc = {
              .Format = DXGI_FORMAT_R10G10B10A2_UNORM
            }
          };

          if (pSwapChain.p != nullptr)
              pSwapChain->GetDesc (&swapDesc);

          bool bHDR10 =
            (swapDesc.BufferDesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM );
          bool bScRGB =
            (swapDesc.BufferDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);

          if (! (bHDR10 || bScRGB))
                 bHDR10 = true;

          void
          SK_HDR_SetOverridesForGame (bool bScRGB, bool bHDR10);
          SK_HDR_SetOverridesForGame (     bScRGB,      bHDR10);
        }
      }
    }
#endif

    return bRet;
  };

  if (SK_GetFramesDrawn () < 1)
  {
    return
      _(reshade::internal::has_addon (L"RenoDX"));
  }

  // After 1 frame is drawn, we have a definitive answer,
  //   and calling into this repeatedly would be bad.
  static BOOL _HasRenoDX =
    reshade::internal::has_addon (L"RenoDX");

  config.reshade.has_renodx |= (_HasRenoDX != FALSE);

  return
    config.reshade.has_renodx;
}

std::filesystem::path
SK_ReShadeGetBasePath (void)
{
  wchar_t          wszReShadeINIPath [MAX_PATH] = {};
  SK_PathCombineW (wszReShadeINIPath, SK_GetHostPath (), L"ReShade.ini");

  SK_ReShadeAddOn_HadLocalINI =
    PathFileExistsW (wszReShadeINIPath);

  std::filesystem::path
      reshade_base_path (SK_ReShadeAddOn_HadLocalINI?
  SK_GetHostPath ():std::filesystem::path (SK_GetConfigPath ()) / L"ReShade");

  return reshade_base_path;
}

std::filesystem::path
SK_ReShadeGetConfigPath (void)
{
  std::filesystem::path
       reshade_ini_path
 (SK_ReShadeGetBasePath () / L"ReShade.ini");

  return reshade_ini_path;
}

bool
SK_ReShadeAddOn_Init (HMODULE reshade_module)
{
  static SK_Thread_HybridSpinlock _init_lock;

  if (ReadAcquire (&__SK_DLL_Ending))
    return false;

  SK_PROFILE_FIRST_CALL
  SK_PROFILE_SCOPED_TASK (SK_ReShadeAddOn_Init)

  // Load ReShade's early import even earlier than normal so that AddOns
  //   initialize before third-party overlays do, helping to prevent them
  //     from crashing if they do not do nullptr checks.
  SK_RunOnce (
    if (SK_Import_HasEarlyImport (SK_RunLHIfBitness (64, L"ReShade64",
                                                         L"ReShade32")))
    {
      if (SK_GetBitness () == 32) SK_Import_LoadImportNow (L"ReShade32");
      else                        SK_Import_LoadImportNow (L"ReShade64");
    }
  );

  if (reshade_module == nullptr)
      reshade_module = reshade::internal::get_reshade_module_handle ();

  //bool is_plugin =              reshade_module &&
  //  StrStrIW (SK_GetModuleName (reshade_module).c_str (), L"ReShade");

  const auto reshade_base_path =
    SK_ReShadeGetBasePath ();

  if (! SK_ReShadeAddOn_HadLocalINI)
  {
    const auto addon_path =
       (reshade_base_path / L"AddOns");

    if (! PathIsDirectoryW (addon_path.c_str ()))
          CreateDirectoryW (addon_path.c_str (), nullptr);
  }

  static bool registered = false;

  if (registered)
    return true;

  std::scoped_lock <SK_Thread_HybridSpinlock> lock (_init_lock);

  registered = reshade_module &&
    reshade::register_addon (SK_GetDLL (), reshade_module);

  if (registered)
  {
    std::filesystem::path shared_base_path (
    std::filesystem::path (SK_GetInstallPath ()) / LR"(Global\ReShade\)");
    std::filesystem::path shared_addon_path (
                          (shared_base_path      / LR"(AddOns)"));

    // Create this directory so users have an easier time putting Textures and Shaders in-place.
    SK_CreateDirectories ( shared_base_path.c_str ());

    if (! PathIsDirectoryW (shared_addon_path.c_str ()))
          CreateDirectoryW (shared_addon_path.c_str (), nullptr);

    static bool has_renodx = false;

    auto _AutoLoadAddOns = [&](void)
    {
      using namespace std::filesystem;

      const path profile_addon_path =
        config.system.central_repository ?
              path (SK_GetConfigPath ()) :
              path (SK_GetConfigPath ()) / L"ReShade/AddOns";

      std::error_code                                                            ec;
      recursive_directory_iterator  profile_dir (profile_addon_path,             ec);
      recursive_directory_iterator  global_dir  (  shared_base_path / L"AddOns", ec);
                directory_iterator  local_dir   (SK_GetHostPath (),              ec);
      std::set <directory_entry> files;

      for (const auto& file : profile_dir) if (StrStrIW (file.path ().extension ().c_str (), L".AddOn")) files.insert (file);
      for (const auto& file :  global_dir) if (StrStrIW (file.path ().extension ().c_str (), L".AddOn")) files.insert (file);
      for (const auto& file :   local_dir) if (StrStrIW (file.path ().extension ().c_str (), L".AddOn")) files.insert (file);
      for (const auto& file :                                                                            files)
      {
        const auto& path =
               file.path ();

        if (          file.is_regular_file (ec) &&
          (!_wcsicmp (path.extension ().c_str (), SK_RunLHIfBitness (64, L".addon64",
                                                                         L".addon32")) ||
           !_wcsicmp (path.extension ().c_str (),                        L".addon")))
        {
          // It's already loaded...
          if (GetModuleHandleW (path.filename ().wstring ().data ()))
          {
            if (StrStrIW (path.wstring ().c_str (), L"renodx"))
            {
              config.reshade.has_renodx = true;
                             has_renodx = true;
            }

            continue;           // ReShade goes by the filename (i.e. XYZ.AddOn64), not the full path
          }

          const auto filename      = path.filename ().wstring  ();
          const auto filename_utf8 = path.filename ().u8string ();

          dll_log->Log (
            L"[ SpecialK ]  * Loading ReShade AddOn: '%ws' from '%ws' ... ",
              filename.c_str (),
            SK_StripUserNameFromPathW (path.parent_path ().wstring ().data ())
          );

          const HMODULE hModAddOn =
            SK_Modules->LoadLibraryLL (
             path.wstring ().c_str () );

          if (hModAddOn != skModuleRegistry::INVALID_MODULE)
          {
            if (StrStrIW (path.wstring ().c_str (), L"renodx"))
            {
              config.reshade.has_renodx = true;
                             has_renodx = true;
            }

            //dll_log->LogEx (false, L"success!\n");

            // Don't announce global AddOns
            if (! StrStrIW (path.c_str (), L"Global\\ReShade\\"))
            {
              SK_ImGui_CreateNotification (
                "AddOn.Load", SK_ImGui_Toast::Success,
                  (const char *)filename_utf8.c_str (),
                          "ReShade Add-on Loaded",
                            5000, SK_ImGui_Toast::UseDuration |
                                  SK_ImGui_Toast::ShowCaption |
                                  SK_ImGui_Toast::ShowTitle );
            }
          }

          else
          {
            _com_error err (HRESULT_FROM_WIN32 (GetLastError ()));

            dll_log->Log (L"LoadLibrary failed: 0x%04X (%s)!\n",
                            err.WCode (), err.ErrorMessage () );
          }
        }
      }
    };

    _AutoLoadAddOns ();

    if (registered)
    {
      // Enable advanced AddOn functionality if RenoDX is not loaded
      config.reshade.is_addon =
        (!(SK_ReShade_HasRenoDX () || has_renodx) || config.reshade.allow_addon_with_reno);

      reshade::register_event <reshade::addon_event::present>                (SK_ReShadeAddOn_Present);

      bool bSmoothMotion =
        SK_NvAPI_IsSmoothingMotion () ||
        SK_RunLHIfBitness (64, SK_IsModuleLoaded (L"NvPresent64.dll"),
                               SK_IsModuleLoaded (L"NvPresent.dll"));

      if (config.reshade.allow_runtime_tracking)
      {
        if (! bSmoothMotion){
          reshade::register_event <reshade::addon_event::init_effect_runtime>    (SK_ReShadeAddOn_InitRuntime);
          reshade::register_event <reshade::addon_event::destroy_effect_runtime> (SK_ReShadeAddOn_DestroyRuntime);
        }

        else
        {
          SK_LOGs0 (L"ReShadeExt", L"NVIDIA Smooth Motion Detected, Init/Destroy Runtime Events Disabled");
        }
      }

      reshade::register_event <reshade::addon_event::destroy_device>         (SK_ReShadeAddOn_DestroyDevice);
      reshade::register_event <reshade::addon_event::destroy_swapchain>      (SK_ReShadeAddOn_DestroySwapChain);
      reshade::register_event <reshade::addon_event::destroy_command_queue>  (SK_ReShadeAddOn_DestroyCmdQueue);
      reshade::register_event <reshade::addon_event::reshade_open_overlay>   (SK_ReShadeAddOn_OverlayActivation);
      //reshade::register_event <reshade::addon_event::display_change>         (SK_ReShadeAddOn_DisplayChange);
    }
  }

  return
    registered;
}


void
SK_ReShadeAddOn_UpdateAndPresentEffectRuntime (reshade::api::effect_runtime *runtime) noexcept
{
  if (ReadAcquire (&__SK_DLL_Ending) || runtime == nullptr)
    return;

  SK_RenderBackend &rb =
    SK_GetCurrentRenderBackend ();

  if ( rb.isHDRCapable () &&
       rb.isHDRActive  () )
  {
    switch (rb.scanout.getEOTF ())// == SK_RenderBackend::scan_out_s::SMPTE_2084)
    {
      case SK_RenderBackend::scan_out_s::sRGB:
      case SK_RenderBackend::scan_out_s::G22:
        runtime->set_color_space (reshade::api::color_space::srgb_nonlinear);
        break;
      case SK_RenderBackend::scan_out_s::Linear:
        runtime->set_color_space (reshade::api::color_space::extended_srgb_linear);
        break;
      case SK_RenderBackend::scan_out_s::SMPTE_2084:
        runtime->set_color_space (reshade::api::color_space::hdr10_st2084);
        break;
      default:
        runtime->set_color_space (reshade::api::color_space::unknown);
        break;
    }
  }

  else
  {
    runtime->set_color_space (reshade::api::color_space::srgb_nonlinear);
  }

  if (config.reshade.is_addon_hookless)
    reshade::update_and_present_effect_runtime (runtime);
}

void
SK_ReShadeAddOn_DestroyEffectRuntime (reshade::api::effect_runtime *runtime)
{
  if (ReadAcquire (&__SK_DLL_Ending) || runtime == nullptr)
    return;

  if (config.reshade.is_addon_hookless)
  {
    SK_ReShadeAddOn_CleanupRTVs (runtime, true);

    const auto cmd_queue = 
      runtime->get_command_queue ();

    if (cmd_queue == nullptr)
      return;

    _d3d12_rbk->drain_queue ();

    cmd_queue->wait_idle ();

    reshade::destroy_effect_runtime (runtime);
  }
}

void
SK_ReShadeAddOn_SetupInitialINI (const wchar_t* wszINIFile)
{
  if (wszINIFile == nullptr)
    return;

  if (! PathFileExistsW (wszINIFile))
  {
    FILE *fReShadeINI =
      _wfopen (wszINIFile, L"w");

    if (fReShadeINI != nullptr)
    {
      std::wstring shared_base_path =
        SK_FormatStringW (LR"(%ws\Global\ReShade\)", SK_GetInstallPath ());

      fputws (L"[GENERAL]",                                                                                                                 fReShadeINI);
      fputws (SK_FormatStringW (LR"(EffectSearchPaths=%wsShaders\**,.\reshade-shaders\Shaders\**)",    shared_base_path.c_str ()).c_str (), fReShadeINI);
      fputws (SK_FormatStringW (LR"(TextureSearchPaths=%wsTextures\**,.\reshade-shaders\Textures\**)", shared_base_path.c_str ()).c_str (), fReShadeINI);

      fclose (fReShadeINI);
    }
  }
}

reshade::api::effect_runtime*
SK_ReShadeAddOn_CreateEffectRuntime_D3D11 ( ID3D11Device        *pDevice,
                                            ID3D11DeviceContext *pDevCtx,
                                            IDXGISwapChain      *pSwapChain )
{
  if ( ReadAcquire (&__SK_DLL_Ending) || pDevice    == nullptr ||
                                         pDevCtx    == nullptr ||
                                         pSwapChain == nullptr )
  {
    return nullptr;
  }


  // Avoid log spam
  static uint64_t first_reshade_skip_frame = 0;

  // Workaround issues with ReShade in DOOM: The Dark Ages
  if (SK_DXGI_SwapChainDestroyedRecently () || !SK_Framerate_ValidateSwapChain (pSwapChain)
                                                                         || !SK_Framerate_ValidateSwapChain (pDevice   )
                                                                         || !SK_Framerate_ValidateSwapChain (pDevCtx  ))
  {
    if (first_reshade_skip_frame == 0)
    {   first_reshade_skip_frame = SK_GetFramesDrawn ();
      SK_LOGs0 (L"ReShadeExt", L"Skipping Runtime Initialization Because a SwapChain was Recently Destroyed.");
    }
    return nullptr;
  } else   first_reshade_skip_frame = 0;


  // Delete the INI file that some versions of ReShade 5.9.3 write (bug) to the wrong path
  if (! SK_ReShadeAddOn_HadLocalINI)
  {
    DeleteFileW (L"ReShade.ini");
  }

  reshade::api::effect_runtime *runtime = nullptr;

  if (config.reshade.is_addon_hookless || GetEnvironmentVariableW (L"RESHADE_DISABLE_GRAPHICS_HOOK", nullptr, 1) != 0)
  {
    SK_ComQIPtr <IDXGISwapChain3> swapchain (pSwapChain);

    if (! reshade::create_effect_runtime ( reshade::api::device_api::d3d11,
                                           pDevice,
                                           pDevCtx,
                                           swapchain,
                             (const char *)SK_ReShadeGetConfigPath ().u8string ().c_str (), &runtime ))
    {
      return nullptr;
    }
  }

  return runtime;
}

reshade::api::effect_runtime*
SK_ReShadeAddOn_CreateEffectRuntime_D3D12 ( ID3D12Device       *pDevice,
                                            ID3D12CommandQueue *pCmdQueue,
                                            IDXGISwapChain     *pSwapChain )
{
  if ( ReadAcquire (&__SK_DLL_Ending) || pDevice    == nullptr ||
                                         pCmdQueue  == nullptr ||
                                         pSwapChain == nullptr )
  {
    return nullptr;
  }


  // Avoid log spam
  static uint64_t first_reshade_skip_frame = 0;

  // Workaround issues with ReShade in DOOM: The Dark Ages
  if (SK_DXGI_SwapChainDestroyedRecently () || !SK_Framerate_ValidateSwapChain (pSwapChain)
                                                                         || !SK_Framerate_ValidateSwapChain (pDevice   )
                                                                         || !SK_Framerate_ValidateSwapChain (pCmdQueue))
  {
    if (first_reshade_skip_frame == 0)
    {   first_reshade_skip_frame = SK_GetFramesDrawn ();
      SK_LOGs0 (L"ReShadeExt", L"Skipping Runtime Initialization Because a SwapChain was Recently Destroyed.");
    }
    return nullptr;
  } else   first_reshade_skip_frame = 0;


  // Delete the INI file that some versions of ReShade 5.9.3 write (bug) to the wrong path
  if (! SK_ReShadeAddOn_HadLocalINI)
  {
    DeleteFileW (L"ReShade.ini");
  }

  reshade::api::effect_runtime *runtime = nullptr;

  if (config.reshade.is_addon_hookless || GetEnvironmentVariableW (L"RESHADE_DISABLE_GRAPHICS_HOOK", nullptr, 1) != 0)
  {
    SK_ComQIPtr <IDXGISwapChain3> swapchain (pSwapChain);

    if (! reshade::create_effect_runtime ( reshade::api::device_api::d3d12,
                                           pDevice,
                                           pCmdQueue,
                                           swapchain,
                             (const char *)SK_ReShadeGetConfigPath ().u8string ().c_str (), &runtime ))
    {
      return nullptr;
    }

    if (runtime != nullptr)
        runtime->get_command_queue ()->wait_idle ();
  }

  return runtime;
}

void
SK_ReShadeAddOn_CleanupConfigAndLogs (void)
{
  // Fix bug in ReShade 5.9.3, where it writes an INI file to the wrong location
  if (config.reshade.is_addon_hookless || GetEnvironmentVariableW (L"RESHADE_DISABLE_GRAPHICS_HOOK", nullptr, 1) != 0)
  {
    // Didn't have a local INI file originally, and we don't want one now either!
    if (! SK_ReShadeAddOn_HadLocalINI)
    {
      SK_File_MoveNoFail (L"ReShade.ini", L"SKI_ReShade.ini.tmp");
      SK_File_MoveNoFail (L"ReShade.log", L"SKI_ReShade.log.tmp");

      // If they are locked, SK will clean these up on next launch
      DeleteFileW (L"SKI_ReShade.ini.tmp");
      DeleteFileW (L"SKI_ReShade.log.tmp");
    }
  }
}

// This is cached each frame to keep state tracking overhead low when addons are in use
bool SK_D3D11_HasReShadeTriggers = false;