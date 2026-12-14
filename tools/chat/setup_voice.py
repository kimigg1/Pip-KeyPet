from pathlib import Path
import requests
def download(root):
    root.mkdir(exist_ok=True,parents=True)
    for f in ["am/decoder.int8.onnx","am/encoder.int8.onnx","am/joiner.int8.onnx","lang/tokens.txt","test.wav"]:
        path=root/Path(f).name
        if not path.exists():
            r=requests.get("https://huggingface.co/alphacep/vosk-model-small-ru/resolve/4d68c4017bcfa44e2a79581f7933339e916a35da/"+f,timeout=90)
            r.raise_for_status()
            path.write_bytes(r.content)
            print(path.name,len(r.content))

if __name__ == "__main__":
    from companion import HOME
    download(HOME / "asr")
