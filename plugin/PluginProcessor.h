#pragma once

#include "AblautLane.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

class AblautProcessor : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener {
public:
  enum Mode { kModeSend = 0, kModeReceive = 1, kModeBoth = 2 };
  enum Layout { kLayoutOne = 0, kLayoutTwo = 1 }; // 1 language, or 2 languages on L / R

  AblautProcessor();
  ~AblautProcessor() override;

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

  int getMode() const { return mode->getIndex(); }
  int getLayout() const { return layout->getIndex(); }
  int numActiveLanes() const { return getLayout() == kLayoutTwo ? 2 : 1; }

  AblautLane& lane(int i) { return *lanes[(size_t)i]; }

  bool autoConnect() const { return autoConnectFlag.load(); }
  void setAutoConnect(bool on) { autoConnectFlag = on; }

  // The event link the channel lists were loaded from.
  juce::String eventLink() const {
    const juce::SpinLock::ScopedLockType l(eventLock);
    return eventLinkText;
  }
  void setEventLink(const juce::String& link) {
    const juce::SpinLock::ScopedLockType l(eventLock);
    eventLinkText = link;
  }

  void connect();
  void disconnect();
  bool wantsConnection() const { return wantConnected.load(); }

  juce::AudioProcessorValueTreeState params;

private:
  static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
  void parameterChanged(const juce::String& id, float value) override;
  void updateRoles();

  std::array<std::unique_ptr<AblautLane>, 2> lanes;
  std::atomic<bool> wantConnected{false}, autoConnectFlag{false};
  mutable juce::SpinLock eventLock;
  juce::String eventLinkText;

  juce::AudioParameterChoice* mode = nullptr;
  juce::AudioParameterChoice* layout = nullptr;
  juce::AudioParameterChoice* sendSource = nullptr;
  juce::AudioParameterChoice* returnTo = nullptr;
  juce::AudioParameterFloat* returnGainDb = nullptr;
  juce::AudioParameterFloat* inputGainDb = nullptr;
  juce::AudioParameterFloat* bufferMs = nullptr;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AblautProcessor)
};
