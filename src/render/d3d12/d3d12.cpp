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
#define __SK_SUBSYSTEM__ L"Direct3D12"

#define _L2(w)  L ## w
#define  _L(w) _L2(w)

#define D3D12_IGNORE_SDK_LAYERS
#include <SpecialK/render/dxgi/dxgi_backend.h>
#include <SpecialK/render/d3d12/d3d12_interfaces.h>

#include <SpecialK/render/d3d12/d3d12_device.h>
#include <SpecialK/render/d3d12/d3d12_dxil_shader.h>
#include <SpecialK/render/d3d12/d3d12_command_queue.h>
#include <SpecialK/render/d3d12/d3d12_pipeline_library.h>

#include <imgui/backends/imgui_d3d12.h>

volatile LONG  __d3d12_hooked      = FALSE;
volatile LONG SK_D3D12_initialized = FALSE;

bool
SK_D3D12_Init (void)
{
  if (SK::DXGI::hModD3D12 == nullptr)
  {
    SK::DXGI::hModD3D12 =
      SK_Modules->LoadLibraryLL (L"d3d12.dll");
  }

  if (SK::DXGI::hModD3D12 != nullptr)
  {
    if (SK_D3D12_HookDeviceCreation ())
    {
      return true;
    }
  }

  return false;
}

void
SK_D3D12_Shutdown (void)
{
  if ( FALSE !=
         InterlockedCompareExchange ( &SK_D3D12_initialized,
                                        FALSE, TRUE ) )
  {
    InterlockedExchange (&__d3d12_hooked, FALSE);
    SK_FreeLibrary (SK::DXGI::hModD3D12);
  }
}

unsigned int
__stdcall
HookD3D12 (LPVOID user)
{
  UNREFERENCED_PARAMETER (user);

  if (! config.apis.dxgi.d3d12.hook)
    return 0;

  // This only needs to be done once...
  static bool        init = false;
  if (std::exchange (init,  true))
    return 0;

  SK_PROFILE_FIRST_CALL

  if ( GetModuleHandle (L"d3d12.dll") &&
            SK::DXGI::hModD3D12 == nullptr )
                       SK_D3D12_Init ();

  if (SK::DXGI::hModD3D12 != nullptr)
  {
    //bool success = SUCCEEDED (CoInitializeEx (nullptr, COINIT_MULTITHREADED))

    dll_log->Log (L"[  D3D 12  ]   Hooking D3D12");

    bool hooked_create_device  = SK_D3D12_Init ();
    bool need_additional_hooks =
      SK_D3D12_InstallDeviceHooks       (nullptr) == false ||
      SK_D3D12_InstallCommandQueueHooks (nullptr) == false;

    if (hooked_create_device && need_additional_hooks)
    {
      std::optional <SK_AutoEventMarker>
        DeviceMarker (std::in_place, L"[ Create Dummy D3D12 Device ]");

      SK_ComPtr <IDXGIAdapter> pAdapter;
      SK_ComPtr <ID3D12Device> pDevice;

      // RenoDX shares GPU resources from the first D3D12 device it sees with all others,
      //   so that must be the game's. HW devices are singletons (per-adapter), WARP is not.
      if (config.render.dxgi.use_warp_for_dev_hooks && (! SK_ReShade_WillRenoDXSeeWarpDevices ()))
      {
        SK_ComPtr <IDXGIFactory4>                     pFactory;
        if (CreateDXGIFactory1_Import != nullptr)
            CreateDXGIFactory1_Import (IID_PPV_ARGS (&pFactory));

        if (pFactory.p != nullptr)
            pFactory->EnumWarpAdapter (IID_PPV_ARGS (&pAdapter));
      }

      if ( D3D12CreateDevice_Import != nullptr &&
             SUCCEEDED (
               D3D12CreateDevice_Import (
                 pAdapter.p,  D3D_FEATURE_LEVEL_11_0,
                   __uuidof (ID3D12Device), (void **)&pDevice.p )
             )   
         )
      {
        reshade::UnwrapObject (&pDevice.p);

        SK_D3D12_InstallDeviceHooks       (pDevice.p);
        SK_D3D12_InstallCommandQueueHooks (pDevice.p);
      }
    }
  }

  else {
    // Disable this on future runs, because the DLL is not present
    //config.apis.dxgi.d3d12.hook = false;
  }

  return 0;
}

bool
SK_D3D12_HotSwapChainHook ( IDXGISwapChain3* pSwapChain,
                            ID3D12Device*    pDev12 )
{
  static bool                                               init = false;
  if ((! std::exchange (pLazyD3D12Chain, pSwapChain)) || (! init))
  {                     pLazyD3D12Device = pDev12;
    //
    // HACK for HDR RenderTargetView issues in D3D12
    //
    if (     pDev12                                  != nullptr &&
         D3D12Device_CreateRenderTargetView_Original == nullptr )
    {
      bool new_hooks = false;

      new_hooks |= SK_D3D12_InstallDeviceHooks       (pDev12);
      new_hooks |= SK_D3D12_InstallCommandQueueHooks (pDev12);

      if (new_hooks)
        SK_ApplyQueuedHooks ();

      init = true;
    }
  }

  return init;
}

void
__stdcall
SK_D3D12_UpdateRenderStats (IDXGISwapChain* pSwapChain)
{
  if (pSwapChain == nullptr || (! config.render.show))
    return;

  // Need more debug time with D3D12
  return;
}


void
SK_D3D12_ResetBufferIndexToZero (IDXGISwapChain* pSwapChain)
{
  if (pSwapChain == nullptr)
    return;

  SK_ComPtr <ID3D12Device>                           pD3D12Dev;
  pSwapChain->GetDevice (IID_ID3D12Device, (void **)&pD3D12Dev.p);

  bool d3d12 =
    (pD3D12Dev.p != nullptr);
  
  SK_ComQIPtr <IDXGISwapChain3>
           pSwap3 (pSwapChain);
  
  // When skipping resize operations in D3D12, there's an important side-effect that
  //   must be reproduced:
  //
  //    * Current Buffer Index reverts to 0 on success
  //
  //  --> We need to make several unsynchronized Present calls until we advance back to
  //        backbuffer index 0.
  if (d3d12 && pSwap3->GetCurrentBackBufferIndex () != 0)
  {
    int iUnsyncedPresents = 0;
  
    HRESULT hrUnsynced =
      pSwap3->Present (0, DXGI_PRESENT_RESTART | DXGI_PRESENT_DO_NOT_WAIT);
  
    while ( SUCCEEDED (hrUnsynced) ||
                       hrUnsynced == DXGI_ERROR_WAS_STILL_DRAWING )
    {
      ++iUnsyncedPresents;
  
      if (pSwap3->GetCurrentBackBufferIndex () == 0)
        break;
  
      hrUnsynced =
        pSwap3->Present (0, DXGI_PRESENT_RESTART | DXGI_PRESENT_DO_NOT_WAIT);
    }
  
    SK_LOGi0 (
      L"Issued %d unsync'd Presents to reset the SwapChain's current index to 0 "
      L"(required D3D12 ResizeBuffers behavior)", iUnsyncedPresents
    );
  }
}