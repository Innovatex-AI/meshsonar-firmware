-- Nodes heard: this radio's contacts, most recently heard first, with type, hops and distance from here.

ui.title("Nodes Heard")
local TYPES = { "all", "repeater", "companion", "room", "sensor" }
local kind = 1
local refresh
local summary = ui.label("", { size = "small", color = "muted" })
local kbtn
kbtn = ui.button("Show: all", function()
  kind = kind % #TYPES + 1
  kbtn:set("Show: " .. TYPES[kind])
  refresh()
end, { width = "half" })
ui.button("Refresh", function() refresh() end, { width = "half" })
local list = ui.list({ height = 300, empty = "No contacts yet." })
local shown = {}

local function age(s)
  if not s then return "?" end
  if s < 60 then return s .. "s" end
  if s < 3600 then return math.floor(s / 60) .. "m" end
  if s < 86400 then return math.floor(s / 3600) .. "h" end
  return math.floor(s / 86400) .. "d"
end

local function km(lat1, lon1, lat2, lon2)
  local r = math.pi / 180
  local a = math.sin((lat2 - lat1) * r / 2) ^ 2 + math.cos(lat1 * r) * math.cos(lat2 * r) * math.sin((lon2 - lon1) * r / 2) ^ 2
  return 6371 * 2 * math.atan(math.sqrt(a), math.sqrt(1 - a))
end

list:on_tap(function(i)
  local c = shown[i]
  if c then ui.toast(string.format("%s, %s, key %s, heard %s ago", c.name, c.type, c.key, age(c.age)), "Node") end
end)

function refresh()
  local all = mesh.contacts(40)
  local lat, lon = gps.position()
  local items, hour = {}, 0
  shown = {}
  for _, c in ipairs(all) do
    if c.age and c.age < 3600 then hour = hour + 1 end
    if kind == 1 or c.type == TYPES[kind] then
      shown[#shown + 1] = c
      local dist = ""
      if lat and c.lat then dist = string.format(" · %.1f km", km(lat, lon, c.lat, c.lon)) end
      items[#items + 1] = {
        tag = c.type:sub(1, 1):upper(), color = c.type == "repeater" and "warn" or "accent",
        title = c.name, right = age(c.age),
        sub = string.format("%s%s%s", c.type, c.hops and string.format(" · %d hop%s", c.hops, c.hops == 1 and "" or "s") or "", dist),
      }
    end
  end
  list:set(items)
  summary:set(string.format("%d contacts, %d heard in the last hour", mesh.contact_count(), hour))
  home.set(string.format("%d nodes heard in the last hour", hour))
end

refresh()
timer.every(10000, refresh)
