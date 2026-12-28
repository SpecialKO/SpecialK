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

#ifndef __SK__LIVE_PATCH_H__
#define __SK__LIVE_PATCH_H__

struct IUnknown;
#include <Unknwnbase.h>

// Replaces functions of Special K while a game is running, see docs/live-patching.md
//
//   Only in development builds (tools/livepatch.props defines SK_LIVE_PATCH),
//     in all others these do nothing and compile to nothing.
//
#ifdef SK_LIVE_PATCH
void    SK_LivePatch_Init     (void);
void    SK_LivePatch_EndFrame (void);

// A section of the control panel
void    SK_LivePatch_ControlPanel (void);

// Code in a patch is in another DLL, but it counts as Special K's own
HMODULE SK_LivePatch_GetOwner (HMODULE hMod) noexcept;

// What was patched, or nullptr if nothing was. Stays valid, and changes only if something is patched
const wchar_t*
        SK_LivePatch_GetSummary (void) noexcept;
#else
inline void    SK_LivePatch_Init     (void) { }
inline void    SK_LivePatch_EndFrame (void) { }
inline void    SK_LivePatch_ControlPanel (void) { }
inline HMODULE SK_LivePatch_GetOwner (HMODULE hMod) noexcept { return hMod; }
inline const wchar_t*
               SK_LivePatch_GetSummary (void) noexcept { return nullptr; }
#endif

#endif /* __SK__LIVE_PATCH_H__ */
