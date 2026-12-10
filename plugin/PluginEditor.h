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

  class Meter : public juce::Component {
  public:
    void setLevel(float linear);
    void paint(juce::Graphics&) override;

  private:
    float shown = 0.0f;
  };

  AblautProcessor& proc;

  juce::Label sendLabel{{}, "Speaker link (send)"}, passwordLabel{{}, "Speaker password"},
      returnLabel{{}, "Listener link (return)"};
  juce::TextEditor sendLink, password, returnLink;
  juce::TextButton connectButton{"Connect"};

  juce::Label sendStatus, returnStatus, bufferInfo;
  Meter sendMeter, returnMeter;

  juce::Slider returnGain, inputGain, bufferMs;
  juce::Label returnGainLabel{{}, "Return level"}, inputGainLabel{{}, "Input pass-through"},
      bufferLabel{{}, "Return buffer"};
  juce::ToggleButton sendToggle{"Send"}, returnToggle{"Return"};

  using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
  using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
  std::unique_ptr<SliderAttachment> returnGainAtt, inputGainAtt, bufferAtt;
  std::unique_ptr<ButtonAttachment> sendAtt, returnAtt;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AblautEditor)
};
