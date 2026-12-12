// Special K plug-in SDK: the Special K helpers ini.cpp and parameter.cpp call,
//   for a plug-in that compiles them into itself (see compat/SpecialK/stdafx.h)

#include <SpecialK/stdafx.h>

#include <ShlObj.h>
#include <cstdarg>

SK_TLS*
SK_TLS_Bottom (void)
{
  thread_local SK_TLS tls;
  return &tls;
}

std::wstring
__cdecl
SK_FormatStringW (wchar_t const* const fmt, ...)
{
  va_list args;
  va_start (args, fmt);
  const int len = _vscwprintf (fmt, args);
  va_end   (args);

  if (len <= 0)
    return std::wstring ();

  std::wstring out (static_cast <size_t> (len) + 1, L'\0');

  va_start (args, fmt);
  _vsnwprintf_s (out.data (), out.size (), _TRUNCATE, fmt, args);
  va_end   (args);

  out.resize (static_cast <size_t> (len));
  return out;
}

// Collapses repeated slashes and removes trailing ones, as Special K does
void
SK_StripTrailingSlashesW (wchar_t* wszInOut)
{
  if (wszInOut == nullptr)
    return;

  auto is_slash = [](wchar_t c) { return c == L'\\' || c == L'/'; };

  wchar_t* out = wszInOut;

  for (const wchar_t* in = wszInOut; *in != L'\0'; ++in)
  {
    if (is_slash (*in) && out > wszInOut && is_slash (*(out - 1)))
      continue;

    *out++ = *in;
  }

  while (out > wszInOut && is_slash (*(out - 1)))
    --out;

  *out = L'\0';
}

// Special K hides the user's name in log paths; a plug-in's INI code only
//   uses these for its (disabled) log lines
char*    SK_StripUserNameFromPathA (char*    szInOut)  { return szInOut;  }
wchar_t* SK_StripUserNameFromPathW (wchar_t* wszInOut) { return wszInOut; }

bool
__stdcall
SK_CreateDirectories (const wchar_t* wszPath)
{
  if (wszPath == nullptr)
    return false;

  wchar_t wszDir [MAX_PATH + 2] = { };
  wcsncpy_s (wszDir, wszPath, _TRUNCATE);

  for (wchar_t* p = wszDir; *p != L'\0'; ++p)
    if (*p == L'/') *p = L'\\';

  // Paths ending in a separator are directories; otherwise drop the file name
  const size_t len = wcslen (wszDir);
  if (len > 0 && wszDir [len - 1] != L'\\')
    PathRemoveFileSpecW (wszDir);

  if (*wszDir == L'\0' || PathIsDirectoryW (wszDir))
    return true;

  const int ret =
    SHCreateDirectoryExW (nullptr, wszDir, nullptr);

  return ret == ERROR_SUCCESS || ret == ERROR_ALREADY_EXISTS || ret == ERROR_FILE_EXISTS;
}

uint64_t
SK_File_GetSize (const wchar_t* wszFile)
{
  WIN32_FILE_ATTRIBUTE_DATA
    data = { };

  if (! GetFileAttributesExW (wszFile, GetFileExInfoStandard, &data))
    return 0;

  return (static_cast <uint64_t> (data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

size_t
SK_RemoveTrailingDecimalZeros (wchar_t* wszNum, size_t bufLen)
{
  if (wszNum == nullptr)
    return 0;

  size_t len = bufLen == 0 ? wcslen (wszNum)
                           : std::min (wcslen (wszNum), bufLen);

  const wchar_t* wszDecimal =
    wcschr (wszNum, L'.');

  // Always leave one digit following the .
  if (wszDecimal != nullptr && wszDecimal < wszNum + len)
  {
    while (wszNum + len > wszDecimal + 2 && wszNum [len - 1] == L'0')
      len--;
  }

  wszNum [len] = L'\0';

  return len;
}

// CRC-32 (zlib polynomial); ini.cpp only compares it with itself
uint32_t
crc32 (uint32_t crc, const void* buf, size_t size) noexcept
{
  static const auto table = []
  {
    std::array <uint32_t, 256> t = { };

    for (uint32_t i = 0; i < 256; ++i)
    {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t [i] = c;
    }

    return t;
  }();

  const auto* p = static_cast <const uint8_t *> (buf);

  crc = ~crc;

  while (size-- > 0)
    crc = table [(crc ^ *p++) & 0xFF] ^ (crc >> 8);

  return ~crc;
}

std::string
SK_WideCharToUTF8 (const std::wstring& in)
{
  if (in.empty ())
    return std::string ();

  const int len =
    WideCharToMultiByte (CP_UTF8, 0, in.data (), static_cast <int> (in.size ()), nullptr, 0, nullptr, nullptr);

  std::string out (static_cast <size_t> (len), '\0');

  WideCharToMultiByte (CP_UTF8, 0, in.data (), static_cast <int> (in.size ()), out.data (), len, nullptr, nullptr);

  return out;
}
