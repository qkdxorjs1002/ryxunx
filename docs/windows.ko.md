# Windows에서 ryxunx 시험하기

이 프로젝트는 개발 중입니다. 설치 대상은 QEMU의 전용 가상 디스크입니다.
노트북의 EFI 파티션이나 실제 디스크를 VM에 연결하지 마세요.

이미 Mac에서 BootKC를 만들었다면 [Linux와 XNU로 Tahoe 부팅하기](hosted.ko.md)를
따르세요. `hosted-recovery`는 설치 디스크를 연결하지 않으며, `tahoe-hosted`는
설치가 끝난 시험 사본을 임시 계층으로 보호한 뒤 실행합니다.

## 시작하기

Windows에서 Python 3.11 이상과 WSLg를 사용할 수 있는 x86_64 WSL2 Debian 13 환경이 필요합니다.
Debian 기본 계정은 일반 사용자로 설정합니다. QEMU의 CPU 가속에는 WSL에서
`/dev/kvm`을 사용할 수 있어야 합니다. Debian의 기본 및 trixie-backports 패키지 목록을 사용합니다.
기본 빌드 도구는 `build-essential git curl cpio patch pkg-config xz-utils kmod`입니다.

프로젝트 루트에서 PowerShell을 엽니다. 이미 준비된 PC는 `probe`부터 시작합니다.

```powershell
.\Run-VM.cmd setup
.\Run-VM.cmd probe
.\Run-VM.cmd linux
```

`setup`은 사용자 홈의 `~/ryxunx-lab`에 패키지 목록을 저장하고 Debian 패키지를
내려받아 풉니다. 시스템에 커널이나 드라이버를 설치하지 않습니다. 기존 작업 폴더가
있으면 덮어쓰지 않습니다. 공개 제공 소스는 `tools/fetch.sh`가 버전을 확인한 뒤 사용합니다.

`Run-VM.cmd`를 더블 클릭해도 기본 Linux 시험이 실행됩니다. 모든 시험은 WSLg에 QEMU
창을 표시합니다. `probe`는 디스플레이와 KVM 사용 권한을 검사합니다.
WSL의 관리자 권한은 해당 프로세스의 CPU 한도 설정과 일반 계정으로의 전환에만 사용합니다.
커널 모듈은 Linux 시험 VM의 임시 루트에서만 불러옵니다.

### CPU 사용 한도

기본값은 CPU 한도를 적용하지 않습니다. 팬 소음을 줄이려면 실행할 때
`--cpu-percent 65`를 붙이면 됩니다. 이때는 논리 프로세서 한 개의 65%로
제한됩니다. 24스레드 환경에서는 전체 CPU 용량의 약 2.7%에 해당합니다.
WSL의 cgroup v2가 20ms마다 13ms의 CPU 시간을 배정합니다.
이 그룹의 빌드 프로세스와 여러 시험 VM이 한도를 공유합니다. Windows의 팬 제어와
전원 프로필은 변경하지 않습니다. 호스트의 화면 출력과 디스크 처리 비용까지 측정하는 지표는 아닙니다.

```powershell
.\Run-VM.cmd probe --cpu-percent 65
```

`probe`로 기존 VM에도 한도를 적용할 수 있습니다. 10부터 400까지 지정할 수 있으며
100은 논리 프로세서 한 개에 해당합니다. 새 창을 열 때 원하는 값을 다시 지정하세요.
`--cpu-percent 0`은 새 프로세스에 한도 적용을 생략합니다. 이미 실행 중인 VM의 한도는 유지됩니다.
`cpu.max`가 제공되지 않는 환경에서 제한을 요청하면 실행을 중단합니다.

## 이 PC의 장치 구성으로 검사하기

`Run-VM.cmd linux --drivers --mirror`는 GPD Pocket 4에서 읽은 PCI 클래스와 USB 인터페이스,
ACPI 호환 ID를 선택한 Linux 커널의 `modules.alias`와 대조합니다. `portrait`, `check`,
`gpu-air`에도 `--drivers`를 붙일 수 있습니다. `--open-xnu`와 함께 쓰면 장치 검사와
공개 커널 시험을 같은 VM에서 진행합니다.

처음 실행할 때 Debian 13의 서명된 `non-free-firmware` 배포 목록으로
[AMD](https://packages.debian.org/trixie/firmware-amd-graphics),
[Intel](https://packages.debian.org/trixie/firmware-iwlwifi),
[Realtek](https://packages.debian.org/trixie/firmware-realtek) 패키지를 검증합니다.
WSL 사용자의 `~/ryxunx-lab/firmware`에 파일과 이용 조건을 저장합니다.
시스템에 패키지를 설치하지 않으며 이후에는 로컬 파일의 SHA-256을 확인합니다.
이 옵션을 사용한 VM의 initramfs와 패키지 파일은 외부에 공유하지 마세요.

이 PC에서 확인한 NVTK0603의 호환 ID는 `PNP0C50`입니다. Radeon은 디스플레이 클래스,
USB 컨트롤러는 xHCI와 USB4 클래스, Bluetooth는 무선 컨트롤러 클래스까지 확인합니다.
VM은 부팅과 두 절전 복귀 시점에 모듈 19개가 적재됐는지, 펌웨어 파일을 모두 읽을 수 있는지
검사합니다. 펌웨어 수는 하드웨어 리비전별 후보를 포함하며 배포판에 따라 달라집니다.
물리 장치에 바인딩됐거나 특정 펌웨어가 실제로 선택됐다는 뜻은 아닙니다.

## 시험 선택

| 명령 | 확인 범위 |
|---|---|
| `Run-VM.cmd linux` | Linux UEFI 부팅, FKI, 초기 플랫폼, 가로 화면, 입력, 절전, 가상 네트워크 |
| `Run-VM.cmd portrait` | 세로로 연결한 패널과 회전된 화면·입력 좌표 |
| `Run-VM.cmd portrait --mirror` | 1600×2560 패널과 두 번째 1920×1080 KMS 출력의 동시 표시 |
| `Run-VM.cmd check` | 소스·부팅 도구·진단 단위 시험 후 두 방향의 Linux VM |
| `Run-VM.cmd check --kc-data` | 추가로 로컬 Intel 커널 모음을 읽기 전용·실행 불가 페이지로 배치하고 검증 |
| `Run-VM.cmd gpu-build` | 로컬 Mesa·virglrenderer 빌드 및 WSL 자체의 GPU 연산 |
| `Run-VM.cmd gpu` | 화면에 표시되는 별도 Linux VM에서 Radeon 890M의 GPU 내부 연산·래스터화 |
| `Run-VM.cmd gpu-map` | 같은 GPU의 호스트 가시 메모리 할당·공유·읽기 시험 |
| `Run-VM.cmd gpu-drm --local-xnu 해시` | XNU의 호스트 호출, Venus 장치 기능과 제출, AMD 연산 및 오류 대조군 검사 |
| `Run-VM.cmd gpu-air-build` | XNU의 Metal 플러그인과 같은 C 인터페이스를 쓰는 변환 라이브러리와 전용 시험 프로그램 빌드 |
| `Run-VM.cmd gpu-air` | VM에서 보낸 Metal 중간 코드와 버퍼를 이 PC의 Radeon으로 처리하고 읽기 결과 대조 |
| `Run-VM.cmd tahoe` | 별도 Intel CPU 프로필의 Tahoe 복구 환경과 개인 설치 디스크 |
| `Run-VM.cmd tahoe-status` | 꺼진 설치 VM에서 Preboot 단계와 원본 로더를 검사하고 다음 실행 명령 표시 |
| `Run-VM.cmd tahoe-save` | 꺼진 설치 VM의 가상 디스크·UEFI 변수·ID를 한 세트로 복사하고 대조 |
| `Run-VM.cmd tahoe-fork --checkpoint 이름` | 검증이 끝난 사본에서 별도의 쓰기 가능한 시험 VM 생성 |
| `Run-VM.cmd tahoe-msu` | 설치 앱이 저장한 다음 단계 또는 복원용 RAM 디스크로 부팅 |
| `Run-VM.cmd tahoe-start` | 설치 마지막 단계 또는 설치된 시스템의 원본 Intel 부팅 파일 실행 |
| `Run-VM.cmd tahoe-verify` | 설치된 시스템의 일회성 부팅 관찰. `--native-cpu`로 이 PC의 AMD 프로필 선택 |

`--tcg`는 Linux 시험에서만 사용할 수 있는 CPU 에뮬레이션 옵션입니다.
개발 PC의 CPU 특성과 성능을 그대로 검증하는 용도로는 적합하지 않습니다.
Linux 시험의 `RX END OK`만으로 macOS의 부팅이나 UI를 판정할 수 없습니다.

## 직접 빌드한 공개 XNU와 Linux 연결

[Mac과 공개 러너 안내](mac.ko.md)에 따라 복호화한 파일을
`~/ryxunx-lab/transfer/<실행번호>/kernel.compile-check`에 보관합니다.
아래 두 값은 빌드한 실행의 GitHub Actions 번호와 `Open XNU test kernel` 공지에서 가져옵니다.
압축 파일의 해시와 평문 커널 해시는 다릅니다.

```powershell
$build = Read-Host 'Intel XNU 실행 번호'
$digest = Read-Host '평문 커널 SHA-256'
.\Run-VM.cmd check --open-xnu $build $digest --mirror
.\Run-VM.cmd development --open-xnu $build $digest
```

첫 명령은 Linux 안에서 공개 XNU의 초기 플랫폼 코드를 실행합니다.
Linux 모듈을 만들 때 Mach-O 실행 파일의 SHA-256과 함수·구역 범위를 확인합니다.
VM 안에서는 실제로 배치한 전체 메모리 이미지를 다시 대조합니다.
코드와 쓰기 가능한 메모리를 구분하며, 초기 장치 트리 페이지는 네 필드의 값까지
대조한 뒤 읽기 전용으로 바꿉니다. `--kc-data`와 함께 쓸 수 없습니다.

별도 Mac에서 [KDK를 사용해 직접 빌드](mac.ko.md)했다면 GitHub 실행 번호가 필요 없습니다.
WSL의 개인 폴더 `~/ryxunx-lab/local/<소문자 SHA-256>/kernel.development`에 파일을
보관합니다. 디렉터리 권한은 0700, 파일 권한은 0600을 사용합니다. 링크와 타인의 파일,
다른 소스 버전이나 아키텍처, 디스크 없는 검사용 커널은 거부됩니다.

```powershell
$digest = Read-Host 'Mac에서 확인한 kernel.development SHA-256'
.\Run-VM.cmd check --local-xnu $digest --drivers --mirror
```

호스팅용 CPU 초기화가 들어간 빌드는 각 CPU에서 Darwin의 AMD 정보와 Linux의
CPUID 결과를 비교합니다. 이 PC에서 관측한 활성 스레드는 24개, APIC 주소 공간은 32개,
AVX-512 마스크 위치는 832바이트입니다. Darwin의 고정소수점 변환으로 1초에 해당하는
TSC 값을 나노초로 바꾼 뒤 다시 틱으로 변환해 오차를 검사합니다. `checks=28 wake=2`는
CPU별 24회와 잠자기 진입·복귀 두 쌍의 검사를 마친 예입니다.

메모리 초기화를 지원하는 빌드는 Linux가 제공하는 64MiB의 전용 공간과 읽기 전용
EFI 메모리 표를 이용합니다. XNU의 `pmap_next_page`, `pmap_next_page_hi`,
`pmap_next_page_large`로 4KiB 페이지 세 개와 2MiB 범위를 할당합니다. 부팅용 GPT의
두 헤더와 파티션 목록을 이 공간에서 읽고, 절전 전후 512개 페이지의 양 끝과 잔여 페이지
수를 확인합니다. 이 연속성은 게스트 주소 공간 안에서만 성립합니다.

CPU별 GS를 지원하는 빌드는 XNU의 `cpu_number()`와 Linux의 논리 번호를 비교합니다.
테스트 모듈은 CPU마다 한 번 의도한 예외에서 복귀하고, 별도의 vCPU가 보낸 NMI를
Linux에서 처리한 뒤 기존 GS와 페이지 테이블을 복원합니다. `traps=24`는 이 검사의
예상 횟수입니다. 이 경로는 여러 CPU를 순서대로 방문하며 동시 스케줄링을 검증하지 않습니다.

저장장치 시험은 임시 NVMe를 읽기 전용으로 열고, 요청할 때마다 실행을 Linux에 넘겨
데이터를 받아옵니다. 한 번의 검사는 디스크 크기, 기본·백업 GPT 헤더와 두 파티션 목록,
XnuDisk의 8바이트 섹터 판별 읽기 두 개로 구성됩니다. Darwin I/O를 지원하는 빌드는
동기화까지 한 번에 총 14회를 실행합니다. 포인터나 파일 경로는 요청에
들어가지 않습니다. 이 단계는 APFS 파일 시스템을 탑재하지 않습니다.

Darwin I/O 빌드에서는 부팅과 절전 복귀마다 VM의 USB 포인터 이동과 키 눌림·해제도 검사합니다.
태블릿과 키보드는 별도 USB 장치입니다. 시험기는 먼저 목표 좌표가 게스트에
도착했다는 응답을 받고 그다음 키를 보냅니다.
VM의 VT 프로그램이 기록한 4KiB 이하의 표본을 일회성 입력 장치에 전달합니다.
이후 같은 Darwin 안의 전송 및 수신 함수로 Linux의 xnu0에 ARP 요청을 보내 응답을 대조합니다.
전원과 채널, 그래픽 탐색까지 포함한 여섯 드라이버의 오브젝트 빌드와 함수별 실행 검사는 별개입니다. 아직 IOKit의
드라이버 매칭과 macOS 안에서의 실제 장치 사용을 확인하지 못했습니다.

S3 복귀 뒤에도 세션을 유지해 가상 WPA2 단말과 사설 e1000e 케이블을 검사합니다.
별도 네트워크 공간의 Linux IP 스택이 생성한 프레임을 Darwin의 `linux64_net_send`와
`linux64_net_recv`로 전달하고 바이트를 비교합니다. 각 경로에서 방향별로 ping을
세 번씩 실행합니다. `tx`와 `rx`에는 주소 해석 등 추가 프레임도 포함됩니다.

### XNU의 초기 장치 작업 전환

`rx_fki_thread_step`을 포함한 개발 커널에서는 XNU의 `Switch_context`와
`Thread_continue`가 초기 장치 작업을 시작하고 재개합니다. 한 번에 한 CPU가
부트스트랩 스택과 보호 페이지를 둔 16KiB 작업 스택을 사용합니다. Linux가 I/O를
처리하는 동안 작업 스택은 보존됩니다. 이 단계에는 Mach 실행 큐나 BSD 사용자 프로세스가 없습니다.

`RX PASS Darwin threads`의 `jobs`는 시작한 작업 수, `waits`는 응답을 기다린 횟수입니다.
작업이 모두 끝나면 `switches`는 두 수를 더한 값의 두 배입니다. 부팅 시에는 24개
CPU의 디스크 탐색과 별도 NMI 시험으로 25개 작업이 336번 기다리고 722번 전환합니다.
두 차례 절전 복귀와 통신 후 같은 세션에서 누적값을 확인합니다. 모듈을 다시 올리면
계수가 초기화되며 진단 ZIP은 가장 많은 전환을 관찰한 시점의 세 수치만 저장합니다.

### BLE와 콘솔

XnuChan 호출을 갖춘 커널은 FKI 채널 1을 사용합니다. Linux가 가상의 BLE 컨트롤러
두 개와 L2CAP 연결을 관리하고 XNU 초기 플랫폼의 ATT 클라이언트가 배터리 서비스를
찾아 값을 읽습니다. 첫 응답을 두 조각으로 나누고 핸들을 바꿔 재접속한 뒤에도
매회 세 번씩 읽어야 합니다. 길이 오류·중복 열기·조기 종료 후 재연결도 검사합니다.
이 시험에는 실제 무선 장치나 사용자 주변 기기가 참여하지 않습니다.

부팅 직후, 가상 전원 버튼으로 `s2idle`에서 깨어난 뒤, S3에서 복귀한 뒤에
각각 디스플레이와 USB·터치를 확인합니다. QEMU xHCI 재초기화는 로그에 따로 남습니다.
내부 패널의 세로 배치와 144Hz, 두 번째 가상 출력의 60Hz는 KMS의 모드 값입니다.
실제 HDMI 연결, 물리 패널의 재생 빈도, S0 대기 전류는 이 시험에서 측정할 수 없습니다.

가상 배터리의 충전기 연결 상태, 전압, 잔여 에너지는 QEMU 전용 공유 메모리에서
ACPI의 `_PSR`와 `_BST`를 거쳐 Linux 전원 드라이버에 전달됩니다.
Q35의 DSDT 리비전 1은 32비트 연산을 사용하므로 시험 VM에서만
[OVMF의 PCI 주소 범위](https://github.com/tianocore/edk2/blob/master/OvmfPkg/Library/PlatformInitLib/MemDetect.c)를
제한하고 장치 주소를 다시 검사합니다. 이 옵션은 Tahoe 설치 VM에 적용하지 않습니다.

| 확인 시점 | FKI가 읽은 상태 | 전압 | 환산 잔량 | 환산 전류 |
|---|---|---|---|---|
| 처음 부팅 | 75% 방전 | 11.40V | 3,130mAh | −632mA |
| 작동 중 전원 연결 | 76% 충전 | 11.85V | 3,172mAh | +1,046mA |
| 작동 중 전원 분리 | 75% 방전 | 11.40V | 3,130mAh | −632mA |
| 전원 버튼으로 s2idle 복귀 | 76% 충전 | 11.85V | 3,172mAh | +1,046mA |
| S3 복귀 | 75% 방전 | 11.40V | 3,130mAh | −632mA |

절전 중에는 전원 조회 작업도 멈춥니다. VM이 깨어 있으면 Linux가 3초마다 읽고
바뀐 값만 전달합니다. 표의 수치는 가상 배터리의 에너지와 설계 전압 11.5V로
환산한 용량과 순간 전력·전압으로 환산한 전류입니다. 실제 전하량이 제공되면
그 값을 우선합니다. 전원 함수를 포함한 빌드에서는 Darwin의 `ryxunx_power_read`로
읽은 값의 단위와 부호까지 일치해야 `RX PASS Darwin battery`가 출력됩니다.

초기 콘솔을 지원하는 공개 XNU를 연결하면 부팅과 두 절전 복귀 시점에 `/dev/ryxunx-console`에서
읽은 화면을 Linux KMS로 표시합니다. `RX PASS XNU console glyphs`는 QEMU가
표시한 CPU 수, 잔량, 전원 상태, 복귀 횟수 등의 픽셀을 XNU 글꼴과 대조했다는 뜻입니다.
`--mirror`에서는 두 번째 화면의 축소된 글자도 별도로 대조합니다.
이 콘솔은 커널의 초기 동작을 보여 줍니다. Finder와 Dock은 아직 실행되지 않습니다.

두 번째 명령은 별도의 디스크 없는 VM에서 OVMF로 같은 개발 커널의 시동 지점을
검사합니다. 공개 커널 하나만 들어 있는 이 시험 모음에는 Apple의
`corecrypto`와 APFS 확장이 없습니다. 커널 패닉이나 시간 초과는 성공으로 판정하지 않습니다.
부팅 시드 64바이트는 UEFI 난수 프로토콜에서 받습니다. 원본 XNULinux의 공개 공급자를 넣은
실험용 빌드는 이 명령에서만 사용할 수 있습니다. 이 빌드는 `check`에 연결할 수 없습니다.

## Radeon 경로

```powershell
.\Run-VM.cmd gpu-build
.\Run-VM.cmd gpu-air-build
.\Run-VM.cmd gpu-air --open-xnu $build $digest --mirror
```

첫 두 명령은 사용자 홈의 전용 폴더에 Mesa, virglrenderer, Rust, metal2vulkan을 준비합니다.
이전 공개 커널이 없으면 마지막 명령에서 `--open-xnu`와 그 뒤 두 값을 생략할 수 있습니다.
VM 안의 시험 프로그램이 연산을 요청하고 로컬 프로세스가 실제 GPU를 사용합니다.
두 프로세스는 전용 가상 직렬 포트와 연결된 소켓 쌍만 사용하며 수신용 TCP 포트를 열지 않습니다.
직접 작성한 AIR로 세 차례에 걸쳐 각각 1,048,576개의 계산 결과를 대조합니다.
그리기 시험은 전체 화면, 일부 잘린 사각형, 3×5픽셀의 작은 영역을 차례로 그립니다.
GPU 전용 텍스처를 공유 버퍼에 복사하고 매번 2560×1600 BGRA8 픽셀을 전부 비교합니다.
한 픽셀만 바꾼 대조군에서 오류가 정확히 한 개 나오는지도 검사합니다.
두 번째 화면은 VM에 그대로 표시하고, 가상 패널과 미러의 경계와 색을 다시 확인합니다.
오래된 시험용 셰이더 파일만 있으면 `gpu-air-build`를 다시 실행합니다.

### Apple 컴파일러의 결과로 검사하기

[Mac 빌드](mac.ko.md)에서 직접 만든 `panel.metallib`를 개인 WSL 폴더
`~/ryxunx-lab/air-test/msl/<소문자 SHA-256>/panel.metallib`에 0600 권한으로 보관합니다.
두 명령 모두 `gpu-build`와 `gpu-air-build`를 끝낸 환경을 사용합니다. `gpu-drm`은
XNU에 `linux64_hostcall`이 포함돼야 합니다. 첫 실행 때 전용 Mesa 드라이버를 빌드합니다.

```powershell
$digest = Read-Host 'kernel.development SHA-256'
$shader = Read-Host 'panel.metallib SHA-256'
.\Run-VM.cmd gpu-air --local-xnu $digest --metallib $shader --drivers --mirror
.\Run-VM.cmd gpu-drm --local-xnu $digest --metallib $shader
```

`gpu-air`는 원본의 원격 C 인터페이스와 소켓 쌍으로 WSL에서 셰이더를 처리하고 VM에서
결과를 표시합니다. `gpu-drm`은 Linux가 가상 GPU의 렌더 파일과 버퍼를 소유하고
XNU 초기 플랫폼의 호스트 호출을 거쳐 실제 Venus 제출과 완료 신호를 처리합니다.
첫째, 원본 `xnudrmd`와 Linux 직접 조회를 비교해 일곱 기능, 160바이트의 기능 표와
컨텍스트 생성을 확인합니다. 둘째, 전용 Mesa가 보낸 EXECBUFFER와 XNU를 거쳐 서비스가
받은 바이트를 비교하고 VM 안의 렌더 파일에만 제출합니다. Vulkan 명령 본문은
Venus의 공유 큐에 있고, 제출 요청과 큐 알림은 FKI로 이동합니다.

기본 셰이더는 4,194,304개 일치와 4,194,303개 대조군을 세 번 검사합니다.
`--metallib`를 추가하면 이 PC의 Vulkan 프로필로 세 단계를 SPIR-V로 변환해
계산 결과 4,096,000개와 BGRA8 픽셀 4,096,000개를 각각 세 번 확인합니다.
검사 기준을 한 위치만 바꿨을 때 각각 4,095,999개가 일치해야 합니다.
이 경로의 메모리는 GPU 내부에 둡니다. Metal 앱의 사용자 공간 호출, macOS의
IOSurface 공유, 물리 장치에서의 RADV 실행은 별도로 검증해야 합니다.

사용하는 WSL D3D12 기반 Vulkan 드라이버는 비준수 경고를 출력합니다.
Metal과의 부동소수점 반올림 및 색 변환 차이도 남아 있습니다.
Intel macOS의 Metal 프레임워크에서 이 GPU까지 연결되는 시험은 별도입니다.

## Tahoe 설치 자료

사용 권한이 있는 환경에서만 진행하세요. [Apple의 다운로드 안내](https://support.apple.com/ko-kr/102518)와
[Tahoe 사용권 계약](https://www.apple.com/legal/sla/docs/macOSTahoe.pdf)을 확인하세요.
설치 화면의 약관은 사용자가 직접 확인합니다. 설치 과정에서
[네트워크 연결이 필요할 수 있습니다](https://support.apple.com/ko-kr/102655).

```powershell
.\Run-VM.cmd media
.\Run-VM.cmd installer
.\Run-VM.cmd tahoe
```

`media`는 Apple 소프트웨어 업데이트 카탈로그와 설치 패키지를 내려받습니다. 카탈로그에서
해당 제품이 사라지면 다른 버전으로 자동 전환하지 않습니다. `media-check`는 같은 파일을
오프라인에서 재검증합니다. Apple 자료는 저장소 밖의 형제 폴더 `../local-media`에만 둡니다.
패키지와 중간 이미지, 읽기 전용 설치 매체에 약 90GB 이상의 여유 공간을 권장합니다.
WSL의 별도 공간에는 실제로 쓴 만큼 커지는 128GiB 가상 디스크도 생성됩니다.

`tahoe`는 Windows의 물리 저장장치를 전달하지 않습니다. WSL의
`~/ryxunx-lab/out/tahoe-vm/target.raw`와 같은 폴더의 가상 펌웨어 변수 및 ID가 유지됩니다.
기존 디스크 파일은 재사용합니다. 디스크 파일·펌웨어 변수·ID 중 일부가 없거나
파일 권한과 크기가 일치하지 않으면 실행을 거부합니다. 사용자 모드 가상 LAN으로 외부 접속을
허용하며, 호스트에서 VM으로 연결하는 포트는 열지 않습니다.

`installer`는 원본 패키지의 검증을 마친 뒤 HFS+ 볼륨에 설치 앱과 전체 패키지를
배치합니다. Apple 파일의 서명을 바꾸지 않습니다. 이미 준비돼 있으면
`installer-check`로 확인합니다. 복구 창이 보이면 다른 PowerShell에서
`.\Run-VM.cmd attach-installer`를 실행해 USB 저장장치로 연결합니다.
명령은 가상 머신 이름과 전용 디스크 경로, HFS+ 파일 크기·무결성,
파일과 가상 장치의 읽기 전용 설정을 확인합니다.

복구 환경의 유틸리티 메뉴에서 터미널을 열고 아래 명령을 실행하면 설치 앱을 열 수 있습니다.

```sh
cd "/Volumes/RYXUNX_TAHOE/Install macOS Tahoe.app/Contents" &&
  codesign -vv -R="anchor apple" MacOS/InstallAssistant &&
  ./MacOS/InstallAssistant
```

이 검사는 실행 파일의 Apple 서명에 한정됩니다. 복구 환경에서 앱 묶음 전체를 검사하면
사용자 정의 제외 규칙에 대한 경고가 나타날 수 있습니다. 약관에 대한 동의나
대상 선택을 자동화하지 않습니다. 오류가 나면 기존 시스템의 보호 기능을 끄지 말고
진단 자료를 확인하세요.

**설치를 이미 시작한 디스크는 다시 초기화하지 마세요.** 설치 단계가 바뀌면
다음 부팅에 필요한 커널 모음과 볼륨을 먼저 확인합니다. `tahoe`는 복구 환경을 열기 때문에
데스크톱을 확인하려고 이 명령을 반복 실행해서는 안 됩니다.

### 설치를 이어가거나 다른 설정으로 시험하기

VM이 꺼진 뒤 승인된 가상 디스크를 확인합니다. 설치 앱이 아직 대상에 부팅 자료를
준비하지 않았거나 디스크가 실행 중이면 검사를 중단합니다. 아래 예시는 현재 상태를
보존한 후 새 시험본을 만듭니다. 희소 파일도 사용 중인 데이터만큼 여유 공간이 필요합니다.

```powershell
.\Run-VM.cmd tahoe-status
.\Run-VM.cmd tahoe-save
$copy = Read-Host 'Private checkpoint 뒤에 표시된 이름'
.\Run-VM.cmd tahoe-fork --checkpoint $copy
$trial = Read-Host 'New trial 뒤에 표시된 이름'
.\Run-VM.cmd tahoe-status --trial $trial
```

표시된 다음 명령 하나만 실행합니다. `--trial`을 생략하면 최초의 개인 VM을 사용합니다.
사용 중인 시험본을 다시 보존하거나 분기할 때는 `tahoe-save`와 `tahoe-fork` 양쪽에
`--trial $trial`을 붙입니다. 저장한 체크포인트는 쓰기 가능한 디스크로 연결하지 않습니다.

| 확인한 상태 | 이번에 사용할 명령 |
|---|---|
| 설치 앱이 만든 BaseSystem 또는 복원 단계 | `Run-VM.cmd tahoe-msu --trial $trial` |
| 마지막 템플릿 이관 또는 일반 시스템 | `Run-VM.cmd tahoe-start --trial $trial` |

각 단계가 종료될 때마다 `tahoe-status`로 다시 확인합니다. 로더는 Preboot의
UUID와 플래그, 커널 모음, 원본 EFI 파일을 확인합니다. 시스템 루트 해시와 서명 파일의
존재만 검사하며 실제 인증은 Apple 부팅 코드에 맡깁니다. 개인 VM에서 26.7.4의
일반 시스템 선택까지 확인했지만 DSMOS 대기 이후 로그인 화면은 확인되지 않았습니다.

### 설치된 상태로만 일회성 부팅

```powershell
.\Run-VM.cmd tahoe-verify --trial $trial
.\Run-VM.cmd tahoe-verify --trial $trial --native-cpu
```

두 명령은 실행 중인 VM과 템플릿 이관 도중의 볼륨을 거부합니다. 전용 가상 디스크는
QEMU의 임시 QCOW2 계층으로 열고 펌웨어 변수는 복사해 사용합니다. 외부 연결은
차단하고, 240초 뒤 시험을 종료하며 임시 변경을 버립니다. AMD 설정은 12코어 24스레드와
144Hz 요청, Intel 비교 설정은 4 vCPU와 60Hz 요청입니다. 실제 화면은 펌웨어 및
커널의 진행 단계에 따라 달라집니다. 설치를 이어가거나 데이터를 남기려면 이 모드를 쓰지 마세요.

## 잠시 멈추거나 문제를 기록할 때

QEMU 메뉴에서 일시정지한 상태는 VM 프로세스가 살아 있어야 유지됩니다.
강제 종료하거나 WSL을 종료하면 메모리에 있던 설치 진행 상태를 잃습니다.
이 구성은 NVMe와 고정 TSC 때문에 실행 중인 메모리 상태의 파일 저장을 지원하지 않습니다.

문제를 겪으면 `Collect.cmd`를 실행합니다. 기본 ZIP은 사용자의 `ryxunx-diagnostics`
폴더에 저장됩니다. [수집 정보와 점검 방법](diagnostics.ko.md)을 참고하세요.
가상 디스크, 펌웨어 파일, 설치 화면, 원본 콘솔 로그, 개인 키는 저장소에 올리지 마세요.
