.pragma library

// Pure parsing/model helpers behind the volume panel's device list,
// application mixer (playback + capture), port selector, and card profiles.
// Split out of VolumeService so the parts that can rot - the pactl payload
// shape and the row assembly - can be checked without a PipeWire graph.
//
// The whole routing feature rests on ONE fact discovered by probing a live
// PipeWire 1.6.9 session: pulse and pipewire keep different id spaces, so a
// pulse sink-input/source-output index is NOT a node id. But `pactl list`
// carries the pipewire id inside its property block as `object.id`. That is
// the join key.

// Section separator between JSON documents read in one pactl invocation.
var ROUTE_SECTION_MARKER = "--afloat--"

// A playback stream is a pipewire sink input.
function isPlaybackStream(node) {
    if (!node || node.isStream !== true || node.audio == null)
        return false
    var props = node.properties || {}
    var mediaClass = props["media.class"]
    if (mediaClass !== undefined && mediaClass !== null && String(mediaClass) !== "")
        return String(mediaClass) === "Stream/Output/Audio"
    return node.isSink === true
}

// A capture/recording stream is a pipewire source output.
function isCaptureStream(node) {
    if (!node || node.isStream !== true || node.audio == null)
        return false
    var props = node.properties || {}
    var mediaClass = props["media.class"]
    if (mediaClass !== undefined && mediaClass !== null && String(mediaClass) !== "")
        return String(mediaClass) === "Stream/Input/Audio"
    return node.isSink === false
}

// The shell's own audio nodes are not user applications.
function isShellStream(node) {
    if (!node)
        return false
    var props = node.properties || {}
    var name = node.name == null ? "" : String(node.name)
    var mediaName = props["media.name"] == null ? "" : String(props["media.name"])
    var appName = props["application.name"] == null ? "" : String(props["application.name"])
    return name === "quickshell" || mediaName === "quickshell" || appName === "quickshell"
        || name === "afloat-beat" || mediaName === "afloat-beat"
}

function text(value, fallback) {
    var raw = value == null ? "" : String(value).trim()
    return raw === "" ? (fallback === undefined ? "" : fallback) : raw
}

// Application identity first, because a stream's node name is frequently the
// bare binary ("Firefox") while several nodes can share it.
function streamAppName(node) {
    if (!node)
        return "Application"
    var props = node.properties || {}
    return text(props["application.name"], text(node.name, "Application"))
}

// Second line of the mixer row. Empty when the app is not playing media.
function streamMediaName(node) {
    if (!node)
        return ""
    var props = node.properties || {}
    var media = text(props["media.name"])
    if (media !== "" && media !== "(null)")
        return media
    return text(props["media.title"])
}

function streamIconName(node) {
    if (!node)
        return ""
    var props = node.properties || {}
    return text(props["application.icon-name"])
}

// Split combined pactl stdout into named JSON documents.
// Supports both the legacy 2-section format (sinkInputs, sinks) and the
// 5-section format (sinkInputs, sinks, sourceOutputs, sources, cards).
function splitSections(stdout) {
    var raw = stdout == null ? "" : String(stdout)
    var parts = raw.split(ROUTE_SECTION_MARKER)
    if (parts.length < 2)
        return null
    return {
        sinkInputs: parts[0],
        sinks: parts[1],
        sourceOutputs: parts.length >= 3 ? parts[2] : "",
        sources: parts.length >= 4 ? parts[3] : "",
        cards: parts.length >= 5 ? parts[4] : ""
    }
}

function parseJsonArray(raw) {
    var trimmed = raw == null ? "" : String(raw).trim()
    if (trimmed === "")
        return null
    var value = null
    try {
        value = JSON.parse(trimmed)
    } catch (e) {
        return null
    }
    return Array.isArray(value) ? value : null
}

// pulse device index -> pipewire device name (works for both sinks and sources).
function parseDeviceNameIndex(raw) {
    var entries = parseJsonArray(raw)
    var map = {}
    if (!entries)
        return null
    for (var i = 0; i < entries.length; i += 1) {
        var entry = entries[i]
        if (!entry)
            continue
        var index = Number(entry.index)
        var name = text(entry.name)
        if (!isFinite(index) || name === "")
            continue
        map[String(index)] = name
    }
    return map
}

function parseSinkNameIndex(raw) {
    return parseDeviceNameIndex(raw)
}

// pipewire node id -> playback routing facts, keyed for O(1) lookup.
function parseStreamRoutes(sinkInputsRaw, sinksRaw) {
    var entries = parseJsonArray(sinkInputsRaw)
    var sinkNames = parseDeviceNameIndex(sinksRaw)
    if (!entries || !sinkNames)
        return null
    var routes = {}
    for (var i = 0; i < entries.length; i += 1) {
        var entry = entries[i]
        if (!entry)
            continue
        var props = entry.properties || {}
        var nodeId = parseInt(text(props["object.id"]), 10)
        var pulseIndex = parseInt(text(entry.index), 10)
        if (isNaN(nodeId) || isNaN(pulseIndex))
            continue
        var sinkIndex = Number(entry.sink)
        routes[String(nodeId)] = {
            pulseIndex: pulseIndex,
            sinkIndex: isFinite(sinkIndex) ? sinkIndex : -1,
            sinkName: isFinite(sinkIndex) ? (sinkNames[String(sinkIndex)] || "") : ""
        }
    }
    return routes
}

// pipewire node id -> capture routing facts, keyed for O(1) lookup.
function parseCaptureRoutes(sourceOutputsRaw, sourcesRaw) {
    var entries = parseJsonArray(sourceOutputsRaw)
    var sourceNames = parseDeviceNameIndex(sourcesRaw)
    if (!entries || !sourceNames)
        return null
    var routes = {}
    for (var i = 0; i < entries.length; i += 1) {
        var entry = entries[i]
        if (!entry)
            continue
        var props = entry.properties || {}
        var nodeId = parseInt(text(props["object.id"]), 10)
        var pulseIndex = parseInt(text(entry.index), 10)
        if (isNaN(nodeId) || isNaN(pulseIndex))
            continue
        var sourceIndex = Number(entry.source)
        routes[String(nodeId)] = {
            pulseIndex: pulseIndex,
            sourceIndex: isFinite(sourceIndex) ? sourceIndex : -1,
            sourceName: isFinite(sourceIndex) ? (sourceNames[String(sourceIndex)] || "") : ""
        }
    }
    return routes
}

// device name -> { activePort, ports: [{ name, description, available }] }
function parseDevicePorts(devicesRaw) {
    var entries = parseJsonArray(devicesRaw)
    if (!entries)
        return null
    var map = {}
    for (var i = 0; i < entries.length; i += 1) {
        var entry = entries[i]
        if (!entry)
            continue
        var name = text(entry.name)
        if (name === "")
            continue
        var activePort = text(entry.active_port)
        var rawPorts = Array.isArray(entry.ports) ? entry.ports : []
        var ports = []
        for (var j = 0; j < rawPorts.length; j += 1) {
            var p = rawPorts[j]
            if (!p)
                continue
            var pName = text(p.name)
            if (pName === "")
                continue
            var availStr = text(p.availability).toLowerCase()
            var available = availStr !== "not available" && availStr !== "no"
            if (!available && pName !== activePort)
                continue
            ports.push({
                name: pName,
                description: text(p.description, pName),
                available: available
            })
        }
        map[name] = {
            activePort: activePort,
            ports: ports
        }
    }
    return map
}

// Parse `pactl -f json list cards` into UI-ready sound card objects.
function parseCards(cardsRaw) {
    var entries = parseJsonArray(cardsRaw)
    if (!entries)
        return null
    var cards = []
    for (var i = 0; i < entries.length; i += 1) {
        var entry = entries[i]
        if (!entry)
            continue
        var name = text(entry.name)
        if (name === "")
            continue
        var props = entry.properties || {}
        var desc = text(props["device.description"],
            text(props["device.product.name"],
                text(props["alsa.card_name"], name)))
        var activeProfile = text(entry.active_profile)
        var api = text(props["device.api"]).toLowerCase()
        var isBluetooth = api === "bluez5" || name.indexOf("bluez_card.") === 0
        var btAddress = text(props["api.bluez5.address"], text(props["device.string"]))
        var rawProfiles = entry.profiles && typeof entry.profiles === "object" ? entry.profiles : {}
        var profileKeys = Object.keys(rawProfiles)
        var profiles = []
        for (var j = 0; j < profileKeys.length; j += 1) {
            var key = profileKeys[j]
            var prof = rawProfiles[key]
            if (!prof)
                continue
            var avail = prof.available !== false
            if (!avail && key !== activeProfile)
                continue
            profiles.push({
                name: key,
                description: text(prof.description, key),
                priority: Number(prof.priority) || 0,
                available: avail,
                isOff: key === "off"
            })
        }
        profiles.sort(function (a, b) {
            if (a.isOff !== b.isOff)
                return a.isOff ? 1 : -1
            if (b.priority !== a.priority)
                return b.priority - a.priority
            return a.name.localeCompare(b.name)
        })
        cards.push({
            index: Number(entry.index) || 0,
            name: name,
            description: desc,
            activeProfile: activeProfile,
            isBluetooth: isBluetooth,
            btAddress: isBluetooth ? btAddress : "",
            profiles: profiles
        })
    }
    return cards
}

function routeFor(routes, nodeId) {
    if (!routes || nodeId === undefined || nodeId === null)
        return null
    var entry = routes[String(nodeId)]
    return entry || null
}

// Volume as a 0..maxLevel fraction (defaults to 1.0 for compact bar popups;
// pass 1.5 for sidebar sliders with boost).
function streamLevel(node, maxLevel) {
    if (!node || !node.audio)
        return 0
    var cap = Number(maxLevel)
    if (!isFinite(cap) || cap <= 0)
        cap = 1
    var raw = Number(node.audio.volume)
    if (!isFinite(raw))
        return 0
    return Math.max(0, Math.min(cap, raw))
}

function streamMuted(node) {
    if (!node || !node.audio)
        return true
    return node.audio.muted === true
}

// The longest leading run of words shared by every label in the list.
function sharedLabelPrefix(labels) {
    var list = labels || []
    if (list.length < 2)
        return ""
    var firstWords = text(list[0]).split(" ")
    var best = []
    for (var take = 1; take <= firstWords.length; take += 1) {
        var candidate = firstWords.slice(0, take).join(" ")
        var allMatch = true
        for (var i = 1; i < list.length; i += 1) {
            var candidateLabel = text(list[i])
            if (candidateLabel !== candidate
                    && candidateLabel.indexOf(candidate + " ") !== 0) {
                allMatch = false
                break
            }
        }
        if (!allMatch)
            break
        best = firstWords.slice(0, take)
    }
    if (best.length === 0)
        return ""
    var joined = best.join(" ").replace(/[\s,;:.\-–—]+$/, "")
    if (joined === "")
        return ""
    for (var j = 0; j < list.length; j += 1) {
        if (text(list[j]) === joined)
            return ""
    }
    return joined
}

// The row's own label with the hoisted prefix removed.
function trimLabelPrefix(label, prefix) {
    var full = text(label)
    if (!prefix || full.indexOf(prefix) !== 0)
        return full
    var trimmed = full.slice(prefix.length).replace(/^[\s,;:.\-–—]+/, "")
    return trimmed === "" ? full : trimmed
}

// Device label for the routing chip, matching the hardware device list.
function sinkLabel(sinkName, devices) {
    var wanted = text(sinkName)
    if (wanted === "")
        return ""
    var list = devices || []
    for (var i = 0; i < list.length; i += 1) {
        var device = list[i]
        if (device && text(device.name) === wanted)
            return text(device.description, wanted)
    }
    return wanted
}
