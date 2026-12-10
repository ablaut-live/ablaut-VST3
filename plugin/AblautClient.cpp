#include "AblautClient.h"

namespace ablaut {

ChannelLink parseChannelLink(const juce::String& raw) {
  ChannelLink out;
  auto link = raw.trim().upToFirstOccurrenceOf("?", false, false).replace("#/", "/").upToFirstOccurrenceOf("#", false, false);
  if (!link.containsIgnoreCase("://"))
    link = "https://" + link;

  const auto scheme = link.upToFirstOccurrenceOf("://", true, false);
  const auto rest = link.fromFirstOccurrenceOf("://", false, false);
  const auto host = rest.upToFirstOccurrenceOf("/", false, false);
  auto parts = juce::StringArray::fromTokens(rest.fromFirstOccurrenceOf("/", false, false), "/", "");
  parts.removeEmptyStrings();

  for (int i = 0; i + 2 < parts.size(); ++i) {
    const auto kind = parts[i].toLowerCase();
    if (kind == "speak" || kind == "listen") {
      // Anything before /speak (a reverse proxy sub-path) stays in the base URL.
      juce::String prefix;
      for (int j = 0; j < i; ++j)
        prefix << "/" << parts[j];
      out.baseUrl = scheme + host + prefix;
      out.eventSlug = juce::URL::removeEscapeChars(parts[i + 1]);
      out.channelSlug = juce::URL::removeEscapeChars(parts[i + 2]);
      return out;
    }
  }
  return {};
}

EventLink parseEventLink(const juce::String& raw) {
  auto link = raw.trim().upToFirstOccurrenceOf("?", false, false).replace("#/", "/").upToFirstOccurrenceOf("#", false, false);
  if (link.isEmpty())
    return {};
  if (!link.containsIgnoreCase("://"))
    link = "https://" + link;

  const auto scheme = link.upToFirstOccurrenceOf("://", true, false);
  const auto rest = link.fromFirstOccurrenceOf("://", false, false);
  const auto host = rest.upToFirstOccurrenceOf("/", false, false);
  auto parts = juce::StringArray::fromTokens(rest.fromFirstOccurrenceOf("/", false, false), "/", "");
  parts.removeEmptyStrings();

  for (int i = 0; i + 1 < parts.size(); ++i) {
    const auto kind = parts[i].toLowerCase();
    if (kind == "speak" || kind == "listen" || kind == "events") {
      juce::String prefix;
      for (int j = 0; j < i; ++j)
        prefix << "/" << parts[j];
      return {scheme + host + prefix, juce::URL::removeEscapeChars(parts[i + 1])};
    }
  }
  return {};
}

ChannelList fetchChannels(const EventLink& event) {
  ChannelList out;
  if (!event.isValid()) {
    out.error = "Not an event link";
    return out;
  }
  juce::URL u(event.baseUrl + "/api/events/" + juce::URL::addEscapeChars(event.eventSlug, false) + "/channels");
  int status = 0;
  auto stream = u.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                        .withExtraHeaders("Accept: application/json\r\nUser-Agent: ablaut-vst3/0.1\r\n")
                                        .withConnectionTimeoutMs(10000)
                                        .withStatusCode(&status));
  if (stream == nullptr) {
    out.error = "Cannot reach " + event.baseUrl;
    return out;
  }
  const auto json = juce::JSON::parse(stream->readEntireStreamAsString());
  if (status == 404) {
    out.error = "Event not found or not active";
    return out;
  }
  if (status != 200 || !json.hasProperty("channels")) {
    out.error = "Server answered " + juce::String(status);
    return out;
  }
  out.eventTitle = json["event"]["title"].toString();
  if (auto* list = json["channels"].getArray()) {
    for (const auto& c : *list) {
      EventChannel ch;
      ch.name = c["name"].toString();
      ch.slug = c["slug"].toString();
      ch.language = c["languageLabel"].toString();
      ch.speakerPage = !c.hasProperty("speakerPageEnabled") || (bool)c["speakerPageEnabled"];
      ch.listenerPage = !c.hasProperty("listenerPageEnabled") || (bool)c["listenerPageEnabled"];
      if ((bool)c.getProperty("webrtcEnabled", true) && ch.slug.isNotEmpty())
        out.channels.add(ch);
    }
  }
  out.ok = true;
  return out;
}

Client::Response Client::postJson(const juce::String& url, const juce::var& body) {
  Response r;
  juce::String headers = "Content-Type: application/json\r\nAccept: application/json\r\nUser-Agent: ablaut-vst3/0.1\r\n";
  if (cookies.size() > 0) {
    juce::StringArray pairs;
    for (int i = 0; i < cookies.size(); ++i)
      pairs.add(cookies.getAllKeys()[i] + "=" + cookies.getAllValues()[i]);
    headers << "Cookie: " << pairs.joinIntoString("; ") << "\r\n";
  }

  auto u = juce::URL(url).withPOSTData(juce::JSON::toString(body, true));
  auto stream = u.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inPostData)
                                        .withExtraHeaders(headers)
                                        .withConnectionTimeoutMs(10000)
                                        .withResponseHeaders(&r.headers)
                                        .withStatusCode(&r.status)
                                        .withHttpRequestCmd("POST"));
  if (stream == nullptr) {
    r.error = "Cannot reach " + url;
    return r;
  }
  const auto text = stream->readEntireStreamAsString();
  r.json = juce::JSON::parse(text);

  // Keep any session cookie (the speaker password session) for later calls.
  for (int i = 0; i < r.headers.size(); ++i) {
    if (!r.headers.getAllKeys()[i].equalsIgnoreCase("Set-Cookie"))
      continue;
    // JUCE joins repeated headers with a comma; Ablaut sets one cookie per call.
    const auto first = r.headers.getAllValues()[i].upToFirstOccurrenceOf(";", false, false).trim();
    const auto name = first.upToFirstOccurrenceOf("=", false, false).trim();
    if (name.isNotEmpty())
      cookies.set(name, first.fromFirstOccurrenceOf("=", false, false).trim());
  }

  if (r.status < 200 || r.status >= 300) {
    auto msg = r.json.getProperty("error", juce::var()).toString();
    if (msg.isEmpty())
      msg = "HTTP " + juce::String(r.status);
    r.error = msg;
  }
  return r;
}

TokenResult Client::toToken(const Response& r) {
  TokenResult t;
  if (r.error.isNotEmpty()) {
    t.error = r.error;
    return t;
  }
  t.token = r.json.getProperty("token", {}).toString();
  t.livekitUrl = r.json.getProperty("url", {}).toString();
  t.roomName = r.json.getProperty("roomName", {}).toString();
  t.ok = t.token.isNotEmpty() && t.livekitUrl.isNotEmpty();
  if (!t.ok)
    t.error = "Server returned no LiveKit token";
  return t;
}

bool Client::verifySpeakerPassword(const ChannelLink& send, const juce::String& password, juce::String& error) {
  auto* body = new juce::DynamicObject();
  body->setProperty("eventSlug", send.eventSlug);
  body->setProperty("channelSlug", send.channelSlug);
  body->setProperty("password", password);
  auto r = postJson(send.baseUrl + "/api/speaker/verify-password", juce::var(body));
  error = r.error;
  return r.error.isEmpty();
}

TokenResult Client::speakerToken(const ChannelLink& send, const juce::String& identity) {
  auto* body = new juce::DynamicObject();
  body->setProperty("eventSlug", send.eventSlug);
  body->setProperty("channelSlug", send.channelSlug);
  body->setProperty("identity", identity);
  body->setProperty("canSubscribe", false);
  return toToken(postJson(send.baseUrl + "/api/livekit/speaker-token", juce::var(body)));
}

juce::String Client::verifyListenerPassword(const ChannelLink& ret, const juce::String& password,
                                            juce::String& error) {
  auto* body = new juce::DynamicObject();
  body->setProperty("eventSlug", ret.eventSlug);
  body->setProperty("channelSlug", ret.channelSlug);
  body->setProperty("password", password);
  auto r = postJson(ret.baseUrl + "/api/listener/verify-password", juce::var(body));
  error = r.error;
  return r.error.isEmpty() ? r.json.getProperty("listenerSessionToken", {}).toString() : juce::String();
}

TokenResult Client::listenerToken(const ChannelLink& ret, const ChannelLink* send, const juce::String& identity,
                                  const juce::String& listenerSession) {
  auto* body = new juce::DynamicObject();
  if (listenerSession.isNotEmpty())
    body->setProperty("listenerSessionToken", listenerSession);
  body->setProperty("eventSlug", ret.eventSlug);
  body->setProperty("channelSlug", ret.channelSlug);
  body->setProperty("identity", identity);
  if (send != nullptr && send->eventSlug == ret.eventSlug)
    body->setProperty("speakerPublishChannelSlug", send->channelSlug);
  return toToken(postJson(ret.baseUrl + "/api/livekit/listener-token", juce::var(body)));
}

} // namespace ablaut
