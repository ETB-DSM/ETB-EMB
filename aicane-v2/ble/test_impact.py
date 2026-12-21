import json
import unittest
from impact import Alert
from protocol import Session

class ImpactTests(unittest.TestCase):
    def setUp(self):
        self.now=100
        self.alert=Alert(lambda:self.now)
        self.messages=[]
        self.alert.changed=self.messages.append

    def report(self, at, kind=b"I:", high=True):
        self.alert.ingest(kind+json.dumps({"impactAt":at,"caneImpact":high}).encode())

    def test_duplicate(self):
        self.report(100)
        first=self.alert.read()
        self.assertRegex(first,rb"^FALL:[0-9a-f]{12}$")
        self.now+=1
        self.report(100,b"S:")
        self.assertEqual([first],self.messages)
        self.now+=25
        self.assertEqual(self.alert.read(),b"IDLE")
        self.report(self.now)
        self.assertEqual(len(self.messages),1)
        self.now+=60
        self.report(self.now)
        self.assertEqual(len(self.messages),2)

    def test_recovery(self):
        self.report(100,b"S:",False)
        self.assertFalse(self.messages)
        self.now+=3
        self.report(100,b"S:")
        self.assertEqual(len(self.messages),1)

    def test_invalid(self):
        for packet in (b"TEST:aaa",b"I:{}",b"I:bad",b"S:[]"):
            self.alert.ingest(packet)
        self.report(99)
        self.report(101)
        self.now=106
        self.report(100)
        self.assertFalse(self.messages)

    def test_reconnect(self):
        self.report(100)
        self.now+=1
        self.alert.reset()
        self.report(100,b"S:")
        self.assertEqual(self.alert.read(),b"IDLE")

    def test_connected_idle(self):
        tx=[]
        session=Session(tx.append,lambda p:None,clock=lambda:self.now,connected_session=True)
        session.write('phone',session.pin.encode())
        self.now+=7200
        session.tick()
        self.assertEqual(tx[-1],"PING")
        self.assertRaises(ValueError,session.write,"other",b"LEFT")
        session.disconnect("phone")
        self.assertEqual(tx[-1],"STOP")
        self.assertIsNone(session.owner)
