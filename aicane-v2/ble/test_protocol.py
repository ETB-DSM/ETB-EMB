import unittest
from protocol import Session

class Tests(unittest.TestCase):
    def setUp(self):
        self.pins, self.tx, self.now = [], [], 1.0
        self.s = Session(self.tx.append, self.pins.append, lambda: self.now)
    def login(self):
        self.assertEqual(self.s.write("A", self.pins[-1].encode()), "READY")
    def test_locked(self):
        for cmd in [b"LEFT",b"",b"0"*21,b"\xff"]:
            self.assertRaises(ValueError,self.s.write,"A",cmd)
        self.assertFalse(self.tx)
    def test_disconnect(self):
        self.login()
        self.s.write("A",b"RIGHT")
        self.s.disconnect("B")
        self.assertEqual(self.tx[-1],"RIGHT")
        self.s.disconnect("A")
        self.assertEqual(self.tx[-1],"STOP")
        self.assertEqual(len(self.pins),2)
        self.assertRaises(ValueError,self.s.write,"A",b"RIGHT")
    def test_expire(self):
        self.login()
        self.now += 301
        self.s.tick()
        self.assertEqual(self.tx[-1],"STOP")
        self.assertIsNone(self.s.owner)
    def test_stop(self):
        self.login()
        self.s.write("A",b"LEFT")
        self.assertRaises(ValueError,self.s.write,"A",b"RIGHT")
        self.s.write("A",b"STOP")
        self.assertEqual(self.tx,["PING","LEFT","STOP"])
    def test_invalid(self):
        self.login()
        self.assertRaises(ValueError,self.s.write,"B",b"LEFT")
        self.assertRaises(ValueError,self.s.write,"A",b"RIGHT",1)
        self.assertRaises(ValueError,self.s.write,"A",b"RANDOM")
        self.assertEqual(self.tx,["PING"])
    def test_directions(self):
        self.login()
        for cmd in (b"STRAIGHT",b"LEFT",b"RIGHT",b"PREP_LEFT",b"PREP_RIGHT"):
            self.now += 1
            self.s.write("A",cmd)
            self.assertEqual(self.tx[-1],cmd.decode())

if __name__ == "__main__":
    unittest.main()
