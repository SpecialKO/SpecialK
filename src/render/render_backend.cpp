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
#define __SK_SUBSYSTEM__ L"RenderBase"

#include <SpecialK/render/dxgi/dxgi_backend.h>
#include <SpecialK/render/d3d9/d3d9_backend.h>
#include <SpecialK/render/d3d9/d3d9_texmgr.h>
#include <SpecialK/render/d3d8/d3d8_backend.h>
#include <SpecialK/render/gl/opengl_backend.h>
#include <SpecialK/render/ddraw/ddraw_backend.h>
#include <SpecialK/render/dxgi/dxgi_hdr.h>

#include <SpecialK/nvapi.h>
#include <SpecialK/adl.h>

volatile ULONG64 SK_RenderBackend::frames_drawn = 0ULL;

double
SK_Display_GetDefaultRefreshRate (HMONITOR hMonitor) noexcept
{
  static double   dRefresh      = 0.0;
  static DWORD    dwLastChecked = 0;
  static HMONITOR hLastMonitor  = 0;

  if (hLastMonitor != hMonitor || dwLastChecked < SK_timeGetTime () - 250UL)
  {
    SK_RenderBackend& rb =
      SK_GetCurrentRenderBackend ();

    // Refresh this bastard!
    rb.windows.device.getDevCaps ().last_checked = 0;

    dRefresh =
      static_cast <double> (rb.windows.device.getDevCaps ().res.refresh);

    dwLastChecked = SK_timeGetTime ();
    hLastMonitor  = hMonitor;
  }

  return dRefresh;
}

SK_RenderBackend* g_pRenderBackend = nullptr;
SK_RenderBackend&
__stdcall
SK_WarmupRenderBackends (void) noexcept
{
  // Intentionally never destroyed: its destructor releases the game's device,
  //   SwapChain and DirectComposition device, but as a static that would run
  //     during DLL_PROCESS_DETACH, after d3d11.dll / dxgi.dll / the display
  //       driver have already detached, and could crash or hang on exit.
  static SK_RenderBackend* __SK_RBkEnd =
    new SK_RenderBackend ();
  g_pRenderBackend     =  __SK_RBkEnd;
  return                 *__SK_RBkEnd;
}

void
__stdcall
SK_InitRenderBackends (void)
{
  SK_PROFILE_FIRST_CALL

  SK_ICommandProcessor
    *pCommandProcessor = nullptr;

  SK_RunOnce (
    pCommandProcessor =
      SK_Render_InitializeSharedCVars ()
  );

  if (pCommandProcessor != nullptr)
  {
    pCommandProcessor->AddVariable (         "RenderHooks.D3D9Ex",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.d3d9ex.hook));
    pCommandProcessor->AddVariable (         "RenderHooks.D3D9",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.d3d9.hook));
    //
    // -?- Originally there were two variables for d3d9.hook ... not sure why
    //
    pCommandProcessor->AddVariable (              "RenderHooks.D3D11",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.dxgi.d3d11.hook));
    pCommandProcessor->AddVariable (              "RenderHooks.D3D12",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.dxgi.d3d12.hook));
#ifdef _M_AMD64
    pCommandProcessor->AddVariable (         "RenderHooks.Vulkan",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.Vulkan.hook));
#else /* _M_IX86 */
    pCommandProcessor->AddVariable (         "RenderHooks.D3D8",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.d3d8.hook));
    pCommandProcessor->AddVariable (         "RenderHooks.DDraw",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.ddraw.hook));
#endif
    pCommandProcessor->AddVariable (         "RenderHooks.OpenGL",
        SK_CreateVar (SK_IVariable::Boolean, &config.apis.OpenGL.hook));
  }
}


//////////////////////////////////////////////////////////////////////////
//
//  Direct3D 9
//
//////////////////////////////////////////////////////////////////////////
#define D3D9_TEXTURE_MOD

bool
__stdcall
SK_DXVK_CheckForInterop (void)
{
  SK_PROFILE_FIRST_CALL

  HMODULE hModD3D9 =
    SK_GetModuleHandle (L"d3d9.dll");

  if (hModD3D9 == 0)
  {
    wchar_t     wszDllPath [MAX_PATH] = { };
    PathAppend (wszDllPath, SK_GetHostPath ());
    PathAppend (wszDllPath, L"d3d9.dll");

    if (PathFileExistsW (wszDllPath))
    {
      hModD3D9 =
        SK_LoadLibraryW (wszDllPath);
    }
  }

  if (hModD3D9 != 0)
  {
    std::wstring str_d3d9ver =
      SK_GetDLLProductName (
        SK_GetModuleFullName (hModD3D9).c_str ()
                          );

    if (str_d3d9ver.find (L"DXVK") != std::wstring::npos)
    {
      if (config.apis.d3d9.native_dxvk == SK_NoPreference)
      {
        if ( IDYES == 
               SK_MessageBox ( L"Enable native DXVK support?",
                               L"DXVK (D3D9) Detected", MB_YESNO ) )
        {
          config.apis.d3d9.hook                        = false;
          config.apis.d3d9ex.hook                      = false;
          config.display.force_windowed                = true;
          config.apis.d3d9.native_dxvk                 = 1;

          SK_SaveConfig ();

          if ( sk::NVAPI::InitializeLibrary (SK_GetFullyQualifiedApp ()) &&
               sk::NVAPI::nv_hardware )
          {
            config.apis.NvAPI.vulkan_bridge            = 1;
            SK_NvAPI_EnableVulkanBridge (TRUE);
          }

          SK_RestartGame              (    );
        }

        else
        {
          config.apis.d3d9.native_dxvk                 = 0;

          SK_SaveConfig ();
        }
      }

      return true;
    }
  }

  HMODULE hModD3D11 =
    SK_GetModuleHandle (L"d3d11.dll");

  if (hModD3D11 == 0)
  {
    wchar_t     wszDllPath [MAX_PATH] = { };
    PathAppend (wszDllPath, SK_GetHostPath ());
    PathAppend (wszDllPath, L"d3d11.dll");

    if (PathFileExistsW (wszDllPath))
    {
      hModD3D11 =
        SK_LoadLibraryW (wszDllPath);
    }
  }

  if (hModD3D11 != 0)
  {
    std::wstring str_d3d11ver =
      SK_GetDLLProductName (
        SK_GetModuleFullName (hModD3D11).c_str ()
                          );

    if (str_d3d11ver.find (L"DXVK") != std::wstring::npos)
    {
      return true;
    }
  }

  return false;
}

void
SK_BootD3D9 (void)
{
  // Need to check for recursion thanks to Ansel
  static DWORD dwInitTid = GetCurrentThreadId ();


  // "Normal" games don't change render APIs mid-game; Talos does, but it's
  //   not normal :)
  if (SK_GetFramesDrawn () > 0)
    return;

  SK_TLS *pTLS =
    SK_TLS_Bottom ();

  if ( pTLS != nullptr &&
       pTLS->render->d3d9->ctx_init_thread )
  {
    return;
  }

  SK_D3D9_QuickHook ();

  // Establish the minimal set of APIs necessary to work as d3d9.dll
  if (SK_GetDLLRole () == DLL_ROLE::D3D9)
    config.apis.d3d9.hook = true;

  //
  // SANITY CHECK: D3D9 must be enabled to hook D3D9Ex...
  //
  if (config.apis.d3d9ex.hook && (! config.apis.d3d9.hook))
    config.apis.d3d9.hook = true;

  if (! (config.apis.d3d9.hook || config.apis.d3d9ex.hook))
    return;

  static volatile LONG __booted = FALSE;

  if (InterlockedCompareExchangeAcquire (&__booted, TRUE, FALSE) == FALSE)
  {
    SK_PROFILE_FIRST_CALL

    // Offer to enable native Vulkan support
    SK_DXVK_CheckForInterop ();

    if (pTLS != nullptr)
        pTLS->render->d3d9->ctx_init_thread = true;

    SK_D3D9_InitShaderModTools  ();

    SK::D3D9::TextureManager& tex_mgr =
      SK_D3D9_GetTextureManager ();

    if (config.textures.d3d9_mod)
    {
      tex_mgr.Init ();
    }

    dll_log->Log (
      L"[API Detect]  <!> [ Bootstrapping Direct3D 9 (d3d9.dll) ] <!>\t(Initialization tid=%x)",
             SK_GetCurrentThreadId ()
    );

    if (SK_GetDLLRole () == DLL_ROLE::D3D9)
    {
      // Load user-defined DLLs (Early)
      SK_RunLHIfBitness ( 64, SK_LoadEarlyImports64 (),
                              SK_LoadEarlyImports32 () );
    }

    if (config.textures.d3d9_mod)
    {
      tex_mgr.Hook ();
    }

    SK_HookD3D9    ();

    SK_ApplyQueuedHooks ();

    InterlockedIncrementRelease (&__booted);
  }

  if (dwInitTid != GetCurrentThreadId ())
    SK_Thread_SpinUntilAtomicMin (&__booted, 2);
}


#ifndef _M_AMD64
//////////////////////////////////////////////////////////////////////////
//
//  Direct3D 8
//
//////////////////////////////////////////////////////////////////////////
void
SK_BootD3D8 (void)
{
  // "Normal" games don't change render APIs mid-game; Talos does, but it's
  //   not normal :)
  if (SK_GetFramesDrawn () > 0)
    return;

  // Establish the minimal set of APIs necessary to work as d3d8.dll
  if (SK_GetDLLRole () == DLL_ROLE::D3D8)
    config.apis.d3d8.hook = true;

  if (! config.apis.d3d8.hook)
    return;

  static volatile LONG __booted = FALSE;

  if (! InterlockedCompareExchangeAcquire (&__booted, TRUE, FALSE))
  {
    SK_PROFILE_FIRST_CALL

    dll_log->Log (
      L"[API Detect]  <!> [ Bootstrapping Direct3D 8 (d3d8.dll) ] <!>\t(Initialization tid=%x)",
             SK_GetCurrentThreadId ()
    );

    if (SK_GetDLLRole () == DLL_ROLE::D3D8)
    {
      // Load user-defined DLLs (Early)
      SK_LoadEarlyImports32 ();
    }

    SK_HookD3D8 ();

    InterlockedIncrementRelease (&__booted);
  }

  SK_Thread_SpinUntilAtomicMin (&__booted, 2);
}


//////////////////////////////////////////////////////////////////////////
//
//  DirectDraw
//
//////////////////////////////////////////////////////////////////////////
void
SK_BootDDraw (void)
{
  // "Normal" games don't change render APIs mid-game; Talos does, but it's
  //   not normal :)
  if (SK_GetFramesDrawn () > 0)
    return;


  while (backend_dll == nullptr)
  {
    dll_log->Log (L"[API Detect]  *** Delaying VERY EARLY DLL Usage (ddraw.dll) -- tid=%x ***", SK_Thread_GetCurrentId ());
    SK_Sleep    (100UL);
  }

  // Establish the minimal set of APIs necessary to work as ddraw.dll
  if (SK_GetDLLRole () == DLL_ROLE::DDraw)
    config.apis.ddraw.hook = true;

  if (! config.apis.ddraw.hook)
    return;


  static volatile LONG __booted = FALSE;

  if (! InterlockedCompareExchangeAcquire (&__booted, TRUE, FALSE))
  {
    SK_PROFILE_FIRST_CALL

    dll_log->Log (
      L"[API Detect]  <!> [ Bootstrapping DirectDraw (ddraw.dll) ] <!>\t(Initialization tid=%x)",
             SK_GetCurrentThreadId ()
    );

    if (SK_GetDLLRole () == DLL_ROLE::DDraw)
    {
      // Load user-defined DLLs (Early)
      SK_LoadEarlyImports32 ();
    }

    SK_HookDDraw ();

    InterlockedIncrementRelease (&__booted);
  }

  SK_Thread_SpinUntilAtomicMin (&__booted, 2);
}
#endif


//////////////////////////////////////////////////////////////////////////
//
//  DXGI (D3D10+)
//
//////////////////////////////////////////////////////////////////////////
// DXGI start-up: 0 not begun, 1 running (SK_HookDXGI), 2 done (D3D11CreateDevice hooked)
static volatile LONG __SK_DXGI_Booted = FALSE;

// While another thread runs Special K's DXGI start-up, waits until it is done.  Its imports
//   (CreateDXGIFactory2_Import) are set at its start, ~13 ms before D3D11CreateDevice is hooked: a
//     game thread let through on them alone can make its D3D11 device unhooked (NieR:Automata then
//       fails with "Graphic::Startup() FAILED", 2026-12-21).  Bounded, in case that thread waits on
//         something this one holds (the loader lock)
void
SK_DXGI_WaitForBoot (DWORD dwTimeoutMs)
{
  if (ReadAcquire (&__SK_DXGI_Booted) != 1)
    return;

  SK_TLS *pTLS =
    SK_TLS_Bottom ();

  // The thread running it (its own factory calls)
  if (pTLS != nullptr && pTLS->render->d3d11->ctx_init_thread)
    return;

  const DWORD dwStart =
    SK_timeGetTime ();

  while (ReadAcquire (&__SK_DXGI_Booted) == 1)
  {
    if (SK_timeGetTime () - dwStart > dwTimeoutMs)
    {
      SK_LOGi0 (L"DXGI start-up on another thread has taken %lu ms; this thread goes on (tid=%x)",
                  dwTimeoutMs, GetCurrentThreadId ());
      return;
    }

    SK_Sleep (1);
  }

  SK_LOGi0 ( L"Waited %lu ms for the DXGI start-up on another thread (tid=%x)",
               SK_timeGetTime () - dwStart, GetCurrentThreadId () );
}

void
SK_BootDXGI (void)
{
  // Need to check for recursion thanks to Ansel
  static DWORD dwInitTid = GetCurrentThreadId ();

  // "Normal" games don't change render APIs mid-game; Talos does, but it's
  //   not normal :)
  if (SK_GetFramesDrawn () > 0)
    return;

  SK_COMPAT_CheckStreamlineSupport ();

  SK_TLS *pTLS =
    SK_TLS_Bottom ();

  if ( pTLS != nullptr &&
       pTLS->render->d3d11->ctx_init_thread )
  {
    return;
  }

  //
  // TEMP HACK: D3D11 must be enabled to hook D3D12...
  //
  if (config.apis.dxgi.d3d12.hook && (! config.apis.dxgi.d3d11.hook))
    config.apis.dxgi.d3d11.hook = true;

  if (! ( config.apis.dxgi.d3d11.hook ||
          config.apis.dxgi.d3d12.hook ))
    return;

  volatile LONG& __booted = __SK_DXGI_Booted;

  if (InterlockedCompareExchangeAcquire (&__booted, TRUE, FALSE) == FALSE)
  {
    SK_PROFILE_FIRST_CALL

    SK_DXGI_QuickHook ();

    // Establish the minimal set of APIs necessary to work as dxgi.dll
    if (SK_GetDLLRole () == DLL_ROLE::DXGI)
    {
      if (! config.apis.dxgi.d3d12.hook)
            config.apis.dxgi.d3d11.hook = true;
    }

    if (pTLS)
        pTLS->render->d3d11->ctx_init_thread = true;

    dll_log->Log (
      L"[API Detect]  <!> [    Bootstrapping DXGI (dxgi.dll)    ] <!>\t(Initialization tid=%x)",
             SK_GetCurrentThreadId ()
    );

    if (SK_GetDLLRole () & DLL_ROLE::DXGI)
    {
      // Load user-defined DLLs (Early)
      SK_RunLHIfBitness ( 64, SK_LoadEarlyImports64 (),
                              SK_LoadEarlyImports32 () );
    }

    SK_HookDXGI ();

    InterlockedIncrementRelease (&__booted);
  }

  if (dwInitTid != GetCurrentThreadId ())
    SK_Thread_SpinUntilAtomicMin (&__booted, 2);
}


//////////////////////////////////////////////////////////////////////////
//
//  OpenGL
//
//////////////////////////////////////////////////////////////////////////
void
SK_BootOpenGL (void)
{
  // Unity games tend to load OpenGL, but not use it...
  //   to avoid problems with AMD's driver beginning
  //     interop-related stuff immediately; disable OpenGL.
  if (SK_GetModuleHandleW (L"GameAssembly.dll") ||
      SK_GetModuleHandleW (L"UnityPlayer.dll"))
  {
    return;
  }

  if (SK_GetModuleHandleW (L"EOSOVH-Win64-Shipping.dll") ||
      SK_GetModuleHandleW (L"EOSOVH-Win32-Shipping.dll"))
  {
    SK_LOGi0 (L"Skipping OpenGL Initialization because the Epic Overlay is Loaded and Will Crash.");
    if (config.apis.OpenGL.hook)
    {
      SK_ImGui_WarnOnce (
        L"OpenGL render backend temporarily disabled due to Epic Overlay\r\n\r\n\t"
        L"Turn OpenGL off under Compatibility Settings | Render Backends, or disable the Epic Overlay to get rid of this message."
      );
    }
    return;
  }

  if (SK_GetCurrentGameID () == SK_GAME_ID::yuzu)
  {
    static bool          once = false;
    if (! std::exchange (once, true))
      return;
  }

  if (SK_IsInjected ())
  {
    if (SK_GetDLLRole () == DLL_ROLE::OpenGL && (! config.compatibility.init_on_separate_thread))
    {
      config.compatibility.init_on_separate_thread = true;
      return;
    }
  }

  SK_TLS *pTLS =
    SK_TLS_Bottom ();

  if ( pTLS != nullptr &&
       pTLS->render->gl->ctx_init_thread )
  {
    return;
  }

  // Establish the minimal set of APIs necessary to work as OpenGL32.dll
  if (SK_GetDLLRole () == DLL_ROLE::OpenGL)
    config.apis.OpenGL.hook = true;

  if (! config.apis.OpenGL.hook)
    return;

#ifndef SK_BUILD__INSTALLER
  static volatile LONG __booted = FALSE;

  if (InterlockedCompareExchangeAcquire (&__booted, TRUE, FALSE) == FALSE)
  {
    SK_PROFILE_FIRST_CALL

    if (pTLS)
        pTLS->render->gl->ctx_init_thread = true;

    dll_log->Log (
      L"[API Detect]  <!> [ Bootstrapping OpenGL (OpenGL32.dll) ] <!>\t(Initialization tid=%x)",
             SK_GetCurrentThreadId ()
    );




    if (SK_GetDLLRole () == DLL_ROLE::OpenGL)
    {
      // Load user-defined DLLs (Early)
      SK_RunLHIfBitness ( 64, SK_LoadEarlyImports64 (),
                              SK_LoadEarlyImports32 () );
    }

    SK_Thread_CreateEx (SK_HookGL, L"[SK] OpenGL Hook Crawler");

    InterlockedIncrementRelease (&__booted);
  }
#endif

  SK_Thread_SpinUntilAtomicMin (&__booted, 2);
}


#define VK_ENABLE_BETA_EXTENSIONS
#include "vulkan/vulkan.h"
#include "vulkan/vulkan_win32.h"

#undef VK_NV_low_latency2

static bool SK_VK_HasLowLatency  = false;
static bool SK_VK_HasLowLatency2 = false;

void SK_Reflex_SetVulkanSwapchain (VkDevice device, VkSwapchainKHR swapchain);

VkDevice       SK_Reflex_VkDevice    = 0;
VkSwapchainKHR SK_Reflex_VkSwapchain = 0;
VkSemaphore    SK_Reflex_VkSemaphore = 0;
VkInstance     SK_Reflex_VkInstance  = 0;

typedef VkResult (VKAPI_PTR *PFN_vkSetLatencySleepModeNV)(VkDevice device, VkSwapchainKHR swapchain, const VkLatencySleepModeInfoNV* pSleepModeInfo    );
typedef VkResult (VKAPI_PTR *PFN_vkLatencySleepNV)       (VkDevice device, VkSwapchainKHR swapchain, const VkLatencySleepInfoNV*     pSleepInfo        );
typedef void     (VKAPI_PTR *PFN_vkSetLatencyMarkerNV)   (VkDevice device, VkSwapchainKHR swapchain, const VkSetLatencyMarkerInfoNV* pLatencyMarkerInfo);
typedef void     (VKAPI_PTR *PFN_vkGetLatencyTimingsNV)  (VkDevice device, VkSwapchainKHR swapchain,       VkGetLatencyMarkerInfoNV* pLatencyMarkerInfo);

PFN_vkSetLatencySleepModeNV vkSetLatencySleepModeNV_Original = nullptr;
PFN_vkLatencySleepNV        vkLatencySleepNV_Original        = nullptr;
PFN_vkSetLatencyMarkerNV    vkSetLatencyMarkerNV_Original    = nullptr;
PFN_vkGetLatencyTimingsNV   vkGetLatencyTimingsNV_Original   = nullptr;

auto& SK_vkSetLatencySleepModeNV = vkSetLatencySleepModeNV_Original;
auto& SK_vkLatencySleepNV        = vkLatencySleepNV_Original;
auto& SK_vkSetLatencyMarkerNV    = vkSetLatencyMarkerNV_Original;
auto& SK_vkGetLatencyTimingsNV   = vkGetLatencyTimingsNV_Original;

PFN_vkCreateInstance                       vkCreateInstance_Original                       = nullptr;
PFN_vkCreateDevice                         vkCreateDevice_Original                         = nullptr;
PFN_vkQueueSubmit                          vkQueueSubmit_Original                          = nullptr;
PFN_vkQueueSubmit2                         vkQueueSubmit2_Original                         = nullptr;
PFN_vkBeginCommandBuffer                   vkBeginCommandBuffer_Original                   = nullptr;
PFN_vkAcquireNextImageKHR                  vkAcquireNextImageKHR_Original                  = nullptr;
PFN_vkAcquireNextImage2KHR                 vkAcquireNextImage2KHR_Original                 = nullptr;
PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties_Original = nullptr;
PFN_vkEnumerateDeviceExtensionProperties   vkEnumerateDeviceExtensionProperties_Original   = nullptr;
PFN_vkCreateSwapchainKHR                   vkCreateSwapchainKHR_Original                   = nullptr;
PFN_vkQueuePresentKHR                      vkQueuePresentKHR_Original                      = nullptr;
PFN_vkGetInstanceProcAddr                  vkGetInstanceProcAddr_SK                        = nullptr;
PFN_vkGetDeviceProcAddr                    vkGetDeviceProcAddr_SK                          = nullptr;
PFN_vkCreateSemaphore                      vkCreateSemaphore_SK                            = nullptr;
PFN_vkWaitSemaphores                       vkWaitSemaphores_SK                             = nullptr;
PFN_vkGetSemaphoreCounterValue             vkGetSemaphoreCounterValue_SK                   = nullptr;

// Read-only view of a structure in a Vulkan pNext chain
struct VkExtension {
  VkStructureType sType;
  const void*     pNext;

  VkExtension* getFirstInstanceOf (VkStructureType type)
  {
    for (VkExtension* pInstance = this     ;
                      pInstance != nullptr ;
                      pInstance =
        (VkExtension*)pInstance->pNext )
    {
      if (pInstance->sType == type)
        return pInstance;
    }

    return nullptr;
  }
};

// Changes to application-owned structures in a pNext chain that are only
//   valid for the duration of one call into the driver; the destructor (or
//     restore) puts the application's values back.
class SK_VK_ChainPatch {
public:
 ~SK_VK_ChainPatch (void) { restore (); }

  void setPtr (const void** ppField, const void* pValue)
  {
    if (count < _countof (ptrs))
    {
      ptrs [count++] = { ppField, *ppField };
                                  *ppField = pValue;
    }
  }

  void setBool (VkBool32* pField, VkBool32 value)
  {
    if (bool_count < _countof (bools))
    {
      bools [bool_count++] = { pField, *pField };
                                       *pField = value;
    }
  }

  // Removes the first structure of the given type that follows pHead; pHead
  //   itself is expected to be SK's own copy of the base structure.
  bool unlink (VkExtension* pHead, VkStructureType type)
  {
    for (VkExtension* pPrev = pHead    ;
                      pPrev != nullptr &&
                      pPrev->pNext != nullptr ;
                      pPrev = (VkExtension *)pPrev->pNext)
    {
      auto pNode =
        (const VkExtension *)pPrev->pNext;

      if (pNode->sType == type)
      {
        if (pPrev == pHead)
          pHead->pNext = pNode->pNext; // SK's own copy, nothing to restore
        else
          setPtr (&pPrev->pNext, pNode->pNext);

        return true;
      }
    }

    return false;
  }

  void restore (void)
  {
    while (     count > 0) { auto& p = ptrs  [--count];      *p.first = p.second; }
    while (bool_count > 0) { auto& b = bools [--bool_count]; *b.first = b.second; }
  }

private:
  std::pair <const void**, const void*> ptrs  [4] = { };
  std::pair <VkBool32*,    VkBool32>    bools [4] = { };
  size_t                                count      = 0;
  size_t                                bool_count = 0;
};

// Device extensions and features that were actually enabled on a VkDevice,
//   SK may only chain the structures belonging to these when they are.
struct SK_VK_DeviceState {
  bool low_latency2 = false; // VK_NV_low_latency2
  bool present_id   = false; // VK_KHR_present_id + presentId feature
  bool timeline     = false; // timelineSemaphore feature
  bool fse          = false; // VK_EXT_full_screen_exclusive
};

// The instance has what VK_EXT_full_screen_exclusive needs on the device:
//   VK_KHR_surface, VK_KHR_get_surface_capabilities2 and physical device
//     properties2 (Vulkan 1.1 or VK_KHR_get_physical_device_properties2).
static bool SK_VK_InstanceSupportsFSE = false;

static SRWLOCK                                          SK_VK_DeviceStateLock = SRWLOCK_INIT;
static std::unordered_map <VkDevice, SK_VK_DeviceState> SK_VK_DeviceStates;

static void
SK_VK_SetDeviceState (VkDevice device, const SK_VK_DeviceState& state)
{
  AcquireSRWLockExclusive (&SK_VK_DeviceStateLock);
  SK_VK_DeviceStates [device] = state;
  ReleaseSRWLockExclusive (&SK_VK_DeviceStateLock);
}

// Devices that were not created through SK's hook report nothing enabled
static SK_VK_DeviceState
SK_VK_GetDeviceState (VkDevice device)
{
  SK_VK_DeviceState state;

  AcquireSRWLockShared (&SK_VK_DeviceStateLock);
  if (const auto it  = SK_VK_DeviceStates.find (device);
                 it != SK_VK_DeviceStates.cend ())
    state = it->second;
  ReleaseSRWLockShared (&SK_VK_DeviceStateLock);

  return state;
}

// Set once the game supplies its own VkPresentIdKHR; submissions are then
//   tagged with the id the game's next present is expected to use.
static volatile LONG     SK_VK_GameUsesPresentIds  = FALSE;
static volatile uint64_t SK_VK_LastNativePresentId = 0;

// Id of the last present SK instrumented. VkPresentIdKHR requires the ids
//   sent for a swapchain to be strictly increasing, which SK_GetFramesDrawn
//     is not (it does not advance on every Vulkan present).
static volatile uint64_t SK_VK_LastPresentId       = 0;

// The id of the present that the work currently being recorded or submitted
//   belongs to (i.e. the next one).
static uint64_t
SK_VK_GetSubmissionPresentId (void)
{
  if (ReadAcquire (&SK_VK_GameUsesPresentIds) != FALSE)
    return ReadULong64Acquire (&SK_VK_LastNativePresentId) + 1;

  // No Man's Sky is thoroughly broken if we use SK_VK_LastPresentId
  if (config.render.vk.use_dxgi_present_ids)
  {
    return SK_GetFramesDrawn ();
  }

  return ReadULong64Acquire (&SK_VK_LastPresentId) + 1;
}

VkResult
VKAPI_CALL
SK_VK_EnumerateInstanceExtensionProperties (
    const char*            pLayerName,
    uint32_t*              pPropertyCount,
    VkExtensionProperties* pProperties )
{
  SK_LOG_FIRST_CALL

  const auto result =
    vkEnumerateInstanceExtensionProperties_Original (
            pLayerName, pPropertyCount, pProperties );

  return result;
}

VkResult
VKAPI_CALL
SK_VK_EnumerateDeviceExtensionProperties (
    VkPhysicalDevice       physicalDevice,
    const char*            pLayerName,
    uint32_t*              pPropertyCount,
    VkExtensionProperties* pProperties )
{
  SK_LOG_FIRST_CALL

  const auto result =
    vkEnumerateDeviceExtensionProperties_Original (
      physicalDevice, pLayerName, pPropertyCount,
                                  pProperties );

  if (result == VK_SUCCESS && pProperties != nullptr)
  {
    for ( UINT i = 0 ; i < *pPropertyCount ; ++i )
    {
      auto property =
        &pProperties [i];

      if ((! SK_VK_HasLowLatency2) &&
          (! strcmp (property->extensionName, VK_NV_LOW_LATENCY_2_EXTENSION_NAME)))
      {
        SK_VK_HasLowLatency2 = true;
      }

      if ((! SK_VK_HasLowLatency) &&
          (! strcmp (property->extensionName, VK_NV_LOW_LATENCY_EXTENSION_NAME)))
      {
        SK_VK_HasLowLatency = true;
      }

      if (! config.nvidia.dlss.allow_flip_metering)
      {
        // Erase this extension by moving the last extension into its place...
        if (strcmp (property->extensionName, "VK_NV_present_metering") == 0)
        {
          *property = pProperties [--(*pPropertyCount)];

          // The extension that was just moved here has not been checked yet
          --i;

          SK_RunOnce (
            SK_LOGi0 (
              L"Vulkan Extension: VK_NV_present_metering disabled in call to "
              L"vkEnumerateDeviceExtensionProperties (...)"
            )
          );
        }
      }
    }
  }

  return result;
}

void SK_VK_HookFirstDevice (VkDevice device);

VkResult
VKAPI_CALL
vkAcquireNextImageKHR_Detour (
  VkDevice       device,
  VkSwapchainKHR swapchain,
  uint64_t       timeout,
  VkSemaphore    semaphore,
  VkFence        fence,
  uint32_t*      pImageIndex )
{
  SK_LOG_FIRST_CALL

  auto result =
    vkAcquireNextImageKHR_Original (
      device, swapchain, timeout,
       semaphore, fence, pImageIndex
    );

  if (result == VK_SUCCESS)
    SK_VK_HookFirstDevice (device);

  return result;
}

VkResult
VKAPI_CALL
vkAcquireNextImage2KHR_Detour (
  VkDevice                         device,
  const VkAcquireNextImageInfoKHR* pAcquireInfo,
  uint32_t*                        pImageIndex )
{
  SK_LOG_FIRST_CALL

  auto result =
    vkAcquireNextImage2KHR_Original (
      device, pAcquireInfo, pImageIndex
    );

  if (result == VK_SUCCESS)
    SK_VK_HookFirstDevice (device);

  return result;
}

VkResult
SK_VK_CreateDevice (
        VkPhysicalDevice       physicalDevice,
  const VkDeviceCreateInfo*    pCreateInfo,
  const VkAllocationCallbacks* pAllocator,
        VkDevice*              pDevice )
{
  if (sk::NVAPI::nv_hardware)
  {
    if (config.apis.NvAPI.vulkan_bridge == SK_NoPreference && !SK_NvAPI_GetVulkanBridgeState ())
    {
      const auto ret = config.apis.d3d9.native_dxvk == SK_Enabled
      ? IDYES
      : SK_MessageBox (
          L"Enable Special K VulkanBridge?\r\n\r\n\t(Required for some Vulkan games)",
          L"Game is Using Native Vulkan", MB_YESNOCANCEL | MB_ICONQUESTION
        );

      if (ret == IDYES)
      {
        config.apis.NvAPI.vulkan_bridge = SK_Enabled;

        if (! SK_NvAPI_GetVulkanBridgeState ())
        {
          config.utility.save_async   (    );
          SK_NvAPI_EnableVulkanBridge (TRUE);
          SK_RestartGame              (    );
        }
      }

      else if (ret == IDNO)
      {
        config.apis.NvAPI.vulkan_bridge = SK_Disabled;
        config.utility.save_async ();

        if (SK_NvAPI_GetVulkanBridgeState ())
        {
          SK_RestartGame ();
        }
      }
    }
  }

  SK_LOG_FIRST_CALL

  if (pCreateInfo == nullptr)
    return vkCreateDevice_Original (physicalDevice, pCreateInfo, pAllocator, pDevice);

  auto _HasName = [](const std::vector <const char*>& names, const char* name)
  {
    return std::any_of (names.cbegin (), names.cend (),
      [&](const char* n) { return n != nullptr && strcmp (n, name) == 0; });
  };

  const std::vector <const char*> app_extns (
    pCreateInfo->ppEnabledExtensionNames,
    pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount
  );

  // Only ask for extensions the device supports, so that adding SK's
  //   extensions does not make device creation fail.
  std::vector <const char*>           supported_extns;
  std::vector <VkExtensionProperties> supported_props;

  auto vkEnumerateDeviceExtensionProperties_SK =
    vkEnumerateDeviceExtensionProperties_Original != nullptr ?
    vkEnumerateDeviceExtensionProperties_Original            :
    (PFN_vkEnumerateDeviceExtensionProperties)vkGetInstanceProcAddr_SK (
           SK_Reflex_VkInstance, "vkEnumerateDeviceExtensionProperties" );

  uint32_t                                                                       prop_count = 0;
  if ( vkEnumerateDeviceExtensionProperties_SK != nullptr &&
       vkEnumerateDeviceExtensionProperties_SK (physicalDevice, nullptr, &prop_count, nullptr) == VK_SUCCESS )
  {
    supported_props.resize (prop_count);

    if ( VK_SUCCESS ==
           vkEnumerateDeviceExtensionProperties_SK (physicalDevice, nullptr, &prop_count, supported_props.data ()) )
    {
      supported_props.resize (prop_count);

      for ( const auto& prop : supported_props )
        supported_extns.push_back (prop.extensionName);
    }
  }

  std::vector <const char*> extns (app_extns);

  auto _EnableExtension = [&](const char* name) -> bool
  {
    if (_HasName (app_extns, name)) return true;
    if (_HasName (extns,     name)) return true;

    if (! _HasName (supported_extns, name))
      return false;

    extns.push_back (name);
    return true;
  };

  // Which of the features SK needs does the device support?
  VkPhysicalDeviceTimelineSemaphoreFeatures
    timeline_support                     = { };
    timeline_support.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
  VkPhysicalDevicePresentIdFeaturesKHR
    present_id_support                   = { };
    present_id_support.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
    present_id_support.pNext             = &timeline_support;
  VkPhysicalDeviceFeatures2
    features2                            = { };
    features2.sType                      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext                      = &present_id_support;

  auto vkGetPhysicalDeviceFeatures2_SK =
    (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkGetPhysicalDeviceFeatures2");
  if (vkGetPhysicalDeviceFeatures2_SK == nullptr)
      vkGetPhysicalDeviceFeatures2_SK =
    (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkGetPhysicalDeviceFeatures2KHR");

  if (vkGetPhysicalDeviceFeatures2_SK != nullptr)
      vkGetPhysicalDeviceFeatures2_SK (physicalDevice, &features2);
  else
  { // Can't ask; vkCreateDevice fails if they are not supported, and
    //   the fallback below then creates the device as the game asked.
    timeline_support.timelineSemaphore = VK_TRUE;
    present_id_support.presentId       = VK_TRUE;
  }

  VkDeviceCreateInfo _CreateInfo = *pCreateInfo;
  SK_VK_ChainPatch   chain_patch;

  // Turns a VkBool32 device feature on in the create info; reuses the game's
  //   structure if it chained one (duplicate sTypes are not allowed).
  auto _EnableFeature = [&]( VkStructureType type, size_t offset,
                             VkExtension*    pOwnStruct,
                             VkStructureType alt_type   = VK_STRUCTURE_TYPE_MAX_ENUM,
                             size_t          alt_offset = 0 ) -> bool
  {
    auto pBase = (VkExtension *)&_CreateInfo;

    VkExtension* pExisting =                                          pBase->getFirstInstanceOf (type);
    if (        pExisting == nullptr && alt_type != VK_STRUCTURE_TYPE_MAX_ENUM)
    {           pExisting =                                           pBase->getFirstInstanceOf (alt_type);
      if (      pExisting != nullptr) offset = alt_offset;
    }

    if (pExisting != nullptr)
    {
      auto pFeature =
        (VkBool32 *)((uint8_t *)pExisting + offset);

      if (*pFeature == VK_TRUE)
        return true;

      chain_patch.setBool (pFeature, VK_TRUE);
      return true;
    }

    pOwnStruct->pNext  = _CreateInfo.pNext;
    _CreateInfo.pNext  = pOwnStruct;

    return true;
  };

  VkPhysicalDevicePresentIdFeaturesKHR
    present_id_features                   = { };
    present_id_features.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
    present_id_features.presentId         = VK_TRUE;
  VkPhysicalDeviceTimelineSemaphoreFeatures
    timeline_features                     = { };
    timeline_features.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    timeline_features.timelineSemaphore   = VK_TRUE;

  SK_VK_DeviceState state;

  const bool swapchain =
    _EnableExtension (VK_KHR_SWAPCHAIN_EXTENSION_NAME);

  // VkPhysicalDeviceVulkan12Features may already be in the chain, in which
  //   case VkPhysicalDeviceTimelineSemaphoreFeatures must not be added.
  state.timeline =
    timeline_support.timelineSemaphore                          &&
    _EnableExtension (VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME) &&
    _EnableFeature   (VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
              offsetof (VkPhysicalDeviceVulkan12Features,          timelineSemaphore),
                        (VkExtension *)&timeline_features,
                      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
              offsetof (VkPhysicalDeviceTimelineSemaphoreFeatures, timelineSemaphore));

  state.present_id =
    swapchain && present_id_support.presentId                   &&
    _EnableExtension (VK_KHR_PRESENT_ID_EXTENSION_NAME)         &&
    _EnableFeature   (VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR,
              offsetof (VkPhysicalDevicePresentIdFeaturesKHR, presentId),
                        (VkExtension *)&present_id_features);

  // VK_NV_low_latency2 requires VK_KHR_present_id and timeline semaphores
  state.low_latency2 =
    state.present_id && state.timeline &&
    _EnableExtension (VK_NV_LOW_LATENCY_2_EXTENSION_NAME);

  // SK disallows Fullscreen Exclusive through this extension; SK_VK_CreateInstance
  //   added the instance extensions it depends on if the game did not.
  state.fse =
    _HasName (app_extns, VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME) ||
    ( swapchain && SK_VK_InstanceSupportsFSE &&
      _EnableExtension (VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME) );

  _CreateInfo.ppEnabledExtensionNames =                         extns.data ();
  _CreateInfo.enabledExtensionCount   = static_cast <uint32_t> (extns.size ());

  auto result =
    vkCreateDevice_Original (physicalDevice, &_CreateInfo, pAllocator, pDevice);

  chain_patch.restore ();

  if (VK_SUCCESS != result)
  {
    SK_LOGi0 (
      L"vkCreateDevice (...) failed with SK's extensions (%d), retrying with "
      L"the game's create info...", result );

    result =
      vkCreateDevice_Original (physicalDevice, pCreateInfo, pAllocator, pDevice);

    // Only what the game enabled on its own is available now
    auto pBase =
      (VkExtension *)pCreateInfo;

    auto pPresentId = (const VkPhysicalDevicePresentIdFeaturesKHR *)
      pBase->getFirstInstanceOf (VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR);
    auto pVk12      = (const VkPhysicalDeviceVulkan12Features *)
      pBase->getFirstInstanceOf (VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    auto pTimeline  = (const VkPhysicalDeviceTimelineSemaphoreFeatures *)
      pBase->getFirstInstanceOf (VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES);

    state.present_id =
      _HasName (app_extns, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
          pPresentId != nullptr && pPresentId->presentId == VK_TRUE;
    state.timeline =
      (pVk12     != nullptr && pVk12->timelineSemaphore     == VK_TRUE) ||
      (pTimeline != nullptr && pTimeline->timelineSemaphore == VK_TRUE);
    state.low_latency2 =
      _HasName (app_extns, VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
    state.fse =
      _HasName (app_extns, VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME);
  }

  if (VK_SUCCESS == result)
  {
    SK_LOGi0 (
      L"Vulkan Device Features: VK_NV_low_latency2=%d, presentId=%d, "
      L"timelineSemaphore=%d, VK_EXT_full_screen_exclusive=%d",
        state.low_latency2, state.present_id,
        state.timeline,     state.fse );

    SK_VK_SetDeviceState (*pDevice, state);

    SK_Reflex_VkDevice  =  *pDevice;
    SK_VK_HookFirstDevice (*pDevice);
  }

  return result;
}

VkResult
VKAPI_CALL
SK_VK_CreateSwapchainKHR (
            VkDevice                   device,
      const VkSwapchainCreateInfoKHR*  pCreateInfo,
      const VkAllocationCallbacks*     pAllocator,
    VkSwapchainKHR*                    pSwapchain )
{
  SK_LOG_FIRST_CALL

  if (pCreateInfo == nullptr)
    return vkCreateSwapchainKHR_Original (device, pCreateInfo, pAllocator, pSwapchain);

  const auto dev_state =
    SK_VK_GetDeviceState (device);

  VkSwapchainLatencyCreateInfoNV
    reflex_info                   = { };
    reflex_info.sType             = VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV;
    reflex_info.latencyModeEnable = TRUE;
  VkSurfaceFullScreenExclusiveInfoEXT
    fse_info                      = { };
    fse_info.sType                = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
    fse_info.fullScreenExclusive  = VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;

  auto _CreateInfoCopy = *pCreateInfo;
  auto pBaseStruct     = (VkExtension *)&_CreateInfoCopy;

  SK_VK_ChainPatch chain_patch;

  // VkSurfaceFullScreenExclusiveInfoEXT may only be chained when the game
  //   enabled VK_EXT_full_screen_exclusive on the device.
  if (dev_state.fse)
  {
    if (auto pGameFSE = (VkSurfaceFullScreenExclusiveInfoEXT *)
          pBaseStruct->getFirstInstanceOf (VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT))
    {
      const wchar_t* wszFullscreenExclusive = L"";

      switch (pGameFSE->fullScreenExclusive)
      {
        case VK_FULL_SCREEN_EXCLUSIVE_DEFAULT_EXT:                wszFullscreenExclusive = L"Default";                break;
        case VK_FULL_SCREEN_EXCLUSIVE_ALLOWED_EXT:                wszFullscreenExclusive = L"Allowed";                break;
        case VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT:             wszFullscreenExclusive = L"Disallowed";             break;
        case VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT: wszFullscreenExclusive = L"Application Controlled"; break;
        default:                                                  wszFullscreenExclusive = L"Other";                  break;
      }

      if (pGameFSE->fullScreenExclusive == VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT)
      {
        SK_LOG0 (
          ( L"Game Explicitly Disabled Fullscreen Exclusive Mode; no action necessary." ),
            L" VulkanIK "
        );
      }

      else
      {
        SK_LOG0 (
          ( L"Disabling Fullscreen Exclusive (overriding %ws)", wszFullscreenExclusive ),
            L" VulkanIK "
        );

               fse_info.pNext = const_cast <void *> (_CreateInfoCopy.pNext);
        _CreateInfoCopy.pNext =       &fse_info;
      }
    }

    else
    {
      SK_LOG0 (
        ( L"Disabling Fullscreen Exclusive" ),
          L" VulkanIK "
      );

             fse_info.pNext = const_cast <void *> (_CreateInfoCopy.pNext);
      _CreateInfoCopy.pNext =       &fse_info;
    }
  }

  else
  {
    SK_LOG0 (
      ( L"Unable to Disable Fullscreen Exclusive !!" ),
        L" VulkanIK "
    );
  }

  const wchar_t* wszPresentMode = L"";

  switch (_CreateInfoCopy.presentMode)
  {
    case VK_PRESENT_MODE_IMMEDIATE_KHR:    wszPresentMode = L"Immediate";    break;
    case VK_PRESENT_MODE_MAILBOX_KHR:      wszPresentMode = L"Mailbox";      break;
    case VK_PRESENT_MODE_FIFO_KHR:         wszPresentMode = L"FIFO";         break;
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: wszPresentMode = L"FIFO Relaxed"; break;
    default:
      wszPresentMode = L"Other";
      break;
  }

  SK_LOGi0 ("Requested Vulkan Present Mode: %ws", wszPresentMode);

  if (config.render.framerate.present_interval == 0)
  {
    if (config.render.dxgi.allow_tearing)
      _CreateInfoCopy.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else
      _CreateInfoCopy.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
  }

  if (config.render.framerate.present_interval >= 1)
  { // xxx: Does not handle 1/2, 1/3 or 1/4 refresh vsync
    _CreateInfoCopy.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  }

  if (config.render.framerate.force_vk_mailbox)
  {
    _CreateInfoCopy.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
  }

  else if (config.render.framerate.force_vk_adaptive)
  {
    _CreateInfoCopy.presentMode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
  }

  if (_CreateInfoCopy.presentMode != pCreateInfo->presentMode)
  {
    switch (_CreateInfoCopy.presentMode)
    {
      case VK_PRESENT_MODE_IMMEDIATE_KHR:    wszPresentMode = L"Immediate";    break;
      case VK_PRESENT_MODE_MAILBOX_KHR:      wszPresentMode = L"Mailbox";      break;
      case VK_PRESENT_MODE_FIFO_KHR:         wszPresentMode = L"FIFO";         break;
      case VK_PRESENT_MODE_FIFO_RELAXED_KHR: wszPresentMode = L"FIFO Relaxed"; break;
      default:
        wszPresentMode = L"Other";
        break;
    }

    SK_LOGi0 ("Vulkan Present Mode Override: %ws", wszPresentMode);
  }

  bool latency_mode_enabled = false;

  if (SK_VK_HasLowLatency2)
  {
    SK_VK_HookFirstDevice (device);

    // VkSwapchainLatencyCreateInfoNV is only valid when VK_NV_low_latency2
    //   was enabled on the device.
    if (dev_state.low_latency2)
    {
      SK_LOGi0 (L"Enabling VK_NV_low_latency2...");

      if (auto pGameReflexInfo = (VkSwapchainLatencyCreateInfoNV *)
            pBaseStruct->getFirstInstanceOf (VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV))
      {
        if (pGameReflexInfo->latencyModeEnable != VK_TRUE)
          chain_patch.setBool (&pGameReflexInfo->latencyModeEnable, VK_TRUE);
      }

      else
      {
              reflex_info.pNext = const_cast <void *> (_CreateInfoCopy.pNext);
        _CreateInfoCopy.pNext   =    &reflex_info;
      }

      latency_mode_enabled = true;
    }
  }

  auto ret =
    vkCreateSwapchainKHR_Original (device, &_CreateInfoCopy, pAllocator, pSwapchain);

  chain_patch.restore ();

  if (SUCCEEDED (ret))
  {
    const bool new_swapchain =
      (*pSwapchain != SK_Reflex_VkSwapchain);

    if (new_swapchain)
    {
      SK_Reflex_VkDevice    =      device;
      SK_Reflex_VkSwapchain = *pSwapchain;
    }

    // SK's Reflex sleep signals a timeline semaphore, which is only valid
    //   with the timelineSemaphore feature enabled.
    if (new_swapchain && dev_state.timeline)
    {

      VkSemaphoreCreateInfo
        create_info       = {                                     };
        create_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

      VkSemaphoreTypeCreateInfo
        create_type_info               = {                                          };
        create_type_info.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        create_type_info.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        create_type_info.initialValue  = 0;

      create_info.pNext = &create_type_info;

           vkCreateSemaphore_SK =
      (PFN_vkCreateSemaphore)vkGetDeviceProcAddr_SK          (device, "vkCreateSemaphore"         );
           vkWaitSemaphores_SK =
      (PFN_vkWaitSemaphores)vkGetDeviceProcAddr_SK           (device, "vkWaitSemaphores"          );
           vkGetSemaphoreCounterValue_SK =
      (PFN_vkGetSemaphoreCounterValue)vkGetDeviceProcAddr_SK (device, "vkGetSemaphoreCounterValue");

      // Devices created for Vulkan 1.0/1.1 only expose timeline semaphores through
      //   VK_KHR_timeline_semaphore (which SK enables), so the core 1.2 names
      //     resolve to nullptr and SK's Reflex sleep would never run.
      if ( vkWaitSemaphores_SK == nullptr)
           vkWaitSemaphores_SK =
      (PFN_vkWaitSemaphores)vkGetDeviceProcAddr_SK           (device, "vkWaitSemaphoresKHR"          );
      if ( vkGetSemaphoreCounterValue_SK == nullptr)
           vkGetSemaphoreCounterValue_SK =
      (PFN_vkGetSemaphoreCounterValue)vkGetDeviceProcAddr_SK (device, "vkGetSemaphoreCounterValueKHR");

      vkCreateSemaphore_SK (device, &create_info, nullptr, &SK_Reflex_VkSemaphore);
    }

    else if (new_swapchain)
    {
      // A semaphore from another device can't be used with this swapchain
      SK_Reflex_VkSemaphore = 0;
    }

    if (latency_mode_enabled)
    {
      config.nvidia.reflex.vulkan_supported = true;
    }
  }

  else
  {
    ret =
      vkCreateSwapchainKHR_Original (device, pCreateInfo, pAllocator, pSwapchain);  
  }

  return ret;
}

void
SK_VK_SetLatencyMarker (VkSetLatencyMarkerInfoNV& marker, VkLatencyMarkerNV type);

static volatile uint64_t renderbatch_frame = 0;

VkResult
VKAPI_CALL
SK_VK_BeginCommandBuffer (
  VkCommandBuffer                 commandBuffer,
  const VkCommandBufferBeginInfo* pBeginInfo)
{
  if (SK_VK_HasLowLatency2)
  {
    static bool bUseOldReflex =
      SK_IsModuleLoaded (L"NvLowLatencyVk.dll");

    if (! bUseOldReflex)
    {
      const auto frame_id =
        SK_VK_GetSubmissionPresentId ();

      auto last_batched_frame =
        ReadULong64Acquire (&renderbatch_frame);

      if (last_batched_frame < frame_id)
      {
        if (InterlockedCompareExchange (&renderbatch_frame, frame_id, last_batched_frame) == last_batched_frame)
        {
          VkSetLatencyMarkerInfoNV
          marker           = {                                          };
          marker.sType     = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV;
          marker.presentID = frame_id;
          marker.marker    = VK_LATENCY_MARKER_SIMULATION_START_NV;

          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_END_NV);
          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
        }
      }
    }
  }

  return
    vkBeginCommandBuffer_Original (commandBuffer, pBeginInfo);
}

// VkLatencySubmissionPresentIdNV extends VkSubmitInfo / VkSubmitInfo2 (not
//   VkPresentInfoKHR); tag each submission that has none with the id of the
//     present it belongs to. Returns nullptr if pSubmits can be used as-is.
template <typename _SubmitInfo>
static const _SubmitInfo*
SK_VK_TagSubmissionsWithPresentId (uint32_t submitCount, const _SubmitInfo* pSubmits)
{
  if (submitCount == 0 || pSubmits == nullptr)
    return nullptr;

  if (! SK_VK_HasLowLatency2 || config.nvidia.reflex.native)
    return nullptr; // A game using Reflex tags its own submissions

  static bool bUseOldReflex =
    SK_IsModuleLoaded (L"NvLowLatencyVk.dll");

  if (bUseOldReflex || ! SK_VK_GetDeviceState (SK_Reflex_VkDevice).low_latency2)
    return nullptr;

  thread_local std::vector <_SubmitInfo>                    submits;
  thread_local std::vector <VkLatencySubmissionPresentIdNV> present_ids;

  submits.assign     (pSubmits, pSubmits + submitCount);
  present_ids.resize (submitCount);

  const uint64_t id =
    SK_VK_GetSubmissionPresentId ();

  for ( uint32_t i = 0 ; i < submitCount ; ++i )
  {
    if (((VkExtension *)&pSubmits [i])->getFirstInstanceOf (VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV) != nullptr)
      continue;

    auto& present_id =
      present_ids [i];

    present_id           = {                                                };
    present_id.sType     = VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV;
    present_id.presentID = id;
    present_id.pNext     = const_cast <void *> (submits [i].pNext);
    submits [i].pNext    = &present_id;
  }

  return submits.data ();
}

VkResult
VKAPI_CALL
SK_VK_QueueSubmit2 (
  VkQueue              queue,
  uint32_t             submitCount,
  const VkSubmitInfo2* pSubmits,
  VkFence              fence )
{
  if (SK_VK_HasLowLatency2)
  {
    static bool bUseOldReflex =
      SK_IsModuleLoaded (L"NvLowLatencyVk.dll");

    if (! bUseOldReflex)
    {
      const auto frame_id =
        SK_VK_GetSubmissionPresentId ();

      auto last_batched_frame =
        ReadULong64Acquire (&renderbatch_frame);

      if (last_batched_frame < frame_id)
      {
        if (InterlockedCompareExchange (&renderbatch_frame, frame_id, last_batched_frame) == last_batched_frame)
        {
          VkSetLatencyMarkerInfoNV
          marker           = {                                          };
          marker.sType     = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV;
          marker.presentID = frame_id;
          marker.marker    = VK_LATENCY_MARKER_SIMULATION_START_NV;

          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_END_NV);
          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
        }
      }
    }
  }

  if (auto pTaggedSubmits = SK_VK_TagSubmissionsWithPresentId (submitCount, pSubmits))
    return vkQueueSubmit2_Original (queue, submitCount, pTaggedSubmits, fence);

  return
    vkQueueSubmit2_Original (queue, submitCount, pSubmits, fence);
}

VkResult
VKAPI_CALL
SK_VK_QueueSubmit (
  VkQueue             queue,
  uint32_t            submitCount,
  const VkSubmitInfo* pSubmits,
  VkFence             fence )
{
  if (SK_VK_HasLowLatency2)
  {
    static bool bUseOldReflex =
      SK_IsModuleLoaded (L"NvLowLatencyVk.dll");

    if (! bUseOldReflex)
    {
      const auto frame_id =
        SK_VK_GetSubmissionPresentId ();

      auto last_batched_frame =
        ReadULong64Acquire (&renderbatch_frame);

      if (last_batched_frame < frame_id)
      {
        if (InterlockedCompareExchange (&renderbatch_frame, frame_id, last_batched_frame) == last_batched_frame)
        {
          VkSetLatencyMarkerInfoNV
          marker           = {                                          };
          marker.sType     = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV;
          marker.presentID = frame_id;
          marker.marker    = VK_LATENCY_MARKER_SIMULATION_START_NV;

          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_END_NV);
          SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
        }
      }
    }
  }

  if (auto pTaggedSubmits = SK_VK_TagSubmissionsWithPresentId (submitCount, pSubmits))
    return vkQueueSubmit_Original (queue, submitCount, pTaggedSubmits, fence);

  return
    vkQueueSubmit_Original (queue, submitCount, pSubmits, fence);
}

#include <SpecialK/render/dxgi/dxgi_swapchain.h>

void
SK_Reflex_WaitOnSemaphore (VkDevice device, VkSemaphore semaphore, uint64_t value)
{
  // Reflex implementation is no longer broken, we should not be waiting on the game's semaphore.
  if (SK_IsCurrentGame (SK_GAME_ID::DOOMTheDarkAges) || SK_IsCurrentGame (SK_GAME_ID::ArknightsEndfield))
  {
    return;
  }

  if (SK_DXGI_SwapChainDestroyedRecently ())
    return;

  if (! vkGetSemaphoreCounterValue_SK)
    return;

  VkSemaphoreWaitInfo
    sem_wait_info                = {                                   };
    sem_wait_info.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    sem_wait_info.pSemaphores    = &semaphore;
    sem_wait_info.semaphoreCount = 1;
    sem_wait_info.pValues        = &value;

  uint64_t                                           semaphore_val = UINT64_MAX;
  vkGetSemaphoreCounterValue_SK (device, semaphore, &semaphore_val);

  if (semaphore_val < value)
  {
    // After 100 ms, give up.
    auto result =
      vkWaitSemaphores_SK (device, &sem_wait_info, 100000000);

    if (result == VK_TIMEOUT)
    {
      SK_LOGi0 (L"Timeout while waiting (100 ms) for Reflex semaphore.");
      config.nvidia.reflex.use_limiter = false;
    }
  }
}

VkResult
VKAPI_CALL
SK_VK_QueuePresentKHR (VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
{
  SK_LOG_FIRST_CALL

  // Presenting to more than one swapchain at once is legal, but SK's Reflex
  //   code only tracks one swapchain; pass these through as they are.
  if (pPresentInfo == nullptr || pPresentInfo->swapchainCount != 1)
  {
    SK_RunOnce (
      SK_LOGi0 (L"Not instrumenting a present to %d swapchains",
                  pPresentInfo != nullptr ? pPresentInfo->swapchainCount : 0)
    );

    return
      vkQueuePresentKHR_Original (queue, pPresentInfo);
  }

  // Never change the game's VkPresentInfoKHR, SK's structures go in a copy
  VkPresentInfoKHR present_info = *pPresentInfo;
  auto             pBaseStruct  = (VkExtension *)&present_info;
  SK_VK_ChainPatch chain_patch;

  uint64_t id = SK_VK_GetSubmissionPresentId ();

  auto pNativePresentId = (const VkPresentIdKHR *)
    pBaseStruct->getFirstInstanceOf (VK_STRUCTURE_TYPE_PRESENT_ID_KHR);

  if (pNativePresentId != nullptr && pNativePresentId->pPresentIds != nullptr
                                  && pNativePresentId->pPresentIds [0] != 0)
  {
    id =
      pNativePresentId->pPresentIds [0];

    WriteULong64Release (&SK_VK_LastNativePresentId, id);
    WriteRelease        (&SK_VK_GameUsesPresentIds,  TRUE);

    SK_RunOnce (
      SK_LOGi0 (L"Game provided a native present id (%llu)", id)
    );
  }

  static bool bUseOldReflex =
    SK_IsModuleLoaded (L"NvLowLatencyVk.dll");

  VkSetLatencyMarkerInfoNV
    marker           = {                                          };
    marker.sType     = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV;
    marker.presentID = id;
    marker.marker    = VK_LATENCY_MARKER_SIMULATION_START_NV;

  // Take VkSetPresentConfigNV out of the chain for this call (instead of
  //   changing its sType); the game's chain is restored afterwards.
  if (auto pPresentConfigNV = (const VkSetPresentConfigNV *)
        pBaseStruct->getFirstInstanceOf (VK_STRUCTURE_TYPE_SET_PRESENT_CONFIG_NV))
  {
    SK_RunOnce (
      SK_LOGi0 (L"Ignoring VkSetPresentConfigNV w/ numFramesPerBatch=%d", pPresentConfigNV->numFramesPerBatch)
    );

    chain_patch.unlink (pBaseStruct, VK_STRUCTURE_TYPE_SET_PRESENT_CONFIG_NV);
  }

  VkPresentIdKHR
    present_id                = {                              };
    present_id.sType          = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
    present_id.swapchainCount = 1;
    present_id.pPresentIds    = &id;

  if ((! bUseOldReflex) && SK_VK_HasLowLatency2)
  {
    // Use the game's VkPresentIdKHR if it has one, a second one is invalid,
    //   and only add SK's when the presentId feature is enabled.
    if (pNativePresentId == nullptr && SK_VK_GetDeviceState (SK_Reflex_VkDevice).present_id)
    {
         present_id.pNext = present_info.pNext;
      present_info.pNext  = &present_id;
    }

    if (id == 0) {
      SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_START_NV);
    }

    if (ReadULong64Acquire (&renderbatch_frame) != id)
    {
      SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_END_NV);
      SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
    }

    SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV);
    SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_PRESENT_START_NV);
  }

  auto ret =
    vkQueuePresentKHR_Original (queue, &present_info);

  chain_patch.restore ();

  // The next present gets a new id, whether or not this one succeeded
  if (pNativePresentId == nullptr)
    WriteULong64Release (&SK_VK_LastPresentId, id);

  if (bUseOldReflex)
    return ret;

  if (SK_VK_HasLowLatency2)
  {
    SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_PRESENT_END_NV);
  }

  if (VK_SUCCESS == ret && vkLatencySleepNV_Original     != nullptr &&
                           vkWaitSemaphores_SK           != nullptr &&
                           vkGetSemaphoreCounterValue_SK != nullptr && SK_Reflex_VkSemaphore != 0)
  {
    if (SK_VK_HasLowLatency2)
    {
      uint64_t semaphore_val = 0;

      VkLatencySleepModeInfoNV
        sleep_mode_info                 = {                                          };
        sleep_mode_info.sType           = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV;
        sleep_mode_info.lowLatencyMode  = config.nvidia.reflex.low_latency       ? 1 : 0;
        sleep_mode_info.lowLatencyBoost = config.nvidia.reflex.low_latency_boost ? 1 : 0;

      sleep_mode_info.minimumIntervalUs =
        SK_Reflex_CalculateSleepMinIntervalForVulkan (config.nvidia.reflex.low_latency);

      vkSetLatencySleepModeNV_Original (SK_Reflex_VkDevice, SK_Reflex_VkSwapchain, &sleep_mode_info);
      vkGetSemaphoreCounterValue_SK    (SK_Reflex_VkDevice, SK_Reflex_VkSemaphore, &semaphore_val  );

      semaphore_val++;

      VkLatencySleepInfoNV
        lat_info                 = {                                     };
        lat_info.sType           = VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV;
        lat_info.signalSemaphore = SK_Reflex_VkSemaphore;
        lat_info.value           = semaphore_val;

      if (VK_SUCCESS == vkLatencySleepNV_Original (SK_Reflex_VkDevice, SK_Reflex_VkSwapchain, &lat_info))
      {
        auto& rb =
          SK_GetCurrentRenderBackend ();
          
        rb.vulkan_reflex.sleep ();

        SK_Reflex_SetVulkanSwapchain (SK_Reflex_VkDevice, SK_Reflex_VkSwapchain);
        SK_Reflex_WaitOnSemaphore    (SK_Reflex_VkDevice, SK_Reflex_VkSemaphore, semaphore_val);

        if (config.render.framerate.enforcement_policy == 2 && rb.vulkan_reflex.isPacingEligible ())
        {
          SK::Framerate::Tick ( true, 0.0,
                          { 0,0 }, rb.swapchain.p);
        }
      }

      marker.presentID = marker.presentID + 1;//SK_GetFramesDrawn ();

      SK_VK_SetLatencyMarker (marker, VK_LATENCY_MARKER_SIMULATION_START_NV);
    }
  }

  return ret;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL
SK_VK_DebugUtilsMessengerCallback (
        VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
        VkDebugUtilsMessageTypeFlagsEXT        messageTypes,
  const VkDebugUtilsMessengerCallbackDataEXT*  pCallbackData,
        void*                                  pUserData )
{
  std::ignore = pUserData;

  if (pCallbackData == nullptr)
    return VK_FALSE;

  const wchar_t* wszSeverity =
    (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)   ? L"Error"   :
    (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) ? L"Warning" :
    (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT)    ? L"Info"    :
    (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) ? L"Verbose" :
                                                                          L"Unknown";

  wchar_t wszType [64] = { };

  if (messageTypes & VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT)                wcscat (wszType, L"General|");
  if (messageTypes & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT)             wcscat (wszType, L"Validation|");
  if (messageTypes & VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)            wcscat (wszType, L"Performance|");
  if (messageTypes & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) wcscat (wszType, L"DeviceAddress|");

  if (size_t len = wcslen (wszType); len > 0)
    wszType [len - 1] = L'\0';

  SK_LOGs0 ( L"VkDebugMsg",
             L"[%ws] [%ws] (%hs : %d) %hs",
               wszSeverity, wszType,
               pCallbackData->pMessageIdName != nullptr ?
               pCallbackData->pMessageIdName            : "",
               pCallbackData->messageIdNumber,
               pCallbackData->pMessage       != nullptr ?
               pCallbackData->pMessage                  : "" );

  // Never abort the call that triggered the message
  return VK_FALSE;
}

static VkDebugUtilsMessengerCreateInfoEXT
SK_VK_GetDebugMessengerCreateInfo (void)
{
  VkDebugUtilsMessengerCreateInfoEXT ci = { };

  ci.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT    |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  ci.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT     |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT  |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  ci.pfnUserCallback = SK_VK_DebugUtilsMessengerCallback;

  return ci;
}

static void
SK_VK_InstallDebugMessenger (VkInstance instance, const VkAllocationCallbacks* pAllocator)
{
  if (instance == VK_NULL_HANDLE || vkGetInstanceProcAddr_SK == nullptr)
    return;

  auto vkCreateDebugUtilsMessengerEXT_SK =
    (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr_SK (
                      instance, "vkCreateDebugUtilsMessengerEXT" );

  if (vkCreateDebugUtilsMessengerEXT_SK == nullptr)
  {
    SK_LOGi0 (L"vkCreateDebugUtilsMessengerEXT unavailable; no Vulkan debug output.");
    return;
  }

  const VkDebugUtilsMessengerCreateInfoEXT ci =
    SK_VK_GetDebugMessengerCreateInfo ();

  // Intentionally never destroyed (test code); one messenger per instance.
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  VkResult                 result    =
    vkCreateDebugUtilsMessengerEXT_SK (instance, &ci, pAllocator, &messenger);

  SK_LOGi0 ( L"vkCreateDebugUtilsMessengerEXT (...) on VkInstance %p: %d",
               instance, result );
}

static constexpr const char* SK_VK_ValidationLayerName =
  "VK_LAYER_KHRONOS_validation";

static bool
SK_VK_IsInstanceLayerAvailable (const char* szLayerName)
{
  if (vkGetInstanceProcAddr_SK == nullptr)
    return false;

  auto vkEnumerateInstanceLayerProperties_SK =
    (PFN_vkEnumerateInstanceLayerProperties)vkGetInstanceProcAddr_SK (
                      nullptr, "vkEnumerateInstanceLayerProperties" );

  if (vkEnumerateInstanceLayerProperties_SK == nullptr)
    return false;

  uint32_t                           count = 0;
  std::vector <VkLayerProperties>    props;

  if (vkEnumerateInstanceLayerProperties_SK (&count, nullptr) != VK_SUCCESS)
    return false;

  props.resize (count);

  if (vkEnumerateInstanceLayerProperties_SK (&count, props.data ()) != VK_SUCCESS)
    return false;

  props.resize (count);

  return
    std::any_of (props.cbegin (), props.cend (),
      [&](const VkLayerProperties& prop)
      { return strcmp (prop.layerName, szLayerName) == 0; });
}

// Configures VK_LAYER_KHRONOS_validation through VK_EXT_layer_settings (chained
//   into VkInstanceCreateInfo::pNext). Setting storage is static because it must
//   outlive the call to vkCreateInstance.
static VkLayerSettingsCreateInfoEXT
SK_VK_GetValidationLayerSettings (void)
{
  static const char*    report_flags [] = { "info", "warn", "perf", "error" };
  static const VkBool32 vk_true         = VK_TRUE;
  static const VkBool32 vk_false        = VK_FALSE;

  static const VkLayerSettingEXT settings [] = {
    // Report every message category (default is only "error, warn")
    { SK_VK_ValidationLayerName, "report_flags",
        VK_LAYER_SETTING_TYPE_STRING_EXT,
          static_cast <uint32_t> (std::size (report_flags)), report_flags },

    // Do not suppress repeated messages after duplicate_message_limit
    //{ SK_VK_ValidationLayerName, "enable_message_limit",
    //    VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &vk_false },

    { SK_VK_ValidationLayerName, "validate_best_practices",
        VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &vk_true },

    { SK_VK_ValidationLayerName, "validate_best_practices_nvidia",
        VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &vk_true },
  };

  VkLayerSettingsCreateInfoEXT ci = { };

  ci.sType        = VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT;
  ci.settingCount = static_cast <uint32_t> (std::size (settings));
  ci.pSettings    = settings;

  return ci;
}

VkResult
SK_VK_CreateInstance (
  const VkInstanceCreateInfo*  pCreateInfo,
  const VkAllocationCallbacks* pAllocator,
  VkInstance*                  pInstance )
{
  SK_LOG_FIRST_CALL

  auto _HasName = [](const std::vector <const char*>& names, const char* name)
  {
    return std::any_of (names.cbegin (), names.cend (),
      [&](const char* n) { return n != nullptr && strcmp (n, name) == 0; });
  };

  // SK disallows Fullscreen Exclusive with VK_EXT_full_screen_exclusive, which
  //   needs these instance extensions; add the ones the game did not enable.
  std::vector <const char*> extns;
  std::vector <const char*> layers;
  bool                      can_fse        = false;
  bool                      debug_utils    = false;
  bool                      validation     = false;
  bool                      layer_settings = false;

  if (pCreateInfo != nullptr)
  {
    extns.assign (
      pCreateInfo->ppEnabledExtensionNames,
      pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount
    );

    layers.assign (
      pCreateInfo->ppEnabledLayerNames,
      pCreateInfo->ppEnabledLayerNames + pCreateInfo->enabledLayerCount
    );

    auto vkEnumerateInstanceExtensionProperties_SK =
      vkGetInstanceProcAddr_SK == nullptr ? nullptr :
      (PFN_vkEnumerateInstanceExtensionProperties)vkGetInstanceProcAddr_SK (
                        nullptr, "vkEnumerateInstanceExtensionProperties" );

    // pLayerName == nullptr: extensions from the implementation and implicit layers
    auto _EnumerateExtensions = [&](const char* pLayerName)
    {
      std::vector <VkExtensionProperties> props;
      uint32_t                            count = 0;

      if ( vkEnumerateInstanceExtensionProperties_SK != nullptr &&
           vkEnumerateInstanceExtensionProperties_SK (pLayerName, &count, nullptr) == VK_SUCCESS )
      {
        props.resize (count);

        if (vkEnumerateInstanceExtensionProperties_SK (pLayerName, &count, props.data ()) == VK_SUCCESS)
          props.resize (count);
        else
          props.clear ();
      }

      return props;
    };

    std::vector <VkExtensionProperties> supported_props =
      _EnumerateExtensions (nullptr);
    std::vector <const char*>           supported;

    for ( const auto& prop : supported_props )
      supported.push_back (prop.extensionName);

    auto _EnableExtension = [&](const char* name) -> bool
    {
      if (_HasName (extns, name))
        return true;

      if (! _HasName (supported, name))
        return false;

      extns.push_back (name);
      return true;
    };

    const uint32_t api_version =
      pCreateInfo->pApplicationInfo != nullptr ?
      pCreateInfo->pApplicationInfo->apiVersion : VK_API_VERSION_1_0;

    can_fse =
      _HasName (extns, VK_KHR_SURFACE_EXTENSION_NAME) &&
      ( VK_API_VERSION_MAJOR (api_version) > 1 || VK_API_VERSION_MINOR (api_version) >= 1 ||
        _EnableExtension (VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME) ) &&
        _EnableExtension (VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);

    if (config.render.vk.debug.enable)
    {
      debug_utils =
        _EnableExtension (VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

      if (! debug_utils)
        SK_LOGi0 (L"VK_EXT_debug_utils is not supported; no Vulkan debug output.");

      validation =
        _HasName (layers, SK_VK_ValidationLayerName) ||
        SK_VK_IsInstanceLayerAvailable (SK_VK_ValidationLayerName);

      if (validation)
      {
        if (! _HasName (layers, SK_VK_ValidationLayerName))
          layers.push_back (SK_VK_ValidationLayerName);

        // VK_EXT_layer_settings is implemented by the validation layer itself,
        //   so it is listed among the layer's extensions, not the loader's.
        std::vector <VkExtensionProperties> layer_props =
          _EnumerateExtensions (SK_VK_ValidationLayerName);

        layer_settings =
          std::any_of (layer_props.cbegin (), layer_props.cend (),
            [](const VkExtensionProperties& prop)
            { return strcmp (prop.extensionName, VK_EXT_LAYER_SETTINGS_EXTENSION_NAME) == 0; });

        if (layer_settings && ! _HasName (extns, VK_EXT_LAYER_SETTINGS_EXTENSION_NAME))
          extns.push_back (VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);

        SK_LOGi0 ( L"Enabling %hs (VK_EXT_layer_settings: %ws)",
                     SK_VK_ValidationLayerName,
                     layer_settings ? L"supported" : L"unsupported, using layer defaults" );
      }

      else
        SK_LOGi0 (L"%hs is not installed; no Vulkan validation.", SK_VK_ValidationLayerName);
    }
  }

  VkResult result = VK_ERROR_INITIALIZATION_FAILED;

  // Chained into pNext so that messages emitted during vkCreateInstance and
  //   vkDestroyInstance are also captured.
  VkDebugUtilsMessengerCreateInfoEXT debug_ci =
    SK_VK_GetDebugMessengerCreateInfo ();
  VkLayerSettingsCreateInfoEXT       settings_ci =
    SK_VK_GetValidationLayerSettings  ();

  const bool modified =
    pCreateInfo != nullptr &&
    ( extns.size  () != pCreateInfo->enabledExtensionCount ||
      layers.size () != pCreateInfo->enabledLayerCount     || debug_utils );

  if (modified)
  {
    VkInstanceCreateInfo _CreateInfo = *pCreateInfo;

    _CreateInfo.ppEnabledExtensionNames =                         extns.data  ();
    _CreateInfo.enabledExtensionCount   = static_cast <uint32_t> (extns.size  ());
    _CreateInfo.ppEnabledLayerNames     =                         layers.data ();
    _CreateInfo.enabledLayerCount       = static_cast <uint32_t> (layers.size ());

    if (layer_settings)
    {
      settings_ci.pNext = _CreateInfo.pNext;
      _CreateInfo.pNext = &settings_ci;
    }

    if (debug_utils)
    {
      debug_ci.pNext    = _CreateInfo.pNext;
      _CreateInfo.pNext = &debug_ci;
    }

    result =
      vkCreateInstance_Original (&_CreateInfo, pAllocator, pInstance);

    if (VK_SUCCESS != result)
    {
      SK_LOGi0 (
        L"vkCreateInstance (...) failed with SK's layers/extensions (%d), "
        L"retrying with the game's create info...", result );

      can_fse     = false;
      debug_utils = false;
    }
  }

  if (VK_SUCCESS != result)
  {
    result =
      vkCreateInstance_Original (pCreateInfo, pAllocator, pInstance);
  }

  if (VK_SUCCESS == result)
    SK_VK_InstanceSupportsFSE = can_fse;

  if (VK_SUCCESS == result && debug_utils && pInstance != nullptr)
    SK_VK_InstallDebugMessenger (*pInstance, pAllocator);

  if (VK_SUCCESS == result && pInstance != nullptr)
  {
    SK_Reflex_VkInstance = *pInstance;
  }

  if (config.apis.Vulkan.hook && pInstance != nullptr)
  SK_RunOnce (
    auto vkCreateDevice = vkGetInstanceProcAddr_SK (*pInstance, "vkCreateDevice");

    if (                       vkCreateDevice != nullptr &&
                MH_CreateHook (vkCreateDevice,
                           SK_VK_CreateDevice,
      static_cast_p2p <void> (&vkCreateDevice_Original) ) == MH_OK )
           MH_QueueEnableHook (vkCreateDevice);

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkCreateDevice",
     //                     SK_VK_CreateDevice,
     //static_cast_p2p <void> (&vkCreateDevice_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkQueueSubmit",
     //                     SK_VK_QueueSubmit,
     //static_cast_p2p <void> (&vkQueueSubmit_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkQueueSubmit2",
     //                     SK_VK_QueueSubmit2,
     //static_cast_p2p <void> (&vkQueueSubmit2_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkBeginCommandBuffer",
     //                     SK_VK_BeginCommandBuffer,
     //static_cast_p2p <void> (&vkBeginCommandBuffer_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkCreateSwapchainKHR",
     //                     SK_VK_CreateSwapchainKHR,
     //static_cast_p2p <void> (&vkCreateSwapchainKHR_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkQueuePresentKHR",
     //                     SK_VK_QueuePresentKHR,
     //static_cast_p2p <void> (&vkQueuePresentKHR_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkAcquireNextImageKHR",
     //                         vkAcquireNextImageKHR_Detour,
     //static_cast_p2p <void> (&vkAcquireNextImageKHR_Original));

     //    SK_CreateDLLHook2 (L"vulkan-1.dll",
     //                        "vkAcquireNextImage2KHR",
     //                         vkAcquireNextImage2KHR_Detour,
     //static_cast_p2p <void> (&vkAcquireNextImage2KHR_Original));

         SK_CreateDLLHook2 (L"vulkan-1.dll",
                             "vkEnumerateInstanceExtensionProperties",
                          SK_VK_EnumerateInstanceExtensionProperties,
     static_cast_p2p <void> (&vkEnumerateInstanceExtensionProperties_Original));

         SK_CreateDLLHook2 (L"vulkan-1.dll",
                             "vkEnumerateDeviceExtensionProperties",
                          SK_VK_EnumerateDeviceExtensionProperties,
     static_cast_p2p <void> (&vkEnumerateDeviceExtensionProperties_Original));

    extern bool SK_CanQueuedHooksBeApplied (void);

    bool suspend_all =
      !SK_CanQueuedHooksBeApplied ();

    SK_ThreadSuspension_Ctx suspended;

    if (suspend_all)
    {
      suspended = SK_SuspendAllOtherThreads ();
      SK_EnableApplyQueuedHooks ();
    }

    SK_ApplyQueuedHooks ();

    if (suspend_all)
    {
      SK_DisableApplyQueuedHooks ();
      SK_ResumeThreads (suspended);
    }
  );

  return result;
}

#define SK_VK_NATIVE_REFLEX_CALL config.nvidia.reflex.native = true;                \
                                 config.nvidia.reflex.vulkan = true;                \
                                 SK_Reflex_VkDevice          = device;              \
                                 SK_Reflex_VkSwapchain       = swapchain;           \
                                 SK_VK_HookFirstDevice        (SK_Reflex_VkDevice); \
                                 SK_Reflex_SetVulkanSwapchain (SK_Reflex_VkDevice,  \
                                                               SK_Reflex_VkSwapchain);

VkResult
VKAPI_CALL
vkSetLatencySleepModeNV_Detour (
  VkDevice                        device,
  VkSwapchainKHR                  swapchain,
  const VkLatencySleepModeInfoNV* pSleepModeInfo )
{
  SK_LOG_FIRST_CALL

  SK_VK_NATIVE_REFLEX_CALL

  if (pSleepModeInfo != nullptr)
  {
    VkLatencySleepModeInfoNV sleep_mode_info =
    pSleepModeInfo != nullptr ?
   *pSleepModeInfo            : VkLatencySleepModeInfoNV { };

    if (config.nvidia.reflex.override)
    {
      if (config.nvidia.reflex.enable)
      {
        sleep_mode_info.lowLatencyMode  = config.nvidia.reflex.low_latency;
        sleep_mode_info.lowLatencyBoost = config.nvidia.reflex.low_latency_boost;
      }

      else
      {
        sleep_mode_info.lowLatencyMode  = false;
        sleep_mode_info.lowLatencyBoost = false;
      }
    }

    const auto reflex_interval_us =
      SK_Reflex_CalculateSleepMinIntervalForVulkan (sleep_mode_info.lowLatencyMode);

    sleep_mode_info.minimumIntervalUs =
      std::max (sleep_mode_info.minimumIntervalUs, reflex_interval_us);

    return
      vkSetLatencySleepModeNV_Original (device, swapchain, &sleep_mode_info);
  }

  return
    vkSetLatencySleepModeNV_Original (device, swapchain, pSleepModeInfo);
}

VkResult
VKAPI_CALL
vkLatencySleepNV_Detour (
  VkDevice                    device,
  VkSwapchainKHR              swapchain,
  const VkLatencySleepInfoNV* pSleepInfo )
{
  SK_LOG_FIRST_CALL

  SK_VK_NATIVE_REFLEX_CALL

  if (config.nvidia.reflex.override)
  {
    VkLatencySleepModeInfoNV                            dummy = { .sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV };
    vkSetLatencySleepModeNV_Detour (device, swapchain, &dummy);
  }

  auto ret =
    vkLatencySleepNV_Original (device, swapchain, pSleepInfo);

  if (ret == VK_SUCCESS)
  {
    SK_GetCurrentRenderBackend ().vulkan_reflex.sleep ();
  }

  return ret;
}

void
VKAPI_CALL
vkSetLatencyMarkerNV_Detour (
  VkDevice                        device,
  VkSwapchainKHR                  swapchain,
  const VkSetLatencyMarkerInfoNV* pLatencyMarkerInfo )
{
  SK_LOG_FIRST_CALL

  SK_VK_NATIVE_REFLEX_CALL

  return
    vkSetLatencyMarkerNV_Original (device, swapchain, pLatencyMarkerInfo);
}

void
SK_VK_HookFirstDevice (VkDevice device)
{
  if (vkCreateSwapchainKHR_Original == nullptr)
  {
    auto vkQueueSubmit          = (PFN_vkQueueSubmit)         vkGetDeviceProcAddr_SK (device, "vkQueueSubmit"         );
    auto vkQueueSubmit2         = (PFN_vkQueueSubmit2)        vkGetDeviceProcAddr_SK (device, "vkQueueSubmit2"        );
    auto vkBeginCommandBuffer   = (PFN_vkBeginCommandBuffer)  vkGetDeviceProcAddr_SK (device, "vkBeginCommandBuffer"  );
    auto vkCreateSwapchainKHR   = (PFN_vkCreateSwapchainKHR)  vkGetDeviceProcAddr_SK (device, "vkCreateSwapchainKHR"  );
    auto vkQueuePresentKHR      = (PFN_vkQueuePresentKHR)     vkGetDeviceProcAddr_SK (device, "vkQueuePresentKHR"     );
    auto vkAcquireNextImageKHR  = (PFN_vkAcquireNextImageKHR) vkGetDeviceProcAddr_SK (device, "vkAcquireNextImageKHR" );
    auto vkAcquireNextImage2KHR = (PFN_vkAcquireNextImage2KHR)vkGetDeviceProcAddr_SK (device, "vkAcquireNextImage2KHR");

    if (                     vkQueueSubmit != nullptr &&
              MH_CreateHook (vkQueueSubmit,
                         SK_VK_QueueSubmit,
    static_cast_p2p <void> (&vkQueueSubmit_Original) ) == MH_OK )
         MH_QueueEnableHook (vkQueueSubmit);

    if (                       vkQueueSubmit2 != nullptr &&
                MH_CreateHook (vkQueueSubmit2,
                           SK_VK_QueueSubmit2,
      static_cast_p2p <void> (&vkQueueSubmit2_Original) ) == MH_OK )
           MH_QueueEnableHook (vkQueueSubmit2);

    if (                       vkBeginCommandBuffer != nullptr &&
                MH_CreateHook (vkBeginCommandBuffer,
                           SK_VK_BeginCommandBuffer,
      static_cast_p2p <void> (&vkBeginCommandBuffer_Original) ) == MH_OK )
           MH_QueueEnableHook (vkBeginCommandBuffer);

    if (                     vkCreateSwapchainKHR != nullptr &&
              MH_CreateHook (vkCreateSwapchainKHR,
                         SK_VK_CreateSwapchainKHR,
    static_cast_p2p <void> (&vkCreateSwapchainKHR_Original) ) == MH_OK )
         MH_QueueEnableHook (vkCreateSwapchainKHR);

    if (                     vkQueuePresentKHR != nullptr &&
              MH_CreateHook (vkQueuePresentKHR,
                         SK_VK_QueuePresentKHR,
    static_cast_p2p <void> (&vkQueuePresentKHR_Original) ) == MH_OK )
         MH_QueueEnableHook (vkQueuePresentKHR);

    if (                     vkAcquireNextImageKHR != nullptr &&
              MH_CreateHook (vkAcquireNextImageKHR,
                             vkAcquireNextImageKHR_Detour,
    static_cast_p2p <void> (&vkAcquireNextImageKHR_Original) ) == MH_OK )
         MH_QueueEnableHook (vkAcquireNextImageKHR);

    if (                     vkAcquireNextImage2KHR != nullptr &&
              MH_CreateHook (vkAcquireNextImage2KHR,
                             vkAcquireNextImage2KHR_Detour,
    static_cast_p2p <void> (&vkAcquireNextImage2KHR_Original) ) == MH_OK )
         MH_QueueEnableHook (vkAcquireNextImage2KHR);

    SK_ApplyQueuedHooks ();
  }

  if (SK_VK_HasLowLatency2 && vkGetLatencyTimingsNV_Original == nullptr)
  {
    static auto vkSetLatencySleepModeNV_Exists =
      vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkSetLatencySleepModeNV") != nullptr;

    if (vkSetLatencySleepModeNV_Exists)
    {
      void* vkSetLatencySleepModeNV  = (PFN_vkSetLatencySleepModeNV)vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkSetLatencySleepModeNV");
      void* vkLatencySleepNV         = (PFN_vkLatencySleepNV)       vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkLatencySleepNV");
      void* vkSetLatencyMarkerNV     = (PFN_vkSetLatencyMarkerNV)   vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkSetLatencyMarkerNV");
      vkGetLatencyTimingsNV_Original = (PFN_vkGetLatencyTimingsNV)  vkGetInstanceProcAddr_SK (SK_Reflex_VkInstance, "vkGetLatencyTimingsNV");

      if (vkGetLatencyTimingsNV_Original != nullptr)
      {
        if (                       vkSetLatencySleepModeNV != nullptr &&
                    MH_CreateHook (vkSetLatencySleepModeNV,
                                   vkSetLatencySleepModeNV_Detour,
          static_cast_p2p <void> (&vkSetLatencySleepModeNV_Original) ) == MH_OK )
               MH_QueueEnableHook (vkSetLatencySleepModeNV);

        if (                       vkLatencySleepNV != nullptr &&
                    MH_CreateHook (vkLatencySleepNV,
                                   vkLatencySleepNV_Detour,
          static_cast_p2p <void> (&vkLatencySleepNV_Original) ) == MH_OK )
               MH_QueueEnableHook (vkLatencySleepNV);

        if (                       vkSetLatencyMarkerNV != nullptr &&
                    MH_CreateHook (vkSetLatencyMarkerNV,
                                   vkSetLatencyMarkerNV_Detour,
          static_cast_p2p <void> (&vkSetLatencyMarkerNV_Original) ) == MH_OK )
               MH_QueueEnableHook (vkSetLatencyMarkerNV);

        SK_ApplyQueuedHooks ();
      }
    }
  }
}

void
_SK_HookVulkan (void)
{
  if (! config.apis.Vulkan.hook)
    return;

  static volatile LONG hooked = FALSE;

  if (SK_LoadLibraryW (L"vulkan-1.dll") != nullptr)
  {
    if (! InterlockedCompareExchangeAcquire (&hooked, TRUE, FALSE))
    {
      SK_PROFILE_FIRST_CALL

      config.render.gl.disable_fullscreen = true;

      //
      // DXGI / VK Interop Setup
      //
      vkGetInstanceProcAddr_SK = (PFN_vkGetInstanceProcAddr)SK_GetProcAddress (L"vulkan-1.dll",
     "vkGetInstanceProcAddr");
      vkGetDeviceProcAddr_SK   = (PFN_vkGetDeviceProcAddr  )SK_GetProcAddress (L"vulkan-1.dll",
     "vkGetDeviceProcAddr");

      SK_CreateDLLHook (      L"vulkan-1.dll",
                               "vkCreateInstance",
                            SK_VK_CreateInstance,
       static_cast_p2p <void> (&vkCreateInstance_Original));
    }
  }
}

void
SK_BootVulkan (void)
{
  static volatile ULONG __booted = FALSE;

  if (InterlockedCompareExchange (&__booted, TRUE, FALSE))
    return;

  SK_PROFILE_FIRST_CALL

  // Establish the minimal set of APIs necessary to work as vulkan-1.dll
  if (SK_GetDLLRole () == DLL_ROLE::Vulkan)
    config.apis.Vulkan.hook = true;

  if (! config.apis.Vulkan.hook)
    return;

  _SK_HookVulkan ();
}

SK_RenderBackend_V2::output_s*
SK_RenderBackend_V2::output_s::nvapi_ctx_s::getDisplayFromId (NvU32 display_id) noexcept
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  const auto active_display =
    std::clamp (rb.active_display,0,_MAX_DISPLAYS-1);

  // Try the active display first, most of the time it's the one we're looking for.
  if (      rb.displays [active_display].nvapi.display_id == display_id)
    return &rb.displays [active_display];

  // Exhaustive search otherwise
  for ( auto& display : rb.displays )
    if (      display.nvapi.display_id == display_id)
      return &display;

  // Uh-Oh! Spaghetti O's
  return nullptr;
}

SK_RenderBackend_V2::output_s*
SK_RenderBackend_V2::output_s::nvapi_ctx_s::getDisplayFromHandle (NvDisplayHandle display_handle) noexcept
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  const auto active_display =
    std::clamp (rb.active_display,0,_MAX_DISPLAYS-1);

  // Try the active display first, most of the time it's the one we're looking for.
  if (      rb.displays [active_display].nvapi.display_handle == display_handle)
    return &rb.displays [active_display];

  // Exhaustive search otherwise
  for ( auto& display : rb.displays )
    if (      display.nvapi.display_handle == display_handle)
      return &display;

  // Uh-Oh! Spaghetti O's
  return nullptr;
}

void
SK_RenderBackend_V2::gsync_s::update (bool force)
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  const auto _active_display =
    std::clamp (rb.active_display,0,_MAX_DISPLAYS-1);

  auto& display =
    rb.displays [_active_display];

  auto _EvaluateAutoLowLatency = [&]()
  {
    if (! sk::NVAPI::nv_hardware)
    {
      capable = display.vrr.min_refresh != 0;
      active  = display.vrr.min_refresh != 0;
    }

    // Opt-in to Auto-Low Latency the first time this is seen
    //   (Not before the refresh rate is known, or after the window is gone and the primary display is assumed)
    if (capable && active && config.render.framerate.present_interval != 0 &&
          display.signal.timing.vsync_freq.Denominator != 0 && IsWindow (game_window.hWnd))
    {
      bool bRefreshRateChanged = false;
      bool bDisplayChanged     = false;

      const double dRefreshRate =
        static_cast <double> (display.signal.timing.vsync_freq.Numerator) /
        static_cast <double> (display.signal.timing.vsync_freq.Denominator);

      if ( config.render.framerate.last_refresh_rate != 0.0f &&
           ( config.render.framerate.last_refresh_rate > dRefreshRate + 0.1 ||
             config.render.framerate.last_refresh_rate < dRefreshRate - 0.1 ) )
      {
        bRefreshRateChanged = true;
      }

      else
      if (            (! config.render.framerate.last_monitor_path.empty ()) &&
          0 != _wcsicmp (config.render.framerate.last_monitor_path.c_str (), display.path_name))
      {
        bDisplayChanged = true;
      }

      const bool bAutoVRRIsStale =
        (active && (display.nvapi.vrr_enabled == 1 || (! sk::NVAPI::nv_hardware))) &&
                              (bRefreshRateChanged || bDisplayChanged);

      if (bAutoVRRIsStale && config.render.framerate.auto_low_latency.policy.auto_reapply &&
                           ( config.render.framerate.auto_low_latency.triggered ||
                             config.render.framerate.auto_low_latency.policy.global_opt ))
      {
        if (bRefreshRateChanged || bDisplayChanged)
        {
          double dVRROptimalFPS =
            ( config.render.framerate.last_refresh_rate -
             (config.render.framerate.last_refresh_rate *
              config.render.framerate.last_refresh_rate) / 3600.0 );

          // Snap framerate limits close to screen refres to exactly screen refresh, or those at VRR max or higher.
          //   (Older versions set AutoVRR limits to 0.5% or 1% below VRR max)
          if ( ( config.render.framerate.target_fps <=  config.render.framerate.last_refresh_rate + 0.5f && 
                 config.render.framerate.target_fps >=  config.render.framerate.last_refresh_rate - 0.5f ) 
            || ( config.render.framerate.target_fps >= dVRROptimalFPS - 0.1 )
            || ( fabs (config.render.framerate.target_fps - dVRROptimalFPS * 0.995) < 0.1 )
            || ( fabs (config.render.framerate.target_fps - dVRROptimalFPS * 0.990) < 0.1 ) )
          {
            // Re-apply AutoVRR
            if ( config.render.framerate.auto_low_latency.triggered ||
                 config.render.framerate.auto_low_latency.policy.global_opt )
            {
              config.render.framerate.auto_low_latency.triggered = false;
              config.render.framerate.auto_low_latency.waiting   = true;
            }

            // Only clear limits that are about to be recalculated, any other limit is the user's own
            __target_fps = 0.0f;
          }
        }
      }

      if (config.render.framerate.auto_low_latency.waiting)
      {
        if (sk::NVAPI::nv_hardware)
        {
          config.nvidia.reflex.enable               = true;
          config.nvidia.reflex.low_latency          = true;
        }

        config.render.framerate.sync_interval_clamp = 1; // Prevent games from F'ing VRR up.
        config.render.framerate.auto_low_latency.
                                          triggered = true;
        // ^^^ Now turn auto-low latency off, so the user can select their own setting if they want

        if (sk::NVAPI::nv_hardware)
        {
          // Use the Low-Latency Limiter mode, even though it might cause stutter.
          if (config.render.framerate.auto_low_latency.policy.ultra_low_latency)
          {
            config.nvidia.reflex.low_latency_boost     = true;
            config.nvidia.reflex.marker_optimization   = true;
          }
          // If user has a forced override configured, then ignore this and respect their overrides.
          else if (! config.nvidia.reflex.override)
          {
            // No need to turn this off, just turn off latency marker optimization
          //config.nvidia.reflex.low_latency_boost     = false;
            config.nvidia.reflex.marker_optimization = false;
          }
        }

        // For VRR, always use VRR Optimized.
        config.render.framerate.enforcement_policy = 2; // This used to be tied to Ultra Low Latency, but
                                                        //   it's now the default, it's harmless if VRR is
                                                        //     ACTUALLY active.
        //config.render.framerate.enforcement_policy = 4;
      }
    
      double dVRROptimalFPS =
        (dRefreshRate - (dRefreshRate * dRefreshRate) / (3600.0));

      if (config.render.framerate.auto_low_latency.waiting)
      {
        if (__target_fps == 0.0f ||
            __target_fps > dVRROptimalFPS + 0.05)
        {
          SK_ImGui_CreateNotification (
            "Framerate.AutoVRR", SK_ImGui_Toast::Info,
               SK_FormatString (
            "Framerate Limit Set to %.2f FPS For Optimal VRR\r\n\r\n"
            "\tRight-click the AutoVRR checkbox in Framerate Limiter | "
            "Advanced to configure this feature.",
                                dVRROptimalFPS).c_str (),
                                config.render.framerate.auto_low_latency.triggered && __target_fps > dVRROptimalFPS      ?
                                     "Low-Latency (VRR) Mode Reactivated:\tFramerate Limit Exceeded Display's VRR Range" :
                                "Auto Low-Latency (VRR) Mode Triggered",
                        6666, SK_ImGui_Toast::UseDuration |
                              SK_ImGui_Toast::ShowNewest  |
                              SK_ImGui_Toast::ShowCaption |
                              SK_ImGui_Toast::ShowTitle );

          config.render.framerate.target_fps = static_cast <float> (dVRROptimalFPS);
          __target_fps                       = static_cast <float> (dVRROptimalFPS);
        }

        config.render.framerate.last_monitor_path = rb.displays [_active_display].path_name;
        config.render.framerate.last_refresh_rate = static_cast <float> (dRefreshRate);
      }

      // We have a better solution for this now, that involves informing the
      //   user, rather than doing anything automatically...
#if 1
      // Trigger AutoVRR because framerate limit is too high
      if (__target_fps > dVRROptimalFPS + 0.05)
      {
        SK_RunOnce ({
          config.render.framerate.auto_low_latency.waiting = true;

          update (true);
        });
      }
#endif

      config.render.framerate.auto_low_latency.waiting = false;
    }
  };

  SK_RunOnce (disabled.for_app = sk::NVAPI::nv_hardware && (! SK_NvAPI_GetVRREnablement ()));

  //
  // All non-D3D9 or D3D11 APIs
  //

  if (rb.api != SK_RenderAPI::D3D11  &&
      rb.api != SK_RenderAPI::D3D9Ex &&
      rb.api != SK_RenderAPI::D3D9)
  {
    maybe_active = false;

    if (! disabled.for_app)
    {
      static HANDLE wait_objects [] = {
        __SK_DLL_TeardownEvent, SK_CreateEvent (nullptr, FALSE, FALSE, nullptr), // Update Syn
                                SK_CreateEvent (nullptr, FALSE, FALSE, nullptr)  // Update Ack
      };

      static HANDLE hVRRThread =
      SK_Thread_CreateEx ([](LPVOID)->
      DWORD
      {
        SK_RenderBackend& rb =
          SK_GetCurrentRenderBackend ();

        SK_Thread_SetCurrentPriority (THREAD_PRIORITY_LOWEST);

        do
        {
          const auto active_display =
            std::clamp (rb.active_display,0,_MAX_DISPLAYS-1);

          auto& display =
            rb.displays [active_display];

          static NV_GET_VRR_INFO
                        vrr_info              = {       NV_GET_VRR_INFO_VER };
          display.nvapi.monitor_caps.version  = NV_MONITOR_CAPABILITIES_VER;
          display.nvapi.monitor_caps.infoType = NV_MONITOR_CAPS_TYPE_GENERIC;

          DWORD dwTimeNow =
            SK::ControlPanel::current_time;//SK_timeGetTime ();

          static DWORD dwLastCacheTime          =  0;
          static int   dwLastCacheDisplay       = -1;
          static int   dwLastCacheDisplayChange = -1;

          static SK_PresentMode
                             last_present_mode = SK_PresentMode::Unknown;
          if (std::exchange (last_present_mode, rb.presentation.mode) != rb.presentation.mode)
          {
            dwLastCacheTime = 0;
          }

          if (std::exchange (dwLastCacheDisplay, active_display) != active_display)
          {
            dwLastCacheTime = 0;
          }

          if (std::exchange (dwLastCacheDisplayChange, rb.display_changes) != rb.display_changes)
          {
            dwLastCacheTime = 0;
          }

          display.nvapi.monitor_caps.version  = NV_MONITOR_CAPABILITIES_VER;
          display.nvapi.monitor_caps.infoType = NV_MONITOR_CAPS_TYPE_GENERIC;

          if (sk::NVAPI::nv_hardware)
          {
            if (dwLastCacheTime < dwTimeNow - 55000UL)
            {   dwLastCacheTime = dwTimeNow +  5000UL;                         vrr_info = {NV_GET_VRR_INFO_VER};
              SK_NvAPI_Disp_GetVRRInfo             (display.nvapi.display_id, &vrr_info);
              SK_NvAPI_DISP_GetMonitorCapabilities (display.nvapi.display_id,
                                                   &display.nvapi.monitor_caps);
            }

            display.nvapi.vrr_enabled =
              vrr_info.bIsVRREnabled;

            rb.gsync_state.capable = display.nvapi.vrr_enabled;

            if (! rb.gsync_state.capable)
                  rb.gsync_state.active = false;
          }

          else
          {
            rb.gsync_state.capable = display.vrr.min_refresh != 0;
          }

          if (rb.gsync_state.capable)
          {
            if (rb.presentation.mode == SK_PresentMode::Hardware_Composed_Independent_Flip   ||
                rb.presentation.mode == SK_PresentMode::Hardware_Independent_Flip            ||
                rb.presentation.mode == SK_PresentMode::Hardware_Legacy_Copy_To_Front_Buffer ||
                rb.presentation.mode == SK_PresentMode::Hardware_Legacy_Flip)
            {
              rb.gsync_state.active =
                (rb.present_interval < 2);
            }
            else
            {
              if (rb.presentation.mode == SK_PresentMode::Composed_Flip         ||
                  rb.presentation.mode == SK_PresentMode::Composed_Copy_GPU_GDI ||
                  rb.presentation.mode == SK_PresentMode::Composed_Copy_CPU_GDI)
              {
                rb.gsync_state.active = false;
              }

              if (rb.presentation.mode == SK_PresentMode::Unknown)
                rb.gsync_state.maybe_active = true;
            }
          }

          else if (sk::NVAPI::nv_hardware)
          {
            auto &monitor_caps =
              display.nvapi.monitor_caps;

            rb.gsync_state.capable =
              monitor_caps.data.caps.supportVRR &&
              monitor_caps.data.caps.currentlyCapableOfVRR;
          }

          SetEvent (wait_objects [2]);
        } while ( WAIT_OBJECT_0 !=
                  WaitForMultipleObjects (2, wait_objects, FALSE, INFINITE) );

        SK_Thread_CloseSelf ();

        return 0;
      }, L"[SK] VRR Status Monitor");

      if (SignalObjectAndWait ( wait_objects [1],
                                wait_objects [2], 0, FALSE ) == WAIT_OBJECT_0)
      {
        _EvaluateAutoLowLatency ();
      }
    }

    return;
  }


  //
  // D3D9 or D3D11  (These may not be implemented on a separate thread, they will deadlock the D3D9/11 driver)
  //

  // DO NOT hold onto this. NVAPI does not explain how NVDX handles work, but
  //   we can generally assume their lifetime is only as long as the D3D resource
  //     they identify.
  auto _ClearTemporarySurfaces = [&]()->
  void
  {
    rb.surface.dxgi  = nullptr;
    rb.surface.d3d9  = nullptr;
    rb.surface.nvapi = nullptr;

    _EvaluateAutoLowLatency ();
  };

  if (! ((force || config.apis.NvAPI.gsync_status) &&
                           sk::NVAPI::nv_hardware) )
  {
    if (sk::NVAPI::nv_hardware)
      capable = false;

    return
      _ClearTemporarySurfaces ();
  }

  DWORD dwTimeNow =
    SK_timeGetTime ();

  if ( last_checked < (dwTimeNow - 666UL) )
  {    last_checked =  dwTimeNow;
    bool success = false;

    if ( rb.device        == nullptr  ||
         rb.swapchain     == nullptr  ||
        (rb.surface.d3d9  == nullptr  &&
         rb.surface.dxgi  == nullptr) ||
         rb.surface.nvapi == nullptr)
    {
      return
        _ClearTemporarySurfaces ();
    }

    if ( NVAPI_OK == SK_NvAPI_D3D_IsGSyncCapable ( rb.device,
                                                   rb.surface.nvapi, &capable))
    {
      SK_NvAPI_D3D_IsGSyncActive ( rb.device,      rb.surface.nvapi, &active);

      success      = true;
    }

    else capable   = FALSE;

    if (!  success)
    {
      // On failure, postpone the next check
      last_checked = dwTimeNow + 3000UL;
      active       = FALSE;
    }

    else if (active)
      last_checked = dwTimeNow + 150UL;

    else
      last_checked = dwTimeNow + 500UL;
  }

  _ClearTemporarySurfaces ();
}

bool
SK_RenderBackendUtil_IsFullscreen (void) noexcept
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  SK_ComQIPtr <IDXGISwapChain>
                   pSwapChain (rb.swapchain);

  if (pSwapChain.p != nullptr)
  {
    BOOL fullscreen =
      rb.fullscreen_exclusive;

    if (pSwapChain != nullptr)
    {
      if ( SUCCEEDED (
        pSwapChain->GetFullscreenState (
          &fullscreen, nullptr         )
                     )
         )   rb.fullscreen_exclusive =
                fullscreen;

      return rb.fullscreen_exclusive;
    }
  }

  else
  if ( (static_cast <int> (rb.api) &
        static_cast <int> (SK_RenderAPI::D3D9)) != 0 )
  {
    SK_ComQIPtr <IDirect3DSwapChain9>
                         pSwapChain9 (rb.swapchain);

    if (pSwapChain9.p != nullptr)
    {
      D3DPRESENT_PARAMETERS pparams = { };

      if (SUCCEEDED (pSwapChain9->GetPresentParameters (&pparams)))
      {
        rb.fullscreen_exclusive =
          (! pparams.Windowed);
      }

      return rb.fullscreen_exclusive;
    }
  }

  return false;
}

void
SK_RenderBackend_V2::requestFullscreenMode (bool override)
{
  if (override)
  {
    config.display.force_windowed   = false;
    config.display.force_fullscreen = true;
  }

  fullscreen_exclusive =
    SK_RenderBackendUtil_IsFullscreen ();

  if (! fullscreen_exclusive)
  {
    if (static_cast <int> (api) & static_cast <int> (SK_RenderAPI::D3D9))
    {
      SK_D3D9_TriggerReset (true);
    }
  }

  SK_ComQIPtr <IDXGISwapChain>
                   pSwapChain (swapchain);

  //if ((static_cast <int> (api) & static_cast <int> (SK_RenderAPI::D3D11)))
  {
    if (swapchain != nullptr)
    {
      if (pSwapChain != nullptr)
      {
        DXGI_MODE_DESC  idealModeDesc = { };
        DXGI_MODE_DESC actualModeDesc = { };
        DXGI_SWAP_CHAIN_DESC swapDesc = { };

        pSwapChain->GetDesc (&swapDesc);

        SK_ComPtr          <IDXGIOutput>  pOutput;
        pSwapChain->GetContainingOutput (&pOutput);

        if (config.render.framerate.refresh_rate != -1.0f)
        {
          if (config.render.framerate.rescan_.Denom != 1)
          {
            swapDesc.BufferDesc.RefreshRate.Numerator   =
              config.render.framerate.rescan_.Numerator;
            swapDesc.BufferDesc.RefreshRate.Denominator =
              config.render.framerate.rescan_.Denom;
          }

          else
          {
            swapDesc.BufferDesc.RefreshRate.Numerator   =
              sk::narrow_cast <UINT> (config.render.framerate.refresh_rate);
            swapDesc.BufferDesc.RefreshRate.Denominator =
              1;
          }
        }

        idealModeDesc.Format      = swapDesc.BufferDesc.Format;
        idealModeDesc.Height      = swapDesc.BufferDesc.Height;
        idealModeDesc.Width       = swapDesc.BufferDesc.Width;
        idealModeDesc.RefreshRate = swapDesc.BufferDesc.RefreshRate;
        idealModeDesc.Scaling     = DXGI_MODE_SCALING_UNSPECIFIED;

        SK_ComPtr <IDXGIDevice> pSwapDevice = nullptr;

        if ( SUCCEEDED (
               pSwapChain->GetDevice ( __uuidof (IDXGIDevice),
                                       (void **)&pSwapDevice )
                       )
           )
        {
          if ( SUCCEEDED
               (
                 SK_DXGI_FindClosestMode
                 (
                   pSwapChain, &idealModeDesc,
                              &actualModeDesc,
                   pSwapDevice, TRUE
                 )
               )
             )
          {
            if ( FAILED (
                   SK_DXGI_ResizeTarget (pSwapChain, &actualModeDesc, TRUE)
                        )
               )
            {
              SK_LOG0 ((L"Failed to Establish Fullscreen Mode for Swapchain"), L"   DXGI   ");
            }
          }
        }

        if ( SUCCEEDED (
               pSwapChain->SetFullscreenState (TRUE, pOutput.p)
                       )
           )
        {
          SK_DXGI_ResizeTarget (
            pSwapChain, &actualModeDesc, TRUE
          );
        }
      }
    }
  }

  if ( (! fullscreen_exclusive) && pSwapChain.p != nullptr )
  {
    DXGI_SWAP_CHAIN_DESC swap_desc = { };

    if ( SUCCEEDED (pSwapChain->GetDesc  (&swap_desc))   &&
         SUCCEEDED (SK_DXGI_ResizeTarget (pSwapChain,
                                          &swap_desc.BufferDesc, TRUE)) )
    {
      if (config.compatibility.allow_fake_size)
      PostMessage ( swap_desc.OutputWindow, WM_SIZE, SIZE_RESTORED,
       MAKELPARAM ( swap_desc.BufferDesc.Width,
                    swap_desc.BufferDesc.Height ) );
    }
  }
}

void
SK_RenderBackend_V2::requestWindowedMode (bool override)
{
  if (override)
  {
    config.display.force_windowed   = true;
    config.display.force_fullscreen = false;
  }

  fullscreen_exclusive =
    SK_RenderBackendUtil_IsFullscreen ();

  if (fullscreen_exclusive)
  {
    if ( static_cast <int> (api) &
         static_cast <int> (SK_RenderAPI::D3D9) )
    {
      SK_D3D9_TriggerReset (true);
    }

    else
    {
      SK_ComQIPtr <IDXGISwapChain>
                       pSwapChain (swapchain);

      if (pSwapChain != nullptr) {
          pSwapChain->SetFullscreenState (
            FALSE, nullptr
          );
      }
    }
  }
}


double
SK_RenderBackend_V2::getActiveRefreshRate (HMONITOR hMonitor) const
{
  // This isn't implemented for arbitrary monitors at the moment
  SK_ReleaseAssert (hMonitor == 0);
  //if (hMonitor == 0)
  //{
  //  hMonitor =
  //    MonitorFromWindow ( windows.getDevice (),
  //                          MONITOR_DEFAULTTONEAREST );
  //}

  return
    SK_Display_GetDefaultRefreshRate (hMonitor);
}


_Return_type_success_ (nullptr)
IUnknown*
SK_COM_ValidateRelease (IUnknown** ppObj)
{
  if ((! ppObj) || (! ReadPointerAcquire ((volatile LPVOID *)ppObj)))
    return nullptr;

  const ULONG refs =
    (*ppObj)->Release ();

  assert (refs == 0);

  if (refs == 0)
  {
    InterlockedExchangePointer ((void **)ppObj, nullptr);
  }

  return *ppObj;
}

HANDLE
SK_RenderBackend_V2::getSwapWaitHandle (void) const
{
  SK_ComQIPtr <IDXGISwapChain2>
      pSwap2       (swapchain.p);
  if (pSwap2.p != nullptr)
  {
    if (config.render.framerate.pre_render_limit > 0)
    {
      DXGI_SWAP_CHAIN_DESC swap_desc = { };
      pSwap2->GetDesc    (&swap_desc);

      HANDLE hWait = 0;

      if (swap_desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
        hWait = pSwap2.p->GetFrameLatencyWaitableObject ();

      if ((intptr_t)hWait > 0)
      {
        return hWait;
      }
    }
  }

  return 0;// INVALID_HANDLE_VALUE;
  // ^^^ So many places check for > 0 but do not cast to signed,
  //       thus do not return INVALID_HANDLE_VALUE; return 0.
}

void SK_HDR_ReleaseResources             (void);
void SK_DXGI_ReleaseSRGBLinearizer       (void);

void
SK_RenderBackend_V2::releaseOwnedResources (void)
{
  SK_LOG1 ( ( L"Releasing Owned Resources" ),
            __SK_SUBSYSTEM__ );

  std::scoped_lock <SK_Thread_HybridSpinlock>
         auto_lock (res_lock);

  auto orig_se =
  SK_SEH_ApplyTranslator (
    SK_FilteringStructuredExceptionTranslator (
      EXCEPTION_ACCESS_VIOLATION
    )
  );
  try
  {
    SK_LOG1 ( ( L"API: %x", api ),
               __SK_SUBSYSTEM__ );

    SK_HDR_ReleaseResources       ();
    SK_DXGI_ReleaseSRGBLinearizer ();

    swapchain = nullptr;
    device    = nullptr;
    factory   = nullptr;

    if (surface.d3d9 != nullptr)
    {
      surface.d3d9  = nullptr;
      surface.nvapi = nullptr;
    }

    if (surface.dxgi != nullptr)
    {
      surface.dxgi  = nullptr;
      surface.nvapi = nullptr;
    }

    d3d11.clearState ();
    d3d11.composition   = nullptr;
    d3d11.immediate_ctx = nullptr;
    d3d12.command_queue = nullptr;

    if (adapter.d3dkmt != 0)
    {
      D3DKMT_CLOSEADAPTER
             close          = {            };
             close.hAdapter = adapter.d3dkmt;

      SK_D3DKMT_CloseAdapter (&close);

      adapter.d3dkmt = 0;
    }
  }

  catch (const SK_SEH_IgnoredException &)
  {
    SK_LOG0 ( (
      L"Access Violation Exception during SK_RenderBackend_V2::"
      L"releaseOwnedResources (...)"
              ), __SK_SUBSYSTEM__ );
  }

  SK_SEH_RemoveTranslator (orig_se);
}

SK_RenderBackend_V2::SK_RenderBackend_V2 (void)
{
}

SK_RenderBackend_V2::~SK_RenderBackend_V2 (void)
{
  releaseOwnedResources ();
}


LONG                  trigger_frame       = 0L;
reset_stage_e         trigger_reset       (reset_stage_e::Clear);
mode_change_request_e request_mode_change (mode_change_request_e::None);



// Does NOT implicitly AddRef, do NOT hold a reference to this!
SK_API
IUnknown*
__stdcall
SK_Render_GetDevice (void) noexcept
{
  return
    SK_GetCurrentRenderBackend ().device;
}

// Does NOT implicitly AddRef, do NOT hold a reference to this!
SK_API
IUnknown*
__stdcall
SK_Render_GetSwapChain (void) noexcept
{
  return
    SK_GetCurrentRenderBackend ().swapchain;
}




HWND
SK_RenderBackend_V2::window_registry_s::getDevice (void) const
{
  SK_LOG4 ( (__FUNCTIONW__), L"  DEBUG!  " );

  return device;
}

HWND
SK_RenderBackend_V2::window_registry_s::getFocus (void) const
{
  SK_LOG4 ( (__FUNCTIONW__), L"  DEBUG!  " );

  return focus;
}

void
SK_RenderBackend_V2::window_registry_s::setFocus (HWND hWnd)
{
  HWND hWndRoot =
    GetAncestor (hWnd, GA_ROOT);

  if (focus.hwnd == nullptr || ( SK_GetFocus () == hWndRoot && hWndRoot != nullptr && GetActiveWindow () == hWndRoot ) )
  {
    focus.update        (hWndRoot);
    game_window.hWnd   = hWndRoot;
    game_window.top    = GetTopWindow (hWndRoot);
    game_window.active = true;

    SK_LOG1 (( __FUNCTIONW__ L" (%p)", hWnd ), L"  DEBUG!  ");
  }

  else
  {
    SK_LOG1 (( __FUNCTIONW__ L" (%p) --- FAIL [%s %s]", hWnd,
             SK_GetFocus        () != hWnd ?
                  L"GetFocus () != this,"  : L"",
                GetActiveWindow () != hWnd     ?
                 L"GetActiveWindow () != this" : L""  ),
              L"  DEBUG!  ");
  }

  ////if (game_window.hWnd == 0 || (! IsWindow (game_window.hWnd)))
  ////{   game_window.hWnd = hWnd; }

  if (! IsWindow (device))
  {
    SK_LOG1 ( (L"Treating focus HWND as device HWND because device HWND was invalid."),
               L"Window Mgr");
    setDevice (hWnd);
  }
}

void
SK_RenderBackend_V2::window_registry_s::setDevice (HWND hWnd)
{
  ////if (game_window.hWnd == 0 || (! IsWindow (game_window.hWnd)))
  ////{   game_window.hWnd = hWnd; }

  device.update      (hWnd);
  game_window.child = hWnd;

  SK_LOG1 ( (__FUNCTIONW__ L" (%X)", sk::narrow_cast <UINT> (((intptr_t)hWnd) & 0xFFFFFFFFUL)), L"  DEBUG!  " );
}

SK_RenderBackend_V2::scan_out_s::SK_HDR_TRANSFER_FUNC
SK_RenderBackend_V2::scan_out_s::getEOTF (void) const
{
  const SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  if (nvapi_hdr.isHDR10 ())
  {
    if (rb.framebuffer_flags & (uint64_t)SK_FRAMEBUFFER_FLAG_FLOAT)
      return Linear; // Seems a 16-bit swapchain is always scRGB...

    return SMPTE_2084;
  }

  switch (dwm_colorspace)//dxgi_colorspace)
  {
    case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
      return Linear;
    case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
      return sRGB;
    case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
    case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
      return G22;
    case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
    case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
    {
      if (rb.framebuffer_flags & (uint64_t)SK_FRAMEBUFFER_FLAG_FLOAT)
        return Linear; // Seems a 16-bit swapchain is always scRGB...
      else
        return SMPTE_2084;
    } break;
    // Pretty much only used by film
    case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P709:
    case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020:
      return G24;
    default:
      return NONE;
  }
}


sk_hwnd_cache_s::devcaps_s&
sk_hwnd_cache_s::getDevCaps (void) noexcept
{
  const DWORD dwNow = SK_timeGetTime ();

  if (devcaps.last_checked < dwNow - 250UL)
  {
    UINT32 uiNumPaths =  128;
    UINT32 uiNumModes = 1024;

    RECT                  rcWindow = { };
    GetWindowRect (hwnd, &rcWindow);

    if ( ERROR_SUCCESS ==
           GetDisplayConfigBufferSizes ( QDC_ONLY_ACTIVE_PATHS, &uiNumPaths,         &uiNumModes )
                                                              && uiNumPaths <= 32 &&  uiNumModes <= 32 )
    {
      SK_TLS *pTLS =
        SK_TLS_Bottom ();

      _Notnull_ auto *pathArray = (DISPLAYCONFIG_PATH_INFO *)pTLS->scratch_memory->ccd.display_paths.alloc (uiNumPaths);
      _Notnull_ auto *modeArray = (DISPLAYCONFIG_MODE_INFO *)pTLS->scratch_memory->ccd.display_modes.alloc (uiNumModes);

      if ( ERROR_SUCCESS == QueryDisplayConfig ( QDC_ONLY_ACTIVE_PATHS, &uiNumPaths, pathArray,
                                                                        &uiNumModes, modeArray, nullptr ) )
      {
        float bestIntersectArea = -1.0f;

        int ax1 = rcWindow.left,
            ax2 = rcWindow.right;
        int ay1 = rcWindow.top,
            ay2 = rcWindow.bottom;

        DISPLAYCONFIG_PATH_INFO *pOutput  = nullptr;
        bool                     bVirtual = false;

        for (auto idx = 0U; idx < uiNumPaths; ++idx)
        {
          auto *path =
            &pathArray [idx];

          if ( (path->                 flags & DISPLAYCONFIG_PATH_ACTIVE)
            && (path->sourceInfo.statusFlags & DISPLAYCONFIG_SOURCE_IN_USE) )
          {
            bVirtual =
              (path->flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE);

            DISPLAYCONFIG_SOURCE_MODE *pSourceMode =
              &modeArray [bVirtual ? path->sourceInfo.sourceModeInfoIdx
                                   : path->sourceInfo.modeInfoIdx ].sourceMode;

            RECT rect;
            rect.left   = pSourceMode->position.x;
            rect.top    = pSourceMode->position.y;
            rect.right  = pSourceMode->position.x + pSourceMode->width;
            rect.bottom = pSourceMode->position.y + pSourceMode->height;

            if (! IsRectEmpty (&rect))
            {
              int bx1 = rect.left;
              int by1 = rect.top;
              int bx2 = rect.right;
              int by2 = rect.bottom;

              int intersectArea =
                ComputeIntersectionArea (ax1, ay1, ax2, ay2, bx1, by1, bx2, by2);

              if (intersectArea > bestIntersectArea)
              {
                pOutput           = path;
                bestIntersectArea =
                  static_cast <float> (intersectArea);
              }
            }
          }
        }

        if (pOutput != nullptr)
        {
          bVirtual =
            (pOutput->flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE);

          devcaps.res.refresh =
            (double)pOutput->targetInfo.refreshRate.Numerator /
            (double)pOutput->targetInfo.refreshRate.Denominator;

          auto modeIdx =
            bVirtual ? pOutput->sourceInfo.sourceModeInfoIdx
                     : pOutput->sourceInfo.modeInfoIdx;

          devcaps.res.x = modeArray [modeIdx].sourceMode.width;
          devcaps.res.y = modeArray [modeIdx].sourceMode.height;

          devcaps.last_checked = dwNow;

          return devcaps;
        }
      }
    }

    HDC hDC =
      GetWindowDC (hwnd);

    if (hDC != 0)
    {
      devcaps.res.x       =          GetDeviceCaps (hDC,  HORZRES);
      devcaps.res.y       =          GetDeviceCaps (hDC,  VERTRES);
      devcaps.res.refresh = (double) GetDeviceCaps (hDC, VREFRESH);

      ReleaseDC (hwnd, hDC);
    }

    else
      devcaps.res = { 0 };

    devcaps.last_checked = dwNow;
  }

  return devcaps;
}


const wchar_t*
SK_Render_GetAPIName (SK_RenderAPI api)
{
  static const
    std::unordered_map <SK_RenderAPI, const wchar_t *>
      api_map {
        { SK_RenderAPI::D3D11,    L"D3D11"  }, { SK_RenderAPI::D3D12,  L"D3D12"  },
        { SK_RenderAPI::D3D9,     L"D3D9"   }, { SK_RenderAPI::D3D9Ex, L"D3D9Ex" },
        { SK_RenderAPI::OpenGL,   L"OpenGL" }, { SK_RenderAPI::D3D8,   L"D3D8"   },
        { SK_RenderAPI::DDraw,    L"DDraw"  }, { SK_RenderAPI::Glide,  L"Glide"  },
        { SK_RenderAPI::Reserved, L"N/A"    }
      };

  if (api_map.count (api) != 0)
    return api_map.at (api);

  SK_LOG0 ( ( L"Missing render API name mapping for %x", (unsigned int)api ),
              L"  FIXME!  " );

  return
    L"Unknown API";
}

uint32_t
SK_Render_GetVulkanInteropSwapChainType (IUnknown *swapchain) noexcept
{
  uint32_t  bVkInterop     = 0;
  UINT     uiVkInteropSize = 4;

  SK_ComQIPtr <IDXGISwapChain>
                   pSwapChain (swapchain);

  if ( pSwapChain.p != nullptr && SUCCEEDED (
       pSwapChain->GetPrivateData ( SKID_DXGI_VK_InteropSwapChain,
                                           &uiVkInteropSize,
                                            &bVkInterop ) )
     )
  {
    return bVkInterop;
  }

  return 0;
}


void
SK_RenderBackend_V2::updateActiveAPI (SK_RenderAPI _api)
{
  if (std::exchange (update_outputs, false))
  {
    updateOutputTopology ();
  }

  static SK_RenderAPI LastKnownAPI =
         SK_RenderAPI::Reserved;

  if (_api != SK_RenderAPI::Reserved && wcslen (name))
  {
    LastKnownAPI = _api;
                 return;
  }

  assert ( ReadULongAcquire (&thread) == (LONG)SK_Thread_GetCurrentId () ||
           LastKnownAPI               ==       SK_RenderAPI::Reserved );

  if ((device != nullptr || api == SK_RenderAPI::D3D12) && LastKnownAPI != api)
  {
    WriteULongRelease (&thread, SK_Thread_GetCurrentId ());

    SK_LOG0 ( ( L"SwapChain Presentation Thread has Priority=%i",
                GetThreadPriority (SK_GetCurrentThread ()) ),
                L"RenderBack" );

    SK_ComPtr <IDirect3DDevice9>   pDev9   = nullptr;
    SK_ComPtr <IDirect3DDevice9Ex> pDev9Ex = nullptr;
    SK_ComPtr <ID3D11Device>       pDev11  = nullptr;
    SK_ComPtr <ID3D12Device>       pDev12  = nullptr;

    if (device != nullptr)
    {
      if (SUCCEEDED (device->QueryInterface <IDirect3DDevice9Ex> (&pDev9Ex)))
      {
        reinterpret_cast <int &> (api) =
          ( static_cast <int> (SK_RenderAPI::D3D9  ) |
            static_cast <int> (SK_RenderAPI::D3D9Ex)  );

        wcsncpy (name, L"D3D9Ex", 7);
      }

      else if (SUCCEEDED (device->QueryInterface <IDirect3DDevice9> (&pDev9)))
      {
                 api  = SK_RenderAPI::D3D9;
        wcsncpy (name, L"D3D9  ", 7);
      }

      else if (SUCCEEDED (device->QueryInterface <ID3D12Device> (&pDev12)))
      {
        // Establish the API used this frame (and handle possible translation layers)
        //
        switch (SK_GetDLLRole ())
        {
          case DLL_ROLE::D3D8:
            api = SK_RenderAPI::D3D8On12;
            wcscpy (name, L"D3D8");
            break;
          case DLL_ROLE::DDraw:
            api = SK_RenderAPI::DDrawOn12;
            wcscpy (name, L"DDraw");
            break;
          default:
            api = SK_RenderAPI::D3D12;
            wcsncpy (name, L"D3D12 ", 7);
            break;
        }

        // Handle AMD interop
        //
        auto uiVkLayerType =
          SK_Render_GetVulkanInteropSwapChainType (swapchain);

        if (uiVkLayerType != SK_DXGI_VK_INTEROP_TYPE_NONE)
        {
          switch (uiVkLayerType)
          {
            case SK_DXGI_VK_INTEROP_TYPE_IK:
              wcsncpy (name, L"Vulkan-IK", 10);
              break;
            case SK_DXGI_VK_INTEROP_TYPE_NV:
            case SK_DXGI_VK_INTEROP_TYPE_AMD:
            {
              static bool bVulkan =
                GetModuleHandleW (L"vulkan-1.dll") != 0;

              if (bVulkan) wcsncpy (name, L"Vulkan-12", 10);
              else         wcsncpy (name, L"OpenGL-12", 10);
            } break;
            default:
              wcsncpy (name, L"Interop??", 10);
              break;
          }
        }
      }

      else if (SUCCEEDED (device->QueryInterface <ID3D11Device> (&pDev11)))
      {
        // Establish the API used this frame (and handle possible translation layers)
        //
        switch (SK_GetDLLRole ())
        {
          case DLL_ROLE::D3D8:
            api = SK_RenderAPI::D3D8On11;
            break;
          case DLL_ROLE::DDraw:
            api = SK_RenderAPI::DDrawOn11;
            break;
          default:
            if (! SK_GL_OnD3D11)
              api = SK_RenderAPI::D3D11;
            break;
        }

        if (api == SK_RenderAPI::D3D11)
        {
          if (SK_GL_OnD3D11)
          {
            wcsncpy (name, L"OpenGL-IK", 10);
          }

          else
          {
            auto uiVkLayerType =
              SK_Render_GetVulkanInteropSwapChainType (swapchain);

            if (uiVkLayerType != SK_DXGI_VK_INTEROP_TYPE_NONE)
            {
              switch (uiVkLayerType)
              {
                case SK_DXGI_VK_INTEROP_TYPE_IK:
                  wcsncpy (name, L"Vulkan-IK", 10);
                  break;
                case SK_DXGI_VK_INTEROP_TYPE_NV:
                case SK_DXGI_VK_INTEROP_TYPE_AMD:
                {
                  static bool bVulkan =
                    GetModuleHandleW (L"vulkan-1.dll") != 0;

                  if (bVulkan) wcsncpy (name, L"Vulkan-11", 10);
                  else         wcsncpy (name, L"OpenGL-11", 10);
                } break;
                default:
                  wcsncpy (name, L"Interop??", 10);
                  break;
              }
            }

            else
            {
              SK_ComPtr <IUnknown> pTest = nullptr;

              if (       SUCCEEDED (device->QueryInterface (IID_ID3D11Device5, (void **)&pTest))) {
                wcsncpy (name, L"D3D11.4", 8); // Creators Update
              } else if (SUCCEEDED (device->QueryInterface (IID_ID3D11Device4, (void **)&pTest))) {
                wcsncpy (name, L"D3D11.4", 8);
              } else if (SUCCEEDED (device->QueryInterface (IID_ID3D11Device3, (void **)&pTest))) {
                wcsncpy (name, L"D3D11.3", 8);
              } else if (SUCCEEDED (device->QueryInterface (IID_ID3D11Device2, (void **)&pTest))) {
                wcsncpy (name, L"D3D11.2", 8);
              } else if (SUCCEEDED (device->QueryInterface (IID_ID3D11Device1, (void **)&pTest))) {
                wcsncpy (name, L"D3D11.1", 8);
              } else {
                wcsncpy (name, L"D3D11 ", 7);
              }
            }
          }
        }

        if (     SK_GetDLLRole () == DLL_ROLE::D3D8)  {
          wcscpy (name, L"D3D8");
        }
        else if (SK_GetDLLRole () == DLL_ROLE::DDraw) {
          wcscpy (name, L"DDraw");
        }
      }

      else
      {
        api = SK_RenderAPI::Reserved;
        wcsncpy (name, L"UNKNOWN", 8);
      }
    }
  }

  else if (LastKnownAPI != api)
  {
    if (config.apis.OpenGL.hook)// && SK_GL_GetCurrentContext () != nullptr)
    {
      api = SK_RenderAPI::OpenGL;

#ifdef _DISPLAY_GL_VERSION
      static int major = 0,
                 minor = 0;

      SK_RunOnce (glGetIntegerv (GL_MAJOR_VERSION, &major));
      SK_RunOnce (glGetIntegerv (GL_MINOR_VERSION, &minor));

      if (major > 0) wsnprintf (name, 8,  L"GL %d.%d", major, minor);
      else
#endif
      wcsncpy (name, L"OpenGL", 7);
    }
  }
}





sk_hwnd_cache_s::sk_hwnd_cache_s (HWND wnd)
{
  update (wnd);
}

bool sk_hwnd_cache_s::update (HWND wnd) noexcept
{
  if (hwnd != wnd || last_changed == 0UL)
  {
    hwnd      = wnd;
    owner.tid =
      SK_GetWindowThreadProcessId (hwnd, &owner.pid);

    if ( 0 ==
           RealGetWindowClassW   (hwnd, class_name, 128) )
                                       *class_name = L'\0';
    if ( 0 ==
           InternalGetWindowText (hwnd, title,      128) )
                                       *title = L'\0';

    unicode = IsWindowUnicode  (hwnd);
    parent  = GetAncestor      (hwnd, GA_PARENT);

    if (*title != L'\0' || *class_name != L'\0')
      last_changed = SK_GetFramesDrawn ();

    return true;
  }

  return false;
}

ULONG64
__stdcall
SK_GetFramesDrawn_NonInline (void)
{
  return SK_GetFramesDrawn ();
}


const char*
HDRModeToStr (NV_HDR_MODE mode)
{
  switch (mode)
  {
    case NV_HDR_MODE_OFF:              return "Off";
    case NV_HDR_MODE_UHDA:             return "scRGB";
    case NV_HDR_MODE_EDR:              return "Extended Dynamic Range";
    case NV_HDR_MODE_SDR:              return "Standard Dynamic Range";
    case NV_HDR_MODE_DOLBY_VISION:     return "Dolby Vision";
    case NV_HDR_MODE_UHDA_PASSTHROUGH: return "HDR10";
    case NV_HDR_MODE_UHDA_NB:          return "Notebook HDR";
    default:                           return "Invalid";
  };
};

void
SK_D3D_SetupShaderCompiler (void)
{
  bool local_install = false;
  if (! SK_COMPAT_IsSystemDllInstalled (L"D3DCompiler_43.dll", &local_install))
  {
    SK_ImGui_Warning (L"Your system is missing the June 2010 DirectX Runtime.\t\t\n"
                      L"\n"
                      L"\t\t\t\t* Please install it as soon as possible.");
  }

  local_install = false;
  if (! SK_COMPAT_IsSystemDllInstalled (L"D3DCompiler_47.dll", &local_install))
  {
    if (! local_install)
    {
      //SK_D3D_UnpackShaderCompiler ();
    }
  }
}

HMODULE
SK_D3D_GetShaderCompiler (void)
{
  static           std::mutex        mtx;
  std::lock_guard <std::mutex> lock (mtx);

  static HMODULE hModCompiler =
    SK_LoadLibraryW (L"D3DCompiler_47.dll");

  if (hModCompiler != nullptr)
    return hModCompiler;

  SK_RunOnce (
  {
    for ( auto wszDLLName : { L"D3DCompiler_46.dll", L"D3DCompiler_45.dll",
                              L"D3DCompiler_44.dll", L"D3DCompiler_43.dll",
                              L"D3DCompiler_42.dll", L"D3DCompiler_41.dll",
                              L"D3DCompiler_40.dll" } )
    {
      hModCompiler =
        SK_LoadLibraryW (wszDLLName);

      if (hModCompiler != nullptr)
        break;
    }
  });

  return hModCompiler;
}

HRESULT
WINAPI
SK_D3D_Disassemble (_In_reads_bytes_(SrcDataSize) LPCVOID    pSrcData,
                    _In_                          SIZE_T     SrcDataSize,
                    _In_                          UINT       Flags,
                    _In_opt_                      LPCSTR     szComments,
                    _Out_                         ID3DBlob** ppDisassembly)
{
  using D3DDisassemble_pfn = HRESULT (WINAPI *)(LPCVOID,SIZE_T,UINT,LPCSTR,ID3DBlob**);

  static D3DDisassemble_pfn
        _D3DDisassemble =
        (D3DDisassemble_pfn)SK_GetProcAddress (SK_D3D_GetShaderCompiler (),
        "D3DDisassemble");

  if (_D3DDisassemble != nullptr)
    return _D3DDisassemble ( pSrcData, SrcDataSize, Flags,
                              szComments, ppDisassembly );

  return E_NOTIMPL;
}

HRESULT
WINAPI
SK_D3D_Reflect (_In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
                _In_                          SIZE_T  SrcDataSize,
                _In_                          REFIID  pInterface,
                _Out_                         void**  ppReflector)
{
  using D3DReflect_pfn = HRESULT (WINAPI *)(LPCVOID,SIZE_T,REFIID,void**);

  static D3DReflect_pfn
        _D3DReflect =
        (D3DReflect_pfn)SK_GetProcAddress (SK_D3D_GetShaderCompiler (),
        "D3DReflect");

  if (_D3DReflect != nullptr)
    return _D3DReflect (pSrcData, SrcDataSize, pInterface, ppReflector);

  return E_NOTIMPL;
}

HRESULT
WINAPI
SK_D3D_Compile (
  _In_reads_bytes_(SrcDataSize)           LPCVOID           pSrcData,
  _In_                                    SIZE_T            SrcDataSize,
  _In_opt_                                LPCSTR            pSourceName,
  _In_reads_opt_(_Inexpressible_(pDefines->Name != NULL))
                                    CONST D3D_SHADER_MACRO* pDefines,
  _In_opt_                                ID3DInclude*      pInclude,
  _In_opt_                                LPCSTR            pEntrypoint,
  _In_                                    LPCSTR            pTarget,
  _In_                                    UINT              Flags1,
  _In_                                    UINT              Flags2,
  _Out_                                   ID3DBlob**        ppCode,
  _Always_(_Outptr_opt_result_maybenull_) ID3DBlob**        ppErrorMsgs)
{
  using D3DCompile_pfn = HRESULT (WINAPI *)(LPCVOID,SIZE_T,LPCSTR,CONST D3D_SHADER_MACRO*,
                                            ID3DInclude*,LPCSTR,LPCSTR,UINT,UINT,
                                            ID3DBlob**,ID3DBlob**);

  static D3DCompile_pfn
        _D3DCompile =
        (D3DCompile_pfn)SK_GetProcAddress (SK_D3D_GetShaderCompiler (),
        "D3DCompile");

  if (_D3DCompile != nullptr)
    return _D3DCompile ( pSrcData, SrcDataSize, pSourceName,
                           pDefines, pInclude, pEntrypoint,
                             pTarget, Flags1, Flags2, ppCode,
                               ppErrorMsgs );

  return E_NOTIMPL;
}

#undef  __SK_SUBSYSTEM__
#define __SK_SUBSYSTEM__ L"RenderBase"

#ifndef DPI_ENUMS_DECLARED
typedef
  enum { PROCESS_DPI_UNAWARE           = 0,
         PROCESS_SYSTEM_DPI_AWARE      = 1,
         PROCESS_PER_MONITOR_DPI_AWARE = 2
       } PROCESS_DPI_AWARENESS;

typedef
  enum { MDT_EFFECTIVE_DPI = 0,
         MDT_ANGULAR_DPI   = 1,
         MDT_RAW_DPI       = 2,
         MDT_DEFAULT       = MDT_EFFECTIVE_DPI
       } MONITOR_DPI_TYPE;
#endif

#ifndef _DPI_AWARENESS_CONTEXTS_
DECLARE_HANDLE (DPI_AWARENESS_CONTEXT);
#ifndef DPI_AWARENESS_CONTEXT_UNAWARE
#define DPI_AWARENESS_CONTEXT_UNAWARE              ((DPI_AWARENESS_CONTEXT)-1)
#endif
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif
#endif

// Shcore.lib+dll, Windows 8.1
typedef HRESULT               (WINAPI* SetProcessDpiAwareness_pfn)      (PROCESS_DPI_AWARENESS);
typedef HRESULT               (WINAPI* GetProcessDpiAwareness_pfn)      (HANDLE, PROCESS_DPI_AWARENESS*);
// Shcore.lib+dll, Windows 8.1
typedef HRESULT               (WINAPI* GetDpiForMonitor_pfn)            (HMONITOR, MONITOR_DPI_TYPE, UINT*, UINT*);
// User32.lib + dll, Windows 10 v1607 (Creators Update)
typedef DPI_AWARENESS_CONTEXT (WINAPI* SetThreadDpiAwarenessContext_pfn)(DPI_AWARENESS_CONTEXT);

using GetThreadDpiAwarenessContext_pfn  =
                         DPI_AWARENESS_CONTEXT (WINAPI *)(void);

using GetAwarenessFromDpiAwarenessContext_pfn =
                         DPI_AWARENESS (WINAPI *)(DPI_AWARENESS_CONTEXT);

skWin32Module user32_dll;
skWin32Module shcore_dll;

DPI_AWARENESS_CONTEXT
WINAPI
SK_Display_GetThreadDpiAwarenessContext (void)
{
  assert (SK_IsWindows10OrGreater ());

  if (user32_dll == skWin32Module::Uninitialized)
      user32_dll  =
        SK_Modules->LoadLibrary (L"user32.dll");

  static auto       GetThreadDpiAwarenessContextFn = user32_dll.
    GetProcAddress <GetThreadDpiAwarenessContext_pfn>
                  ("GetThreadDpiAwarenessContext");

  if (GetThreadDpiAwarenessContextFn != nullptr)
    return GetThreadDpiAwarenessContextFn ();

  return nullptr;
}

DPI_AWARENESS
WINAPI
SK_Display_GetThreadDpiAwareness (void)
{
  DPI_AWARENESS_CONTEXT dpi_ctx =
    SK_Display_GetThreadDpiAwarenessContext ();

  if (dpi_ctx != nullptr)
  {
    assert (SK_IsWindows10OrGreater ());

    if (user32_dll == skWin32Module::Uninitialized)
        user32_dll  =
          SK_Modules->LoadLibrary (L"user32.dll");

    static auto       GetAwarenessFromDpiAwarenessContextFn = user32_dll.
      GetProcAddress <GetAwarenessFromDpiAwarenessContext_pfn>
                    ("GetAwarenessFromDpiAwarenessContext");

    if (GetAwarenessFromDpiAwarenessContextFn != nullptr)
      return GetAwarenessFromDpiAwarenessContextFn (dpi_ctx);
  }

  return DPI_AWARENESS_INVALID;
}

DPI_AWARENESS_CONTEXT
WINAPI
SK_Display_SetThreadDpiAwarenessContext (DPI_AWARENESS_CONTEXT dpi_ctx)
{
  assert (SK_IsWindows10OrGreater ());

  if (user32_dll == skWin32Module::Uninitialized)
      user32_dll  =
        SK_Modules->LoadLibrary (L"user32.dll");

  static auto       SetThreadDpiAwarenessContextFn = user32_dll.
    GetProcAddress <SetThreadDpiAwarenessContext_pfn>
                  ("SetThreadDpiAwarenessContext");

  if (SetThreadDpiAwarenessContextFn != nullptr)
    return SetThreadDpiAwarenessContextFn (dpi_ctx);

  return nullptr;
}

BOOL
SK_Display_IsProcessDPIAware (void)
{
  if (SK_IsWindows10OrGreater ())
  {
    auto awareness =
      SK_Display_GetThreadDpiAwareness ();

    return
      ( awareness != DPI_AWARENESS_INVALID &&
        awareness != DPI_AWARENESS_UNAWARE );
  }

  if (SK_IsWindows8Point1OrGreater ())
  {
    if (shcore_dll == skWin32Module::Uninitialized)
        shcore_dll  =
          SK_Modules->LoadLibrary (L"shcore.dll");

    static auto       GetProcessDpiAwarenessFn = shcore_dll.
      GetProcAddress <GetProcessDpiAwareness_pfn>
                    ("GetProcessDpiAwareness");

    if (GetProcessDpiAwarenessFn != nullptr)
    {
      PROCESS_DPI_AWARENESS awareness =
        PROCESS_DPI_UNAWARE;

      HRESULT hr =
        GetProcessDpiAwarenessFn (
          SK_GetCurrentProcess (),
            &awareness );

      if (SUCCEEDED (hr))
        return awareness;
    }
  }

  return
    IsProcessDPIAware ();
}

BOOL
SK_Display_IsThreadDPIAware (void)
{
  if (SK_IsWindows10OrGreater ())
  {
    auto awareness =
      SK_Display_GetThreadDpiAwareness ();

    return
      ( awareness != DPI_AWARENESS_INVALID &&
        awareness != DPI_AWARENESS_UNAWARE );
  }

  return
    SK_Display_IsProcessDPIAware ();
}

void
SK_Display_PushDPIScaling (void)
{
  DPI_AWARENESS_CONTEXT dpi_ctx =
    SK_Display_GetThreadDpiAwarenessContext ();

  if (dpi_ctx == nullptr)
    return;

  SK_TLS_Bottom ()->scratch_memory->dpi.dpi_ctx_stack.push (dpi_ctx);
}

void
SK_Display_PopDPIScaling (void)
{
  auto &dpi_stack =
    SK_TLS_Bottom ()->scratch_memory->dpi.dpi_ctx_stack;

  if (! dpi_stack.empty ())
  {
    SK_Display_SetThreadDpiAwarenessContext (
      dpi_stack.top ()
    );

    dpi_stack.pop ();
  }
}

bool SK_Display_IsDPIAwarenessUsingAppCompat (void)
{
  bool    bDPIAppCompat = false;

  DWORD   dwProcessSize = MAX_PATH;
  wchar_t wszProcessName [MAX_PATH + 2] = { };

  HANDLE hProc =
   SK_GetCurrentProcess ();

  QueryFullProcessImageName (
    hProc, 0,
      wszProcessName, &dwProcessSize
  );

  const wchar_t* wszKey        =
    LR"(Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers)";
  DWORD          dwDisposition = 0x00;
  HKEY           hKey          = nullptr;

  const LSTATUS status =
    RegCreateKeyExW ( HKEY_CURRENT_USER,
                        wszKey,      0,
                          nullptr, 0x0,
                          KEY_READ,
                             nullptr,
                               &hKey,
                                 &dwDisposition );

  if ( status == ERROR_SUCCESS &&
       hKey   != nullptr          )
  {
    wchar_t             wszKeyVal [2048] = { };
    DWORD len = sizeof (wszKeyVal) / 2;

    RegGetValueW (
      hKey, nullptr, wszProcessName, RRF_RT_REG_SZ,
            nullptr,  wszKeyVal, &len
    );

    bDPIAppCompat =
      ( StrStrIW (wszKeyVal, L"HIGHDPIAWARE") != nullptr );

    RegCloseKey (hKey);
  }

  return
    bDPIAppCompat;
}

void SK_Display_ForceDPIAwarenessUsingAppCompat (bool set)
{
  DWORD   dwProcessSize = MAX_PATH;
  wchar_t wszProcessName [MAX_PATH + 2] = { };

  HANDLE hProc =
   SK_GetCurrentProcess ();

  QueryFullProcessImageName (
    hProc, 0,
      wszProcessName, &dwProcessSize
  );

  const wchar_t* wszKey        =
    LR"(Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers)";
  DWORD          dwDisposition = 0x00;
  HKEY           hKey          = nullptr;

  const LSTATUS status =
    RegCreateKeyExW ( HKEY_CURRENT_USER,
                        wszKey,      0,
                          nullptr, 0x0,
                          KEY_READ | KEY_WRITE,
                             nullptr,
                               &hKey,
                                 &dwDisposition );

  if ( status == ERROR_SUCCESS &&
       hKey   != nullptr          )
  {
    wchar_t             wszOrigKeyVal [2048] = { };
    DWORD len = sizeof (wszOrigKeyVal) / 2;

    RegGetValueW (
      hKey, nullptr, wszProcessName, RRF_RT_REG_SZ,
            nullptr,  wszOrigKeyVal, &len
    );

    wchar_t *pwszHIGHDPIAWARE =
      StrStrIW (wszOrigKeyVal, L"HIGHDPIAWARE");


    if ((! set) && pwszHIGHDPIAWARE != nullptr)
    {
      wchar_t *pwszNextToken = pwszHIGHDPIAWARE + 13;
                              *pwszHIGHDPIAWARE = L'\0';

      std::wstring combined  = wszOrigKeyVal;
                   combined += L" ";
                   combined += pwszNextToken;

      wcsncpy_s ( wszOrigKeyVal,           len,
                  combined.c_str (), _TRUNCATE );

      StrTrimW (wszOrigKeyVal, L" ");

      if (wszOrigKeyVal [0] != L'\0')
      {
        RegSetValueExW (
          hKey, wszProcessName,
            0, REG_SZ,
              (BYTE *)wszOrigKeyVal,
                (DWORD)(( wcslen (wszOrigKeyVal) + 1 ) * sizeof (wchar_t))
        );
      }
      else
      {
        RegDeleteValueW (hKey, wszProcessName);
        RegCloseKey     (hKey);
        return;
      }
    }

    else if (set && pwszHIGHDPIAWARE == nullptr)
    {
      StrCatW  (wszOrigKeyVal, L" HIGHDPIAWARE");
      StrTrimW (wszOrigKeyVal, L" ");

      RegSetValueExW (
        hKey, wszProcessName,
          0, REG_SZ,
            (BYTE *)wszOrigKeyVal,
              (DWORD)(( wcslen (wszOrigKeyVal) + 1 ) * sizeof (wchar_t))
      );
    }

    RegFlushKey (hKey);
    RegCloseKey (hKey);
  }
}

void
SK_Display_SetMonitorDPIAwareness (bool bOnlyIfWin10)
{
  if (SK_IsWindows10OrGreater ())
  {
    SK_Display_SetThreadDpiAwarenessContext (
      DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    );

    return;
  }

  if (bOnlyIfWin10)
    return;

  if (SK_IsWindows8Point1OrGreater ())
  {
    if (shcore_dll == skWin32Module::Uninitialized)
        shcore_dll  =
          SK_Modules->LoadLibrary (L"shcore.dll");

    static auto       SetProcessDpiAwarenessFn = shcore_dll.
      GetProcAddress <SetProcessDpiAwareness_pfn>
                    ("SetProcessDpiAwareness");

    if (SetProcessDpiAwarenessFn != nullptr)
    {
      SetProcessDpiAwarenessFn (
        PROCESS_PER_MONITOR_DPI_AWARE
      );

      return;
    }
  }

  SetProcessDPIAware ();
}

void
SK_Display_ClearDPIAwareness (bool bOnlyIfWin10)
{
  if (SK_IsWindows10OrGreater ())
  {
    SK_Display_SetThreadDpiAwarenessContext (
      DPI_AWARENESS_CONTEXT_UNAWARE
    );

    return;
  }

  if (bOnlyIfWin10)
    return;

  if (SK_IsWindows8Point1OrGreater ())
  {
    if (shcore_dll == skWin32Module::Uninitialized)
        shcore_dll  =
          SK_Modules->LoadLibrary (L"shcore.dll");

    static auto       SetProcessDpiAwarenessFn = shcore_dll.
      GetProcAddress <SetProcessDpiAwareness_pfn>
                    ("SetProcessDpiAwareness");

    if (SetProcessDpiAwarenessFn != nullptr)
    {
      SetProcessDpiAwarenessFn (
        PROCESS_DPI_UNAWARE
      );

      return;
    }
  }
}

void
SK_Display_DisableDPIScaling (void)
{
  SK_PROFILE_FIRST_CALL

  if (! IsProcessDPIAware ())
  {
    bool bWasAppCompatAware =
      SK_Display_IsDPIAwarenessUsingAppCompat ();

    // Persistently disable DPI scaling problems so that initialization order doesn't matter
    SK_Display_ForceDPIAwarenessUsingAppCompat (true);
    SK_Display_SetMonitorDPIAwareness          (false);

    if ((! bWasAppCompatAware) && SK_Display_IsDPIAwarenessUsingAppCompat ())
    {
      FILETIME ftCreation {}, ftExit {},
               ftKernel   {}, ftUser {};

      if (GetProcessTimes (GetCurrentProcess (), &ftCreation, &ftExit, &ftKernel, &ftUser))
      {
        FILETIME                  ftNow = {};
        GetSystemTimeAsFileTime (&ftNow);

        ULARGE_INTEGER uliCreation, uliNow;

        uliCreation.LowPart  = ftCreation.dwLowDateTime;
        uliNow     .LowPart  = ftNow.     dwLowDateTime;

        uliNow     .HighPart = ftNow.     dwHighDateTime;
        uliCreation.HighPart = ftCreation.dwHighDateTime;

        ULONGLONG timeSinceCreation =
          (uliNow.QuadPart > uliCreation.QuadPart) ?
          (uliNow.QuadPart - uliCreation.QuadPart) : 0ULL;

        // If process started more than 5 seconds ago, let DPI scaling stay broken.
        //
        if (static_cast <double> (timeSinceCreation) / 10000000.0 < 5.0)
        {
          SK_RestartGame (nullptr,
            L"A one-time game restart is required to fix DPI Scaling issues in this game."
          );
        }

        else
        {
          SK_RunOnce (
            SK_LOGi0 (
              L"Auto-fix for DPI Scaling incompatibility not applied because process"
              L"has been running too long."
            );
          );
        }
      }
    }
  }


  if (SK_IsWindows10OrGreater ())
  {
    SK_Display_SetThreadDpiAwarenessContext (
      DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    );

    //return;
  }

  if (SK_IsWindows8Point1OrGreater ())
  {
    if (shcore_dll == skWin32Module::Uninitialized)
        shcore_dll  =
          SK_Modules->LoadLibrary (L"shcore.dll");

    static auto       SetProcessDpiAwarenessFn = shcore_dll.
      GetProcAddress <SetProcessDpiAwareness_pfn>
                    ("SetProcessDpiAwareness");

    if (SetProcessDpiAwarenessFn != nullptr)
    {
      SetProcessDpiAwarenessFn (
        PROCESS_PER_MONITOR_DPI_AWARE
      );
    }
  }
}

bool
SK_RenderBackend_V2::checkHDRState (void)
{
  if (swapchain.p == nullptr)
    return false;

  SK_ComQIPtr <IDXGISwapChain3> pSwap3 (swapchain.p);

  if (pSwap3.p != nullptr)
  {
    SK_DXGI_UpdateColorSpace (pSwap3.p);

    return
      isHDRCapable () && isHDRActive ();
  }

  return false;
}


HRESULT
SK_RenderBackend_V2::setDevice (IUnknown *pDevice)
{
  if (device.p == pDevice)
    return S_OK;

  else if (pDevice != nullptr)
  {
    bool already_set =
      device.p != nullptr;

    //SK_ComQIPtr <ID3D10Device> pDevice10 (pDevice);
    //if (pDevice10.p != nullptr)
    //{
    ////d3d10.device = pDevice10;
    //        device = pDevice10;
    //}
    //

    if (! already_set)
    {
      if (config.apis.dxgi.d3d11.hook)
      {
        SK_ComQIPtr <ID3D11Device> pDevice11 (pDevice);
        if (pDevice11.p != nullptr)// && (! SK_GL_OnD3D11))
        {
        //d3d11.device = pDevice11;
                device = pDevice;//pDevice11;
                api    = SK_RenderAPI::D3D11;

          SK_ComQIPtr <IDXGIDevice>
                       pDXGIDevice (pDevice);
          if (         pDXGIDevice != nullptr)
          {
            static HMODULE dcomp_dll =
              SK_LoadLibraryW (L"dcomp.dll");

            using DCompositionCreateDevice_pfn =
              HRESULT (WINAPI *)(IDXGIDevice*, REFIID, void**);

            static DCompositionCreateDevice_pfn
                  _DCompositionCreateDevice =
                  (DCompositionCreateDevice_pfn)SK_GetProcAddress (dcomp_dll,
                  "DCompositionCreateDevice");

            if (_DCompositionCreateDevice != nullptr) {
                _DCompositionCreateDevice (pDXGIDevice,
                         __uuidof (IDCompositionDevice),
                     (void **)&d3d11.composition.p);
            }
          }
        }
      }

      if (config.apis.dxgi.d3d12.hook)
      {
        SK_ComQIPtr <ID3D12Device> pDevice12 (pDevice);
        if (pDevice12.p != nullptr)
        {
        //d3d12.device = pDevice12;
                device = pDevice;//pDevice12;
                api    = SK_RenderAPI::D3D12;
        }
      }

      if (config.apis.d3d9.hook)
      {
        SK_ComQIPtr <IDirect3DDevice9> pDevice9 (pDevice);
        if (pDevice9.p != nullptr)
        {
          device = pDevice;
          api    = SK_RenderAPI::D3D9;
        }

        SK_ComQIPtr <IDirect3DDevice9Ex> pDevice9Ex (pDevice);
        if (pDevice9Ex.p != nullptr)
        {
          device = pDevice;
          api    = SK_RenderAPI::D3D9Ex;
        }
      }
    }

    if (already_set)
      return DXGI_ERROR_DEVICE_RESET;

    return S_OK;
  }

  else
  {
    device = nullptr;
    return DXGI_ERROR_DEVICE_REMOVED;
  }
}

const uint8_t
  edid_v1_header [] =
    { 0x00, 0xff, 0xff, 0xff,
      0xff, 0xff, 0xff, 0x00 };

const uint8_t
  edid_v1_descriptor_flag [] =
    { 0x00, 0x00 };

const char*
DXGIColorSpaceToStr (DXGI_COLOR_SPACE_TYPE space) noexcept;

#define EDID_LENGTH                        0x80
#define EDID_HEADER                        0x00
#define EDID_HEADER_END                    0x07

#define ID_MANUFACTURER_NAME               0x08
#define ID_MANUFACTURER_NAME_END           0x09

#define EDID_STRUCT_VERSION                0x12
#define EDID_STRUCT_REVISION               0x13

#define UNKNOWN_DESCRIPTOR           (uint8_t)1
#define DETAILED_TIMING_BLOCK        (uint8_t)2
#define DISPLAY_DESCRIPTOR_HEADER_SIZE        5
#define DISPLAY_DESCRIPTOR_DATA_SIZE         18

#define CTA_EXTENDED_TAG                    0x7
#define CTA_VSDB_TAG                        0x3

#define DETAILED_TIMING_DESCRIPTIONS_START 0x36
#define DETAILED_TIMING_DESCRIPTION_SIZE     18
#define NUM_DETAILED_TIMING_DESCRIPTIONS      4

#define DISPLAY_DESCRIPTOR_RANGE_LIMITS       0xFD
#define DISPLAY_DESCRIPTOR_PRODUCT_NAME       0xFC
#define DISPLAY_DESCRIPTOR_PRODUCT_NAME_TRUNC 0xA

// HDMI Forum Sink Capabilities
#define HFSC_HEADER_SIZE                      4
#define HFSC_DATA_BLOCK           (uint8_t)0x79
#define HFSC_IEEE_OUI                  0xc45dd8
#define FSR_IEEE_OUI                       0x1a

#pragma pack (push, 1)
typedef struct HF_VSDB
{
  // Byte 0: CTA-861 data block header
  uint8_t length                 : 5; // Bytes following this one
  uint8_t tag                    : 3; // 3 = Vendor-Specific Data Block

  // Bytes 1-3: HDMI Forum OUI C4-5D-D8, stored LSB first
  uint8_t oui [3];                    // { 0xD8, 0x5D, 0xC4 }

  // Byte 4
  uint8_t version;                    // 1

  // Byte 5
  uint8_t max_tmds_char_rate;         // x 5 MHz; 0 = max is <= 340 MHz

  // Byte 6
  uint8_t osd_disparity_3d       : 1;
  uint8_t dual_view_3d           : 1;
  uint8_t independent_view_3d    : 1;
  uint8_t lte_340mcsc_scramble   : 1; // Scrambling at <= 340 Mcsc
  uint8_t ccbpci                 : 1; // Color Content Bits Per Component Indication
  uint8_t cable_status           : 1;
  uint8_t rr_capable             : 1; // SCDC Read Request
  uint8_t scdc_present           : 1;

  // Byte 7
  uint8_t dc_30bit_420           : 1; // 10 bpc 4:2:0
  uint8_t dc_36bit_420           : 1; // 12 bpc 4:2:0
  uint8_t dc_48bit_420           : 1; // 16 bpc 4:2:0
  uint8_t uhd_vic                : 1;
  uint8_t max_frl_rate           : 4; // See HF_FRL_RATE

  // ---- Optional from here on: check length ----

  // Byte 8 (length >= 8)
  uint8_t fapa_start_location    : 1;
  uint8_t allm                   : 1; // Auto Low Latency Mode
  uint8_t fva                    : 1; // Fast VActive (Quick Frame Transport)
  uint8_t neg_mvrr               : 1; // Negative Mvrr values
  uint8_t cinema_vrr             : 1; // Deprecated
  uint8_t m_delta                : 1;
  uint8_t qms                    : 1; // Quick Media Switching
  uint8_t fapa_end_extended      : 1;

  // Byte 9 (length >= 10 for the complete VRR range)
  uint8_t vrr_min                : 6; // Hz; 0 = no VRR
  uint8_t vrr_max_hi             : 2; // Bits 9:8 of VRRmax

  // Byte 10
  uint8_t vrr_max_lo;                 // Bits 7:0 of VRRmax

  // Byte 11 (length >= 13 for the complete DSC info)
  uint8_t dsc_10bpc              : 1;
  uint8_t dsc_12bpc              : 1;
  uint8_t dsc_16bpc              : 1;
  uint8_t dsc_all_bpp            : 1;
  uint8_t qms_tfr_min            : 1;
  uint8_t qms_tfr_max            : 1;
  uint8_t dsc_native_420         : 1;
  uint8_t dsc_1p2                : 1; // VESA DSC 1.2a supported

  // Byte 12
  uint8_t dsc_max_slices         : 4; // Encoded, not a literal count
  uint8_t dsc_max_frl_rate       : 4; // See HF_FRL_RATE

  // Byte 13
  uint8_t dsc_total_chunk_kbytes : 6; // Bytes = 1024 * (1 + value)
  uint8_t reserved               : 2;
} HF_VSDB;
#pragma pack (pop)

inline uint8_t blockType_MonitorDescriptor (uint8_t* block) noexcept
{
  if (block     != 0 &&
      block [0] == 0 &&
      block [1] == 0 &&
      block [2] == 0 &&
      block [3] != 0 &&
     (block [4] == 0 || block [3] == DISPLAY_DESCRIPTOR_RANGE_LIMITS))
  {
    return
      block [3];
  }

  return
    UNKNOWN_DESCRIPTOR;
}

inline uint8_t blockType_CTAv3 (uint8_t* block) noexcept
{
  if (block     != 0 &&
      block [0] == 2 &&
      block [1] == 3)
  {
    return
      block [0];
  }

  return
    UNKNOWN_DESCRIPTOR;
}


std::string
SK_EDID_GetMonitorNameFromBlock ( uint8_t const* block )
{
  char name [14] = { };
  auto i         =  0;
  auto ptr       =
    (block + DISPLAY_DESCRIPTOR_HEADER_SIZE);

  do {
    name [i++] =
      (*ptr != DISPLAY_DESCRIPTOR_PRODUCT_NAME_TRUNC)
      ?*ptr++ : '\0';
  } while (i < 13);

  return name;
}

std::pair <uint16_t, uint16_t>
SK_EDID_GetMonitorVRRRange ( uint8_t const* block, uint32_t ieee_oui = HFSC_IEEE_OUI )
{
  auto min = 0ui16,
       max = 0ui16;
  auto ptr = (block);

  switch (ieee_oui)
  {
    case HFSC_IEEE_OUI:
    {
      min =  ptr [5] & 0x3f;
      max = (ptr [5] & 0xc0) << 2 | ptr [6];
    } break;

    case FSR_IEEE_OUI:
    {
      min = ptr [2];
      max = ptr [3];
    } break;

    default:
      break;
  }

  return { min, max };
}

SK_RenderBackend_V2::output_s::vrr_caps_s
SK_RenderBackend_V2::decodeEDIDForVRRCaps (uint8_t* edid, size_t length) const
{
  SK_RenderBackend_V2::output_s::vrr_caps_s vrr_caps = { 0, 0, "N/A" };

  if (edid == nullptr)
    return vrr_caps;

  unsigned int i        = 0;
  uint8_t*     block    = 0;
  uint8_t      checksum = 0;

  for (i = 0; i < length; ++i)
    checksum += edid [i];

  // Bad checksum, fail EDID
  if (checksum != 0)
  {
    SK_RunOnce (dll_log->Log (L"SK_EDID_Parse (...): Checksum fail"));
    //return vrr_caps;
  }

  if ( 0 != memcmp ( (const char*)edid          + EDID_HEADER,
                     (const char*)edid_v1_header, EDID_HEADER_END + 1 ) )

  {
    dll_log->Log (L"SK_EDID_Parse (...): Not V1 Header");

    // Not a V1 header
    return vrr_caps;
  }

  // Monitor name and timings
  block =
    &edid [DETAILED_TIMING_DESCRIPTIONS_START];

  uint8_t *end =
    &edid [length - 1];

  while (block < end - 2)
  {
    uint8_t type =
      blockType_CTAv3 (block);

    switch (type)
    {
      case DETAILED_TIMING_BLOCK:
      {
        const unsigned int ver = block [1];
        const unsigned int off = block [2];

        if (block + off >= end) {
          block = end;
          continue;
        }

        // Data Block Collection
        if (ver == 3)
        {
          for ( i = 4   ;
                i < off ;
                i += (block [i] & 0x1f) + 1 )
          {
            const uint8_t size = 
              (block [i] & 0x1f);
            const uint8_t tag  =
              (block [i] & 0xe0) >> 5;

            switch (tag)
            {
              // Extended Tag
              case CTA_EXTENDED_TAG:
              {
                // HDMI Forum Sink Capabilities (the normal one)
                if (block [i + 1] == HFSC_DATA_BLOCK)
                {
                  if (size >= 10) // VRR Range is optional; stored in bytes 9 and 10.
                  {
                    auto vrr_range =
                      SK_EDID_GetMonitorVRRRange (&block [i + HFSC_HEADER_SIZE]);

                    if (vrr_range.first != vrr_range.second &&
                        vrr_range.first != 0) // If min VRR Range is 0, VRR is Unsupported
                    {
                      return
                        { vrr_range.first, vrr_range.second, "HDMI 2.1 VRR" };
                    }
                  }
                }
              } break;

              // VDSB
              case CTA_VSDB_TAG:
              {
                const unsigned int oui =
                  (block [i + 3] << 16) +
                  (block [i + 2] <<  8) +
                   block [i + 1];

                switch (oui)
                {
                  // HDMI Forum Sink Capabilities (as part of VSDB)
                  case HFSC_IEEE_OUI:
                  {
                    if (size >= 10) // VRR Range is optional; stored in bytes 9 and 10.
                    {
                      auto vrr_range =
                        SK_EDID_GetMonitorVRRRange (&block [i + HFSC_HEADER_SIZE], oui);

                      if (vrr_range.first != vrr_range.second &&
                          vrr_range.first != 0) // If min VRR Range is 0, VRR is Unsupported
                      {
                        return
                          { vrr_range.first, vrr_range.second, "HDMI 2.1 VRR" };
                      }
                    }
                  } break;
                  case FSR_IEEE_OUI:
                  {
                    if (size >= 8)
                    {
                      auto vrr_range =
                        SK_EDID_GetMonitorVRRRange (&block [i + HFSC_HEADER_SIZE], oui);

                      if (vrr_range.first != vrr_range.second)
                      {
                        if (SK_ADL_CountActiveGPUs ())
                          return { vrr_range.first, vrr_range.second, "AMD FreeSync"      };
                        else
                          return { vrr_range.first, vrr_range.second, "VESA AdaptiveSync" };
                      }
                    }

                    else
                    {
                      SK_LOGi0 (L"Unexpected AdaptiveSync Range Size: %d-bytes", size);
                    }
                  }
                  default:
                    break;
                }
              } break;

              default:
                break;
            }
          }
        }

        block += std::max (1u, off);
      } break;

      default:
      case UNKNOWN_DESCRIPTOR:
      {
        ++block;
      } break;
    }
  }

  block = &edid [DETAILED_TIMING_DESCRIPTIONS_START];
  end   = &edid [length - 1];

  while (block < end - 5)
  {
    uint8_t type =
      blockType_MonitorDescriptor (block);

    switch (type)
    {
      case DETAILED_TIMING_BLOCK:
        block += DETAILED_TIMING_DESCRIPTION_SIZE;
        break;

      case DISPLAY_DESCRIPTOR_PRODUCT_NAME:
      {
        block += DISPLAY_DESCRIPTOR_DATA_SIZE;
      } break;

      case DISPLAY_DESCRIPTOR_RANGE_LIMITS:
      {
#if 0
        uint16_t range_min = 0,
                 range_max = 0;

        range_min = block [5];
        range_max = block [6];

        if (block [4] & 0x1) range_min += 255;
        if (block [4] & 0x2) range_max += 255;

        if (range_min != range_max)
        {
          // No idea what VRR tech is in use, just report Variable Refresh.
          return
            { range_min, range_max, "Variable Refresh" };
        }
#endif

        block += DISPLAY_DESCRIPTOR_DATA_SIZE;
      } break;

      default:
      case UNKNOWN_DESCRIPTOR:
      {
        ++block;
      } break;
    }
  }

  return
    vrr_caps;
}

std::string
SK_RenderBackend_V2::decodeEDIDForName (uint8_t *edid, size_t length) const
{
  if (edid == nullptr)
    return "";

  std::string edid_name;

  unsigned int i        = 0;
  uint8_t*     block    = 0;
  uint8_t      checksum = 0;

  for (i = 0; i < length; ++i)
    checksum += edid [i];

  // Bad checksum, fail EDID
  if (checksum != 0)
  {
    SK_RunOnce (dll_log->Log (L"SK_EDID_Parse (...): Checksum fail"));
    //return "";
  }

  if ( 0 != memcmp ( (const char*)edid          + EDID_HEADER,
                     (const char*)edid_v1_header, EDID_HEADER_END + 1 ) )

  {
    dll_log->Log (L"SK_EDID_Parse (...): Not V1 Header");

    // Not a V1 header
    return "";
  }

  // Monitor name and timings
  block =
    &edid [DETAILED_TIMING_DESCRIPTIONS_START];

  uint8_t *end =
    &edid [length - 1];

  while (block < end)
  {
    uint8_t type =
      blockType_MonitorDescriptor (block);

    switch (type)
    {
      case DETAILED_TIMING_BLOCK:
        block += DETAILED_TIMING_DESCRIPTION_SIZE;
        break;

      case DISPLAY_DESCRIPTOR_PRODUCT_NAME:
      {
        uint8_t vendorString [5] = { };

        vendorString [0] =  (edid [8] >> 2   & 31)
                                             + 64;
        vendorString [1] = ((edid [8]  & 3) << 3) |
                            (edid [9] >> 5)  + 64;
        vendorString [2] =  (edid [9]  & 31) + 64;

        edid_name = (const char *)vendorString;
        edid_name += " ";
        edid_name +=
          SK_EDID_GetMonitorNameFromBlock (block);

        const bool one_pt_4 =
          ((((unsigned) edid [10]) & 0xffU) == 4);

#define EDID_LOG2(x) {                              \
          if (one_pt_4) SK_LOG2 (x, L" EDID 1.4 "); \
          else          SK_LOG2 (x, L" EDID 1.3 "); }

        EDID_LOG2 ( ( L"SK_EDID_Parse (...): [ Name: %hs ]",
                      edid_name.c_str () ) );

        block += DISPLAY_DESCRIPTOR_DATA_SIZE;
      } break;

      default:
      case UNKNOWN_DESCRIPTOR:
      {
        ++block;
      } break;
    }
  }

  return edid_name;
}

POINT
SK_RenderBackend_V2::decodeEDIDForNativeRes (uint8_t* edid, size_t length) const
{
  if (edid == nullptr)
    return { 0, 0 };

  unsigned int   i = 0;
  uint8_t checksum = 0;

  for (i = 0; i < length; ++i)
    checksum += edid [i];

  // Bad checksum, fail EDID
  if (checksum != 0)
  {
    SK_RunOnce (dll_log->Log (L"SK_EDID_Parse (...): Checksum fail"));
    //return { };
  }

  if (0 != memcmp ((const char*)edid + EDID_HEADER,
                   (const char*)edid_v1_header, EDID_HEADER_END + 1))

  {
    dll_log->Log (L"SK_EDID_Parse (...): Not V1 Header");

    // Not a V1 header
    return { };
  }

  POINT ret = {
    ( (edid [58] >> 4) << 8) | edid [56],
    ( (edid [61] >> 4) << 8) | edid [59]
  };

  return ret;
}


//#include "../depends/include/nvapi/nvapi_lite_common.h"

static
const GUID
      GUID_CLASS_MONITOR =
    { 0x4d36e96e, 0xe325, 0x11ce, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 };

static
const GUID
      GUID_DEVINTERFACE_MONITOR =
    { 0xe6f07b5f, 0xee97, 0x4a90, 0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7 };

std::wstring
SK_GetKeyPathFromHKEY (HKEY& key)
{
  std::wstring keyPath;

  if (key != nullptr)
  {
    typedef DWORD (__stdcall *NtQueryKey_pfn)(
                       HANDLE KeyHandle,
                       int    KeyInformationClass,
                       PVOID  KeyInformation,
                       ULONG  Length,
                       PULONG ResultLength );

    static
      NtQueryKey_pfn    NtQueryKey =
      reinterpret_cast <NtQueryKey_pfn> (
        SK_GetProcAddress ( L"NtDll.dll",
                             "NtQueryKey" ) );

    if (NtQueryKey != nullptr)
    {
      DWORD size   = 0;
      DWORD result = 0;

      result =
        NtQueryKey (key, 3, nullptr, 0, &size);

      if (result == STATUS_BUFFER_TOO_SMALL)
      {
        size += 2;

        wchar_t* buffer =
          new (std::nothrow) wchar_t [size / sizeof (wchar_t)];

        if (buffer != nullptr)
        {
          result =
            NtQueryKey (key, 3, buffer, size, &size);

          if (result == STATUS_SUCCESS)
          {
            buffer [size / sizeof (wchar_t)] = L'\0';

            keyPath =
              std::wstring (buffer + 2);
          }

          delete [] buffer;
        }
      }
    }
  }

  return
    keyPath;
}

void
SK_RBkEnd_UpdateMonitorName ( SK_RenderBackend_V2::output_s& display,
                              DXGI_OUTPUT_DESC&              outDesc )
{
  const SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  if (*display.name == L'\0')
  {
    std::string edid_name;

    UINT devIdx = display.idx;

    wcscpy (display.name, L"UNKNOWN");

    bool nvSuppliedEDID = false;

    DWORD sizeofEDID = 0;
    auto  EDID_Data  =
      std::make_unique <uint8_t []> (NV_EDID_DATA_SIZE_MAX);

    // Use the EDID from system registry, this code is provided only to bypass
    //   corrupted EDIDs written by older versions of CRU if necessary.
#if 1
    if (sk::NVAPI::nv_hardware != false)
    {
      NvPhysicalGpuHandle nvGpuHandles [NVAPI_MAX_PHYSICAL_GPUS] = {     };
      NvU32               nvGpuCount                             =       0;
      NvDisplayHandle     nvDisplayHandle                        = nullptr;
      NvU32               nvOutputId  = std::numeric_limits <NvU32>::max ();
      NvU32               nvDisplayId = std::numeric_limits <NvU32>::max ();

      if ( NVAPI_OK ==
             NvAPI_GetAssociatedNvidiaDisplayHandle (
               SK_FormatString (R"(%ws)", outDesc.DeviceName).c_str (),
                 &nvDisplayHandle
             ) &&
           NVAPI_OK ==
             NvAPI_GetAssociatedDisplayOutputId (nvDisplayHandle, &nvOutputId) &&
           NVAPI_OK ==
             NvAPI_GetPhysicalGPUsFromDisplay   (nvDisplayHandle, nvGpuHandles,
                                                                 &nvGpuCount)  &&
           NVAPI_OK ==
             NvAPI_SYS_GetDisplayIdFromGpuAndOutputId (
               nvGpuHandles [0], nvOutputId,
                                &nvDisplayId
             )
         )
      {
        NV_EDID edid = {         };
        edid.version = NV_EDID_VER;

        NvU32 last_edid_id = 0;

        while ( NVAPI_OK ==
                  NvAPI_GPU_GetEDID (
                    nvGpuHandles [0],
                    nvDisplayId, &edid
                  ) )
        {
          static_assert (NV_EDID_DATA_SIZE == 256);

          if (edid.offset     > NV_EDID_DATA_SIZE_MAX - NV_EDID_DATA_SIZE ||
              edid.sizeofEDID > NV_EDID_DATA_SIZE_MAX)
          {
            SK_LOGi0 (L"NvAPI_GPU_GetEDID (...) buffer overrun!");
            sizeofEDID = 0;

            break;
          }

          if (last_edid_id == 0)
              last_edid_id = edid.edidId;

          // EDID was updated in the middle of reading... start over!
          else if (last_edid_id != edid.edidId)
          {        last_edid_id  = edid.edidId;
                                   edid.offset = 0;
                                   continue;
          }

          memcpy (&EDID_Data [edid.offset],
                              edid.EDID_Data, NV_EDID_DATA_SIZE);

          sizeofEDID = edid.sizeofEDID;

          if (edid.sizeofEDID > NV_EDID_DATA_SIZE &&
              edid.offset     < edid.sizeofEDID)
          {
            edid.offset += NV_EDID_DATA_SIZE;

            continue;
          }

          if (edid.sizeofEDID > NV_EDID_DATA_SIZE)
          {
            SK_LOGi0 (
              L"NvAPI_GPU_GetEDID (...) multi-page read returned %d-bytes of data.",
                  edid.sizeofEDID
            );
          }

          break;
        }

        if (sizeofEDID != 0)
        {
          auto vrr_caps =
            rb.decodeEDIDForVRRCaps (EDID_Data.get (), sizeofEDID);

          if (vrr_caps.min_refresh != vrr_caps.max_refresh &&
              vrr_caps.min_refresh != 0)
          {
            display.vrr.min_refresh = vrr_caps.min_refresh;
            display.vrr.max_refresh = vrr_caps.max_refresh;

            strncpy_s ( display.vrr.type, 31,
                        display.nvapi.true_gsync ?
                                 "NVIDIA G-SYNC" : vrr_caps.type, _TRUNCATE );
          }

          edid_name =
            rb.decodeEDIDForName      (EDID_Data.get (), sizeofEDID);
          auto nativeRes =
            rb.decodeEDIDForNativeRes (EDID_Data.get (), sizeofEDID);

          if (                      nativeRes.x != 0 &&
                                    nativeRes.y != 0 )
          { display.native.width  = nativeRes.x;
            display.native.height = nativeRes.y;
          }

          if (config.display.dump_raw_edid)
          {
            if (! edid_name.empty ())
            {
              nvSuppliedEDID = true;

              std::wstring fname =
                SK_FormatStringW (LR"(%ws\edid_%hs_nvapi.dat)", SK_GetConfigPath (),
                                 edid_name.c_str ());
              FILE* fEDID = _wfopen (fname.c_str (), L"wb");
              if (  fEDID != nullptr)
              {
                fwrite (EDID_Data.get (), sizeofEDID, 1, fEDID);
                fclose (fEDID);
              }
            }
          }
        }
      }
    }
#endif

    *display.name = L'\0';

     //@TODO - ELSE: Test support for various HDR colorspaces.

    DISPLAY_DEVICEW        disp_desc = { };
    disp_desc.cb = sizeof (disp_desc);

    if (EnumDisplayDevices ( outDesc.DeviceName, 0,
                               &disp_desc, EDD_GET_DEVICE_INTERFACE_NAME ))
    {
      if (! nvSuppliedEDID)
      {
        HDEVINFO devInfo = // Do not invoke SK_SetupDiGetClassDevsExW, this may be called before HID is initialized
          SetupDiGetClassDevsExW ( &GUID_CLASS_MONITOR,
                                     nullptr, nullptr,
                                       DIGCF_PRESENT,
                                         nullptr, nullptr, nullptr );

        if (devInfo != nullptr)
        {
          wchar_t   wszDevName [ 64] = { };
          wchar_t   wszDevInst [128] = { };
          wchar_t* pwszTok           = nullptr;

          swscanf (disp_desc.DeviceID, LR"(\\?\DISPLAY#%63ws)", wszDevName);

          pwszTok =
            StrStrIW (wszDevName, L"#");

          if (pwszTok != nullptr)
          {
            *pwszTok = L'\0';
            wcsncpy_s ( wszDevInst,  128,
                        pwszTok + 1, _TRUNCATE );

            pwszTok =
              StrStrIW (wszDevInst, L"#");

            if (pwszTok != nullptr)
               *pwszTok  = L'\0';

            sizeofEDID = NV_EDID_DATA_SIZE_MAX;

            DWORD   dwType = REG_NONE;
            LRESULT lStat  =
              RegGetValueW ( HKEY_LOCAL_MACHINE,
                SK_FormatStringW ( LR"(SYSTEM\CurrentControlSet\Enum\DISPLAY\)"
                                   LR"(%ws\%ws\Device Parameters)",
                                     wszDevName, wszDevInst ).c_str (),
                              L"EDID",
                                RRF_RT_REG_BINARY, &dwType,
                                  EDID_Data.get (), &sizeofEDID);

            if (ERROR_SUCCESS == lStat)
            {
              if (sizeofEDID < 256)
              {
                // There's no VRR information here...
                SK_LOGi0 (L"EDID cached in system registry is shorter than expected: %d-bytes!", sizeofEDID);
              }

              auto vrr_caps =
                rb.decodeEDIDForVRRCaps (EDID_Data.get (), sizeofEDID);

              if (vrr_caps.min_refresh != vrr_caps.max_refresh &&
                  vrr_caps.min_refresh != 0)
              {
                display.vrr.min_refresh = vrr_caps.min_refresh;
                display.vrr.max_refresh = vrr_caps.max_refresh;

                strncpy_s ( display.vrr.type, 31,
                            display.nvapi.true_gsync ?
                                     "NVIDIA G-SYNC" : vrr_caps.type, _TRUNCATE );

                // These caps will be updated in real-time on NVIDIA hardware if NVAPI is enabled.
                if (sk::NVAPI::nv_hardware == false)
                {
                  auto &monitor_caps =
                    display.nvapi.monitor_caps;

                  monitor_caps.data.caps.supportVRR            = true;
                  monitor_caps.data.caps.currentlyCapableOfVRR = true; // A wild guess w/o NVAPI
                }
              }

              edid_name =
                rb.decodeEDIDForName (EDID_Data.get (), sizeofEDID);

              auto nativeRes =
                rb.decodeEDIDForNativeRes (EDID_Data.get (), sizeofEDID);

              if (                      nativeRes.x != 0 &&
                                        nativeRes.y != 0 )
              { display.native.width  = nativeRes.x;
                display.native.height = nativeRes.y;
              }
            }
          }
        }
      }

      if (EnumDisplayDevices (outDesc.DeviceName, 0, &disp_desc, 0))
      {
        if (config.system.log_level > 0)
        {
          if (SK_GetCurrentRenderBackend ().display_crc [display.idx] == 0)
          {
            dll_log->Log ( L"[Output Dev] DeviceName: %ws, devIdx: %lu, DeviceID: %ws",
                             disp_desc.DeviceName, devIdx,
                               disp_desc.DeviceID );
          }
        }

        swprintf ( display.name, edid_name.empty () ?
                                    LR"(%ws (%ws))" :
                                      L"%hs",
                     edid_name.empty ()       ?
                       disp_desc.DeviceString :
      (const WCHAR *)edid_name.c_str (),
                         disp_desc.DeviceName );
      }
    }
  }
}

void
SK_WDDM_CAPS::init (D3DKMT_HANDLE hAdapter)
{
  D3DKMT_QUERYADAPTERINFO
         queryAdapterInfo                       = { };
         queryAdapterInfo.AdapterHandle         = hAdapter;
         queryAdapterInfo.Type                  = KMTQAITYPE_DRIVERVERSION;
         queryAdapterInfo.PrivateDriverData     = &version;
         queryAdapterInfo.PrivateDriverDataSize = sizeof (D3DKMT_DRIVERVERSION);

  SK_D3DKMT_QueryAdapterInfo (&queryAdapterInfo);

         queryAdapterInfo.Type                  = KMTQAITYPE_WDDM_3_0_CAPS;
         queryAdapterInfo.PrivateDriverData     = &_3_0;
         queryAdapterInfo.PrivateDriverDataSize = sizeof (D3DKMT_WDDM_3_0_CAPS);

  SK_D3DKMT_QueryAdapterInfo (&queryAdapterInfo);

         queryAdapterInfo.Type                  = KMTQAITYPE_WDDM_2_9_CAPS;
         queryAdapterInfo.PrivateDriverData     = &_2_9;
         queryAdapterInfo.PrivateDriverDataSize = sizeof (D3DKMT_WDDM_2_9_CAPS);

  SK_D3DKMT_QueryAdapterInfo (&queryAdapterInfo);

         queryAdapterInfo.Type                  = KMTQAITYPE_WDDM_2_7_CAPS;
         queryAdapterInfo.PrivateDriverData     = &_2_7;
         queryAdapterInfo.PrivateDriverDataSize = sizeof (D3DKMT_WDDM_2_7_CAPS);

  SK_D3DKMT_QueryAdapterInfo (&queryAdapterInfo);

  // For Windows 10, just fill-in WDDM 2.9 values using what's available.
  if (version < KMT_DRIVERVERSION_WDDM_2_9)
  {
    _2_9.HwSchEnabled      = _2_7.HwSchEnabled;
    _2_9.HwSchSupportState = _2_7.HwSchSupported ? DXGK_FEATURE_SUPPORT_STABLE
                                                 : DXGK_FEATURE_SUPPORT_EXPERIMENTAL;
  }
}

void
SK_RenderBackend_V2::queueUpdateOutputs (void) noexcept
{
  update_outputs = true;
}

void
SK_RenderBackend_V2::updateWDDMCaps (SK_RenderBackend_V2::output_s *pDisplay)
{
  if (D3DKMTOpenAdapterFromGdiDisplayName == nullptr)
      D3DKMTOpenAdapterFromGdiDisplayName = SK_GetProcAddress (L"gdi32.dll",
     "D3DKMTOpenAdapterFromGdiDisplayName");

  if (D3DKMTOpenAdapterFromGdiDisplayName != nullptr)
  {
    if (adapter.d3dkmt != 0)
    {
      D3DKMT_CLOSEADAPTER
        closeAdapter;
        closeAdapter.hAdapter = adapter.d3dkmt;

      if (SUCCEEDED (SK_D3DKMT_CloseAdapter (&closeAdapter)))
      {
        SK_LOG1 ( ( L"SK_D3DKMT_CloseAdapter successful for %ws", pDisplay->gdi_name ),
                      __SK_SUBSYSTEM__ );

        adapter.d3dkmt        = 0;
        adapter.VidPnSourceId = 0;
        adapter.luid.HighPart = 0;
        adapter.luid.LowPart  = 0;
      }
    }

    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME
      openAdapter = { };

    wcsncpy_s ( openAdapter.DeviceName, 31,
                    pDisplay->gdi_name, _TRUNCATE );

    if ( STATUS_SUCCESS ==
           ((D3DKMTOpenAdapterFromGdiDisplayName_pfn)
             D3DKMTOpenAdapterFromGdiDisplayName)(&openAdapter) )
    {
      SK_LOG1 ( (L"D3DKMTOpenAdapterFromGdiDisplayName successful for %ws, VidPnSourceId=%lu",
                 pDisplay->gdi_name, openAdapter.VidPnSourceId ),
                 __SK_SUBSYSTEM__ );

      adapter.d3dkmt        = openAdapter.hAdapter;
      adapter.VidPnSourceId = openAdapter.VidPnSourceId;
      adapter.luid.HighPart = openAdapter.AdapterLuid.HighPart;
      adapter.luid.LowPart  = openAdapter.AdapterLuid.LowPart;

    //SK_ReleaseAssert (adapter.luid == openAdapter.AdapterLuid);
    }

    else
    {
      SK_LOG0 ( (L"D3DKMTOpenAdapterFromGdiDisplayName unsuccessful for %ws", pDisplay->gdi_name ),
                 __SK_SUBSYSTEM__ );

      adapter.d3dkmt        = 0;
      adapter.VidPnSourceId = 0;
      adapter.luid.HighPart = 0;
      adapter.luid.LowPart  = 0;
    }

    if (adapter.d3dkmt != 0)
    {
      if (D3DKMTGetMultiPlaneOverlayCaps == nullptr)
          D3DKMTGetMultiPlaneOverlayCaps = SK_GetProcAddress (L"gdi32.dll",
         "D3DKMTGetMultiPlaneOverlayCaps");

      pDisplay->mpo_planes = 0;

      if (D3DKMTGetMultiPlaneOverlayCaps != nullptr)
      {
        D3DKMT_GET_MULTIPLANE_OVERLAY_CAPS caps = {};

        caps.hAdapter      = openAdapter.hAdapter;
        caps.VidPnSourceId = adapter.VidPnSourceId;

        if ( ((D3DKMTGetMultiPlaneOverlayCaps_pfn)
               D3DKMTGetMultiPlaneOverlayCaps)(&caps) == STATUS_SUCCESS )
        {
          pDisplay->mpo_planes = caps.MaxRGBPlanes; // Don't care about YUV planes, this is a game!

          if (pDisplay == &displays [active_display] && config.display.warn_no_mpo_planes && pDisplay->mpo_planes <= 1)
          {
            SK_RunOnce (
              SK_ImGui_Warning (L"MPOs are not active, consider restarting your driver.")
            );
          }

          // MPOs can be disabled through the registry!
          else if (isMPODisabled ( ))
          {
            if (pDisplay == &displays[active_display] && config.display.warn_no_mpo_planes && pDisplay->mpo_planes > 1)
            {
              SK_RunOnce(
                SK_ImGui_Warning (L"MPOs are available but disabled through the registry; use SKIF to re-enable.")
              );
            }
          }
        }
      }

      pDisplay->wddm_caps.init (adapter.d3dkmt);
    }
  }
}

bool
SK_RenderBackend_V2::routeAudioForDisplay ( const output_s *pDisplay,
                                            bool            force_update ) const
{
  bool routed = false;

  if (! pDisplay)
    return routed;

  if (_wcsicmp (pDisplay->audio.paired_device, L"System Default"))
  {
    if (_wcsicmp (pDisplay->audio.paired_device, L"No Preference"))
    {
      routed =
        SK_WASAPI_EndPointMgr->setPersistedDefaultAudioEndpoint (
          GetCurrentProcessId (), eRender, pDisplay->audio.paired_device, force_update
        );
    }
  }
  
  else
  {
    routed =
      SK_WASAPI_EndPointMgr->setPersistedDefaultAudioEndpoint (
        GetCurrentProcessId (), eRender, L"", force_update
      );
  }

  return routed;
}

bool
SK_RenderBackend_V2::assignOutputFromHWND (HWND hWndContainer)
{
  RECT                              rectOutputWindow = { };
  SK_GetWindowRect (hWndContainer, &rectOutputWindow);

  auto pContainer =
    getContainingOutput (rectOutputWindow);

  output_s* pOutput = nullptr;

////for ( auto& display : displays )
////{
////  if ( pContainer          != nullptr &&
////       pContainer->monitor == display.monitor )
////  {
////    pOutput = &display;
////    break;
////  }
////}

  // Fallback to whatever has been assigned to rb.monitor
  if (pOutput == nullptr)
  {
    for ( auto& display : displays )
    {
      if (display.attached     &&
          display.monitor != 0 &&
          display.monitor == monitor)
      {
        pOutput = &display;

        MONITORINFOEXW
          minfoex        = { };
          minfoex.cbSize = sizeof (MONITORINFOEXW);

        if (GetMonitorInfoW (display.monitor, &minfoex))
        {
          wcsncpy_s ( display.gdi_name, 31,
                      minfoex.szDevice, _TRUNCATE );
        }

        break;
      }
    }
  }

  if (pOutput != nullptr)
  {
    auto& display = *pOutput;

    wcsncpy_s ( display_name,        128,
                display.name, _TRUNCATE );

    updateWDDMCaps (pOutput);

    // Late init
    if (monitor != display.monitor)
        monitor  = display.monitor;

    active_display = static_cast <int> (
      ((intptr_t)&display -
       (intptr_t)&displays [0]) /
sizeof (output_s));

    // TODO: Refactor to eliminate "gsync_state"
    if (! sk::NVAPI::nv_hardware)
    {
      gsync_state.capable =
        display.nvapi.monitor_caps.data.caps.supportVRR &&
        display.nvapi.monitor_caps.data.caps.currentlyCapableOfVRR;
    }

    routeAudioForDisplay (pOutput);

    display_gamut.xr = display.gamut.xr;
    display_gamut.yr = display.gamut.yr;
    display_gamut.xg = display.gamut.xg;
    display_gamut.yg = display.gamut.yg;
    display_gamut.xb = display.gamut.xb;
    display_gamut.yb = display.gamut.yb;
    display_gamut.Xw = display.gamut.Xw;
    display_gamut.Yw = display.gamut.Yw;
    display_gamut.Zw = 1.0f - display.gamut.Xw - display.gamut.Yw;

    display_gamut.minY        = display.gamut.minY;
    display_gamut.maxY        = display.gamut.maxY;
    display_gamut.maxLocalY   = display.gamut.maxY;
    display_gamut.maxAverageY = display.gamut.maxAverageY;

    if (display.attached)
    {
      scanout.dwm_colorspace =
        display.colorspace;
    }

    SK_ComQIPtr <IDXGISwapChain3>
           pSwap3 (swapchain.p);
    if (   pSwap3)
    {
      if (pContainer != nullptr)
      {
        // Windows tends to cache this stuff, we're going to build our own with
        //   more up-to-date values instead.
        DXGI_OUTPUT_DESC1
          uncachedOutDesc;
          uncachedOutDesc.BitsPerColor = pContainer->bpc;
          uncachedOutDesc.ColorSpace   = pContainer->colorspace;

        SK_DXGI_UpdateColorSpace (pSwap3.p, &uncachedOutDesc);
      }

      if (config.render.dxgi.temporary_dwm_hdr)
      {
        SK_RunOnce (SK_Display_EnableHDR (pOutput));
      }

      //
      // Reload the MaxLuminance setting from hdr.ini so that it overrides
      //   whatever values we just got from DXGI
      //
      SK_HDR_UpdateMaxLuminanceForActiveDisplay (true);

      //
      // A swap chain presenting HDR (Special K's, or the game's own) on a display that is not in
      //   HDR turns the display's HDR on. Not when the display was seen in HDR and then lost it,
      //     though: the user turned HDR off in Windows (Settings, Win + Alt + B), and it should
      //       not come straight back on. It may again once the swap chain stops presenting HDR
      //         and starts again, the display is in HDR again, or the window is on another one.
      //
      static struct {
        LUID adapterId     = { };
        UINT targetId      =   0;
        bool hdr           = false; // The display was in HDR when last seen
        bool hdr_swapchain = false; // The swap chain presented HDR when last seen
        bool turned_off    = false; // The display's HDR was turned off since
      } last_seen;

      const bool hdr_display   = pOutput->hdr.enabled;
      const bool hdr_swapchain = ( __SK_HDR_16BitSwap ||
                                   __SK_HDR_10BitSwap );

      if ( last_seen.targetId           != pOutput->vidpn.targetInfo.id                 ||
           last_seen.adapterId.LowPart  != pOutput->vidpn.targetInfo.adapterId.LowPart  ||
           last_seen.adapterId.HighPart != pOutput->vidpn.targetInfo.adapterId.HighPart )
      {
        last_seen           = { };
        last_seen.adapterId = pOutput->vidpn.targetInfo.adapterId;
        last_seen.targetId  = pOutput->vidpn.targetInfo.id;
      }

      if (last_seen.hdr && (! hdr_display))
      {
        last_seen.turned_off = true;

        if (hdr_swapchain)
        {
          SK_LOGi0 ( L"HDR was turned off on %ws while the swap chain presents HDR; "
                     L"leaving it off", pOutput->name );
        }
      }

      else if (hdr_display || (hdr_swapchain && (! last_seen.hdr_swapchain)))
      {
        last_seen.turned_off = false;
      }

      last_seen.hdr           = hdr_display;
      last_seen.hdr_swapchain = hdr_swapchain;

      if ((! isHDRCapable ()) && hdr_swapchain && (! last_seen.turned_off))
      {
        SK_Display_EnableHDR (pOutput);

        //assignOutputFromHWND (hWndContainer);

        //if (! (display.hdr.supported && display.hdr.enabled))
        //{
        //  SK_RunOnce (
        //    SK_ImGui_WarningWithTitle (
        //      L"ERROR: Special K HDR Applied to a non-HDR Display\r\n\r\n"
        //      L"\t\t>> Please Disable SK HDR or set the Windows Desktop to use HDR",
        //                               L"HDR is Unsupported by the Active Display" )
        //  );
        //}
        //
        //else
        //{
        //  updateOutputTopology ();
        //
        //  return true;
        //}
      }
    }

    return true;
  }

  return false;
}

const char*
SK_RenderBackend_V2::output_s::signal_info_s::timing_s::video_standard_s::toStr (void)
{
  static std::unordered_map
    < D3DKMDT_VIDEO_SIGNAL_STANDARD, const char * >
  standard_names =
  {
    { D3DKMDT_VSS_UNINITIALIZED, "D3DKMDT_VSS_UNINITIALIZED" },
    { D3DKMDT_VSS_VESA_DMT,      "D3DKMDT_VSS_VESA_DMT"      },
    { D3DKMDT_VSS_VESA_GTF,      "D3DKMDT_VSS_VESA_GTF"      },
    { D3DKMDT_VSS_VESA_CVT,      "D3DKMDT_VSS_VESA_CVT"      },
    { D3DKMDT_VSS_IBM,           "D3DKMDT_VSS_IBM"           },
    { D3DKMDT_VSS_APPLE,         "D3DKMDT_VSS_APPLE"         },
    { D3DKMDT_VSS_NTSC_M,        "D3DKMDT_VSS_NTSC_M"        },
    { D3DKMDT_VSS_NTSC_J,        "D3DKMDT_VSS_NTSC_J"        },
    { D3DKMDT_VSS_NTSC_443,      "D3DKMDT_VSS_NTSC_443"      },
    { D3DKMDT_VSS_PAL_B,         "D3DKMDT_VSS_PAL_B"         },
    { D3DKMDT_VSS_PAL_B1,        "D3DKMDT_VSS_PAL_B1"        },
    { D3DKMDT_VSS_PAL_G,         "D3DKMDT_VSS_PAL_G"         },
    { D3DKMDT_VSS_PAL_H,         "D3DKMDT_VSS_PAL_H"         },
    { D3DKMDT_VSS_PAL_I,         "D3DKMDT_VSS_PAL_I"         },
    { D3DKMDT_VSS_PAL_D,         "D3DKMDT_VSS_PAL_D"         },
    { D3DKMDT_VSS_PAL_N,         "D3DKMDT_VSS_PAL_N"         },
    { D3DKMDT_VSS_PAL_NC,        "D3DKMDT_VSS_PAL_NC"        },
    { D3DKMDT_VSS_SECAM_B,       "D3DKMDT_VSS_SECAM_B"       },
    { D3DKMDT_VSS_SECAM_D,       "D3DKMDT_VSS_SECAM_D"       },
    { D3DKMDT_VSS_SECAM_G,       "D3DKMDT_VSS_SECAM_G"       },
    { D3DKMDT_VSS_SECAM_H,       "D3DKMDT_VSS_SECAM_H"       },
    { D3DKMDT_VSS_SECAM_K,       "D3DKMDT_VSS_SECAM_K"       },
    { D3DKMDT_VSS_SECAM_K1,      "D3DKMDT_VSS_SECAM_K1"      },
    { D3DKMDT_VSS_SECAM_L,       "D3DKMDT_VSS_SECAM_L"       },
    { D3DKMDT_VSS_SECAM_L1,      "D3DKMDT_VSS_SECAM_L1"      },
    { D3DKMDT_VSS_EIA_861,       "D3DKMDT_VSS_EIA_861"       },
    { D3DKMDT_VSS_EIA_861A,      "D3DKMDT_VSS_EIA_861A"      },
    { D3DKMDT_VSS_EIA_861B,      "D3DKMDT_VSS_EIA_861B"      },
    { D3DKMDT_VSS_PAL_K,         "D3DKMDT_VSS_PAL_K"         },
    { D3DKMDT_VSS_PAL_K1,        "D3DKMDT_VSS_PAL_K1"        },
    { D3DKMDT_VSS_PAL_L,         "D3DKMDT_VSS_PAL_L"         },
    { D3DKMDT_VSS_PAL_M,         "D3DKMDT_VSS_PAL_M"         },
    { D3DKMDT_VSS_OTHER,         "D3DKMDT_VSS_OTHER"         }
  };

  if (standard_names.count ((D3DKMDT_VIDEO_SIGNAL_STANDARD)videoStandard)) return
      standard_names [      (D3DKMDT_VIDEO_SIGNAL_STANDARD)videoStandard];

  else
    return "N/A";
}

void SK_Display_EnableHDR (SK_RenderBackend_V2::output_s *pOutput = nullptr)
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  const auto active_display =
    std::clamp (rb.active_display,0,SK_RenderBackend_V2::_MAX_DISPLAYS-1);

  if (pOutput == nullptr)
      pOutput = &rb.displays [active_display];

  if (    pOutput->hdr.supported)
  { if (! pOutput->hdr.enabled)
    {
      DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE
        setHdrState                     = { };
        setHdrState.header.type         = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
        setHdrState.header.size         =     sizeof (DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE);
        setHdrState.header.adapterId    = pOutput->vidpn.targetInfo.adapterId;
        setHdrState.header.id           = pOutput->vidpn.targetInfo.id;

        setHdrState.enableAdvancedColor = true;

      if ( ERROR_SUCCESS == SK_DisplayConfigSetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&setHdrState ) )
      {
        pOutput->hdr.enabled = setHdrState.enableAdvancedColor;

        if (pOutput->hdr.enabled)
          rb.hdr_enabled_displays.emplace (pOutput);
        else
          rb.hdr_enabled_displays.erase   (pOutput);
      }
    }
  }
}

void SK_Display_DisableHDR (SK_RenderBackend_V2::output_s *pOutput = nullptr)
{
  SK_RenderBackend& rb =
    SK_GetCurrentRenderBackend ();

  const auto active_display =
    std::clamp (rb.active_display,0,SK_RenderBackend_V2::_MAX_DISPLAYS-1);

  if (pOutput == nullptr)
      pOutput = &rb.displays [active_display];

  if (  pOutput->hdr.supported)
  { if (pOutput->hdr.enabled)
    {
      DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE
        setHdrState                     = { };
        setHdrState.header.type         = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
        setHdrState.header.size         =     sizeof (DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE);
        setHdrState.header.adapterId    = pOutput->vidpn.targetInfo.adapterId;
        setHdrState.header.id           = pOutput->vidpn.targetInfo.id;

        setHdrState.enableAdvancedColor = false;

      if ( ERROR_SUCCESS == SK_DisplayConfigSetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&setHdrState ) )
      {
        pOutput->hdr.enabled = setHdrState.enableAdvancedColor;

        if (pOutput->hdr.enabled)
          rb.hdr_enabled_displays.emplace (pOutput);
        else
          rb.hdr_enabled_displays.erase   (pOutput);
      }
    }
  }
}

void
SK_RenderBackend_V2::updateOutputTopology (void)
{
  // This needs to be limited to once per-frame
  //
  static volatile   ULONG64 ulLastUpdate = ULONG64_MAX;
  if (InterlockedExchange (&ulLastUpdate, SK_GetFramesDrawn ())
                                       == SK_GetFramesDrawn ()) return;

  update_outputs = false;

  gsync_state.update (true);

  SK_Display_ResolutionSelectUI (true);

  SK_ComPtr <IDXGIAdapter> pAdapter;

  auto _GetAdapter = [&]( IUnknown*      swapchain,
               SK_ComPtr <IDXGIAdapter>& pAdapter ) ->
  bool
  {
    SK_ComQIPtr
     <IDXGISwapChain>
          pSwapChain (swapchain);

    if (! pSwapChain.p)
    {
      if (factory.p == nullptr || (! factory->IsCurrent ()))
      {
        factory.Release ();

        if (CreateDXGIFactory1_Import != nullptr)
            CreateDXGIFactory1_Import (IID_IDXGIFactory1, (void **)&factory.p);
        else
          // Will happen if we need to do this during INI load
          ((CreateDXGIFactory1_pfn)SK_GetProcAddress (L"dxgi.dll", "CreateDXGIFactory1"))(IID_IDXGIFactory1, (void **)&factory.p);
      }

      SK_ComPtr <IDXGIAdapter>
                 pTempAdapter;

      if (factory.p != nullptr)
      {
        if (SUCCEEDED (factory->EnumAdapters (0, &pTempAdapter.p)))
        {
          pAdapter = pTempAdapter;
        }
      }

      return
        ( pAdapter.p != nullptr );
    }


    SK_ComPtr <IDXGIFactory1> pFactory1;

    if (SUCCEEDED (pSwapChain->GetParent (IID_PPV_ARGS (&pFactory1.p))))
    {
      // We might have cached hooks that make this impossible
      if (CreateDXGIFactory1_Import != nullptr)
      {
        if (factory.p == nullptr)
        {
          if (! pFactory1->IsCurrent ()) // Stale factories must be retired
          {
            CreateDXGIFactory1_Import (IID_IDXGIFactory1, (void **)&factory.p);
          }
        }

        if (factory.p != nullptr)
        {
          if (! factory->IsCurrent ()) // Stale factories must be retired
          {
            factory.Release ();
            CreateDXGIFactory1_Import (IID_IDXGIFactory1, (void **)&factory.p);
          }

          if (factory != nullptr)
            pFactory1 = factory;
        }
      }

      else
      {
        SK_LOG0 ( ( L"DXGI Factory is Stale, but hook caching does not permit creation of a new one." ),
                    L"   DXGI   " );
      }
    }

    SK_ComPtr <ID3D12Device>                             pDevice12; // D3D12
    if (SUCCEEDED (pSwapChain->GetDevice (IID_PPV_ARGS (&pDevice12.p))))
    {
      // Yep, now for the fun part
      adapter.luid =
        pDevice12->GetAdapterLuid ();
    }

    // D3D11 or something else
    else
    {
      SK_ComPtr <IDXGIDevice>                                         pDevice;
      if ( FAILED (pSwapChain->GetDevice  (IID_IDXGIDevice, (void **)&pDevice.p)) ||
           FAILED (   pDevice->GetAdapter (                         &pAdapter.p)) )
        return false;

      DXGI_ADAPTER_DESC   adapterDesc = { };
      pAdapter->GetDesc (&adapterDesc);

      adapter.luid =
        adapterDesc.AdapterLuid;
    }

    SK_ComQIPtr <IDXGIFactory4>
        pFactory4   (pFactory1);
    if (pFactory4 != nullptr)
    {
      pAdapter.Release ();

      if ( FAILED (
             pFactory4->EnumAdapterByLuid ( adapter.luid,
                                       IID_IDXGIAdapter,
                                     (void **)&pAdapter.p )
                  )
         ) return false;
    }

    else if (pFactory1 != nullptr)
    {
      SK_ComPtr <IDXGIAdapter> pNewAdapter;

      for ( auto                      idx = 0 ; SUCCEEDED (
            pFactory1->EnumAdapters ( idx, &pNewAdapter.p ) ) ;
                                    ++idx )
      {
        DXGI_ADAPTER_DESC      adapterDesc = { };
        pNewAdapter->GetDesc (&adapterDesc);

        if (adapterDesc.AdapterLuid.HighPart == adapter.luid.HighPart &&
            adapterDesc.AdapterLuid.LowPart  == adapter.luid.LowPart)
        {
          pAdapter = pNewAdapter;
          break;
        }
      }
    }

    return
      ( pAdapter.p != nullptr );
  };

  if (! _GetAdapter (swapchain.p, pAdapter))
  {
    // Try without the SwapChain (FF7 Remake workaround)
    if (! _GetAdapter (nullptr, pAdapter))
    {
      stale_display_info = false;
      return;
    }
  }


  UINT32 uiNumPaths =  128;
  UINT32 uiNumModes = 1024;

  DISPLAYCONFIG_PATH_INFO *pathArray = nullptr;
  DISPLAYCONFIG_MODE_INFO *modeArray = nullptr;

  if ( ERROR_SUCCESS ==
         GetDisplayConfigBufferSizes ( QDC_ONLY_ACTIVE_PATHS, &uiNumPaths,          &uiNumModes )
                                                            && uiNumPaths <= 128 &&  uiNumModes <= 1024 )
  {
    SK_TLS *pTLS =
      SK_TLS_Bottom ();

    pathArray = (DISPLAYCONFIG_PATH_INFO *)pTLS->scratch_memory->ccd.display_paths.alloc (uiNumPaths);
    modeArray = (DISPLAYCONFIG_MODE_INFO *)pTLS->scratch_memory->ccd.display_modes.alloc (uiNumModes);

    if ( ERROR_SUCCESS != QueryDisplayConfig ( QDC_ONLY_ACTIVE_PATHS, &uiNumPaths, pathArray,
                                                                      &uiNumModes, modeArray, nullptr ) )
    {
      SK_ReleaseAssert (! "QueryDisplayConfig (QDC_ONLY_ACTIVE_PATHS");
    }
  }


  static constexpr
    size_t display_size = sizeof (SK_RenderBackend_V2::output_s),
       num_displays     = sizeof ( displays) /
                                   display_size;

  bool display_changed [num_displays] = { };

//for ( auto& display : displays )
//{
//  RtlZeroMemory (
//    &display, display_size
//  );
//}

  UINT                             idx = 0;
  SK_ComPtr <IDXGIOutput>                pOutput;

  while ( DXGI_ERROR_NOT_FOUND !=
            pAdapter->EnumOutputs (idx, &pOutput.p) )
  {
    if (pOutput.p != nullptr)
    {
      auto& display =
        displays [idx++];

      display_changes++;

      DXGI_OUTPUT_DESC                  outDesc  = { };
      if (SUCCEEDED (pOutput->GetDesc (&outDesc)))
      {
        MONITORINFOEXW
        mi        = {         };
        mi.cbSize = sizeof (mi);

        if (GetMonitorInfoW (outDesc.Monitor, &mi))
        {
          wchar_t* wszDevice =
            StrStrIW (mi.szDevice, LR"(\DISPLAY)");

          if (wszDevice != nullptr)
          {
            swscanf (wszDevice, LR"(\DISPLAY%u)", &display.idx);
          }
        }

        display.monitor     = outDesc.Monitor;
        display.rect        = outDesc.DesktopCoordinates;
        display.attached    = outDesc.AttachedToDesktop;

        if (sk::NVAPI::nv_hardware != false)
        {
          NvPhysicalGpuHandle nvGpuHandles [NVAPI_MAX_PHYSICAL_GPUS] = { };
          NvU32               nvGpuCount                             =   0;
          NvDisplayHandle     nvDisplayHandle                        =   0;
          NvU32               nvOutputId  = std::numeric_limits <NvU32>::max ();
          NvU32               nvDisplayId = std::numeric_limits <NvU32>::max ();

          if ( NVAPI_OK ==
                 NvAPI_GetAssociatedNvidiaDisplayHandle (
                   SK_FormatString (R"(%ws)", outDesc.DeviceName).c_str (),
                     &nvDisplayHandle
                 ) &&
               NVAPI_OK ==
                 NvAPI_GetAssociatedDisplayOutputId (nvDisplayHandle, &nvOutputId) &&
               NVAPI_OK ==
                 NvAPI_GetPhysicalGPUsFromDisplay   (nvDisplayHandle, nvGpuHandles,
                                                                     &nvGpuCount)  &&
               NVAPI_OK ==
                 NvAPI_SYS_GetDisplayIdFromGpuAndOutputId (
                   nvGpuHandles [0], nvOutputId,
                                    &nvDisplayId
                 )
             )
          {
            SK_LOGi1 (L"Display Change Handled");

            display.nvapi.display_handle = nvDisplayHandle;
            display.nvapi.gpu_handle     = nvGpuHandles [0];
            display.nvapi.display_id     = nvDisplayId;
            display.nvapi.output_id      = nvOutputId;

            NV_GET_VRR_INFO         vrr_info     = { NV_GET_VRR_INFO_VER         };
            NV_MONITOR_CAPABILITIES monitor_caps = { NV_MONITOR_CAPABILITIES_VER };
                                    monitor_caps.
                                        infoType =   NV_MONITOR_CAPS_TYPE_GENERIC;

            SK_NvAPI_Disp_GetVRRInfo             (nvDisplayId, &vrr_info);
            SK_NvAPI_DISP_GetMonitorCapabilities (nvDisplayId, &monitor_caps);

            display.nvapi.monitor_caps = monitor_caps;
            display.nvapi.vrr_enabled  = vrr_info.bIsVRREnabled;
            display.nvapi.true_gsync   = monitor_caps.data.caps.supportVRR &&
                                         monitor_caps.data.caps.isTrueGsync ? 1 : 0;
          }
        }

        wcsncpy_s ( display.gdi_name,  31,
                    outDesc.DeviceName, _TRUNCATE );

        SK_RBkEnd_UpdateMonitorName (display, outDesc);

        SK_ComQIPtr <IDXGIOutput6>
            pOutput6 (pOutput);
        if (pOutput6.p != nullptr)
        {
          DXGI_OUTPUT_DESC1                   outDesc1  = { };
          if (SUCCEEDED (pOutput6->GetDesc1 (&outDesc1)))
          {
            if (outDesc1.MinLuminance > outDesc1.MaxFullFrameLuminance)
            {
              std::swap (outDesc1.MinLuminance, outDesc1.MaxFullFrameLuminance);

              static bool once = false;

              if (! std::exchange (once, true))
              {
                SK_LOG0 ( (L" --- Working around DXGI bug, swapping invalid min / avg luminance levels"),
                           L"   DXGI   "
                        );
              }
            }

            display.bpc               = outDesc1.BitsPerColor;
            display.gamut.minY        = outDesc1.MinLuminance;
            display.gamut.maxY        = outDesc1.MaxLuminance;
            display.gamut.maxLocalY   = outDesc1.MaxLuminance;
            display.gamut.maxAverageY = outDesc1.MaxFullFrameLuminance;
            display.gamut.xr          = outDesc1.RedPrimary   [0];
            display.gamut.yr          = outDesc1.RedPrimary   [1];
            display.gamut.xb          = outDesc1.BluePrimary  [0];
            display.gamut.yb          = outDesc1.BluePrimary  [1];
            display.gamut.xg          = outDesc1.GreenPrimary [0];
            display.gamut.yg          = outDesc1.GreenPrimary [1];
            display.gamut.Xw          = outDesc1.WhitePoint   [0];
            display.gamut.Yw          = outDesc1.WhitePoint   [1];
            display.gamut.Zw          = 1.0f - display.gamut.Xw - display.gamut.Yw;
            display.colorspace        = outDesc1.ColorSpace;

            display.hdr.enabled       = outDesc1.ColorSpace ==
              DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;

            DXGI_OUTPUT_DESC              swap_out_desc = { };
            SK_ComQIPtr <IDXGISwapChain4> pSwapChain4      (swapchain.p);
            SK_ComPtr   <IDXGIOutput>     pSwapChainOutput;
            if (pSwapChain4.p != nullptr && SUCCEEDED (pSwapChain4->GetContainingOutput (&pSwapChainOutput.p)))
            {
              pSwapChainOutput->GetDesc (&swap_out_desc);

              if (swap_out_desc.Monitor == outDesc1.Monitor && display.hdr.enabled && config.render.dxgi.hdr_metadata_override == -1)
              {
                pSwapChain4->SetHDRMetaData (DXGI_HDR_METADATA_TYPE_NONE, 0, nullptr);
              }
            }
          }
        }

        constexpr auto                                      fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
        UINT                                                           num_modes = 0U;
        if (SUCCEEDED (SK_DXGI_GetDisplayModeList (pOutput, fmt, 0x0, &num_modes, nullptr)))
        {
          std::vector <DXGI_MODE_DESC> dxgi_modes;
                                       dxgi_modes.resize (num_modes);

          if (SUCCEEDED (SK_DXGI_GetDisplayModeList (pOutput, fmt, 0x0,
                                       &num_modes, dxgi_modes.data ())))
          {
            DXGI_RATIONAL max_exact_rate  = { 0, 0 };
            double        dMaxRefreshRate =   0.0;

            for (auto& mode : dxgi_modes)
            {
              const double dRefreshRate =
                static_cast <double> (mode.RefreshRate.Numerator) /
                static_cast <double> (mode.RefreshRate.Denominator);

              if (dMaxRefreshRate < dRefreshRate)
              {   dMaxRefreshRate = dRefreshRate;
                  max_exact_rate  = mode.RefreshRate;
              }
            }

            if (max_exact_rate.Denominator != 0)
            {
              display.native.refresh  = max_exact_rate;
              display.vrr.max_refresh =
                static_cast <uint16_t> (
                  round (static_cast <double> (max_exact_rate.Numerator)/
                         static_cast <double> (max_exact_rate.Denominator))
                );
            }
          }
        }
      }

      pOutput.Release ();
    }
  }

  UINT        enum_count = idx;
  static UINT last_count = idx;

  primary_display = 0;

  for ( auto& disp : displays )
  {
    // Clear out any old entries that might be wrong now
    disp.primary = false;
  }

  auto dll_ini =
    SK_GetDLLConfig ();

  auto& display_audio_ini =
    dll_ini->get_section (L"Display.Audio");

  for ( idx = 0 ; idx < enum_count ; ++idx )
  {
    auto& display =
      displays [idx];

    std::wstring key_name =
      SK_FormatStringW (L"RenderDevice.%ws", display.path_name);

    if (display_audio_ini.contains_key (key_name))
    {
      wcsncpy (display.audio.paired_device, display_audio_ini.get_value (key_name).c_str (), 127);
    }

    MONITORINFOEXW
    minfo        = {            };
    minfo.cbSize = sizeof (minfo);

    if (! GetMonitorInfoW (display.monitor, &minfo))
      continue;

    display.primary =
      ( minfo.dwFlags & MONITORINFOF_PRIMARY );

    if (display.primary)
      primary_display = idx;

    float bestIntersectArea = -1.0f;

    int ax1 = minfo.rcMonitor.left,
        ax2 = minfo.rcMonitor.right;
    int ay1 = minfo.rcMonitor.top,
        ay2 = minfo.rcMonitor.bottom;

    DISPLAYCONFIG_PATH_INFO *pVidPn = nullptr;

    bool bVirtual = false;

    if ( pathArray != nullptr &&
         modeArray != nullptr )
    {
      for (UINT32 pathIdx = 0; pathIdx < uiNumPaths; ++pathIdx)
      {
        auto *path =
          &pathArray [pathIdx];

        bVirtual =
          ( path->flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE );

        if ( (path->                 flags & DISPLAYCONFIG_PATH_ACTIVE)
          && (path->sourceInfo.statusFlags & DISPLAYCONFIG_SOURCE_IN_USE) )
        {
          DISPLAYCONFIG_SOURCE_MODE *pSourceMode =
            &modeArray [ bVirtual ? path->sourceInfo.sourceModeInfoIdx :
                                    path->sourceInfo.modeInfoIdx ].sourceMode;

          RECT rect;
          rect.left   = pSourceMode->position.x;
          rect.top    = pSourceMode->position.y;
          rect.right  = pSourceMode->position.x + pSourceMode->width;
          rect.bottom = pSourceMode->position.y + pSourceMode->height;

          if (! IsRectEmpty (&rect) && path->targetInfo.targetAvailable)
          {
            int bx1 = rect.left;
            int by1 = rect.top;
            int bx2 = rect.right;
            int by2 = rect.bottom;

            int intersectArea =
              ComputeIntersectionArea (ax1, ay1, ax2, ay2, bx1, by1, bx2, by2);

            if (intersectArea > bestIntersectArea)
            {
              pVidPn            = path;
              bestIntersectArea =
                static_cast <float> (intersectArea);
            }
          }
        }
      }

      if (pVidPn != nullptr)
      {
        bVirtual =
          ( pVidPn->flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE );

        int modeIdx =
          ( bVirtual ? pVidPn->targetInfo.targetModeInfoIdx
                     : pVidPn->targetInfo.modeInfoIdx );

        auto pModeInfo =
          &modeArray [modeIdx];

        display.vidpn = *pVidPn;

        if (pModeInfo->infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET)
        {
          auto orig_signal =
            display.signal;

          display.signal.timing.pixel_clock            =
            pModeInfo->targetMode.targetVideoSignalInfo.pixelRate;
          display.signal.timing.hsync_freq.Numerator   =
            pModeInfo->targetMode.targetVideoSignalInfo.hSyncFreq.Numerator;
          display.signal.timing.hsync_freq.Denominator =
            pModeInfo->targetMode.targetVideoSignalInfo.hSyncFreq.Denominator;
          display.signal.timing.vsync_freq.Numerator   =
            pModeInfo->targetMode.targetVideoSignalInfo.vSyncFreq.Numerator;
          display.signal.timing.vsync_freq.Denominator =
            pModeInfo->targetMode.targetVideoSignalInfo.vSyncFreq.Denominator;
          display.signal.timing.active_size.cx         =
            pModeInfo->targetMode.targetVideoSignalInfo.activeSize.cx;
          display.signal.timing.active_size.cy         =
            pModeInfo->targetMode.targetVideoSignalInfo.activeSize.cy;
          display.signal.timing.total_size.cx          =
            pModeInfo->targetMode.targetVideoSignalInfo.totalSize.cx;
          display.signal.timing.total_size.cy          =
            pModeInfo->targetMode.targetVideoSignalInfo.totalSize.cy;
          display.signal.timing.videoStandard.
                                         videoStandard = (UINT32)
            pModeInfo->targetMode.targetVideoSignalInfo.videoStandard;

          if ( 0 != std::memcmp ( &orig_signal,
                               &display.signal,
              sizeof (decltype (display.signal))) )
          {
            char szVSyncFreq [16] = { },
                 szHSyncFreq [16] = { };

            std::string_view str_view_vsync (szVSyncFreq, 16),
                             str_view_hsync (szHSyncFreq, 16);

            SK_FormatStringView ( str_view_vsync, "%7.3f",
                                static_cast <double> (display.signal.timing.vsync_freq.Numerator) /
                                static_cast <double> (display.signal.timing.vsync_freq.Denominator) ),
            SK_FormatStringView ( str_view_hsync, "%7.3f",
                                static_cast <double> (display.signal.timing.hsync_freq.Numerator) /
                                static_cast <double> (display.signal.timing.hsync_freq.Denominator) / 1000.0 );

            SK_RemoveTrailingDecimalZeros (szVSyncFreq, 16);
            SK_RemoveTrailingDecimalZeros (szHSyncFreq, 16);

            SK_LOG0 (
               (L" ( %20s ) :: PixelClock=%6.1f MHz, vSyncFreq=%7hs Hz, hSyncFreq=%7hs kHz, activeSize=(%lix%li), totalSize=(%lix%li), Standard=%hs",
                                      display.name,
                static_cast <double> (display.signal.timing.pixel_clock) / 1000000.0,
                                                               szVSyncFreq, szHSyncFreq,
                                      display.signal.timing.active_size.cx, display.signal.timing.active_size.cy,
                                      display.signal.timing.total_size.cx,  display.signal.timing.total_size.cy,
                                      display.signal.timing.videoStandard.toStr ()), __SK_SUBSYSTEM__ );
          }
        }

#if (NTDDI_VERSION >= NTDDI_WIN11_GA) && defined (__ID3D12Device11_INTERFACE_DEFINED__) // Stupid stuff because GitHub is missing parts of the Windows SDK
	      DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2
          getColorInfo2                  = { };
          getColorInfo2.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
          getColorInfo2.header.size      = sizeof     (DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2);
          getColorInfo2.header.adapterId = display.vidpn.targetInfo.adapterId;
          getColorInfo2.header.id        = display.vidpn.targetInfo.id;

        if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getColorInfo2 ) )
        {
          display.hdr.supported = getColorInfo2.highDynamicRangeSupported &&
                               (! getColorInfo2.advancedColorLimitedByPolicy);
          display.hdr.enabled   = getColorInfo2.advancedColorActive         &&
                                  getColorInfo2.highDynamicRangeUserEnabled &&
                                  getColorInfo2.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
          display.hdr.encoding  = getColorInfo2.colorEncoding;
          display.bpc           = getColorInfo2.bitsPerColorChannel;
        }

        else
#endif
        {
          DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO
            getColorInfo                  = { };
            getColorInfo.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
            getColorInfo.header.size      = sizeof     (DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO);
            getColorInfo.header.adapterId = display.vidpn.targetInfo.adapterId;
            getColorInfo.header.id        = display.vidpn.targetInfo.id;

          if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getColorInfo ) )
          {
            display.hdr.supported = getColorInfo.advancedColorSupported;
            display.hdr.enabled   = getColorInfo.advancedColorEnabled;
            display.hdr.encoding  = getColorInfo.colorEncoding;
            display.bpc           = getColorInfo.bitsPerColorChannel;
          }

          else
          {
            display.hdr.supported = false;
            display.hdr.enabled   = false;
          }
        }

        // Don't need this info unless HDR is active
        if (display.hdr.enabled)
        {
          DISPLAYCONFIG_SDR_WHITE_LEVEL
            getSdrWhiteLevel                  = { };
            getSdrWhiteLevel.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            getSdrWhiteLevel.header.size      = sizeof         (DISPLAYCONFIG_SDR_WHITE_LEVEL);
            getSdrWhiteLevel.header.adapterId = display.vidpn.targetInfo.adapterId;
            getSdrWhiteLevel.header.id        = display.vidpn.targetInfo.id;

          if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getSdrWhiteLevel ) )
          {
            display.hdr.white_level =
              (static_cast <float> (getSdrWhiteLevel.SDRWhiteLevel) / 1000.0f) * 80.0f;

            // Automatically fix SDR white level bug caused by launching OpenGL/Vulkan
            //   games and them not restoring the SDR whitepoint at exit.
            if (! display.hdr.applied_sdr_white)
            {
              display.hdr.applied_sdr_white =
                display.setSDRWhiteLevel (display.hdr.white_level);
            }
          }

          else
            display.hdr.white_level = 80.0f;
        }

        else
          display.hdr.white_level = 80.0f;

        // Name and preferred modes are immutable, so we can skip this
        if (*display.path_name == L'\0' || last_count != enum_count)
        {                               // That only applies if the number of monitors did not change
          // Clear any cached names
          *display.name = L'\0';

          DISPLAYCONFIG_TARGET_PREFERRED_MODE
            getPreferredMode                  = { };
            getPreferredMode.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_PREFERRED_MODE;
            getPreferredMode.header.size      =         sizeof (DISPLAYCONFIG_TARGET_PREFERRED_MODE);
            getPreferredMode.header.adapterId = display.vidpn.targetInfo.adapterId;
            getPreferredMode.header.id        = display.vidpn.targetInfo.id;

          if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getPreferredMode ) )
          {
            display.native.width   = getPreferredMode.width;
            display.native.height  = getPreferredMode.height;

            //  This is -NOT- native, it is not clear why the OS uses this as default...
            /*display.native.refresh = {
                getPreferredMode.targetMode.targetVideoSignalInfo.vSyncFreq.Numerator,
                getPreferredMode.targetMode.targetVideoSignalInfo.vSyncFreq.Denominator
              };*/
          }

          DISPLAYCONFIG_TARGET_DEVICE_NAME
            getTargetName                     = { };
            getTargetName.header.type         = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            getTargetName.header.size         =  sizeof (DISPLAYCONFIG_TARGET_DEVICE_NAME);
            getTargetName.header.adapterId    = display.vidpn.targetInfo.adapterId;
            getTargetName.header.id           = display.vidpn.targetInfo.id;

          if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getTargetName ) )
          {
            switch (getTargetName.outputTechnology)
            {
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_OTHER:
                StrCpyA (display.signal.type, "Other");                 break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15:
                StrCpyA (display.signal.type, "HD15 (VGA)");            break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SVIDEO:
                StrCpyA (display.signal.type, "S-Video");               break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_COMPOSITE_VIDEO:
                StrCpyA (display.signal.type, "Composite Video");       break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_COMPONENT_VIDEO:
                StrCpyA (display.signal.type, "Component Video");       break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
                StrCpyA (display.signal.type, "DVI");                   break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
                StrCpyA (display.signal.type, "HDMI");                  break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
                StrCpyA (display.signal.type, "LVDS");                  break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_D_JPN:
                StrCpyA (display.signal.type, "Japanese D");            break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SDI:
                StrCpyA (display.signal.type, "SDI");                   break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
                StrCpyA (display.signal.type, "Display Port");          break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
                StrCpyA (display.signal.type, "Embedded Display Port"); break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EXTERNAL:
                StrCpyA (display.signal.type, "UDI");                   break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
                StrCpyA (display.signal.type, "Embedded UDI");          break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_SDTVDONGLE:
                StrCpyA (display.signal.type, "SDTV Dongle");           break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST:
                StrCpyA (display.signal.type, "Miracast Wireless");     break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED:
                StrCpyA (display.signal.type, "Indirect Wired");        break;
              case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL:
                StrCpyA (display.signal.type, "Indirect Virtual");      break;
              default:
                StrCpyA (display.signal.type, "UNKNOWN");               break;
            };

            display.signal.connector_idx =
              getTargetName.connectorInstance;

            wcsncpy_s ( display.name,                                   64,
                        getTargetName.monitorFriendlyDeviceName, _TRUNCATE );


            // Didn't get a name using the Windows APIs, let's fallback to EDID
            if (*display.name == L'\0')
            {
              SK_LOGi0 (L"Setting Display Name Late...");

              if (sk::NVAPI::nv_hardware)
              {
                NV_EDID edid = {         };
                        edid.version = NV_EDID_VER;

                std::string edid_name;

                if ( NVAPI_OK ==
                       NvAPI_GPU_GetEDID (
                         display.nvapi.gpu_handle,
                         display.nvapi.display_id, &edid
                       )
                   )
                {
                  edid_name =
                    decodeEDIDForName ( edid.EDID_Data, std::min (edid.sizeofEDID, (NvU32)NV_EDID_DATA_SIZE) );
                }

                if (! edid_name.empty ())
                {
                  swprintf (display.name, L"%hs", edid_name.c_str ());
                }
              }
            }

            sprintf ( display.full_name,
                        "%ws -<+>- %s %u", display.name,
                                           display.signal.type,
                                           display.signal.connector_idx );

            wcsncpy_s ( display.path_name,               128,
                        getTargetName.monitorDevicePath, _TRUNCATE );
          }
        }
      }
    }

    auto old_crc =
     display_crc [idx];


    updateWDDMCaps (&display);


    //
    // Do not include this in the hash, because "supportULMB" weirdly
    //   varies every time the caps are queried...
    //
    auto            monitor_caps_data =
      display.nvapi.monitor_caps.data;
      display.nvapi.monitor_caps.data = {};

     display_crc [idx] =
             crc32c ( 0, &display,
                          offsetof (SK_RenderBackend_V2::output_s, cache_end) - sizeof (SK_RenderBackend_V2::output_s::cache_end) );

    display_changed [idx] =
      old_crc != display_crc [idx];

    display.nvapi.monitor_caps.data =
                  monitor_caps_data;

    last_count = enum_count;

    if (display_changed [idx])
    {
      const bool bIsActiveDisplay =
        (display.idx == displays [active_display].idx);

      if (bIsActiveDisplay)
      {
        SK_HDR_UpdateMaxLuminanceForActiveDisplay (true);
      }

      dll_log->LogEx ( true,
        L"[Output Dev]\n"
        L"  +------------------+---------------------------------------------------------------------\n"
        L"  | EDID Device Name |  %hs\n"
        L"  | GDI  Device Name |  %ws (HMONITOR: %06p)\n"
        L"  | VRR Capabilities |  %d-%d Hz (%hs)\n"
        L"  | Desktop Display. |  %ws%ws\n"
        L"  | Bits Per Color.. |  %d\n"
        L"  | Color Space..... |  %hs\n"
        L"  | Red Primary..... |  %f, %f\n"
        L"  | Green Primary... |  %f, %f\n"
        L"  | Blue Primary.... |  %f, %f\n"
        L"  | White Point..... |  %f, %f\n"
        L"  | SDR White Level. |  %10.5f cd/m²\n"
        L"  | Min Luminance... |  %10.5f cd/m²   %ws\n"
        L"  | Max Luminance... |  %10.5f cd/m²   %ws\n"
        L"  | Max FullFrame... |  %10.5f cd/m²   %ws\n"
        L"  +------------------+---------------------------------------------------------------------\n",
          display.full_name,
          display.gdi_name, display.monitor,
          display.vrr.min_refresh, display.vrr.max_refresh,
          display.vrr.type,
          display.attached ? L"Yes"                : L"No",
          display.primary  ? L" (Primary Display)" : L"",
                      display.bpc,
          DXGIColorSpaceToStr (display.colorspace),
          display.gamut.xr,    display.gamut.yr,
          display.gamut.xg,    display.gamut.yg,
          display.gamut.xb,    display.gamut.yb,
          display.gamut.Xw,    display.gamut.Yw,
          display.hdr.white_level,
          display.gamut.minY,
          display.gamut.minY != display_gamut.minY               && display_gamut.minY > 0.0f        && bIsActiveDisplay
           ? SK_FormatStringW (L"(Profile Override: %10.5f cd/m²)", display_gamut.minY).c_str ()
           :                   L"",
          display.gamut.maxY,
          display.gamut.maxY != display_gamut.maxLocalY          && display_gamut.maxLocalY > 0.0f   && bIsActiveDisplay
           ? SK_FormatStringW (L"(Profile Override: %10.5f cd/m²)", display_gamut.maxLocalY).c_str ()
           :                   L"",
          display.gamut.maxAverageY,
          display.gamut.maxAverageY != display_gamut.maxAverageY && display_gamut.maxAverageY > 0.0f && bIsActiveDisplay
           ? SK_FormatStringW (L"(Profile Override: %10.5f cd/m²)", display_gamut.maxAverageY).c_str ()
           :                   L""
      );
    }
  }

  const bool any_changed =
    std::count ( std::begin (display_changed),
                 std::end   (display_changed), true ) > 0;

  if (any_changed)
  {
    for ( UINT i = 0 ; i < enum_count; ++i )
    {
      SK_ComQIPtr <IDXGISwapChain>
          pChain (swapchain.p);
      if (pChain.p != nullptr)
      {
        DXGI_SWAP_CHAIN_DESC  swapDesc = { };
        pChain->GetDesc     (&swapDesc);
        assignOutputFromHWND (swapDesc.OutputWindow);
      }

      else
        assignOutputFromHWND (game_window.hWnd);

      SK_LOG0 ( ( L"%s Monitor %u: [ %ix%i | (%5i,%#5i) ] %16ws :: %ws",
                    displays [i].primary ? L"*" : L" ",
                    displays [i].idx,
                    displays [i].rect.right  - displays [i].rect.left,
                    displays [i].rect.bottom - displays [i].rect.top,
                    displays [i].rect.left,    displays [i].rect.top,
                    displays [i].name,
                    displays [i].hdr.enabled ? L"HDR" : L"SDR" ),
                  L"   DXGI   " );
    }

    SK_Display_ResolutionSelectUI (true);
  }

  stale_display_info = false;
}

const SK_RenderBackend_V2::output_s*
SK_RenderBackend_V2::getContainingOutput (const RECT& rkRect) const
{
  const output_s* pOutput = nullptr;

  float bestIntersectArea = -1.0f;

  int ax1 = rkRect.left,
      ax2 = rkRect.right;
  int ay1 = rkRect.top,
      ay2 = rkRect.bottom;

  for ( auto& it : displays )
  {
    if (it.attached && (! IsRectEmpty (&it.rect)))
    {
      int bx1 = it.rect.left;
      int by1 = it.rect.top;
      int bx2 = it.rect.right;
      int by2 = it.rect.bottom;

      int intersectArea =
        ComputeIntersectionArea (ax1, ay1, ax2, ay2, bx1, by1, bx2, by2);

      if (intersectArea > bestIntersectArea)
      {
        pOutput           = &it;
        bestIntersectArea =
          static_cast <float> (intersectArea);
      }
    }
  }

  return pOutput;
}

/* size of a form name string */
#define CCHFORMNAME 32

using EnumDisplaySettingsA_pfn = BOOL (WINAPI *) (
  _In_opt_ LPCSTR    lpszDeviceName,
  _In_     DWORD      iModeNum,
  _Inout_  DEVMODEA *lpDevMode
  );
EnumDisplaySettingsA_pfn EnumDisplaySettingsA_Original = nullptr;

using EnumDisplaySettingsW_pfn = BOOL (WINAPI *) (
  _In_opt_ LPWSTR    lpszDeviceName,
  _In_     DWORD      iModeNum,
  _Inout_  DEVMODEW *lpDevMode
  );
EnumDisplaySettingsW_pfn EnumDisplaySettingsW_Original = nullptr;


// SAL notation in Win32 API docs is wrong
using ChangeDisplaySettingsA_pfn = LONG (WINAPI *)(
  _In_opt_ DEVMODEA *lpDevMode,
  _In_     DWORD     dwFlags
  );
ChangeDisplaySettingsA_pfn ChangeDisplaySettingsA_Original = nullptr;

// SAL notation in Win32 API docs is wrong
using ChangeDisplaySettingsW_pfn = LONG (WINAPI *)(
  _In_opt_ DEVMODEW *lpDevMode,
  _In_     DWORD     dwFlags
  );
ChangeDisplaySettingsW_pfn ChangeDisplaySettingsW_Original = nullptr;

using ChangeDisplaySettingsExA_pfn = LONG (WINAPI *)(
  _In_ LPCSTR    lpszDeviceName,
  _In_ DEVMODEA *lpDevMode,
       HWND      hwnd,
  _In_ DWORD     dwflags,
  _In_ LPVOID    lParam
  );
ChangeDisplaySettingsExA_pfn ChangeDisplaySettingsExA_Original = nullptr;

using ChangeDisplaySettingsExW_pfn = LONG (WINAPI *)(
  _In_ LPCWSTR   lpszDeviceName,
  _In_ DEVMODEW *lpDevMode,
       HWND      hwnd,
  _In_ DWORD     dwflags,
  _In_ LPVOID    lParam
  );
ChangeDisplaySettingsExW_pfn ChangeDisplaySettingsExW_Original = nullptr;

void SK_GL_SetVirtualDisplayMode (HWND hWnd, bool Fullscreen, UINT Width, UINT Height);

LONG
WINAPI
ChangeDisplaySettingsExA_Detour (
  _In_ LPCSTR    lpszDeviceName,
  _In_ DEVMODEA *lpDevMode,
       HWND      hWnd,
  _In_ DWORD     dwFlags,
  _In_ LPVOID    lParam )
{
  SK_LOG_FIRST_CALL

  LONG lRet = 0;

  static bool called = false;

  // Prevent mode changes when nothing has actually changed!
  if ( (! called) &&
       (lpszDeviceName == nullptr && hWnd    == 0x0 && 
             lpDevMode == nullptr && dwFlags == 0x0 &&
                lParam == nullptr) )
  {
    SK_LOGi0 (
      L"ChangeDisplaySettingsExA ({all zero}) ignored because no previous "
      L"calls to the function were made."
    );

    return DISP_CHANGE_SUCCESSFUL;
  }

  if (config.display.force_windowed || config.render.dxgi.fake_fullscreen_mode)
  {
    SK_LOGi0 (
      L"ChangeDisplaySettingsExA ignored because windowed mode is forced."
    );

    return DISP_CHANGE_SUCCESSFUL;
  }


  if (! config.display.allow_refresh_change)
  {
    if (lpDevMode && (lpDevMode->dmFields & DM_DISPLAYFREQUENCY) != 0x0)
    {
      SK_LOGi0 (L"Ignoring Requested Refresh Rate (ChangeDisplaySettingsExA)");

      lpDevMode->dmFields &= ~DM_DISPLAYFREQUENCY;
    }
  }


  // NOP this sucker, we have borderless flip model in GL!
  if (config.render.gl.disable_fullscreen && config.apis.dxgi.d3d11.hook)
  {
    if ( lpDevMode == nullptr || ( (lpDevMode->dmFields & DM_PELSWIDTH) &&
                                   (lpDevMode->dmFields & DM_PELSHEIGHT) ) )
    {
      UINT Width  = lpDevMode != nullptr ? lpDevMode->dmPelsWidth  : 0;
      UINT Height = lpDevMode != nullptr ? lpDevMode->dmPelsHeight : 0;

      SK_GL_SetVirtualDisplayMode (hWnd, (dwFlags & CDS_UPDATEREGISTRY) || (dwFlags & CDS_FULLSCREEN), Width, Height);
    }

    if (SK_GL_OnD3D11 || SK_GL_ContextCount > 0 || config.apis.last_known == SK_RenderAPI::OpenGL)
      return DISP_CHANGE_SUCCESSFUL;
  }

  DEVMODEA dev_mode        = { };
           dev_mode.dmSize = sizeof (DEVMODEA);

  if (! config.window.res.override.isZero ())
  {
    if (lpDevMode != nullptr)
    {
      lpDevMode->dmPelsWidth  = config.window.res.override.x;
      lpDevMode->dmPelsHeight = config.window.res.override.y;
    }
  }

  EnumDisplaySettingsA_Original (lpszDeviceName, ENUM_CURRENT_SETTINGS, &dev_mode);

  if (lpDevMode == nullptr || dwFlags == CDS_TEST ||
     ((lpDevMode->dmDisplayFrequency != dev_mode.dmDisplayFrequency) && (lpDevMode->dmFields & DM_DISPLAYFREQUENCY) != 0x0) ||
     ((lpDevMode->dmPelsWidth        != dev_mode.dmPelsWidth)        && (lpDevMode->dmFields & DM_PELSWIDTH)        != 0x0) ||
     ((lpDevMode->dmPelsHeight       != dev_mode.dmPelsHeight)       && (lpDevMode->dmFields & DM_PELSHEIGHT)       != 0x0))
  {
    if (lpDevMode == nullptr)
    {
      // This restores the desktop's resolution. D3D9 does it when a fullscreen game loses focus,
      //   and the device is not lost without it; some games then wait for that forever.
      if (std::exchange (called, false))
      {
        lRet =
          ChangeDisplaySettingsExA_Original (lpszDeviceName, nullptr, hWnd, dwFlags, lParam);
      }

      return lRet;
    }

    if (dwFlags != CDS_TEST)
    {
      if (called)
        ChangeDisplaySettingsExA_Original (lpszDeviceName, lpDevMode, hWnd, CDS_RESET, lParam);

      called = true;

      lRet =
        ChangeDisplaySettingsExA_Original (lpszDeviceName, lpDevMode, hWnd, CDS_FULLSCREEN, lParam);
    }

    else
    {
      lRet =
        ChangeDisplaySettingsExA_Original (lpszDeviceName, lpDevMode, hWnd, dwFlags, lParam);
    }
  }

  for ( auto& display : SK_GetCurrentRenderBackend ().displays )
              display.setSDRWhiteLevel (0.0f);

  return
    lRet;
}


LONG
WINAPI
ChangeDisplaySettingsA_Detour (
  _In_opt_ DEVMODEA *lpDevMode,
  _In_     DWORD     dwFlags )
{
  SK_LOG_FIRST_CALL

  return
    ChangeDisplaySettingsExA_Detour (nullptr, lpDevMode, nullptr, dwFlags, nullptr);
}

LONG
__stdcall
SK_ChangeDisplaySettings (DEVMODEW *lpDevMode, DWORD dwFlags)
{
  return
    ChangeDisplaySettingsW_Original != nullptr           ?
    ChangeDisplaySettingsW_Original (lpDevMode, dwFlags) :
    ChangeDisplaySettingsW          (lpDevMode, dwFlags);
}

LONG
WINAPI
ChangeDisplaySettingsExW_Detour (
  _In_ LPWSTR    lpszDeviceName,
  _In_ DEVMODEW *lpDevMode,
       HWND      hWnd,
  _In_ DWORD     dwFlags,
  _In_ LPVOID    lParam)
{
  SK_LOG_FIRST_CALL

  static bool called = false;

  // Prevent mode changes when nothing has actually changed!
  if ( (! called) &&
       (lpszDeviceName == nullptr && hWnd    == 0x0 && 
             lpDevMode == nullptr && dwFlags == 0x0 &&
                lParam == nullptr) )
  {
    SK_LOGi0 (
      L"ChangeDisplaySettingsExW ({all zero}) ignored because no previous "
      L"calls to the function were made."
    );

    return DISP_CHANGE_SUCCESSFUL;
  }

  LONG lRet = 0;

  if (config.display.force_windowed || config.render.dxgi.fake_fullscreen_mode)
  {
    SK_LOGi0 (
      L"ChangeDisplaySettingsExW ignored because windowed mode is forced."
    );

    return DISP_CHANGE_SUCCESSFUL;
  }


  if (! config.display.allow_refresh_change)
  {
    if (lpDevMode && (lpDevMode->dmFields & DM_DISPLAYFREQUENCY) != 0x0)
    {
      SK_LOGi0 (L"Ignoring Requested Refresh Rate (ChangeDisplaySettingsExW)");

      lpDevMode->dmFields &= ~DM_DISPLAYFREQUENCY;
    }
  }



  // NOP this sucker, we have borderless flip model in GL!
  if (config.render.gl.disable_fullscreen && config.apis.dxgi.d3d11.hook)
  {
    if ( lpDevMode == nullptr || ( (lpDevMode->dmFields & DM_PELSWIDTH) &&
                                   (lpDevMode->dmFields & DM_PELSHEIGHT) ) )
    {
      UINT Width  = lpDevMode != nullptr ? lpDevMode->dmPelsWidth  : 0;
      UINT Height = lpDevMode != nullptr ? lpDevMode->dmPelsHeight : 0;

      SK_GL_SetVirtualDisplayMode (hWnd, (dwFlags & CDS_UPDATEREGISTRY) || (dwFlags & CDS_FULLSCREEN), Width, Height);
    }

    if (SK_GL_OnD3D11 || SK_GL_ContextCount > 0)
      return DISP_CHANGE_SUCCESSFUL;
  }

  DEVMODEW dev_mode        = { };
           dev_mode.dmSize = sizeof (DEVMODEW);

  if (! config.window.res.override.isZero ())
  {
    if (lpDevMode != nullptr)
    {
      lpDevMode->dmPelsWidth  = config.window.res.override.x;
      lpDevMode->dmPelsHeight = config.window.res.override.y;
    }
  }

  EnumDisplaySettingsW_Original (lpszDeviceName, ENUM_CURRENT_SETTINGS, &dev_mode);

  if (lpDevMode == nullptr || dwFlags == CDS_TEST ||
     ((lpDevMode->dmDisplayFrequency != dev_mode.dmDisplayFrequency) && (lpDevMode->dmFields & DM_DISPLAYFREQUENCY) != 0x0) ||
     ((lpDevMode->dmPelsWidth        != dev_mode.dmPelsWidth)        && (lpDevMode->dmFields & DM_PELSWIDTH)        != 0x0) ||
     ((lpDevMode->dmPelsHeight       != dev_mode.dmPelsHeight)       && (lpDevMode->dmFields & DM_PELSHEIGHT)       != 0x0))
  {
    if (lpDevMode == nullptr)
    {
      // This restores the desktop's resolution. D3D9 does it when a fullscreen game loses focus,
      //   and the device is not lost without it; some games then wait for that forever.
      if (std::exchange (called, false))
      {
        lRet =
          ChangeDisplaySettingsExW_Original (lpszDeviceName, nullptr, hWnd, dwFlags, lParam);
      }

      return lRet;
    }

    if (dwFlags != CDS_TEST)
    {
      if (called)
        ChangeDisplaySettingsExW_Original (lpszDeviceName, lpDevMode, hWnd, CDS_RESET, lParam);

      called = true;

      lRet =
        ChangeDisplaySettingsExW_Original (lpszDeviceName, lpDevMode, hWnd, CDS_FULLSCREEN, lParam);
    }

    else
    {
      lRet =
        ChangeDisplaySettingsExW_Original (lpszDeviceName, lpDevMode, hWnd, dwFlags, lParam);
    }
  }

  for ( auto& display : SK_GetCurrentRenderBackend ().displays )
              display.setSDRWhiteLevel (0.0f);

  return
    lRet;
}

LONG
__stdcall
SK_ChangeDisplaySettingsEx ( _In_ LPCWSTR   lpszDeviceName,
                             _In_ DEVMODEW *lpDevMode,
                                  HWND      hWnd,
                             _In_ DWORD     dwFlags,
                             _In_ LPVOID    lParam )
{
  return
    ChangeDisplaySettingsExW_Original != nullptr           ?
    ChangeDisplaySettingsExW_Original (lpszDeviceName, lpDevMode, hWnd, dwFlags, lParam) :
    ChangeDisplaySettingsExW          (lpszDeviceName, lpDevMode, hWnd, dwFlags, lParam);
}

LONG
WINAPI
ChangeDisplaySettingsW_Detour (
  _In_opt_ DEVMODEW *lpDevMode,
  _In_     DWORD     dwFlags )
{
  SK_LOG_FIRST_CALL

  return
    ChangeDisplaySettingsExW_Detour (nullptr, lpDevMode, nullptr, dwFlags, nullptr);
}

using DisplayConfigSetDeviceInfo_pfn = LONG (WINAPI *)(
  _In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *setPacket
);
using DisplayConfigGetDeviceInfo_pfn = LONG (WINAPI *)(
  _In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *getPacket
);

DisplayConfigGetDeviceInfo_pfn DisplayConfigGetDeviceInfo_Original = nullptr;
DisplayConfigSetDeviceInfo_pfn DisplayConfigSetDeviceInfo_Original = nullptr;

LONG
WINAPI
DisplayConfigSetDeviceInfo_Detour (_In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *setPacket)
{
  SK_LOG_FIRST_CALL

  if (setPacket != nullptr)
  {
    // Nope, can't let OpenGL or Vulkan do this.
    if ((UINT32)setPacket->type == DISPLAYCONFIG_DEVICE_INFO_SET_SDR_WHITE_LEVEL)
    {
      SK_LOGi0 (L"*** Blocked attempt by application to change SDR White Level!");

      return ERROR_SUCCESS;
    }
  }
  
  return
    DisplayConfigSetDeviceInfo_Original (setPacket);
}

LONG
WINAPI
DisplayConfigGetDeviceInfo_Detour (_In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *getPacket)
{
  SK_LOG_FIRST_CALL
  
  return
    DisplayConfigGetDeviceInfo_Original (getPacket);
}

LONG
WINAPI
SK_DisplayConfigSetDeviceInfo (_In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *setPacket)
{
  return DisplayConfigSetDeviceInfo_Original != nullptr  ?
         DisplayConfigSetDeviceInfo_Original (setPacket) :
         DisplayConfigSetDeviceInfo          (setPacket);
}

LONG
WINAPI
SK_DisplayConfigGetDeviceInfo (_In_ DISPLAYCONFIG_DEVICE_INFO_HEADER *getPacket)
{
  return DisplayConfigGetDeviceInfo_Original != nullptr  ?
         DisplayConfigGetDeviceInfo_Original (getPacket) :
         DisplayConfigGetDeviceInfo          (getPacket);
}

void
SK_Display_HookModeChangeAPIs (void)
{
  static volatile LONG               hooked      = FALSE;
  if (! InterlockedCompareExchange (&hooked, TRUE, FALSE))
  {
    auto hModUser32 =
      SK_GetModuleHandle (L"user32");

    SK_CreateDLLHook2 (      L"user32",
                              "ChangeDisplaySettingsA",
                               ChangeDisplaySettingsA_Detour,
      static_cast_p2p <void> (&ChangeDisplaySettingsA_Original) );
    SK_CreateDLLHook2 (      L"user32",
                              "ChangeDisplaySettingsW",
                               ChangeDisplaySettingsW_Detour,
      static_cast_p2p <void> (&ChangeDisplaySettingsW_Original) );
    SK_CreateDLLHook2 (       L"user32",
                              "ChangeDisplaySettingsExA",
                               ChangeDisplaySettingsExA_Detour,
      static_cast_p2p <void> (&ChangeDisplaySettingsExA_Original) );
    SK_CreateDLLHook2 (       L"user32",
                              "ChangeDisplaySettingsExW",
                               ChangeDisplaySettingsExW_Detour,
      static_cast_p2p <void> (&ChangeDisplaySettingsExW_Original) );
    SK_CreateDLLHook2 (       L"user32",
                              "DisplayConfigSetDeviceInfo",
                               DisplayConfigSetDeviceInfo_Detour,
      static_cast_p2p <void> (&DisplayConfigSetDeviceInfo_Original) );
    SK_CreateDLLHook2 (       L"user32",
                              "DisplayConfigGetDeviceInfo",
                               DisplayConfigGetDeviceInfo_Detour,
      static_cast_p2p <void> (&DisplayConfigGetDeviceInfo_Original) );

    EnumDisplaySettingsA_Original =
      (EnumDisplaySettingsA_pfn) SK_GetProcAddress
      ( hModUser32, "EnumDisplaySettingsA" );
    EnumDisplaySettingsW_Original =
      (EnumDisplaySettingsW_pfn) SK_GetProcAddress
      ( hModUser32, "EnumDisplaySettingsW" );

    InterlockedIncrement (&hooked);
  }

  else
    SK_Thread_SpinUntilAtomicMin (&hooked, 2);
}

SK_ICommandProcessor*
SK_Render_InitializeSharedCVars (void)
{
  SK_ICommandProcessor 
    *pCommandProc = nullptr;

  SK_RunOnce ( pCommandProc =
          SK_GetCommandProcessor () );

  if (pCommandProc != nullptr)
  {
    pCommandProc->AddVariable ( "PresentationInterval",
            new SK_IVarStub <int> (
              &config.render.framerate.present_interval )
                              );
    pCommandProc->AddVariable ( "PreRenderLimit",
            new SK_IVarStub <int> (
              &config.render.framerate.pre_render_limit )
                              );
    pCommandProc->AddVariable ( "BufferCount",
            new SK_IVarStub <int> (
              &config.render.framerate.buffer_count )
                              );
  }

  else
    pCommandProc = SK_GetCommandProcessor ();

  return pCommandProc;
}

bool
SK_Display_ApplyDesktopResolution (MONITORINFOEX& mi)
{
  if ((! config.display.resolution.override.isZero ()) ||
         config.display.refresh_rate > 0.0f)
  {
    DEVMODEW devmode              = {               };
             devmode.dmSize       = sizeof (DEVMODEW);

    if (! config.display.resolution.override.isZero ())
    {
      devmode.dmFields     |= DM_PELSWIDTH | DM_PELSHEIGHT;
      devmode.dmPelsWidth   = config.display.resolution.override.x;
      devmode.dmPelsHeight  = config.display.resolution.override.y;
    }

    if (config.display.refresh_rate > 0.0f)
    {
      devmode.dmFields           |= DM_DISPLAYFREQUENCY;
      devmode.dmDisplayFrequency  =
        static_cast <DWORD> (std::roundf (config.display.refresh_rate));
    }

    if ( DISP_CHANGE_SUCCESSFUL ==
           SK_ChangeDisplaySettingsEx (
               mi.szDevice, &devmode,
               0, CDS_TEST, nullptr )
       )
    {
      if ( DISP_CHANGE_SUCCESSFUL ==
             SK_ChangeDisplaySettingsEx (
                 mi.szDevice, &devmode,
               0, 0/*CDS_UPDATEREGISTRY*/, nullptr )
         )
      {
        config.display.resolution.applied = true;
        return true;
      }
    }
  }

  return false;
};

void
SK_Vulkan_DisableThirdPartyLayers (void)
{
  SetEnvironmentVariableW (L"DISABLE_VULKAN_OBS_CAPTURE",               L"1");

  if (config.steam.disable_overlay)
  {
    SetEnvironmentVariableW (L"DISABLE_VK_LAYER_VALVE_steam_overlay_1", L"1");
    SetEnvironmentVariableW (L"ENABLE_VK_LAYER_VALVE_steam_overlay_1",  L"0");
  }
//SetEnvironmentVariableW (L"SteamNoOverlayUIDrawing",                  L"1");
//SetEnvironmentVariableW (L"DISABLE_RTSS_LAYER",                       L"1");
}

bool
SK_RenderBackend_V2::resetTemporaryDisplayChanges (void)
{
  if (SK_GetFramesDrawn () > 0 || config.render.dxgi.temporary_dwm_hdr || config.display.resolution.applied || SK_IsModuleLoaded (L"vulkan-1.dll"))
  {
    if (config.render.dxgi.temporary_dwm_hdr)
    {
      for ( auto pHDROutput : hdr_enabled_displays )
      {
        SK_Display_DisableHDR (pHDROutput);
      }
    }

    if (config.display.resolution.applied)
    {
      return 
        SK_ChangeDisplaySettingsEx (
          nullptr, nullptr,
            0, CDS_RESET, nullptr  ) == DISP_CHANGE_SUCCESSFUL;
    }

    if (WaitForSingleObject (__SK_DLL_TeardownEvent, 0) != WAIT_OBJECT_0)
    {
      // This may re-enable HDR, we don't want that while shutting down
      updateOutputTopology ();
    }

    for ( auto& display : displays )
    {
      display.setSDRWhiteLevel (0.0);
    }

    return true;
  }

  return false;
}

bool
SK_RenderBackend_V2::output_s::setSDRWhiteLevel (float fNits)
{
  if (hdr.enabled)
  {
    DISPLAYCONFIG_SDR_WHITE_LEVEL
      getSdrWhiteLevel                  = { };
      getSdrWhiteLevel.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
      getSdrWhiteLevel.header.size      = sizeof         (DISPLAYCONFIG_SDR_WHITE_LEVEL);
      getSdrWhiteLevel.header.adapterId = vidpn.targetInfo.adapterId;
      getSdrWhiteLevel.header.id        = vidpn.targetInfo.id;

    DISPLAYCONFIG_SET_SDR_WHITE_LEVEL
      setSdrWhiteLevel                  = { };
      (UINT32 &)
      setSdrWhiteLevel.header.type      = (UINT32)DISPLAYCONFIG_DEVICE_INFO_SET_SDR_WHITE_LEVEL;
      setSdrWhiteLevel.header.size      = sizeof (DISPLAYCONFIG_SET_SDR_WHITE_LEVEL);
      setSdrWhiteLevel.header.adapterId = vidpn.targetInfo.adapterId;
      setSdrWhiteLevel.header.id        = vidpn.targetInfo.id;

    if (fNits == 0.0f)
    {
      if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getSdrWhiteLevel ) )
      {
        fNits =
          (static_cast <float> (getSdrWhiteLevel.SDRWhiteLevel) / 1000.0f) * 80.0f;
      }

      else
        return false;
    }

    setSdrWhiteLevel.SDRWhiteLevel =
      static_cast <ULONG> ((1000.0f * fNits) / 80.0f);
    setSdrWhiteLevel.finalValue    = TRUE;

    if ( ERROR_SUCCESS == SK_DisplayConfigSetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&setSdrWhiteLevel ) )
    {
      // Expected, but we will read the actual value back below.
      hdr.white_level = fNits;

      if ( ERROR_SUCCESS == SK_DisplayConfigGetDeviceInfo ( (DISPLAYCONFIG_DEVICE_INFO_HEADER *)&getSdrWhiteLevel ) )
      {
        hdr.white_level =
          (static_cast <float> (getSdrWhiteLevel.SDRWhiteLevel) / 1000.0f) * 80.0f;
      }
    }

    return true;
  }

  return false;
}


void
SK_DComp_SetupCompositorClock (void)
{
  if (config.render.framerate.boost_composite_clock)
  {
    static HMODULE dcomp_dll =
      SK_LoadLibraryW (L"dcomp.dll");
  
    using  DCompositionBoostCompositorClock_pfn = HRESULT (WINAPI *)(BOOL);
    static DCompositionBoostCompositorClock_pfn
          _DCompositionBoostCompositorClock =
          (DCompositionBoostCompositorClock_pfn)SK_GetProcAddress (dcomp_dll,
          "DCompositionBoostCompositorClock");
  
    if (_DCompositionBoostCompositorClock != nullptr)
        _DCompositionBoostCompositorClock (TRUE);
  }
}

void
SK_Display_UpdateVRRStatusUsingVBlankTimestamps (void)
{
  SK_PROFILE_SCOPED_TASK (SK_Display_UpdateVRRStatusUsingVBlankTimestamps)

  if (config.apis.NvAPI.gsync_status)
  {
    auto& rb =
      SK_GetCurrentRenderBackend ();

    const auto active_display =
      std::clamp (rb.active_display,0,SK_RenderBackend_V2::_MAX_DISPLAYS-1);

    auto& display =
      rb.displays [active_display];

    auto& stats =
      display.statistics;

    const float fVBlankHz =
      stats.vblank_counter.getVBlankHz (
              SK_QueryPerf ().QuadPart );

    const auto& vsync_freq =
      display.signal.timing.vsync_freq;

    const float fFixedRefreshHz = vsync_freq.Denominator <= 0.0f ? 0.0f :
             static_cast <float> (vsync_freq.Numerator) /
             static_cast <float> (vsync_freq.Denominator);

    // NVAPI status checks are heavily throttled, there are cases where
    //   the official driver's status is not accurate and we must use the
    //     VBLANK counter rate instead.
    if (  fVBlankHz > 0.0f &&
          fVBlankHz <= fFixedRefreshHz - (fFixedRefreshHz * fFixedRefreshHz) /3600.0f )
    {
      // If the VBLANK counter rate is lower than Reflex's limit, then we can infer that
      //   VRR is actually active.
      rb.gsync_state.active = true;
    }
  }
}

void
SK_Render_CountVBlanks ()
{
  SK_PROFILE_SCOPED_TASK (SK_Render_CountVBlanks)

  static HANDLE hVRREvent =
    SK_CreateEvent (nullptr, FALSE, FALSE, nullptr);

  SK_RunOnce (SK_DComp_SetupCompositorClock ());

  static HANDLE hVBlankThread =
    SK_Thread_CreateEx ([](LPVOID) -> DWORD
    {
      auto& rb =
        SK_GetCurrentRenderBackend ();

      HANDLE                            vrr_events [] = { __SK_DLL_TeardownEvent, hVRREvent };
      while (WaitForMultipleObjects (2, vrr_events, FALSE, 500UL) != WAIT_OBJECT_0)
      {
        SK_Display_UpdateVRRStatusUsingVBlankTimestamps ();

        DXGI_FRAME_STATISTICS
             frameStats = {};

        // Keep a cache for the DXGI Containing Output, because it is
        //   expensive to query and we want to avoid lock contention.
        static SK_ComPtr <IDXGIOutput> pOutput;
        static IDXGISwapChain         *pLastChain     = nullptr;
        static RECT                    lastWindowRect = {};
        {
          std::scoped_lock <SK_Thread_HybridSpinlock>
          backend_res_lock              (rb.res_lock);

          if (SK_ComQIPtr <IDXGISwapChain> pSwapChain = rb.swapchain.p;
                                           pSwapChain.p != nullptr)
          {
            if (     pOutput.p == nullptr    ||
                  pSwapChain.p != pLastChain || !EqualRect (&game_window.actual.window, &lastWindowRect))
            { if((pSwapChain.p != pLastChain || !EqualRect (&game_window.actual.window, &lastWindowRect))
                  && pOutput.p != nullptr)
                     pOutput.Release ();

              SK_LOGi1 (L"Cached DXGI Containing Output Is Invalid");

              rb.gsync_state.update (true);

              pSwapChain->GetContainingOutput (&pOutput.p);
            }

            lastWindowRect = game_window.actual.window;
            pLastChain     = pSwapChain.p;
          }
        }

        DwmFlush ();

        if (pOutput.p != nullptr)
        {   pOutput->WaitForVBlank ();

          std::scoped_lock <SK_Thread_HybridSpinlock>
          backend_res_lock              (rb.res_lock);

          if (SK_ComQIPtr <IDXGISwapChain> pSwapChain = rb.swapchain.p;
                                           pSwapChain.p != nullptr)
          {
            pSwapChain->GetFrameStatistics (&frameStats);
          }
        }

        int active_display = 
          std::clamp (rb.active_display, 0, SK_RenderBackend_V2::_MAX_DISPLAYS-1);

        rb.active_display = active_display;

        if (frameStats.PresentCount != 0)
        {
          auto& nvapi_display =
            rb.displays [active_display].nvapi;
          auto& stats =
            rb.displays [active_display].statistics;

          const ULONGLONG& kSyncQPC =
            (ULONGLONG &)frameStats.SyncQPCTime.QuadPart;

          if (stats.vblank_counter.last_qpc_refreshed < kSyncQPC &&
              stats.vblank_counter.addRecord (
              nvapi_display.display_handle, &frameStats,kSyncQPC))
          {
            stats.vblank_counter.last_qpc_refreshed =   kSyncQPC;
          }
        }

        else if (sk::NVAPI::nv_hardware)
        {
          //
          // Sample NVIDIA's VBlank counter from this thread, because that API
          //   has massive performance penalties and this thread runs constantly
          //     with little to no real workload.
          //
          auto& nvapi_display =
            rb.displays [active_display].nvapi;

          auto& stats =
            rb.displays [active_display].statistics;

          if (nvapi_display.display_handle != nullptr)
          {
            bool got_new_reading = false;

            while (! got_new_reading)
            {
              const auto current_frame =
                SK_GetFramesDrawn ();

              if (stats.vblank_counter.last_frame_sampled < current_frame &&
                  stats.vblank_counter.addRecord (
                  nvapi_display.display_handle, nullptr, SK_QueryPerf ().QuadPart))
              {
                stats.vblank_counter.last_frame_sampled = current_frame;
                got_new_reading = true;
              }

              else
              {
                if (WaitForSingleObject (__SK_DLL_TeardownEvent, 2) != WAIT_OBJECT_0)
                  continue;

                break;
              }
            }
          }
        }
      }

      SK_Thread_CloseSelf ();

      return 0;
    }, L"[SK] VBlank Counter", nullptr);

  SetEvent (hVRREvent);
}

void
SK_RenderBackend_V2::postNewFrameOnThread (SK_TLS *pTLS, bool designated_thread_may_change) noexcept
{
  ULONG64 ullFramesPresented =
    InterlockedIncrement (&pTLS->render->frames_presented);

  static DWORD last_render_thread_ = 0U;

  // D3D11 should always use the most recently active thread
  //   as the "render thread," D3D12 should use the thread
  //     that has presented the most frames.
  const bool render_thread_popularity_based =
                  nullptr != d3d11.immediate_ctx ||
    SK_API_IsLayeredOnD3D11 (api);


  if (designated_thread_may_change)
  {
    if (render_thread_popularity_based)
    {
      if (ullFramesPresented > most_frames)
      {
        InterlockedExchange ( &most_frames,
                                 ullFramesPresented );
      }

      InterlockedExchange ( &thread,
                          SK_Thread_GetCurrentId () );

      InterlockedExchange ( &last_thread,
                               SK_Thread_GetCurrentId () );
    }
  }

  // One and done, this thread designation is never allowed to change
  //   after we establish it on the first frame presented...
  else if (! ReadULongAcquire (&thread))
  {
    InterlockedExchange ( &thread,
                        SK_Thread_GetCurrentId () );
  }

  if (thread != last_render_thread_)
  {
    static            int render_thread_changes = 0;
    static auto constexpr MaxThreadChangesToLog = 5;

    if (last_render_thread_ != 0 &&
             render_thread_changes++ < MaxThreadChangesToLog)
    {
      SK_LOGi0 (L"Render thread has changed to %lu", thread);
    }

    last_render_thread_ = thread;
  }

  // Unused on various codepaths
  std::ignore = ullFramesPresented;
};

// Call to forcefully unbind Flip Model resources, as required
// during SwapChain cleanup.
void
SK_RenderBackend_V2::d3d11_s::clearState (void) noexcept
{
  // We may have cached textures preventing the destruction of the original
  //   D3D11 device associated with this SwapChain, so clear those now.
  SK_D3D11_ResetTexCache ();

  const auto& parent =
    SK_GetCurrentRenderBackend ();

  // Only attempt this on the thread actively presenting frames.
  if (immediate_ctx != nullptr &&
      parent.thread == SK_GetCurrentThreadId ())
  {
    immediate_ctx->ClearState ();
    immediate_ctx->Flush      ();
  }
}