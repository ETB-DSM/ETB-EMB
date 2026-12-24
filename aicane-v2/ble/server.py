"""BlueZ external GATT server and private local channel to the C++ motor owner."""
import argparse
import sys
import json
import os
from binding import Binding, DEFAULT
from telemetry import Snapshots, capacity
from sign_scan import SignScan
import signal
import socket
import struct
import subprocess
import time
from pathlib import Path

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
from protocol import Session

BLUEZ = "org.bluez"
OM = "org.freedesktop.DBus.ObjectManager"
PROP = "org.freedesktop.DBus.Properties"
GM = BLUEZ + ".GattManager1"
AM = BLUEZ + ".LEAdvertisingManager1"
SVC = BLUEZ + ".GattService1"
CHAR = BLUEZ + ".GattCharacteristic1"
ADV = BLUEZ + ".LEAdvertisement1"
DEVICE = BLUEZ + ".Device1"
ROOT = "/org/etb/cane"
SERVICE = ROOT + "/service0"
UUID = "ac220001-b245-4530-9ca0-40b79f143002"
CONTROL = UUID.replace("0001-", "0002-")
BASE = Path(__file__).resolve().parent.parent

class Denied(dbus.DBusException):
    _dbus_error_name = "org.bluez.Error.NotPermitted"

class Properties(dbus.service.Object):
    def __init__(self, bus, path, iface, fields):
        super().__init__(bus, path)
        self.path = path
        self.iface, self.fields = iface, fields

    @dbus.service.method(PROP, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        if str(interface) != self.iface:
            raise Denied("interface")
        return self.fields

    @dbus.service.method(PROP, in_signature="ss", out_signature="v")
    def Get(self, interface, key):
        return self.GetAll(interface)[key]

class App(dbus.service.Object):
    def __init__(self, bus, ctrl):
        super().__init__(bus, ROOT)
        self.service = Properties(bus, SERVICE, SVC, {
            "UUID": UUID, "Primary": dbus.Boolean(True)})
        self.ctrl = ctrl
        self.extra = [] if ctrl.binding.mode=="test" else [
            SnapshotRead(bus,ctrl,1,b"S"),SnapshotRead(bus,ctrl,2,b"O")]

    @dbus.service.method(OM, out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        return {obj.path: {obj.iface: obj.fields} for obj in (self.service, self.ctrl, *self.extra)}

class Advertisement(Properties):
    def __init__(self, bus, loop):
        super().__init__(bus, "/org/etb/advert", ADV, {
            "Type": "peripheral", "LocalName": "AI-Cane",
            "ServiceUUIDs": dbus.Array([UUID], signature="s")})
        self.loop = loop

    @dbus.service.method(ADV, in_signature="", out_signature="")
    def Release(self):
        print("BLE advertisement released")
        self.loop.quit()

class Control(Properties):
    def __init__(self, bus, session, bluez_owner, binding):
        self.session, self.bluez_owner, self.binding = session, bluez_owner, binding
        self.bus_ref = bus
        self.scan = SignScan()
        cfg = json.loads((BASE/"config.json").read_text())
        self.scan_enabled = cfg.get("enable_camera", True) and cfg.get("local_ocr", False)
        self.snap = Snapshots(gauge=cfg.get("battery_file",""))
        self.status = "LOCKED"
        self.pending_until = 0
        flags = ["write","read"]
        if binding.mode != "test":
            flags += ["encrypt-write","encrypt-read"]
        super().__init__(bus, SERVICE + "/char0", CHAR, {
            "UUID": CONTROL, "Service": dbus.ObjectPath(SERVICE),
            "Flags": dbus.Array(flags,signature="s")})

    def disconnect(self, peer):
        if peer == self.session.owner:
            self.snap.clear()
            self.scan.clear()
            self.status = "LOCKED"
            self.session.disconnect(peer)
            self.session.send("LOST")

    def peer(self, options, sender):
        if sender != self.bluez_owner or "device" not in options:
            raise Denied("peer")
        peer = str(options["device"])
        address = None
        if self.binding.mode != "test":
            try:
                dev = self.bus_ref.get_object(BLUEZ,peer,introspect=False)
                props = dbus.Interface(dev,PROP).GetAll(DEVICE,timeout=1)
                address = self.binding.check(props)
            except (ValueError, dbus.DBusException) as e:
                self.disconnect(peer)
                print("BLE REJECT check bond and registered phone")
                raise Denied("bond") from e
            if self.session.owner is None and self.binding.identity and self.binding.mode == "auto":
                self.session.resume(peer)
                self.session.send("AUTH")
                self.snap.clear()
                self.status = "READY"
                print("BLE AUTH OK (bond)")
        return peer,address

    @dbus.service.method(CHAR, in_signature="aya{sv}", out_signature="", sender_keyword="sender")
    def WriteValue(self, value, options, sender=None):
        peer,address = self.peer(options,sender)
        try:
            raw = bytes(value)
            if raw.startswith((b"OCR", b"HIT:")):
                if self.binding.mode != "paired":
                    raise ValueError("PAIRED_ONLY")
                self.scan.command(self.session, peer, raw, int(options.get("offset",0)), self.scan_enabled)
                print("BLE OCR request accepted",flush=True)
                return  # preserve direction ACK, rate limit and pending response
            if self.status == "SENT" and bytes(value).strip()!=b"STOP" and self.session.owner:
                raise ValueError("PENDING")
            result = self.session.write(peer,value,int(options.get("offset",0)))
            if result=="READY":
                if self.binding.mode=="enroll":
                    try:
                        self.binding.register(address)
                    except (ValueError,OSError):
                        self.disconnect(peer)
                        raise
                    print("BLE ENROLLED")
                self.snap.clear()
            if result in ("STOPPED", "READY"):
                self.scan.clear()
            if result=="READY":
                self.session.send("AUTH")
            self.status = result
            self.pending_until = time.monotonic()+1.0
            print("BLE AUTH OK" if result=="READY" else "BLE "+result)
        except (ValueError,OSError) as e:
            reason = "ENCODING" if isinstance(e,UnicodeError) else "CHANNEL" if isinstance(e,OSError) else str(e)
            print("BLE REJECT",reason)
            raise Denied("Check code, command or connection") from e

    @dbus.service.method(CHAR, in_signature="a{sv}", out_signature="ay", sender_keyword="sender")
    def ReadValue(self, options, sender=None):
        peer,_ = self.peer(options,sender)
        data = self.status if peer == self.session.owner else "LOCKED"
        print("BLE READ",data)
        return dbus.ByteArray(data.encode()[int(options.get("offset",0)):])

    def receive(self,reply):
        if not self.session.owner:
            return
        if reply.startswith(b"O:"):
            self.scan.incoming(reply)
            return
        if self.snap.incoming(reply):
            return
        if self.status == "SENT" and reply in (b"PLAY",b"BUSY",b"BLOCKED",b"NO MOTOR"):
            self.status = reply.decode("ascii")

class SnapshotRead(Properties):
    def __init__(self,bus,ctrl,index,key):
        self.ctrl,self.key = ctrl,key
        super().__init__(bus,SERVICE+"/char"+str(index),CHAR,{
            "UUID":UUID.replace("0001-",f"{index+2:04d}-"),
            "Service":dbus.ObjectPath(SERVICE),
            "Flags":dbus.Array(["read","encrypt-read"],signature="s")})

    @dbus.service.method(CHAR,in_signature="a{sv}",out_signature="ay",sender_keyword="sender")
    def ReadValue(self,options,sender=None):
        peer,_ = self.ctrl.peer(options,sender)
        if peer != self.ctrl.session.owner or time.monotonic() >= self.ctrl.session.until:
            raise Denied("login required")
        try:
            if self.key == b"O":
                return dbus.ByteArray(self.ctrl.scan.read(int(options.get("offset",0))))
            return dbus.ByteArray(self.ctrl.snap.read(self.key,int(options.get("offset",0))))
        except ValueError as e:
            raise Denied("restart read") from e

def main(control_cls, app_cls):
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--enroll", action="store_true")
    group.add_argument("--paired", action="store_true")
    args = parser.parse_args()
    mode = "paired" if args.paired else "enroll" if args.enroll else "test"
    creds = os.environ.get("CREDENTIALS_DIRECTORY")
    profile = Path(creds) if creds else DEFAULT.parent
    paired_pin = None
    if mode=="paired":
        binding = Binding("auto",profile/"phone")
        binding.mode = "paired"
        paired_pin = (profile/"pin").read_text(encoding="ascii").strip()
        if len(paired_pin)!=8 or not paired_pin.isdigit():
            raise ValueError("Invalid paired PIN")
    else:
        binding = Binding(mode)
        if not sys.stdout.isatty():
            raise SystemExit("Use a private interactive terminal for temporary PIN mode")

    print("BLE mode", "temporary PIN" if mode=="test" else mode)
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus(private=True)
    loop = GLib.MainLoop()
    manager = dbus.Interface(bus.get_object(BLUEZ, "/"), OM)
    objects = manager.GetManagedObjects()
    adapter = next((p for p,v in objects.items() if GM in v and AM in v
                    and v.get(BLUEZ+".Adapter1", {}).get("Powered")), None)
    if adapter is None:
        raise SystemExit("No powered BLE adapter supporting GATT + advertising. Check bluetoothctl show and rfkill.")
    obj = bus.get_object(BLUEZ, adapter)
    gm, am = dbus.Interface(obj, GM), dbus.Interface(obj, AM)
    channel, other = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    channel.setblocking(False)
    def send(cmd):
        channel.send(struct.pack("<d", time.monotonic()) + cmd.encode())
    def show(code):
        if not binding.identity:
            print("BLE unlock code (ASCII):",code,flush=True)
    session = Session(send,show,paired_pin=paired_pin,connected_session=True)
    owner = bus.get_name_owner(BLUEZ)
    ctrl = control_cls(bus, session, owner, binding)
    app, ad = app_cls(bus, ctrl), Advertisement(bus, loop)
    def changed(iface, values, invalid, path=None):
        if iface == DEVICE and "Connected" in values:
            print("BLE DEVICE", "CONNECTED" if values["Connected"] else "DISCONNECTED")
        if iface == DEVICE and (not values.get("Connected",True) or (mode!="test" and not values.get("Bonded",True))):
            ctrl.disconnect(str(path))
    def removed(path, interfaces):
        if DEVICE in interfaces:
            ctrl.disconnect(str(path))
    bus.add_signal_receiver(changed, "PropertiesChanged", PROP, bus_name=BLUEZ, path_keyword="path")
    bus.add_signal_receiver(removed, "InterfacesRemoved", OM, bus_name=BLUEZ)
    bus.add_signal_receiver(lambda *args: loop.quit(), "NameOwnerChanged",
                            "org.freedesktop.DBus", arg0=BLUEZ)
    state = {"ok": False}
    def fail(error):
        print("BLE registration failed:", error)
        loop.quit()
    def ready():
        state["ok"] = True
        send("BOOT")
        print("BLE SERVER READY | AI-Cane | Write and Read", CONTROL, flush=True)
    def registered():
        am.RegisterAdvertisement(ad.path, {}, reply_handler=ready, error_handler=fail)
    def timeout():
        if not state["ok"]:
            fail("BlueZ did not respond within 20 seconds")
        return False
    battery = {"last": -1e9, "low": False}
    def tick():
        if proc.poll() is not None:
            loop.quit()
            return False
        try:
            if session.owner and time.monotonic() >= session.until:
                ctrl.disconnect(session.owner)
            if ctrl.snap.gauge and time.monotonic()-battery["last"]>=30:
                battery["last"]=time.monotonic()
                charge=capacity(ctrl.snap.gauge)
                if charge is not None:
                    if charge<=15 and not battery["low"]:
                        send("BATTERY")
                        battery["low"]=True
                    elif charge>=20:
                        battery["low"]=False
            ctrl.scan.expire()
            session.tick()
            if ctrl.status=="SENT" and time.monotonic() > ctrl.pending_until:
                ctrl.status="BLOCKED"
            for _ in range(16):
                try:
                    reply = channel.recv(4096)
                except BlockingIOError:
                    break
                if not reply:
                    raise ConnectionError()
                ctrl.receive(reply)
        except OSError:
            loop.quit()
            return False
        return True
    def stop():
        loop.quit()
        return False
    proc = subprocess.Popen([str(BASE/"aicane")], pass_fds=(other.fileno(),),
                            env=dict(os.environ, AICANE_BLE_FD=str(other.fileno())))
    other.close()
    try:
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, stop)
        GLib.timeout_add(150, tick)
        GLib.timeout_add(20000, timeout)
        gm.RegisterApplication(ROOT, {}, reply_handler=registered, error_handler=fail)
        loop.run()
    finally:
        channel.close()
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        bus.close()
    return 0 if state["ok"] and proc.returncode == 0 else 1

if __name__ == "__main__":
    raise SystemExit("Use ./run.sh")
