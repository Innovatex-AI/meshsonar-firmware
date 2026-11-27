-- Airtime: share of time this radio spends transmitting and receiving, from the radio's own counters.
-- Reads mesh.stats() (MeshCore companion stats, asked for every 5 s by the host); never transmits.

ui.title("Airtime")
local tx_bar = ui.bar("Transmitting (since start)", 0, 100)
local rx_bar = ui.bar("Receiving (since start)", 0, 100)
local recent = ui.label("Last minute: waiting for two readings...", { size = "small", color = "muted" })
local chart = ui.chart({}, { caption = "Transmit % per minute (last 30 min)", height = 96, max = 0 })
local counts = ui.label("Asking the radio...", { size = "small" })
local budget = ui.label("", { size = "small", color = "muted" })

local hist = {}          -- transmit % per minute
local last = nil         -- previous reading {t, tx, rx}
local minute_start = nil -- reading at the start of the current minute

local function pct(part, whole)
  if whole <= 0 then return 0 end
  local p = part * 100 / whole
  if p > 100 then p = 100 end
  return p
end

local function show()
  local s = mesh.stats()
  if not s or not s.tx_air_s then
    counts:set("Asking the radio for its counters...")
    return
  end
  local up = s.uptime
  tx_bar:set(pct(s.tx_air_s, up), 100, string.format("Transmitting: %d s of %d s since start", s.tx_air_s, up))
  rx_bar:set(pct(s.rx_air_s, up), 100, string.format("Receiving: %d s since start", s.rx_air_s))
  local now = sys.millis()
  local cur = { t = now, tx = s.tx_air_s, rx = s.rx_air_s }
  if last and now - last.t >= 1000 then
    local dt = (now - last.t) / 1000
    recent:set(string.format("Last %d s: transmit %.1f %%, receive %.1f %%", math.floor(dt + 0.5),
      pct(cur.tx - last.tx, dt), pct(cur.rx - last.rx, dt)))
  end
  if not minute_start then minute_start = cur end
  if now - minute_start.t >= 60000 then
    local dt = (now - minute_start.t) / 1000
    hist[#hist + 1] = pct(cur.tx - minute_start.tx, dt)
    if #hist > 30 then table.remove(hist, 1) end
    chart:set(hist)
    minute_start = cur
  end
  last = cur
  if s.recv then
    counts:set(string.format("Packets received %d (flood %d, direct %d, errors %d)\nPackets sent %d (flood %d, direct %d)",
      s.recv, s.recv_flood or 0, s.recv_direct or 0, s.recv_errors or 0, s.sent or 0, s.sent_flood or 0, s.sent_direct or 0))
  end
  local me = mesh.self()
  if me.airtime_factor and me.airtime_factor > 0 then
    budget:set(string.format("Transmit budget: airtime factor %.1f, so at most about %.0f %% of the time. Noise floor %s dBm.",
      me.airtime_factor, 100 / (1 + me.airtime_factor), tostring(s.noise_floor or "?")))
  else
    budget:set(string.format("No transmit budget set (airtime factor 0). Noise floor %s dBm.", tostring(s.noise_floor or "?")))
  end
  home.set(string.format("TX %.1f %% · RX %.1f %%", pct(s.tx_air_s, up), pct(s.rx_air_s, up)))
end

show()
timer.every(5000, show)
