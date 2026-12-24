import json
import unittest
from protocol import Session
from sign_scan import SignScan


class SignTests(unittest.TestCase):
    def setUp(self):
        self.t = 100
        self.out = []
        self.scan = SignScan(lambda: self.t)
        self.session = Session(self.out.append, lambda _:None, lambda:self.t)
        self.session.resume("phone")
        self.command(b"OCR:1111aaaa")

    def command(self, cmd, peer="phone", offset=0, enabled=True):
        self.scan.command(self.session, peer, cmd, offset, enabled)

    def capture(self, **kwargs):
        data = dict(at=self.t, id="1111aaaa", confidence=.93, text="대전역")
        data.update(kwargs)
        self.scan.incoming(b"O:"+json.dumps(data).encode())
        return json.loads(self.scan.read(0))

    def test_authorization(self):
        for args in [(b"OCR_OFF","other"),(b"HIT:1111aaaa","other"),
                     (b"OCR:aaaa1111","phone",1),(b"OCR:aaaa1111","phone",0,False),
                     (b"OCR:x",),(b"OCR:1111aaaa ",)]:
            self.assertRaises(ValueError,self.command,*args)
        self.t+=300
        self.assertRaises(ValueError,self.command,b"OCR:1111aaaa")

    def test_fresh(self):
        self.assertEqual(self.capture(at=99)["state"],"waiting")
        self.assertEqual(self.capture(at=120)["state"],"waiting")
        self.assertEqual(self.capture(id="00000000")["state"],"waiting")
        self.assertEqual(self.capture()["seq"],1)
        self.assertEqual(self.capture()["seq"],1)
        self.assertRaises(ValueError,self.command,b"HIT:1111aaaa")
        self.t+=4
        self.assertEqual(self.capture()["seq"],2)
        self.assertRaises(ValueError,self.command,b"HIT:1111aaab")
        self.command(b"HIT:1111aaaa")
        self.assertEqual(self.out[-1],"HIT:1111aaaa")
        self.assertRaises(ValueError,self.command,b"HIT:1111aaaa")
        self.assertEqual(self.capture()["state"],"idle")

    def test_long_read(self):
        self.assertTrue(self.capture(text="한글"*350)["truncated"])
        full=self.scan.read(0)
        self.assertLessEqual(len(full),500)
        self.t+=1
        self.scan.incoming(b'O:{"at":101,"id":"1111aaaa","confidence":1,"text":"abc"}')
        self.assertEqual(self.scan.read(22),full[22:])
        self.command(b"OCR_OFF")
        self.assertRaises(ValueError,self.scan.read,22)

    def test_expiry(self):
        self.capture()
        self.t+=10
        self.assertEqual(json.loads(self.scan.read(0))["state"],"stale")
        self.command(b"OCR:1111aaaa")
        self.t+=20
        self.assertEqual(self.capture()["state"],"idle")

    def test_mismatched_sign(self):
        self.capture(text="West")
        self.t+=4
        self.capture(text="East")
        self.assertRaises(ValueError,self.command,b"HIT:1111aaaa")
        self.t+=4
        self.capture(text="E AST")
        self.command(b"HIT:1111aaaa")

    def test_errors(self):
        self.assertEqual(self.capture(error=True)["state"],"error")
        self.t+=4
        self.assertEqual(self.capture(text="")["state"],"empty")
        self.t+=4
        self.capture(confidence=.3)
        self.t+=4
        self.capture()
        self.assertRaises(ValueError,self.command,b"HIT:1111aaaa")
        self.command(b"OCR:2222bbbb")
        self.assertEqual(self.capture()["state"],"waiting")
