// MeshSonar Firmware (GPL-3.0). T-Deck: people (MSPeople.h) for the screens and the phone app's API.
#pragma once
#ifdef MS_TDECK_UI
#include "MSUIPriv.h"
#include "MSPeople.h"

namespace MSUI {
MSPeople::Store& people();          // loaded on first use
MSPeople::HeardList& heard();
// every change goes through here: saved a few seconds later, the lists are drawn again. False = the list is full.
bool person_set(const uint8_t* key6, const char* nick, const char* note, int blocked, const char* real = nullptr);

// somebody found by name or picked from a list
struct Who { uint8_t key[32]; char name[32]; uint8_t type, hops, src; uint32_t last; int32_t lat, lon; };   // src 0 contact, 1 heard, 2 MeshSonar; hops 0xFF = not known
bool who_contact(const uint8_t* key6, Who& w);
int who_local(const char* name, Who* out, int max);                   // contacts, then the heard list
void who_ask(const char* name, void (*cb)(const Who& w));             // asks MeshSonar when the radio does not know; a list when several have the name
void who_add(const Who& w, bool write);                               // to the contacts; write = its chat opens then
bool first_message(const uint8_t* key6, const char* text);            // true: it goes after our own flood advert
bool is_contact(const uint8_t* key6);

// contacts in bulk: one command at a time
enum : uint8_t { OP_FAV, OP_UNFAV, OP_REMOVE };
void contacts_op(const uint8_t (*keys)[32], int n, uint8_t op);       // OP_REMOVE can be undone for 10 s
bool contact_going(const uint8_t* key6);                              // removed, not final yet: lists leave it out

void ask_nick(const uint8_t* key6, const char* real);
void ask_note(const uint8_t* key6, const char* real);
void ask_block(const uint8_t* key6, const char* real);                // blocks after a question, or unblocks
void share_sheet(const uint8_t* key32);                               // nullptr = this radio
void add_contact_sheet();                                             // heard, key, link, discover, block list, clean up, who gets added
bool contact_link_add(const char* link);                              // meshcore:// link typed or pasted (MSUIChatExtras.cpp)
void contact_link(const uint8_t* pub, uint8_t type, const char* name, char* out, size_t n);
void people_page(int mode);                                           // 0 blocked, 1 clean up, 2 who gets added
void nodes_view(int heard);                                           // Contacts tab: 1 = Heard
}
#endif
