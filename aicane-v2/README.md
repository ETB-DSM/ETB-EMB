# AI-Cane V2 · Raspberry Pi 3 B+ ARM64
실제 센서와 기존 Android 앱을 연결하는 통합판이다. 보행 안전과 긴급 구조를 보장하지 않는다. v2.4를 보존한 채 새 폴더에 설치한다.

## V2 현장 시험판

기존 aicane-v25 설치에서 install-ocr.py를 일반 사용자로 실행한다. 기존 config.json, 등록 기기와 PIN을 유지한다. 설치 후 BLE 준비 로그와 센서 루프 시작을 검사한다. 장치별 검증은 별도다.

- 전방 유효 거리 50cm 이하 빠른 4회, 100cm 이하 2회, 150cm 이하 짧은 1회 반복. 위험이 낮아지려면 서로 다른 측정 3회가 필요하다. 거리 누락 시 방향 차단과 긴 2회 경고가 반복된다.
- 양쪽 진동으로 부팅 준비는 긴 1회, 인증은 짧게 길게, 연결 해제는 길게 짧게 알린다. 보조 센서 오류는 짧게 길게 짧게, 실제 잔량 파일을 설정한 경우에만 15% 이하에서 긴 3회다. 상태 진동은 위험 경고 및 길안내보다 우선순위가 낮고 생략될 수 있다.
- IMU 입력 단절이나 회전 중인 상태를 지속 정지로 세지 않는다. 지팡이 충격은 사람의 낙상 확정이 아니다. GPS NMEA/no-fix는 위치 미확정이며 통신 단절 경고에서 제외한다.
- 카메라 기본 경로에서는 USB 0c45:0261의 index 0 노드를 찾는다. 다른 모델은 camera_device에 별도 장치 경로를 지정한다. 간판 일치 진동은 양쪽 짧게 두 번, 길게 한 번이다. 앱 안내를 함께 확인한다.

## 목적지 간판 OCR
[BLE 요청 규격과 실물 시험](docs/sign-ocr.md)을 확인한다. CAM=standby는 촬영 요청 대기 상태다. 기존 앱에서는 자동으로 요청하지 않는다.


Git 저장소의 소스 폴더는 `aicane-v2`다. 기존 설치와 호환되도록 Pi의 설치 폴더, 서비스 이름, 인증 정보 경로에는 `aicane-v25`를 유지한다. 기존 기기의 폴더 이름을 바꾸면 자동 실행이 중단된다.

## Git 소스에서 준비하기
현재 동작 중인 Pi의 설치 폴더는 보존한다. 아래 명령은 별도 복제한 저장소의 `aicane-v2`에서 실행한다. 실행 파일과 모델은 Git에서 제외했다. 기존 V2 ARM64 배포본에서 아래 세 파일을 같은 상대 경로로 복사해야 한다.

- `lib/libonnxruntime.so.1`
- `models/det.onnx`
- `models/rec_korean.onnx`

Pi에서 I²C를 활성화한다. GPS는 `sudo raspi-config` → Interface Options → Serial Port에서 로그인 셸은 No, UART 하드웨어는 Yes로 설정하고 재부팅한다. `sudo fuser -v /dev/serial0`에 login이 보이면 GPS 데이터를 다른 프로세스가 읽을 수 있다. NMEA/no-fix는 위치 미확정, no-bytes는 최근 3초간 수신이 없는 상태다.

```bash
sudo apt install build-essential pkg-config libopencv-dev libcurl4-openssl-dev libjpeg-dev bluez python3-dbus python3-gi util-linux procps
sha256sum -c assets.sha256 && cp -n config.example.json config.json && ./build.sh
python3 -B -m unittest discover -s ble
```

검증과 빌드가 성공한 경우에만 실행한다. 자동 실행 설치 스크립트는 `/home/elpis/aicane-v25`를 전제로 한다. [배선](docs/wiring.md)과 [센서 테스트](docs/sensor_test_plan.md)를 먼저 확인한다.

## 첫 실행
기존 SSH에서 직접 실행 중인 v2.4는 Ctrl+C로 종료한다. 구버전이 자동으로 부팅되는 경우 아래 stop은 이번 부팅에만 적용된다.
```bash
# 배포본은 ~/aicane-v25, 소스 빌드는 ./build.sh를 실행한 폴더에서 진행
if [ -f SHA256SUMS ]; then sha256sum --quiet -c SHA256SUMS || exit 1; fi
sudo systemctl stop aicane-v24
sudo systemctl start bluetooth
sudo bluetoothctl power on
sudo ./run.sh
```
기존 Pi의 bluez, python3-dbus, python3-gi, util-linux, procps를 사용한다. 새 OS는 64비트, glibc 2.35 이상이어야 한다.
개인 터미널에 표시된 8자리 코드를 앱에 입력한다. SSH를 종료하면 포그라운드 프로그램도 끝날 수 있다. 이 모드는 BLE 링크 암호화와 기기 본딩을 강제하지 않으므로 통제된 환경에서만 쓴다. 연결이 끊기면 PIN을 교체한다. 인증한 기기가 연결된 동안에는 대기 시간으로 만료되지 않는다.
실행 중 t, 숫자키 등으로 명령을 만들 수 없다. 충격 감지 시 실제 앱 경고가 발생할 수 있다. 처음에는 앱의 위치 자동 기록을 끄고, 동의받은 시험 계정으로만 확인한다. 피험자에게 넘어지라고 하거나 기기를 떨어뜨리지 않는다.

## 신호와 한계
- 001 서비스의 002 제어, 005 충격 Read/Notify를 사용한다. 기존 앱에서 길안내 시작 후 STRAIGHT, PREP_LEFT, LEFT, PREP_RIGHT, RIGHT, STOP을 보낸다. BLE result=PLAY는 재생 요청 결과다. 좌우를 실제로 만져 확인한다.
- 전방 LiDAR가 유효하고 150cm 초과여야 방향 진동을 허용한다. 거리 누락 시 방향을 차단한다. 손잡이 진동이 없다고 통행이 가능한 것은 아니다. 20cm 미만이나 센서가 보지 못하는 방향은 판별하지 못한다.
- IMU 저가속도 → 충격 → 기울어진 채 안정된 조건이 맞으면 지팡이 충격 후보를 전송한다. 60초 내 반복 신호는 억제한다. 이전 연락의 성공을 확인하는 절차는 없다. Notify가 실패하면 25초 동안 Read로 조회 가능하다. 휴대폰이 읽지 않으면 신호가 유실된다. 다른 블루투스 기기가 Pi에 연결된 경우 보호를 위해 Notify가 차단될 수 있다.
- 앱에서 인증된 보호자와 위치 권한, 인터넷을 확인한다. 위치 자동 기록을 켜면 앱이 앞에 열린 상태에서 20초 카운트다운 후 서버에 기록을 시도한다. 사용자 낙상을 확정할 수 없다. 201도 메일 수신 보장은 아니다. 화면 잠금·앱 백그라운드에서는 감시를 보장하지 않는다.
- GPS=no-bytes는 Pi 수신 실패다. 앱 길안내와 SOS는 휴대폰 위치를 쓴다. 휴대폰에서 targetText와 OCR 결과를 비교해야 한다. 보드는 도착을 확정하지 않는다. 네트워크·도착·자동 SOS 비활성 로그는 Pi 직접 API에 해당한다. 003/004는 본딩 모드에서만 읽을 수 있다.
- v2.4 기본 배선과 설정이다. BCM17 좌, BCM27 우, I2C 1, /dev/serial0, /dev/video0. 장치별 변경이 있다면 config.json을 대조한다. 기존 인증 키나 사용자 정보는 복사하지 않는다.

## 부팅 자동 실행 (선택)
기존 v2.4 본딩이 유지되어 있고 등록된 폰이 본인 것인지 확인할 수 있을 때 사용한다. 앱이 연결할 때마다 8자리 입력은 필요하지만, 등록한 휴대폰과 저장된 PIN을 함께 확인한다. 자동으로 휴대폰 앱을 실행하지 않는다.
1. run.sh를 Ctrl+C로 종료한다. 기존 파일이 있는지는 sudo test -s /etc/aicane-v24/phone && echo registered 로 확인한다.
2. 등록이 없다면 먼저 아래 최초 본딩 절차를 수행한다. 등록이 있으면 그대로 다음 단계로 진행한다.
3. 아래 명령은 기존 자동 실행을 비활성화하고 새 서비스를 설치한다. 표시된 휴대폰이 맞을 때만 YES를 입력한다.
```bash
cd ~/aicane-v25
sudo systemctl disable --now aicane-v24
./setup-paired.sh
sudo journalctl -u aicane-v25 -n 30 --no-pager
```
4. 비공개 화면에 표시된 PIN을 보관한다. 필요 시 sudo cat /etc/aicane-v25/pin 으로 확인한다. 등록 파일, PIN, 위치, 메일 주소는 공유하지 않는다. 기존 휴대폰에서 앱에 재연결 후 이 PIN으로 확인한다. BLE SERVER READY, BLE AUTH OK, SOS NOTIFY ON, 센서 상태 및 실제 진동을 확인한다. 재부팅 후 다시 검증한다.
5. 서비스가 안 뜨면 sudo journalctl -u aicane-v25 -n 50 --no-pager 와 bluetoothctl show 로 어댑터 전원, 본딩 및 권한을 확인한다. 실패 시 아래 복구 절차를 따른다.

### 최초 본딩 (등록 파일이 없을 때)
다른 사람이 없는 곳에서 SSH 첫 창에 sudo bluetoothctl 을 열고 power on, agent KeyboardDisplay, default-agent, pairable on 을 한 줄씩 입력한다. 두 번째 창에서 cd ~/aicane-v25 후 sudo ./run.sh --enroll 을 실행한다. nRF Connect로 AI-Cane에 연결해 Bond를 누른다. 양쪽 숫자가 같은지 확인하여 승인한다. 첫 창에서 devices Bonded 확인 후 pairable off, quit 을 입력한다. 취소 시에도 pairable off 한다. nRF에서 ac220002에 두 번째 창에 표시된 앱용 8자리 코드를 TEXT 형식 Write Request로 보낸다. BLE ENROLLED를 확인한 후 nRF 연결을 끊고 서버를 Ctrl+C로 종료한다. 이때의 임시 코드는 설치 후 사용할 PIN과 다르다.

### 복구
```bash
sudo systemctl disable --now aicane-v25
cd ~/aicane-v24
sudo python3 -Bu ble/sos_notify.py
```
기존 자동 서비스로 복귀하려면 수동 실행을 종료하고 sudo systemctl enable --now aicane-v24 를 사용한다. 두 버전을 동시에 실행하지 않는다.

## 점검
서비스가 멈춘 상태에서 ./check-system.sh, ./selftest, ./runtime_test "$(mktemp)", python3 -B -m unittest discover -s ble 로 점검한다. hwtest의 sos 명령은 외부 요청용이므로 진단에는 사용하지 않는다. 소스는 source/ 및 ble/에 포함돼 있다. 네이티브 재빌드는 ARM64에서 개발 패키지를 설치한 뒤 ./build.sh 로 수행한다. 재빌드 후에는 배포본 체크섬과 달라진다.
