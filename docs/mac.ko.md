# 별도 Mac에서 Intel Tahoe 커널 검사와 빌드

이 문서의 `kmutil` 시험은 같은 버전의 26.5 시스템과 KDK가 필요합니다.
GPD의 Linux·FKI 가상 머신에서 설치한 26.7.4를 시험하려면
[통합 BootKC 빌드 절차](hosted.ko.md)를 사용하세요. 이 경로는 25F71 참조 헤더와
별도의 25G429 KDK를 목적에 맞춰 검사한 뒤, 전용 로더가 읽는 파일을 생성합니다.

이 작업은 파일만 만듭니다. 가상 머신, Mac의 부팅 설정, 시스템 볼륨, NVRAM과 보안 정책은
변경하지 않습니다. 기존 시스템 디스크에 설치하는 명령도 포함하지 않습니다.

## 어떤 버전을 준비하나요

| 구성요소 | 기준 |
|---|---|
| 공개 XNU | [xnu-12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6), Darwin 25.5.0 |
| KDK | [Apple Developer 다운로드](https://developer.apple.com/download/all/?q=Kernel%20Debug%20Kit)에서 Kernel Debug Kit 26.5 build **25F71**. x86_64 커널이 있어야 합니다. |
| 커널 모음의 대상 | KDK와 빌드 번호가 같은 Tahoe 26.5의 로컬 시스템 볼륨 |
| 툴체인 | Xcode와 macOS SDK 26.x, Python 3, Git, CMake, Ninja |
| 결과 폴더 | 기본값 `~/ryxunx-build/intel-tahoe-…`. 실행할 때마다 새 폴더를 만듭니다. |

[Apple의 XNU 빌드 안내](https://github.com/apple-oss-distributions/xnu/blob/xnu-12377.121.6/README.md)에
따르면 Intel의 소스 컴파일 자체에는 KDK가 필수는 아닙니다. 이 프로젝트에서 KDK를
사용하는 목적은 헤더와 참조 커널의 호환성 확인 및 `kmutil create`를 통한 개발용
커널 모음 생성입니다. 26.7.4 복구 이미지의 커널 모음은 다른 빌드이므로 섞지 않습니다.

## 1. 사전 점검

터미널에서 저장소 루트로 이동한 뒤 실행합니다. Finder에서는
`mac/Check-KDK.command`를 열 수 있습니다. 여러 키트 중에서는 정식 25F71을 우선합니다.
다른 26.5 키트는 소스 태그와 참조 커널, 대상 볼륨이 모두 일치해야 합니다.

M4 Pro 등 Apple Silicon에서도 Mac 자체의 OS를 바꿀 필요가 없습니다. 먼저 아래 검사를
실행하세요. 임시 파일로 x86_64 Mach-O 오브젝트를 만들어 검사하고 바로 정리합니다.
대상 볼륨이나 Intel 프로그램 실행은 필요 없습니다. KDK 파일 자체는 로컬에 둡니다.

```sh
python3 mac/kdk.py check-host
```

Xcode가 여럿이면 해당 터미널의 `DEVELOPER_DIR`로 지정할 수 있습니다.
M4 Pro에서 Xcode 27.0과 Command Line Tools의 26.5 SDK를 함께 사용해
Intel 커널과 IOKit 오브젝트를 빌드했습니다. 이 구성에서는 아래처럼
설치된 SDK를 지정합니다. 시스템의 기본 Xcode 선택은 유지됩니다.

```sh
export RX_SDKROOT=/Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
python3 mac/kdk.py check-host
```

전체 커널 모음 단계에는 **Intel용 Tahoe 26.5 (25F71)** 시스템 볼륨이 필요합니다.
다음 명령은 현재 루트가 대상과 일치하는 경우에만 사용합니다.

```sh
python3 mac/kdk.py check
```

키트가 여럿이거나 현재 Mac과 다른 시스템을 대상으로 하는 경우 실제 경로를 지정합니다.
아래 경로는 정식 배포판 예시입니다.

```sh
export KDKROOT=/Library/Developer/KDKs/KDK_26.5_25F71.kdk
python3 mac/kdk.py check --volume "/Volumes/Tahoe 26.5"
```

확인 항목은 참조 커널의 x86_64 슬라이스와 소스 태그, SDK, 빌드 도구, 대상의
`SystemVersion.plist`와 확장 폴더입니다. 헤더는 그룹별로 표시합니다. 키트마다
들어 있는 헤더가 다를 수 있으므로 빠진 항목은 같은 빌드의 정식 헤더로 보완합니다.

## 2. 로컬 컴파일

```sh
python3 mac/kdk.py build
```

필요한 헤더를 별도 보유한 경우 `--headers /경로/헤더상위폴더`를 추가합니다.
그 폴더 아래에서 `TrustCache/API.h`, `CoreEntitlements/V2/{API,Kernel}.h`,
`CodeSignature/Entitlements.h`를 찾습니다. XNU의 make 처리에 공백이 섞이지 않도록
KDK와 빌드 폴더에는 공백이 없는 경로를 사용합니다. 개발용 SDK 사본에만 변경을 적용합니다.
25F71의 경우 KDK와 KDK SDK의 두 페이로드가 같은 디렉터리 트리에 있어야 합니다.
검사기가 Kernel.framework의 `PrivateHeaders/platform`과
`System/Library/KernelSupport`에 분리된 CoreEntitlements 헤더를 찾아 작업 폴더에서 합칩니다.

기본 빌드는 공개 저장소의 고정 커밋을 사용합니다. `RX_APPLE_INPUTS`를 지정하면
`xnu-12377.121.6.tar.gz`, `AvailabilityVersions.tar.gz`, `libdispatch.tar.gz`를
그 폴더에서 읽고 [빌드 스크립트](../mac/kernel.sh)의 SHA-256과 대조합니다.
다른 의존성은 여전히 네트워크가 필요할 수 있습니다.

`kernel.compile-check`는 이전 공개 TrustCache 헤더를 사용한 결과입니다. 소스 호환성과
격리된 디스크 없는 초기 부팅 시험에만 사용하며 아래의 KDK 모음 입력으로 받지 않습니다.
`kernel.development`가 생성돼도 사용자 공간까지 실행해 보기 전에는 호환성을 확정할 수 없습니다.

## 3. 개발용 커널 모음

```sh
python3 mac/kdk.py collection --volume "/Volumes/Tahoe 26.5"
```

이미 직접 빌드하고 호환성을 확인한 Intel 개발 커널이 있으면
`--kernel /경로/kernel.development`를 지정해 컴파일을 생략할 수 있습니다.
별도 경로를 지정하지 않은 대상 볼륨은 현재 Mac의 `/`입니다. 이 경우에도 같은 버전과
빌드가 맞아야 합니다. 결과 경로는 새 작업 폴더 아래 `collections`로 고정됩니다.

Apple의 Intel 공개 XNU 안내에 따라 링크할 수 없는 AppleIntelTGLGraphicsFramebuffer는
모음에서 제외합니다. Apple의 인증 검사를 켠 상태에서 유효한 KDK와 서명이 필요합니다.
`kmutil`에서 거절하면 오류를 기록하고 중단합니다.
사용자 폴더에만 전개한 25F71 키트로는 실제로 `Missing Developer Kit`가 발생했습니다.
키트 내부의 버전 정보와 확장만으로는 완전한 시스템 볼륨을 대신할 수 없습니다.

성공 시 `BootKernelExtensions.kc`, `SystemKernelExtensions.kc`, `manifest.json`이
생성됩니다. 검사기가 실제 Mach-O 멤버를 열어 커널·corecrypto·AppleImage4·AMFI·APFS가 모두 있는지
확인합니다. 이 단계는 모음의 구조와 구성만 검사합니다. Apple의 안내는 부팅할 기기에서
해당 커널 캐시를 만들도록 요구합니다. 별도 Mac의 결과를 다른 PC의 부팅용 파일로 단정하거나
기존 설치본에 덮어쓰지 마세요.

## Intel IOKit 드라이버 검사

26.x SDK로 `bash mac/drivers.sh`를 실행합니다. XnuDisk, XnuInput, XnuEthernet, XnuChan,
Linux 전원을 IOPMPowerSource에 전달하는 RyxunxPower, Venus 정보를 읽는 RyxunxDrm을
각각 x86_64 오브젝트로 컴파일합니다. SDK에서 빠진 HID 헤더는
[IOHIDFamily](https://github.com/apple-oss-distributions/IOHIDFamily/tree/e31e90a24c27ad6cbe981650d12a1a4124065b03)에서,
이더넷은 [IONetworkingFamily](https://github.com/apple-oss-distributions/IONetworkingFamily/tree/bb910e2b458939f6b1f53c0fa6907f258b431ea4)와
동일한 XNU 태그의 네트워크 인터페이스 및 버퍼 헤더에서 가져옵니다.
XnuChan의 대기 큐와 이벤트에 필요한 내부 선언도 같은 XNU 태그에서 가져옵니다.

스크립트는 각 오브젝트의 시작·종료 함수와 필요한 `linux64_*` 및 `ryxunx_power_read` 호출을 대조합니다.
이 결과만으로 커널 모음에 연결되거나 장치가 인식됐다고 판단할 수 없습니다.
Mac에 드라이버를 설치하거나 적재하지 않습니다.

RyxunxDrm은 원본 XnuDrm의 메시지 형식으로 기능을 협상하는 Intel용 IOService입니다.
요청한 기능과 응답을 검증한 뒤 레지스트리에 게시합니다. macOS에 가속기나
그래픽 사용자 클라이언트를 등록하는 단계는 남아 있습니다.

## 자체 Metal 셰이더

Xcode의 [Metal Toolchain](https://developer.apple.com/documentation/xcode/downloading-and-installing-additional-xcode-components)과
macOS 26 SDK가 있으면 `bash mac/build-metal.sh`로 [세 셰이더](../mac/ryxunx.metal)를
컴파일할 수 있습니다. 이 스크립트는 도구를 설치하지 않습니다.
새로 만든 `panel.metallib` 파일 하나의 SHA-256을 출력합니다. 이 결과는
KDK·SDK와 분리하고 로컬에만 보관합니다. [Windows의 Radeon 절차](windows.ko.md)를 참조하세요.

## 이 PC의 VM으로 커널 전달

빌드 완료 시 출력된 `kernel.development` 파일 하나와 SHA-256을 사용합니다.
Mac에서 `shasum -a 256`으로 값을 확인합니다. 본인의 안전한 전송 경로로 이 파일만
WSL의 개인 디렉터리에 복사한 뒤 [Windows 실행 절차](windows.ko.md)를 따릅니다.
KDK, SDK, 계정 정보와 빌드 로그를 함께 보내지 않습니다.

## Mac 자체의 UI와 그래픽 확인

Intel Tahoe에 로그인한 상태에서 `mac/Check-Desktop.command`를 실행하면 기본 도구만으로
WindowServer, Finder, Dock, AppKit 창과 Metal 버퍼를 검사합니다. 결과는
`~/ryxunx-diagnostics/` 아래에 저장합니다. [기록 범위와 사용법](diagnostics.ko.md)을
참고하세요. 아래 계산·그리기 시험에는 Xcode가 필요합니다.

```sh
bash mac/test.sh
bash mac/graphics.sh --compile
```

첫 명령은 실제 로그인 세션에서 AppKit 창과 Finder·Dock을 확인하고 Metal 연산의
4,194,304개 값을 비교합니다. 추가로 Metal의 그리기와 복사 명령으로 2560×1600
BGRA8 화면 세 장의 모든 픽셀을 대조합니다. 원격 시험과 같은 영역과 기대값을 사용합니다.
두 번째 명령은 Intel 그래픽 플러그인을 컴파일합니다.
전체 번들 빌드는 Rust의 x86_64-apple-darwin 타깃과 Python 빌드 도구가 필요합니다.
[러너 구성](../.github/workflows/tahoe.yml)과 `mac/ci-requirements.txt`를 참고해
`bash mac/graphics.sh`를 실행합니다. 이 시험은 ryxunx 안에서 Radeon 가속이 동작한다는
증거와 구분합니다.

## 공개 소스 러너의 결과 수신

기본값에서는 `diskless_provider`를 끈 채로 둡니다. 별도 개발 시험에서 이 옵션을 켜면
원본의 [공개 공급자](https://github.com/AFK-surf/xnulinux/blob/4c58c382bd8b6af9bd6dafa00ad39a93c5640ff0/docs/corecrypto.md)와
[Mbed TLS 3.6.8](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-3.6.8)을
공개 개발 커널에 함께 컴파일합니다. 별도 Mac에서 같은 빌드는
`RX_DISKLESS_PROVIDER=1 bash mac/kernel.sh`로 실행합니다. KDK를 지정한 경우 거부합니다.
개발 VM의 UEFI 시드와 CPU 난수원, CTR-DRBG를 사용하며 원본의 자체 시험과
XNU의 등록 절차를 유지합니다. macOS 설치·로그인이나 실사용 보안 검증에는 쓰지 마세요.

별도 x86_64 Linux에서 `bash tools/provider-test.sh`로 독립 시험을 재현할 수 있습니다.
RDRAND, GCC 또는 Clang, OpenSSL 개발 파일과 AddressSanitizer·UndefinedBehaviorSanitizer가
필요합니다. 원본의 OpenSSL 비교 시험과 24스레드 난수 생성 시험을 실행합니다.
이 결과는 커널 안에서의 등록 여부와 구분합니다. 이미 받은 Mbed TLS를 쓰려면
`MBEDTLS`에 원본이 지정한 커밋의 변경 없는 Git 작업 경로를 설정합니다.

`Intel XNU` 워크플로를 수동으로 실행할 때만 선택적으로 age 공개 수신자를 넣습니다.
공개 수신자를 지정하면 직접 컴파일한 공개 커널 한 파일만 암호화해 하루간 저장합니다.
일반 푸시와 공개 수신자 없는 실행은 결과 파일을 업로드하지 않습니다.
KDK 파일, SDK, 설치 이미지, 개인 키는 Git이나 Actions에 넣지 마세요.

암호화된 ZIP을 로컬에 받으면 해당 실행의 `Open XNU test kernel` 공지에 표시된
SHA-256과 대조합니다. Linux에서 age가 설치된 경우 아래와 같이 복호화할 수 있습니다.

```sh
python3 tools/unseal.py "$ARCHIVE" --identity "$IDENTITY" \
    --sha256 "$KERNEL_SHA256" --output "$HOME/ryxunx-lab/transfer/$RUN_ID"
```

개인 키 권한은 소유자만 읽을 수 있도록 제한합니다. 결과 파일을 다시 덮어쓰지 않습니다.
