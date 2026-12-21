# 센서별 확인
아래는 Pi에서 실행한다. 전체 프로그램을 멈추고 한 시험만 실행한다. 명령 성공과 실제 측정값 정상은 구분한다.

## 1. USB 카메라
```bash
v4l2-ctl --list-devices
v4l2-ctl -d /dev/video0 --list-formats-ext
v4l2-ctl -d /dev/video0 --list-ctrls-menus
sudo ./hwtest camera camera-test.jpg
```

Arducam의 여러 video 노드 중 실제 Video Capture가 되는 노드를 선택한다. 카메라가 /dev/video2라면 camera_device를 수정한다. auto는 MJPEG를 먼저, 그다음 YUYV를 시도한다. 자동 협상에서 실제 선택된 해상도·형식을 로그로 출력한다.

사진 파일을 PC로 가져올 때는 PC 터미널에서 현재 Pi의 폴더 경로에 맞춰 실행한다.
```bash
scp elpis@elpis-01.local:~/aicane-v21/camera-test.jpg .
```

호스트 이름이 해결되지 않으면 실제 IP를 사용한다. 결과 사진에 글자가 보여야 다음 OCR 테스트로 간다.

### 화면이 하얀 경우
먼저 렌즈/조명과 자동 노출 설정을 확인한다. 위 --list-ctrls-menus에 표시된 **실제 제어 이름·메뉴 번호·min/max/step**을 사용한다. 모든 카메라가 같은 이름이나 값을 지원하는 것은 아니다.

config.json:
- camera_exposure_mode=-1: 현재 장치 설정 유지. 목록의 실제 자동 노출 메뉴 번호를 입력하면 실행 시 적용한다.
- camera_exposure=-1: 현재 노출 유지. 수동 모드가 지원될 때 목록 범위의 정수로 설정한다.
- camera_gain=-1: 현재 게인 유지. 지원되는 범위만 설정한다.
- camera_discard_frames=3: 예열이 부족하면 10~20 등으로 늘려 다시 사진을 확인한다.

노출 모드를 먼저 선택하고 노출값을 조정한다. 지원하지 않는 값은 오류로 표시하며 조용히 무시하지 않는다. 값 하나 변경 → 사진 저장 → 확인 순서로 진행한다. 지나치게 긴 노출은 움직임 번짐을 만든다.

## 2. LiDAR
```bash
sudo ./hwtest lidar
```

큰 평면 표적을 약 30/60/120/200cm에 놓고 거리값이 실제 거리 변화에 따라 바뀌는지 기록한다. 거리 20~800cm 및 신호 세기 조건을 만족한 표본만 valid=1이다. 20cm 미만은 근거리 사각 영역이며 전방 안전을 보장하지 않는다.

값이 없거나 valid=0이면 5V/GND, SDA/SCL, I2C 모드 핀, i2c_bus=1, lidar_address=16을 확인한다. 빈 공간·반사율·햇빛에 의한 무효값을 무조건 고장이라고 단정하지 않는다. main은 무효값을 Safe로 바꾸지 않는다.

## 3. IMU
```bash
sudo ./hwtest imu
```

정지 시 가속도 크기가 대략 1g이고 방향을 천천히 바꾸면 각 축과 자세가 변해야 한다. WHO_AM_I 불일치라면 실제 칩 모델을 먼저 확인한다. 기울이기만 해서는 낙상 이벤트가 발생하지 않는 것이 의도된 동작이다. 사람을 넘어뜨리거나 보드를 던져 시험하지 않는다. 센서 단품 측정과 낙상 판단의 사람 대상 검증은 별개다.

## 4. GPS
```bash
sudo ./hwtest gps
```

하늘이 보이는 야외에서 고정을 기다린다. no fix는 실내 수신 불가일 수 있다. 아예 데이터가 없으면 UART 콘솔 충돌, /dev/serial0, TX/RX 교차, 모듈 baud를 확인한다. 3초 이상 갱신되지 않은 좌표는 재사용하지 않는다.

## 5. 진동
```bash
sudo ./hwtest vibration
```

출력된 패턴 이름과 실제 진동 횟수·길이를 비교한다. Ctrl+C 종료 후 OFF인지 확인한다. 무반응이면 모듈 전원·공통 GND·드라이버·활성 극성을 확인한다. 단순 모터 회전 성공만으로 모든 안내 패턴 식별이 검증된 것은 아니다.

## 6. OCR
```bash
sudo ./hwtest ocr 3
```

사진에서 먼저 읽을 수 있었던 한국어 간판으로 시험한다. 줄별 confidence와 소요 시간을 기록한다. Pi 3의 OCR 속도·최대 메모리·발열은 현장에서 측정해야 한다. 현재 제공한 모델의 현장 정확도를 새로 검증한 것은 아니다.

통합 OCR은 선택한 목적지 주변의 유효 GPS, 유효 LiDAR의 Safe 상태에서 시작하며 연속 2회 대상 문구가 일치해야 도착 판정을 한다. 네트워크와 GPS를 준비하지 않고 main에서 OCR 문구가 안 뜨는 것은 이 조건 때문일 수 있다.
