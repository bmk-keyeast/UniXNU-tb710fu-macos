# 인수인계 (2026-12-28)

Lenovo TB710FU(Snapdragon 8 Gen 3, RAM 8 GB, 256 GB, 잠긴 부트로더)에서 macOS 27.3이 슬롯 b로 네이티브 부팅한다. 슬롯 a는 안드로이드(KernelSU 루트)다.

## 이어받는 에이전트에게 (여기부터)

읽는 순서: 이 절 → "지금 상태" → "할 일" → [WORK.md](WORK.md) 2·2a·3절(부팅·서명, CI, 안전 규칙). 사용자에게는 **한국어로** 답한다.

- **작업 브랜치는 `locked-bl-pl367`이다.** `locked-bl`은 옛 안정판(4 KiB 커널), `locked-bl-uefi32`는 펌웨어 전용, `main`·`dev`는 원본이다.
- **원본 병합(2027-01-01):** `upstream/dev` `7103b17`까지 162개 커밋을 `merge-upstream-dev`에서 합치고, 실기 확인 뒤 2027-01-02에 `locked-bl-pl367`로 옮겼다. 앞으로는 `locked-bl-pl367`에서만 작업한다.
  - 원본 것으로 바꾼 것: 절전 본체(`package/Tb710fuSleepLpm.cpp`: PMIC 전원 버튼·RTC 깨우기, OSI, UFS Hibern8과 클록 정지, MC0/SH0/ACV 내리기), 오디오 그래프 닫기, 포고 트랙패드(가짜 마우스 대신 진짜 멀티터치), 화면 정지 확인, 배터리 드라이버, CPU/GPU 조절, launchd 설정 보존.
  - 우리 것을 남긴 것: 잠들 때 GPU 끄기, 패널 절전, 덮개로 깨기, AOSS 놓기와 QDSS 한 번 켰다 끄기(`package/Tb710fuInput/Tb710fuDeepSleep.cpp`에는 이제 이것만 있다), 충전 제한, USB-C 화면, WriteBooster, GPU 일관성·범위 TLB, NativeMetal `19d7e705`, Apple 계정 로그인 수정.
  - **일부러 뺀 것:** `ce8a3f4`(SIP 기본 완화, 로그인 키 저장소 교체, FairPlay 해독. 로그인 쪽은 건드리지 않는다는 사용자 결정), UFS 0019(boot_b 성공 표시), 주사율 자동 낮추기(기본 꺼짐), `kern.tb710fu_sleep_rpmh` 2·3단계(키보드 버스와 cx/mx를 내리므로 커널이 거부한다). 다음에 원본을 합칠 때도 이 넷을 확인한다.
- **이미지는 하나만 만든다**(사용자 결정 2026-12-28): 새 UEFI + 모든 최적화 + USB-C 화면 + 충전 제한 + RAM 확장. 변형은 원인을 가를 때만 만든다.
- **바로 이어서 할 일:** 깊은 절전을 전원 버튼·덮개·배터리로 확인하고 기본값으로 켜기("할 일" 13번). 모니터의 갑작스러운 리셋이 다시 나는지 지켜보기("할 일" 1번). 날씨 앱 패닉은 원인을 모른다("할 일" 8번).

사용자가 정한 것:
- 검증된(`VERIFY PASS`) 이미지를 슬롯 b에 쓰고 재부팅하는 것은 다시 묻지 않아도 된다. 다른 파티션, EDL, 검증기 예외는 매번 묻는다. 사용자가 쓰고 있는 macOS를 말없이 재시동하지 않는다.
- 기술 방향은 에이전트가 정한다. 과하게 복잡하게 만들지 않는다. 앱 하나하나 시험하는 일은 중지했다.
- 슬롯 전환은 지금 방식(KSU 모듈로 macOS 1회, 재시동하면 안드로이드)을 그대로 쓴다(2026-12-30). 원본의 0019(boot_b를 0x7F로 표시)는 켜도 동작하지 않는다: `hostWrite4k`가 LUN 0만 허용한다. 검사만 풀면 LUN 4가 아니라 LUN 0에 쓰게 되므로 풀지 않는다.
- 지인 배포용 묶음은 만들지 않기로 했다. 다시 시작하지 않는다.
- 실기에서 확인한 것만 "된다"고 말한다. 켜진 것과 빨라진 것은 다르다.

## 지금 상태

| 이미지 (`tb710fu-macos-private/`) | 내용 | 상태 |
|---|---|---|
| `slot-b-7g-opt-nodp` | 새 UEFI, 새 커널(run 52200490070, 4999572), GPU addon(run 52196302311), 아래 최적화 전부, 충전 제한 80 %, RAM 확장, 외부 화면 끔(`tb710fu-dp=0`) | 화면·로그인 실기 확인. **`opt2`에 문제가 있으면 먼저 이걸로 되돌린다** |
| `slot-b-7g-opt2` | 위 + 고친 USB-C 화면(`tb710fu-dp=2`) | 2026-12-28 11:33 설치, 이후 교체됨. 내장 화면 정상(로그), 외부 모니터는 미확인 |
| `slot-b-auth-scroll-gesture` | `opt2` + Apple Account 앱 이름 헤더 호환(`akd`에 `auth/libTb710fuAuthCompat.dylib` 주입, cdhash trustcache 추가) + 트랙패드/포고 최저 스크롤 4배 완화 + 3손가락 스와이프/핀치 오인 수정 (커널 run 52226379312, 2026-12-28 13:45) | 2026-12-29 19:58 설치, 지금은 `slot-b-idle`로 교체됨. 문제가 있으면 이걸로 되돌린다. 슬롯 b 8개 파티션 readback 일치, `VERIFY PASS`, macOS 부팅 확인(Wi-Fi·DHCP·서비스 기동, 패닉 없음). 로그인·스크롤·3손가락 동작은 사용자 확인 대기 |
| `slot-b-nocam` | 위와 같은 커널 + `tb710fu-cam=0`(부팅 때 카메라를 켜지 않음) | 옛 커널이라 쓰지 않는다. `slot-b-idle-nocam`으로 대체 |
| `slot-b-idle` | `auth-scroll-gesture` + 헛도는 드라이버 셋 수정(커널 run 52523963719, `ef8a94d`), 카메라는 그대로 | `slot-b-identity`로 교체됨. 예비로 둔다(카메라 앞뒤 인식 확인). 2026-12-29 22:24 첫 설치. readback 일치, macOS 부팅·로그인·Wi-Fi 확인. 화면 꺼짐 약 2.73 W. 쉬다가 친 첫 키·첫 터치는 사용자 확인 대기 |
| `slot-b-idle-nocam` | `slot-b-idle` + `tb710fu-cam=0` | 쓰지 않는다. 카메라 전력 비교용이었고 비교는 끝났다(차이 없음) |
| `slot-b-dark` | `slot-b-idle` + `hw.tb710fu_panel_dark`(화면 꺼짐 때 화면 메모리 읽기 정지·패널 절전, 기본 0=꺼짐), 커널 run 52545230070 (`f592e2f`) | 설치하지 않음. `slot-b-ext`가 포함하므로 따로 쓰지 않는다 |
| `slot-b-ext` | `slot-b-dark` + USB-C 외부 화면 수정(`d8a7d9f`), 커널 run 52554426248 | 설치하지 않음. Apple 계정 로그인 수정이 없어 쓰지 않는다 |
| `slot-b-identity` | 위 화면 수정 + Apple 계정 로그인 수정(`bf54cdf`, 사용자가 만든 것. **건드리거나 지우지 않는다**), 커널 run 52559021870, payload `payload-identity` | `slot-b-monitor`로 교체됨(2026-12-30 03:00). 계정 로그인 됨. 모니터는 두 번째 화면으로 잡히지만 대개 검고, 한 번은 반쪽만 나왔다. 문제가 있으면 이걸로 되돌린다 |
| `slot-b-monitor` | `slot-b-identity`와 같은 payload·인자 + 모니터 수정(`4d13c6e`), **태블릿에서 빌드한 커널**(sha256 `f29976ab…`) | `slot-b-final`로 교체됨. 2026-12-30 03:00 설치. 부팅·Wi-Fi 확인. 모니터는 켜질 때마다 정상 또는 검정이고, 03:05쯤 주사율을 반복해서 바꾸던 중 커널 패닉("할 일" 1번) |
| `slot-b-final` | `slot-b-monitor`와 같은 payload·인자 + 파이프를 나중에 올리는 모니터 수정, 태블릿에서 빌드한 커널(sha256 `35c42b6a…`) | `slot-b-deep2`로 교체됨. 2026-12-30 05시대 설치. readback 일치, `VERIFY PASS`. 같은 수정이 든 시험용 이미지에서 모니터 24번 모두 정상("할 일" 1번). 부팅·Wi-Fi 확인. 이 이미지 자체의 모니터·계정 로그인은 확인하지 못했다. 깊은 절전에 문제가 있으면 이걸로 되돌린다 |
| `slot-b-deep2` | `slot-b-final` + 깊은 절전(기본 꺼짐) + 덮개·전원 버튼 인터럽트 깨우기, 태블릿에서 빌드한 커널(sha256 `b0f06ae7…`) | `slot-b-deep3`로 교체됨. 2026-12-31 01:02 설치. readback 일치, `VERIFY PASS`, 부팅·Wi-Fi 확인. 타이머로 깨는 깊은 절전 확인("할 일" 13번). 12.9시간 자고 전원 버튼으로 깨기 확인. 덮개로 깨기, 모니터, 계정 로그인은 확인 전 |
| `slot-b-deep3` | `slot-b-deep2` + 패널 끄기 명령 수정 + `kern.tb710fu_sleep_parts`(기본 0), 태블릿에서 빌드한 커널(sha256 `f9dc29bb…`) | `slot-b-deep5`로 교체됨. 2026-12-31 21:54 설치. readback 일치, `VERIFY PASS`, 부팅·Wi-Fi·깊은 절전·패널 끄기와 깨우기 정상. 모니터·터치 확인 안 함 |
| `slot-b-deep5` | `slot-b-deep3` + 절전 중 GPU 끄기(`sleep_parts` 32, 기본 꺼짐) + QUP0~2 유지, 태블릿에서 빌드한 커널(sha256 `6b10f2a0…`) | `slot-b-merge1`로 교체됨. **되돌릴 때 쓸 이미지.** 2026-12-31 22:45 설치. readback 일치, `VERIFY PASS`. 깊은 절전에서 GPU 꺼짐·켜짐 확인(타이머, 전원 버튼). 로그인한 상태의 전원 버튼 절전도 정상(사용자 확인). `slot-b-deep4`는 GPU가 다시 켜지지 않는 중간판이라 쓰지 않는다 |
| `slot-b-merge1` | 원본 병합(`0637401`), 태블릿에서 빌드한 커널(sha256 `7cf006d9…`) | `slot-b-merge3`로 교체됨. 절전 뒤 배터리 정보가 멈췄다. 설치(2027-01-01 00:35, 태블릿 시각). readback 일치, `VERIFY PASS`. 부팅·화면·Wi-Fi·소리 재생 명령·JS JIT 확인. 충전 케이블을 꽂은 채 타이머 절전 3회(CPU만 → `rpmh=1` → `ufs=2` 기본값 순서) 정상: GPU 꺼졌다 켜짐, 디스크 64 MB 대조 일치. **미확인:** 배터리로 자기, 전원 버튼·덮개로 깨기, 모니터, 전력 |
| `slot-b-merge3` | merge1 + 잘 때 오디오 그래프 열어 두기 + ADSP 진단 줄(`kern.tb710fu_sleep_status`의 `dsp:`), 커널 sha256 `4e1962d7…` | `slot-b-merge4`로 교체됨. 덮개로 재우기·깨우기(조금 늦음)와 모니터 출력 정상(사용자 확인). 설치(2027-01-01 01:28, 태블릿 시각). `VERIFY PASS`, readback 일치. 충전 중 타이머 절전 28회(로그인 화면, 실제 수면 약 10~53초)에서 깨어남과 배터리 정보 모두 정상. 배터리로 2.76시간 한 번에 자고 전원 버튼으로 깸(2027-01-01, `kern.tb710fu_sleep_drain`): 48 → 45 %, 시간당 약 1.1 %(잔량이 1 % 단위라 0.7~1.4 %), 약 0.37 W. deep5는 3.16 %/h였다. 깬 뒤 배터리 정보·Wi-Fi·GPU 정상. cxsd·ddr·aosd는 여전히 0. **미해결:** 진단 줄만 없는 merge2는 첫 절전 1회 뒤 배터리 정보가 멈췄고(ADSP 인터럽트 정지) 재현하지 못했다. 다시 나면 재시동 전에 `dsp:` 줄부터 읽는다 |
| `slot-b-merge4` | merge3 + 누른 채 다른 손가락으로 끌기(`51a2ee3`), 커널 sha256 `cf0f1671…` | **지금 설치됨**(2027-01-01 07:04, 태블릿 시각). `VERIFY PASS`, readback 일치. 부팅·Wi-Fi·배터리 정보 정상. 끌기는 사용자가 손으로 확인: 부팅 3분쯤(부하 43)에는 안 된다고 했고, 재시동 없이 몇 분 뒤에는 됐다. 됐을 때의 접점 기록은 의도대로(누른 손가락 숨김, 새 손가락으로 포인터 이동). 안 됐을 때의 기록은 없어 이유 모름. `kern.version`의 빌드 시각은 증분 빌드라 옛 시각으로 나온다 |
| `slot-b-auth-scroll` | 위와 같으나 3손가락 수정 전 | 쓰지 않는다(`-gesture`로 대체) |
| `slot-b-7g-opt` | 위와 같으나 USB-C 화면 수정 전 | **쓰지 않는다.** 부팅은 되지만 화면이 초록 사각형에서 멈춘다 |
| `slot-b-6g-hw` | 옛 커널·옛 UEFI, RAM 6 GiB, 소리·센서·Bluetooth | 실기 확인. 새 커널 자체가 문제면 이걸로 되돌린다 |
| `slot-b-6g-gpu-auto`, `-tp`, `-x4` | 그 이전 단계 | 실기 확인 |
| `slot-b-6g-dim`, `slot-b-6g-pl367b-dp` | 밝기 수정만 / 최적화 없는 새 커널 | 부팅한 적 없음. 쓸 일 없음 |

실기에서 확인한 것 (2026-12-28, `slot-b-7g-opt-nodp`):

| 항목 | 결과 | 근거 |
|---|---|---|
| RAM 확장 | `hw.memsize` 7,498,612,736 (7151 MiB = 6.98 GiB) | 사용자가 태블릿에서 읽음. 문서의 "7.1 GiB"는 원본 쪽 수치다 |
| GPU 페이지 표 일관 읽기, 시스템 캐시, 주소별 TLB 무효화 | 켜짐 | `TB710FU A750: SMMU walk coherent=1 … mair-llcc=1 range-tlb=1` |
| UFS WriteBooster | 켜짐 | `NATIVE_UFS WriteBooster: state=2 … error=0` |
| Wi-Fi(DHCP까지), 전원 버튼 잠자기 | 됨 | 로그, 사용자 확인 |

아직 확인하지 못한 것: SSBS·범위 TLBI·`vm-swapin-io`가 실제로 동작하는지(커널과 설정에 들어 있고 로그는 없다), **모든 최적화의 속도 이득**, 충전 제한이 실제로 걸리는지, 오래 쓸 때의 안정성, USB-C 화면.

- 2026-12-28에 사용자가 Wi-Fi를 바꾼 뒤로 SSH가 시간 초과된다. 태블릿이 잠들었는지, 그 Wi-Fi가 기기끼리의 통신을 막는지 모른다.
- 같은 날 USB 직렬 포트가 PC에서 나타났다 사라졌다 했다. 잠자기·케이블·새 커널 중 무엇 때문인지 모른다.
- 자동 밝기는 꺼져 있다(60 % 고정). 밝기 수정이 든 새 커널에서 켜서 확인한다.

### 이 브랜치가 옛 안정판과 다른 점

원본 `dev`(fec02b4, pl367)를 합쳤다: X4 3.3 GHz, UFS 읽기 경로, 스케줄러·유휴 전력, GPU 클럭.

- 원본과 다르게 둔 것: 0019(슬롯 b를 0x7F로 표시)는 뺐다. 두 손가락 끌기, 밝기 하한, 오디오 마운트 로그는 우리 것을 유지했다. 우리 0023의 X4 마스크는 원본 0039·0048·0050으로 바꿨다. `uefi-lzma.yml`과 `tools/ci_firmware.py`는 지웠다(원본이 unixnu-tb710uefi로 옮김. `locked-bl` 기록에 있음).
- Y700 Gen 4 포트(chenyuhao0628/legion-y700-gen4-macos, BSD-2-Clause-Patent)에서 가져온 것: USB 호스트 중 잠자기 막기(함정 64), PD 충전기를 USB 기기로 보지 않기(69), ADT `no-effaceable-storage=1`(79. 설치용 ADT에는 따로 넣어야 함), 화면 키보드의 가상 하드웨어 입력(아래).
- 최적화(2026-12-28에 모두 넣음. 켜진 것을 확인한 항목은 위 표, **이득은 미측정**). 문제가 생기면 오른쪽 부팅 인자로 하나씩 끈다.

| 내용 | 끄기 | 근거 |
|---|---|---|
| 앱에서 CPU store-bypass 허용(SSBS, 0052) | `user-ssbs=0` | zenbook-a14(다른 CPU)에서 행렬 시험 6.6 → 34.7. 대가: 프로세스 안 Spectre v4(애플 M1 이후·리눅스 기본과 같음) |
| 범위 TLB 무효화(0053) | `range-tlbi=0` | UNIXNU_elden, 애플 칩 헤더와 같은 방식 |
| DEVELOPMENT 추적 코드 빼기(0054) | (빌드 때 결정) | 상류 `4e9ef649` |
| UFS WriteBooster(`patches/ufs/0022`) | `native-ufs-wb=0` | Y700에서 순차 쓰기 2.1~2.35 GB/s(UFS 4.1) |
| NativeMetal 19d7e705 | (addon) | 같은 칩에서 `86fd9f76`만으로 CP2077 +0.55~0.79 FPS |
| Adreno740 9bf91609 | (커널) | 상류 수정 |
| GPU 2 MiB·64 KiB 페이지(ArmSmmu4K caa70b01)와 주소별 TLB 무효화 | `gpu-range-tlb=0`은 무효화만 되돌림 | caihong(같은 칩): GPU TLB 88 % 유지 |
| GPU 페이지 표 일관 읽기 | `gpu-walk=0` | caihong: 페이지 표 캐시 청소 99.87 % 제거. 부팅 때 기기에서 시험해 통과해야만 켜진다 |
| GPU 메모리 속성 0xFFF4(시스템 캐시) | `gpu-llcc-mair=0` | 순정 KGSL과 같은 값 |

  - GPU 스위치는 `TB710FU A750: SMMU walk coherent=… mair-llcc=… range-tlb=…` 로그 한 줄로 확인한다.
  - NativeMetal에 얹는 우리 변경은 `patches/native-metal/0100-tb710fu-on-19d7e705.patch` 하나다(0001–0058을 합친 것. 옛 파일은 기록).
  - 옮기지 않은 것: UFS 완료 전용 스레드(Y700. 우리 드라이버는 인터럽트에서 요청한 스레드를 바로 깨워서 해당 없음), CPU 유휴 예측(이미 `ArmCpuPsciIdle.h` 모드 2에 있음).
  - 새 이미지에 넣은 것: `vm-swapin-io=1`. 스왑에서 읽어 올 때 I/O 우선순위를 올리는 코드가 우리 커널에 있지만 `native-apfs-root`만 보고 켜져서 `native-ufs-root`인 우리는 꺼져 있었다(상류 `ffab0a39`가 고친 것과 같은 문제).
  - 이미 있는 것(다시 하지 말 것): 시계 읽기 함정 제거(`timebase-user=1`), 스케줄러 검사 끄기, `validation_disables` 기본값(0051), pmap 128개 묶음 해제, 암호 명령, PIPT 캐시 빠른 길.
  - macOS 서비스 끄기(Spotlight, mediaanalysisd 등)는 측정된 이득을 찾지 못해 넣지 않는다.
  - 하지 않는 것: GPU 903 MHz 초과(이 칩 등급의 순정 표 최대값이고, 원본이 950 MHz 이상에서 클럭 붕괴를 봤다), GPU IFPC(Y700 함정 72, 멈춤: 화면이 켜진 채 프레임 사이에 GX를 끄는 방식). 절전 중 GPU 끄기는 이것과 다르고 동작한다("할 일" 13번).
  - UFS MCQ(큐 4개): 같은 칩의 caihong에는 들어 있고(`PadUfsMcq.inc`), Y700(다른 칩)은 조사 뒤 보류했다. 우리 어댑터(0013–0021)와 구조가 달라 옮기는 일이 크다. 2번 다음에 본다.
- **충전 제한** (`Tb710fuBattmgr`, 실기 미확인): macOS 설정의 충전 한도를 따라가게 하는 서비스(`tools/tb710fu-charge-limit.sh`)는 `sudo ./install-services.sh`로 설치한다. 설정에 그 슬라이더가 이 기기에서 보이는지는 모른다(80–100 %만 고를 수 있음). 서비스 없이: 부팅 인자 `tb710fu-charge-limit=80` 또는 `sudo sysctl kern.tb710fu_charge_limit=80`(재시동하면 사라짐). 0 또는 50–99. 한도에서 충전 전류를 0으로 두고, 5 % 아래로 내려가거나 충전기를 빼거나 끄면 펌웨어의 최대값(속성 11)으로 되돌린다. 기본은 끔.
- **USB-C 화면 출력** (`package/Tb710fuOtg/Tb710fuDp.cpp`, `package/GopExternalDisplay.cpp`, 실기 미확인): 부팅 인자 `tb710fu-dp`, 기본 0(끔), 1은 링크 연결과 색 막대, 2는 두 번째 바탕화면. 이전의 복제 코드(`Tb710fuDpPhy.h`, `Tb710fuDpScanout.h`)는 화면이 나올 수 없는 상태라 지웠다. UniXNU-caihong의 PadDp를 옮기고 레노버 SM8650 커널과 대조했다. 8비트 SDR, 최대 3840×2160이고 소리는 없다. 최종 이미지는 `2`다. 화면이 안 나오면 `1`로 색 막대부터 본다. 상태는 `sysctl kern.tb710fu_dp_status`로 본다. 모니터 표면은 화면 SMMU 슬롯 8–11을 쓴다(`patches/ufs/0017`: 8 → 12칸).
- **12-27에 만든 `slot-b-6g-pl367`·`-dp`는 쓰면 안 된다**(2026-12-28에 지움). 새 커널은 16 KiB 페이지라 물리·가상 주소가 32 MiB 단위로 맞아야 하는데, 지금 쓰는 UEFI의 DarwinBoot(5243c68)는 2 MiB 단위로만 맞춘다. 부팅하면 커널로 넘어간 직후 멈춘다. `VERIFY PASS`는 서명만 보므로 이것을 못 잡았다. 이제 `build_image.sh`가 `check_align.py`로 거부한다.
- 짝이 맞는 UEFI: 브랜치 `locked-bl-uefi32`(우리 펌웨어 그대로, DarwinBoot만 65b337aa)의 `uefi-lzma.yml` → `tools/locked/make_carrier.sh FIRMWARE_DIR uefi32` → `CARRIER=$PRIV/tools/carrier-uefi32/boot-carrier.img build_image.sh …`. 옛 4 KiB 커널도 이 UEFI로 부팅할 수 있는 정렬이다.
- 부팅 인자를 원본 pl367에 맞췄다: `serial=3 debug=0x14e diag=1 vm_compression_limit=…`를 빼고 `kc-segment-release=1`(약 40 MiB 회수), `kern.maxvnodes=98304`. `log=1`은 우리 디스크 로그라서 남긴다.
- **USB-C 화면이 내장 화면을 막았던 이유와 수정**(`4fbd14c`, 수정은 실기 미확인): 연결 안 된 외부 화면이 내장 화면의 첫 그림보다 먼저 등록돼, WindowServer가 그것을 골랐다(로그에 type 1과 `verify_swap failed`만 있고 type 0 설정이 없음). 이제 내장 화면이 첫 그림을 받고 모니터 링크가 된 뒤에만 등록한다(`tb710fu_ext_display_attach`).
- **실시간 로그**: macOS가 떠 있으면 PC에 USB 직렬 포트(`USB\VID_1209&PID_0001`)가 생긴다. `$PY tools/locked/usb_log.py OUT.log 60`(pyserial 필요)이 커널 로그를 받는다. 화면이 안 나와도 된다. 처음 연결하면 버퍼에 남은 로그부터 나온다.
- RAM 확장: 비공개 ADT `adt-tb19-7g`(`dram-base` 0x80000000, `dram-size` 0x980000000), 커널 0044, 그리고 `unixnu.toml` 명령줄의 `outside-bs=0 outside-splash-tail=0`. 뒤의 둘은 DarwinBoot가 읽으므로 **`EXTRA_ARGS`에 넣으면 아무 효과가 없다.** 12-25의 6.3 GiB 시도(옛 커널, 이 인자 없음)는 멈췄지만 이 조합으로는 두 번 부팅했다. 부트로더가 쓰던 영역은 넣지 않는다(원본: 로그인 뒤 멈춤).

지금 슬롯 b는 1회용으로 부팅했으므로, **macOS를 재시동하면 안드로이드로 간다.** 돌아오려면 안드로이드에서 KernelSU 앱 → 모듈 "Reboot to macOS"(v2)를 누른다.

### 원본(limingerf/UniXNU-tb710fu)이 된다고 한 것과 비교

| 기능 | 우리 태블릿 | 비고 |
|---|---|---|
| 부팅, 내장 저장소, Wi-Fi, 배터리, 포고 키보드·트랙패드, 터치, 144 Hz, GPU 가속, 커버 잠자기, CPU·GPU 클럭 조절 | 됨 | |
| macOS 밝기 조절 | 됨 | 원본 설정만으로는 슬라이더가 없었다. `vmm-hide`에 corebrightnessd를 넣어 해결 |
| 전·후면 카메라 | macOS에 장치로 보임 | 화면이 나오는지는 미확인 |
| 하드웨어 동영상(Iris33), USB 3.0 OTG, 펜, PlayCover | 미확인 | 동영상 펌웨어 `vpu33_4v.mbn`도 빠져 있어 넣었다(드라이버가 읽음, 재생 미확인) |
| App Store / Apple 계정 | 소스 수정함, 빌드·실기 대기 | `-20970`은 `slot-b-auth-scroll`의 `akd` 호환 dylib(`0055`)으로 이미 지나갔다. 남은 `com.apple.appleaccount Code=403`(`ICLOUD_UNSUPPORTED_DEVICE`)의 원인으로 본 포트 ADT에 Apple 플랫폼 신원이 빠져 있었다: 루트 `serial-number`/`mlb-serial-number`, `/chosen/mac-address-wifi0`, EFI GUID `MLB`/`ROM`을 담는 NVV3 NVRAM이 없었다(8 KiB CHRP 프록시). 실제로 로그인되는 포트들(`onepluspad-2pro-macos`, `legion-y700-gen4-macos`, `piano`)은 모두 `DRID` v2/드라이버 신원으로 루트 10자 serial·17자 MLB, `/chosen/mac-address-wifi0`, 64 KiB `NVV3` 프록시의 `4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:{MLB,ROM}`, `/product/udid-version=2`를 쓰고 Wi-Fi/스테이션/NVRAM ROM을 같은 MAC으로 맞춘다. `tools/tb710fu_platform_identity.py`가 `/chosen/unique-chip-id`에서 결정적으로 이 값들을 만들어 `tools/ci_payload.py`가 payload ADT에 넣게 했다(실제 값은 git에 없음). 0056의 고정 serial/MLB 커널 패치는 삭제. Wi-Fi `prepare.sh`/`deriveMacFile`은 ADT의 `mac-address-wifi0`를 쓰도록 변경. 또한 작업 포트들은 ADT `vmm-present=0`이라 모든 사용자 프로세스가 `IsVirtualDevice=0`을 보는데, 우리는 SM8650 AMFI 때문에 ADT는 1이어야 한다. `0017` 패치에 `*` 와일드카드를 넣고 `vmm-hide=*`로 바꿔 커널(AMFI/Sandbox)만 1을 보고 모든 사용자 프로세스는 0을 보게 맞췄다. **아직 빌드/실기 미검증.** 그래도 거부되면 BAA/SEP(-26275)와 커널 쪽 가상화 판정을 봐야 한다. App Store 앱에서만 로그인은 미확인, 계정 생성은 웹/아이폰에서 가능 |
| 소리 | 스피커 재생됨 | 앰프 설정 `aw88461_tb710fu.bin`과 플러그인이 addon에 빠져 있었다. 플러그인은 한 번 수동 복사(할 일 5). 마이크는 장치로 보이나 녹음 미확인 |
| 자동 밝기, 방향 센서 | 됨 | `sensors.pack`과 부팅 인자 `tb710fu-als=1`이 빠져 있었다. **화면 자동 회전은 안 됨**: OPDTouchControl 앱(`tools/tb710fu-touch-suite`)이 필요 |
| Bluetooth | 켜짐 | `bluetoothd`가 `kern.hv_vmm_present`를 보고 `APPLE_VIRTUAL`로 떨어졌다. `vmm-hide`에 `bluetoothd`를 넣어 해결. 기기 연결은 미확인 |
| 설정의 에너지 모드 연동 | 설치 안 함 | `tablet-services.yml` 산출물의 `sudo ./install-services.sh`. 없으면 커널은 항상 자동(Balanced)이다 |
| 메뉴 막대·잠금 화면 터치 도구 | 설치 안 함 | `tools/tb710fu-touch-suite` |
| 부팅 메뉴의 0x7F | 일부러 안 씀 | 우리는 1회 시도 뒤 안드로이드 복귀 |

이 표는 옛 이미지(`slot-b-6g-hw`)에서 확인한 것이다. 새 커널에서 소리, 센서, Bluetooth는 다시 확인해야 한다. 원본 `dev`에서 아직 안 가져온 것(선택): 동영상 성능(d1b37bb, 42c3662, be417c2, 95e62b8), 소리 크기 저장(a996221), USB 배터리 팩(b1ef34b), 포고 키보드·트랙패드 개편(d026428), 카메라(14021e7).

## 준비

### A. 태블릿의 macOS에서 바로 작업할 때 (지금 사용자의 방식)

1. Xcode 명령행 도구가 없어 `git`, `python3`, `cc`가 없다. 사용자가 터미널에서 `xcode-select --install`을 실행하고 창에서 설치를 누른다. Homebrew는 있다(`/opt/homebrew`).
2. 그다음 B의 명령을 그대로 쓴다.
3. **이 macOS에서는 자기 이미지(슬롯 b)를 쓸 수 없다.** `diskutil list`에 unixnu의 데이터 영역만 보이고 부팅 파티션은 보이지 않는다. 소스 수정, CI 실행, 이미지 만들기까지는 되고, 쓰기는 태블릿을 안드로이드로 부팅해 adb가 되는 다른 컴퓨터에서 한다.
4. macOS를 재시동하면 Claude 세션도 끊기고 안드로이드로 넘어간다. 재시동 전에 할 일을 커밋한다.

### B. 처음 한 번

```sh
mkdir -p ~/tb710fu && cd ~/tb710fu
git clone -b locked-bl-pl367 https://github.com/bmk-keyeast/UniXNU-tb710fu-macos.git
bash UniXNU-tb710fu-macos/tools/locked/setup_mac.sh     # Homebrew 필요. 마지막에 빠진 것을 알려 준다
gh auth login                                           # CI 산출물을 받을 때. 로그인은 사용자가 한다
```

`setup_mac.sh`는 옆 폴더에 서명 도구(UniXNU-tb710fu), 프레임워크(UniXNU 0c1bac3), venv, avbverify를 만든다. 워크플로 `locked-tools-mac.yml`이 깨끗한 Apple 실리콘 러너에서 이 준비 과정을 시험한다.
이후 스크립트는 bash 4 이상으로 실행한다: `$(brew --prefix)/bin/bash tools/locked/…`

**비공개 폴더는 GitHub에 없다.** 태블릿 macOS에는 2026-12-25에 `~/tb710fu/tb710fu-macos-private/`로 이미 복사해 두었다(SHA-256 대조함). 다른 컴퓨터에서는 윈도우 PC의 `tb710fu-macos-private/`에서 `root-51288437431`, `seed-51578837494`를 뺀 나머지를 직접 옮겨 `~/tb710fu/`에 둔다(묶음 파일은 공간 때문에 2026-12-28에 지움). 없으면 이미지를 만들거나 쓸 수 없지만, 소스 수정과 CI 빌드는 할 수 있다.

## 커널을 고쳐서 태블릿에 올리기

1. 소스를 고치고 `locked-bl-pl367`에 푸시한다(`[skip ci]`).
2. 빌드: 태블릿 macOS에서 `tools/locked/tablet_build.sh`(처음 약 9분, 다시 할 때 약 3분, Xcode 27.3) 또는 `gh workflow run macos-kernel.yml -R bmk-keyeast/UniXNU-tb710fu-macos --ref locked-bl-pl367 -f stage=prelink -f runner=macos-26-intel` (약 20분. arm64 `macos-26`은 약 12분이지만 러너를 못 잡는 일이 많아 둘 다 돌린다). `-R`을 빼면 원본 저장소를 볼 수 있다. 산출물은 **3일** 뒤 사라진다. 로그 앞쪽 bootstrap 단계의 `symbol(s) not found`는 늘 나오는 것이라 실패 원인이 아니다.
3. 최종 이미지(약 2분). 새 커널은 `CARRIER`로 새 UEFI를 꼭 지정한다. 기본값은 옛 UEFI라 `check_align.py`가 거부한다. 태블릿에서 빌드했으면 `RUN:` 대신 그 `kernel.macho` 경로를 준다. 첫 빌드는 경로가 짧아 `__TEXT`가 다른 자리에 놓였다(`__NATIVE_RODATA` 없음). 부팅된 적 없는 배치라 버렸고, 스크립트가 늘 서버와 같은 배치로 묶는다.

   ```sh
   . tools/locked/env.sh        # 윈도우 PC는 그 전에: . ../tb710fu-macos-private/tools/winenv.sh
   export CARRIER="$PRIV/tools/carrier-uefi32/boot-carrier.img" TB710FU_REPO=bmk-keyeast/UniXNU-tb710fu-macos
   export EXTRA_ARGS="wifi=5 bt=4 tb710fu-cdc=1 audio=4 tb710fu-als=1 tb710fu-charge-limit=80 vm-swapin-io=1 tb710fu-dp=2"
   bash tools/locked/build_image.sh RUN:<run id> TAG "$PRIV/payload-identity/payload.img"
   ```

   바탕 payload에 새 ADT, GPU addon, 명령줄이 들어 있고 커널만 바뀐다. `ALIGN CHECK`, `FAT CHECK PASS`, `VERIFY PASS`가 모두 나와야 한다. 인자만 바꾸려면 `RUN:` 대신 `$WORK/TAG/kernel.raw`를 준다.
4. 태블릿을 안드로이드로 부팅하고 USB로 연결한 뒤: `tools/locked/flash_slot_b.sh $PRIV/slot-b-TAG/slot-b`. 슬롯 b를 쓰고, 대조하고, 시도 횟수를 1로 맞추고, macOS로 재부팅한다.
5. 부팅에 실패하거나 macOS를 재시동하면 안드로이드로 돌아온다. 그때 `tools/locked/read_klog.sh $PRIV/klog-N`으로 직전 macOS 커널 로그를 받는다(재시동·비정상 종료 때 저장됨. 패닉은 저장되지 않는다).

`build_image.sh`가 하는 일: 커널에 진입 색 띠(`probe_fileset.py`)와 로그 저장 + 추가 인자(`probe_klog.py`)를 넣고, 봉인하고, LZMA로 눌러 기존 payload의 커널만 바꾸고(`fat_replace.py`), 슬롯 b 세 파일을 서명해 실제 libavb로 검증한다. 2026-12-25에 `slot-b-6g-tp`를 다시 만들어 서명용 무작위 salt를 빼고 똑같이 나오는 것을 확인했다.

- 부팅 인자는 payload의 `/EFI/UniXNU/unixnu.toml`에 있고 **1023바이트가 한도**다(지금 998). 넘치는 것은 `EXTRA_ARGS`로 커널 안에 넣는다. DarwinBoot가 읽는 인자(`outside-*` 등)는 toml에만 넣는다.
- 안드로이드에서 macOS로 가기: KernelSU 앱 → 모듈 "Reboot to macOS" → 실행 버튼. 소스는 `tools/locked/ksu-switch-to-macos/`(세 파일을 zip으로 묶어 설치). v2부터 시도 횟수를 1로 맞춘다.

## 태블릿에 접속하기

- macOS: 시스템 설정 → 일반 → 공유 → 원격 로그인. x4 이미지부터는 재부팅해도 켜져 있다. 맥에서 새 키를 만들어(`ssh-keygen`) 사용자가 태블릿 `~/.ssh/authorized_keys`에 넣는다. 로그는 zsh 내장 `log`가 아니라 `/usr/bin/log`를 쓴다.
- SSH로 화면을 보거나(`screencapture -x`) 누르려면 태블릿에서 `sshd-keygen-wrapper`에 "화면 및 시스템 오디오 녹음"과 "기기 제어 및 데이터 접근"(예전의 손쉬운 사용)을 허용해야 한다. 지금은 허용돼 있다.
- 태블릿을 누르는 시험 전에는 사용자가 쓰고 있지 않은지 확인한다(`HIDIdleTime`). 커버를 닫으면 잠들어 SSH가 끊긴다.
- macOS 재시동(sudo 없이): `osascript -e 'tell application "System Events" to restart'`

## 화면 키보드

`tools/macos/tb710fu-osk.js`(JXA, 컴파일 불필요)를 `/Users/Shared/TB710FU/`에, `tb710fu-osk.plist`를 `~/Library/LaunchAgents/`에 둔다. 고친 뒤 `launchctl kickstart -k gui/$(id -u)/local.tb710fu.osk`. 회귀 시험은 `test-osk.js`.
키는 터치 드라이버의 가상 하드웨어 키보드로 보낸다(HID 0x27c6:0x9969, feature report 7, 규격은 `package/Tb710fuInput/Opd2515KbdProto.h`). 장치가 없거나 오류가 나면 예전 방식(CGEvent)으로 돌아가고, 어느 쪽인지 `/tmp/tb710fu-osk.log`에 찍는다. 입력칸을 누를 때 저절로 뜨는 것은 여전히 "기기 제어 및 데이터 접근" 권한이 필요하다. **2026-12-27 변경, 실기 미확인.** 태블릿에는 아직 예전 파일이 있다.
JXA 함정: NSInteger는 문자열로 온다(`Number()` 필요). 구조체를 받는 메서드는 재정의할 수 없다. CGColor를 넘기면 죽는다.

## 할 일 (중요한 순서)

1. **USB-C 화면: 켤 때 검던 문제는 원인을 찾아 고쳤다(2026-12-30).** INTF_0가 돌기 전에 올린 파이프가 멈춘 채 남아, 믹서가 바탕색만 내보냈다(레지스터 값은 정상일 때와 같다). 이제 INTF_0와 DP 스트림을 먼저 켜고 `INTF_FRAME_COUNT`가 2가 된 뒤 파이프를 올린다. 같은 이미지에서 비교: 옛 순서는 5번 중 4번 검정, 새 순서만 쓰면 24번 모두 그림(재연결 22번 포함), 60 Hz로 한 번 바꿨다가 120 Hz로 돌아오는 것도 정상. 옛 순서로 검어진 직후에는 새 순서도 4번 중 2번 검었다(멈춘 파이프가 다음 시작까지 남는다). 파이프를 DMA4/5(커서용)에서 DMA0/1로 바꾼 것만으로는 낫지 않았다. **남은 것:** 주사율을 반복해서 바꾸던 중의 갑작스러운 리셋(두 번, 패닉 문구 없음, 원인 미확인)이 새 순서에서도 나는지. 확인 방법: `sudo sysctl kern.tb710fu_dp_control=24` 뒤 `kern.tb710fu_dp_status`의 `crc`가 `0/0`이면 검정이다(눈으로 본 것과 일치했다). control 4, 3은 소프트웨어 재연결이다. **DPU 레지스터를 구역째 읽지 않는다.** 빈 주소를 읽던 중 태블릿이 리셋됐다. 리눅스가 쓰는 주소만 읽는다.
2. **충전 제한 확인.** `sysctl kern.tb710fu_charge_limit`(80이어야 함), 80 %에서 충전이 멈추는지. macOS 설정과 연결하는 서비스는 `$PRIV/services-52194883373`에 있고 사용자가 `sudo ./install-services.sh`로 설치한다.
3. **안정성과 이득 측정.** 며칠 써 보고, 최적화를 하나씩 끈 상태와 비교한다. 이상하면 위 표의 끄기 인자로 범위를 좁힌다. USB 직렬 포트가 끊기던 이유도 본다.
4. **새 화면 키보드 설치**(위 "화면 키보드" 절). 태블릿에는 예전 파일이 있다.
5. **소리 플러그인 자동 연결.** 커널 0022가 `/private/var/ngpu/audio`를 `/Library/Audio/Plug-Ins/HAL`에 마운트해야 하는데 우리 기기에서는 마운트되지 않는다(파일은 `/private/var/ngpu/audio`에 도착함). 결과(`native_gpu_addon4_stage/status`)를 커널이 찍지 않아 원인 미확인. 지금은 사용자가 한 번 복사해서 쓴다: `sudo cp -R /private/var/ngpu/audio/Tb710fuAudio.driver /Library/Audio/Plug-Ins/HAL/ && sudo killall coreaudiod`. Data를 초기화하거나 플러그인을 새로 빌드하면 다시 복사해야 한다(새 cdhash는 trust cache에도 필요).
6. **X4 코어 사용 다시 재기.** 옛 이미지에서는 우리 수정으로 약 14 % → 28~34 %였다(`tools/macos/bench-cores.js 10 33`, 부하가 낮을 때). 지금 커널은 원본 0039·0048·0050을 쓰며 아직 재지 않았다.
7. **잠자기 뒤 시계가 늦어진다.** 커버를 닫았다 열자 165초 느렸고 바로 맞춰지지 않았다. 잠든 동안 시간이 흐르지 않는 것으로 보인다(`IOPMrootDomain`, RTC, `timed` 쪽 확인).
8. **날씨·사진 앱에서 커널 패닉 (가장 급함).** 2026-12-28 11:44 `slot-b-7g-opt2`에서 날씨 앱의 검색을 누르자 재부팅됐다. 2026-12-25에는 옛 커널(RAM 6 GiB, 최적화 없음)에서도 날씨 앱을 연 지 3초 만에 저절로 재부팅됐고(`klog-11`), 사진 앱에서도 한 번 그랬다. 그래서 새 최적화나 RAM 확장이 원인일 가능성은 낮다(같은 원인인지는 미확인). 저장된 로그에는 패닉 문구가 없다. **잡는 방법:** USB를 PC에 꽂고 `tools/locked/usb_log.py`를 켠 채로 날씨 앱에서 검색한다. 패닉이 나면 커널이 멈춘 채 USB로 문구를 내보내므로(0014) 강제로 끄지 말고 기다린다. `probe_bands.py --panic-text`는 `probe_klog.py`와 같은 빈 공간을 써서 함께 못 넣는다.
9. **로그인 화면에서 audiomxd가 쉬지 않고 재접속**해 CPU를 쓴다. 로그인하면 멈춘다.
10. 저장 공간 확장: `unixnu`(100 GiB)는 userdata(114.7 GiB) 바로 뒤에 있다. userdata 끝을 잘라 두 번째 파티션으로 만들고 드라이버가 추가 디스크로 보여 주는 방법이면 macOS를 유지할 수 있다(미착수).
11. 화면 자동 회전(OPDTouchControl), 마이크 녹음, 동영상 디코드, 카메라 화면, Bluetooth 기기 연결, `slot-b-auth-scroll-gesture` 실기 확인(Apple 계정 로그인, 최저 트랙패드 스크롤, 3손가락 스와이프).
12. 개인 백업: SMB 서버가 다시 연결되면 한다.
13. **절전 전력 줄이기.** 얕은 절전은 잠든 동안 약 2.5 W다(94 %에서 31.6분 자고 91 %). 밤새 60 %가 0 %가 됐다. 이제 깊은 절전이 있고 기본으로 켜진다. 스위치는 `kern.tb710fu_sleep_depth`(0~3, 기본 3), `_sleep_rpmh`(0/1), `_sleep_ufs`(0~2), `_sleep_parts`(1+8+32, 기본 41. 64는 잘 때 오디오 그래프 닫기인데 **기본 꺼짐**: merge1의 배터리 정보 멈춤이 이것 때문이라고 봤지만 아니다. 그래프를 열어 둔 merge2도 멈췄다. 꺼 둔 채로만 오래 재 봤다), `_sleep_wake_after`(초)이고 결과는 `kern.tb710fu_lpm_stats`, `_lpm_subs`, `_sleep_status`에 나온다. 충전 제한(80 %)이 켜진 채 그 아래에서 충전 중이면 `TB710FU charge limit` assertion 때문에 자지 않고 화면만 꺼진다(`att=0`, `System sleep prevented by kPMCPUAssertion`). 시험할 때만 `kern.tb710fu_charge_limit=0`으로 풀고 되돌린다. 충전 중에는 macOS가 약 10초 뒤에 자므로 `wake_after`는 30초 이상으로 준다. **아래는 병합 전 드라이버 기록이다(`tb710fu_sleep_state`·`votes`·`after`와 parts 2·4·16은 지금 커널에 없다):**
    - `kern.tb710fu_sleep_state=1090569028`(0x4100c344, CPU 묶음 전원 끄기). 0은 예전처럼 WFI.
    - `kern.tb710fu_sleep_votes`는 잠든 동안 0으로 내릴 항목의 비트(번호는 `sysctl kern.tb710fu_sleep_status`의 `votes` 줄, 부팅마다 다를 수 있으니 주소로 찾는다). 되는 조합: `300a0`(mxc) `50004`(SH0) `50000`(MC0) `30000`(cx) `30010`(mx).
    - `kern.tb710fu_sleep_after=초`는 다음 절전을 그 시간 뒤에 한 번 깨운다. `hw.tb710fu_panel_dark=1`은 화면 엔진의 DDR 읽기를 멈춘다.
    - **하면 리셋되는 것:** DDR 버스와 MM0/MM1을 mxc 없이 내리기, MM0/MM1 내리기(화면 엔진이 켜져 있다), 상태 0x40000004(L3가 비워지지 않아 깨어날 때 옛 `cpu_reset_handler`를 읽는 것으로 보인다).
    - **밤샘 결과(2026-12-31):** 12.94시간 한 번에 잤고 전원 버튼(INTID 513)으로 깼다. 89 % → 17 %, 시간당 5.6 %, 약 1.9 W(전압 3.85 V로 가정). CPU 묶음은 그동안 내내 꺼져 있었으니(`apss` 46585초) 남은 1.9 W는 CPU가 아니다. 같은 방식의 sheng은 13.1시간에 0.46 W였고 거기도 `aosd`·`cxsd`·`ddr`는 0이었다. 차이는 화면 엔진·USB·UFS 클록·부트로더 투표를 끄는 것이다.
    - **패널이 꺼진 적이 없었다(deep3에서 수정, 실기 확인):** 짧은 DCS 명령 머리에 긴 패킷 전용 비트 30이 켜져 있어 0x28/0x10/0x11/0x29가 전부 시간 초과(rc 5)였다. 이제 네 명령 모두 rc 1이고 화면이 다시 켜진다.
    - **`kern.tb710fu_sleep_parts`(재부팅하면 0):** 1 AOSS 알림, 2 USB 클록, 4 저장장치 클록, 8 화면 엔진 정지, 16 부트로더 버스 표, 32 GPU. 15초 절전 통과: 1, 17, 25(25는 두 번), 9, 32, 41. 2는 시험 전. **4는 데이터가 걸려 있어 시험하지 않기로 했다.** 권장: state `1090569028`, votes `300a0,50004,50000,30000,30010`, `hw.tb710fu_panel_dark=3`, **parts 41**(1+8+32). **밤샘 확정(2027-01-01): 16.46시간에 97 % → 45 %, 시간당 3.2 %, 약 1.1 W.** 같은 방법으로 계산한 이전 deep2 하룻밤은 시간당 5.6 %, 1.9 W였다(약 43 % 감소). 중간에 한 번 깼고 마지막 잠은 14.13시간에 91 % → 45 %다. 깬 뒤 GPU 오류 0, WindowServer 그대로, 새 패닉 없음.
    - **parts 25로 잔 뒤 포고 키보드가 먹통이 됐다**(연결은 잡히는데 수신 없음, 떼었다 붙여도 그대로, 재시동하면 정상). 원인은 parts 16이 키보드 버스 QUP1을 내린 것이다: parts 9로 잔 뒤에는 입력이 된다(사용자 확인). deep5부터 parts 16에서 QUP0~2를 뺐고, 그 parts 16은 시험 전이다. 키보드 전원은 끄지 않는다(사용자 결정 2026-12-31). 앞으로 절전 항목은 깨어난 뒤 키보드까지 확인한다.
    - **쓰지 말 것:** parts 25 + MM0·MM1·mmcx 표(`50028,5002c,30080`)는 화면 엔진을 멈춰도 태블릿을 리셋시킨다(패닉 문구 없음).
    - **GPU 끄기(parts 32, deep5, 실기 확인):** 잠들 때 GMU에 slumber를 보내고 GPU의 RSC를 재운다. 깨면 GMU 펌웨어·HFI·CP를 다시 올린다(약 12 ms). `tb710fu_sleep_status`의 `gpugx=0`과 `gpu off … rsc=1 | on: ok`로 확인한다. CX 전원·클록·SMMU는 켜 둔다(`gpucx=1`). 레귤레이터는 쓰지 않는다. 작업이 남아 있으면 그 절전에서는 `stayed on`으로 건너뛴다.
    - **전에 안 됐던 이유:** 원본(sheng) 표의 RSC 순서표 주소가 A740/A750용 0x154가 아니라 0x180이었고, HIDDEN_TCS_CMD2가 0x80000021이 아니라 0x80000000이었다(리눅스 `a6xx_gmu_rpmh_init`). 켤 때는 안 쓰여서 드러나지 않았다. 고치기 전(deep4)에는 GX는 꺼졌지만 RSC가 잠들지 않아 다시 켜지지 않았다.
    - **타이머(`tb710fu_sleep_after`)로 깨우면 DarkWake라서 약 5초 뒤 macOS가 Maintenance Sleep으로 다시 재운다.** 타이머는 한 번만 쓰이므로 그 뒤에는 전원 버튼을 눌러야 깬다. 고장이 아니다. 시험 스크립트는 깨자마자 `caffeinate -u`를 걸어야 한다. 잔량(`AppleRawCurrentCapacity`)은 1 % 단위로만 나온다.
    - 잠든 순간 mdss·usb·ufs·pcie0 전원은 아직 켜져 있고 aosd·cxsd·ddr 카운터는 0이다.
    - `pmset sleepnow` 뒤 12초 안에 깨우면 화면이 꺼진 채 남는다. `kBlankLockScreenSuppressNs` 때문이고 전원 버튼은 다른 경로다.
    - **남은 것:** 덮개로 깨기 확인, 1.1 W를 더 줄이기, parts 41 조합을 커널 기본값으로 켜기(끄는 스위치는 남길 것). `aosd`·`cxsd`·`ddr` 횟수는 아직 0이라 칩 전체는 잠들지 않는다. 다음 후보: ACV, 부트로더가 남긴 투표(CN0, SN0 등), AOSS `cx_mol`/`ddr_mol`, 화면 엔진 전원 끄기, Wi-Fi·USB·UFS 클록.
    - **칩 전체 절전(CXSD + DDR) 조사, 2027-01-01. 길은 있지만 아직 못 들어간다.**
      - 메인라인 `sm8650.dtsi`의 가장 깊은 상태(`cluster_sleep_1`)는 우리가 쓰는 `0x4100c344`와 같다. CONTROL_TCS가 0개라 다음 깨우기 시각을 RSC에 쓸 필요도 없다. 따로 켜는 스위치는 없고, CX를 잡은 것이 모두 놓으면 하드웨어가 들어간다. **SM8650에서 실제로 된다:** armada-os(7.2.6 + 자체 패치, KONKR Pocket FIT G3, 이슈 1102의 20261213 댓글)는 17.3시간 중 cxsd·ddr 99.92 %였다. `aosd`는 거기서도 0이고 배터리는 평균 81 mA를 썼다. 쓰인 패치 목록은 armada-os PR 545·723(PCIe D3cold, PCIe suspend OPP, 잠들 때 오디오 그래프 닫기, 레귤레이터 LPM).
      - 같은 계열 macOS에서는 된다: SM8750의 `yzddmr6/onepluspad-2pro-macos`와 `chenyuhao0628/legion-y700-gen4-macos`(실험 41, 46번)가 잠든 시간의 96~99 %를 CXSD·DDR 절전으로 보냈고 0.39 W 미만이다.
      - **먼저 읽을 것(같은 SM8650, macOS, 2026-12-30): `PolCPP/unixnu-y700-gen3`의 `docs/llm/sleep.md`와 `safety.md`(GPL-2.0).** CXSD 없이 DDR만 쉬게 해서(잠든 시간의 77 %) 시간당 약 1.3 %다. 순서와 조건 9개, 못 깨어날 때 찾는 법이 있다. 특히 QDSS 클록을 한 번 켰다 끄는 AOSS 메시지 두 개, GPU CX까지 끄기, PCIe 내리기가 없으면 깨어날 때 멈춘다.
      - 원본 `upstream/dev` `e7b308d`(2026-12-31, 같은 TB710FU)도 잠들 때 오디오 그래프 닫기, UFS Hibern8 + 클록 끄기, MC0/SH0/ACV 내리기를 넣었다. 대기 전력은 "implied ~0.4-0.5 W"라고 적혀 있고 밤샘 측정은 없다.
      - **주의: 지금 기본값은 cx(30000)·mx(30010) 요청도 내린다.** DDR이 아직 안 쉬어서 16시간도 괜찮았지만, Y700 3세대는 DDR이 쉬는 상태에서 cx/mx/xo를 내리자 깨어나지 못했고 워치독도 안 걸렸다. DDR을 쉬게 하는 작업을 시작하면 cx·mx를 먼저 기본값에서 뺄 것.
      - 우리 쪽에 남은 것: (1) 깨우기를 PDC(0x0b220000, 전원 버튼은 핀 1)로 걸기. CX가 꺼지면 PDC를 지나는 인터럽트만 CPU를 깨운다. **이것 없이 나머지를 끄면 못 깨어날 수 있다.** caihong은 PDC가 보호돼 있다고 적었으니 읽기부터 조심할 것. (2) Wi-Fi PCIe를 L2로 보내고 끄기(메인라인 `dw_pcie_suspend_noirq`). (3) USB 컨트롤러 끄기. (4) UFS를 Hibern8로 보낸 뒤 클록 끄기(**사용자 결정으로 시험 보류**). (5) 화면 엔진을 처음부터 다시 켜는 코드. CX가 꺼지면 부트로더가 맞춘 화면 설정이 사라져 검은 화면으로 깨어난다(실험 41번). (6) ADSP: SMEM 기록상 부팅 뒤 한 번도 잠들지 않았다(count=0). 안드로이드의 값과 비교할 것.
    - macOS는 자동으로 잠들지 않게 두었다(`pmset -a sleep 0`, 사용자 결정 2026-12-31). 전원 버튼과 키보드 덮기만 재운다.
    - 화면 꺼짐(깨어 있음) 약 2.7 W: Wi-Fi 약 0.1 W, 포고 키보드 약 0.1 W이고 나머지는 칩이다.

해 봤는데 안 된 것: 백그라운드 분석 서비스 끄기(SIP가 막음).
