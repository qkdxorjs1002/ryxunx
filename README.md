# ryxunx

GPD Pocket 4(G1628-04)에서 [XNULinux](https://github.com/AFK-surf/xnulinux)를
x86_64로 옮기는 실험 프로젝트입니다. Linux가 하드웨어를 관리하고, XNU가 FKI를 통해
메모리·시간·저장장치·네트워크·화면을 사용하는 구조를 따릅니다.
기준 소스는 [Tahoe용 공개 XNU 12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6)입니다.

**현재는 VM 전용입니다.** Linux에서 공개 XNU의 초기 플랫폼, 물리 페이지 할당,
CPU별 상태와 장치 호출까지 검증했습니다.
Linux 위에서 설치된 Tahoe 데스크톱의 반복 부팅과 실제 장치 검증은 남아 있습니다.
이 저장소에는 실기 설치 도구, Apple 시스템 이미지, SDK, KDK, 서명 키가 없습니다.

## 시작하기

[Windows·WSL 시험 안내](docs/windows.ko.md) · [Mac 빌드와 KDK](docs/mac.ko.md) ·
[진단 ZIP 수집](docs/diagnostics.ko.md) · [대상 하드웨어](profiles/g1628-04.json)

Windows의 WSL2 Debian 13, WSLg와 KVM을 사용하는 환경에서 아래 명령을 실행합니다.
첫 준비가 끝난 환경에서는 `setup`을 생략합니다.

```powershell
.\Run-VM.cmd setup
.\Run-VM.cmd probe
.\Run-VM.cmd check --mirror
.\Run-VM.cmd linux --drivers --mirror
```

시험 창은 QEMU의 GTK 화면에 표시됩니다. 기본 Linux 시험은 임시 디스크와 가상 장치만
사용합니다. 공개 XNU를 연결하려면 직접 만든 커널을 준비하고
[`--local-xnu` 또는 `--open-xnu` 절차](docs/windows.ko.md)를 따릅니다. `Collect.cmd`는 결과를 로컬에서
분류해 공유 전 검토할 수 있는 ZIP을 만듭니다.
설치 후 Intel Tahoe의 로그인 세션에서는 `mac/Check-Desktop.command`로 AppKit과
Metal의 기본 동작을 확인할 수 있습니다. 별도 개발 도구가 필요하지 않습니다.

## 검증 범위

| 영역 | 실제로 확인한 동작 | 남은 검증 |
|---|---|---|
| Linux와 XNU | 별도 페이지 테이블에서 Darwin 25 PE, SecureDT, 콘솔, CPU·시계와 64MiB 부팅 메모리 초기화, 24개 CPU별 GS 전환, XNU의 커널 스택 전환과 예외·NMI 복귀 | Mach 실행 큐, BSD, 루트 볼륨, launchd까지 통합 |
| 저장장치 | Darwin에서 Linux에 NVMe 크기·읽기·동기화 요청, 기본·백업 GPT 검사, Intel XnuDisk 오브젝트 빌드 | macOS의 IOStorageFamily 연결 및 APFS 루트 마운트 |
| AMD 부팅 | 별도 VM에서 AMD 1Ah, 12코어·24스레드와 APIC 주소 32개, AVX-512 문맥 2,432바이트, 공개 공급자 등록과 커널 스레드 20개 | IOKit의 플랫폼 드라이버와 CPU 구동, Apple 확장을 포함한 일치하는 개발용 커널 모음 |
| 실제 macOS | 독립 Intel VM에서 복구 시스템의 WindowServer, 디스크 유틸리티, 설치와 복원, 템플릿 이관 후 설치된 26.7.4의 일반 부팅 진입 | DSMOS 대기 해소, 로그인·데스크톱·앱, 반복 재부팅과 장시간 안정성 |
| 네트워크 | 절전 복귀 후 실제 Darwin 송수신 함수를 통과한 가상 이더넷·WPA2 양방향 통신, FKI 채널 1을 통한 두 가상 BLE 컨트롤러의 GATT 읽기와 오류 복구 | macOS IP 스택, AX210, RTL8125, Bluetooth 서비스 연동 |
| 전원 | 작동 중 충전기 연결·분리, 가상 배터리 75%와 76%의 환산 용량·전류를 Darwin에서 대조, s2idle·S3 복귀 후 동일한 PE 세션과 디스크 재확인 | 실제 배터리와 대기 소비 전력, macOS 전원 서비스 |
| 그래픽 | Apple 컴파일러로 만든 자체 MSL을 변환해 XNU/FKI를 통해 Venus 명령을 제출하고 Radeon 890M에서 4,096,000개 계산값과 BGRA 픽셀 대조. 별도 원격 렌더링 경로에서 두 화면 출력 | macOS Metal 앱과 WindowServer에서 Radeon까지의 전체 경로, Venus의 WSL 공유 메모리 |
| 화면·입력 | 두 방향의 2560×1600 논리 화면, 144Hz 가상 모드, 1920×1080 두 번째 출력, USB와 가상 터치 입력 | 실제 HDMI, HSX0324 패널, NVTK0603 터치, USB 절전 유지 |

최종 목표는 전원을 켜면 Linux가 내부에서 장치를 준비하고 XNU가 설치된 macOS를 시작해
로그인 화면과 데스크톱을 처음으로 보여 주는 것입니다. Linux 로그인이나 수동 실행 과정 없이
같은 부팅에서 이 경로가 이어져야 합니다.

`check`의 Linux 테스트, `development`의 디스크 없는 개발 커널,
`tahoe`의 복구 환경과 `tahoe-start`의 설치 시스템은 서로 다른 시험입니다. GitHub Actions의 Intel Mac에서
실행한 Finder·Dock·AppKit·Metal 검사도 러너 자체에 대한 결과입니다.
복구 화면이나 커널 배너 한 번만으로 실기 단계로 넘어가지 않습니다.

## 현재 제약

- 암호 모듈이 없는 단독 공개 XNU는 `vm_map_store_crypto_init`에서 정지합니다.
  원본의 Mbed TLS 기반 공급자를 넣은 별도 개발 빌드는 이 단계를 지나 IOKit의
  ACPI 드라이버 선택 및 MADT 탐색에 도달했습니다. 이후 AppleImage4가 필요한
  신뢰 캐시 초기화에서 멈춥니다. 설치 시스템용 KDK와 혼용하지 않습니다.
- 원본은 [공개 XNU를 직접 빌드](https://github.com/AFK-surf/xnulinux/blob/4c58c382bd8b6af9bd6dafa00ad39a93c5640ff0/README.md#building-and-running)합니다.
  해당 ARM 소스에서는 Intel용 SMC 구현을 찾지 못했습니다. 별도 Intel VM에서
  `Waiting for DSMOS...`와 SMC 응답 거부가 관찰됐습니다. 이 단계와 커널의
  corecrypto 등록은 별개입니다.
- M4 Pro에서 KDK 26.5 25F71과 26.5 SDK로 빌드한 Intel 공개 커널도
  Linux VM에서 시험했습니다. Apple의 인증된 개발용 커널 모음은 아직 생성하지 못했습니다.
- 설치본 26.7.4(25G429)는 Darwin 25.6.0, `xnu-12377.161.15.702.20~3/RELEASE_X86_64`입니다.
  [Apple 공개 소스](https://github.com/apple-oss-distributions/xnu/tags)에서 확인한
  `xnu-12377.121.6`과 버전이 다릅니다. KDK는 개발용 커널과 기호를 제공하며
  이식에 필요한 해당 버전의 전체 XNU 소스는 별도로 확보해야 합니다.
- 설치된 26.7.4를 기존 디스크에 기록하지 않는 임시 VM에서 240초 동안 관찰했습니다.
  AMD 24 vCPU에서는 EFI 인계 후 Darwin 배너가 나타나지 않았습니다.
  Intel 4 vCPU에서는 APFS 루트와 launchd가 확인된 뒤 DSMOS 등록 대기에서 멈췄습니다.
  프로필 간 차이는 CPU 제조사 외에도 있어 원인을 단정하지 않습니다.
- `--drivers`는 GPD 대상으로 선택한 모듈과 로컬 Debian 펌웨어의 무결성을
  검사합니다. 물리 장치를 VM에 넘기거나 실기에 설치하지 않습니다.
- QEMU의 xHCI는 절전 복귀 중 재초기화됩니다. 키보드와 포인터는 복귀 후 다시 시험합니다.
- WSL의 D3D12 기반 Vulkan 드라이버는 시험용입니다. 호스트 메모리 공유 경로의 실패와
  별도 전송 경로의 성공을 구분합니다.
- 진단 ZIP은 장치 분류와 수치, 알려진 이벤트만 포함합니다. 설치 파일, 원시 직렬 로그,
  메모리와 화면 캡처는 공개 저장소에 올리지 마세요.

## 소스와 라이선스

Linux 모듈과 시험 코드는 [GPL-2.0](COPYING)을 따릅니다. Apple 공개 소스 기반 코드는
[APSL-2.0](xnu/APSL-2.0.txt)을 따릅니다. 파일별 SPDX 표시와 의존 프로젝트의 라이선스를
참조하세요. [XNULinux](https://github.com/AFK-surf/xnulinux)의 FKI·화면·그래픽 코드를 사용하며,
x86 전환부에는 [David-Birk의 M0](https://github.com/David-Birk/xnulinux-x86/tree/c9e3d281cbdce0f77ea46c1d562e35bbcb3728a6/m0/stage1)의
별도 주소 공간 전환 코드를 사용합니다. 원본 버전은 [sources.env](sources.env)와
[전환부 빌드 스크립트](tools/world.sh)에 고정돼 있습니다.
