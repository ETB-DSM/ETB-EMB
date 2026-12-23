"""Install from an extracted V2 OCR distribution. Retain the previous installation."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

src = Path(__file__).resolve().parent
home = Path.home()
dest = home/"aicane-v25"
unit = "aicane-v25"
backup = home/time.strftime("aicane-before-field-%Y%m%d-%H%M%S")


def run(*args):
    subprocess.run(args,check=True)


def check():
    for _ in range(25):
        r = subprocess.run(["sudo","systemctl","show",unit,"-p","InvocationID","--value"],
                           capture_output=True,text=True,check=True)
        if len(r.stdout.strip())==32:
            logs = subprocess.check_output(["sudo","journalctl","-b","-u",unit,
                "_SYSTEMD_INVOCATION_ID="+r.stdout.strip(),"-o","cat","--no-pager","-n","100"],text=True)
            if "BLE SERVER READY" in logs and "LiDAR=" in logs:
                time.sleep(2)
                run("sudo","systemctl","is-active","--quiet",unit)
                return
        time.sleep(1)
    raise RuntimeError("BLE service did not become ready")


if home != Path("/home/elpis") or os.geteuid()==0 or src.parent!=home or src==dest:
    raise SystemExit("Extract into a new directory under /home/elpis and run as elpis.")
if dest.is_symlink() or not (dest/"run.sh").is_file() or backup.exists():
    raise SystemExit("Check existing installation and backup path.")
os.chdir(src)
run("sha256sum","--quiet","-c","SHA256SUMS")
cfg = json.loads((dest/"config.json").read_text())
if not (cfg.get("enable_camera",True) and cfg.get("local_ocr",False)):
    raise SystemExit("Existing camera or local_ocr disabled. No changes.")
run("./selftest")
with tempfile.TemporaryDirectory() as d:
    run("./runtime_test",d+"/config.json")
run("python3","-B","-m","unittest","discover","-s","ble")
run("sudo","-v")
for key in ["phone","pin"]:
    run("sudo","test","-s","/etc/aicane-v25/"+key)
with tempfile.TemporaryDirectory(dir=home,prefix=".ocr-stage-") as tmp:
    stage=Path(tmp)/"new"
    shutil.copytree(src,stage)
    shutil.copy2(dest/"config.json",stage/"config.json")
    # Preserve user settings without publishing a digest of personal values.
    sums=stage/"SHA256SUMS"
    sums.write_text("".join(line for line in sums.read_text().splitlines(True)
                           if line.split(None,1)[1].strip()!="config.json"))
    was_active=subprocess.run(["systemctl","is-active","--quiet",unit]).returncode==0
    run("sudo","systemctl","stop",unit)
    try:
        dest.rename(backup)
        stage.rename(dest)
        run("sudo","systemctl","start",unit)
        check()
    except BaseException:
        if backup.exists():
            run("sudo","systemctl","stop",unit)
            if dest.exists():
                dest.rename(stage)
            backup.rename(dest)
        if was_active:
            run("sudo","systemctl","start",unit)
        raise
print("BLE SERVER READY | Backup:",backup)
