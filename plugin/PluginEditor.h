#pragma once

#include "AblautClient.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

class AblautEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
  explicit AblautEditor(AblautProcessor&);
  ~AblautEditor() override;

  void paint(juce::Graphics&) override;
  void resized() override;

  // For the companion app: a section under the header (device pickers), and
  // its own wording for the auto-connect box.
  void setExtraSection(juce::Component* section, int height);
  void setAutoConnectText(const juce::String& text) { autoConnect.setButtonText(text); }

private:
  void timerCallback() override;
  void applySettings();
  void updateLayout();
  void loadChannels();
  void showChannels(const ablaut::ChannelList& list);

  class Meter : public juce::Component {
  public:
    void setLevel(float linear);
    void paint(juce::Graphics&) override;

  private:
    float shown = 0.0f;
  };

  // Fields and status for one language (one lane).
  struct LaneUI {
    juce::Label title;
    juce::Label sendLabel{{}, "Speaker link"}, returnLabel{{}, "Listener link"};
    juce::TextEditor sendLink, sendPassword, returnLink, returnPassword;
    juce::ComboBox sendChannel, returnChannel; // filled from the event's channel list
    Meter sendMeter, returnMeter;
    juce::Label sendStatus, returnStatus, bufferInfo;
  };

  // Opens dropdown menus inside the plugin window. As separate desktop
  // windows they showed up blank in vMix.
  struct AblautLookAndFeel : juce::LookAndFeel_V4 {
    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(juce::ComboBox& box, juce::Label& label) override {
      auto options = juce::LookAndFeel_V4::getOptionsForComboBoxPopupMenu(box, label);
      if (auto* editor = box.findParentComponentOfClass<juce::AudioProcessorEditor>())
        options = options.withParentComponent(editor);
      return options;
    }
  };

  AblautProcessor& proc;
  AblautLookAndFeel lookAndFeel;
  juce::Image logo;
  int shownMode = -1, shownLayout = -1;
  juce::Component* extraSection = nullptr;
  int extraHeight = 0;

  juce::Label modeLabel{{}, "Mode"}, layoutLabel{{}, "Languages"};
  juce::ComboBox modeBox, layoutBox;
  juce::TextButton connectButton{"Connect"};
  juce::ToggleButton autoConnect{"Connect when vMix starts"};

  // Event: paste one link, then pick channels from the lists.
  juce::Label eventLabel{{}, "Event link"}, eventStatus;
  juce::TextEditor eventLink;
  juce::TextButton loadButton{"Load channels"};
  ablaut::EventLink loadedEvent;
  juce::Array<ablaut::EventChannel> channels;

  std::array<LaneUI, 2> lanes;

  // 1-language routing
  juce::Label sendSourceLabel{{}, "Send from"}, returnToLabel{{}, "Receive to"};
  juce::ComboBox sendSourceBox, returnToBox;

  juce::Slider returnGain, inputGain, bufferMs;
  juce::Label returnGainLabel{{}, "Receive level"}, inputGainLabel{{}, "Keep input"}, bufferLabel{{}, "Buffer"};

  using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
  using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
  std::unique_ptr<SliderAttachment> returnGainAtt, inputGainAtt, bufferAtt;
  std::unique_ptr<ComboAttachment> modeAtt, layoutAtt, sendSourceAtt, returnToAtt;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AblautEditor)
};
