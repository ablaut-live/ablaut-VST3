#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

class AblautEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
  explicit AblautEditor(AblautProcessor&);
  ~AblautEditor() override;

  void paint(juce::Graphics&) override;
  void resized() override;

private:
  void timerCallback() override;
  void applySettings();
  void updateVisibility();

  class Meter : public juce::Component {
  public:
    void setLevel(float linear);
    void paint(juce::Graphics&) override;

  private:
    float shown = 0.0f;
  };

  AblautProcessor& proc;
  int shownMode = -1;

  juce::Label modeLabel{{}, "Mode"};
  juce::ComboBox modeBox;
  juce::TextButton connectButton{"Connect"};
  juce::ToggleButton autoConnect{"Connect when vMix starts"};

  // Send section
  juce::Label sendHeader{{}, "SEND"};
  juce::Label sendLabel{{}, "Speaker link"}, passwordLabel{{}, "Speaker password"}, sendSourceLabel{{}, "Send from"};
  juce::TextEditor sendLink, password;
  juce::ComboBox sendSourceBox;
  Meter sendMeter;
  juce::Label sendStatus;

  // Receive section
  juce::Label returnHeader{{}, "RECEIVE"};
  juce::Label returnLabel{{}, "Listener link"}, listenerPasswordLabel{{}, "Listener password"},
      returnToLabel{{}, "Receive to"};
  juce::TextEditor returnLink, listenerPassword;
  juce::ComboBox returnToBox;
  Meter returnMeter;
  juce::Label returnStatus, bufferInfo;
  juce::Slider returnGain, inputGain, bufferMs;
  juce::Label returnGainLabel{{}, "Receive level"}, inputGainLabel{{}, "Keep input"}, bufferLabel{{}, "Buffer"};

  using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
  using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
  std::unique_ptr<SliderAttachment> returnGainAtt, inputGainAtt, bufferAtt;
  std::unique_ptr<ComboAttachment> modeAtt, sendSourceAtt, returnToAtt;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AblautEditor)
};
