//
// Special K plug-in SDK: in place of Special K's own header of this name, for the ones
//   of its headers that a plug-in compiles (com_util.h)
//

#pragma once

#include <Windows.h>

inline void SK_Thread_SpinUntilFlagged (const volatile LONG* flag) noexcept
{
  while (*flag == 0)
    SwitchToThread ();
}
