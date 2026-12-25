# Chat history between the radio and the MeshSonar app (firmware 2.4.0+)

The MeshCore companion protocol hands an app the messages it has not taken yet (`CMD_SYNC_NEXT_MESSAGE`) and nothing
else: no receive time, nothing typed on the radio, nothing another app already took. That sync is unchanged and works
with every MeshCore app. On top of it, the MeshSonar app can read the radio's own chat history (the newest 300 messages,
both directions) and keep read marks the same on both. From 2.4.3 it can also give the radio the messages the radio
does not have. Code: `src/net/MSMsgSync.*`, both app links (Bluetooth, Wi-Fi).

Little-endian. The app sends these only to a radio whose firmware version is `-ms2.4.0` or newer. A radio never sends
the pushes to a link that did not send `MSG_GET` in this connection. `MSG_PUT` and `MSG_PUT_CTL` go only to `-ms2.4.3` or
newer, and a radio never sends `MSG_PUT_ACK` to a link that sent no `MSG_PUT_CTL`.

## App -> radio

| Code | Name | Body | Notes |
|---|---|---|---|
| `0xF0` | MSG_GET | `u32 from_id`, `u8 max` (0 = 16) | Records with `id >= from_id`, oldest first, then MSG_DONE. A new MSG_GET replaces one in progress. |
| `0xF1` | MSG_READ | `u8 conv` (0 contact or room, 1 channel), `key[6]`, `u32 up_to_id` (0 = all) | The chat was read on the phone up to that record. A read mark never moves back. No reply. |
| `0xF2` | MSG_PUT | as MSG_REC below, first byte `0xF2`, id 0 | One message the phone has (2.4.3), in the same parts. Flags: bit 1 sent by an app, bit 2 read on the phone; bit 0 is never set. No reply. Kept in memory for this link until the merge, at most 300 records. |
| `0xF3` | MSG_PUT_CTL | `u8 op` | 0 begin (drop what is staged), 1 check, 2 merge what is staged. Each gets one MSG_PUT_ACK. |

## Radio -> app

### 0xF8 MSG_REC (27-byte header + payload part, at most 170 bytes)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xF8` |
| 1 | u32 | id (increasing, survives restarts) |
| 5 | u8 | kind: 0 DM in, 1 DM out (also a post to a room), 2 channel in, 3 channel out, 4 room post in. Other kinds are never sent. |
| 6 | u8 | status (out): 0 sending, 1 sent by flood, 2 sent direct, 3 delivered, 4 failed, 5 heard repeated (channel) |
| 7 | u8 | flags: bit 0 deleted on the radio, bit 1 sent by an app through this radio, bit 2 read on the radio, bit 3 the radio's clock was not trusted at `ts` |
| 8 | i8 | snr4 |
| 9 | u8 | in: hops; `0xFF` = direct or unknown. Channel out with status 5: how many repeats the radio heard (2.4.4; `0xFF` before that). Other out: `0xFF` |
| 10 | 6 bytes | key: contact key prefix; channel: slot, then the first 5 bytes of SHA-256 over the 32-byte channel secret as MeshCore holds it (a 16-byte key is followed by 16 zero bytes); zeros = unknown |
| 16 | u32 | ts: the radio's clock when it received the message or it was sent |
| 20 | u32 | sender_ts: the timestamp in the packet (out: the timestamp it was sent with); 0 = unknown |
| 24 | u8 | part (0-based) |
| 25 | u8 | parts |
| 26 | u8 | payload_len_total |
| 27 | bytes | payload part, at most 143 bytes: `u8 n`, sender name (n bytes, may be shortened to 23), then the text (UTF-8, no terminator) |

### 0xF9 MSG_DONE (19 bytes)

`u8 0xF9`, `u32 last_id_sent` (0 = none), `u32 newest_id`, `u32 oldest_id`, `u32 store_id`, `u8 more` (1 = records remain),
`u8 sent` (how many records this answer had). The app compares `sent` with what arrived and asks for the page again when a
frame was lost on the way; it accepts the 18-byte form without `sent`.
`store_id` is random and made with the message file. When it differs from the one the app remembered, the ids started
again: the app reads from 0.

### 0xFA MSG_CHANGED (9 bytes)

`u8 0xFA`, `u32 id`, `u32 newest_id`: a record was added or changed (status, read, deleted, time corrected). Changes close together
are joined into one push with the lowest id. The app asks MSG_GET from that id when it wants them.

### 0xFB MSG_PUT_ACK (17 bytes, 2.4.3)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xFB` |
| 1 | u8 | op it answers |
| 2 | u8 | ok: 1 done, 0 not possible now (no memory, or a message still being sent would have to go): try again later |
| 3 | u16 | staged: whole records staged (op 2: how many the merge looked at) |
| 5 | u16 | added: records really added (op 2) |
| 7 | u16 | room: how many messages the radio keeps (300) |
| 9 | u32 | store_id |
| 13 | u32 | newest_id |

## Giving the radio messages (2.4.3)

- The app sends op 0, the MSG_PUT frames, op 1 to compare `staged` with what it sent, then op 2. After a merge the staged
  records are gone; after `ok` 0 they stay, and op 2 can be sent again. A dropped link drops them.
- Not added: a message the radio has, also one deleted on the radio (same kind, same chat, same `sender_ts`, same text; when
  one side has no `sender_ts`, `ts` within 10 minutes; texts of 100 bytes or more also match when one is the beginning of
  the other, because they are cut), a channel the radio does not have (found by the tag, the slot may differ), drive pings,
  an empty text, an unknown kind, no time at all, and what no longer fits.
- The radio keeps 300 messages. When it is full, the oldest channel and deleted messages go first; up to 200 chat lines
  (contacts, rooms, repeater replies, ping notes) stay. Repeater replies and ping notes are only on the radio: they are not
  part of the history a phone reads, so losing them there loses them for good.
- New records go among the stored ones by `ts`; the stored ones keep their order. A `ts` still to come counts as now, when
  the radio's clock is trusted.
- When something was added, every message gets a new id (they go on from the highest) and there is a new `store_id`. Other
  links that asked for history get MSG_CHANGED with the lowest id. When nothing was added, nothing changes.
- A sent DM is stored as delivered or failed, never as waiting: the radio does not send it by itself.
- The chat's read mark never moves back. It moves up over messages read on the phone, to the first one that is unread.

## Rules

- The app finishes the normal sync first. A record already in the app (same chat, `sender_ts` and text) is the same message.
- `ts` is the order messages reached the radio, whatever the senders' clocks say.
- A message the app sent through the radio is in the history with flag bit 1, so the chat reads the same on both screens.
- A DM typed on the radio keeps being retried by the radio; its status changes arrive as MSG_CHANGED. The app never sends it again.
