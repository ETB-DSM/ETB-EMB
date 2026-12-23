"""Session-local sign recognition. Only authenticated, encrypted 004 reads carry text."""
import json
import re
import time
import unicodedata
from telemetry import encode


def normalize(s):
    return re.sub(r"[^\uac00-\ud7a3a-z0-9]", "", unicodedata.normalize("NFKC", s).lower())


class SignScan:
    def __init__(self, clock=time.monotonic):
        self.clock = clock
        self.next_start = 0
        self.clear()

    def clear(self):
        self.id = None
        self.start = self.last = 0
        self.seq = self.good = 0
        self.previous = ""
        self.frame = self.frozen = None

    def expire(self):
        if self.id and self.clock() - self.start >= 30:
            self.clear()

    def command(self, session, peer, raw, offset, enabled):
        self.expire()
        now = self.clock()
        if not peer or peer != session.owner or now >= session.until or offset:
            raise ValueError("LOCKED")
        if raw == b"OCR_OFF":
            self.clear()
            session.send("OCR_OFF")
            return
        if not re.fullmatch(rb"(OCR|HIT):[0-9a-f]{8}", raw):
            raise ValueError("FRAME")
        cmd = raw.decode("ascii")
        request = cmd[4:]
        if cmd.startswith("HIT:"):
            if self.id != request or self.good < 2 or now-self.last >= 10:
                raise ValueError("NO_MATCH_DATA")
            session.send(cmd)
            self.clear()
            return
        if not enabled:
            raise ValueError("DISABLED")
        if self.id == request:
            return  # idempotent retry, never prolong a scan
        if now < self.next_start:
            raise ValueError("WAIT")
        session.send("PING")  # STOP may have just cleared the heartbeat
        session.send(cmd)
        self.clear()
        self.id, self.start, self.next_start = request, now, now+1

    def incoming(self, packet):
        self.expire()
        if not self.id:
            return
        try:
            obj = json.loads(packet[2:])
            at = float(obj["at"])
            confidence = float(obj["confidence"])
            text = obj["text"]
            if (obj.get("id") != self.id or not self.start <= at <= self.clock()
                    or at <= self.last or self.clock()-at >= 10
                    or not isinstance(text, str) or not 0 <= confidence <= 1):
                return
            text.encode("utf8")
        except (KeyError, TypeError, ValueError, OverflowError):
            return
        state = "error" if obj.get("error") else ("result" if text.strip() else "empty")
        self.seq += 1
        self.frame = dict(id=self.id, seq=self.seq, state=state,
                          text=text if state=="result" else "",
                          confidence=confidence,
                          truncated=bool(obj.get("truncated")))
        while len(encode(self.frame)) > 500:
            self.frame["text"] = self.frame["text"][:-1]
            self.frame["truncated"] = True
        if at-self.last >= 10:
            self.good = 0
        valid = state=="result" and confidence >= 0.80 and not self.frame["truncated"]
        key = normalize(text) if valid else ""
        if key != self.previous:
            self.good = 0
        self.good = self.good + 1 if len(key) >= 2 else 0
        self.previous = key
        self.last = at

    def read(self, offset):
        self.expire()
        now = self.clock()
        if offset == 0:
            if not self.id:
                frame = dict(state="idle")
            elif self.frame is None:
                frame = dict(id=self.id, state="waiting")
            elif now-self.last >= 10:
                frame = dict(id=self.id, state="stale")
            else:
                frame = self.frame
            self.frozen = now, encode(frame)
        if not self.frozen:
            raise ValueError("offset")
        start, data = self.frozen
        if now-start > 3 or not 0 <= offset <= len(data):
            raise ValueError("offset")
        return data[offset:]
