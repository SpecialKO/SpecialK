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

#ifndef __SK__D3D9_SHADOW_SURFACE_H__
#define __SK__D3D9_SHADOW_SURFACE_H__

#pragma once

struct IDirect3DDevice9;
typedef struct _D3DPRESENT_PARAMETERS_ D3DPRESENT_PARAMETERS;

//
// Lockable Backbuffer Emulation
//
//   D3DPRESENTFLAG_LOCKABLE_BACKBUFFER is invalid in combination with
//     D3DSWAPEFFECT_FLIPEX, so SK must remove it from games that use it.
//
//   Games that asked for a lockable backbuffer get a system memory copy of
//     it when they call LockRect / GetDC, and any changes they make are
//       copied to the real backbuffer in UnlockRect / ReleaseDC.
//

// Remembers what the game wants, call this -before- applying FlipEx overrides
void SK_D3D9_ShadowSurface_NoteRequest (const D3DPRESENT_PARAMETERS *pparams);

// Abandons any lock the game still has, call this before resetting a device
void SK_D3D9_ShadowSurface_PreReset    (IDirect3DDevice9 *pDevice);

// Begins emulation (if needed), call this after each successful reset
void SK_D3D9_ShadowSurface_PostReset   (IDirect3DDevice9 *pDevice);

#endif /* __SK__D3D9_SHADOW_SURFACE_H__ */
