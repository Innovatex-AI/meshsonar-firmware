// Flood scopes on this radio (MeshCore 1.19): the default scope, a scope per channel, and finding the regions nearby
// repeaters allow. Pure name rules in MSScope.h.
//
// What MeshCore 1.19's companion protocol offers, and what is done with it:
//  - Default scope: CMD_SET_DEFAULT_FLOOD_SCOPE / CMD_GET_DEFAULT_FLOOD_SCOPE (63/64), saved in NodePrefs
//    (default_scope_name, default_scope_key). Every flood this radio sends (DMs without a route, channel posts, adverts,
//    path returns) carries it, unless the phone app set a session override (CMD_SET_FLOOD_SCOPE_KEY 54, not saved).
//  - Per-channel scope: 1.19 has none ("TODO: have per-channel send_scope" in MyMesh::sendFloodScoped). The session
//    override is one value for everything and belongs to the phone app, so it is not used. Instead channel posts written
//    on this screen with a channel scope set are built and flooded here with that scope's transport code, through the
//    public Mesh::sendFlood (the same packet MeshCore's sendGroupMessage makes). Posts sent from a phone app use the
//    app's own choice. Kept in NVS "msscope", keyed by the channel's secret (survives slot moves, gone with the key).
//  - Region discovery: a zero-hop discover (CTL_TYPE_NODE_DISCOVER_REQ with full keys, repeaters only), then
//    CMD_SEND_ANON_REQ ANON_REQ_TYPE_REGIONS to each repeater that answered, one at a time (MSCmd queue). Repeaters
//    answer only when the request comes direct, so one in the contacts with no stored route first gets the 0-hop route
//    (it just answered from direct range). One not in the contacts becomes a temporary MeshCore entry until restart.
#pragma once
#include <Arduino.h>
#include <Mesh.h>
#include "MSScope.h"

namespace MSScopes {
  enum Mode : uint8_t { CH_DEFAULT = 0, CH_NAMED = 1, CH_NONE = 2 };

  // default scope (NodePrefs): "#name" or "" for none
  void defaultScope(char* out, size_t n);
  bool setDefault(const char* typed);          // validates and sends CMD_SET_DEFAULT_FLOOD_SCOPE; "" = none

  // per-channel scope (secret = the channel's 16/32-byte secret)
  Mode channelScope(const uint8_t* secret, char* name, size_t n);
  bool setChannelScope(const uint8_t* secret, Mode m, const char* name);
  const char* describe(Mode m, const char* name, char* out, size_t n);   // "Radio default (#ohio)", "#cmh", "None"
  // send a channel post with a channel scope (CH_NAMED / CH_NONE); false when the packet could not be made
  bool sendGroup(Mode m, const char* scope, uint32_t ts, const mesh::GroupChannel& ch, const char* sender, const char* text);

  // region discovery
  bool scanStart();                            // false: one is running
  bool scanning();
  const char* scanStatus(char* out, size_t n); // one line for the UI and console
  const MSScope::List* found();                // nullptr before the first scan
  uint32_t seq();                              // changes whenever the scan moves on
  void onControl(const mesh::Packet* pkt);     // UITask::onControlDataRecv
  void loop();                                 // UITask::loop

  bool console(const char* cmd, const char* arg);   // "scope ...": see MSScopes.cpp
}
