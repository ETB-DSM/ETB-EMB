"""Local enrollment requires an encrypted GATT operation, a stored BlueZ bond and a fresh code."""
import os
import re
from pathlib import Path

DEFAULT = Path("/etc/aicane-v25/phone")

class Binding:
    def __init__(self, mode, file=DEFAULT):
        self.mode = mode
        self.file = Path(file)
        self.identity = None
        if mode == "auto":
            self.identity = self.file.read_text(encoding="ascii").strip()
            if not self.valid(self.identity):
                raise ValueError("invalid phone registration")
        elif mode == "enroll":
            if self.file.exists():
                raise ValueError("phone already enrolled; use --auto")
        elif mode != "test":
            raise ValueError("unknown mode")

    @staticmethod
    def valid(address):
        return bool(re.fullmatch(r"(?:[0-9A-F]{2}:){5}[0-9A-F]{2}",address))

    def check(self, props):
        address = str(props.get("Address","")).upper()
        if not self.valid(address) or not all(props.get(k) for k in ("Connected","Paired","Bonded")):
            raise ValueError("BOND_REQUIRED")
        if self.identity and self.identity != address:
            raise ValueError("OTHER_PHONE")
        return address

    def register(self, address):
        if self.mode != "enroll" or self.identity or not self.valid(address):
            raise ValueError("ENROLLMENT_CLOSED")
        self.file.parent.mkdir(mode=0o700,parents=True,exist_ok=True)
        fd = os.open(self.file,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
        with os.fdopen(fd,"w",encoding="ascii") as f:
            f.write(address+"\n")
            f.flush()
            os.fsync(f.fileno())
        self.identity = address
