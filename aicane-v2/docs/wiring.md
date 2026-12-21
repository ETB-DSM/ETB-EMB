# Raspberry Pi 3 B+ 배선
이 표는 계획된 V2 연결 기준이며 실물 배선이 확인됐다는 뜻은 아니다. Orange Pi의 GPIO 번호·UART 번호를 재사용하지 않는다. 핀 번호는 **40핀 헤더의 물리 번호**, BCM 번호는 별도로 표시했다.

**연결을 바꾸기 전 Pi·센서·모터 전원을 모두 끈다.** 먼저 핀 방향, 극성, 공통 GND를 확인한다. GPIO/SDA/SCL/UART는 3.3V 로직이다. 5V 신호를 직접 넣지 않는다.

| 부품 신호 | Pi 물리 핀 / 연결 | 코드 기본값 |
|---|---|---|
| IMU SDA, TF-Luna SDA | 3 / BCM2 | /dev/i2c-1 |
| IMU SCL, TF-Luna SCL | 5 / BCM3 | /dev/i2c-1 |
| MPU6050/6500 전원 | 사용하는 모듈의 3.3V 입력 지원 확인 후 1(3.3V) | 주소 0x68 |
| TF-Luna 전원 | 2 또는 4(5V), 전체 전류 확인 | 주소 0x10 |
| GPS TX | 10 / BCM15(RX) | /dev/serial0 |
| GPS RX | 필요할 때만 8 / BCM14(TX) | 9600bps 기본 |
| 왼쪽 드라이버 SIG | 11 / BCM17 | vibration_gpio = 17 |
| 오른쪽 드라이버 SIG | 13 / BCM27 | vibration_right_gpio = 27 |
| 공통 GND | 6 등 GND 핀 | 센서·모터 전원 GND 공통 |
| USB 카메라 | USB-A 포트 | /dev/video0 기본 |

GPS 보드의 VCC는 실제 모듈 사양에 따라 선택한다. VCC 허용 전압과 UART 출력 전압은 다른 문제다. 5V TX 출력이면 레벨 변환이 필요하다. AD0가 HIGH인 MPU6050은 주소가 0x69일 수 있어 실제 검색값에 맞춰 imu_address를 105로 바꾼다. WHO_AM_I는 MPU6050의 경우 0x68, MPU6500의 경우 0x70이다. 과거 0x72가 나왔던 모듈을 MPU6050이라고 단정하지 않는다.

## TF-Luna 모드 핀
Benewake 공식 매뉴얼의 커넥터 방향 그림과 실제 제품을 대조한 뒤 연결한다. 색상으로 추측하지 않는다.

| TF-Luna 핀 | 기능 | 연결 |
|---|---|---|
| 1 | +5V | 5V 공급 |
| 2 | RXD/SDA | Pi SDA(물리 3) |
| 3 | TXD/SCL | Pi SCL(물리 5) |
| 4 | GND | 공통 GND |
| 5 | Configuration Input | GND에 연결한 상태에서 전원 인가(I2C 모드) |
| 6 | Data ready/output | 현재 코드에서는 미연결 |

1개씩은 주소가 달라 I2C 버스를 공유할 수 있다. 현재 코드는 TCA9548A를 제어하지 않으므로 센서를 TCA의 하위 채널에 연결하면 안 된다. SDA/SCL 풀업이 5V로 연결된 보드는 3.3V 호환 여부와 레벨 변환부터 확인한다.

## 진동모터
GPIO에는 **3.3V 신호로 동작하는 드라이버 입력**을 연결한다. 모터 두 선을 GPIO에 직접 연결하지 않는다. 맨모터라면 적합한 트랜지스터/MOSFET 드라이버와 역기전력 보호, 입력 풀다운을 구성한다. 모듈이라면 내장 드라이버·허용 전원·활성 극성을 확인한다.

모터 전원은 모터 정격에 맞게 공급한다. 항상 5V라고 가정하지 않는다. 두 드라이버의 극성이 같아야 한다. 둘 다 활성 LOW이면 vibration_active_low=true로 설정하고 시험한다. 전원 투입/프로그램 종료 시 모터가 꺼지는지도 확인한다.

## 인터페이스 활성화
Pi에서 sudo raspi-config를 열어 I2C를 켠다. GPS용 시리얼은 로그인 콘솔을 끄고 하드웨어 UART를 켠 뒤 재부팅한다. 보드의 실제 /dev/serial0 링크와 GPIO 칩을 확인한다.

```bash
ls -l /dev/i2c-1 /dev/serial0 /dev/gpiochip*
gpiodetect
gpioinfo
sudo i2cdetect -y 1
```

gpiodetect/gpioinfo는 gpiod 패키지 설치 시 제공된다. 실제 gpiochip0의 offset17이 BCM17인지 확인한다. i2cdetect는 aicane/hwtest가 실행되지 않는 상태에서 짧게 확인한다. 기대 주소는 10, 68(또는 69)이다. 70만 보이면 현재 직접 연결 구성과 다르거나 센서가 응답하지 않는 것이다.

## 전원과 배터리
먼저 Pi에 안정적인 전원을 공급하고 카메라·센서·모터를 하나씩 추가한다. Pi 3 공식 권장 전원은 5V 계열 2.5A이며 주변 장치의 전력 여유도 확인한다. 리튬 배터리는 적합한 보호·충전·안정된 5V 출력 회로를 거쳐 사용한다. 셀을 Pi 5V 핀이나 USB에 직접 연결하지 않는다. 충전·승압 모듈의 정격과 극성은 실물 모델 확인 후 정한다.

통전 확인이 필요하면 커넥터 쇼트를 피한 상태에서 GND 기준 전원선을 측정한다. Pi 쪽 3.3V는 약 3.3V, TF-Luna 공급은 약 5V가 예상되며 SDA/SCL의 유휴 전압은 3.3V 계열이어야 한다. 다른 전압이 보이면 전원을 끄고 원인을 확인한다.

공식 근거:
- [Raspberry Pi GPIO·전원](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html)
- [Raspberry Pi UART 설정](https://www.raspberrypi.com/documentation/computers/configuration.html)
- [TF-Luna 매뉴얼](https://ai.benewake.com/en/resources/technical-documents/tf-luna-user-manual/)
