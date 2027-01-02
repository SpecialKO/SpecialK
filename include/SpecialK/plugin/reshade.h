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

#ifndef __SK__RESHADE_H__
#define __SK__RESHADE_H__

#include <Unknwnbase.h>

#include <Windows.h>

#include <../depends/include/ReShade/reshade_api.hpp>
#include <../depends/include/ReShade/reshade_api_display.hpp>
#include <../depends/include/DirectXTex/DirectXTex.h>

HMODULE
__stdcall
SK_ReShade_GetDLL (void) noexcept;

void
SK_ReShade_LoadIfPresent (void);

bool
SK_ReShade_IsLocalDXGIPresent (void);

bool
SK_ReShade_IsLocalDLLPresent (void);

UINT64 SK_ReShadeAddOn_RenderEffectsD3D12   (IDXGISwapChain1*, ID3D12Resource*, ID3D12Fence*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE);
bool   SK_ReShadeAddOn_RenderEffectsD3D11   (IDXGISwapChain1*); // TODO: Make generic to post-process non-SwapChain buffers
bool   SK_ReShadeAddOn_RenderEffectsD3D11Ex (IDXGISwapChain1 *pSwapChain, ID3D11RenderTargetView *pRTV, ID3D11RenderTargetView *pRTV_sRGB);
bool   SK_ReShadeAddOn_Init               (HMODULE          reshade_module = nullptr);
void   SK_ReShadeAddOn_ActivateOverlay    (bool             activate);
bool   SK_ReShadeAddOn_IsOverlayActive    (void);

reshade::api::effect_runtime*
     SK_ReShadeAddOn_GetRuntimeForHWND      (HWND hWnd) noexcept;
reshade::api::effect_runtime*
     SK_ReShadeAddOn_GetRuntimeForSwapChain (IDXGISwapChain* pSwapChain) noexcept;

// True if ReShade's own Present hook has already drawn effects -and- its overlay this frame
bool SK_ReShadeAddOn_HasPresentedThisFrame  (IDXGISwapChain* pSwapChain) noexcept;

void SK_ReShadeAddOn_CleanupRTVs            (reshade::api::effect_runtime *runtime, bool must_wait = false);

reshade::api::effect_runtime*
SK_ReShadeAddOn_CreateEffectRuntime_D3D12 (ID3D12Device *pDevice, ID3D12CommandQueue *pCmdQueue, IDXGISwapChain *pSwapChain);

reshade::api::effect_runtime*
SK_ReShadeAddOn_CreateEffectRuntime_D3D11 (ID3D11Device *pDevice, ID3D11DeviceContext *pDevCtx, IDXGISwapChain *pSwapChain);

void SK_ReShadeAddOn_UpdateAndPresentEffectRuntime (reshade::api::effect_runtime *runtime) noexcept;
void SK_ReShadeAddOn_DestroyEffectRuntime          (reshade::api::effect_runtime *runtime);

void SK_ReShadeAddOn_CleanupConfigAndLogs (void);

#define RESHADE_MAKE_HANDLE(x) { (uint64_t)(x) }

struct reshade_format
{
  using format = reshade::api::format;

  reshade_format (format      F) : fmt_ (                      F)  {};
  reshade_format (DXGI_FORMAT F) : fmt_ (static_cast <format> (F)) {};

  operator DXGI_FORMAT (void) const
         { return static_cast <DXGI_FORMAT> (fmt_); }
  operator format      (void) const
         { return                            fmt_;  }

  inline bool isSRGB (void) const {
    return DirectX::IsSRGB (*this);
  }

  inline bool makeSRGB (void) {
    *this = DirectX::MakeSRGB (*this);

    return isSRGB ();
  }

  private:
    format fmt_;
};

bool SK_ReShade_WillRenoDXSeeWarpDevices (void);
BOOL SK_ReShade_HasRenoDX (void);

namespace reshade {
  inline constexpr GUID IID_UnwrappedObject = { 0x7f2c9a11, 0x3b4e, 0x4d6a, { 0x81, 0x2f, 0x5e, 0x9c, 0xd3, 0x7a, 0x1b, 0x42 } }; // {7F2C9A11-3B4E-4D6A-812F-5E9CD37A1B42}

  struct DECLSPEC_UUID("7F2C9A11-3B4E-4D6A-812F-5E9CD37A1B42") ReShadeRetrieveBaseInterface : IUnknown {};
  template <typename T>
  inline bool UnwrapObject(T** reshade_proxy) {
    auto* unknown = static_cast<IUnknown*>(*reshade_proxy);
    if (unknown == nullptr) return false;
    ReShadeRetrieveBaseInterface* native_base = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(&native_base))) {
      native_base->Release();
      *reshade_proxy = (T*)(native_base);
      return true;
    }
    assert(false);
    return false;
  }
};

#endif /* __SK__RESHADE_H__ */