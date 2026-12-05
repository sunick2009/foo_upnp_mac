#!/usr/bin/env python3
"""End-to-end check of tools/mock_upnp_renderer.py: drives it over real
HTTP/SOAP the way a control point would and asserts the simulated
transport behavior. Guards the mock so the C++ control point can rely
on it as a test double.

Usage: run_renderer_e2e.py <path-to-mock_upnp_renderer.py>
Exits nonzero on the first failed assertion.
"""

import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
import xml.sax.saxutils as sax

PORT = int(os.environ.get("E2E_RENDERER_PORT", "18499"))
BASE = f"http://127.0.0.1:{PORT}"
AVT = "urn:schemas-upnp-org:service:AVTransport:1"
RCS = "urn:schemas-upnp-org:service:RenderingControl:1"
CMS = "urn:schemas-upnp-org:service:ConnectionManager:1"

DIDL = (
    '<DIDL-Lite xmlns="urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/"'
    ' xmlns:dc="http://purl.org/dc/elements/1.1/"'
    ' xmlns:upnp="urn:schemas-upnp-org:metadata-1-0/upnp/">'
    '<item id="t{n}" parentID="0" restricted="1"><dc:title>曲目 {n}</dc:title>'
    "<upnp:class>object.item.audioItem.musicTrack</upnp:class>"
    '<res protocolInfo="http-get:*:audio/wav:*" duration="0:00:0{secs}.000">'
    "http://127.0.0.1:18200/media/t{n}.wav</res></item></DIDL-Lite>"
)


def fail(msg):
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def check(cond, msg):
    if not cond:
        fail(msg)


def soap(service, stype, action, **args):
    """-> (http status, {out arg: text}) or (500, {"errorCode": n})."""
    body = "".join(f"<{k}>{sax.escape(str(v))}</{k}>" for k, v in args.items())
    envelope = (
        '<?xml version="1.0" encoding="utf-8"?>'
        '<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/"'
        ' s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/">'
        f'<s:Body><u:{action} xmlns:u="{stype}">{body}</u:{action}>'
        "</s:Body></s:Envelope>"
    ).encode("utf-8")
    req = urllib.request.Request(
        f"{BASE}/ctl/{service}", data=envelope, method="POST",
        headers={"Content-Type": 'text/xml; charset="utf-8"',
                 "SOAPAction": f'"{stype}#{action}"'})
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            text = resp.read().decode("utf-8")
            status = resp.status
    except urllib.error.HTTPError as err:
        text = err.read().decode("utf-8")
        code = re.search(r"<errorCode>(\d+)</errorCode>", text)
        return err.code, {"errorCode": int(code.group(1)) if code else None}
    inner = re.search(rf"<u:{action}Response[^>]*>(.*)</u:{action}Response>", text, re.S)
    values = dict(re.findall(r"<(\w+)>([^<]*)</\1>", inner.group(1))) if inner else {}
    return status, {k: sax.unescape(v) for k, v in values.items()}


def avt(action, **args):
    return soap("AVTransport", AVT, action, InstanceID=0, **args)


def state():
    return avt("GetTransportInfo")[1]["CurrentTransportState"]


def wait_state(expected, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if state() == expected:
            return
        time.sleep(0.05)
    fail(f"transport state never became {expected} (now {state()})")


def expect_fault(result, code, what):
    status, values = result
    check(status == 500 and values.get("errorCode") == code,
          f"{what}: expected fault {code}, got {status} {values}")


def main():
    mock = sys.argv[1]
    proc = subprocess.Popen(
        [sys.executable, mock, "--port", str(PORT), "--transition-delay", "0.2",
         "--track-seconds", "3"],
        stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                urllib.request.urlopen(f"{BASE}/description.xml", timeout=1)
                break
            except OSError:
                time.sleep(0.1)
        else:
            fail("mock renderer did not start")
        run()
    finally:
        proc.terminate()
        proc.wait(timeout=5)
    print("PASS: all renderer e2e assertions")


def run():
    print("--- description and SCPD ---")
    desc = urllib.request.urlopen(f"{BASE}/description.xml").read().decode()
    check("device:MediaRenderer:1" in desc, "description is not a MediaRenderer")
    for svc in ("AVTransport", "RenderingControl", "ConnectionManager"):
        check(f"<controlURL>/ctl/{svc}</controlURL>" in desc, f"missing {svc}")
    avt_scpd = urllib.request.urlopen(f"{BASE}/scpd/AVTransport.xml").read().decode()
    check("<name>SetNextAVTransportURI</name>" in avt_scpd, "SCPD lacks SetNext")

    print("--- initial state and empty transport ---")
    check(state() == "NO_MEDIA_PRESENT", "initial state is not NO_MEDIA_PRESENT")
    expect_fault(avt("Play", Speed=1), 701, "Play without URI")

    print("--- set URI, play through TRANSITIONING ---")
    status, _ = avt("SetAVTransportURI", CurrentURI="http://x/t1.wav",
                    CurrentURIMetaData=DIDL.format(n=1, secs=2))
    check(status == 200, "SetAVTransportURI failed")
    check(state() == "STOPPED", "state after SetAVTransportURI is not STOPPED")
    avt("Play", Speed=1)
    check(state() == "TRANSITIONING", "Play did not enter TRANSITIONING")
    wait_state("PLAYING")
    pos = avt("GetPositionInfo")[1]
    check(pos["TrackDuration"] == "0:00:02", f"duration from DIDL not used: {pos}")
    check(pos["TrackURI"] == "http://x/t1.wav", "TrackURI mismatch")
    check("曲目 1" in pos["TrackMetaData"], "TrackMetaData lost unicode title")

    print("--- pause / resume / seek ---")
    avt("Pause")
    check(state() == "PAUSED_PLAYBACK", "Pause failed")
    check(avt("Seek", Unit="REL_TIME", Target="0:00:01")[0] == 200, "Seek failed")
    check(avt("GetPositionInfo")[1]["RelTime"] == "0:00:01", "Seek position wrong")
    expect_fault(avt("Seek", Unit="TRACK_NR", Target="1"), 710, "unsupported seek unit")
    expect_fault(avt("Seek", Unit="REL_TIME", Target="0:09:00"), 711, "seek past end")
    avt("Play", Speed=1)
    wait_state("PLAYING")

    print("--- gapless advance via SetNextAVTransportURI ---")
    # Single quotes and a prefixed DIDL namespace: duration must still be read.
    prefixed = ("<d:DIDL-Lite xmlns:d='urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/'>"
                "<d:item id='t2' parentID='0' restricted='1'>"
                "<d:res protocolInfo='http-get:*:audio/wav:*' duration='0:00:01'>"
                "http://x/t2.wav</d:res></d:item></d:DIDL-Lite>")
    avt("SetNextAVTransportURI", NextURI="http://x/t2.wav", NextURIMetaData=prefixed)
    check(avt("GetMediaInfo")[1]["NextURI"] == "http://x/t2.wav", "NextURI not stored")
    end = time.time() + 5
    while time.time() < end and \
            avt("GetPositionInfo")[1]["TrackURI"] != "http://x/t2.wav":
        time.sleep(0.05)
    check(avt("GetPositionInfo")[1]["TrackURI"] == "http://x/t2.wav",
          "renderer did not advance to the next URI")
    check(avt("GetMediaInfo")[1]["NextURI"] == "", "NextURI not consumed")
    check(avt("GetPositionInfo")[1]["TrackDuration"] == "0:00:01",
          "duration not read from prefixed / single-quoted DIDL")
    snap = json.loads(urllib.request.urlopen(f"{BASE}/state").read())
    check(snap["TransportState"] == "PLAYING", f"advance left PLAYING: {snap['TransportState']}")
    labels = [label for _, label in snap["Events"]]
    after = labels[labels.index("PLAYING (advanced)") + 1:] if "PLAYING (advanced)" in labels else None
    check(after is not None and "TRANSITIONING" not in after[:1],
          f"gapless advance went through TRANSITIONING: {labels}")

    print("--- end of track without next -> STOPPED ---")
    wait_state("STOPPED", timeout=5)
    check(avt("GetPositionInfo")[1]["RelTime"] == "0:00:00", "not rewound after end")
    expect_fault(avt("Next"), 711, "Next without queued URI")

    print("--- stop, InstanceID, unknown action ---")
    avt("Play", Speed=1)
    wait_state("PLAYING")
    avt("Stop")
    check(state() == "STOPPED", "Stop failed")
    expect_fault(soap("AVTransport", AVT, "Play", InstanceID=3, Speed=1), 718,
                 "bad InstanceID")
    expect_fault(avt("Record"), 401, "unknown action")

    print("--- RenderingControl ---")
    rc = lambda a, **kw: soap("RenderingControl", RCS, a, InstanceID=0,
                              Channel="Master", **kw)
    check(rc("SetVolume", DesiredVolume=33)[0] == 200, "SetVolume failed")
    check(rc("GetVolume")[1]["CurrentVolume"] == "33", "GetVolume mismatch")
    expect_fault(rc("SetVolume", DesiredVolume=101), 402, "volume out of range")
    rc("SetMute", DesiredMute=1)
    check(rc("GetMute")[1]["CurrentMute"] == "1", "SetMute failed")

    print("--- ConnectionManager ---")
    sink = soap("ConnectionManager", CMS, "GetProtocolInfo")[1]["Sink"]
    check("http-get:*:audio/flac:*" in sink, f"Sink lacks flac: {sink}")

    print("--- /state JSON ---")
    snap = json.loads(urllib.request.urlopen(f"{BASE}/state").read())
    check(snap["Volume"] == 33 and snap["Mute"] is True, f"/state mismatch: {snap}")


if __name__ == "__main__":
    main()
