// Tiling Seam Inspector - Windows integration: settings, the shared JAB GameDev Tools menu,
// file dialogs, safe overwrite and single-instance forwarding.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include "../core/image.h"

namespace tsi {

#define TSI_TOOL_ID    L"TilingSeamInspector"
#define TSI_TOOL_LABEL L"Tiling Seam Inspector"
#define TSI_VERSION    "1.0.0"
#define TSI_WINDOW_CLASS L"JAB.TilingSeamInspector.Window"
#define TSI_RES_JABICO 101   // RCDATA: the shared JAB logo (jab.ico)

std::wstring widen(const std::string &s);
std::string narrow(const std::wstring &s);
std::wstring exe_path();
std::string file_name_of(const std::string &path);

// Per-user settings: HKCU\Software\JAB GameDev Tools\TilingSeamInspector
bool setting_get_dword(const wchar_t *name, DWORD &v);
void setting_set_dword(const wchar_t *name, DWORD v);
std::string setting_get_str(const wchar_t *name, const std::string &def);
void setting_set_str(const wchar_t *name, const std::string &v);

// The shared "JAB GameDev Tools" Explorer menu (see third_party/jabmenu/CONVENTION.md).
bool menu_register();          // adds or refreshes this tool for every supported image type
bool menu_unregister();        // removes it (and the shared parent, if no other JAB tool is left)
bool menu_is_registered();
bool menu_points_here();       // the registered command lines run this very exe

// First-run question: TRUE once the user has answered "add to the menu?" (or the tool was
// registered some other way, e.g. by an installer running --register).
bool first_run_answered();
void set_first_run_answered(bool added);

// File dialogs (UTF-8 paths). filter_ext: extension to pre-select in the save dialog ("png").
bool open_file_dialog(HWND owner, std::string &path);
bool save_file_dialog(HWND owner, const std::string &suggested, std::string &path);

// Writes img over target safely: encodes to a temporary file next to it, optionally moves the
// original to "<target>.bak", then moves the new file into place.
bool overwrite_file(const std::string &target, const Image &img, bool backup, std::string &error, std::string *backup_path);

// Single instance: returns true if an already running instance accepted the files.
bool forward_to_running_instance(const std::wstring &payload);

int message_box(HWND owner, const std::string &text, UINT flags);

} // namespace tsi
