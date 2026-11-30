-- Relabels BeamNG's "FSR 3 (custom)" anti-aliasing entry to "FSR 4.1.2 FP8 (Linux)"
-- only when the Vulkan layer reports live status "fp8". Any missing, stale (> 30 s),
-- or "passthrough" status leaves "FSR 3 (custom)" untouched.
local M = {}

local customKey = 'ui.options.graphics.antialiasMode.fsrCustom'
-- Use a literal display string without a `ui.` prefix so BeamNG renders it
-- verbatim across all UI languages instead of failing a locale lookup.
local fp8Label = 'FSR 4.1.2 FP8 (Linux)'
local vfsStatusFile = '/temp/bng_fsr4/status.json'
local pollInterval, staleAfter = 5, 30

local active = false
local sinceCheck = pollInterval

local function readCacheStatus()
  if not io or not io.open or not os or not os.getenv or not jsonDecode then return nil end
  local xdg = os.getenv('XDG_CACHE_HOME')
  local home = os.getenv('HOME')
  local base = (xdg and xdg ~= '') and xdg or ((home and home ~= '') and (home .. '/.cache') or nil)
  if not base then return nil end
  local okOpen, f = pcall(io.open, base .. '/bng-fsr4/status.json', 'r')
  if not okOpen or not f then return nil end
  local okRead, raw = pcall(function()
    local data = f:read('*a')
    f:close()
    return data
  end)
  if not okRead or type(raw) ~= 'string' or raw == '' then return nil end
  local okDec, tbl = pcall(jsonDecode, raw)
  if okDec and type(tbl) == 'table' then return tbl end
  return nil
end

local function readVfsStatus()
  if not FS or not FS:fileExists(vfsStatusFile) then return nil end
  local tbl = jsonReadFile(vfsStatusFile)
  return type(tbl) == 'table' and tbl or nil
end

local function isFp8Active()
  local status = readCacheStatus() or readVfsStatus()
  if type(status) ~= 'table' then return false end
  if status.ok ~= true or status.status ~= 'fp8' then return false end
  if type(status.time) ~= 'number' then return false end
  return (os.time() - status.time) < staleAfter
end

local function wrapOption()
  if not core_settings_graphic then return false end
  local ok, option = pcall(core_settings_graphic.getOptions, 'GraphicAntialiasType')
  if not ok or type(option) ~= 'table' or type(option.getModes) ~= 'function' or option.bngFsr4Rdna4Wrapped then
    return false
  end
  local getModes = option.getModes
  option.getModes = function(...)
    local modes = getModes(...)
    if active and type(modes) == 'table' and type(modes.values) == 'table' then
      for i, value in ipairs(modes.values) do
        if value == customKey then modes.values[i] = fp8Label end
      end
    end
    return modes
  end
  option.bngFsr4Rdna4Wrapped = true
  return true
end

local function refreshMenu()
  local settingsModule = extensions and extensions.core_settings_settings
  if settingsModule and settingsModule.refreshTSState then
    settingsModule.refreshTSState(false)
    settingsModule.notifyUI()
  end
end

local function onUpdate(dtReal)
  sinceCheck = sinceCheck + (dtReal or 0)
  if sinceCheck < pollInterval then return end
  sinceCheck = 0
  local wrapped = wrapOption()
  local now = isFp8Active()
  if now ~= active or (wrapped and now) then
    active = now
    refreshMenu()
  end
end

local function onSettingsChanged()
  if wrapOption() and active then refreshMenu() end
end

M.onUpdate = onUpdate
M.onSettingsChanged = onSettingsChanged

return M
