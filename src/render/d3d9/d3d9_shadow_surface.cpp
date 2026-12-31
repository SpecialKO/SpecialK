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

#ifndef __SK_SUBSYSTEM__
#define __SK_SUBSYSTEM__ L"   D3D9   "
#endif

#include <SpecialK/render/d3d9/d3d9_backend.h>
#include <SpecialK/render/d3d9/d3d9_shadow_surface.h>

#include <mutex>
#include <unordered_map>

using D3D9Surface_LockRect_pfn   = HRESULT (STDMETHODCALLTYPE *)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
using D3D9Surface_UnlockRect_pfn = HRESULT (STDMETHODCALLTYPE *)(IDirect3DSurface9*);
using D3D9Surface_GetDC_pfn      = HRESULT (STDMETHODCALLTYPE *)(IDirect3DSurface9*, HDC*);
using D3D9Surface_ReleaseDC_pfn  = HRESULT (STDMETHODCALLTYPE *)(IDirect3DSurface9*, HDC);

static D3D9Surface_LockRect_pfn   D3D9Surface_LockRect_Original   = nullptr;
static D3D9Surface_UnlockRect_pfn D3D9Surface_UnlockRect_Original = nullptr;
static D3D9Surface_GetDC_pfn      D3D9Surface_GetDC_Original      = nullptr;
static D3D9Surface_ReleaseDC_pfn  D3D9Surface_ReleaseDC_Original  = nullptr;

// {0F6B2F0A-6C0B-4B0E-9E57-3C1D5A7C94E2}
//
//   Private data that identifies backbuffers needing emulation; D3D9 discards
//     this along with the backbuffer, so there are no stale pointers to track.
static constexpr GUID SKID_D3D9ShadowedBackbuffer =
{ 0xf6b2f0a, 0x6c0b, 0x4b0e, { 0x9e, 0x57, 0x3c, 0x1d, 0x5a, 0x7c, 0x94, 0xe2 } };

// Games often reuse D3DPRESENT_PARAMETERS after SK has removed the lockable
//   flag from it, so once a game has asked for this, it stays that way.
static std::atomic_bool      _lockable_requested = false;
static std::atomic<D3DFORMAT> _requested_format  = D3DFMT_FORCE_DWORD; // = Nothing requested yet

enum class ShadowAccess {
  Pending, // Another call is still setting this up
  LockRect,
  GetDC
};

// Exists only while the game has the backbuffer locked.
//
//  * Surfaces hold a reference to their device, and keeping one cached would
//      prevent games from destroying their device.
struct ShadowLock {
  ShadowAccess                   access   = ShadowAccess::Pending;
  SK_ComPtr <IDirect3DDevice9>   pDevice  = nullptr;
  SK_ComPtr <IDirect3DSurface9>  pSysMem  = nullptr;
  SK_ComPtr <IDirect3DSurface9>  pConvert = nullptr; // Only if SK changed the backbuffer's format
  RECT                           rect     = { };
  bool                           readonly = false;
};

static std::mutex                                           _locks_mutex;
static std::unordered_map <IDirect3DSurface9 *, ShadowLock> _locks;

static bool
SK_D3D9_IsShadowed (IDirect3DSurface9 *pSurface)
{
  DWORD tag  = 0,
        size = sizeof (tag);

  return
    SUCCEEDED (pSurface->GetPrivateData (SKID_D3D9ShadowedBackbuffer, &tag, &size));
}

// Never call into D3D9 while holding _locks_mutex, D3D9 has a lock of its own.
static bool
SK_D3D9_ReserveShadowLock (IDirect3DSurface9 *pSurface)
{
  std::scoped_lock lock (_locks_mutex);

  return
    _locks.try_emplace (pSurface).second;
}

static void
SK_D3D9_CommitShadowLock (IDirect3DSurface9 *pSurface, ShadowLock&& shadow)
{
  std::scoped_lock lock (_locks_mutex);

  _locks.insert_or_assign (pSurface, std::move (shadow));
}

static void
SK_D3D9_CancelShadowLock (IDirect3DSurface9 *pSurface)
{
  std::scoped_lock lock (_locks_mutex);

  _locks.erase (pSurface);
}

static bool
SK_D3D9_TakeShadowLock (IDirect3DSurface9 *pSurface, ShadowAccess access, ShadowLock& shadow)
{
  std::scoped_lock lock (_locks_mutex);

  const auto it =
    _locks.find (pSurface);

  if (it == _locks.end () || it->second.access != access)
    return false;

  shadow = std::move (it->second);
        _locks.erase (it);

  return true;
}

// The format the game expects to find when it locks the backbuffer
static D3DFORMAT
SK_D3D9_GetShadowFormat (D3DFORMAT backbuffer_format)
{
  if (config.render.output.force_10bpc && backbuffer_format == D3DFMT_A2R10G10B10)
  {
    const D3DFORMAT requested =
      _requested_format.load ();

    return
      ( requested == D3DFMT_UNKNOWN ||
        requested == D3DFMT_FORCE_DWORD ) ? D3DFMT_X8R8G8B8
                                          : requested;
  }

  return backbuffer_format;
}

// Backbuffer -> System Memory
static HRESULT
SK_D3D9_ReadBackbuffer (IDirect3DSurface9 *pBackbuffer, ShadowLock& shadow)
{
  D3DSURFACE_DESC                     desc = { };
  HRESULT hr = pBackbuffer->GetDesc (&desc);

  if (FAILED (hr))
    return hr;

  hr = pBackbuffer->GetDevice (&shadow.pDevice.p);

  if (FAILED (hr))
    return hr;

  shadow.rect = { 0, 0, static_cast <LONG> (desc.Width),
                        static_cast <LONG> (desc.Height) };

  const D3DFORMAT format =
    SK_D3D9_GetShadowFormat (desc.Format);

  hr =
    shadow.pDevice->CreateOffscreenPlainSurface ( desc.Width, desc.Height, format,
                                                    D3DPOOL_SYSTEMMEM, &shadow.pSysMem.p, nullptr );

  if (FAILED (hr))
    return hr;

  IDirect3DSurface9 *pSource =
    pBackbuffer;

  // GetRenderTargetData and UpdateSurface cannot convert formats
  if (format != desc.Format)
  {
    hr =
      shadow.pDevice->CreateRenderTarget ( desc.Width, desc.Height, format,
                                             D3DMULTISAMPLE_NONE, 0, FALSE,
                                               &shadow.pConvert.p, nullptr );

    if (SUCCEEDED (hr))
      hr = shadow.pDevice->StretchRect (pBackbuffer, nullptr, shadow.pConvert, nullptr, D3DTEXF_NONE);

    if (FAILED (hr))
      return hr;

    pSource = shadow.pConvert;
  }

  return
    shadow.pDevice->GetRenderTargetData (pSource, shadow.pSysMem);
}

// System Memory -> Backbuffer
static HRESULT
SK_D3D9_WriteBackbuffer (IDirect3DSurface9 *pBackbuffer, ShadowLock& shadow)
{
  const POINT origin =
    { shadow.rect.left, shadow.rect.top };

  IDirect3DSurface9 *pDest =
    shadow.pConvert != nullptr ? shadow.pConvert.p
                               : pBackbuffer;

  HRESULT hr =
    shadow.pDevice->UpdateSurface (shadow.pSysMem, &shadow.rect, pDest, &origin);

  if (SUCCEEDED (hr) && shadow.pConvert != nullptr)
  {
    hr =
      shadow.pDevice->StretchRect ( shadow.pConvert, &shadow.rect,
                                    pBackbuffer,     &shadow.rect, D3DTEXF_NONE );
  }

  if (FAILED (hr))
  {
    SK_LOGi0 ( L"Failed to copy changes to a locked backbuffer: %ws",
                 SK_DescribeHRESULT (hr) );
  }

  return hr;
}

static HRESULT
STDMETHODCALLTYPE
D3D9Surface_LockRect_Detour ( IDirect3DSurface9 *This,
                              D3DLOCKED_RECT    *pLockedRect,
                              const RECT        *pRect,
                              DWORD              Flags )
{
  if (This == nullptr || (! SK_D3D9_IsShadowed (This)))
    return D3D9Surface_LockRect_Original (This, pLockedRect, pRect, Flags);

  SK_LOG_FIRST_CALL

  if (pLockedRect == nullptr || (! SK_D3D9_ReserveShadowLock (This)))
    return D3DERR_INVALIDCALL;

  ShadowLock shadow;

  HRESULT hr =
    SK_D3D9_ReadBackbuffer (This, shadow);

  if (SUCCEEDED (hr))
  {
    // Always wait; if the game were told to try again later, it would only
    //   cause another copy of the backbuffer to begin.
    hr =
      shadow.pSysMem->LockRect (pLockedRect, pRect, Flags & ~D3DLOCK_DONOTWAIT);
  }

  if (FAILED (hr))
  {
    SK_D3D9_CancelShadowLock (This);

    return hr;
  }

  if (pRect != nullptr)
    shadow.rect   = *pRect;

  shadow.readonly = (Flags & D3DLOCK_READONLY) != 0;
  shadow.access   = ShadowAccess::LockRect;

  SK_D3D9_CommitShadowLock (This, std::move (shadow));

  return hr;
}

static HRESULT
STDMETHODCALLTYPE
D3D9Surface_UnlockRect_Detour (IDirect3DSurface9 *This)
{
  if (This == nullptr || (! SK_D3D9_IsShadowed (This)))
    return D3D9Surface_UnlockRect_Original (This);

  ShadowLock shadow;

  if (! SK_D3D9_TakeShadowLock (This, ShadowAccess::LockRect, shadow))
    return D3DERR_INVALIDCALL;

  HRESULT hr =
    shadow.pSysMem->UnlockRect ();

  if (SUCCEEDED (hr) && (! shadow.readonly))
    hr = SK_D3D9_WriteBackbuffer (This, shadow);

  return hr;
}

static HRESULT
STDMETHODCALLTYPE
D3D9Surface_GetDC_Detour (IDirect3DSurface9 *This, HDC *phdc)
{
  if (This == nullptr || (! SK_D3D9_IsShadowed (This)))
    return D3D9Surface_GetDC_Original (This, phdc);

  SK_LOG_FIRST_CALL

  if (phdc == nullptr || (! SK_D3D9_ReserveShadowLock (This)))
    return D3DERR_INVALIDCALL;

  ShadowLock shadow;

  HRESULT hr =
    SK_D3D9_ReadBackbuffer (This, shadow);

  if (SUCCEEDED (hr))
    hr = shadow.pSysMem->GetDC (phdc);

  if (FAILED (hr))
  {
    SK_D3D9_CancelShadowLock (This);

    return hr;
  }

  shadow.access = ShadowAccess::GetDC;

  SK_D3D9_CommitShadowLock (This, std::move (shadow));

  return hr;
}

static HRESULT
STDMETHODCALLTYPE
D3D9Surface_ReleaseDC_Detour (IDirect3DSurface9 *This, HDC hdc)
{
  if (This == nullptr || (! SK_D3D9_IsShadowed (This)))
    return D3D9Surface_ReleaseDC_Original (This, hdc);

  ShadowLock shadow;

  if (! SK_D3D9_TakeShadowLock (This, ShadowAccess::GetDC, shadow))
    return D3DERR_INVALIDCALL;

  HRESULT hr =
    shadow.pSysMem->ReleaseDC (hdc);

  // Wrong HDC, the game still has the correct one
  if (FAILED (hr))
  {
    SK_D3D9_CommitShadowLock (This, std::move (shadow));

    return hr;
  }

  return
    SK_D3D9_WriteBackbuffer (This, shadow);
}

static bool
SK_D3D9_HookSurfaceLocks (IDirect3DSurface9 *pSurface)
{
  static std::mutex _hook_mutex;
  std::scoped_lock
        lock (_hook_mutex);

  void** vftable =
    *reinterpret_cast <void ***> (pSurface);

  auto Hook = [&](const wchar_t *wszName, DWORD idx, void *pDetour, void **ppOriginal)
  {
    return
      *ppOriginal != nullptr ||
        MH_OK == SK_CreateVFTableHook (wszName, vftable, idx, pDetour, ppOriginal);
  };

  // Release functions go first, so that there is never a lock without an unlock
  return
    Hook ( L"IDirect3DSurface9::UnlockRect", 14,
             D3D9Surface_UnlockRect_Detour, (void **)&D3D9Surface_UnlockRect_Original ) &&
    Hook ( L"IDirect3DSurface9::ReleaseDC",  16,
             D3D9Surface_ReleaseDC_Detour,  (void **)&D3D9Surface_ReleaseDC_Original  ) &&
    Hook ( L"IDirect3DSurface9::LockRect",   13,
             D3D9Surface_LockRect_Detour,   (void **)&D3D9Surface_LockRect_Original   ) &&
    Hook ( L"IDirect3DSurface9::GetDC",      15,
             D3D9Surface_GetDC_Detour,      (void **)&D3D9Surface_GetDC_Original      );
}

void
SK_D3D9_ShadowSurface_NoteRequest (const D3DPRESENT_PARAMETERS *pparams)
{
  if (pparams == nullptr)
    return;

  // Ignore SK's own 10-bpc override if the game is reusing its parameters
  if ( _requested_format.load () == D3DFMT_FORCE_DWORD  ||
       pparams->BackBufferFormat != D3DFMT_A2R10G10B10  ||
       (! config.render.output.force_10bpc) )
  {
    _requested_format = pparams->BackBufferFormat;
  }

  if (pparams->Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER)
  {
    if (! _lockable_requested.exchange (true))
      SK_LOGi0 (L"Game requested a lockable backbuffer, it will be emulated in FlipEx mode.");
  }
}

void
SK_D3D9_ShadowSurface_PreReset (IDirect3DDevice9 *pDevice)
{
  if (pDevice == nullptr || (! _lockable_requested))
    return;

  SK_ComPtr <IDirect3DSurface9>                                       pBackbuffer;
  if (FAILED (pDevice->GetBackBuffer (0, 0, D3DBACKBUFFER_TYPE_MONO, &pBackbuffer.p)))
    return;

  // Destroyed after the mutex is released
  ShadowLock abandoned;

  std::scoped_lock lock (_locks_mutex);

  const auto it =
    _locks.find (pBackbuffer);

  if (it != _locks.end ())
  {
    abandoned = std::move (it->second);
             _locks.erase (it);
  }
}

void
SK_D3D9_ShadowSurface_PostReset (IDirect3DDevice9 *pDevice)
{
  if (pDevice == nullptr || (! _lockable_requested))
    return;

  SK_ComPtr <IDirect3DSwapChain9>        pSwapChain;
  if (FAILED (pDevice->GetSwapChain (0, &pSwapChain.p)) || pSwapChain == nullptr)
    return;

  D3DPRESENT_PARAMETERS              pparams = { };
  pSwapChain->GetPresentParameters (&pparams);

  // Anything else can be locked natively
  if (pparams.SwapEffect != D3DSWAPEFFECT_FLIPEX)
    return;

  SK_ComPtr <IDirect3DSurface9>                                       pBackbuffer;
  if (FAILED (pSwapChain->GetBackBuffer (0, D3DBACKBUFFER_TYPE_MONO, &pBackbuffer.p)))
    return;

  static constexpr DWORD tag = 1;

  if ( (! SK_D3D9_HookSurfaceLocks (pBackbuffer)) ||
       FAILED (pBackbuffer->SetPrivateData (SKID_D3D9ShadowedBackbuffer, &tag, sizeof (tag), 0)) )
  {
    SK_ImGui_Warning (L"D3D9 Game is not Compatible With FlipEx (Lockable Backbuffer)");
  }
}
