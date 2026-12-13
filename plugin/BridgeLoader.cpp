#include "BridgeLoader.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

static juce::File thisModuleFolder() {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&thisModuleFolder), &self);
  wchar_t path[MAX_PATH * 4] = {};
  GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
  return juce::File(juce::String(path)).getParentDirectory();
}
#endif

BridgeLoader& BridgeLoader::get() {
  static BridgeLoader instance;
  return instance;
}

BridgeLoader::BridgeLoader() {
#ifdef _WIN32
  const auto dll = thisModuleFolder().getChildFile("ablaut_bridge.dll");
  if (!dll.existsAsFile()) {
    loadError = "ablaut_bridge.dll is missing next to the plugin (" + dll.getFullPathName() + ")";
    return;
  }
  // LOAD_WITH_ALTERED_SEARCH_PATH: the bridge's own dependencies
  // (livekit.dll, livekit_ffi.dll) are searched for in the bridge's folder.
  HMODULE h = LoadLibraryExW(dll.getFullPathName().toWideCharPointer(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!h) {
    loadError = "Could not load ablaut_bridge.dll (Windows error " + juce::String((int)GetLastError()) + ")";
    return;
  }
  module = h;

  auto abi = reinterpret_cast<decltype(&ablaut_abi_version)>(GetProcAddress(h, "ablaut_abi_version"));
  if (!abi || abi() != ABLAUT_BRIDGE_ABI_VERSION) {
    loadError = "ablaut_bridge.dll does not match this plugin version";
    return;
  }

#define LOAD(field, name)                                                                                              \
  field = reinterpret_cast<decltype(field)>(GetProcAddress(h, name));                                                  \
  if (!field) {                                                                                                        \
    loadError = juce::String("ablaut_bridge.dll lacks ") + name;                                                       \
    return;                                                                                                            \
  }
  LOAD(create, "ablaut_create")
  LOAD(destroy, "ablaut_destroy")
  LOAD(connectSend, "ablaut_connect_send")
  LOAD(connectReturn, "ablaut_connect_return")
  LOAD(disconnect, "ablaut_disconnect")
  LOAD(sendFrame, "ablaut_send_frame")
  LOAD(sendVideoFrame, "ablaut_send_video_frame")
  LOAD(sendVideoStop, "ablaut_send_video_stop")
#undef LOAD
  loaded = true;
  // The module is deliberately never freed: LiveKit keeps threads alive for
  // the life of the process, and unloading under them would crash the host.
#else
  loadError = "Only Windows is supported";
#endif
}
