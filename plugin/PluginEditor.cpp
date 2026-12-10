#include "PluginEditor.h"

#include <BinaryData.h>

namespace {
// ablaut brand colours, taken from the app icon and the website header.
const juce::Colour kBg(0xff2f5d52);       // header gradient, green end (top left)
const juce::Colour kBgBlue(0xff2e5a73);   // header gradient, blue end (bottom right)
const juce::Colour kPanel(0x380a1f1a);    // fields and meters: dark, see-through
const juce::Colour kRule(0x30ffffff);     // dividers, outlines
const juce::Colour kText(0xffffffff), kMuted(0xffffffff); // all text white for legibility
const juce::Colour kHint(0xa6ffffff);    // placeholder text in empty fields
const juce::Colour kTeal(0xff187a67);    // the "a"
const juce::Colour kSend(0xff63b54b);    // the "u" green: sending, connected
const juce::Colour kReturn(0xff25b3e3);  // the wave blue: receiving
const juce::Colour kDeepBlue(0xff00619d);
const juce::Colour kOk(0xff9be58a);       // connected, readable on the gradient
const juce::Colour kWarn(0xffe0a030), kBad(0xffe05a50);

constexpr int kLabelW = 110;
constexpr int kPasswordW = 130;
constexpr int kRowH = 26;

juce::Colour stateColour(int state) {
  switch (state) {
  case ABLAUT_STATE_CONNECTED:
    return kOk;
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
  using LF = juce::LookAndFeel_V4;
  lookAndFeel.setColourScheme(LF::ColourScheme(kBg, kPanel, kPanel, kRule, kText, kTeal, juce::Colours::white, kTeal,
                                               kText));
  lookAndFeel.setColour(juce::ComboBox::backgroundColourId, kPanel);
  lookAndFeel.setColour(juce::ComboBox::outlineColourId, kRule);
  lookAndFeel.setColour(juce::ComboBox::arrowColourId, kOk);
  lookAndFeel.setColour(juce::PopupMenu::backgroundColourId, kBg);
  lookAndFeel.setColour(juce::PopupMenu::highlightedBackgroundColourId, kTeal);
  lookAndFeel.setColour(juce::PopupMenu::textColourId, kText);
  lookAndFeel.setColour(juce::PopupMenu::highlightedTextColourId, kText);
  lookAndFeel.setColour(juce::TextButton::buttonColourId, kTeal);
  lookAndFeel.setColour(juce::TextButton::buttonOnColourId, kSend);
  lookAndFeel.setColour(juce::ToggleButton::tickColourId, kSend);
  lookAndFeel.setColour(juce::ToggleButton::tickDisabledColourId, kMuted);
  lookAndFeel.setColour(juce::Slider::backgroundColourId, kPanel);
  lookAndFeel.setColour(juce::Slider::trackColourId, kReturn);
  lookAndFeel.setColour(juce::Slider::thumbColourId, kText);
  lookAndFeel.setColour(juce::Slider::textBoxOutlineColourId, kRule);
  lookAndFeel.setColour(juce::Slider::textBoxBackgroundColourId, kPanel);
  lookAndFeel.setColour(juce::TextEditor::highlightColourId, kTeal);
  lookAndFeel.setColour(juce::CaretComponent::caretColourId, kSend);
  setLookAndFeel(&lookAndFeel);
  logo = juce::ImageCache::getFromMemory(BinaryData::ablautmark_png, BinaryData::ablautmark_pngSize);
  auto styleLabel = [this](juce::Label& l) {
    l.setColour(juce::Label::textColourId, kMuted);
    l.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(l);
  };
  auto styleEditor = [this](juce::TextEditor& t, const juce::String& hint, bool secret) {
    t.setColour(juce::TextEditor::backgroundColourId, kPanel);
    t.setColour(juce::TextEditor::textColourId, kText);
    t.setColour(juce::TextEditor::outlineColourId, kRule);
    t.setColour(juce::TextEditor::focusedOutlineColourId, kSend);
    t.setTextToShowWhenEmpty(hint, kHint);
    if (secret)
      t.setPasswordCharacter((juce::juce_wchar)0x2022);
    t.onReturnKey = [this] { applySettings(); };
    t.onFocusLost = [this] { applySettings(); };
    addAndMakeVisible(t);
  };

  for (auto* l : {&eventLabel, &modeLabel, &layoutLabel, &sendSourceLabel, &returnToLabel, &returnGainLabel, &inputGainLabel,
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

  styleEditor(eventLink, "https://your-ablaut/listen/<event>", false);
  eventLink.onReturnKey = [this] { loadChannels(); };
  eventLink.onFocusLost = [] {};
  eventStatus.setFont(juce::FontOptions(12.0f));
  eventStatus.setColour(juce::Label::textColourId, kMuted);
  addAndMakeVisible(eventStatus);
  loadButton.onClick = [this] { loadChannels(); };
  addAndMakeVisible(loadButton);

  for (int i = 0; i < 2; ++i) {
    auto& ui = lanes[(size_t)i];
    auto setup = [this](juce::ComboBox& box, juce::TextEditor& link, bool speak) {
      box.setTextWhenNothingSelected("Channel");
      box.setTextWhenNoChoicesAvailable("Load channels first");
      box.onChange = [this, &box, &link, speak] {
        const int index = box.getSelectedId() - 1;
        if (index < 0 || index >= channels.size() || !loadedEvent.isValid())
          return;
        const auto& ch = channels.getReference(index);
        link.setText(speak ? loadedEvent.speakLink(ch.slug) : loadedEvent.listenLink(ch.slug), false);
        applySettings();
      };
      addAndMakeVisible(box);
    };
    setup(ui.sendChannel, ui.sendLink, true);
    setup(ui.returnChannel, ui.returnLink, false);
  }

  // Start from the saved event, or the event of a link already filled in.
  auto saved = proc.eventLink();
  if (saved.isEmpty())
    for (auto* t : {&lanes[0].sendLink, &lanes[0].returnLink})
      if (const auto e = ablaut::parseEventLink(t->getText()); e.isValid() && saved.isEmpty())
        saved = e.baseUrl + "/listen/" + e.eventSlug;
  eventLink.setText(saved, false);
  if (saved.isNotEmpty())
    loadChannels();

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

AblautEditor::~AblautEditor() {
  applySettings();
  setLookAndFeel(nullptr);
}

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

void AblautEditor::setExtraSection(juce::Component* section, int height) {
  extraSection = section;
  extraHeight = section != nullptr ? height : 0;
  if (section != nullptr)
    addAndMakeVisible(section);
  shownMode = -1; // force a new size
  updateLayout();
}

void AblautEditor::loadChannels() {
  const auto event = ablaut::parseEventLink(eventLink.getText());
  if (!event.isValid()) {
    eventStatus.setText("Not an event link", juce::dontSendNotification);
    eventStatus.setColour(juce::Label::textColourId, kBad);
    return;
  }
  proc.setEventLink(eventLink.getText().trim());
  eventStatus.setText("Loading...", juce::dontSendNotification);
  eventStatus.setColour(juce::Label::textColourId, kWarn);
  loadButton.setEnabled(false);
  juce::Component::SafePointer<AblautEditor> safe(this);
  juce::Thread::launch([safe, event] {
    auto list = ablaut::fetchChannels(event);
    juce::MessageManager::callAsync([safe, event, list] {
      if (safe != nullptr) {
        safe->loadedEvent = event;
        safe->showChannels(list);
      }
    });
  });
}

void AblautEditor::showChannels(const ablaut::ChannelList& list) {
  loadButton.setEnabled(true);
  if (!list.ok) {
    eventStatus.setText(list.error, juce::dontSendNotification);
    eventStatus.setColour(juce::Label::textColourId, kBad);
    return;
  }
  channels = list.channels;
  eventStatus.setText(juce::String(channels.size()) + (channels.size() == 1 ? " channel" : " channels"),
                      juce::dontSendNotification);
  eventStatus.setColour(juce::Label::textColourId, kOk);

  // Fill each list, and select the channel its link already points to.
  for (auto& ui : lanes) {
    auto fill = [this](juce::ComboBox& box, const juce::TextEditor& link, bool speak) {
      box.clear(juce::dontSendNotification);
      const auto current = ablaut::parseChannelLink(link.getText());
      for (int k = 0; k < channels.size(); ++k) {
        const auto& ch = channels.getReference(k);
        if (speak ? ch.speakerPage : ch.listenerPage)
          box.addItem(ch.displayName(), k + 1);
        if (current.isValid() && current.eventSlug == loadedEvent.eventSlug && current.channelSlug == ch.slug)
          box.setSelectedId(k + 1, juce::dontSendNotification);
      }
    };
    fill(ui.sendChannel, ui.sendLink, true);
    fill(ui.returnChannel, ui.returnLink, false);
  }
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
             &ui.sendChannel, &ui.returnChannel,
             &ui.returnPassword, &ui.sendMeter, &ui.returnMeter, &ui.sendStatus, &ui.returnStatus, &ui.bufferInfo})
      c->setVisible(visible);
    for (juce::Component* c :
         std::initializer_list<juce::Component*>{&ui.sendLabel, &ui.sendChannel, &ui.sendLink, &ui.sendPassword, &ui.sendMeter,
                                                 &ui.sendStatus})
      dim(*c, send);
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &ui.returnLabel, &ui.returnChannel, &ui.returnLink, &ui.returnPassword, &ui.returnMeter, &ui.returnStatus, &ui.bufferInfo})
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
  setSize(640, 16 + 32 + 30 + extraHeight + kRowH + 10 + laneH * (two ? 2 : 1) + (two ? 0 : kRowH + 6) + 3 * (kRowH + 5) + 16);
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
  const auto bounds = getLocalBounds().toFloat();

  // Diagonal green-to-blue gradient, as on the ablaut website header.
  g.setGradientFill(juce::ColourGradient(kBg, 0.0f, 0.0f, kBgBlue, bounds.getRight(), bounds.getBottom(), false));
  g.fillAll();

  // Two soft waves along the bottom edge.
  for (int i = 0; i < 2; ++i) {
    const float h = bounds.getHeight(), w = bounds.getWidth();
    const float y0 = h - 70.0f + 22.0f * (float)i;
    juce::Path wave;
    wave.startNewSubPath(0.0f, y0 + 10.0f);
    wave.cubicTo(w * 0.3f, y0 - 25.0f, w * 0.6f, y0 + 35.0f, w, y0 - 5.0f);
    wave.lineTo(w, h);
    wave.lineTo(0.0f, h);
    wave.closeSubPath();
    g.setColour(juce::Colours::white.withAlpha(0.035f));
    g.fillPath(wave);
  }

  // The app icon: white rounded tile with the mark.
  const juce::Rectangle<float> tile(14.0f, 12.0f, 44.0f, 44.0f);
  g.setColour(juce::Colours::black.withAlpha(0.18f));
  g.fillRoundedRectangle(tile.translated(0.0f, 2.0f), 10.0f);
  g.setColour(juce::Colours::white);
  g.fillRoundedRectangle(tile, 10.0f);
  if (logo.isValid())
    g.drawImage(logo, tile.reduced(5.0f), juce::RectanglePlacement::centred);

  g.setColour(kRule);
  for (int i = 0; i < proc.numActiveLanes(); ++i)
    g.fillRect(lanes[(size_t)i].title.getBounds().withHeight(1).translated(0, -5));
}

void AblautEditor::resized() {
  auto r = getLocalBounds().reduced(16);

  auto top = r.removeFromTop(32);
  top.removeFromLeft(70);
  connectButton.setBounds(top.removeFromRight(110).reduced(0, 2));
  modeLabel.setBounds(top.removeFromLeft(42));
  modeBox.setBounds(top.removeFromLeft(140).reduced(0, 3));
  top.removeFromLeft(10);
  layoutLabel.setBounds(top.removeFromLeft(70));
  layoutBox.setBounds(top.removeFromLeft(150).reduced(0, 3));
  autoConnect.setBounds(r.removeFromTop(26).withTrimmedLeft(70));
  r.removeFromTop(8);
  if (extraSection != nullptr)
    extraSection->setBounds(r.removeFromTop(extraHeight));
  {
    auto line = r.removeFromTop(kRowH);
    eventLabel.setBounds(line.removeFromLeft(kLabelW));
    eventStatus.setBounds(line.removeFromRight(110));
    line.removeFromRight(6);
    loadButton.setBounds(line.removeFromRight(kPasswordW).reduced(0, 1));
    line.removeFromRight(6);
    eventLink.setBounds(line);
    r.removeFromTop(10);
  }

  const int lanesShown = proc.numActiveLanes();
  for (int i = 0; i < lanesShown; ++i) {
    auto& ui = lanes[(size_t)i];
    ui.title.setBounds(r.removeFromTop(20));
    r.removeFromTop(2);
    auto linkRow = [&r](juce::Label& label, juce::ComboBox& channel, juce::TextEditor& link, juce::TextEditor& pw) {
      auto line = r.removeFromTop(kRowH);
      label.setBounds(line.removeFromLeft(kLabelW));
      channel.setBounds(line.removeFromLeft(140).reduced(0, 1));
      line.removeFromLeft(6);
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
    linkRow(ui.sendLabel, ui.sendChannel, ui.sendLink, ui.sendPassword);
    statusRow(ui.sendMeter, ui.sendStatus, nullptr);
    linkRow(ui.returnLabel, ui.returnChannel, ui.returnLink, ui.returnPassword);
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
