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

#ifndef __SK__PARAMETER_H__
#define __SK__PARAMETER_H__

struct IUnknown;
#include <Unknwnbase.h>

#include <Windows.h>
#include <functional>
#include <vector>
#include <typeindex>
#include <memory>
#include <mutex>

#include <string>

#include <imgui/imgui.h>

interface iSK_INI;

namespace sk
{
class iParameter
{
public:
  iParameter (void) noexcept : type_ (std::type_index (typeid (iParameter))) {
    ini = nullptr;
  }

  virtual ~iParameter (void) noexcept { }

  virtual std::wstring get_value_str (void)                     = 0;
  virtual void         set_value_str (const wchar_t *str)       = 0;
  virtual void         set_value_str (const std::wstring&  str) = 0;

  // Read value from INI
  virtual bool load (void);

  // Store value in INI
  virtual bool store (void);

  void register_to_ini (            iSK_INI* file,
                         const std::wstring& section,
                         const std::wstring& key      )
  {
    ini         = file;
    ini_section = section;
    ini_key     = key;
  }

  bool is_key (const std::wstring& section, const std::wstring& key) const
  {
    return
      ini_key == key && ini_section == section;
  }

  // See Parameter::override_live
  virtual bool restore_live (const void* owner) { UNREFERENCED_PARAMETER (owner); return false; }
  virtual void renew_live   (void)              { }

  // For what a setting is while the game runs, and for the overrides of it
  static inline std::mutex live_lock;
  static bool              is_in_config (const void* addr) noexcept;

  // Returns true if a key exists but has no value
  virtual bool empty (void);

  std::type_index          type_;

protected:
private:
  iSK_INI*                 ini;
  std::wstring             ini_section;
  std::wstring             ini_key;
};

template <typename _T>
class Parameter : public iParameter {
public:
  typedef _T           value_type;

  virtual std::wstring get_value_str (void)                    = 0;
  virtual value_type   get_value     (void)                    = 0;

  virtual void         set_value     (      value_type    val) = 0;
  virtual void         set_value_str (const wchar_t*      str) = 0;
  virtual void         set_value_str (const std::wstring& str) = 0;

  virtual void         store         (      value_type    val) = 0;
  virtual void         store_str     (const wchar_t*      str) = 0;
  virtual void         store_str     (const std::wstring& str) = 0;
  virtual bool         load          (      value_type&   ref) = 0;

  // The setting as it is while the game runs, in the form that it has in the INI file.
  //
  //   One that is loaded straight into config is bound to that by load; one that has another form there
  //     needs a bind of its own, after its first load
  void bind (std::function <value_type (void)> get, // (_T (void) would be the macro)
             std::function <void (const _T&)>  set)
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    get_live_ = std::move (get);
    set_live_ = std::move (set);
    own_bind  = true;
  }

  void bind (_T& ref)
  {
    bind ([&ref](void)          { return ref; },
          [&ref](const _T& val) { ref = val;  });
  }

  bool is_bound (void) const
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    return
      static_cast <bool> (get_live_);
  }

  _T get_live (void) const
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    return
      get_live_ ? get_live_ () : _T { };
  }

  // Changes it like the user does; nobody's override is left after that.  False if it was so already
  bool set_live (const _T& val)
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    if ( (! (get_live_ && set_live_)) ||
         (overrides.empty () && same (get_live_ (), val)) )
      return false;

    overrides.clear ();
    set_live_       (val);

    return true;
  }

  // Another value until owner takes it back.  The INI file keeps what the user has, and once the user
  //   changes it, that is what counts.  Of several overrides, the last one does
  void override_live (const void* owner, const _T& val)
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    if (! (get_live_ && set_live_))
      return;

    if (! is_overridden ())
    {
      overrides.clear ();
      user_value = get_live_ ();
    }

    std::erase_if (overrides, [&](const auto& it) { return it.first == owner; });

    set_live_ (val);

    // (What became of it: some do not keep every value exactly)
    overrides.emplace_back (owner, get_live_ ());
  }

  bool restore_live (const void* owner) override
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    const auto it =
      std::find_if (overrides.begin (), overrides.end (), [&](const auto& ovr) { return ovr.first == owner; });

    if (it == overrides.end ())
      return false;

    const bool in_use =
      std::next (it) == overrides.end () && is_overridden ();

    overrides.erase (it);

    if (in_use)
      set_live_ (overrides.empty () ? user_value : static_cast <_T> (overrides.back ().second));

    return true;
  }

  // The INI file was loaded again, which put back what the user has: the last override is still wanted
  void renew_live (void) override
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    if (overrides.empty () || is_overridden ())
      return;

    user_value = get_live_ ();

    set_live_ (overrides.back ().second);
  }

protected:
  static bool same (const _T& a, const _T& b)
  {
    if constexpr (std::is_same_v <_T, ImVec2>)
      return a.x == b.x && a.y == b.y;
    else
      return a == b;
  }

  // Not if the user has changed it since
  bool is_overridden (void) const
  {
    return
      (! overrides.empty ()) && same (get_live_ (), overrides.back ().second);
  }

  // What goes to the INI file for val
  _T to_store (const _T& val)
  {
    std::scoped_lock <std::mutex> _scope_lock (live_lock);

    if (overrides.empty ())
      return val;

    if (! is_overridden ())
    {
      overrides.clear ();
      return val;
    }

    return
      same (val, overrides.back ().second) ? user_value : val;
  }

  // For load: that is where it is while the game runs, if it is in config
  void loaded_into (_T& ref)
  {
    if ((! own_bind) && is_in_config (&ref))
    {
      bind (ref);

      own_bind = false;
    }
  }

          value_type   value = { };

private:
  std::function <value_type (void)>         get_live_;
  std::function <void (const _T&)>          set_live_;
  bool                                      own_bind   = false; // not by load
  std::vector <std::pair <const void*, _T>> overrides;          // the last one is in use
  _T                                        user_value = { };   // behind them
};

class ParameterInt : public Parameter <int>
{
public:
  ParameterInt (void) noexcept {
    type_ = std::type_index (typeid (int));
  }

  std::wstring get_value_str (void)                     override;
  int          get_value     (void)                     override;

  void         set_value     (      int            val) override;
  void         set_value_str (const wchar_t       *str) override;
  void         set_value_str (const std::wstring&  str) override;

  void         store         (      int            val) override;
  void         store_str     (const wchar_t       *str) override;
  void         store_str     (const std::wstring&  str) override;

  bool         load          (      int&           ref) override;
};

class ParameterInt64 : public Parameter <int64_t>
{
public:
  ParameterInt64 (void) noexcept {
    type_ = std::type_index (typeid (int64_t));
  }

  std::wstring get_value_str (void)                     override;
  int64_t      get_value     (void)                     override;

  void         set_value     (      int64_t        val) override;
  void         set_value_str (const wchar_t       *str) override;
  void         set_value_str (const std::wstring&  str) override;

  void         store         (      int64_t        val) override;
  void         store_str     (const wchar_t       *str) override;
  void         store_str     (const std::wstring&  str) override;

  bool         load          (      int64_t&       ref) override;
};

class ParameterBool : public Parameter <bool>
{
public:
  ParameterBool (void) noexcept {
    type_ = std::type_index (typeid (bool));
  }

  std::wstring get_value_str (void)                    override;
  bool         get_value     (void)                    override;

  void         set_value     (      bool          val) override;
  void         set_value_str (const wchar_t*      str) override;
  void         set_value_str (const std::wstring& str) override;

  void         store         (      bool          val) override;
  void         store_str     (const wchar_t*      str) override;
  void         store_str     (const std::wstring& str) override;

  bool         load          (      bool&         ref) override;

  enum class boolean_term_e {
    TrueFalse   = 0,
    OnOff       = 1,
    YesNo       = 2,
    ZeroNonZero = 3
  };

protected:
  boolean_term_e type = boolean_term_e::TrueFalse;
};

class ParameterFloat : public Parameter <float>
{
public:
  ParameterFloat (void) noexcept {
    type_ = std::type_index (typeid (float));
  }

  std::wstring get_value_str (void)                     override;
  float        get_value     (void)                     override;

  void         set_value     (      float          val) override;
  void         set_value_str (const wchar_t       *str) override;
  void         set_value_str (const std::wstring&  str) override;

  void         store         (      float          val) override;
  void         store_str     (const wchar_t       *str) override;
  void         store_str     (const std::wstring&  str) override;

  bool         load          (      float&         ref) override;
};

class ParameterStringW : public Parameter <std::wstring>
{
public:
  ParameterStringW (void) noexcept {
    type_ = std::type_index (typeid (std::wstring));
  }

  std::wstring get_value_str (void)                     override;
  std::wstring get_value     (void)                     override;

  void         set_value     (       std::wstring  str) override;
  void         set_value     (const wchar_t       *val);
  void         set_value_str (const wchar_t       *str) override;
  void         set_value_str (const std::wstring&  str) override;

  void         store         (      std::wstring   val) override;
  void         store_str     (const wchar_t       *str) override;
  void         store_str     (const std::wstring&  str) override;

  bool         load          (      std::wstring&  ref) override;

         std::wstring& get_value_ref (void);

  bool         is_equal      (const std::wstring& str,
                                    bool          case_sensitive = false) const;
};

class ParameterVec2f : public Parameter <ImVec2>
{
public:
  ParameterVec2f (void) noexcept {
    type_ = std::type_index (typeid (ImVec2));
  }

  std::wstring get_value_str (void)                     override;
  ImVec2       get_value     (void)                     override;

  void         set_value     (      ImVec2         val) override;
  void         set_value_str (const wchar_t       *str) override;
  void         set_value_str (const std::wstring&  str) override;

  void         store         (      ImVec2         val) override;
  void         store_str     (const wchar_t       *str) override;
  void         store_str     (const std::wstring&  str) override;

  bool         load          (      ImVec2&        ref) override;
};

class ParameterFactory {
public:
  template <typename T>
              iParameter* create_parameter (const wchar_t* name)
  {
    UNREFERENCED_PARAMETER (name);

    std::scoped_lock <std::mutex> _scope_lock (lock);

    const std::type_index typ_idx =
          std::type_index (typeid (T));

    if ( typ_idx ==
           std::type_index (typeid (int)) )
    {
      params.emplace_back (
        std::make_unique <ParameterInt> ()
      );
    }

    else if ( typ_idx ==
                std::type_index (typeid (int64_t)) )
    {
      params.emplace_back (
        std::make_unique <ParameterInt64> ()
      );
    }

    else if ( typ_idx ==
                std::type_index (typeid (bool)) )
    {
      params.emplace_back (
        std::make_unique <ParameterBool> ()
      );
    }

    else if ( typ_idx ==
                std::type_index (typeid (float)) )
    {
      params.emplace_back (
        std::make_unique <ParameterFloat> ()
      );
    }

    else if ( typ_idx ==
                std::type_index (typeid (std::wstring)) )
    {
      params.emplace_back (
        std::make_unique <ParameterStringW> ()
      );
    }

    else if ( typ_idx ==
                std::type_index (typeid (ImVec2)) )
    {
      params.emplace_back (
        std::make_unique <ParameterVec2f> ()
      );
    }

    else
      SK_ReleaseAssert (! L"Unknown Parameter Type");

    return params.back ().get ();
  }

  // The parameter for this key of an INI file; nullptr if there is none
  iParameter* find_parameter (const std::wstring& section, const std::wstring& key)
  {
    std::scoped_lock <std::mutex> _scope_lock (lock);

    for (const auto& param : params)
    {
      if (param->is_key (section, key))
        return param.get ();
    }

    return nullptr;
  }

  // Ends all of owner's overrides; returns how many there were
  size_t restore_live (const void* owner)
  {
    std::scoped_lock <std::mutex> _scope_lock (lock);

    return
      std::count_if (params.cbegin (), params.cend (), [&](const auto& param) { return param->restore_live (owner); });
  }

  void renew_live (void)
  {
    std::scoped_lock <std::mutex> _scope_lock (lock);

    for (const auto& param : params)
      param->renew_live ();
  }

  //----------------------------------------------------------------------------
  //template <> iParameter* create_parameter <int>          (const wchar_t* name);
  //template <> iParameter* create_parameter <int64_t>      (const wchar_t* name);
  //template <> iParameter* create_parameter <bool>         (const wchar_t* name);
  //template <> iParameter* create_parameter <float>        (const wchar_t* name);
  //template <> iParameter* create_parameter <std::wstring> (const wchar_t* name);
  //template <> iParameter* create_parameter <ImVec2>       (const wchar_t* name);

protected:
private:
  std::mutex                                 lock;
  std::vector <std::unique_ptr <iParameter>> params;
};
}

extern SK_LazyGlobal <sk::ParameterFactory> g_ParameterFactory;

#endif /* __SK__PARAMETER_H__ */