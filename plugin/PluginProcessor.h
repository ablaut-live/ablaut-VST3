#pragma once

#include "AblautClient.h"
#include "BridgeLoader.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <mutex>

class AblautProcessor : public juce::AudioProcessor,
                        private juce::Thread,
                        private juce::AudioProcessorValueTreeState::Listener {
public:
  AblautProcessor();
  ~AblautProcessor() override;

  // --- AudioProcessor ------------------------------------------------------
  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  void releaseResources() override {}
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return "Ablaut"; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 0.0; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override {}

  void getStateInformation(juce::MemoryBlock& destData) override;
  void setStateInformation(const void* data, int sizeInBytes) override;

  // --- Settings the editor edits -------------------------------------------
  enum Mode { kModeSend = 0, kModeReceive = 1, kModeBoth = 2 };
  int getMode() const { return mode->getIndex(); }

  struct Settings {
    juce::String sendLink;        // https://host/speak/<event>/<channel>
    juce::String speakerPassword; // optional, stored in the vMix preset
    juce::String returnLink;       // https://host/listen/<event>/<channel>
    juce::String listenerPassword; // optional, for password-protected listener channels
    bool autoConnect = false;      // connect as soon as vMix loads the preset
  };
  Settings getSettings() const;
  void setSettings(const Settings& s);

  // Connect / disconnect both links. Runs on a background thread.
  void requestConnect();
  void requestDisconnect();
  bool wantsConnection() const { return wantConnected.load(); }

  struct Status {
    juce::String send = "Not connected";
    juce::String ret = "Not connected";
    int sendState = ABLAUT_STATE_DISCONNECTED;
    int returnState = ABLAUT_STATE_DISCONNECTED;
  };
  Status getStatus() const;

  // Peak levels for the meters (linear, decaying in the editor).
  std::atomic<float> sendLevel{0.0f}, returnLevel{0.0f};
  std::atomic<int> returnBufferedMs{0}, returnUnderruns{0};

  juce::AudioProcessorValueTreeState params;

private:
  static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

  // juce::Thread: connection manager + sender loop.
  void run() override;
  void connectLinks();
  void disconnectLinks();
  void pumpSendFifo();

  static void onBridgeState(void* user, int link, int state, const char* msg);
  static void onBridgeAudio(void* user, const int16_t* samples, int rate, int channels, int frames);
  void handleReturnAudio(const int16_t* samples, int rate, int channels, int frames);

  mutable std::mutex settingsMutex;
  Settings settings;
  juce::String identity;

  mutable std::mutex statusMutex;
  Status status;

  AblautBridge* bridge = nullptr;
  ablaut::Client client;
  std::atomic<bool> wantConnected{false};
  std::atomic<bool> reconnectNeeded{false};
  std::atomic<bool> sendLive{false};
  std::atomic<bool> returnLive{false};
  // No return link set: send-only, the input passes through untouched.
  std::atomic<bool> returnConfigured{false};
  juce::WaitableEvent wake;

  // Host -> network (mono), filled on the audio thread.
  double hostRate = 48000.0;
  std::atomic<int> sendRate{48000};
  juce::AbstractFifo sendFifo{1};
  std::vector<float> sendBuffer;
  std::vector<float> sendScratch;
  std::vector<int16_t> sendPcm;

  // Network -> host (stereo, at host rate), filled on the bridge thread.
  juce::AbstractFifo returnFifo{1};
  std::vector<float> returnL, returnR;
  std::atomic<bool> returnPriming{true};
  // Streaming linear resampler, network rate -> host rate (no-op at 48 kHz).
  double rxPhase = 0.0;
  float rxLastL = 0.0f, rxLastR = 0.0f;
  std::vector<float> rxOutL, rxOutR;

  // Held by prepareToPlay (reallocates) and by the bridge/sender threads
  // while they touch the FIFOs. The audio thread never takes it.
  std::mutex bufferMutex;

  juce::AudioParameterFloat* returnGainDb = nullptr;
  juce::AudioParameterFloat* inputGainDb = nullptr;
  juce::AudioParameterFloat* bufferMs = nullptr;
  juce::AudioParameterChoice* mode = nullptr;
  juce::AudioParameterChoice* sendSource = nullptr;
  juce::AudioParameterChoice* returnTo = nullptr;
  void parameterChanged(const juce::String& id, float value) override;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AblautProcessor)
};
