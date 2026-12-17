# ryxunx 진단 자료 수집

**현재는 가상 머신 시험 단계입니다.** Linux와 XNU가 함께 실행한 25G429 복구판에서는
화면과 입력을 확인했습니다. 설치한 Tahoe는 초기 부팅 후 DSMOS를 기다립니다.
원시 로그와 시스템 이미지는 로컬에만 두고, 공유할 때는 아래 요약을 검토하세요.

통합 부팅의 출처는 `hosted-recovery`, `tahoe-hosted` 또는 `tahoe-bridge`로 구분합니다.
서로 다른 VM에서 받은 결과는 합치지 않습니다. 한 세션의 단계가 빠지면 마지막 확인 지점과
다음 확인 항목을 남깁니다. 요약에는 키 입력값, Wi-Fi 이름·암호, BLE 주소, 화면이나 메모리를 넣지 않습니다.

## 한 번에 모으기

프로젝트 폴더나 휴대용 진단 ZIP을 압축 해제한 폴더에서 실행합니다. Python 3.10 이상을 권장합니다. Linux 또는 macOS에서 압축 해제 후 실행 권한이 없다면 `sh ./ryxunx-diag`를 사용하세요.

| 환경 | 실행 | 기본 결과 위치 |
|---|---|---|
| 이 PC의 Windows | `Collect.cmd` 더블클릭 | `%USERPROFILE%\ryxunx-diagnostics\` |
| Intel Tahoe 데스크톱 | `mac/Check-Desktop.command` 더블클릭 | `~/ryxunx-diagnostics/tahoe.*/desktop.zip` |
| Linux, WSL, macOS | `./ryxunx-diag` | `~/ryxunx-diagnostics/` |

Intel Tahoe 데스크톱 검사는 설치 후 해당 Mac 또는 VM의 사용자 세션에서 실행합니다.
Apple 계정, Python, Xcode가 필요하지 않습니다. 압축을 푼 폴더에서 실행 권한이 없으면
`/bin/bash mac/Check-Desktop.command`를 사용하세요. 검사 도구의 창을 세 번 열고
크기와 체크박스를 바꿉니다. Metal은 공유 버퍼에 세 가지 패턴을 채운 뒤 147,456바이트를
비교합니다. 창의 스크린샷이나 키 입력은 저장하지 않습니다. `desktop.zip`에는
OS 버전, 아키텍처, 화면·앱 상태와 장치 종류별 개수를 적은 `desktop.txt`만 들어갑니다.
이 텍스트 파일은 일반 수집기의 `--log`에 넣을 수도 있습니다.

Windows에서는 현재 PC의 장치 상태와 Debian WSL의 `~/ryxunx-lab/out` 아래에 있는 시험 기록을 함께 찾습니다. WSL이 시작될 수 있습니다. Windows 상태만 필요하면 PowerShell에서 `.\Collect.cmd --local-only`를 실행합니다. Linux와 macOS에서는 환경 변수 `OUT`, 프로젝트의 `build/`, 사용자의 `~/ryxunx-lab/out` 순으로 빌드 경로를 결정합니다. 다른 경로를 쓴다면 `--vm`을 지정합니다.

```sh
# 파일을 만들기 전에 필터링 결과만 보기
./ryxunx-diag --preview

# 다른 빌드 경로와 보관한 직렬 로그 추가
./ryxunx-diag --vm "$HOME/ryxunx-lab/out" --log /path/to/serial.log

# 새 ZIP을 저장할 비공개 폴더 선택
./ryxunx-diag --output "$HOME/ryxunx-reports"
```

`--log`는 최대 12개까지 지정할 수 있습니다. Windows에서도 같은 인수를 쓸 수 있습니다. 경로에 공백이 있으면 따옴표로 감싸세요. 프로젝트 폴더 안에는 저장할 수 없습니다. ZIP은 매번 고유한 이름으로 생성하고, 같은 이름의 파일이 있으면 중단합니다. 기본 동작은 관리자 권한과 네트워크 전송이 필요하지 않습니다.

## 문제가 발생했을 때

1. 화면이 멈추거나 장치가 사라진 시각, 직전에 한 동작, 기대한 동작을 간단히 기록하세요. 가능하면 문제가 발생한 상태에서 수집기를 한 번 실행합니다.
2. 강제로 다시 부팅해야 했다면, 다음 부팅 직후 Linux에서 한 번 더 실행합니다. 마지막 두 부팅의 커널 저널과 pstore에 남은 오류를 찾습니다. Linux가 부팅되지 않으면 이전에 저장한 직렬 로그를 다른 시스템에서 `--log`로 전달할 수 있습니다. 보관된 기록이 없으면 사라진 로그를 복구할 수 없습니다.
3. 절전이나 외부 화면 문제라면 전환 전과 후에 하나씩 모읍니다. HDMI 케이블 연결 여부, 어댑터나 도크 사용 여부, 절전 전 배터리 수준, 화면이 돌아오는 데 걸린 시간을 함께 적으면 유용합니다.
4. 각 ZIP의 `summary.txt`와 `report.json`을 먼저 확인하세요. 필요한 묶음만 직접 공유합니다. 저장된 ZIP을 지우면 수집 결과가 삭제됩니다. 원래 로그는 바뀌지 않습니다.

## 결과 읽기

- `summary.txt`는 출처별로 첫 이상 신호와 마지막 사건을 보여 줍니다. 첫 신호가 반드시 원인이라는 뜻은 아닙니다. 파일이 6 MiB를 넘으면 처음과 마지막 구간만 읽고, 줄 번호는 읽은 구간을 기준으로 계산합니다.
- `report.json`의 `system`은 수집기가 실행된 OS의 관찰값입니다. `evidence`에는 출처별 이벤트 횟수와 측정값이 들어 있습니다. 각 출처의 최신 파일이 서로 다른 시험에서 나왔을 수 있습니다. `source_revision`은 수집 시점의 Git 버전입니다.
- `linux-vm`은 FKI 시험용 Linux, `standalone-recovery`와 `standalone-update`는 각각 독립적인 Apple 복구 환경과 업데이트용 환경입니다. `recovery-scanout`은 복구 화면의 실제 픽셀 검사이고, `mac-desktop-probe`와 `mac-metal-probe`는 해당 Mac에서 따로 실행한 검사입니다.
- `null`, `missing`, `permission-denied`, `unavailable`, `tool-missing`, `empty`는 판정할 자료가 없다는 뜻입니다. 장치가 정상이라는 뜻은 아닙니다. 커널 저널 보존 설정과 읽기 권한에 따라 직전 부팅 자료가 없을 수 있습니다.
- `linux.xhci_reinit`은 USB 컨트롤러 재초기화입니다. `linux.resume_input`과 함께 있으면 재초기화 후 입력 시험이 성공했습니다. `xnu.nvme_error`는 Apple NVMe 드라이버의 오류 기록입니다. 루트 볼륨 마운트 여부와 별도로 확인하세요.
- `linux.live_charger`는 켜진 VM에서 전원 연결이나 분리가 확인된 횟수입니다. `linux.darwin_battery`는 같은 가상 배터리의 잔량과 전류를 Darwin에서 읽어 대조한 횟수입니다. `linux.power_refresh_error`가 있으면 절전 이력과 함께 확인하세요.
- 화면의 지원 모드 목록과 실제 활성 모드는 다를 수 있습니다. Windows에서 `wmi_scanout`은 회전 전 해상도이고 `current_display`는 현재 데스크톱입니다. Linux의 `x11_modes`는 X 서버 관찰값입니다. WSL과 가상 GPU에서 보이는 주사율만으로 물리 패널의 실측 주사율을 판단할 수 없습니다.

## 어떤 시험에서 나온 기록인가요

| 진단 이름 | 확인할 수 있는 범위 |
|---|---|
| `linux-vm`, `linux-vm-kernel` | Linux가 제공한 장치, FKI, 초기 XNU 플랫폼, 복귀 후 재초기화 |
| `development-amd`, `development-intel` | 디스크 없는 공개 XNU의 초기 CPU 구성과 스레드 수, 암호 서비스 등록 여부 |
| `standalone-recovery`, `standalone-installed` | 별도 Intel 프로필의 Apple 커널과 복구 또는 설치 시스템의 시동 기록 |
| `standalone-install-efi` | Apple 원본 EFI에서 설치와 복원을 거쳐 XNU로 제어를 넘긴 기록 |
| `standalone-install-direct` | 초기 설치 경로 비교 실험의 과거 기록. 원본 EFI 시험과 구분합니다. |
| `mac-desktop-probe`, `mac-metal-probe` | 해당 Mac의 데스크톱과 가속 시험 |

`linux.linked_pe`는 직접 빌드한 커널의 초기 플랫폼 함수를 호출한 결과입니다.
`linux.xnu_machine`은 같은 커널의 CPU 및 시간 변환 대조 결과,
`linux.fki_gpt`는 기본·백업 파티션 표를 다시 읽어 검사한 결과입니다.
`linux.darwin_disk`와 `linux.darwin_devices`는 Darwin 내부의 여섯 함수를 통해
각각 저장장치 요청과 입력·가상망 요청이 완료됐다는 뜻입니다.
`linux.darwin_wifi`와 `linux.darwin_lan`은 실제 Darwin 송수신 함수와 Linux IP 스택으로
가상 단말까지 왕복한 결과입니다. `linux.darwin_ram`은 페이지 할당과 메모리 보존,
`linux.darwin_gs`와 `linux.nmi_roundtrip`은 CPU별 상태와 NMI 복귀를 확인합니다.
`linux.gpd_boot`, `linux.gpd_s2idle`, `linux.gpd_s3`는 대상 모듈과 펌웨어 파일 검사입니다.
개별 장치에 펌웨어가 적재됐는지는 실기에서 해당 장치의 드라이버 기록과 함께 확인해야 합니다.

`efi.handoff`는 부트 로더가 XNU로 제어를 넘겼다는 기록입니다. `installer.postinstall`은
설치 후 처리, `xnu.normal_os`는 일반 시스템 시작을 의미합니다. 데스크톱 확인에는
실제로 로그인하고 `mac/Check-Desktop.command`를 실행한 결과도 필요합니다.
`installer.signal_error`는 설치를 진행하는 프로세스가 비정상 종료한 경우,
`installer.constraint_error`는 업데이트 서비스의 실행 조건이 거부된 경우입니다.
`xnu.dsmos_wait`는 등록을 기다린 시점에만 찍힙니다. 뒤에 `xnu.dsmos_registered`가
있으면 대기가 해소된 것입니다. `xnu.dsmos_smc_error`는 SMC 응답을 거부한 기록입니다.
`standalone-installed`의 `xnu.normal_os`는 일반 시스템을 선택했다는 의미입니다.
로그인과 데스크톱 실행은 각각 따로 확인합니다. 보안 관련 값이나 원본 로그를 전송하지 마세요.

`linux.darwin_ble`는 두 가상 컨트롤러와 XnuChan을 거쳐 배터리 값을 여섯 번 읽은 결과,
`linux.darwin_ble_recovery`는 길이 오류와 조기 종료 처리 결과입니다.
`linux.darwin_ble_error`가 있으면 ATT 요청의 커널 전달 경로부터 확인합니다.

`installed-sample-amd`와 `installed-sample-intel`은 쓰기 임시층을 사용한 실제 설치본의
부팅 기록입니다. `efi.handoff`만 있고 `xnu.darwin`이 없다면 EFI 이후의 커널 시작을
확인하지 못했습니다. `venus-fki`의 `venus.fki_context`는 GPU 기능 탐색, `venus.fki_submit`은
기본 제출 시험, `venus.fki_msl`은 변환한 자체 Metal 셰이더 결과입니다. 각 세 번의
검사와 `venus.fki_done`을 확인하세요. `gpu.private_metallib`는 별도 원격 렌더링
시험에 사용한 라이브러리의 해시 대조입니다. 파일 내용이나 해시 값은 ZIP에 넣지 않습니다.

`xnu.q35_madt`는 펌웨어에서 CPU 목록을 읽었다는 뜻입니다. 모든 CPU가
실행 중이라는 기록은 별도 항목인 `xnu.q35_online`입니다.
`xnu.image4_error`와 `xnu.amfi_error`는 신뢰 캐시 초기화에 필요한 인터페이스가
준비되지 않았음을 나타냅니다. `xnu.platform_driver_error`는 ACPI용 IOKit 플랫폼 드라이버가 선택되지 않았다는 뜻입니다.
부팅 중 직렬 포트와 커널 진단 버퍼에 동일한 패닉이 남으면 직렬 기록을 한 번만 셉니다.
두 경로 중 하나에만 존재하는 패닉은 표시합니다.
`xnu.crypto_init_error`는 디스크 없는 공개 빌드에서 메모리 맵 초기화 도중
페이지 오류가 났고 암호 서비스가 등록되지 않았음을 함께 확인한 경우에만 남습니다.
이 경우 [KDK 확인 절차](mac.ko.md)를 참고하세요. 등록 상태를 읽지 못했거나
이미 등록된 경우에는 별도 오류인 `xnu.vm_map_error`로 기록합니다.
`gpu.air_compute`는 Metal 중간 코드 시험에서 Radeon이 계산한 값을 검증한 결과입니다.
`gpu.air_raster`는 BGRA8 화면 세 장을 모두 대조했고 `gpu.air_scanout`과
`gpu.air_mirror`는 각 가상 화면에서 패턴을 확인했음을 뜻합니다. Mac 자체의
Metal 그리기 검사는 `mac.raster`로 구분합니다.
이 항목들은 설치한 macOS 전체의 UI와 앱 동작까지 입증하지는 않습니다.
`linux.usb_ids_same`과 `linux.xhci_reinit`은 동시에 나타날 수 있습니다.
USB 장치 번호가 유지돼도 컨트롤러가 복귀 중 초기화될 수 있습니다.

## 비공개 자료

수집기는 장치 모델, 공통 PCI·USB 제품 ID, 드라이버·커널 버전, 배터리와 디스플레이 측정값, 선택한 오류의 분류와 횟수만 남깁니다. 임의의 로그 문장, 계정명, 원본 경로, IP·MAC 주소, SSID, 일련번호, 전체 프로세스 목록, 메모리, 설치 파일과 화면 이미지는 포함하지 않습니다. 장치 조합과 시각도 공유 범위를 고려할 정보입니다.

Linux와 macOS에서 새 ZIP은 소유자만 읽고 쓸 수 있습니다. Windows에서는 개인 폴더의 권한을 상속합니다. 공유 폴더를 직접 출력 경로로 선택하지 마세요. 원본 직렬 로그와 선택적으로 저장한 VM 화면은 이 진단 ZIP과 별개입니다. 공개 저장소에 첨부하지 마세요.
