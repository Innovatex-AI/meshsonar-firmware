#pragma once
// MeshCore's remote commands (v1.19.0, docs/cli_commands.md and docs/companion_cli.md): the list the Command line page
// shows, what to offer while a command is typed, and which commands ask first. Pure: host tests in test/test_cli.
// Commands MeshCore only takes on its own USB cable (erase, log, stats-*, get acl, region list, set freq, get prv.key)
// are left out: a repeater does not answer them over the air.
#include <stddef.h>
#include <stdint.h>

namespace MSCliCore {
  enum Group : uint8_t { G_ACTIONS, G_INFO, G_RADIO, G_ROUTING, G_ADVERTS, G_ACCESS, G_REGIONS, G_GPS, G_SENSORS, G_BRIDGE, G_COUNT };
  enum For : uint8_t { F_RPT = 1, F_ROOM = 2, F_SENSOR = 4, F_COMP = 8, F_INFRA = 7, F_ALL = 15 };
  enum Form : uint8_t {
    PLAIN,   // sent as it is: "clock"
    ARGS,    // needs more after it: "time <epoch>"
    GETSET,  // a setting: "get X" and "set X <value>"
    GET,     // read only: "get X"
    SET,     // write only: "set X <value>"
    BARE,    // read alone, set with a value after it: "powersaving", "powersaving on"
  };
  struct Cmd {
    const char* name;     // "clock", or the setting's name: "tx"
    const char* what;     // plain words
    const char* args;     // what goes after it: "1 to 22 dBm" (nullptr = nothing)
    const char* values;   // the values to offer, split by '|' (nullptr = none)
    Group group; Form form; uint8_t types;
  };
  extern const Cmd CMDS[];
  extern const int CMD_N;
  const char* groupName(int g);

  // the command as it is typed: get = the reading form, else the changing form with a space for the value
  void line(const Cmd& c, bool get, char* out, size_t n);
  bool canGet(const Cmd& c);
  bool canSet(const Cmd& c);      // takes something after it

  struct Offer { char text[64]; bool complete; };   // complete: nothing more to type
  // what to offer for the text typed so far (0 to max): commands that start with it, then ones with a word that does,
  // then the values the command takes. type = one For bit.
  int offers(const char* typed, uint8_t type, Offer* out, int max);
  // the command the text belongs to; nullptr when it is not one of ours (it is still sent: a node may know more)
  const Cmd* find(const char* text);
  // a node only knows its commands in small letters: "VEr" -> "ver", "Set TX 20" -> "set tx 20". Values keep their case,
  // except the ones the command offers ("ON" -> "on"). Text that is not one of ours stays as it is.
  void tidy(char* text);
  // "?" or "help": the person wants the list, and no node answers it
  bool asksForList(const char* text);
  // the text is a "set" or an ARGS command with nothing after it yet
  bool needsValue(const char* text);
  // why a command asks first; nullptr = send it
  const char* warning(const char* text);
}
