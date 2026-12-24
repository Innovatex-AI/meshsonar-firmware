# Chat history between the radio and the MeshSonar app (firmware 2.4.0+)

The MeshCore companion protocol hands an app the messages it has not taken yet (`CMD_SYNC_NEXT_MESSAGE`) and nothing
else: no receive time, nothing typed on the radio, nothing another app already took. That sync is unchanged and works
with every MeshCore app. On top of it, the MeshSonar app can read the radio's own chat history (the newest 300 messages,
both directions) and keep read marks the same on both. Code: `src/net/MSMsgSync.*`, both app links (Bluetooth, Wi-Fi).

Little-endian. The app sends these only to a radio whose firmware version is `-ms2.4.0` or newer. A radio never sends
the pushes to a link that did not send `MSG_GET` in this connection.

## App -> radio

| Code | Name | Body | Notes |
|---|---|---|---|
| `0xF0` | MSG_GET | `u32 from_id`, `u8 max` (0 = 16) | Records with `id >= from_id`, oldest first, then MSG_DONE. A new MSG_GET replaces one in progress. |
| `0xF1` | MSG_READ | `u8 conv` (0 contact or room, 1 channel), `key[6]`, `u32 up_to_id` (0 = all) | The chat was read on the phone up to that record. A read mark never moves back. No reply. |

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
| 9 | u8 | hops; `0xFF` = direct or unknown |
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

## Rules

- The app finishes the normal sync first. A record already in the app (same chat, `sender_ts` and text) is the same message.
- `ts` is the order messages reached the radio, whatever the senders' clocks say.
- A message the app sent through the radio is in the history with flag bit 1, so the chat reads the same on both screens.
- A DM typed on the radio keeps being retried by the radio; its status changes arrive as MSG_CHANGED. The app never sends it again.
