// The sample's settings through Special K's INI code, compiled into the plug-in
//   (built with sdk/ini/compat first on the include path, like sdk/ini/sk_ini.cpp)

#include <SpecialK/stdafx.h>
#include "hello_ini.h"

namespace
{
  iSK_INI*            ini  = nullptr;
  sk::ParameterBool*  show = nullptr;
  bool                show_value = true;
}

void hello_ini_load (HMODULE self)
{
  wchar_t path [MAX_PATH + 2] = { };
  GetModuleFileNameW (self, path, MAX_PATH);
  PathRemoveFileSpecW (path);
  PathAppendW         (path, L"hello_plugin.ini");

  ini  = SK_CreateINI (path);
  show = static_cast <sk::ParameterBool *> (g_ParameterFactory->create_parameter <bool> (L"Show the sample window"));
  show->register_to_ini (ini, L"Hello.Window", L"Show");

  if (! show->load (show_value))
    show_value = true;
}

void hello_ini_save (void)
{
  if (ini == nullptr)
    return;

  show->store (show_value);
  ini->write  ();
}

bool hello_ini_show_window (void)
{
  return show_value;
}

void hello_ini_set_show_window (bool value)
{
  show_value = value;
  hello_ini_save ();
}
