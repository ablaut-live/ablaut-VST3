#pragma once

#include <juce_core/juce_core.h>

// Talks to the Ablaut server (ablaut-Studio) to get LiveKit tokens.
// Blocking calls: use from a background thread only.
namespace ablaut {

struct ChannelLink {
  juce::String baseUrl;     // e.g. https://ablaut.example.org
  juce::String eventSlug;   // e.g. sunday-service
  juce::String channelSlug; // e.g. en
  bool isValid() const { return baseUrl.isNotEmpty() && eventSlug.isNotEmpty() && channelSlug.isNotEmpty(); }
};

// Accepts a speaker or listener link as shared from Ablaut:
//   https://host/speak/<event>/<channel>  or  https://host/listen/<event>/<channel>
// A trailing slash, query string or #fragment is ignored.
ChannelLink parseChannelLink(const juce::String& link);

struct EventLink {
  juce::String baseUrl;
  juce::String eventSlug;
  bool isValid() const { return baseUrl.isNotEmpty() && eventSlug.isNotEmpty(); }
  juce::String speakLink(const juce::String& channel) const { return baseUrl + "/speak/" + eventSlug + "/" + channel; }
  juce::String listenLink(const juce::String& channel) const { return baseUrl + "/listen/" + eventSlug + "/" + channel; }
};

// Accepts any link of an event: https://host/listen/<event>, /events/<event>,
// or a speaker or listener link of one of its channels.
EventLink parseEventLink(const juce::String& link);

struct EventChannel {
  juce::String name, slug, language;
  bool speakerPage = true, listenerPage = true;
  juce::String displayName() const {
    return language.isNotEmpty() && language != name ? name + " (" + language + ")" : name;
  }
};

struct ChannelList {
  bool ok = false;
  juce::String error, eventTitle;
  juce::Array<EventChannel> channels;
};

// GET /api/events/<event>/channels: the enabled channels of an active event.
// Blocking: call from a background thread.
ChannelList fetchChannels(const EventLink& event);

struct TokenResult {
  bool ok = false;
  juce::String error;
  juce::String livekitUrl;
  juce::String token;
  juce::String roomName;
};

class Client {
public:
  // POST /api/speaker/verify-password, keeps the session cookie for later calls.
  bool verifySpeakerPassword(const ChannelLink& send, const juce::String& password, juce::String& error);

  // POST /api/livekit/speaker-token with canSubscribe=false.
  TokenResult speakerToken(const ChannelLink& send, const juce::String& identity);

  // POST /api/livekit/listener-token for the return channel. When a speaker
  // session for the send channel exists, the server lets a speaker monitor any
  // non-private channel of the same event (speakerPublishChannelSlug).
  TokenResult listenerToken(const ChannelLink& ret, const ChannelLink* send, const juce::String& identity,
                            const juce::String& listenerSession = {});

  // POST /api/listener/verify-password. Returns the listener session token,
  // or an empty string with error set.
  juce::String verifyListenerPassword(const ChannelLink& ret, const juce::String& password, juce::String& error);

private:
  struct Response {
    int status = 0;
    juce::var json;
    juce::String error;
    juce::StringPairArray headers;
  };
  Response postJson(const juce::String& url, const juce::var& body);
  TokenResult toToken(const Response& r);

  juce::StringPairArray cookies; // name -> value, from Set-Cookie
};

} // namespace ablaut
