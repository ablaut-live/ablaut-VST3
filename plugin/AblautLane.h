#pragma once

#include "AblautClient.h"
#include "BridgeLoader.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

// One language: an optional send to a speaker channel and an optional receive
// from a listener channel, each its own LiveKit room. The plugin runs one lane
// in the "1 language" layout and two (left and right) in "2 languages".
//
// Threads: the audio thread calls writeSend / readReturn; the lane's own
// thread fetches tokens, connects and feeds LiveKit in 10 ms frames; the
// bridge's receive thread delivers incoming audio.
class AblautLane : private juce::Thread {
public:
  struct Settings {
    juce::String sendLink;         // https://host/speak/<event>/<channel>
    juce::String speakerPassword;  // optional
    juce::String returnLink;       // https://host/listen/<event>/<channel>
    juce::String listenerPassword; // optional
  };

  struct Status {
    juce::String send = "Not connected";
    juce::String ret = "Not connected";
    int sendState = ABLAUT_STATE_DISCONNECTED;
    int returnState = ABLAUT_STATE_DISCONNECTED;
  };

  explicit AblautLane(int index);
  ~AblautLane() override;

  // Called from prepareToPlay.
  void prepare(double sampleRate);

  Settings getSettings() const;
  void setSettings(const Settings& s);

  // What this lane should do, from the plugin's Mode and Layout.
  void setRoles(bool send, bool receive);
  bool wantsSend() const { return roleSend.load(); }
  bool wantsReceive() const { return roleReceive.load() && returnConfigured.load(); }

  void connect();    // start, or re-apply settings when already connected
  void disconnect();
  void reconnect();  // only if connected

  Status getStatus() const;

  std::atomic<float> sendLevel{0.0f}, returnLevel{0.0f};
  std::atomic<int> returnBufferedMs{0}, returnUnderruns{0};

  // --- Audio thread ---------------------------------------------------------

  template <typename SampleFn> void writeSend(int n, SampleFn sample) {
    float peak = 0.0f;
    for (int i = 0; i < n; ++i)
      peak = juce::jmax(peak, std::abs(sample(i)));
    sendLevel = peak;
    if (!sendLive.load())
      return;
    const auto scope = sendFifo.write(juce::jmin(n, sendFifo.getFreeSpace()));
    int k = 0;
    for (int i = 0; i < scope.blockSize1; ++i, ++k)
      sendBuffer[(size_t)(scope.startIndex1 + i)] = sample(k);
    for (int i = 0; i < scope.blockSize2; ++i, ++k)
      sendBuffer[(size_t)(scope.startIndex2 + i)] = sample(k);
  }

  // Calls add(index, left, right) for up to n received samples. Returns false
  // while the lane has nothing to play (not live, or rebuilding its buffer).
  template <typename AddFn> bool readReturn(int n, float gain, float bufferMs, AddFn add) {
    int fill = returnFifo.getNumReady();
    returnBufferedMs = (int)(fill * 1000.0 / hostRate);
    if (!returnLive.load()) {
      returnFifo.read(fill);
      returnPriming = true;
      returnLevel = 0.0f;
      return false;
    }
    const int target = juce::jmax(n, (int)(bufferMs * hostRate / 1000.0));
    if (returnPriming.load()) {
      if (fill < target) {
        returnLevel = 0.0f;
        return false;
      }
      returnPriming = false;
    }
    // Clock drift between sender and vMix slowly grows the queue: past twice
    // the target, skip back down to it.
    if (fill > 2 * target + n) {
      returnFifo.read(fill - target);
      fill = target;
    }
    const int toRead = juce::jmin(n, fill);
    float peak = 0.0f;
    const auto scope = returnFifo.read(toRead);
    auto run = [&](int start, int size, int dst) {
      for (int i = 0; i < size; ++i) {
        const float l = returnL[(size_t)(start + i)] * gain;
        const float r = returnR[(size_t)(start + i)] * gain;
        peak = juce::jmax(peak, std::abs(l), std::abs(r));
        add(dst + i, l, r);
      }
    };
    run(scope.startIndex1, scope.blockSize1, 0);
    run(scope.startIndex2, scope.blockSize2, scope.blockSize1);
    returnLevel = peak;
    if (toRead < n) { // ran dry: rebuild the cushion before playing again
      returnPriming = true;
      returnUnderruns.fetch_add(1);
    }
    return true;
  }

  // --- Video (the companion's capture threads) ------------------------------

  // One I420 frame for the send link (see ablaut_send_video_frame). Dropped
  // while the send link is not live.
  void sendVideo(const uint8_t* i420, int width, int height, int64_t timestampUs) {
    if (auto* b = bridge.load(); b != nullptr && sendLive.load())
      BridgeLoader::get().sendVideoFrame(b, i420, width, height, timestampUs);
  }
  void stopVideo() {
    if (auto* b = bridge.load(); b != nullptr)
      BridgeLoader::get().sendVideoStop(b);
  }

  void dropReturn() {
    returnFifo.read(returnFifo.getNumReady());
    returnPriming = true;
    returnLevel = 0.0f;
    returnBufferedMs = 0;
  }

private:
  void run() override;
  void connectLinks();
  void disconnectLinks();
  void pumpSendFifo();
  void setStatus(int link, int state, const juce::String& text);

  static void onBridgeState(void* user, int link, int state, const char* msg);
  static void onBridgeAudio(void* user, const int16_t* samples, int rate, int channels, int frames);
  void handleReturnAudio(const int16_t* samples, int rate, int channels, int frames);

  const int index;
  juce::String identity;

  mutable std::mutex settingsMutex;
  Settings settings;
  std::atomic<bool> roleSend{true}, roleReceive{true}, returnConfigured{false};

  mutable std::mutex statusMutex;
  Status status;

  std::atomic<AblautBridge*> bridge{nullptr}; // created on the lane thread, read by video threads
  ablaut::Client client;
  std::atomic<bool> wantConnected{false}, reconnectNeeded{false}, reconnectNow{false};
  std::atomic<bool> sendLive{false}, returnLive{false};
  juce::WaitableEvent wake;

  std::atomic<double> hostRate{48000.0};
  std::atomic<int> sendRate{48000};

  // Held by prepare() (reallocates) and by the lane and bridge threads while
  // they touch the FIFOs. The audio thread never takes it.
  std::mutex bufferMutex;

  juce::AbstractFifo sendFifo{1};
  std::vector<float> sendBuffer, sendScratch;
  std::vector<int16_t> sendPcm;

  juce::AbstractFifo returnFifo{1};
  std::vector<float> returnL, returnR;
  std::atomic<bool> returnPriming{true};
  double rxPhase = 0.0;
  float rxLastL = 0.0f, rxLastR = 0.0f;
  std::vector<float> rxOutL, rxOutR;
};
