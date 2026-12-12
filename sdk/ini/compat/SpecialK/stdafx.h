//
// Special K plug-in SDK: what Special K's ini.cpp and parameter.cpp need from
//   the rest of Special K, so a plug-in can compile them into itself.
//
//  Put sdk/ini/compat first on the plug-in's include path, then Special K's
//    include folder, and compile sdk/ini/sk_ini.cpp.
//

#pragma once

#define SK_PLUGIN_SDK_INI 1

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _CRT_NON_CONFORMING_SWPRINTFS
#define _CRT_NON_CONFORMING_SWPRINTFS
#endif

#include <Windows.h>
#include <Shlwapi.h>
#include <intrin.h>
#include <cassert>
#include <clocale>
#include <locale.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment (lib, "Shlwapi.lib")
#pragma comment (lib, "Shell32.lib")

// -- Assertions and logging: no Special K log in a plug-in --------------------
//
//  A plug-in with its own versions defines SK_PLUGIN_SDK_OWN_LOG (and its macros)
//    before including this header.

#ifndef SK_PLUGIN_SDK_OWN_LOG
#define SK_ReleaseAssert(expr) ((void)0)

#define SK_LOG(expr,level,source) ((void)0)
#define SK_LOG0(expr,src)         ((void)0)
#define SK_LOG1(expr,src)         ((void)0)
#define SK_LOG2(expr,src)         ((void)0)
#define SK_LOG3(expr,src)         ((void)0)
#define SK_LOG4(expr,src)         ((void)0)
#endif

// -- Lazily constructed globals ----------------------------------------------

template <typename T>
class SK_LazyGlobal
{
public:
  T* getPtr     (void) { std::call_once (once_, [this] { ptr_ = std::make_unique <T> (); }); return ptr_.get (); }
  T* operator-> (void) { return  getPtr (); }
  T& get        (void) { return *getPtr (); }
  operator T&   (void) { return *getPtr (); }

private:
  std::once_flag      once_;
  std::unique_ptr <T> ptr_;
};

namespace sk
{
  template <typename To, typename From>
  constexpr To narrow_cast (From v) noexcept { return static_cast <To> (v); }
}

// -- Per-thread scratch memory ------------------------------------------------

template <typename T>
class SK_TLS_HeapDataStore
{
public:
  ~SK_TLS_HeapDataStore (void) { if (data_ != nullptr) _aligned_free (data_); }

  T* alloc (size_t needed, bool zero_fill = false)
  {
    if (needed > len_)
    {
      if (data_ != nullptr)
        _aligned_free (data_);

      len_  = needed;
      data_ = static_cast <T *> (_aligned_malloc (len_ * sizeof (T) + (16 - ((len_ * sizeof (T)) % 16)), 16));

      if (data_ == nullptr)
      {
        len_ = 0;
        return nullptr;
      }

      zero_fill = true;
    }

    if (zero_fill && data_ != nullptr)
      memset (data_, 0, len_ * sizeof (T));

    return data_;
  }

private:
  T*     data_ = nullptr;
  size_t len_  = 0;
};

struct SK_TLS_ScratchMemory
{
  struct
  {
    SK_TLS_HeapDataStore <wchar_t> val;
    SK_TLS_HeapDataStore <wchar_t> key;
    SK_TLS_HeapDataStore <wchar_t> sec;
    SK_TLS_HeapDataStore <wchar_t> file_buffer;
    SK_TLS_HeapDataStore <char>    utf8_string;
  } ini;
};

struct SK_TLS
{
  SK_TLS_ScratchMemory  scratch;
  SK_TLS_ScratchMemory* scratch_memory = &scratch;
};

SK_TLS* SK_TLS_Bottom (void);

// -- Text and file helpers ----------------------------------------------------

static inline wchar_t* SK_CharNextW (const wchar_t* wszInput, size_t n = 1) noexcept
{
  if (n <= 0 || wszInput == nullptr)
    return nullptr;
  return const_cast <wchar_t *> (wszInput + n);
}

static inline wchar_t* SK_CharPrevW (const wchar_t* start, const wchar_t* x) noexcept
{
  return const_cast <wchar_t *> (x > start ? x - 1 : x);
}

std::wstring __cdecl SK_FormatStringW              (wchar_t const* const fmt, ...);
void                 SK_StripTrailingSlashesW      (wchar_t* wszInOut);
char*                SK_StripUserNameFromPathA     (char*    szInOut);
wchar_t*             SK_StripUserNameFromPathW     (wchar_t* wszInOut);
#define              SK_ConcealUserDir             SK_StripUserNameFromPathW
#define              SK_ConcealUserDirA            SK_StripUserNameFromPathA
bool __stdcall       SK_CreateDirectories          (const wchar_t* wszPath);
uint64_t             SK_File_GetSize               (const wchar_t* wszFile);
size_t               SK_RemoveTrailingDecimalZeros (wchar_t* wszNum, size_t bufLen = 0);
uint32_t             crc32                         (uint32_t crc, const void* buf, size_t size) noexcept;

// A plug-in has no frame counter of its own: report frames so INI files are written.
//   A plug-in that asks Special K (frames_drawn) defines SK_PLUGIN_SDK_OWN_FRAMES and
//   declares SK_GetFramesDrawn itself.
#ifndef SK_PLUGIN_SDK_OWN_FRAMES
inline uint64_t SK_GetFramesDrawn (void) { return 1; }
#endif

// Special K's DLL shutdown flag; a plug-in's is never set
inline volatile LONG __SK_DLL_Ending = 0;

class SK_AutoHandle
{
public:
  explicit SK_AutoHandle (HANDLE h) : m_h (h) { }
  ~SK_AutoHandle (void) { if (isValid ()) CloseHandle (m_h); }
  SK_AutoHandle (const SK_AutoHandle&)            = delete;
  SK_AutoHandle& operator= (const SK_AutoHandle&) = delete;
  operator HANDLE    (void) const { return m_h; }
  bool     isValid   (void) const { return m_h != nullptr && m_h != INVALID_HANDLE_VALUE; }

  HANDLE m_h;
};

std::string SK_WideCharToUTF8 (const std::wstring& in);

// The few Special K settings ini.cpp reads.  A plug-in with its own `config`
//   (SK_PLUGIN_SDK_OWN_CONFIG) gives it a compatibility.using_wine member.
struct sk_ini_compat_config_s {
  struct { bool using_wine = false; } compatibility;
};
#ifndef SK_PLUGIN_SDK_OWN_CONFIG
inline sk_ini_compat_config_s config;
#endif

#include <SpecialK/ini.h>
#include <SpecialK/parameter.h>
