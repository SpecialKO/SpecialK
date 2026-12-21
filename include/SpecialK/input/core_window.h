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

#pragma once

#include <Windows.h>

//
// UWP games (CoreWindow, running in an AppContainer)
//
//   * Windows does not deliver keyboard / mouse window messages to these games,
//       and GetAsyncKeyState (...) always reports that keys are up.
//
//   * The foreground window is an ApplicationFrameWindow owned by a different
//       process, never the game's own window.
//

// Call once per-frame; does nothing unless the game is a UWP game.
void SK_CoreWindow_Update          (void);

// True once CoreWindow events are the source of keyboard and mouse state.
bool SK_CoreWindow_IsInputSource   (void) noexcept;

// Same semantics as GetAsyncKeyState (...), minus the low-order bit.
SHORT SK_CoreWindow_GetKeyState    (int vKey) noexcept;

// If hWndForeground is the frame hosting the game's CoreWindow, returns the
//   CoreWindow; otherwise returns hWndForeground unmodified.
HWND SK_CoreWindow_ResolveForeground (HWND hWndForeground) noexcept;

// GetAncestor (...), but never leaves the process if hWnd is a CoreWindow.
HWND SK_CoreWindow_GetAncestor     (HWND hWnd, UINT gaFlags) noexcept;
