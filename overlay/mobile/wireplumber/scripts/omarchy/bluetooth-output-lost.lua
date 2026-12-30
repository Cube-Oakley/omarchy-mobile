-- Omarchy Mobile: a Bluetooth output that fails or goes away (a car as its
-- driver leaves, headphones out of range) silences media at once and pauses
-- the players, as Android does when audio "becomes noisy": nothing plays on
-- the speaker first.
--
-- WirePlumber's own linking/mpris-pause pauses players when a sink is
-- removed, and holds the relinking meanwhile; but a car tears its stream
-- down, so the sink goes "running -> error" first, the media group's stream
-- moved to the speaker, and half a second of music played there before the
-- pause (October 21, every exit from the car). Here the media group's output
-- (the role loopback's playback stream) is muted on that error or removal,
-- every MPRIS player is paused, and the mute lifts after UNMUTE_MSEC, by
-- when the players have paused, so the next thing played is heard.

log = Log.open_topic ("s-omarchy-bluetooth-output")

mpris = Plugin.find ("mpris")

MEDIA_OUTPUT = "output.loopback.sink.role.multimedia"
UNMUTE_MSEC = 2500

unmute_source = nil

function setMute (source, mute)
  local om = source:call ("get-object-manager", "node")
  for node in om:iterate { Constraint { "node.name", "=", MEDIA_OUTPUT } } do
    node:set_param ("Props", Pod.Object {
      "Spa:Pod:Object:Param:Props", "Props", mute = mute,
    })
  end
end

function outputLost (source, node)
  log:info (node, "Bluetooth output lost: muting media, pausing players")
  setMute (source, true)

  if mpris then
    for _, player in ipairs (mpris:call ("get-players")) do
      mpris:call ("pause", player ["name"])
    end
  end

  if unmute_source then
    unmute_source:destroy ()
  end
  unmute_source = Core.timeout_add (UNMUTE_MSEC, function ()
    unmute_source = nil
    setMute (source, false)
    return false
  end)
end

SimpleEventHook {
  name = "omarchy/bluetooth-output-lost",
  interests = {
    EventInterest {
      Constraint { "event.type", "=", "node-state-changed" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "device.api", "=", "bluez5" },
      Constraint { "event.subject.new-state", "=", "error" },
    },
    EventInterest {
      Constraint { "event.type", "=", "node-removed" },
      Constraint { "media.class", "=", "Audio/Sink" },
      Constraint { "device.api", "=", "bluez5" },
    },
  },
  execute = function (event)
    outputLost (event:get_source (), event:get_subject ())
  end
}:register ()
