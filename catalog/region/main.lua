-- MeshSonar region dashboard: the public figures of a MeshSonar region (drives, coverage, repeaters) from
-- https://<region>.meshsonar.com/api/cmh/public-stats. Needs Wi-Fi. The region is the radio's MeshSonar
-- airport code (More > MeshSonar) unless you pick another one here.

local region = store.get("region")
if not region or region == "" then
  local up = mesh.uplink()
  region = (up.iata and up.iata ~= "") and up.iata:lower() or "cmh"
end

ui.title("MeshSonar " .. region:upper())
local status = ui.label("Loading...", { size = "small", color = "muted" })
local drives = ui.label("--", { size = "huge", width = "half" })
local heard = ui.label("--", { size = "huge", width = "half" })
local cap1 = ui.label("drives", { size = "small", color = "muted", width = "half" })
local cap2 = ui.label("of driven cells heard", { size = "small", color = "muted", width = "half" })
local pings = ui.bar("Pings heard", 0, 100)
local details = ui.label("", { size = "small" })
local bands = ui.chart({}, { caption = "Cells by signal band (none to best)", height = 80 })

local function fmt_n(n)
  if not n then return "--" end
  if n >= 10000 then return string.format("%.1fk", n / 1000) end
  return tostring(math.floor(n + 0.5))
end

local function when(iso)
  if type(iso) ~= "string" then return "never" end
  local y, mo, d, h, mi = iso:match("^(%d+)-(%d+)-(%d+)T(%d+):(%d+)")
  if not y then return iso end
  return string.format("%s-%s-%s %s:%s UTC", y, mo, d, h, mi)
end

local loading = false
local function load()
  if loading then return end
  if not sys.wifi() then
    status:set("Wi-Fi is off or not connected (More > Wi-Fi). Trying again in a minute.")
    status:color("warn")
    return
  end
  local url = "https://" .. region .. ".meshsonar.com/api/cmh/public-stats"
  local ok, err = http.get(url, function(code, body, e)
    loading = false
    if not body or code ~= 200 then
      status:set(string.format("Could not load %s (%s)", region:upper(), e or ("server answered " .. tostring(code))))
      status:color("danger")
      return
    end
    local good, s = pcall(json.decode, body)
    if not good or type(s) ~= "table" then
      status:set("The server's answer was not readable")
      status:color("danger")
      return
    end
    drives:set(fmt_n(s.drives))
    heard:set(s.cellsHeardPct and string.format("%.0f%%", s.cellsHeardPct) or "--")
    if s.pings and s.pings > 0 then
      pings:set(s.nOk or 0, s.pings, string.format("Pings heard: %s of %s (%.0f %%)", fmt_n(s.nOk), fmt_n(s.pings), s.heardPct or 0))
    end
    details:set(string.format("%s km driven by %s drivers · %s repeaters heard · mean SNR %s dB · %s cells heard of %s driven\nLast drive %s",
      fmt_n(s.km), fmt_n(s.drivers), fmt_n(s.repeatersHeard), s.snrMean and string.format("%.1f", s.snrMean) or "--",
      fmt_n(s.cellsHeard), fmt_n(s.cells), when(s.lastDriveAt)))
    if type(s.bandMix) == "table" then bands:set(s.bandMix) end
    status:set(string.format("Updated %s · %s.meshsonar.com", sys.clock(), region))
    status:color("muted")
    home.set(string.format("%s %s drives · %s heard", region:upper(), fmt_n(s.drives), s.cellsHeardPct and string.format("%.0f%%", s.cellsHeardPct) or "--"))
  end)
  if ok then
    loading = true
    status:set("Loading " .. url .. " ...")
    status:color("muted")
  else
    status:set("Could not load: " .. tostring(err))
    status:color("warn")
  end
end

ui.button("Refresh", load, { width = "half", color = "accent" })
ui.button("Change region", function()
  ui.prompt("Region (airport code, e.g. CMH)", region:upper(), function(t)
    t = t:lower():gsub("[^a-z0-9]", "")
    if #t < 2 or #t > 8 then ui.toast("Use the region's airport code, e.g. CMH") return end
    region = t
    store.set("region", region)
    ui.title("MeshSonar " .. region:upper())
    load()
  end)
end, { width = "half" })

load()
timer.every(600000, load)            -- every 10 minutes
timer.every(60000, function()        -- retry sooner while there is no Wi-Fi
  if status and not loading and not sys.wifi() then load() end
end)
