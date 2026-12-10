#include "PluginEditor.h"

namespace {
const juce::Colour kBg(0xff14161a), kPanel(0xff1e2127), kText(0xffe8e8ea), kMuted(0xff9aa0a8);
const juce::Colour kSend(0xff2fb36b), kReturn(0xff3d8bfd), kWarn(0xffe0a030), kBad(0xffe05050);

constexpr int kLabelW = 110;
constexpr int kPasswordW = 130;
constexpr int kRowH = 26;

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

void dim(juce::Component& c, bool on) {
  c.setEnabled(on);
  c.setAlpha(on ? 1.0f : 0.35f);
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
  auto styleLabel = [this](juce::Label& l) {
    l.setColour(juce::Label::textColourId, kMuted);
    l.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  };
  auto styleEditor = [this](juce::TextEditor& t, const juce::String& hint, bool secret) {
    t.setColour(juce::TextEditor::backgroundColourId, kPanel);
    t.setColour(juce::TextEditor::textColourId, kText);
    t.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    t.setTextToShowWhenEmpty(hint, kMuted);
    if (secret)
      t.setPasswordCharacter((juce::juce_wchar)0x2022);
    t.onReturnKey = [this] { applySettings(); };
    t.onFocusLost = [this] { applySettings(); };
    addAndMakeVisible(t);
  };

  for (auto* l : {&modeLabel, &layoutLabel, &sendSourceLabel, &returnToLabel, &returnGainLabel, &inputGainLabel,
                  &bufferLabel})
    styleLabel(*l);

  for (int i = 0; i < 2; ++i) {
    auto& ui = lanes[(size_t)i];
    ui.title.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    ui.title.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(ui.title);
    styleLabel(ui.sendLabel);
    styleLabel(ui.returnLabel);
    styleEditor(ui.sendLink, "https://your-ablaut/speak/<event>/<channel>", false);
    styleEditor(ui.sendPassword, "password (if any)", true);
    styleEditor(ui.returnLink, "https://your-ablaut/listen/<event>/<channel>", false);
    styleEditor(ui.returnPassword, "password (if any)", true);
    for (auto* l : {&ui.sendStatus, &ui.returnStatus, &ui.bufferInfo}) {
      l->setFont(juce::FontOptions(12.0f));
      addAndMakeVisible(l);
    }
    ui.bufferInfo.setColour(juce::Label::textColourId, kMuted);
    addAndMakeVisible(ui.sendMeter);
    addAndMakeVisible(ui.returnMeter);

    const auto s = proc.lane(i).getSettings();
    ui.sendLink.setText(s.sendLink, false);
    ui.sendPassword.setText(s.speakerPassword, false);
    ui.returnLink.setText(s.returnLink, false);
    ui.returnPassword.setText(s.listenerPassword, false);
  }

  autoConnect.setColour(juce::ToggleButton::textColourId, kText);
  autoConnect.setToggleState(proc.autoConnect(), juce::dontSendNotification);
  autoConnect.onClick = [this] { proc.setAutoConnect(autoConnect.getToggleState()); };
  addAndMakeVisible(autoConnect);

  connectButton.onClick = [this] {
    if (proc.wantsConnection()) {
      proc.disconnect();
    } else {
      applySettings();
      proc.connect();
    }
  };
  addAndMakeVisible(connectButton);

  modeBox.addItemList({"Send", "Receive", "Send + Receive"}, 1);
  layoutBox.addItemList({"1 language", "2 languages (L / R)"}, 1);
  sendSourceBox.addItemList({"L+R mix", "Left", "Right"}, 1);
  returnToBox.addItemList({"Both", "Left", "Right"}, 1);
  for (auto* c : {&modeBox, &layoutBox, &sendSourceBox, &returnToBox})
    addAndMakeVisible(c);

  for (auto* sl : {&returnGain, &inputGain, &bufferMs}) {
    sl->setSliderStyle(juce::Slider::LinearHorizontal);
    sl->setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
    sl->setColour(juce::Slider::trackColourId, kReturn);
    addAndMakeVisible(sl);
  }

  modeAtt = std::make_unique<ComboAttachment>(proc.params, "mode", modeBox);
  layoutAtt = std::make_unique<ComboAttachment>(proc.params, "layout", layoutBox);
  sendSourceAtt = std::make_unique<ComboAttachment>(proc.params, "sendSource", sendSourceBox);
  returnToAtt = std::make_unique<ComboAttachment>(proc.params, "returnTo", returnToBox);
  returnGainAtt = std::make_unique<SliderAttachment>(proc.params, "returnGain", returnGain);
  inputGainAtt = std::make_unique<SliderAttachment>(proc.params, "inputGain", inputGain);
  bufferAtt = std::make_unique<SliderAttachment>(proc.params, "bufferMs", bufferMs);

  setSize(640, 300);
  updateLayout();
  startTimerHz(30);
}

AblautEditor::~AblautEditor() { applySettings(); }

void AblautEditor::applySettings() {
  for (int i = 0; i < 2; ++i) {
    auto& ui = lanes[(size_t)i];
    AblautLane::Settings s;
    s.sendLink = ui.sendLink.getText().trim();
    s.speakerPassword = ui.sendPassword.getText();
    s.returnLink = ui.returnLink.getText().trim();
    s.listenerPassword = ui.returnPassword.getText();
    proc.lane(i).setSettings(s);
  }
  proc.setAutoConnect(autoConnect.getToggleState());
}

void AblautEditor::updateLayout() {
  const int m = proc.getMode(), lay = proc.getLayout();
  if (m == shownMode && lay == shownLayout)
    return;
  shownMode = m;
  shownLayout = lay;

  const bool two = lay == AblautProcessor::kLayoutTwo;
  const bool send = m != AblautProcessor::kModeReceive;
  const bool recv = m != AblautProcessor::kModeSend;

  lanes[0].title.setText(two ? "LEFT CHANNEL" : "LANGUAGE", juce::dontSendNotification);
  lanes[1].title.setText("RIGHT CHANNEL", juce::dontSendNotification);
  for (int i = 0; i < 2; ++i) {
    auto& ui = lanes[(size_t)i];
    const bool visible = i == 0 || two;
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &ui.title, &ui.sendLabel, &ui.returnLabel, &ui.sendLink, &ui.sendPassword, &ui.returnLink,
             &ui.returnPassword, &ui.sendMeter, &ui.returnMeter, &ui.sendStatus, &ui.returnStatus, &ui.bufferInfo})
      c->setVisible(visible);
    for (juce::Component* c :
         std::initializer_list<juce::Component*>{&ui.sendLabel, &ui.sendLink, &ui.sendPassword, &ui.sendMeter,
                                                 &ui.sendStatus})
      dim(*c, send);
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &ui.returnLabel, &ui.returnLink, &ui.returnPassword, &ui.returnMeter, &ui.returnStatus, &ui.bufferInfo})
      dim(*c, recv);
  }
  for (juce::Component* c :
       std::initializer_list<juce::Component*>{&sendSourceLabel, &sendSourceBox, &returnToLabel, &returnToBox})
    c->setVisible(!two);
  dim(sendSourceLabel, send);
  dim(sendSourceBox, send);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&returnToLabel, &returnToBox, &returnGainLabel,
                                                                    &returnGain, &inputGainLabel, &inputGain,
                                                                    &bufferLabel, &bufferMs})
    dim(*c, recv);

  const int laneH = 20 + 4 * (kRowH + 4) + 8;
  setSize(640, 16 + 32 + 30 + laneH * (two ? 2 : 1) + (two ? 0 : kRowH + 6) + 3 * (kRowH + 5) + 16);
  resized();
}

void AblautEditor::timerCallback() {
  updateLayout();
  for (int i = 0; i < proc.numActiveLanes(); ++i) {
    auto& ui = lanes[(size_t)i];
    auto& ln = proc.lane(i);
    const auto st = ln.getStatus();
    ui.sendStatus.setText(st.send, juce::dontSendNotification);
    ui.sendStatus.setColour(juce::Label::textColourId, stateColour(st.sendState));
    ui.returnStatus.setText(st.ret, juce::dontSendNotification);
    ui.returnStatus.setColour(juce::Label::textColourId, stateColour(st.returnState));
    ui.bufferInfo.setText(juce::String(ln.returnBufferedMs.load()) + " ms, " + juce::String(ln.returnUnderruns.load()) +
                              " dropouts",
                          juce::dontSendNotification);
    ui.sendMeter.setLevel(ln.sendLevel.load());
    ui.returnMeter.setLevel(ln.returnLevel.load());
  }
  connectButton.setButtonText(proc.wantsConnection() ? "Disconnect" : "Connect");
}

void AblautEditor::paint(juce::Graphics& g) {
  g.fillAll(kBg);
  g.setColour(kText);
  g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
  g.drawText("ablaut", 16, 14, 80, 28, juce::Justification::centredLeft);

  // Thin rule above each lane block.
  g.setColour(kPanel);
  for (int i = 0; i < proc.numActiveLanes(); ++i)
    g.fillRect(lanes[(size_t)i].title.getBounds().withHeight(1).translated(0, -4));
}

void AblautEditor::resized() {
  auto r = getLocalBounds().reduced(16);

  auto top = r.removeFromTop(32);
  top.removeFromLeft(84);
  connectButton.setBounds(top.removeFromRight(110).reduced(0, 2));
  modeLabel.setBounds(top.removeFromLeft(42));
  modeBox.setBounds(top.removeFromLeft(140).reduced(0, 3));
  top.removeFromLeft(10);
  layoutLabel.setBounds(top.removeFromLeft(70));
  layoutBox.setBounds(top.removeFromLeft(150).reduced(0, 3));
  autoConnect.setBounds(r.removeFromTop(26).withTrimmedLeft(84));
  r.removeFromTop(8);

  const int lanesShown = proc.numActiveLanes();
  for (int i = 0; i < lanesShown; ++i) {
    auto& ui = lanes[(size_t)i];
    ui.title.setBounds(r.removeFromTop(20));
    r.removeFromTop(2);
    auto linkRow = [&r](juce::Label& label, juce::TextEditor& link, juce::TextEditor& pw) {
      auto line = r.removeFromTop(kRowH);
      label.setBounds(line.removeFromLeft(kLabelW));
      pw.setBounds(line.removeFromRight(kPasswordW));
      line.removeFromRight(6);
      link.setBounds(line);
      r.removeFromTop(4);
    };
    auto statusRow = [&r](Meter& meter, juce::Label& status, juce::Label* extra) {
      auto line = r.removeFromTop(kRowH);
      line.removeFromLeft(kLabelW);
      meter.setBounds(line.removeFromLeft(120).reduced(0, 8));
      line.removeFromLeft(8);
      if (extra != nullptr)
        extra->setBounds(line.removeFromRight(kPasswordW));
      status.setBounds(line);
      r.removeFromTop(4);
    };
    linkRow(ui.sendLabel, ui.sendLink, ui.sendPassword);
    statusRow(ui.sendMeter, ui.sendStatus, nullptr);
    linkRow(ui.returnLabel, ui.returnLink, ui.returnPassword);
    statusRow(ui.returnMeter, ui.returnStatus, &ui.bufferInfo);
    r.removeFromTop(8);
  }

  auto row = [&r](juce::Component& label, juce::Component& c) {
    auto line = r.removeFromTop(kRowH);
    label.setBounds(line.removeFromLeft(kLabelW));
    c.setBounds(line);
    r.removeFromTop(5);
  };
  if (lanesShown == 1) {
    auto line = r.removeFromTop(kRowH);
    sendSourceLabel.setBounds(line.removeFromLeft(kLabelW));
    sendSourceBox.setBounds(line.removeFromLeft(130));
    line.removeFromLeft(20);
    returnToLabel.setBounds(line.removeFromLeft(80));
    returnToBox.setBounds(line.removeFromLeft(130));
    r.removeFromTop(6);
  }
  row(returnGainLabel, returnGain);
  row(inputGainLabel, inputGain);
  row(bufferLabel, bufferMs);
}
