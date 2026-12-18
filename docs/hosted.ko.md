# AMD PC에서 Linux와 XNU로 Tahoe 부팅하기

이 문서는 GPD Pocket 4의 **가상 머신 시험**을 다룹니다. 실제 디스크에 쓰지 않습니다.
먼저 [Windows 시험 환경](windows.ko.md)을 준비합니다. WSL2 Debian의 일반 계정,
KVM, WSLg, 가상 디스크가 필요합니다. 모든 시험의 QEMU 창이 화면에 표시됩니다.

## 무엇을 확인하나요

| 시험 | 부팅 대상과 근거 |
|---|---|
| `hosted-cpu` | FKI와 x86 전환 코드가 CPU 상태와 사용자 모드 복귀를 보존하는지 검사합니다. Apple 이미지가 필요 없습니다. |
| `hosted-kernel` | Linux에 맞게 빌드한 공개 XNU 하나를 메모리에 올려 Darwin 초기 진입을 확인합니다. |
| `hosted-kc` | 장치 확장을 함께 링크한 BootKC가 IOKit과 BSD를 초기화하는지 확인합니다. 루트 디스크를 제공하지 않습니다. |
| `hosted-recovery` | Apple의 25G429 BaseSystem 사본 하나만 연결합니다. WindowServer 실행, 언어 선택 창의 실제 픽셀과 입력을 대조합니다. |
| `tahoe-hosted` | 설치 완료한 시험본의 APFS System 볼륨과 스냅샷을 Linux에서 XNU로 넘깁니다. 서명된 루트, SIP, launchd, 일반 부팅을 한 세션 안에서 확인합니다. |

`tahoe-start`와 `tahoe-verify`는 Apple EFI 경로를 따르는 독립 비교 시험입니다.
복구 UI, 비교용 VM, Intel CI에서 본 Finder나 Dock은 설치본의 데스크톱 검증에서 제외합니다.
설치본의 `RX PASS installed-system early boot only`는 초기 부팅에만 해당합니다.
`Waiting for DSMOS...`가 이어지고 보호된 프로세스가 실행되지 않으면 로그인이 보류됩니다.
이 프로젝트는 SMC 키를 수집하거나 포함하지 않습니다.

## 빌드 버전과 보관 위치

- [XNULinux](https://github.com/AFK-surf/xnulinux)의 Linux 장치 관리 및 FKI 설계를 따릅니다.
  x86 전환 코드와 IOKit 장치는 [xnulinux-intel 고정 버전](https://github.com/Dippy1234/xnulinux-intel/tree/b2245ce0ce368e4dff0bb647c91011202e8a130a)에서 가져옵니다.
  무선 인터페이스 정의는 [itlwm의 고정 버전](https://github.com/laobamac/itlwm/tree/83c423ec5e9791d4f0a5a42cc97e98133642230a)을 사용합니다.
  각 원본과 패치에는 각자의 라이선스가 적용됩니다.
- 커널 소스는 [xnu-12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6)입니다.
  개발 빌드의 Darwin 버전은 25.5.0입니다. 26.5 KDK(25F71)의 참조 커널과 헤더를 사용합니다.
- 일반 부팅과 복구의 사용자 공간은 Intel Tahoe 26.7.4(25G429)입니다.
  APFS, 보안 정책, 암호 모듈과 tmpfs 등은 해당 빌드의 KDK에서 사용합니다.
  이 조합에는 파일 교환 전후의 MAC 정책 알림과 ABI 검사가 들어갑니다.
  모듈을 섞어도 된다는 일반적인 호환성 보장은 없습니다.
- 커널 모음은 x86 로더 전용 형식입니다. Apple 공식 EFI용 커널 모음과 대체할 수 없습니다.
  원본 설치 이미지와 시험 디스크는 PC에, KDK 및 SDK는 Mac에 보관합니다.
  Apple 확장이 포함된 BootKC는 양쪽의 비공개 폴더에만 두세요.
  Git, CI 입력, GitHub 아티팩트와 진단 ZIP에 넣지 않습니다.

## 1. 개인 Mac에서 만들기

[Mac 준비 안내](mac.ko.md)의 Xcode·SDK와 25F71 KDK를 준비합니다.
25G429 KDK는 지정한 DMG 파일에서 읽고 크기와 SHA-256, 이미지 무결성 및 패키지의 Apple 서명 체인을 검사합니다.
이 스크립트는 패키지를 설치하지 않습니다. 디스크 이미지 연결은 읽기 전용입니다.
경로에 공백이 없는 개인 작업 폴더를 저장소 밖에 지정합니다.

```sh
export KDKROOT="$HOME/ryxunx-private/KDK_26.5_25F71.kdk"
export RX_SDKROOT=/Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
python3 mac/kdk.py check-host
bash mac/build-hosted.sh \
  "$HOME/ryxunx-private/Kernel_Debug_Kit_26.7.4_build_25G429.dmg" \
  "$HOME/ryxunx-private/build"
```

각 실행은 새 `ryxunx.XXXXXXXX` 폴더를 만듭니다. 빌드가 끝나면 `Private VM input`의 위치와
`Private BootKC SHA-256`을 확인합니다. 전체 재빌드에 필요한 공개 소스는 Git에서 버전을 고정해 가져옵니다.
미리 내려받은 공개 Apple 소스 아카이브 3개가 있으면 `RX_APPLE_INPUTS`로 디렉터리를 지정할 수 있습니다.
구성 파일과 빌드 로그는 해당 작업 폴더에 둡니다.

## 2. BootKC 하나만 가져오기

PC의 Debian WSL에서 저장소 루트로 이동합니다. `my-mac`은 본인이 설정하고 호스트 키를 확인한 SSH 별칭입니다.
실제 해시와 빌드 디렉터리 이름으로 바꿉니다. Windows PowerShell의 문자열 파이프에 바이너리를 통과시키지 마세요.

```sh
digest='출력된 64자리 소문자 SHA-256'
ssh -T -o StrictHostKeyChecking=yes my-mac \
  'cat "$HOME/ryxunx-private/build/ryxunx.XXXXXXXX/collection/BootKC.kc"' |
  python3 -m hosted.receive "$digest"
```

수신기는 해시, x86 파일셋과 추가 주소 슬롯을 확인하고
`~/ryxunx-lab/hosted/<해시>/BootKC.kc`를 권한 600으로 생성합니다.
같은 위치의 기존 파일은 덮어쓰지 않습니다. 전송 해시만으로 코드 서명을 대신할 수 없습니다.

## 3. 화면과 입력을 시험하기

[Windows 안내](windows.ko.md)에 따라 저장소와 나란히 둔 `local-media`에
공식 25G429의 `BaseSystem.raw`를 준비합니다. WSL 일반 사용자로 준비한 뒤
아래 명령은 Windows PowerShell의 저장소 루트에서 하나씩 실행합니다.

```powershell
$kc = '출력된 64자리 소문자 SHA-256'
.\Run-VM.cmd hosted-cpu
.\Run-VM.cmd hosted-kc --collection $kc --vcpus 4
.\Run-VM.cmd hosted-recovery --collection $kc --vcpus 8 --mirror
.\Run-VM.cmd hosted-recovery --collection $kc --vcpus 8 --right-up --mirror --sleep-test both
```

- 가상 CPU 토폴로지는 12코어·24스레드입니다. `--vcpus`는 그중 XNU에 배정하는 논리 CPU의 수입니다.
- `--right-up`은 1600×2560 패널의 물리 배치를 재현합니다. 실제 화면의 위쪽이 오른쪽에 있어
  QEMU 창에서는 옆으로 보입니다. XNU와 보조 모니터는 2560×1600 논리 좌표를 사용합니다.
- `--mirror`는 보조 출력 1920×1080의 실제 픽셀과 양쪽 여백을 주 화면의 픽셀과 대조합니다.
  QEMU의 출력 모드와 KMS 타이밍은 실물 HDMI 연결이나 패널의 실측 주사율을 보증하지 않습니다.
- 복구판은 언어 선택 화면을 기다렸다가 방향키와 마우스, 터치로 선택을 시험합니다.
  두 번째 가상 USB 마우스를 연결해 움직이고, 분리한 뒤 기존 마우스로 다시 움직입니다.
  자동 검사가 끝날 때까지 입력하지 마세요. 자동 검사는 언어 선택을 확정하거나 설치를 시작하지 않습니다.
- `--sleep-test`는 복구판에서만 쓸 수 있습니다. `s2idle`, `deep`(S3), `both`를 받습니다.
  가상 전원 버튼을 눌러 Linux가 XNU의 CPU들을 안전한 지점에서 대기시킨 뒤 저장장치를 동기화합니다.
  S3에서 CPU 시간 카운터가 초기화되면 Linux가 측정한 경과 시간을 바탕으로 XNU 기준 시간을
  다시 맞춘 후 각 CPU의 타이머를 시작합니다. 이전 커널 모음은 이 절전 인터페이스를 지원하지 않습니다.
  복귀 후 Linux의 절전 성공 횟수, 장치 존재, 같은 부팅의 XNU 전원 정보, 새 WindowServer 화면을 확인합니다.
- `--observe-seconds`는 XNU 실행 한도를 180초(기본값), 600초 또는 1200초로 설정합니다.
  수동 점검 시에는 긴 시간을 선택하세요. 이 한도가 지나면 시험용 커널 실행과 임시 VM이 종료됩니다.

### 복구판에서 macOS API 확인하기

```powershell
.\Run-VM.cmd hosted-recovery --collection $kc --vcpus 8 --frameworks --observe-seconds 1200
```

`--frameworks`는 WSL의 LLVM 19로 직접 만든 Intel 진단 앱 하나를 가상 유선망에 제공합니다.
설치본과 외부 네트워크는 연결하지 않습니다. 실행기에 표시된 `rxprobe SHA256` 뒤의 64자리를
아래의 `digest` 값에 넣으세요. 언어 선택 검사가 끝나면 복구 유틸리티의 터미널에서 실행합니다.

```sh
digest='해당 실행에서 출력된 SHA-256'
mkdir -m 700 /tmp/rxlab && cd /tmp/rxlab &&
  curl -fsS --max-time 8 http://198.51.100.1:8080/rxprobe -o rxprobe &&
  echo "$digest  rxprobe" | sha256sum -c - &&
  chmod 700 rxprobe && codesign -v rxprobe && echo verified
```

`rxprobe: OK`와 `verified`를 모두 확인하세요. 임시 서명은 개발자 신원을 증명하지 않습니다.

```sh
./rxprobe wifi
./rxprobe metal
./rxprobe venus
./rxprobe ble
./rxprobe pointer
./rxprobe display
```

CoreWLAN은 `en1`의 전원과 현재 채널을 읽습니다. 채널 0일 때는 연결을 확인할 수 없습니다.
Metal은 기본 장치가 있을 때만 명령 큐에서 버퍼를 세 번 채운 뒤 양쪽 경계를 포함한 모든 바이트를 대조합니다.
Venus는 `--venus`를 함께 선택한 경우에만 사용할 수 있습니다. 일반 프로세스에서
XnuDrm 서비스를 세 차례 새로 열고 장치 기능, 프로토콜과 컨텍스트를 확인한 뒤 닫습니다.
명령 제출이나 Metal 장치 검색 결과와 구분합니다.
CoreBluetooth는 중앙 관리자 콜백과 상태를 함께 보고합니다. 상태 5가 전원 켜짐입니다.
상태 2는 BLE 중앙 역할을 사용할 수 없다는 뜻입니다. 복구판에서만 `--uart-profile`을
추가해 상위 Intel 포크의 MacBookPro16,2 가상 UART 구성을 비교할 수 있습니다.
이 경우 `hw.model`도 바뀝니다. GPD 기본 구성 및 설치본과 구분하세요.
`pointer`는 현재 왼쪽 버튼 상태와 HID·세션별 누름, 해제, 이동, 끌기 횟수를 표시합니다.
`display`는 CoreGraphics의 주 화면 픽셀 수, 논리 크기와 공칭 주사율을 읽습니다.
주사율이 0이면 보고되지 않은 값으로 취급합니다. 실물 패널의 초당 프레임 수는 따로 측정해야 합니다.
장치 인식 여부와 실제 주변 기기 연결, 하드웨어 가속 여부는 따로 확인해야 합니다.
실행 한도가 지나면 앱과 임시 폴더도 VM과 함께 사라집니다.

## 4. 설치한 시스템 시험하기

`tahoe-status`가 일반 부팅으로 분류한 시험 사본을 사용합니다.
`$trial`에는 [분기 도구](windows.ko.md)가 출력한 이름을 입력합니다.
복구판 시험과 같은 디스크를 공유하지 않습니다.

```powershell
$trial = 'trial.abcdefgh'
.\Run-VM.cmd tahoe-status --trial $trial
.\Run-VM.cmd tahoe-hosted --collection $kc --trial $trial --vcpus 4
.\Run-VM.cmd tahoe-hosted --collection $kc --trial $trial --vcpus 8 --venus
.\Collect.cmd
```

가상 머신을 시작할 때 QMP로 쓰기용 임시 계층과 읽기 원본의 관계부터 확인합니다.
설치본에는 APFS 볼륨 그룹, System UUID, Preboot 매니페스트와 루트 해시가 필요합니다.
복구판은 한 개의 BaseSystem 볼륨만 허용합니다. 두 경우 모두 가상 디스크에 기록한 변경은
세션이 끝나면 사라집니다. 커널이 멈춰도 로그인 셸은 열지 않습니다.

`--venus`는 이 PC에서 준비한 Vulkan ICD와 virtio GPU 전송을 사용합니다.
화면은 별도의 KMS 장치가 표시합니다. 가상 GPU는 렌더링용으로 연결하며 실제 PC의
Radeon 890M은 내장 GPU입니다. 가상 렌더 슬롯 번호로 물리 장치 수를 판단하지 마세요.
컨텍스트 생성, 개별 셰이더 계산, Metal 앱의 렌더링과 최종 표시를 별도로 검사합니다.
`AppleGPUWrangler`나 `XnuDrm`이 올라왔다는 기록만으로 Metal 가속을 판정하지 않습니다.

## 장치 검증 범위

| 장치 | 가상 환경에서 확인할 것 | 남은 실기 검증 |
|---|---|---|
| LAN | 가상 e1000e 두 개와 XNU `en0`, DHCP, ARP, 양방향 ICMP | RTL8125와 PHY, 링크 속도 |
| Wi-Fi | mac80211_hwsim과 XNU `en1`, IO80211 검색, WPA2 인증, DHCP, 재접속 | AX210 펌웨어, 채널·대역, 로밍 |
| BLE | VHCI와 FKI의 H4 프레임, 시험용 GATT 배터리 서비스 | AX210 USB 전송, 앱의 검색·연결과 실제 주변기기 |
| 배터리 | 가상 ACPI 전원 → Linux power_supply → FKI → IOPMPowerSource → `pmset` | 실제 충전량, 수면 전류, 덮개와 전원 버튼 |
| 입력 | 가상 xHCI 키보드·마우스와 별도 10점 터치, 회전 좌표, 기본 선택 | USB 허브, 펜 및 NVTK0603의 물리 좌표와 손바닥 억제 |
| 화면 | 144 Hz KMS 모드, 회전, 16:10에서 16:9로 비율 유지 미러링 | 내장 패널의 실측 주사율과 밝기, HDMI 핫플러그 |

시험망은 외부 라우터와 DNS를 제공하지 않습니다. Wi-Fi 메뉴에서 인터넷이 없다는 안내가 정상입니다.
전용 가상 AP의 암호는 해당 VM이 실행되는 동안만 존재합니다. 개인 Wi-Fi 계정은 필요 없습니다.

## 결과 확인

`Collect.cmd`로 만든 ZIP의 요약과 JSON에서 부팅 출처를 먼저 확인합니다.
`hosted-recovery`와 `tahoe-hosted`의 결과는 따로 표시됩니다. 원시 직렬 로그는 PC의
`~/ryxunx-lab/out/`에만 남고 같은 종류의 다음 실행에서 갱신됩니다.
커널 패닉, 누락된 부팅 단계, SMC 대기, 인증 문제나 전원 전환 실패를 확인할 때는
[비공개 진단 안내](diagnostics.ko.md)를 참고하세요.
