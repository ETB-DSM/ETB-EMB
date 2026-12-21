import json
import unittest
import tempfile
from pathlib import Path
from binding import Binding
from telemetry import Snapshots, capacity
from protocol import Session

class Tests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.file=Path(self.tmp.name)/"phone"
        self.props=dict(Address="02:00:00:00:00:01",Connected=True,Bonded=True,Paired=True)
        self.t=20
        self.data=Snapshots(lambda:self.t)
    def test_bond_and_reboot(self):
        b=Binding("enroll",self.file)
        b.register(b.check(self.props))
        self.assertRaises(ValueError,Binding,"enroll",self.file)
        b=Binding("auto",self.file)
        self.assertEqual(b.check(self.props),self.props["Address"])
        for k in ("Bonded","Connected","Paired"):
            self.assertRaises(ValueError,b.check,dict(self.props,**{k:False}))
        self.assertRaises(ValueError,b.check,dict(self.props,Address="02:00:00:00:00:02"))
    def test_absent_or_invalid(self):
        self.assertRaises(FileNotFoundError,Binding,"auto",self.file)
        self.file.write_text("bad")
        self.assertRaises(ValueError,Binding,"auto",self.file)
    def test_resume_never_replays(self):
        sent=[]
        s=Session(sent.append,lambda p:None,clock=lambda:self.t)
        s.resume("A")
        s.write("A",b"LEFT")
        s.disconnect("A")
        s.resume("A")
        self.assertEqual(sent,["PING","LEFT","STOP","PING"])
        self.assertRaises(ValueError,s.resume,"B")
    def test_gauge(self):
        self.assertIsNone(capacity(""))
        for raw,value in (("0",0),("42",42),("100",100),("101",None),("?",None)):
            self.file.write_text(raw)
            self.assertEqual(capacity(str(self.file)),value)
    def test_empty_and_stale(self):
        self.assertIn(b"waiting",self.data.read(b"S",0))
        self.assertFalse(self.data.incoming(b"PLAY"))
        self.data.incoming(b'S:{"at":20,"cm":180}')
        self.assertEqual(json.loads(self.data.read(b"S",0)),{"cm":180,"battery":None})
        self.t += 4
        self.assertIn(b"stale",self.data.read(b"S",0))
    def test_long_korean(self):
        msg=("가나다"*300)
        self.data.incoming(b"O:"+json.dumps(dict(at=20,text=msg,confidence=.89)).encode())
        a=self.data.read(b"O",0)
        self.assertLessEqual(len(a),500)
        self.assertTrue(json.loads(a)["truncated"])
        self.assertTrue(msg.startswith(json.loads(a)["text"]))
        self.data.incoming(b'O:{"at":20,"text":"second","confidence":0.1}')
        self.assertEqual(a[22:],self.data.read(b"O",22))
        self.assertIn(b"second",self.data.read(b"O",0))
        self.t+=16
        self.assertIn(b"stale",self.data.read(b"O",0))
    def test_disconnect(self):
        self.data.incoming(b'O:{"at":20,"text":"secret","confidence":1}')
        self.data.read(b"O",0)
        self.t+=1
        self.data.clear()
        self.assertRaises(ValueError,self.data.read,b"O",1)
        self.data.incoming(b'O:{"at":20,"text":"secret","confidence":1}')
        self.assertIn(b"waiting",self.data.read(b"O",0))

if __name__ == "__main__":
    unittest.main()
