//
// Special K plug-in SDK: what code that was written for Special K itself includes first.
//
//  Put sdk/helpers/compat first on the plug-in's include path, and see sdk/helpers/sk_helpers.h.
//

#pragma once

#define SK_PLUGIN_SDK_HELPERS    1
#define SK_PLUGIN_SDK_OWN_LOG    1
#define SK_PLUGIN_SDK_OWN_FRAMES 1

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <cstdint>

// -- Logging: to Special K's log ---------------------------------------------------

// level 0 is always logged, a higher one if Special K's LogLevel is as high
void SK_PlugIn_Log (int level, const wchar_t* source, const wchar_t* fmt, ...);

#define SK_ARGS(...)            __VA_ARGS__
#define SK_STRIP_PARENTHESIS(X) X
#define SK_VARIADIC(X)          SK_STRIP_PARENTHESIS( SK_ARGS X )

#define SK_LOG(expr,level,source) SK_PlugIn_Log ((level), (source), SK_VARIADIC (expr))

#define SK_LOG0(expr,src) SK_LOG(expr,0,src)
#define SK_LOG1(expr,src) SK_LOG(expr,1,src)
#define SK_LOG2(expr,src) SK_LOG(expr,2,src)
#define SK_LOG3(expr,src) SK_LOG(expr,3,src)
#define SK_LOG4(expr,src) SK_LOG(expr,4,src)

#define SK_LOGs0(src,...) SK_PlugIn_Log (0, (src), __VA_ARGS__)
#define SK_LOGs1(src,...) SK_PlugIn_Log (1, (src), __VA_ARGS__)
#define SK_LOGs2(src,...) SK_PlugIn_Log (2, (src), __VA_ARGS__)

// The source of the lines below; a file can have another one
#ifndef __SK_SUBSYSTEM__
#define __SK_SUBSYSTEM__ L"PlugIn"
#endif

#define SK_LOGi0(...) SK_LOGs0 (__SK_SUBSYSTEM__, __VA_ARGS__)
#define SK_LOGi1(...) SK_LOGs1 (__SK_SUBSYSTEM__, __VA_ARGS__)
#define SK_LOGi2(...) SK_LOGs2 (__SK_SUBSYSTEM__, __VA_ARGS__)

#define SK_ReleaseAssert(expr) do { if (! (expr)) \
  SK_LOGs0 (L"PlugIn", L"Assertion failed: %ws (%ws:%d)", L#expr, __FILEW__, __LINE__); } while (0)

uint64_t SK_GetFramesDrawn (void);

// -- Special K's own code: INI files and parameters (sdk/ini), COM pointers ------------

#include "../../../ini/compat/SpecialK/stdafx.h"

#include <SpecialK/com_util.h>

// -- What plug-ins mostly need with it ---------------------------------------------------

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <atomic>
#include <cmath>
#include <functional>

#include <SpecialK/plugin_api.h>
#include <imgui/imgui.h>
#include <sk_imgui_shim.h>

#include "../../sk_helpers.h"
