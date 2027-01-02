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
// Settings for plug-ins, by the section and name that they have in the INI files.
//
//   Special K's own are the ones in its parameter list: each of those knows where the setting is while
//     the game runs (sk::Parameter::bind).  About twenty have another form there than in the INI file,
//       and nothing that turns one into the other: plug-ins do not see those.
//
//   A plug-in's own are in the [PlugIn.<name>] section of the game's INI file.  Plug-ins may ask from any
//     thread, but only the thread that saves the INI file changes it: until then, changes wait here.
//

#include <SpecialK/stdafx.h>
#include <SpecialK/plugin/plugin_settings.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <string>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"PlugInCfg"

namespace
{
  using section_t = std::map <std::wstring, std::wstring>;

  struct settings_s {
    std::mutex                         lock;
    std::map <std::wstring, section_t> sections; // the game's INI file as it was loaded, and what plug-ins changed
                                                 //   (the INI itself belongs to the thread that loads or saves it)
    std::map <std::wstring, section_t> changes;  // for the INI file; no text: remove it
    std::set <sk::iParameter *>        saves;    // Special K's own that are to be saved
  };

  settings_s& settings (void)
  {
    static settings_s* s = new settings_s (); // never freed: plug-ins may ask during teardown
    return *s;
  }

  // Calls fn with a (null) pointer to the parameter class for a type of the API; false for text
  template <typename Fn>
  bool with_type (uint32_t type, Fn&& fn)
  {
    switch (type)
    {
      case SK_SETTING_BOOL:  fn (static_cast <sk::ParameterBool  *> (nullptr)); return true;
      case SK_SETTING_INT:   fn (static_cast <sk::ParameterInt   *> (nullptr)); return true;
      case SK_SETTING_FLOAT: fn (static_cast <sk::ParameterFloat *> (nullptr)); return true;
      case SK_SETTING_INT64: fn (static_cast <sk::ParameterInt64 *> (nullptr)); return true;
      default:                                                                  return false;
    }
  }

  // Calls fn with the parameter as what it is
  template <typename Fn>
  void with_param (sk::iParameter* param, Fn&& fn)
  {
    const auto _Try = [&]<typename _P> (_P*)
    {
      if (auto* p = dynamic_cast <_P *> (param); p != nullptr)
      {
        fn (p);
        return true;
      }

      return false;
    };

    _Try (static_cast <sk::ParameterBool    *> (nullptr)) ||
    _Try (static_cast <sk::ParameterInt     *> (nullptr)) ||
    _Try (static_cast <sk::ParameterFloat   *> (nullptr)) ||
    _Try (static_cast <sk::ParameterInt64   *> (nullptr)) ||
    _Try (static_cast <sk::ParameterStringW *> (nullptr)) ||
    _Try (static_cast <sk::ParameterVec2f   *> (nullptr));
  }

  template <typename _P>
  std::wstring to_text (const typename _P::value_type& value)
  {
    _P param;
       param.set_value (value);

    return
      param.get_value_str ();
  }

  template <typename _P>
  typename _P::value_type from_text (const std::wstring& text)
  {
    _P param;
       param.set_value_str (text);

    return
      param.get_value ();
  }

  uint32_t give (const void* from, size_t size, void* value, uint32_t cb)
  {
    if (value != nullptr && size <= cb)
      memcpy (value, from, size);

    return
      static_cast <uint32_t> (size);
  }

  uint32_t give_text (const std::wstring& text, void* value, uint32_t cb)
  {
    const std::string utf8 = SK_WideCharToUTF8 (text);

    return
      give (utf8.c_str (), utf8.length () + 1, value, cb);
  }

  // What an INI file can hold as a name, and [PlugIn.<name>] Enable is Special K's
  bool valid_key (const std::wstring& key)
  {
    return
      key.find_first_of (L"=\r\n") == std::wstring::npos &&
      key.front ()                  != L'['               &&
      _wcsicmp (key.c_str (), L"Enable") != 0;
  }

  std::wstring section_of (const std::string& plugin)
  {
    return
      L"PlugIn." + SK_UTF8ToWideChar (plugin);
  }

}

uint32_t
SK_PlugInSettings_Get ( const std::string& plugin, const char* section, const char* name,
                        uint32_t           type,   void*       value,   uint32_t    cb )
{
  if (name == nullptr || *name == '\0')
    return 0;

  const std::wstring key = SK_UTF8ToWideChar (name);

  uint32_t size = 0;

  auto* param =
    section == nullptr ? nullptr
                       : g_ParameterFactory->find_parameter (SK_UTF8ToWideChar (section), key);

  // A plug-in's own, or one that is only in the INI file
  if (param == nullptr)
  {
    std::wstring text;

    if (section != nullptr || valid_key (key))
    {
      auto& s = settings ();

      std::scoped_lock lock (s.lock);

      const auto sec =
        s.sections.find (section != nullptr ? SK_UTF8ToWideChar (section) : section_of (plugin));

      if (sec != s.sections.cend ())
      {
        if (const auto it = sec->second.find (key); it != sec->second.cend ())
          text = it->second;
      }
    }

    if (text.empty ())
      return 0;

    if (type == SK_SETTING_TEXT)
      return give_text (text, value, cb);

    with_type (type, [&]<typename _P> (_P*)
    {
      const auto val = from_text <_P> (text);

      size = give (&val, sizeof (val), value, cb);
    });

    return size;
  }

  if (type == SK_SETTING_TEXT)
  {
    with_param (param, [&]<typename _P> (_P* p)
    {
      if (p->is_bound ())
        size = give_text (to_text <_P> (p->get_live ()), value, cb);
    });

    return size;
  }

  with_type (type, [&]<typename _P> (_P*)
  {
    if (auto* p = dynamic_cast <_P *> (param); p != nullptr && p->is_bound ())
    {
      const auto val = p->get_live ();

      size = give (&val, sizeof (val), value, cb);
    }
  });

  return size;
}

bool
SK_PlugInSettings_Set ( HMODULE  owner, const std::string& plugin, const char* section, const char* name,
                        uint32_t type,  const void*        value,  uint32_t    flags )
{
  if (name == nullptr || *name == '\0')
    return false;

  const std::wstring key = SK_UTF8ToWideChar (name);

  auto& s = settings ();

  if (section == nullptr)
  {
    if (! valid_key (key))
      return false;

    std::wstring text;

    if (value != nullptr)
    {
      if (type == SK_SETTING_TEXT)
        text = SK_UTF8ToWideChar (static_cast <const char *> (value));

      else if (! with_type (type, [&]<typename _P> (_P*)
      {
        text = to_text <_P> (*static_cast <const typename _P::value_type *> (value));
      })) return false;
    }

    if (text.find_first_of (L"\r\n") != std::wstring::npos)
      return false;

    const std::wstring own_section = section_of (plugin);

    {
      std::scoped_lock lock (s.lock);

      auto& now = s.sections [own_section] [key];

      if (now == text)
        return true;

      now                           = text;
      s.changes [own_section] [key] = std::move (text);
    }

    config.utility.save_async ();

    return true;
  }

  auto* param =
    g_ParameterFactory->find_parameter (SK_UTF8ToWideChar (section), key);

  if (param == nullptr)
    return false;

  if (value == nullptr)
    return param->restore_live (owner);

  bool changed = false,
       save    = false;

  const auto _Change = [&](auto* p, const auto& val)
  {
    if (! p->is_bound ())
      return;

    changed = true;

    if ((flags & SK_SETTING_SAVE) != 0)
      save = p->set_live (val);
    else
      p->override_live (owner, val);
  };

  if (type == SK_SETTING_TEXT)
  {
    const std::wstring text = SK_UTF8ToWideChar (static_cast <const char *> (value));

    with_param (param, [&]<typename _P> (_P* p)
    {
      _Change (p, from_text <_P> (text));
    });
  }

  else with_type (type, [&]<typename _P> (_P*)
  {
    if (auto* p = dynamic_cast <_P *> (param); p != nullptr)
      _Change (p, *static_cast <const typename _P::value_type *> (value));
  });

  if (save)
  {
    {
      std::scoped_lock lock (s.lock);

      s.saves.emplace (param);
    }

    config.utility.save_async ();
  }

  if (! changed)
    SK_LOGs0 (__SK_SUBSYSTEM__, L"A plug-in (%hs) cannot set [%hs] %hs: it has another type, or another form while the game runs",
                plugin.c_str (), section, name);

  return changed;
}

size_t
SK_PlugInSettings_Release (HMODULE owner)
{
  return
    g_ParameterFactory->restore_live (owner);
}

void
SK_PlugInSettings_Reload (void)
{
  g_ParameterFactory->renew_live ();

  auto& s = settings ();

  std::scoped_lock lock (s.lock);

  s.sections.clear ();

  if (auto* ini = SK_GetDLLConfig (); ini != nullptr)
  {
    for (const auto& [name, section] : ini->get_sections ())
      s.sections [name].insert (section.keys.cbegin (), section.keys.cend ());
  }

  // Not saved yet
  for (const auto& [name, keys] : s.changes)
  {
    for (const auto& [key, text] : keys)
      s.sections [name][key] = text;
  }
}

void
SK_PlugInSettings_Store (iSK_INI* ini)
{
  std::map <std::wstring, section_t> changes;
  std::set <sk::iParameter *>        saves;

  {
    auto& s = settings ();

    std::scoped_lock lock (s.lock);

    changes.swap (s.changes);
    saves.swap   (s.saves);
  }

  for (const auto& [section, keys] : changes)
  {
    if (keys.empty ())
      continue;

    auto& sec = ini->get_section (section);

    for (const auto& [key, text] : keys)
    {
      if (text.empty ()) sec.remove_key    (key);
      else               sec.add_key_value (key, text);
    }
  }

  // Some are not in the list of those that are always saved
  for (auto* param : saves)
  {
    with_param (param, [](auto* p) { p->store (p->get_live ()); });
  }
}
