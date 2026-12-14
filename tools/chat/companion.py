"""USB companion. Only explicit text submissions leave the computer."""
import datetime, json, os, re, secrets, subprocess, sys, tempfile, time
from pathlib import Path
from functools import lru_cache

ROOT = Path(__file__).resolve().parent
HOME = Path(os.environ.get("PUGLIK_CHAT_HOME", Path.home() / "Puglik-Chat"))
BASE = "https://gemini.google.com/app"
ROWS = (("йцукенгшщзхъ", "фывапролджэ", "ячсмитьбюё"),
        ("qwertyuiop", "asdfghjkl", "zxcvbnm"))


def browse(*args, timeout=20):
    run = subprocess.run(["browse", *args], capture_output=True, timeout=timeout,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if run.returncode:
        raise RuntimeError("Проверь Vivaldi и browse")
    return run.stdout.decode("utf8", "replace")


def ask(text, url=BASE):
    if not re.fullmatch(re.escape(BASE) + r"(/[a-zA-Z0-9_-]+)?", url):
        raise ValueError("chat url")
    tab = "puglik-" + secrets.token_hex(6)
    js = (ROOT / "gemini.js").read_text("utf8").replace("__QUESTION__", json.dumps(dict(text=text, url=url)))
    with tempfile.TemporaryDirectory() as temp:
        script = Path(temp) / "chat.js"
        script.write_text(js, "utf8")
        browse("tabs", "--action=new", "--id=" + tab)
        try:
            raw = browse("execute", "--file=" + str(script), "--tab=" + tab, "--timeoutMs=215000", timeout=225)
        finally:
            browse("tabs", "--action=close", "--tab=" + tab)
    for line in reversed(raw.splitlines()):
        if line.strip().startswith("{"):
            result = json.loads(line)
            if result.get("answer"):
                return result["answer"], result["url"].split("?")[0]
    raise RuntimeError("Проверь чат Gemini в Vivaldi")


@lru_cache(maxsize=1)
def asr():
    import sherpa_onnx
    folder = HOME / "asr"
    return sherpa_onnx.OfflineRecognizer.from_transducer(
        **{k: str(folder / (k + ".int8.onnx")) for k in ("encoder", "decoder", "joiner")},
        tokens=str(folder / "tokens.txt"), num_threads=2)


def speech(pcm):
    import numpy as np
    audio = np.frombuffer(pcm, dtype="<i2").astype(np.float32) / 32768
    if len(audio) < 4000:
        return ""
    engine = asr()
    stream = engine.create_stream()
    stream.accept_waveform(16000, audio)
    engine.decode_stream(stream)
    return stream.result.text.strip()


def sample(points):
    import numpy as np
    xy = np.array(points, dtype=np.float32)
    d = np.r_[0, np.cumsum(np.linalg.norm(np.diff(xy, axis=0), axis=1))]
    return np.stack([np.interp(np.linspace(0, d[-1], 24), d, axis) for axis in xy.T], axis=1)


@lru_cache(maxsize=2)
def dictionary(lang):
    from wordfreq import top_n_list
    rows = ROWS[lang]
    keys = {c: (233 + (i-(len(row)-1)/2)*36, 184+j*54)
            for j,row in enumerate(rows) for i,c in enumerate(row)}
    groups = {}
    extras = ["пуглик","привет","приветик","приветствую","гемини","приветы"] if not lang else ["gemini","puglik"]
    for rank, word in enumerate(dict.fromkeys(extras + top_n_list("en" if lang else "ru", 45000))):
        if 2 <= len(word) <= 23 and all(c in keys for c in word):
            pts = [keys[c] for i,c in enumerate(word) if not i or c != word[i-1]]
            if len(pts)>1:
                groups.setdefault((pts[0],pts[-1]), []).append((word,rank,pts))
    return groups


def swipe(data, lang):
    import numpy as np
    path = [(x*2,y*2) for x,y in zip(data[::2],data[1::2])]
    if len(path)<2:
        return ""
    target = sample(path)
    scored = []
    for (a,b), choices in dictionary(lang).items():
        if np.linalg.norm(target[0]-a)>48 or np.linalg.norm(target[-1]-b)>48:
            continue
        endpoint = .45 * (np.linalg.norm(target[0]-a)+np.linalg.norm(target[-1]-b))
        for word,rank,points in choices:
            dist = np.linalg.norm(sample(points)-target,axis=1).mean()
            scored.append((dist+endpoint+np.log1p(rank)*1.25,word))
    return "|".join(w for _,w in sorted(scored)[:3])


if __name__ == "__main__" and "--test" in sys.argv:
    import wave
    with wave.open(str(HOME / "asr/test.wav")) as audio:
        print("ASR:", speech(audio.readframes(audio.getnframes()))[:100])
    a, url = ask("Сколько минут в двух часах?")
    print(a[:120],url,flush=True)
    b, url = ask("А в трёх?",url)
    print(b[:120],url,flush=True)

def exchange(port, command, prefix, timeout=.45):
    # pySerial.readline() on Windows issues a read for each byte. Drain queued
    # bytes in blocks and retain incomplete lines across reads instead.
    port.write(b"gc " + command + b"\n")
    deadline = time.monotonic() + timeout
    buf = bytearray()
    while time.monotonic() < deadline:
        buf.extend(port.read(max(1, min(port.in_waiting, 4096))))
        while b"\n" in buf:
            line, _, buf = buf.partition(b"\n")
            if prefix in line:
                return bytes(line[line.index(prefix):].strip())
        if len(buf)>8192:
            buf.clear()
    return b""


def receive(port, benchmark=False):
    """Stream by byte offset. Commit voice only after a final Z packet."""
    import base64
    data = bytearray()
    sid = b"99" if benchmark else b"0"
    op = b"T" if benchmark else b"S"
    voice = False
    retries = 0
    start = time.monotonic()
    while time.monotonic()-start < 30:
        cmd = op + b" " + sid + b" " + str(len(data)).encode()
        block = exchange(port,cmd,b"@G ",.3)
        if block == b"@G idle":
            # Cancelled recording: discard any provisional bytes.
            time.sleep(.09)
            return None
        try:
            _, current, kind, size, offset, fresh, encoded = block.split()
            if not (current.isdigit() and size.isdigit() and offset.isdigit()):
                raise ValueError()
            if sid!=b"0" and sid!=current:
                return None
            if int(offset)!=len(data) or int(size)>320000 or int(size)<len(data):
                raise ValueError()
            live = kind in (b"A", b"Z")
            if live:
                part = b"" if encoded==b"-" else base64.b64decode(encoded, validate=True)
                if len(part)!=min(1152,int(size)-len(data)):
                    raise ValueError()
            else:
                if voice or kind not in (b"V", b"R", b"L", b"Q"):
                    raise ValueError()
                part = bytes.fromhex(encoded.decode("ascii"))
                if not part or len(data)+len(part)>int(size):
                    raise ValueError()
        except ValueError:
            retries += 1
            if retries>=4:
                raise TimeoutError("USB poll")
            continue
        retries=0
        sid=current
        data.extend(part)
        if live:
            voice=True
            if kind==b"A":
                if len(data)==int(size):
                    time.sleep(.017)
                continue
            kind=b"V"
        if len(data)==int(size):
            return sid,kind,fresh==b"1",bytes(data)
    raise TimeoutError("USB audio deadline")


def send(port, sid, msg, error=False):
    payload = msg.replace("\0","").encode("utf8")
    if len(payload)>4050:
        payload = payload[:4000].decode("utf8","ignore").encode("utf8") + "\n… Дальше в Vivaldi".encode()
    for pos in range(0,len(payload),70):
        chunk = payload[pos:pos+70]
        cmd = b"D "+sid+b" "+str(pos).encode()+b" "+chunk.hex().encode()
        ack = b"@A "+sid+b" "+str(pos+len(chunk)).encode()
        for attempt in range(4):
            if exchange(port,cmd,b"@A ")==ack:
                break
        else:
            return False
    cmd = (b"E " if error else b"F ")+sid+b" "+str(len(payload)).encode()
    return bool(exchange(port,cmd,b"@A "))


def handshake(port):
    # A cached status line or an open COM handle proves nothing about writes.
    token = str(secrets.randbelow(999999)+1).encode()
    answer = exchange(port, b"H "+token+b" 0", b"@H ", .85)
    if not answer.startswith(b"@H "+token+b" "):
        raise TimeoutError("USB handshake")
    return answer.split()[2:]


def ask_connected(port, text, url):
    # Keep USB alive while Gemini is generating. Only this thread touches serial.
    from concurrent.futures import ThreadPoolExecutor, wait
    with ThreadPoolExecutor(max_workers=1) as pool:
        future = pool.submit(ask, text, url)
        while not wait([future], timeout=1.2).done:
            handshake(port)
        return future.result()


def connect():
    import serial, serial.tools.list_ports
    serial_id = os.environ.get("PUGLIK_SERIAL")
    devices = [p for p in serial.tools.list_ports.comports()
               if p.vid==0x303a and p.pid==0x1001 and (not serial_id or p.serial_number==serial_id)]
    if len(devices)!=1:
        return
    port = serial.Serial(None,115200,timeout=.12,write_timeout=1)
    port.port=devices[0].device
    port.rts=False
    port.dtr=True
    with port:
        # A Puglik status must arrive before even the first poll is sent.
        end=time.monotonic()+6
        while time.monotonic()<end:
            if port.readline().startswith(b'@S {"m":'):
                handshake(port)
                serve(port)
                return
        raise TimeoutError("No Puglik status")


def serve(port):
    url=BASE
    now=time.time()
    port.write(f"time {int(now)} {int(datetime.datetime.now().astimezone().utcoffset().total_seconds()//60)}\n".encode())
    last=None
    print("USB connected",flush=True)
    misses=0
    check=time.monotonic()+15
    while True:
        try:
            if time.monotonic()>=check:
                view=handshake(port)
                print("USB OK",*map(int,view),flush=True)
                check=time.monotonic()+60
            job=receive(port)
            misses=0
        except TimeoutError:
            misses+=1
            if misses>=3:
                raise
            continue
        if not job:
            continue
        sid,kind,fresh,data=job
        if job!=last:
            error=False
            try:
                if kind==b"Q":
                    text=data.decode("utf8").strip()
                    if not text or len(data)>511:
                        raise ValueError()
                    message,url=ask_connected(port, text, BASE if fresh else url)
                elif kind==b"V":
                    t=time.monotonic()
                    message=speech(data)
                    print("ASR ms",round(1000*(time.monotonic()-t)),flush=True)
                elif kind in (b"R",b"L"):
                    message=swipe(data, int(kind==b"L"))
                else:
                    continue
            except Exception as exc:
                print(kind, type(exc).__name__,flush=True)
                error=True
                message={b"Q":"Проверь Gemini в Vivaldi",b"V":"Проверь модель речи"}.get(kind,"Повтори ввод")
            last=job
        ok=send(port,sid,message,error)
        print(kind.decode(), "error" if error else "ok", "delivered" if ok else "retry",flush=True)
        if ok:
            last=None


if __name__=="__main__" and "--test" not in sys.argv:
    import serial
    from threading import Thread
    def warmup():
        try:
            speech(bytes(16000))
            print("Speech ready",flush=True)
        except Exception as exc:
            print("ASR warmup",type(exc).__name__,flush=True)
    Thread(target=warmup,daemon=True).start()
    while True:
        try:
            connect()
        except (serial.SerialException, OSError) as exc:
            print(type(exc).__name__,str(exc)[:65],flush=True)
        time.sleep(3)
