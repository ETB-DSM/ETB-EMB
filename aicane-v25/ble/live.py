"""AI-Cane v2.5 SOS Read + Notify. Install alongside ble/server.py."""
import time
import server
from server import dbus, CHAR, SERVICE, Denied

from impact import Alert

class SosRead(server.Properties):
    def __init__(self,bus,ctrl):
        self.ctrl = ctrl
        self.active = False
        self.serial = 0
        flags = ["read","notify"]
        if ctrl.binding.mode != "test":
            flags.append("encrypt-read")
        super().__init__(bus,SERVICE+"/char3",CHAR,{
            "UUID":server.UUID.replace("0001-","0005-"),
            "Service":dbus.ObjectPath(SERVICE),
            "Flags":dbus.Array(flags,signature="s"),
            "Notifying":dbus.Boolean(False)})
        ctrl.alert.changed = self.push
        ctrl.sos = self
        print("SOS ac220005 READ + NOTIFY (CCCD managed by BlueZ)",flush=True)

    @dbus.service.signal(server.PROP,signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    def set_active(self, enabled):
        if self.active == enabled:
            return
        self.serial += 1
        self.active = enabled
        self.fields["Notifying"] = dbus.Boolean(enabled)
        self.PropertiesChanged(CHAR,{"Notifying":dbus.Boolean(enabled)},[])
        print("SOS NOTIFY", "ON" if enabled else "OFF",flush=True)

    @dbus.service.method(CHAR,in_signature="",out_signature="",sender_keyword="sender")
    def StartNotify(self,sender=None):
        if sender != self.ctrl.bluez_owner:
            raise Denied("BlueZ only")
        # No value on subscription. The app reads the initial state after auth.
        self.set_active(True)

    @dbus.service.method(CHAR,in_signature="",out_signature="",sender_keyword="sender")
    def StopNotify(self,sender=None):
        if sender != self.ctrl.bluez_owner:
            raise Denied("BlueZ only")
        self.set_active(False)

    def emit(self,value):
        self.PropertiesChanged(CHAR,{"Value":dbus.ByteArray(value)},[])
        print("SOS NOTIFY emitted",value.split(b":")[0].decode(),"(not a delivery receipt)",flush=True)

    def push(self,value):
        # BlueZ fans out Value to all subscribers. Only emit while the
        # authenticated device is the sole connected peer on this adapter.
        c = self.ctrl
        owner = c.session.owner
        if not self.active or not owner or time.monotonic() >= c.session.until:
            return
        generation = self.serial
        adapter = owner.rsplit("/",1)[0] + "/"
        def checked(objects):
            if (generation != self.serial or not self.active or c.session.owner != owner
                    or time.monotonic() >= c.session.until or value != c.alert.read()):
                return
            peers = {str(p) for p,v in objects.items() if str(p).startswith(adapter)
                     and v.get(server.DEVICE,{}).get("Connected",False)}
            if peers != {owner}:
                print("SOS NOTIFY suppressed: check other Bluetooth connections",flush=True)
                return
            self.emit(value)
        def failed(error):
            print("SOS NOTIFY suppressed: peer check failed",flush=True)
        try:
            obj = c.bus_ref.get_object(server.BLUEZ,"/",introspect=False)
            dbus.Interface(obj,server.OM).GetManagedObjects(
                reply_handler=checked,error_handler=failed,timeout=2)
        except dbus.DBusException as error:
            failed(error)

    @dbus.service.method(CHAR,in_signature="a{sv}",out_signature="ay",sender_keyword="sender")
    def ReadValue(self,options,sender=None):
        c = self.ctrl
        peer,_ = c.peer(options,sender)
        if peer != c.session.owner or time.monotonic() >= c.session.until:
            return dbus.ByteArray(b"LOCKED")
        offset = int(options.get("offset",0))
        value = c.alert.read()
        if not 0 <= offset <= len(value):
            raise Denied("offset")
        if not offset:
            if value != b"IDLE" and c.seen != value:
                c.seen = value
                print("SOS BLE read",value[:4].decode(),"(delivery not confirmed)",flush=True)
        return dbus.ByteArray(value[offset:])

class Control(server.Control):
    def __init__(self,*args):
        super().__init__(*args)
        self.alert = Alert()
        self.seen = None

    def disconnect(self,peer):
        if peer == self.session.owner:
            if hasattr(self,"sos"):
                self.sos.serial += 1
                if self.sos.active and time.monotonic() >= self.session.until:
                    self.sos.emit(b"LOCKED")
            self.alert.reset()
        super().disconnect(peer)

    def receive(self,packet):
        if self.session.owner:
            self.alert.ingest(packet)
        if packet.startswith(b"I:"):
            return
        super().receive(packet)

class App(server.App):
    def __init__(self,bus,ctrl):
        super().__init__(bus,ctrl)
        self.extra.append(SosRead(bus,ctrl))


if __name__=="__main__":
    raise SystemExit(server.main(Control, App))
