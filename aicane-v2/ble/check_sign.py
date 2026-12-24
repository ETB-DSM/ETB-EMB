"""Bench only. Use the real camera and native runtime, with a local phone substitute."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import re
import secrets
import socket
import struct
import subprocess
import sys
import time
import unicodedata

from sign_scan import SignScan


def normalize(s):
    return re.sub(r"[^가-힣a-z0-9]", "", unicodedata.normalize("NFKC", s).lower())


def bench(link, proc, target):
    class Local:
        owner = "bench"
        until = float("inf")

        @staticmethod
        def send(cmd):
            link.send(struct.pack("<d", time.monotonic()) + cmd.encode("ascii"))

    scan = SignScan()
    token = secrets.token_hex(4)
    start = time.monotonic()
    ping = start
    requested = False
    hits = 0
    seq = 0
    last_hit = 0
    link.settimeout(.08)
    print("BENCH | 실물 카메라 + 로컬 앱 대역. BLE 무선 시험은 별도입니다.", flush=True)
    while proc.poll() is None:
        now = time.monotonic()
        if now - start > 32:
            break
        if now >= ping:
            Local.send("PING")
            ping = now + .15
        if now-start >= 2 and not requested:
            scan.command(Local, "bench", ("OCR:"+token).encode(), 0, True)
            requested = True
        try:
            raw = link.recv(4096)
        except socket.timeout:
            continue
        if not raw:
            break
        if not raw.startswith(b"O:"):
            continue
        scan.incoming(raw)
        frame = json.loads(scan.read(0))
        if frame.get("seq",0) <= seq:
            continue
        seq = frame["seq"]
        text = frame["text"]
        print(f'#{seq} {frame["state"]} {frame["confidence"]:.2f} {json.dumps(text, ensure_ascii=False)}',flush=True)
        match = (frame["state"] == "result" and not frame["truncated"]
                 and frame["confidence"] >= .80 and target == normalize(text))
        if scan.last-last_hit >= 10:
            hits = 0
        hits = hits+1 if match else 0
        last_hit = scan.last
        if hits >= 2:
            scan.command(Local, "bench", ("HIT:"+token).encode(), 0, True)
            print("MATCH | 간판 후보 2회 일치. 실제 도착을 의미하지 않습니다.",flush=True)
            for _ in range(10):
                Local.send("PING")
                time.sleep(.1)
            return 0
    print("NO MATCH | 카메라, 글자 크기, 조명, 인식 결과를 확인하세요.")
    return 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("sign")
    target = normalize(parser.parse_args().sign)
    if len(target)<2 or not sys.stdout.isatty():
        raise SystemExit("Use a private terminal and a sign with at least two letters.")
    os.chdir(Path(__file__).resolve().parent.parent)
    if subprocess.run(["pgrep","-x","aicane|hwtest"],stdout=subprocess.DEVNULL).returncode != 1:
        raise SystemExit("Stop the service and hwtest before the bench test.")
    with open("run.sh") as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        link, child = socket.socketpair(socket.AF_UNIX,socket.SOCK_SEQPACKET)
        with link, child:
            fd=child.fileno()
            proc=subprocess.Popen(["./aicane"],pass_fds=(fd,),env=dict(os.environ,AICANE_BLE_FD=str(fd)))
            child.close()
            try:
                return bench(link,proc,target)
            finally:
                link.close()
                proc.terminate()
                try:
                    proc.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


if __name__=="__main__":
    raise SystemExit(main())
