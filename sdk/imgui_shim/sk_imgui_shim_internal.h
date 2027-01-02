// Shared by sk_imgui_shim.cpp and the generated sk_imgui_shim_gen.cpp
#pragma once

#include <SpecialK/plugin_api.h>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <stdarg.h>
#include <type_traits>

struct SK_ImGuiShimEntry {
  const char* key;
  uint64_t    hash;
};

extern const SK_ImGuiShimEntry sk_imgui_shim_entries [];
extern void*                   sk_imgui_shim_fns     [];
extern const size_t            sk_imgui_shim_count;

// Ends a va_list on every path out of a variadic forwarder
struct sk_imgui_va_end_s {
  va_list& args;
  ~sk_imgui_va_end_s (void) { va_end (args); }
};
