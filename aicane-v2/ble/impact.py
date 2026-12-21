"""Forward real cane-motion events only, with status-frame recovery."""
import json
import secrets
import time

class Alert:
    def __init__(self,clock=time.monotonic):
        self.clock=clock
        self.changed=lambda value: None
        self.cooldown=0
        self.reset()

    def reset(self):
        self.start=self.clock()
        self.latest=self.start-1
        self.until=0
        self.value=b"IDLE"

    def ingest(self,packet):
        if not packet.startswith((b"I:",b"S:")):
            return
        try:
            obj=json.loads(packet[2:])
            if packet[:1]==b"S" and obj.get("caneImpact") is not True:
                return
            at=float(obj["impactAt"])
        except (ValueError, KeyError, TypeError, AttributeError, OverflowError):
            return
        now=self.clock()
        if not (max(self.start,now-5) <= at <= now and at>self.latest):
            return
        self.latest=at
        if now < self.cooldown:
            print("SOS repeated impact suppressed",flush=True)
            return
        self.cooldown=now+60
        self.until=at+25
        self.value=b"FALL:"+secrets.token_hex(6).encode("ascii")
        print("SOS cane impact detected; phone confirmation pending",flush=True)
        self.changed(self.value)

    def read(self):
        return self.value if self.clock()<self.until else b"IDLE"
