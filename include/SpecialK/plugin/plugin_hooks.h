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

//
// Plug-ins' hooks: see src/plugins/plugin_hooks.cpp
//

#pragma once

#include <Windows.h>

// create_hook of the plug-in API; returns an MH_STATUS
int    SK_PlugInHooks_Create  (HMODULE owner, const wchar_t* name, void* target, void* detour, void** original);

// Removes owner's; returns how many there were
size_t SK_PlugInHooks_Release (HMODULE owner);

// Special K is about to hook this itself: if plug-ins were first, theirs come off ...
void   SK_PlugInHooks_MakeWay (void* target);
// ... and go on top of Special K's once that is there.  queued: the queued hooks are on now, so also theirs
void   SK_PlugInHooks_Applied (bool queued);
