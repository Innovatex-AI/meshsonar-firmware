-- RF Monitor: the packets this radio hears (newest first) with signal, route and hops, and a count by kind.
-- Needs "Log what this radio hears" (More > MeshSonar), which keeps the recent-packet ring filled.

ui.title("Packet stats")
local FILTERS = { { "All", nil }, { "Adverts", "advert" }, { "Channel", "channel" }, { "Text", "text" }, { "Paths", "path" } }
local filter = 1
local paused = false
local refresh

local summary = ui.label("Waiting for packets...", { size = "small", color = "muted" })
local pause_btn, filter_btn
pause_btn = ui.button("Pause", function()
  paused = not paused
  pause_btn:set(paused and "Resume" or "Pause")
end, { width = "half" })
filter_btn = ui.button("Show: All", function()
  filter = filter % #FILTERS + 1
  filter_btn:set("Show: " .. FILTERS[filter][1])
  refresh()
end, { width = "half" })
local list = ui.list({ height = 300, empty = "Nothing heard yet. Packets show here as they arrive." })
local shown = {}
list:on_tap(function(i)
  local p = shown[i]
  if not p then return end
  ui.toast(string.format("%s, %s, %d bytes, SNR %+.1f dB, RSSI %d dBm%s", p.kind or "?", p.route or "?", p.len,
    p.snr, p.rssi, p.hops and p.hops > 0 and string.format(", %d hops", p.hops) or ""), "Packet")
end)

local function colour(kind)
  if kind == "advert" then return "warn" end
  if kind == "channel" or kind == "text" then return "accent" end
  return "text"
end

function refresh()
  if paused then return end
  local pk = mesh.packets(30)
  local by = {}
  local items = {}
  shown = {}
  local want = FILTERS[filter][2]
  for _, p in ipairs(pk) do
    local k = p.kind or "?"
    by[k] = (by[k] or 0) + 1
    if not want or k == want then
      shown[#shown + 1] = p
      local hop = (p.hops and p.hops > 0) and string.format(" · %d hop%s, last %02X", p.hops, p.hops == 1 and "" or "s", p.last_hop or 0) or " · direct"
      items[#items + 1] = {
        tag = tostring(p.type or "?"), color = colour(k),
        title = string.format("%s · %s", k, p.route or "?"),
        sub = string.format("%s · %+.1f dB · %d dBm · %d B%s", p.time > 0 and sys.clock(p.time) or "--:--", p.snr, p.rssi, p.len, hop),
      }
    end
  end
  list:set(items)
  local parts = {}
  for k, n in pairs(by) do parts[#parts + 1] = string.format("%s %d", k, n) end
  table.sort(parts)
  local seen = mesh.packets_seen()
  if #pk == 0 then
    summary:set(mesh.logging() and "Listening. Nothing heard yet." or "Turn on \"Log what this radio hears\" in More > MeshSonar to see packets.")
  else
    summary:set(string.format("%d heard since start. Last %d: %s", seen, #pk, table.concat(parts, ", ")))
  end
  home.set(string.format("%d packets heard", seen))
end

refresh()
timer.every(2000, refresh)
