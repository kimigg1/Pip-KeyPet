"""Local smoke checks, no browser or board needed."""
import unittest
from unittest.mock import patch
import companion as pc


class Link:
    def __init__(self, data):
        self.data = data
        self.result = bytearray()

    def write(self, buf):
        if buf.startswith(b"time "):
            return
        _, op, sid, off, *tail = buf.split()
        pos = int(off)
        if op == b"H":
            self.line = b"@H "+sid+b" 1 1\n"
        elif op == b"P":
            packet = self.data[pos:pos+459].hex()
            self.line = f"@G 9 V {len(self.data)} {pos} 0 {packet}\n".encode()
        elif op == b"D":
            assert pos == len(self.result)
            self.result.extend(bytes.fromhex(tail[0].decode()))
            self.line = f"@A 9 {len(self.result)}\n".encode()
        else:
            assert op == b"F" and pos == len(self.result)
            self.line = f"@A 9 {pos}\n".encode()

    def readline(self, _):
        return self.line


class CompanionTests(unittest.TestCase):
    def test_link(self):
        self.assertEqual(pc.handshake(Link(b"")), [b"1",b"1"])
        with patch.object(pc, "exchange", return_value=b"@H 0 1 1"):
            with self.assertRaises(TimeoutError):
                pc.handshake(Link(b""))
        with patch.object(pc, "exchange", return_value=b""):
            with self.assertRaises(TimeoutError):
                pc.receive(Link(b""))

    def test_packets(self):
        for size in (1,459,460,320000):
            payload = bytes(i%256 for i in range(size))
            port = Link(payload)
            self.assertEqual(pc.receive(port),(b"9",b"V",False,payload))
            self.assertTrue(pc.send(port,b"9","Привет! "*500))
            self.assertLess(len(port.result),4096)
            self.assertTrue(port.result.decode().startswith("Привет!"))

    def test_swipe(self):
        for lang, word in ((0,"привет"),(0,"как"),(0,"дела"),(1,"hello")):
            keys={ch:(233+(i-(len(row)-1)/2)*36,184+j*54)
                  for j,row in enumerate(pc.ROWS[lang]) for i,ch in enumerate(row)}
            path=pc.sample([keys[x] for x in word])
            data=bytes(int(v/2) for pt in path for v in pt)
            self.assertEqual(pc.swipe(data,lang).split("|")[0],word)

    def test_only_text_is_sent(self):
        link=Link(b"")
        with patch.object(pc,"receive",side_effect=[
                (b"7",b"V",False,b"audio"),
                (b"8",b"Q",False,"Мой вопрос".encode()),StopIteration]), \
             patch.object(pc,"ask",return_value=("Ответ",pc.BASE+"/example")) as ask, \
             patch.object(pc,"speech",return_value="Черновик"), patch.object(pc,"send",return_value=True):
            with self.assertRaises(StopIteration):
                pc.serve(link)
            ask.assert_called_once_with("Мой вопрос",pc.BASE)


if __name__=="__main__":
    unittest.main()
