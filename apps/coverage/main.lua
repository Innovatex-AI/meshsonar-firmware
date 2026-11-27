-- Coverage meter: the best SNR and RSSI of the packets heard in the last minute, every 5 s, with a 10-minute chart.
-- Walk or drive with it to see where the mesh reaches you. Reads the recent-packet ring only; never transmits.

ui.title("Coverage")
local big = ui.label("--", { size = "huge" })
local rating = ui.label("Waiting for packets...", { color = "muted" })
local snr_bar = ui.bar("Best SNR, last minute (-20 to +15 dB)", 0, 35)
local chart = ui.chart({}, { caption = "Best SNR every 5 s, last 10 minutes", height = 90, line = true })
local where = ui.label("", { size = "small", color = "muted" })
local best_lbl = ui.label("", { size = "small" })

local WINDOW = 60        -- seconds of packets that count
local hist = {}
local best_ever = tonumber(store.get("best") or "")

ui.button("Reset best", function()
  best_ever = nil
  store.set("best", nil)
  best_lbl:set("Best so far: none yet")
end, { width = "half" })
ui.button("Clear chart", function() hist = {}; chart:set(hist) end, { width = "half" })

local function grade(snr)
  if snr >= 5 then return "Good: strong and clear", "accent" end
  if snr >= -5 then return "Fair: messages get through", "text" end
  if snr >= -12 then return "Weak: at the edge of coverage", "warn" end
  return "Very weak", "danger"
end

local function sample()
  local pk = mesh.packets(48)
  local best, rssi, n = nil, nil, 0
  for _, p in ipairs(pk) do
    if p.age and p.age <= WINDOW then
      n = n + 1
      if not best or p.snr > best then best, rssi = p.snr, p.rssi end
    end
  end
  if best then
    big:set(string.format("%+.1f dB", best))
    local text, col = grade(best)
    rating:set(string.format("%s · RSSI %d dBm · %d packet%s in the last minute", text, rssi, n, n == 1 and "" or "s"))
    rating:color(col)
    snr_bar:set(best + 20, 35)
    snr_bar:color(col == "text" and "accent" or col)
    hist[#hist + 1] = best
    if not best_ever or best > best_ever then best_ever = best; store.set("best", string.format("%.1f", best)) end
    home.set(string.format("Best SNR %+.1f dB", best))
  else
    big:set("--")
    rating:set(mesh.logging() and "Nothing heard in the last minute" or "Turn on \"Log what this radio hears\" in More > MeshSonar")
    rating:color("muted")
    snr_bar:set(0, 35)
    hist[#hist + 1] = -20
    home.set("No packets in the last minute")
  end
  if #hist > 120 then table.remove(hist, 1) end
  chart:set(hist)
  local lat, lon = gps.position()
  where:set(lat and string.format("Position %.5f, %.5f", lat, lon) or "No position (turn on GPS to log where you are)")
  best_lbl:set(best_ever and string.format("Best so far: %+.1f dB", best_ever) or "Best so far: none yet")
end

sample()
timer.every(5000, sample)
