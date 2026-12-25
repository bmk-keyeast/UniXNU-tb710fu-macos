# 인수인계 (2026-12-25)

Lenovo TB710FU(Snapdragon 8 Gen 3, RAM 8 GB, 256 GB, 잠긴 부트로더)에서 macOS 27.3이 슬롯 b로 네이티브 부팅한다. 슬롯 a는 안드로이드(KernelSU 루트)다.

## 지금 상태

<!-- STATUS -->
| 이미지 (`tb710fu-macos-private/`) | 내용 | 상태 |
|---|---|---|
| `slot-b-6g-gpu-auto` | RAM 6 GiB, GPU, 메뉴 기본값 macOS | 실기 확인. **문제가 생기면 이걸로 되돌린다** |
| `slot-b-6g-tp` | 위 + 트랙패드 누른 채 끌기 | 실기 확인 |
| `slot-b-6g-x4` | 위 + X4 코어 우선, 원격 로그인 유지, 밝기 서비스 | VERIFY PASS, **부팅 전** |

실기에서 되는 것: 부팅, 로그인, 6 GiB RAM, GPU 가속(Liquid Glass), 144 Hz, 터치, 펜, 포고 키보드·트랙패드, Wi-Fi, 배터리 표시, 커버 잠자기, 화면 키보드, 화면 캡처.
안 되는 것: 소리, Bluetooth(꺼 둠), 자동 회전(가속도계 없음으로 나옴), Apple 계정(시리얼·SEP 없음), macOS 밝기 슬라이더(x4에서 수정 시도).

## 맥에서 준비

```sh
mkdir tb710fu && cd tb710fu
git clone -b locked-bl https://github.com/bmk-keyeast/UniXNU-tb710fu-macos.git
bash UniXNU-tb710fu-macos/tools/locked/setup_mac.sh     # Homebrew 필요. 마지막에 빠진 것을 알려 준다
gh auth login                                           # CI 산출물을 받을 때만
```

`setup_mac.sh`는 옆 폴더에 서명 도구(UniXNU-tb710fu), 프레임워크(UniXNU 0c1bac3), venv, avbverify를 만든다.
이후 스크립트는 bash 4 이상으로 실행한다: `$(brew --prefix)/bin/bash tools/locked/…`

**비공개 폴더는 GitHub에 없다.** 윈도우 PC의 `tb710fu-macos-private/handoff-mac.tar`를 직접 옮겨 `tb710fu/`에서 푼다(`tar -xf`). 없으면 이미지를 만들거나 쓸 수 없지만, 소스 수정과 CI 빌드는 할 수 있다.

태블릿의 macOS 자체에서 작업한다면: Xcode 명령행 도구가 없고(`python3`를 부르면 설치 창이 뜬다), 자기 자신에게 이미지를 쓸 수 없다. 쓰기는 adb가 되는 다른 컴퓨터에서 한다.

## 커널을 고쳐서 태블릿에 올리기

1. 소스를 고치고 `locked-bl`에 푸시한다(`[skip ci]`).
2. 빌드: `gh workflow run macos-kernel.yml --ref locked-bl -f stage=prelink -f runner=macos-26-intel` (약 30분). arm64 `macos-26`은 러너를 못 잡고 취소되는 일이 많다. 산출물은 **3일** 뒤 사라진다.
3. 이미지: `tools/locked/build_image.sh RUN:<run id> TAG` → `$PRIV/slot-b-TAG`. 마지막에 `VERIFY PASS`가 없으면 쓰지 않는다.
4. 태블릿을 안드로이드로 부팅하고 USB로 연결한 뒤: `tools/locked/flash_slot_b.sh $PRIV/slot-b-TAG/slot-b`. 슬롯 b를 쓰고, 대조하고, 시도 횟수를 1로 맞추고, macOS로 재부팅한다.
5. 부팅에 실패하거나 macOS를 재시동하면 안드로이드로 돌아온다. 그때 `tools/locked/read_klog.sh $PRIV/klog-N`으로 직전 macOS 커널 로그를 받는다(재시동·비정상 종료 때 저장됨. 패닉은 저장되지 않는다).

`build_image.sh`가 하는 일: 커널에 진입 색 띠(`probe_fileset.py`)와 로그 저장 + 추가 인자(`probe_klog.py`)를 넣고, 봉인하고, LZMA로 눌러 기존 payload의 커널만 바꾸고(`fat_replace.py`), 슬롯 b 세 파일을 서명해 실제 libavb로 검증한다. 2026-12-25에 `slot-b-6g-tp`를 다시 만들어 서명용 무작위 salt를 빼고 똑같이 나오는 것을 확인했다.

- 부팅 인자는 payload의 `/EFI/UniXNU/unixnu.toml`에 있고 **1023바이트가 한도**다(지금 1009). 넘치는 것은 `EXTRA_ARGS`로 커널 안에 넣는다.
- 안드로이드에서 macOS로 가기: KernelSU 앱 → 모듈 "Reboot to macOS" → 실행 버튼. 소스는 `tools/locked/ksu-switch-to-macos/`(세 파일을 zip으로 묶어 설치). v2부터 시도 횟수를 1로 맞춘다.

## 태블릿에 접속하기

- macOS: 시스템 설정 → 일반 → 공유 → 원격 로그인. x4 이전 이미지는 재부팅마다 꺼진다. 맥에서 새 키를 만들어(`ssh-keygen`) 사용자가 태블릿 `~/.ssh/authorized_keys`에 넣는다. 로그는 zsh 내장 `log`가 아니라 `/usr/bin/log`를 쓴다.
- SSH로 화면을 보거나(`screencapture -x`) 누르려면 태블릿에서 `sshd-keygen-wrapper`에 "화면 및 시스템 오디오 녹음"과 "기기 제어 및 데이터 접근"(예전의 손쉬운 사용)을 허용해야 한다. 지금은 허용돼 있다.
- 태블릿을 누르는 시험 전에는 사용자가 쓰고 있지 않은지 확인한다(`HIDIdleTime`). 커버를 닫으면 잠들어 SSH가 끊긴다.
- macOS 재시동(sudo 없이): `osascript -e 'tell application "System Events" to restart'`

## 화면 키보드

`tools/macos/tb710fu-osk.js`(JXA, 컴파일 불필요)를 `/Users/Shared/TB710FU/`에, `tb710fu-osk.plist`를 `~/Library/LaunchAgents/`에 둔다. 고친 뒤 `launchctl kickstart -k gui/$(id -u)/local.tb710fu.osk`. 회귀 시험은 `test-osk.js`.
JXA 함정: NSInteger는 문자열로 온다(`Number()` 필요). 구조체를 받는 메서드는 재정의할 수 없다. CGColor를 넘기면 죽는다.

## 할 일 (중요한 순서)

1. **x4 이미지 확인.** 부팅 뒤 ① `osascript -l JavaScript tools/macos/bench-cores.js 10 33`: 이전에는 cpu5(X4) 표본이 약 14 %였다. 대부분 cpu5여야 한다. ② 디스플레이 설정에 밝기 슬라이더가 생기고 실제로 바뀌는지. ③ 원격 로그인을 켠 뒤 한 번 재부팅해도 켜져 있는지. ④ Wi-Fi가 되는지(인자를 옮겼다).
2. **잠자기 뒤 시계가 늦어진다.** 커버를 닫았다 열자 165초 느렸고 바로 맞춰지지 않았다. 잠든 동안 시간이 흐르지 않는 것으로 보인다(`IOPMrootDomain`, RTC, `timed` 쪽 확인).
3. **사진 앱을 열면 커널 패닉**(1회, 화면 글자와 로그 없이 재부팅). 다른 원인 불명 재부팅도 1회. 패닉 문구를 화면에 그리는 `probe_bands.py --panic-text`는 `probe_klog.py`와 같은 빈 공간(ENTRY+0x200..0xB70)을 써서 함께 못 넣는다. 자리를 옮기거나 패닉 때 로그를 저장하게 해야 한다.
4. **로그인 화면에서 audiomxd가 쉬지 않고 재접속**해 CPU를 쓴다. 로그인하면 멈춘다.
5. **GPU 진단 패치 0054 빌드**(`macos-gpu-addon.yml`): Intel 러너가 끊겨 실패했다(코드 오류 아님). 다시 돌리면 된다.
6. USB-C 화면 출력(`Tb710fuDp*.h`): 복제 전용, 실기 미검증. 콘솔 프레임버퍼를 읽으므로 멈춘 화면이 나올 수 있다(추정).
7. 저장 공간 확장: `unixnu`(100 GiB)는 userdata(114.7 GiB) 바로 뒤에 있다. userdata 끝을 잘라 두 번째 파티션으로 만들고 드라이버가 추가 디스크로 보여 주는 방법이면 macOS를 유지할 수 있다(미착수).
8. 소리, Bluetooth.

해 봤는데 안 된 것: RAM 6.3 GiB(부팅 멈춤), 백그라운드 분석 서비스 끄기(SIP가 막음).
