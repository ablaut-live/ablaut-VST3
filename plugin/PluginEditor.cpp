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
  for (auto* l : {&modeLabel, &sendLabel, &passwordLabel, &sendSourceLabel, &returnLabel, &listenerPasswordLabel,
                  &returnToLabel, &returnGainLabel, &inputGainLabel, &bufferLabel}) {
    l->setColour(juce::Label::textColourId, kMuted);
    l->setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  }
  for (auto* l : {&sendHeader, &returnHeader}) {
    l->setColour(juce::Label::textColourId, l == &sendHeader ? kSend : kReturn);
    l->setFont(juce::FontOptions(12.0f, juce::Font::bold));
    addAndMakeVisible(l);
  }
  for (auto* l : {&sendStatus, &returnStatus, &bufferInfo}) {
    l->setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  }
  bufferInfo.setColour(juce::Label::textColourId, kMuted);

  const auto s = proc.getSettings();
  for (auto* t : {&sendLink, &password, &returnLink, &listenerPassword}) {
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
  listenerPassword.setTextToShowWhenEmpty("only if the channel has one", kMuted);
  password.setPasswordCharacter((juce::juce_wchar)0x2022);
  listenerPassword.setPasswordCharacter((juce::juce_wchar)0x2022);
  sendLink.setText(s.sendLink, false);
  password.setText(s.speakerPassword, false);
  returnLink.setText(s.returnLink, false);
  listenerPassword.setText(s.listenerPassword, false);

  autoConnect.setColour(juce::ToggleButton::textColourId, kText);
  autoConnect.setToggleState(s.autoConnect, juce::dontSendNotification);
  autoConnect.onClick = [this] { applySettings(); };
  addAndMakeVisible(autoConnect);

  connectButton.onClick = [this] {
    if (proc.wantsConnection()) {
      proc.requestDisconnect();
    } else {
      applySettings();
      proc.requestConnect();
    }
  };
  addAndMakeVisible(connectButton);

  modeBox.addItemList({"Send", "Receive", "Send + Receive"}, 1);
  sendSourceBox.addItemList({"L+R mix", "Left", "Right"}, 1);
  returnToBox.addItemList({"Both", "Left", "Right"}, 1);
  for (auto* c : {&modeBox, &sendSourceBox, &returnToBox})
    addAndMakeVisible(c);

  for (auto* sl : {&returnGain, &inputGain, &bufferMs}) {
    sl->setSliderStyle(juce::Slider::LinearHorizontal);
    sl->setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
    sl->setColour(juce::Slider::trackColourId, kReturn);
    addAndMakeVisible(sl);
  }
  addAndMakeVisible(sendMeter);
  addAndMakeVisible(returnMeter);

  modeAtt = std::make_unique<ComboAttachment>(proc.params, "mode", modeBox);
  sendSourceAtt = std::make_unique<ComboAttachment>(proc.params, "sendSource", sendSourceBox);
  returnToAtt = std::make_unique<ComboAttachment>(proc.params, "returnTo", returnToBox);
  returnGainAtt = std::make_unique<SliderAttachment>(proc.params, "returnGain", returnGain);
  inputGainAtt = std::make_unique<SliderAttachment>(proc.params, "inputGain", inputGain);
  bufferAtt = std::make_unique<SliderAttachment>(proc.params, "bufferMs", bufferMs);

  setSize(540, 500);
  updateVisibility();
  startTimerHz(30);
}

AblautEditor::~AblautEditor() { applySettings(); }

void AblautEditor::applySettings() {
  AblautProcessor::Settings s;
  s.sendLink = sendLink.getText().trim();
  s.speakerPassword = password.getText();
  s.returnLink = returnLink.getText().trim();
  s.listenerPassword = listenerPassword.getText();
  s.autoConnect = autoConnect.getToggleState();
  proc.setSettings(s);
}

void AblautEditor::updateVisibility() {
  const int m = proc.getMode();
  if (m == shownMode)
    return;
  shownMode = m;
  const bool send = m != AblautProcessor::kModeReceive;
  const bool recv = m != AblautProcessor::kModeSend;
  for (juce::Component* c : std::initializer_list<juce::Component*>{&sendHeader, &sendLabel, &passwordLabel,
                                                                     &sendSourceLabel, &sendLink, &password,
                                                                     &sendSourceBox, &sendMeter, &sendStatus})
    c->setEnabled(send), c->setAlpha(send ? 1.0f : 0.35f);
  for (juce::Component* c : std::initializer_list<juce::Component*>{
           &returnHeader, &returnLabel, &listenerPasswordLabel, &returnToLabel, &returnLink, &listenerPassword,
           &returnToBox, &returnMeter, &returnStatus, &bufferInfo, &returnGain, &inputGain, &bufferMs,
           &returnGainLabel, &inputGainLabel, &bufferLabel})
    c->setEnabled(recv), c->setAlpha(recv ? 1.0f : 0.35f);
}

void AblautEditor::timerCallback() {
  updateVisibility();
  const auto st = proc.getStatus();
  sendStatus.setText(st.send, juce::dontSendNotification);
  sendStatus.setColour(juce::Label::textColourId, stateColour(st.sendState));
  returnStatus.setText(st.ret, juce::dontSendNotification);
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
}

void AblautEditor::resized() {
  auto r = getLocalBounds().reduced(16);
  auto header = r.removeFromTop(32);
  header.removeFromLeft(90);
  connectButton.setBounds(header.removeFromRight(110).reduced(0, 2));
  header.removeFromRight(12);
  modeLabel.setBounds(header.removeFromLeft(44));
  modeBox.setBounds(header.removeFromLeft(160).reduced(0, 3));
  autoConnect.setBounds(r.removeFromTop(24).withTrimmedLeft(90));
  r.removeFromTop(6);

  auto row = [&r](juce::Component& label, juce::Component& c) {
    auto line = r.removeFromTop(26);
    label.setBounds(line.removeFromLeft(140));
    c.setBounds(line);
    r.removeFromTop(5);
  };
  auto statusRow = [&r](Meter& meter, juce::Label& status) {
    auto line = r.removeFromTop(22);
    line.removeFromLeft(140);
    meter.setBounds(line.removeFromLeft(140).reduced(0, 5));
    line.removeFromLeft(10);
    status.setBounds(line);
    r.removeFromTop(4);
  };

  sendHeader.setBounds(r.removeFromTop(20));
  row(sendLabel, sendLink);
  row(passwordLabel, password);
  {
    auto line = r.removeFromTop(26);
    sendSourceLabel.setBounds(line.removeFromLeft(140));
    sendSourceBox.setBounds(line.removeFromLeft(140));
    r.removeFromTop(5);
  }
  statusRow(sendMeter, sendStatus);
  r.removeFromTop(10);

  returnHeader.setBounds(r.removeFromTop(20));
  row(returnLabel, returnLink);
  row(listenerPasswordLabel, listenerPassword);
  {
    auto line = r.removeFromTop(26);
    returnToLabel.setBounds(line.removeFromLeft(140));
    returnToBox.setBounds(line.removeFromLeft(140));
    line.removeFromLeft(10);
    bufferInfo.setBounds(line);
    r.removeFromTop(5);
  }
  statusRow(returnMeter, returnStatus);
  row(returnGainLabel, returnGain);
  row(inputGainLabel, inputGain);
  row(bufferLabel, bufferMs);
}
