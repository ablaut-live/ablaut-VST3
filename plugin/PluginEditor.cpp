#include "PluginEditor.h"

namespace {
const juce::Colour kBg(0xff14161a), kPanel(0xff1e2127), kText(0xffe8e8ea), kMuted(0xff9aa0a8);
const juce::Colour kSend(0xff2fb36b), kReturn(0xff3d8bfd), kWarn(0xffe0a030), kBad(0xffe05050);

juce::Colour stateColour(int state) {
  switch (state) {
  case ABLAUT_STATE_CONNECTED:
    return kSend;
  case ABLAUT_STATE_CONNECTING:
  case ABLAUT_STATE_RECONNECTING:
    return kWarn;
  case ABLAUT_STATE_FAILED:
    return kBad;
  default:
    return kMuted;
  }
}
} // namespace

void AblautEditor::Meter::setLevel(float linear) {
  // Fast attack, ~300 ms release at the 30 Hz timer.
  shown = linear > shown ? linear : shown * 0.85f;
  repaint();
}

void AblautEditor::Meter::paint(juce::Graphics& g) {
  auto r = getLocalBounds().toFloat();
  g.setColour(kPanel);
  g.fillRoundedRectangle(r, 3.0f);
  const float db = juce::Decibels::gainToDecibels(shown, -60.0f);
  const float frac = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f);
  g.setColour(db > -3.0f ? kBad : (db > -12.0f ? kWarn : kSend));
  g.fillRoundedRectangle(r.withWidth(r.getWidth() * frac), 3.0f);
}

AblautEditor::AblautEditor(AblautProcessor& p) : juce::AudioProcessorEditor(p), proc(p) {
  for (auto* l : {&sendLabel, &passwordLabel, &returnLabel, &returnGainLabel, &inputGainLabel, &bufferLabel}) {
    l->setColour(juce::Label::textColourId, kMuted);
    l->setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  }
  for (auto* l : {&sendStatus, &returnStatus, &bufferInfo}) {
    l->setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  }
  bufferInfo.setColour(juce::Label::textColourId, kMuted);

  const auto s = proc.getSettings();
  for (auto* t : {&sendLink, &password, &returnLink}) {
    t->setColour(juce::TextEditor::backgroundColourId, kPanel);
    t->setColour(juce::TextEditor::textColourId, kText);
    t->setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    t->onReturnKey = [this] { applySettings(); };
    t->onFocusLost = [this] { applySettings(); };
    addAndMakeVisible(t);
  }
  sendLink.setTextToShowWhenEmpty("https://your-ablaut/speak/<event>/<channel>", kMuted);
  returnLink.setTextToShowWhenEmpty("https://your-ablaut/listen/<event>/<channel>", kMuted);
  password.setTextToShowWhenEmpty("only if the channel has one", kMuted);
  password.setPasswordCharacter((juce::juce_wchar)0x2022);
  sendLink.setText(s.sendLink, false);
  password.setText(s.speakerPassword, false);
  returnLink.setText(s.returnLink, false);

  connectButton.onClick = [this] {
    if (proc.wantsConnection()) {
      proc.requestDisconnect();
    } else {
      applySettings();
      proc.requestConnect();
    }
  };
  addAndMakeVisible(connectButton);

  for (auto* sl : {&returnGain, &inputGain, &bufferMs}) {
    sl->setSliderStyle(juce::Slider::LinearHorizontal);
    sl->setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
    sl->setColour(juce::Slider::trackColourId, kReturn);
    addAndMakeVisible(sl);
  }
  for (auto* b : {&sendToggle, &returnToggle}) {
    b->setColour(juce::ToggleButton::textColourId, kText);
    addAndMakeVisible(b);
  }
  addAndMakeVisible(sendMeter);
  addAndMakeVisible(returnMeter);

  returnGainAtt = std::make_unique<SliderAttachment>(proc.params, "returnGain", returnGain);
  inputGainAtt = std::make_unique<SliderAttachment>(proc.params, "inputGain", inputGain);
  bufferAtt = std::make_unique<SliderAttachment>(proc.params, "bufferMs", bufferMs);
  sendAtt = std::make_unique<ButtonAttachment>(proc.params, "send", sendToggle);
  returnAtt = std::make_unique<ButtonAttachment>(proc.params, "return", returnToggle);

  setSize(520, 400);
  startTimerHz(30);
}

AblautEditor::~AblautEditor() { applySettings(); }

void AblautEditor::applySettings() {
  AblautProcessor::Settings s;
  s.sendLink = sendLink.getText().trim();
  s.speakerPassword = password.getText();
  s.returnLink = returnLink.getText().trim();
  proc.setSettings(s);
}

void AblautEditor::timerCallback() {
  const auto st = proc.getStatus();
  sendStatus.setText("Send: " + st.send, juce::dontSendNotification);
  sendStatus.setColour(juce::Label::textColourId, stateColour(st.sendState));
  returnStatus.setText("Return: " + st.ret, juce::dontSendNotification);
  returnStatus.setColour(juce::Label::textColourId, stateColour(st.returnState));
  bufferInfo.setText("Buffered " + juce::String(proc.returnBufferedMs.load()) + " ms, dropouts " +
                         juce::String(proc.returnUnderruns.load()),
                     juce::dontSendNotification);
  connectButton.setButtonText(proc.wantsConnection() ? "Disconnect" : "Connect");
  sendMeter.setLevel(proc.sendLevel.load());
  returnMeter.setLevel(proc.returnLevel.load());
}

void AblautEditor::paint(juce::Graphics& g) {
  g.fillAll(kBg);
  g.setColour(kText);
  g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
  g.drawText("ablaut", 16, 10, 200, 28, juce::Justification::centredLeft);
  g.setColour(kMuted);
  g.setFont(juce::FontOptions(12.0f));
  g.drawText("vMix send / return", 90, 14, 200, 22, juce::Justification::centredLeft);
}

void AblautEditor::resized() {
  auto r = getLocalBounds().reduced(16);
  auto header = r.removeFromTop(32);
  connectButton.setBounds(header.removeFromRight(110).reduced(0, 2));
  r.removeFromTop(8);

  auto row = [&r](juce::Label& label, juce::Component& c) {
    auto line = r.removeFromTop(26);
    label.setBounds(line.removeFromLeft(150));
    c.setBounds(line);
    r.removeFromTop(6);
  };
  row(sendLabel, sendLink);
  row(passwordLabel, password);
  row(returnLabel, returnLink);
  r.removeFromTop(6);

  auto meterRow = [&r](juce::ToggleButton& toggle, Meter& meter, juce::Label& status) {
    auto line = r.removeFromTop(22);
    toggle.setBounds(line.removeFromLeft(80));
    meter.setBounds(line.removeFromLeft(150).reduced(0, 5));
    line.removeFromLeft(10);
    status.setBounds(line);
    r.removeFromTop(4);
  };
  meterRow(sendToggle, sendMeter, sendStatus);
  meterRow(returnToggle, returnMeter, returnStatus);
  bufferInfo.setBounds(r.removeFromTop(20).withTrimmedLeft(240));
  r.removeFromTop(10);

  row(returnGainLabel, returnGain);
  row(inputGainLabel, inputGain);
  row(bufferLabel, bufferMs);
}
