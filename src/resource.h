// Resource ids shared by the .rc file and the code that loads embedded data.
#pragma once

#define IDI_APPICON            1

// The WebView2 loader DLL is embedded rather than shipped beside the exe: the
// release is one file, and a second DLL in the folder breaks that.
#define IDR_WEBVIEW2_LOADER    101

#define IDR_UI_HTML            201
#define IDR_UI_CSS             202
#define IDR_UI_JS              203
