"""Bounded, read-only GATT snapshots. No location or identifiers on the wire."""
import json
import math
import time
from pathlib import Path

def capacity(path):
    if not path:
        return None
    try:
        source = Path(path)
        if not source.is_absolute() or not source.is_file():
            return None
        with source.open("rb") as f:
            digits = f.read(16).strip()
        return int(digits) if digits.isdigit() and int(digits)<=100 else None
    except (OSError,ValueError):
        return None

def encode(obj):
    return json.dumps(obj,ensure_ascii=False,separators=(",",":"),allow_nan=False).encode("utf8")

def ocr_frame(obj):
    text = str(obj["text"])
    confidence = float(obj["confidence"])
    if not math.isfinite(confidence) or not 0 <= confidence <= 1:
        raise ValueError("confidence")
    frame = {"confidence":round(confidence,3),"text":text,"truncated":False}
    while len(encode(frame)) > 500:
        frame["truncated"] = True
        frame["text"] = frame["text"][:-1]
    return frame

class Snapshots:
    def __init__(self, clock=time.monotonic, gauge=""):
        self.gauge = gauge
        self.clock = clock
        self.clear()

    def clear(self):
        self.since = self.clock()
        self.last = {}
        self.frozen = {}

    def incoming(self, packet):
        key = packet[:1]
        if key not in (b"S", b"O") or packet[1:2]!=b":":
            return False
        body = json.loads(packet[2:])
        at = float(body.pop("at"))
        now = self.clock()
        if not self.since <= at <= now:
            return True
        if key == b"O":
            body = ocr_frame(body)
        elif key == b"S":
            body["battery"] = capacity(self.gauge)
        if len(encode(body)) <= 500:
            self.last[key] = (at,encode(body))
        return True

    def read(self,key,offset):
        now = self.clock()
        if not offset:
            at,value = self.last.get(key,(None,None))
            if at is None:
                value = b'{"state":"waiting"}'
            elif now-at > (3 if key == b"S" else 15):
                value = b'{"state":"stale"}'
            self.frozen[key] = (now,value)
        if key not in self.frozen:
            raise ValueError("offset")
        start,value = self.frozen[key]
        if not 0 <= offset <= len(value) or now-start>3:
            raise ValueError("offset")
        return value[offset:]
