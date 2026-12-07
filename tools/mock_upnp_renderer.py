#!/usr/bin/env python3
"""Mock UPnP MediaRenderer for developing the control-point side of
foo_dms_browser without touching a real renderer on the LAN.

It answers AVTransport:1, RenderingControl:1 and ConnectionManager:1
SOAP actions and simulates a transport state machine with a virtual
playback clock. It plays no audio and never fetches the pushed URI.

Isolation: it binds 127.0.0.1 only and sends no SSDP, so no other
device on the network can see it. With --ssdp-port it also answers
M-SEARCH requests sent *unicast* to 127.0.0.1:<port> (no multicast
group is joined), so discovery code can be tested on loopback.

Endpoints:
    GET  /description.xml        device description (MediaRenderer:1)
    GET  /scpd/<Service>.xml     SCPD of each service
    POST /ctl/<Service>          SOAP control (AVTransport,
                                 RenderingControl, ConnectionManager)
    GET  /state                  JSON snapshot of the simulated state,
                                 for tests and manual inspection

Simulated behavior (UPnP AV spec; the real foo_upnp renderer is not
verified yet, see the quirk flags below to imitate deviations):
    - Play from STOPPED / PAUSED_PLAYBACK goes through TRANSITIONING for
      --transition-delay seconds, then PLAYING.
    - Track length comes from the duration="H:MM:SS" attribute of <res>
      in the pushed DIDL-Lite metadata; without it, --track-seconds.
    - At end of track: if SetNextAVTransportURI was given, the renderer
      advances to it gaplessly (stays PLAYING, no TRANSITIONING);
      otherwise it stops and rewinds to 0.
    - Next advances to the next URI (711 when none); Previous restarts
      the current track.
    - Seek supports REL_TIME and ABS_TIME (H:MM:SS[.fff]); other units
      fault 710.
    - InstanceID other than 0 faults 718; unknown actions fault 401;
      bad arguments fault 402; Play with no URI faults 701.

Quirk flags for error-path testing:
    --reject ACTION        fault 401 for ACTION (repeatable), e.g. to
                           simulate a renderer without
                           SetNextAVTransportURI
    --require-metadata     SetAVTransportURI with empty
                           CurrentURIMetaData faults 402
    --sink PROTOCOLINFO    override the GetProtocolInfo Sink list
                           (comma-separated, as on the wire)

Usage:
    python3 tools/mock_upnp_renderer.py [--port 18400] [options]
"""

import argparse
import json
import re
import sys
import threading
import time
import xml.etree.ElementTree as ET
import xml.sax.saxutils as sax
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

AVT = "urn:schemas-upnp-org:service:AVTransport:1"
RCS = "urn:schemas-upnp-org:service:RenderingControl:1"
CMS = "urn:schemas-upnp-org:service:ConnectionManager:1"
SOAP_ENV = "http://schemas.xmlsoap.org/soap/envelope/"

DEFAULT_SINK = ",".join([
    "http-get:*:audio/flac:*",
    "http-get:*:audio/x-flac:*",
    "http-get:*:audio/mpeg:*",
    "http-get:*:audio/wav:*",
    "http-get:*:audio/x-wav:*",
    "http-get:*:audio/L16:*",
    "http-get:*:audio/mp4:*",
    "http-get:*:audio/aac:*",
    "http-get:*:audio/ogg:*",
])

SERVICES = {
    # path name -> (serviceType, serviceId, actions)
    "AVTransport": (AVT, "urn:upnp-org:serviceId:AVTransport", [
        "SetAVTransportURI", "SetNextAVTransportURI", "GetMediaInfo",
        "GetTransportInfo", "GetPositionInfo", "GetDeviceCapabilities",
        "GetTransportSettings", "GetCurrentTransportActions", "Stop",
        "Play", "Pause", "Seek", "Next", "Previous",
    ]),
    "RenderingControl": (RCS, "urn:upnp-org:serviceId:RenderingControl", [
        "ListPresets", "SelectPreset", "GetMute", "SetMute", "GetVolume",
        "SetVolume",
    ]),
    "ConnectionManager": (CMS, "urn:upnp-org:serviceId:ConnectionManager", [
        "GetProtocolInfo", "GetCurrentConnectionIDs",
        "GetCurrentConnectionInfo",
    ]),
}

FAULT_TEXT = {
    401: "Invalid Action",
    402: "Invalid Args",
    701: "Transition not available",
    710: "Seek mode not supported",
    711: "Illegal seek target",
    718: "Invalid InstanceID",
}


class UpnpFault(Exception):
    def __init__(self, code, text=None):
        super().__init__(code)
        self.code = code
        self.text = text or FAULT_TEXT.get(code, "Action Failed")


# ---------------------------------------------------------------- time

def parse_hms(value):
    """'H:MM:SS[.fff]' -> seconds (float). Raises ValueError."""
    match = re.fullmatch(r"\s*(\d+):([0-5]?\d):([0-5]?\d(?:\.\d+)?)\s*", value or "")
    if not match:
        raise ValueError(value)
    h, m, s = match.groups()
    return int(h) * 3600 + int(m) * 60 + float(s)


def format_hms(seconds):
    seconds = max(0, int(seconds))
    return f"{seconds // 3600}:{seconds % 3600 // 60:02d}:{seconds % 60:02d}"


def duration_from_didl(metadata):
    """duration attribute of the first <res> in DIDL-Lite, or None.
    Parsed as XML so quoting style and namespace prefixes don't matter."""
    if not metadata:
        return None
    try:
        root = ET.fromstring(metadata)
    except ET.ParseError:
        return None
    for element in root.iter():
        if element.tag.split("}", 1)[-1] == "res" and "duration" in element.attrib:
            try:
                return parse_hms(element.attrib["duration"])
            except ValueError:
                return None
    return None


# --------------------------------------------------------------- state

class Track:
    def __init__(self, uri, metadata, default_seconds):
        self.uri = uri
        self.metadata = metadata
        self.duration = duration_from_didl(metadata) or default_seconds


class Renderer:
    """Transport state machine with a virtual clock. All public methods
    take the lock; the ticker thread drives TRANSITIONING -> PLAYING
    and end-of-track handling."""

    def __init__(self, opts):
        self.opts = opts
        self.lock = threading.Lock()
        self.current = None       # Track
        self.next = None          # Track
        self.state = "NO_MEDIA_PRESENT"
        self.status = "OK"
        self.track_number = 0     # 1 while a URI is loaded
        self.position = 0.0       # seconds, valid when not PLAYING
        self.play_started = 0.0   # monotonic time PLAYING began
        self.play_base = 0.0      # position when PLAYING began
        self.transition_until = 0.0
        self.volume = 50
        self.mute = False
        self.events = []          # (monotonic, description) for /state

    # -- helpers (lock held) --

    def _now_position(self):
        if self.state == "PLAYING":
            return min(self.play_base + time.monotonic() - self.play_started,
                       self.current.duration)
        return self.position

    def _set_state(self, state):
        if state == "PLAYING":
            self.play_started = time.monotonic()
            self.play_base = self.position
        elif self.state == "PLAYING":
            self.position = self._now_position()
        self.state = state
        self.events.append((round(time.monotonic(), 3), state))
        del self.events[:-50]

    def _load(self, track):
        self.current = track
        self.position = 0.0
        self.play_base = 0.0
        self.play_started = time.monotonic()
        self.track_number = 1

    def _begin_play(self):
        delay = self.opts.transition_delay
        if delay > 0:
            self.transition_until = time.monotonic() + delay
            self._set_state("TRANSITIONING")
        else:
            self._set_state("PLAYING")

    def _advance(self, gapless=False):
        """Move to the queued next track; False when there is none.
        gapless: natural end of track; playback continues in PLAYING
        without the TRANSITIONING delay a Play or Next goes through."""
        if self.next is None:
            return False
        was_active = self.state in ("PLAYING", "TRANSITIONING")
        self._load(self.next)
        self.next = None
        if was_active and gapless and self.state == "PLAYING":
            self.play_started = time.monotonic()
            self.play_base = 0.0
            self.events.append((round(time.monotonic(), 3), "PLAYING (advanced)"))
            del self.events[:-50]
        elif was_active:
            self._begin_play()
        else:
            self._set_state("STOPPED")
        return True

    # -- ticker --

    def tick(self):
        with self.lock:
            now = time.monotonic()
            if self.state == "TRANSITIONING" and now >= self.transition_until:
                self._set_state("PLAYING")
            elif self.state == "PLAYING" and \
                    self._now_position() >= self.current.duration:
                if not self._advance(gapless=True):
                    self._set_state("STOPPED")
                    self.position = 0.0

    # -- AVTransport --

    def set_uri(self, uri, metadata, is_next):
        if not uri and not is_next:
            raise UpnpFault(402, "CurrentURI is empty")
        if self.opts.require_metadata and not metadata:
            raise UpnpFault(402, "metadata required")
        track = Track(uri, metadata, self.opts.track_seconds) if uri else None
        with self.lock:
            if is_next:
                self.next = track
                return
            was_playing = self.state in ("PLAYING", "TRANSITIONING")
            self._load(track)
            if was_playing:
                # Spec: a playing renderer switches to the new URI.
                self._begin_play()
            else:
                self._set_state("STOPPED")

    def play(self):
        with self.lock:
            if self.current is None:
                raise UpnpFault(701)
            if self.state in ("STOPPED", "PAUSED_PLAYBACK"):
                self._begin_play()

    def pause(self):
        with self.lock:
            if self.state not in ("PLAYING", "TRANSITIONING"):
                raise UpnpFault(701)
            self._set_state("PAUSED_PLAYBACK")

    def stop(self):
        with self.lock:
            if self.current is None:
                raise UpnpFault(701)
            self._set_state("STOPPED")
            self.position = 0.0

    def seek(self, unit, target):
        if unit not in ("REL_TIME", "ABS_TIME"):
            raise UpnpFault(710)
        try:
            seconds = parse_hms(target)
        except ValueError:
            raise UpnpFault(711)
        with self.lock:
            if self.current is None:
                raise UpnpFault(701)
            if seconds > self.current.duration:
                raise UpnpFault(711)
            if self.state == "PLAYING":
                self.play_base = seconds
                self.play_started = time.monotonic()
            self.position = seconds

    def next_track(self):
        with self.lock:
            if not self._advance():
                raise UpnpFault(711)

    def previous_track(self):
        with self.lock:
            if self.current is None:
                raise UpnpFault(701)
            self.position = 0.0
            self.play_base = 0.0
            self.play_started = time.monotonic()

    # -- snapshots --

    def snapshot(self):
        with self.lock:
            cur, nxt = self.current, self.next
            return {
                "TransportState": self.state,
                "TransportStatus": self.status,
                "Track": self.track_number,
                "CurrentURI": cur.uri if cur else "",
                "CurrentURIMetaData": cur.metadata if cur else "",
                "NextURI": nxt.uri if nxt else "",
                "NextURIMetaData": nxt.metadata if nxt else "",
                "Duration": cur.duration if cur else 0,
                "Position": self._now_position() if cur else 0,
                "Volume": self.volume,
                "Mute": self.mute,
                "Events": list(self.events),
            }


# ------------------------------------------------------------- actions

def require_instance(args):
    if args.get("InstanceID", "0").strip() != "0":
        raise UpnpFault(718)


def actions_for_state(state):
    return {
        "NO_MEDIA_PRESENT": "",
        "STOPPED": "Play,Seek,Next,Previous",
        "TRANSITIONING": "Stop,Pause",
        "PLAYING": "Stop,Pause,Seek,Next,Previous",
        "PAUSED_PLAYBACK": "Play,Stop,Seek,Next,Previous",
    }.get(state, "")


def handle_avtransport(r, action, args):
    require_instance(args)
    if action == "SetAVTransportURI":
        r.set_uri(args.get("CurrentURI", ""), args.get("CurrentURIMetaData", ""), False)
        return {}
    if action == "SetNextAVTransportURI":
        r.set_uri(args.get("NextURI", ""), args.get("NextURIMetaData", ""), True)
        return {}
    if action == "Play":
        if args.get("Speed", "1") != "1":
            raise UpnpFault(402, "only Speed 1 is supported")
        r.play()
        return {}
    if action == "Pause":
        r.pause()
        return {}
    if action == "Stop":
        r.stop()
        return {}
    if action == "Seek":
        r.seek(args.get("Unit", ""), args.get("Target", ""))
        return {}
    if action == "Next":
        r.next_track()
        return {}
    if action == "Previous":
        r.previous_track()
        return {}

    s = r.snapshot()
    if action == "GetTransportInfo":
        return {"CurrentTransportState": s["TransportState"],
                "CurrentTransportStatus": s["TransportStatus"],
                "CurrentSpeed": "1"}
    if action == "GetPositionInfo":
        loaded = bool(s["CurrentURI"])
        rel = format_hms(s["Position"]) if loaded else "0:00:00"
        return {"Track": str(s["Track"]),
                "TrackDuration": format_hms(s["Duration"]) if loaded else "0:00:00",
                "TrackMetaData": s["CurrentURIMetaData"],
                "TrackURI": s["CurrentURI"],
                "RelTime": rel, "AbsTime": rel,
                "RelCount": "2147483647", "AbsCount": "2147483647"}
    if action == "GetMediaInfo":
        loaded = bool(s["CurrentURI"])
        return {"NrTracks": "1" if loaded else "0",
                "MediaDuration": format_hms(s["Duration"]) if loaded else "0:00:00",
                "CurrentURI": s["CurrentURI"],
                "CurrentURIMetaData": s["CurrentURIMetaData"],
                "NextURI": s["NextURI"],
                "NextURIMetaData": s["NextURIMetaData"],
                "PlayMedium": "NETWORK" if loaded else "NONE",
                "RecordMedium": "NOT_IMPLEMENTED",
                "WriteStatus": "NOT_IMPLEMENTED"}
    if action == "GetDeviceCapabilities":
        return {"PlayMedia": "NETWORK", "RecMedia": "NOT_IMPLEMENTED",
                "RecQualityModes": "NOT_IMPLEMENTED"}
    if action == "GetTransportSettings":
        return {"PlayMode": "NORMAL", "RecQualityMode": "NOT_IMPLEMENTED"}
    if action == "GetCurrentTransportActions":
        return {"Actions": actions_for_state(s["TransportState"])}
    raise UpnpFault(401)


def handle_rendering(r, action, args):
    require_instance(args)
    if action in ("GetVolume", "SetVolume", "GetMute", "SetMute") and \
            args.get("Channel", "Master") != "Master":
        raise UpnpFault(402, "only the Master channel exists")
    if action == "GetVolume":
        with r.lock:
            return {"CurrentVolume": str(r.volume)}
    if action == "SetVolume":
        try:
            volume = int(args.get("DesiredVolume", ""))
        except ValueError:
            raise UpnpFault(402)
        if not 0 <= volume <= 100:
            raise UpnpFault(402, "DesiredVolume must be 0-100")
        with r.lock:
            r.volume = volume
        return {}
    if action == "GetMute":
        with r.lock:
            return {"CurrentMute": "1" if r.mute else "0"}
    if action == "SetMute":
        value = args.get("DesiredMute", "").strip().lower()
        if value not in ("0", "1", "true", "false", "yes", "no"):
            raise UpnpFault(402)
        with r.lock:
            r.mute = value in ("1", "true", "yes")
        return {}
    if action == "ListPresets":
        return {"CurrentPresetNameList": "FactoryDefaults"}
    if action == "SelectPreset":
        if args.get("PresetName") != "FactoryDefaults":
            raise UpnpFault(402)
        with r.lock:
            r.volume, r.mute = 50, False
        return {}
    raise UpnpFault(401)


def handle_connection(r, action, args):
    if action == "GetProtocolInfo":
        return {"Source": "", "Sink": r.opts.sink}
    if action == "GetCurrentConnectionIDs":
        return {"ConnectionIDs": "0"}
    if action == "GetCurrentConnectionInfo":
        if args.get("ConnectionID", "0").strip() != "0":
            raise UpnpFault(706, "Invalid connection reference")
        return {"RcsID": "0", "AVTransportID": "0", "ProtocolInfo": "",
                "PeerConnectionManager": "", "PeerConnectionID": "-1",
                "Direction": "Input", "Status": "OK"}
    raise UpnpFault(401)


HANDLERS = {
    "AVTransport": handle_avtransport,
    "RenderingControl": handle_rendering,
    "ConnectionManager": handle_connection,
}


# ---------------------------------------------------------------- SOAP

def parse_soap(body):
    """-> (action name, {arg: text}). Raises UpnpFault(401) when the
    envelope has no action element."""
    try:
        root = ET.fromstring(body)
    except ET.ParseError:
        raise UpnpFault(401, "malformed SOAP envelope")
    soap_body = root.find(f"{{{SOAP_ENV}}}Body")
    if soap_body is None or len(soap_body) == 0:
        raise UpnpFault(401, "SOAP Body has no action")
    action_el = soap_body[0]
    action = action_el.tag.split("}", 1)[-1]
    args = {child.tag.split("}", 1)[-1]: (child.text or "") for child in action_el}
    return action, args


def soap_response(service_type, action, values):
    out = "".join(f"<{k}>{sax.escape(v)}</{k}>" for k, v in values.items())
    return (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        f'<s:Envelope xmlns:s="{SOAP_ENV}" '
        's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/">'
        f'<s:Body><u:{action}Response xmlns:u="{service_type}">{out}'
        f"</u:{action}Response></s:Body></s:Envelope>"
    )


def soap_fault(code, text):
    return (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        f'<s:Envelope xmlns:s="{SOAP_ENV}" '
        's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/">'
        "<s:Body><s:Fault><faultcode>s:Client</faultcode>"
        "<faultstring>UPnPError</faultstring><detail>"
        '<UPnPError xmlns="urn:schemas-upnp-org:control-1-0">'
        f"<errorCode>{code}</errorCode>"
        f"<errorDescription>{sax.escape(text)}</errorDescription>"
        "</UPnPError></detail></s:Fault></s:Body></s:Envelope>"
    )


def device_description():
    services = "".join(
        "<service>"
        f"<serviceType>{stype}</serviceType><serviceId>{sid}</serviceId>"
        f"<SCPDURL>/scpd/{name}.xml</SCPDURL>"
        f"<controlURL>/ctl/{name}</controlURL>"
        f"<eventSubURL>/evt/{name}</eventSubURL>"
        "</service>"
        for name, (stype, sid, _) in SERVICES.items()
    )
    return (
        '<?xml version="1.0"?>\n'
        '<root xmlns="urn:schemas-upnp-org:device-1-0">'
        "<specVersion><major>1</major><minor>0</minor></specVersion>"
        "<device>"
        "<deviceType>urn:schemas-upnp-org:device:MediaRenderer:1</deviceType>"
        "<friendlyName>Mock UPnP Renderer</friendlyName>"
        "<manufacturer>foo_dms_browser_mac test tools</manufacturer>"
        "<modelName>mock_upnp_renderer.py</modelName>"
        "<UDN>uuid:00000000-mock-0000-0000-00000000rend</UDN>"
        f"<serviceList>{services}</serviceList>"
        "</device></root>"
    )


def scpd(name):
    """Action list only: enough for a control point that checks which
    actions exist. Argument lists are omitted on purpose."""
    actions = "".join(f"<action><name>{a}</name></action>"
                      for a in SERVICES[name][2])
    return (
        '<?xml version="1.0"?>\n'
        '<scpd xmlns="urn:schemas-upnp-org:service-1-0">'
        "<specVersion><major>1</major><minor>0</minor></specVersion>"
        f"<actionList>{actions}</actionList><serviceStateTable/></scpd>"
    )


# ---------------------------------------------------------------- HTTP

def make_handler(renderer, rejected):
    class Handler(BaseHTTPRequestHandler):
        def _send(self, status, body, content_type='text/xml; charset="utf-8"'):
            data = body.encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("EXT", "")
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            match = re.fullmatch(r"/scpd/(\w+)\.xml", self.path)
            if self.path == "/description.xml":
                self._send(200, device_description())
            elif match and match.group(1) in SERVICES:
                self._send(200, scpd(match.group(1)))
            elif self.path == "/state":
                self._send(200, json.dumps(renderer.snapshot(), ensure_ascii=False,
                                           indent=2), "application/json")
            else:
                self._send(404, "Not Found", "text/plain")

        def do_POST(self):
            match = re.fullmatch(r"/ctl/(\w+)", self.path)
            if not match or match.group(1) not in SERVICES:
                self._send(404, "Not Found", "text/plain")
                return
            name = match.group(1)
            service_type = SERVICES[name][0]
            length = int(self.headers.get("Content-Length", 0))
            body = self.rfile.read(length)
            try:
                action, args = parse_soap(body)
                header = self.headers.get("SOAPAction", "").strip('"')
                if header and header != f"{service_type}#{action}":
                    raise UpnpFault(401, f"SOAPAction header {header!r} "
                                         f"does not match {action}")
                if action in rejected:
                    raise UpnpFault(401, f"{action} rejected (--reject)")
                values = HANDLERS[name](renderer, action, args)
            except UpnpFault as fault:
                self.log_message("%s fault %d %s", name, fault.code, fault.text)
                self._send(500, soap_fault(fault.code, fault.text))
                return
            self.log_message("%s %s %s", name, action,
                             {k: v[:60] for k, v in args.items()})
            self._send(200, soap_response(service_type, action, values))

        def log_message(self, fmt, *args):
            print("[mock-renderer] " + fmt % args, file=sys.stderr)

    return Handler


def ssdp_responder(ssdp_port, http_port):
    """Answers M-SEARCH datagrams sent to 127.0.0.1:ssdp_port whose ST
    matches this device (ssdp:all, upnp:rootdevice, MediaRenderer:1, the
    UDN or one of the service types)."""
    import socket
    udn = "uuid:00000000-mock-0000-0000-00000000rend"
    targets = ["upnp:rootdevice", udn,
               "urn:schemas-upnp-org:device:MediaRenderer:1"] + \
        [stype for stype, _, _ in SERVICES.values()]
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", ssdp_port))
    while True:
        data, peer = sock.recvfrom(4096)
        text = data.decode("utf-8", "replace")
        if not text.startswith("M-SEARCH"):
            continue
        st = ""
        for line in text.split("\r\n"):
            if line.lower().startswith("st:"):
                st = line[3:].strip()
        answer = targets if st == "ssdp:all" else [st] if st in targets else []
        for target in answer:
            usn = udn if target == udn else f"{udn}::{target}"
            reply = ("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\n"
                     f"LOCATION: http://127.0.0.1:{http_port}/description.xml\r\n"
                     "SERVER: mock_upnp_renderer.py UPnP/1.0\r\n"
                     f"ST: {target}\r\nUSN: {usn}\r\n\r\n")
            sock.sendto(reply.encode("utf-8"), peer)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--port", type=int, default=18400)
    parser.add_argument("--track-seconds", type=float, default=30.0,
                        help="track length when the metadata has no duration")
    parser.add_argument("--transition-delay", type=float, default=0.5,
                        help="seconds spent in TRANSITIONING before PLAYING")
    parser.add_argument("--reject", action="append", default=[],
                        metavar="ACTION", help="fault 401 for this action")
    parser.add_argument("--require-metadata", action="store_true")
    parser.add_argument("--sink", default=DEFAULT_SINK)
    parser.add_argument("--ssdp-port", type=int, default=0,
                        help="answer unicast M-SEARCH on 127.0.0.1:PORT")
    opts = parser.parse_args()

    renderer = Renderer(opts)

    def ticker():
        while True:
            renderer.tick()
            time.sleep(0.05)

    threading.Thread(target=ticker, daemon=True).start()
    if opts.ssdp_port:
        threading.Thread(target=ssdp_responder, args=(opts.ssdp_port, opts.port),
                         daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", opts.port),
                                 make_handler(renderer, set(opts.reject)))
    print(f"[mock-renderer] serving on http://127.0.0.1:{opts.port}/description.xml",
          file=sys.stderr)
    server.serve_forever()


if __name__ == "__main__":
    main()
