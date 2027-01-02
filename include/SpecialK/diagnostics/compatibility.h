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

#ifndef __SK__COMPATIBILITY_H__
#define __SK__COMPATIBILITY_H__

enum class SK_NV_Bloat {
  None       = 0x0,
  RxCore     = 0x1,
};

#ifndef _HRESULT_DEFINED
#define _HRESULT_DEFINED
#ifdef __midl
typedef LONG HRESULT;
#else
typedef _Return_type_success_(return >= 0) long HRESULT;
#endif // __midl
#endif // !_HRESULT_DEFINED

HRESULT SK_COMPAT_FixNahimicDeadlock (void);

// Keeps the Volatile engine's debug helper (vdebug.dll) from overflowing its
//   fixed-size module table now that Special K's DLLs are in the process too.
void    SK_COMPAT_FixVolatileDebugHelper (void);

bool SK_COMPAT_IsSystemDllInstalled (const wchar_t* wszDll, bool* locally = nullptr);

bool SK_COMPAT_IsFrapsPresent (void);
void SK_COMPAT_UnloadFraps    (void);

bool SK_COMPAT_CheckStreamlineSupport (HMODULE hModInterposer = SK_GetModuleHandleW (L"sl.interposer.dll"));

bool SK_COMPAT_IgnoreDxDiagnCall  (LPCVOID pReturn = _ReturnAddress ());
bool SK_COMPAT_IgnoreNvCameraCall (LPCVOID pReturn = _ReturnAddress ());
bool SK_COMPAT_IgnoreEOSOVHCall   (LPCVOID pReturn = _ReturnAddress ());

bool SK_COMPAT_IsIncompatibleWinHTTP     (void);
void SK_COMPAT_WarnIfIncompatibleWinHTTP (void);

bool SK_COMPAT_FixWinINetImports (void);

// Use instead of InternetOpen; WinINet does not work if a proxy winhttp.dll is loaded.
LPVOID SK_COMPAT_InternetOpen (const wchar_t* wszAgent);

void SK_COMPAT_ApplyHIDAttachFixUps (void);

std::optional <bool> SK_COMPAT_IsRTSSUsingDetoursHooking (void);
void                 SK_COMPAT_WarnIfRTSSIsIncompatible  (void);


#include <render/ngx/streamline.h>

sl::Result SK_slGetNativeInterface (void *proxyInterface, void **baseInterface);
sl::Result SK_slUpgradeInterface   (                      void **baseInterface);

#define _ExchangeProxyForNative(x,y) { auto pOrig = (x).p; pOrig->AddRef (); (x) = (y); pOrig->Release (); }

#endif /* __SK_COMPATIBILITY_H__ */