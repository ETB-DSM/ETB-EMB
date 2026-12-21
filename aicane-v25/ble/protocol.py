"""Single-peer control. No network credentials or user data."""
import secrets
import time

COMMANDS = {"LEFT", "RIGHT", "STRAIGHT", "PREP_LEFT", "PREP_RIGHT", "STOP"}

class Session:
    def __init__(self, send, show, clock=time.monotonic, *, paired_pin=None, connected_session=False):
        self.connected_session = connected_session
        self.paired_pin = paired_pin
        self.send, self.show, self.clock = send, show, clock
        self.owner = None
        self.next_try = self.next_move = 0
        self.until = 0
        self.rotate()

    def rotate(self):
        self.pin = self.paired_pin or f"{secrets.randbelow(100000000):08d}"
        self.show(self.pin)

    def disconnect(self, peer):
        if self.owner and peer == self.owner:
            self.owner = None
            self.send("STOP")
            self.rotate()

    def resume(self,peer):
        if not peer or self.owner:
            raise ValueError("LOCKED")
        self.send("PING")
        self.owner = peer
        self.pin = None
        self.until = float("inf") if self.connected_session else self.clock()+300

    def tick(self):
        if self.owner:
            if self.clock() >= self.until:
                self.disconnect(self.owner)
            else:
                self.send("PING")

    def write(self, peer, value, offset=0):
        if not peer or offset or not 1 <= len(value) <= 20:
            raise ValueError("FRAME")
        cmd = bytes(value).decode("ascii").strip()
        now = self.clock()
        if not self.owner:
            if now < self.next_try or not secrets.compare_digest(cmd, self.pin):
                self.next_try = now + 1
                raise ValueError("PIN")
            self.resume(peer)
            return "READY"
        if self.owner != peer or now >= self.until:
            raise ValueError("LOCKED")
        if cmd not in COMMANDS:
            raise ValueError("COMMAND")
        if cmd != "STOP" and now < self.next_move:
            raise ValueError("WAIT")
        self.next_move = now + 0.45
        self.until = float("inf") if self.connected_session else now + 300
        self.send(cmd)
        return "STOPPED" if cmd == "STOP" else "SENT"
