// The sample's settings, kept in hello_plugin.ini next to the DLL
#pragma once
#include <Windows.h>

void hello_ini_load            (const wchar_t* folder);
void hello_ini_save            (void);
bool hello_ini_show_window     (void);
void hello_ini_set_show_window (bool show);
