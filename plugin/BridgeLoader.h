#pragma once

#include "../bridge/ablaut_bridge.h"

#include <juce_core/juce_core.h>

// Loads ablaut_bridge.dll from the folder this plugin binary lives in, so its
// LiveKit DLLs resolve from the same folder whatever the host's own folder is.
class BridgeLoader {
public:
  static BridgeLoader& get();

  bool isLoaded() const { return loaded; }
  const juce::String& error() const { return loadError; }

  decltype(&ablaut_create) create = nullptr;
  decltype(&ablaut_destroy) destroy = nullptr;
  decltype(&ablaut_connect_send) connectSend = nullptr;
  decltype(&ablaut_connect_return) connectReturn = nullptr;
  decltype(&ablaut_disconnect) disconnect = nullptr;
  decltype(&ablaut_send_frame) sendFrame = nullptr;
  decltype(&ablaut_send_video_frame) sendVideoFrame = nullptr;
  decltype(&ablaut_send_video_stop) sendVideoStop = nullptr;

private:
  BridgeLoader();
  bool loaded = false;
  juce::String loadError;
  void* module = nullptr;
};
