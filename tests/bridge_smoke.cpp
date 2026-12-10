// Loads ablaut_bridge.dll the way the plugin does (full path, altered search
// path), initialises LiveKit, tries a connection that must fail cleanly, and
// tears everything down. Usage: bridge_smoke <folder-with-ablaut_bridge.dll> [livekit-url token]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../bridge/ablaut_bridge.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <chrono>
#include <thread>
#include <vector>

static void onState(void*, int link, int state, const char* msg) {
  std::printf("  [%s] state=%d %s\n", link == ABLAUT_LINK_SEND ? "send" : "return", state, msg ? msg : "");
}
static int g_frames = 0;
static long long g_samples = 0, g_crossings = 0;
static double g_energy = 0;
static int g_lastSign = 0, g_rate = 0;
static void onAudio(void*, const int16_t* s, int rate, int ch, int n) {
  if (g_frames++ % 100 == 0)
    std::printf("  [return] audio %d Hz x%d, %d samples\n", rate, ch, n);
  g_rate = rate;
  for (int i = 0; i < n; ++i) {
    const int v = s[i * ch];
    g_energy += (double)v * v;
    const int sign = v > 200 ? 1 : (v < -200 ? -1 : 0);
    if (sign != 0 && g_lastSign != 0 && sign != g_lastSign)
      ++g_crossings;
    if (sign != 0)
      g_lastSign = sign;
  }
  g_samples += n;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: bridge_smoke <bundle-folder> [url token]\n");
    return 2;
  }
  std::string path = std::string(argv[1]) + "\\ablaut_bridge.dll";
  HMODULE h = LoadLibraryExA(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!h) {
    std::printf("FAIL: LoadLibraryEx %s error %lu\n", path.c_str(), GetLastError());
    return 1;
  }
#define F(name) auto name = reinterpret_cast<decltype(&::name)>(GetProcAddress(h, #name))
  F(ablaut_abi_version);
  F(ablaut_create);
  F(ablaut_destroy);
  F(ablaut_connect_send);
  F(ablaut_connect_return);
  F(ablaut_send_frame);
  if (!ablaut_abi_version || !ablaut_create || !ablaut_destroy || !ablaut_connect_send || !ablaut_connect_return ||
      !ablaut_send_frame) {
    std::printf("FAIL: missing exports\n");
    return 1;
  }
  std::printf("loaded bridge, abi %d\n", ablaut_abi_version());

  AblautBridge* b = ablaut_create(onState, onAudio, nullptr);
  std::printf("created bridge (LiveKit initialised)\n");

  if (argc >= 4) {
    // Real server: publish a 440 Hz tone for 10 s; with a listener token for
    // the same room, also receive it back and check the frequency.
    if (argc >= 6 && !ablaut_connect_return(b, argv[4], argv[5])) {
      std::printf("FAIL: return connect\n");
      return 1;
    }
    if (!ablaut_connect_send(b, argv[2], argv[3], 48000, 1, "smoke")) {
      std::printf("FAIL: send connect\n");
      return 1;
    }
    std::vector<int16_t> frame(480);
    double phase = 0;
    for (int i = 0; i < 1000; ++i) {
      for (auto& s : frame) {
        s = (int16_t)(8000 * std::sin(phase));
        phase += 2 * 3.14159265358979 * 440 / 48000;
      }
      ablaut_send_frame(b, frame.data(), 480);
      std::this_thread::sleep_for(std::chrono::milliseconds(9));
    }
    if (argc >= 6) {
      const double secs = g_rate ? (double)g_samples / g_rate : 0;
      const double hz = secs > 0 ? g_crossings / 2.0 / secs : 0;
      const double rms = g_samples ? std::sqrt(g_energy / g_samples) : 0;
      std::printf("received %.1f s of audio, ~%.0f Hz, rms %.0f\n", secs, hz, rms);
      if (secs < 3 || hz < 400 || hz > 480) {
        std::printf("FAIL: tone did not come back\n");
        ablaut_destroy(b);
        return 1;
      }
    }
  } else {
    std::printf("connecting to a closed port, expecting a clean failure...\n");
    int ok = ablaut_connect_send(b, "ws://127.0.0.1:9", "not-a-token", 48000, 1, "smoke");
    std::printf("connect_send returned %d\n", ok);
    if (ok) {
      std::printf("FAIL: connect should not succeed\n");
      return 1;
    }
  }

  ablaut_destroy(b);
  std::printf("PASS\n");
  return 0;
}
