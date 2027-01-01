# TB710FU macOS 작업 노트 (잠긴 부트로더)

**현재 상태와 할 일은 [HANDOFF.md](HANDOFF.md)에 있다.** 이 파일은 결정, 규칙, 전체 기록이다. 본문에서 "scratchpad"라고 부르는 스크립트는 이제 `tools/locked/diag/`에 있다(`find_inode.py`, `name.py`는 제외).

macOS 작업은 시작하기 전에 이 파일부터 읽는다. 결정이나 상태가 바뀌면 이 파일을 먼저 고친다.
자세한 검증 기록은 [docs/LOCKED_BOOTLOADER.md](docs/LOCKED_BOOTLOADER.md)에 있다.

## 1. 결정된 것 (2026-12-23)

- **구성은 세 OS다.**
  - 안드로이드 슬롯: kShimC 메뉴로 안드로이드와 Arch Linux를 고른다.
  - 나머지 슬롯: macOS 27.3을 **네이티브로** 부팅한다.
  - macOS를 kShimC로 띄우지 않는다. 사용자는 kShimC를 믿지 않는다(커널 전에 화면을 초기화한다). 이상하면 곧바로 네이티브 경로로 간다.
- **기반은 limingerf/UniXNU-tb710fu**(macOS 27.3, 26C5035r)다. UEFI는 limingerf/unixnu-tb710uefi의 `Artifacts/SILICIUM_UEFI.fd`(`451fe545…`)를 쓴다.
- **저장소**: 이 포크(bmk-keyeast/UniXNU-tb710fu-macos)의 `locked-bl` 브랜치. 사용자 자신의 기록은 bmk-keyeast/UniXNU-tb710fu와 bmk-keyeast/tb710fu-arch-linux에 있다.
- **안드로이드 재설치는 사용자가 한다.** LTBox로 새 안드로이드를 깔고 데이터를 전부 지운다. 이때 ABL 취약점(testkey 신뢰)은 그대로 둔다.
- **파티션**: userdata를 줄이고 그 뒤에 `unixnu`(약 100 GB)를 추가한다. userdata는 어차피 지워지므로 f2fs 축소나 백업은 하지 않는다.

## 2. 부팅·서명 규칙 (어기면 부팅 안 됨)

- ABL은 **AOSP testkey**(`2597c218aae470a130f61162feaae70afd97f011`)만 믿는다. 부트로더는 잠겨 있고 fastboot flash는 거부된다.
- macOS 슬롯은 **안드로이드 슬롯의 체인을 testkey로 다시 서명해서** 만든다. 사용자 저장소의 `scripts/sign-images.sh` 방식이다.
  - vbmeta는 안드로이드 슬롯 vbmeta를 복사하고, vendor_boot 해시만 다시 계산해서 testkey로 서명한다.
  - boot에는 testkey footer를 붙인다. rollback 값은 안드로이드 boot의 rollback index(위치 3)를 쓰고, `os_version`과 `security_patch` 속성도 안드로이드 boot에서 복사한다. 이 속성이 없으면 ABL이 거부한다.
  - dtbo, init_boot, vbmeta_system, **pvmfw**, recovery는 안드로이드 슬롯에서 복사한다. pvmfw가 빠지면 검증에 실패한다.
  - `avbsign.py footer`는 footer가 없는 원본만 받는다. limingerf 이미지는 AVBf footer를 먼저 떼야 한다.
- **upstream의 독립 vbmeta(Flags 2 또는 0)는 쓰지 않는다.**
  - ABL은 `num of loaded partitions == requested`를 확인한다. Flags 0이면 5개 중 2개만 로드되어 실패한다.
  - Flags 2는 검증을 건너뛰는데, 잠긴 상태의 ABL이 이걸 받아 주는지는 확인되지 않았다.
- **boot carrier 형식**: v4 헤더, 램디스크 0. 커널 자리에 gzip(BootShim 192 B + FD 3 MiB)과 DTB를 넣는다. BootShim 로드 주소는 `0xA7100000`이다. FD 교체는 `tools/repack_handoff_boot.py`로 한다.
- **vendor_boot**: v4 형식이고 파티션 크기는 96 MiB다. vendor ramdisk는 FAT 페이로드(86 MiB, LZMA 커널·ADT·trustcache·addon·`data.dbr`)이고, DTB는 순정 그대로 쓴다.
- **오프라인 검증은 반드시 한다.**
  - `avbverify.exe`(워크플로 `locked-avbverify.yml`의 산출물, 실제 libavb, 잠긴 상태, testkey만 신뢰)를 `tools/locked/avb_cases.py`로 돌려 RESULT OK와 5/5 로드를 확인한다.
  - 사용자 저장소의 `build/avbcheck.py`와 `build/dtcheck.py`도 돌린다.

## 2a. CI 규칙 (워크플로를 고치거나 돌리기 전에 반드시 확인)

- **모든 macOS 워크플로는 Intel(`macos-26-intel`) 경로를 가진다.** arm64 `macos-26` 러너는 용량 부족으로 자주 "not acquired"가 나고 약 15분 뒤 취소된다. arm64만 걸어 두지 않는다.
- **Intel에서는 `brew install llvm`/`lld`/`dtc`를 쓰지 않는다.** x86_64 macOS 26용 bottle이 없어서 소스에서 빌드한다(몇 시간). conda-forge `clang`/`lld`/`llvm-tools` 23.1.7과 `dtc`를 받아 `$(brew --prefix)/opt/{llvm,lld}`에 링크한다. arm64 Homebrew LLVM과 같은 버전이다. `macos-kernel.yml`과 `uefi-lzma.yml`이 그 예다.
  - 2026-12-24에 `uefi-lzma.yml`을 Intel 매트릭스에 추가하면서 이 규칙을 빠뜨렸다. 그래서 `brew install llvm`에서 15분 넘게 멈췄다(run 51478915135, 취소). conda 경로를 넣어 다시 돌렸다(run 51482205468).
- **conda LLVM의 `cc`/`c++`는 치운다.** 펌웨어 BaseTools 같은 호스트 도구는 Xcode `cc`로 빌드해야 한다. conda clang 23 `cc`가 PATH 앞에 오면 `-Wunused-but-set-global` 경고가 `-Werror`로 에러가 되어 GenFw 빌드가 실패한다(run 51482205468). `uefi-lzma.yml`은 `$TC/bin/{cc,c++,gcc,g++,cpp}`를 `.conda`로 이름을 바꾼다.
- **산출물의 빌드 러너는 로그로 확인하고 말한다.** 기억으로 말하지 않는다. 설치된 커널(prelink run 51283725321)은 **arm64 러너 + Homebrew LLVM 23.1.7 + Xcode 26.6**으로 빌드했다(upstream과 같은 툴체인). conda로 빌드한 것이 아니다. 실제 DarwinBoot 파서(5243c68) 검사도 통과했다(verify-prelink run 51478985947, 압축을 푼 sha `d9f2ff6a…`가 설치본과 같음). Intel로 빌드한 것은 rootfs, Data 시드, payload다.

## 3. 안전 규칙

- **기기에 쓰기 전에는 매번 사용자 승인을 받는다.** 검증되지 않은 새 이미지는 미검증이라고 분명히 말한다.
- 슬롯 전환은 사용자가 직접 한다. 안드로이드 슬롯은 건드리지 않는다.
- **boot 슬롯 속성은 0x3F**(우선순위 3, 활성, 재시도 7, 성공 비트 없음)로 둔다. upstream의 0x7F는 성공 비트가 켜져 있어서 ABL이 안드로이드로 fallback하지 않는다. 그러면 부트루프가 영구히 이어진다.
- **UEFI 메뉴 기본값은 안드로이드로 하고 타임아웃을 둔다**(`unixnu.toml [boot]`). macOS가 패닉으로 재부팅해도 안드로이드로 가서 ADSP가 다시 초기화된다.
- **OTG와 PMIC 고착**: 2026-11-15에 USB-C 호스트 모드 상태로 리셋된 뒤 USB 입력이 막혔다. ADSP 충전 펌웨어가 다시 떠야 풀린다(안드로이드 또는 macOS의 ADSP 시작). 부팅이 ADSP 전에 죽는 루프를 만들지 않는다.
- **EDL**:
  - 도구: LTBox v2.5.4 (`C:\Users\bmk\Downloads\LTBox-win_amd64-v2.5.4\bin\tools`)
  - Sahara: `QSaharaServer -s 13:xbl_s_devprg_ns.melf`, Firehose: `fh_loader`
  - **PowerShell에서 실행한다.** Git Bash는 `\\.\COM` 경로를 망가뜨린다.
  - 진입은 `adb reboot edl`로 한다.
  - 쓴 뒤에는 반드시 다시 읽어서 대조한다.
- **개인정보와 라이선스**:
  - 기기 시리얼(unique_chip_id)과 macOS 계정 비밀번호는 공개 CI 입력에 넣지 않는다. ADT는 로컬에서 패치한다.
  - IPSW에서 나온 루트 이미지와 기기 덤프는 공개 저장소나 릴리스에 올리지 않는다.
- **PC 사정**: 여유 공간이 약 33 GB뿐이고, WSL과 C 컴파일러가 없다. 루트 이미지(16.4 GiB)는 PC에 저장하지 않는다. CI 산출물을 받는 대로 adb로 태블릿에서 `dd`로 `unixnu`에 흘려 쓴다. 무거운 빌드는 GitHub Actions에서 한다.

## 4. 파티션 작업 순서 (사용자가 안드로이드를 재설치한 뒤)

1. EDL로 **읽기만** 한다: LUN0과 LUN4의 GPT, 안드로이드 슬롯 부팅 파티션(약 300 MB). 이걸로 활성 슬롯과 실제 LBA를 확인한다.
2. userdata 축소와 `unixnu` 크기를 계산해서 사용자에게 보여 주고 **승인을 받는다.**
3. EDL로 쓴다: 주 GPT와 백업 GPT(CRC 포함), userdata 앞 64 MiB 0으로 채우기. 다시 읽어서 대조한다. 재부팅하면 안드로이드가 새 크기로 자동 포맷한다.
   - **안드로이드 초기 설정은 이 단계가 끝난 다음에 하도록 안내한다.**
4. ~~`tools/ci_userdata.py` LBA 수정~~ (완료: `35176448..61390842`). 그다음 `macos-userdata.yml`로 루트 이미지와 Data 시드를 빌드한다.
5. 루트 이미지를 `unixnu`에 흘려 쓴다. macOS 슬롯 3종을 서명하고 오프라인으로 검증한 뒤 승인을 받아 쓴다. 안드로이드 슬롯 체인도 복사한다.
6. 안드로이드에 KSU 슬롯 모듈을 넣는다. 필요하면 kShimC를 다시 패킹한다.

## 5. 진행 상황

- [x] 포크 생성, Actions 활성화, `locked-bl` 브랜치
- [x] 오프라인 libavb 검증: limingerf 형식 slot b를 재서명하면 OK, 5/5 검증 (11-10 순정 덤프 기준)
- [x] 커널 prelink CI 성공 (run 51268744750). wpa_supplicant 단계만 Xcode 26.6 lipo 인자 순서 때문에 실패했고, 수정한 뒤 다시 돌렸다.
- [x] **커널 prelink CI 전 단계 성공** (2026-12-23, run 51283725321, arm64 `macos-26`, 약 10분). wpa_supplicant 포함 전부 통과했다. 산출물은 `tb710fu-prelink-51283725321`(약 40 MB)이다.
  - CI 메모: `macos-26` arm64 러너는 용량 부족으로 15분 안에 못 잡으면 자동 취소된다("not acquired"). 이것은 빌드 실패가 아니다. 워크플로에 `runner` 입력(`macos-26` / `macos-26-intel`)을 추가했고, 동시 실행 그룹도 러너별로 나눴다.
  - Intel 러너: Homebrew에 x86_64 macOS 26 바이너리 패키지가 없다(llvm·lld·dtc·mtools·unifdef). 그래서 Intel에서는 conda-forge LLVM 23.1.7과 dtc를 `$(brew --prefix)/opt/{llvm,lld}`에 링크해서 쓴다. 도구 설치 단계까지만 확인했고, 빌드 끝까지는 돌려 보지 못했다.
- [x] 사용자의 LTBox 펌웨어 재설치 (2026-12-23). 롬은 `C:\lenovo\romfiles_new\RomFiles\TB710FU_ROW_OPEN_USER_Q00019.0_A17_ZUI_18.5.10.114_ST_261124`(ROW, Android 17, ZUI 18.5.10.114)이다.
  - 재설치 뒤 EDL로 읽어 보니 vbmeta_a는 그대로 testkey 체인이다(최상위 키와 boot·recovery·vbmeta_system 체인 키 모두 `2597c218…`).
  - abl_a는 11-10 덤프와 바이트 단위로 같다. 취약점이 있는 ABL이 유지됐다.
  - 저장장치는 256 GB 모델이다(LUN0 234.19 GiB). 슬롯 a가 활성이다(boot_a `0x77`, boot_b `0x00`).
- [x] **LUN0 GPT 재파티셔닝** (2026-12-23, 사용자 승인, EDL, 다시 읽어 전부 일치)
  - userdata: LBA `5105064..35176447` (114.71 GiB)
  - **unixnu: LBA `35176448..61390842` (100.00 GiB, 1 MiB 정렬)**
    - 항목은 14번이다. 타입은 Linux data GUID이고, macOS 쪽은 이름으로 찾는다.
  - metadata 전체와 userdata·unixnu 앞 64 MiB를 0으로 채웠다. 그 뒤 리셋해서 안드로이드가 새로 포맷하게 했다.
  - 원래 GPT 백업은 세션 scratchpad `edl/orig/`에만 있다. 필요하면 위 LBA로 다시 만들 수 있다.
  - `tools/ci_userdata.py`의 `PARTITION_FIRST_LBA`를 `35176448`로 고쳤다. Data 볼륨 기본값은 82 GiB다.
  - `board.toml [userdata]`는 용량 상한 값이라 그대로 뒀다.
- [x] 안드로이드 초기 설정과 KernelSU 루트 (사용자, 2026-12-23). RAM은 8 GB로 limingerf 보드와 같다.
- [ ] **첫 설치 진행 중 (2026-12-23)**: 사용자는 "설치와 검증까지 진행, 재부팅 금지"를 승인했다.
  - 비공개 값:
    - 시리얼과 산출물 키는 저장소 시크릿 `TB710FU_UNIQUE_CHIP_ID`와 `TB710FU_ARTIFACT_KEY`에 들어 있다.
    - 로컬 사본은 `../tb710fu-macos-private/`에 있다(커밋 금지).
  - CI 산출물은 모두 AES-256-CTR로 암호화해서 올린다(공개 포크라서).
  - 루트 이미지와 Data 시드는 `macos-userdata.yml`로 만든다.
    - 시드 단계에 원래 있던 bash 3.2 빈 배열 버그를 고쳤다.
    - Data 크기는 82 GiB다.
  - payload는 `macos-payload.yml`과 `tools/ci_payload.py`로 만든다.
    - 프레임워크 payload에 LZMA 커널을 넣고 86 MiB로 다시 묶는다.
    - 메뉴 기본값은 안드로이드이고 타임아웃은 10초다.
    - trust cache와 addon은 `assets/verified`의 것을 쓴다.
  - 슬롯 a 체인은 새 펌웨어 기준으로 adb에서 다시 덤프했다(`../tb710fu-macos-private/dump-20261223`).
    - **rollback 하한이 바뀌었다**: 위치 2가 1791158400이다. 나머지는 위치 1이 1, 위치 3이 1736035200이다.
    - boot_a는 여전히 os_version 14, security_patch 2025-01-05이다.
  - 쓰기는 기기가 안드로이드(루트)로 켜진 상태에서 adb로 한다(EDL과 재부팅 없음).
    - `tools/locked/stream_root.py`: 암호화된 산출물을 Range로 받아 복호화하고 `unixnu`에 `dd`한다. 스트림 SHA-256과 기기 readback SHA-256을 모두 대조한다.
    - `tools/locked/write_slot_b.sh`: `*_b`만 쓰고 다시 읽어 대조한다. 슬롯 속성은 바꾸지 않는다.
  - 쓰기 전 검증은 `tools/locked/verify_install.py`로 한다. rollback 하한을 덤프에서 계산하고, RESULT OK, 5/5 로드, ABL 속성을 모두 확인해야 한다.
  - 사용자가 슬롯을 바꿀 때 boot_b 속성은 0x3F로 한다. 지금은 0x00 그대로다.
  - **12-23 결과 (사용자가 18:30에 중단, 이어서 12-24에 설치):**
    - 산출물:
      - 루트 이미지: run 51288437431 (Intel). 평문 17466130432 B, sha `221d18c7…`.
      - Data 시드: run 51289222678 (Intel).
      - prelink: run 51283725321.
    - 첫 스트림 쓰기는 **스트림 해시 불일치로 실패**했다. 원인은 병렬 다운로드 창을 채울 때 `zip()`이 범위 하나를 버린 것이다. 수정했다(`islice`).
    - 두 번째 쓰기는 사용자 요청으로 중단했다.
      - `unixnu` 앞부분은 지금 **불완전하다**. 내일 다시 쓴다.
      - 안드로이드 쪽은 건드리지 않았다.
    - 이제 루트 이미지는 PC에 내려받아 쓴다.
      - `tools/locked/fetch_root.py`는 이어받기가 되고, 다 받으면 복호화 해시를 검증해서 `VERIFIED`를 남긴다.
      - 받는 곳은 `../tb710fu-macos-private/root-51288437431/`(16.3 GiB)이다.
      - `stream_root.py --from-dir`가 이 파일을 쓴다. 스트림 해시와 기기 readback을 대조한다.
    - 첫 payload 빌드는 실패했다. 프레임워크가 커맨드라인을 1000 B로 제한하는데, 이 보드 인자는 1019 B다.
      - `tools/tb710fu_bootargs.py`의 `BOOT_ARGS_LIMIT` 1020에 맞추도록 워크플로에서 패치했다. DarwinBoot 버퍼는 1024 B다.
      - payload는 `.github/payload-request.json`을 push하면 arm64·Intel 매트릭스로 돈다. `workflow_dispatch`는 기본 브랜치에 파일이 있어야 해서 쓸 수 없다.
    - payload가 나오면 `../tb710fu-macos-private/tools/after_payload.sh`가 `tools/locked/prep_slot_b.sh`를 자동으로 돌린다.
      - 하는 일: 복호화, vendor_boot 조립, testkey 서명, `verify_install.py` 통과 확인.
      - 결과는 `slot-b-<run>/PREP-PASS`에 남는다.
    - **12-24: payload 성공 (run 51467027933, Intel)**. 막혔던 세 가지:
      1. 커맨드라인 1000 B 제한 → 보드 상한 1020 B로 패치
      2. PMGR 게이트 → `board.toml [adt.defaults.u32] vmm-present = 1` (+ `sleep-disabled = 1`)
         - 근거: UniXNU 문서에서 PMGR 없는 보드(d1x, evb10, opi5plus, vermeer)는 모두 이 값을 쓴다.
         - 0017 패치에 "AMFI가 `/defaults/vmm-present`를 읽는다"고 적혀 있다.
      3. **ADT 입력 DTS 없음** → `dts/tb710fu.dts`를 새로 작성했다. upstream 입력은 `.local/adt/adt-input4.dtb`인데 커밋되지 않았다.
         - 명세: `tools/verify/verify_adt.py`와 `manifests/baseline.lock.json` 불변식, `docs/HARDWARE.md`, `docs/MEMORY_MAP_8GB.md`
         - 내용: GICv3 `0x17100000`/`0x17180000`, stride `0x40000`, `/arm-io/intc`; CPU 6개(0x000, 0x300~0x700); PSCI smc; 타이머 24 MHz; DRAM `0x8C0000000` + 5 GiB
         - 참고값 교차 확인: 사용자의 이전 iPadOS 시도(`UniXNU-tb710fu/images/vendor_boot.img`의 ADT, `dts/tb710fu.dts`)와 GIC·CPU 값이 같다.
         - **8 GB 모델이라 `owned_memory_size`를 6 GiB에서 5 GiB로 줄였다.** 6 GiB는 12 GB용이다. 실기 4/4 부팅한 사이드카와 같은 값이다.
         - 생성된 ADT는 로컬과 CI 모두에서 `verify_adt.py`와 `check_adt_identity.py`를 통과했다.
         - 실기 부팅은 아직 안 했다. 첫 부팅이 곧 검증이다.
    - 슬롯 b 세트: `../tb710fu-macos-private/slot-b-51467027933/`(`PREP-PASS`)
      - libavb: VERIFY PASS, 5/5 로드, rollback 하한 일치, ABL 속성 OK
      - 메뉴: 기본값 android, 10초
    - **12-24 설치 완료 (무선 adb, 재부팅 없음)**
      - rootfs → `unixnu`: 17466130432 B, 스트림 해시와 기기 readback 해시 모두 `221d18c7…`
      - 슬롯 b 8개 파티션(dtbo, init_boot, pvmfw, vbmeta_system, recovery, boot, vendor_boot, vbmeta)을 쓰고 다시 읽어 전부 일치했다.
      - 사후 확인: 슬롯 a의 boot, vendor_boot, vbmeta, init_boot, dtbo가 덤프와 같다. LUN4 GPT는 boot_a `0x77`, boot_b `0x00`으로 그대로다.
      - 무선 adb 메모: mdns로 같은 기기가 두 번 잡힌다. `ANDROID_SERIAL`로 하나를 지정한다.
      - Git Bash가 `adb push`의 기기 경로를 Windows 경로로 바꾼다. `write_slot_b.sh`에 `MSYS_NO_PATHCONV=1`을 넣었다.
      - **슬롯 전환 (12-24 09:20, 사용자 요청)**: 이 ROM의 `bootctl`은 동작하지 않는다.
        - 그래서 tb710fu-arch-linux의 KSU 모듈 방식으로 부트 HAL을 직접 불렀다: `service call android.hardware.boot.IBootControl/default 9 i32 1`.
        - 결과: boot_b `0x3F`(활성, 재시도 7, 성공 비트 없음), boot_a `0x73`(부팅 가능, 성공 비트 유지). 그 뒤 `adb reboot`.
        - UEFI 메뉴 기본값은 안드로이드(10초)라서 UniXNU를 직접 골라야 한다.
    - **첫 부팅 실패와 수정 (12-24)**
      - 증상: 중국어 TB710FU 메뉴 → UniXNU 메뉴 → `'unixnu' returned: Compromised Data`. Android를 고르면 슬롯 a로 정상 복귀한다.
      - 원인: `tools/ci_payload.py`가 커널을 `lzma.compress(FORMAT_ALONE)`로만 압축했다. 그래서 헤더 크기 필드가 "모름"(`0xFF…FF`)이다.
        - 캐리어의 DarwinBoot(LZMA 패치 0002, `darwinboot-memory-floor` 이전 버전)는 EDK2 `LzmaUefiDecompressGetInfo`를 쓴다. 이 함수가 4 GiB 넘는 크기를 거부하고, DarwinBoot가 `EFI_COMPROMISED_DATA`를 돌려준다.
        - limingerf의 `prepare.py`와 `package_source_storage.py`는 실제 크기를 써 넣는다. 우리 CI 도구에만 그 줄이 빠져 있었다.
      - 오프라인으로 확인한 것: ADT, trustcache, gpuaddon은 DarwinBoot 검사 규칙(현재판과 59fcf5d판)을 그대로 옮긴 검사기로 모두 통과한다.
      - 수정
        - `ci_payload.py`가 실제 크기를 기록한다. 펌웨어처럼 원시 스트림으로 디코드해 검증한다(옛 liblzma는 크기를 아는 `.lzma` 뒤의 끝 표식을 거부한다).
        - 설치된 payload는 크기 필드 8바이트만 고쳤다(143884288). `prep_slot_b.sh`에 `PAYLOAD_IMG`를 넣어 다시 서명했다. VERIFY PASS, 슬롯 b 8개 모두 readback 일치.
        - 산출물: `slot-b-51467027933-lzfix`.
    - **둘째 부팅: `Out of Resources` (12-24)**
      - 원인: `scratch-data.img`는 DBRDISK1 packed Data seed다(논리 크기 82 GiB). board.toml에 `packed_data_ramdisk`가 없었다.
        - 그래서 프레임워크가 `/chosen/memory-map`에 `PackedRAMDisk` 대신 `RAMDisk`를 넣었다.
        - DarwinBoot는 이를 82 GiB로 펼쳐 5 GiB 창에 넣으려 했고, head를 잡지 못해 OOR가 났다.
      - 참고: 사용자 프로젝트의 11-11 OOR(`0f09553`)은 다른 원인이었다. UEFI 맵에 RAM_High가 없었다.
      - 수정: `[payload.adt] packed_data_ramdisk = true`. 로컬 재생성 결과와 설치본 패치가 같았다(이름 필드 13바이트만 다르고, 나머지 차이는 random-seed뿐).
        - DarwinBoot가 창에 복사하는 initrd: 83968 MiB → 21.5 MiB. head는 약 267 MiB.
        - VERIFY PASS. 슬롯 b 8개 모두 readback 일치. 산출물: `slot-b-51467027933-fix2`.
      - 참고: limingerf의 8 GB 기록상 하드웨어 4/4 부팅은 UEFI RAM_High 3 GiB 행에서 했다. 캐리어의 5 GiB 행은 아직 실기에서 검증되지 않았다.
    - **설치는 명령 하나다**: `bash ../tb710fu-macos-private/flash-tomorrow.sh`로 확인만 하고, `--write`로 쓴다.
      - 조건: 안드로이드가 슬롯 a, USB 디버깅, KSU 루트.
      - 재부팅과 슬롯 속성 변경은 없다.
- [ ] ADT 로컬 패치, 페이로드 FAT, vendor_boot 패키징 (첫 설치 절차는 공개되어 있지 않아 직접 구성해야 함)
- [x] 루트 이미지와 Data 시드 빌드, `unixnu` 쓰기 (12-24)
- [x] 슬롯 서명·검증·쓰기 (12-24)
- [ ] 첫 부팅 (재시도 0x3F, UEFI 기본값 안드로이드)

- **12-24 3·4번째 부팅 (PackedRAMDisk 수정 뒤, `-v`, 3 GiB 창)**: 매번 COM7에 `xnu: handing off 0 staged kext(s) to loader`가 찍힌 뒤 포트가 닫힌다. 즉 DarwinBoot는 커널로 넘긴다. 커널 CDC(COM5)는 5분 동안 한 번도 나타나지 않았고, `-v`를 켜도 화면에 글자가 없다. ADT의 창을 5 GiB에서 3 GiB로 줄여도(`dram-size`/`darwinboot-memory-size` 두 값만 변경) 결과는 같다. 그래서 메모리 창 크기는 원인이 아니거나 유일한 원인이 아니다.
  - 설치된 커널은 실제 DarwinBoot 파서(5243c68) 검사를 통과했다(verify-prelink 51478985947).
  - carrier의 UniXNU 메뉴는 `android` 동작을 모른다("unknown action" → Unsupported). 안드로이드로는 강제 종료한 뒤 중국어 메뉴에서 돌아간다. 중국어 메뉴의 Android는 slot a를 active로 바꾼다(boot_a 0x77, boot_b 0x3a). boot_b retry는 7 그대로였다. 이건 중국어 메뉴가 슬롯 속성을 다시 쓴 결과였다. **정정(11:32): ABL은 retry를 줄인다.** 색 띠 펌웨어(중국어 메뉴 없음)로 멈춘 뒤 자동으로 slot a로 돌아왔고, 그때 boot_b는 0x82(retry 0, unbootable)였다. 즉 "retry를 다 쓰면 a로 돌아간다"는 안전망이 있다.
  - DarwinBoot 5243c68(upstream lock)과 carrier의 c6c5011 사이 커밋은 2개뿐이다(창 밖 payload 디스크, 핸드오프 표시 UI). 둘 다 PackedRAMDisk를 지원한다.
  - **포크 패치 0004는 색 띠를 끄는 패치다**(`mov x12, xzr`, `b 2f`). 색 띠가 필요하면 `uefi-lzma.yml`을 `bands=true`로 돌린다(`ci_firmware.py --bands`). 초록 = DarwinEnter 시작, 주황 = D-cache, 노랑 = I-cache, 청록 = MMU off, 흰색 = 커널로 분기 직전.
  - uefi-sheng FD(uefi-lzma 산출물)에는 중국어 메뉴도 Android 진입도 없다(`android` 문자열 0개). 이 FD를 slot b에 쓰고 멈춰도 retry를 다 쓰면 ABL이 slot a로 돌아간다(12-24 확인). carrier에 넣을 때는 `gzip(192 B arm64 Image 스텁 + FD) + 순정 DTB`를 그대로 따른다.

- **12-24 5번째 부팅 (색 띠 펌웨어 run 51485662504 + 3 GiB 페이로드)**: 화면 맨 위 띠가 **흰색**이다. DarwinEnter가 캐시·MMU·TLB 정리를 모두 마치고 커널로 분기하는 명령 직전까지 갔다. **멈춤은 커널 안이고, 커널 CDC와 `-v` 콘솔이 뜨기 전이다.** 다음 단계는 framework의 entry probe(`[payload] entry_probe_reset_*`, docs/guide/debugging.md "Color bars"): 파랑 = 커널 진입(MMU off), 자홍 = MMU 켜기 직전, 그 뒤 지정한 지점에서 PSCI 리셋한다. 커널을 다시 컴파일하지 않고 payload 단계에서 바이너리를 패치한다.

- **12-24 ADT 실물 대조**: live FDT(`/sys/firmware/fdt`, 비공개 폴더 `live-fdt-20261224.dtb`)와 비교했다. CPU(0, 0x300–0x700, cpu@100·200 fail), GIC(0x17100000/0x10000, 0x17180000/0x200000), `/memory`의 0x8C0000000 + 5 GiB, 창 안 고정 reserved-memory 없음, PSCI가 모두 맞다. 타이머는 DT가 19.2 MHz이고 우리는 24 MHz지만, upstream이 실기에서 `timebase-hz=24000000`을 쓴다. 남은 ADT 불확실성은 비공개 ADT에만 있을 노드(예: `serial=3`용 UART)뿐이다.
- **12-24 6번째 부팅: entry probe** (`tools/locked/diag/probe_fileset.py`, upstream `patch-xnu-entry-probe.py`의 fileset 이식판, keystone으로 어셈블, `seal-source-crypto-kernel.py`로 POST HMAC 다시 봉인). stage 1 = 파랑(커널 진입, MMU off), stage 2 = 자홍(MMU 켜기 직전), stage 3 = MMU를 켜고 6초 뒤 PSCI 리셋. 페이로드는 `fat_replace.py`로 kernel.macho만 바꿨다(다른 파일 동일).
  - 결과: **파랑·자홍이 뜨고 6초 뒤 재부팅.** 커널 진입, 페이지 테이블, MMU 켜기는 정상이다. 멈춤은 MMU를 켠 뒤 `_arm_init` 안이다.
- **12-24 7~9번째 부팅: `_arm_init` 이분 탐색** (stage 4 = `--reset-after SYMBOL`: `_arm_init` 안 N번째 `bl SYMBOL`을 cave로 돌려 호출 뒤 6초 대기 후 PSCI 리셋. 재부팅 = 그 호출을 통과). 스크립트: scratchpad `mkprobe.sh TAG SYMBOL` (패치→봉인→LZMA(안 들어가면 preset 5)→`fat_replace`→`prep_slot_b`), `write_arm_reboot.sh SLOTDIR` (안드로이드 대기→쓰기·검증→0x3F→재부팅).
  - `_serial_init` 뒤 리셋: **멈춤**. `_arm_vm_init` 뒤: **멈춤**. `_processor_bootstrap` 뒤: **멈춤**. 따라서 멈춤은 `_arm_init` 시작~`_processor_bootstrap` 사이다 (PE_init_platform, configure_*_apple_regs, ml_parse_cpu_topology, cpu_bootstrap, rtclock_early_init, kernel_startup_bootstrap, cpu_init 등).
  - 아직 stage 4 자체가 동작하는지 검증되지 않았다(세 번 모두 멈춤). 다음은 `_PE_init_platform` 첫 호출 뒤; 그것도 멈추면 `_arm_init`의 첫 호출로 메커니즘부터 확인한다.
  - `_PE_init_platform` 뒤: **리셋**(stage 4 동작 확인). `_ml_get_boot_cpu_number` 뒤: 리셋. `_rtclock_early_init` 뒤: 리셋. `_kernel_startup_bootstrap` 뒤: 리셋. 남은 것은 `timer_call_init`, `cpu_init`, `processor_bootstrap`.
  - **원인 후보(유력): ADT `/cpus`에 `cluster-type`이 없다.** `ml_parse_cpu_topology`는 없으면 0으로 두고, `processor_bootstrap` → `psets_create_for_cluster`는 1(E)/2(P)/3만 받아 그 밖은 `panic("Unexpected cluster type %d")`(콘솔 전이라 화면은 그냥 멈춤). patches/xnu/core/0023(AMP Edge)은 ADT에 cpu0='E', cpu1..5='P'가 있다고 전제한다. 생성기는 DTS의 `unixnu,cluster-type`이 있을 때만 넣는데, 재구성한 dts/tb710fu.dts에 빠져 있었다 → 추가함.
  - 12-24 10번째 부팅: 설치된 ADT에 cluster-type만 넣은 것(scratchpad `adt_cluster.py`, 17,104→17,344 B, verify_adt/check_adt_identity PASS), 원래 커널, 3 GiB, 색 띠 FD. 슬롯 b 재시도는 이제 `slot-b-retry.py --write 1`로 1회(boot_b 0x0F).
  - 10번째 부팅(cluster-type ADT, probe 없음): 흰 띠 뒤 멈춤, `-v` 없음. 11번째(같은 ADT + `_serial_init` 뒤 리셋): **리셋** → cluster-type 수정으로 `processor_bootstrap`을 넘었고 `arm_vm_init`, `serial_init`도 통과. 커널은 MAX_CPU_CLUSTERS 2(범위 검사 `cluster id < 2`)라 E/P 두 개는 안전.
  - 남은 구간(`_arm_init`+0xa98..): kernel_startup_initialize_upto, kprintf×4, serial_set_on_demand, switch_to_serial_console, **PE_create_console**(0xbc4), PE_init_printf, cpu_machine_idle_init, PE_init_platform #2(0xbe8), pe_arm_debug_init_early, ml_map_cpu_pio, cpu_timebase_init, kptimer_curcpu_up, PE_init_cpu, apt_msg_init(_cpu), fiq_context_init, early_random, machine_startup(0xc44). 다음 probe: BASE=payload-3g-cluster로 `mkprobe.sh c3-console _PE_create_console` (중간에 배터리 부족으로 중단, 12-24 12:2x).
  - 현재 slot b: c1-serial probe(재시도 1). 정상 부팅용 이미지는 `slot-b-3g-cluster`.
  - cluster-type ADT로 이어서: `_PE_create_console`, `_PE_init_platform` #2, `_PE_init_cpu`, `_early_random` 뒤 모두 리셋 → **`_arm_init` 전체 통과**. `_kernel_bootstrap`의 `_vm_mem_bootstrap` 뒤도 리셋. (교훈: 원인 하나를 고치면 범위를 다시 넓게 잡아 함수 끝부터 확인할 것. arm_init 안에서 3번 헛돌았다.) 글자(-v)는 한 번도 안 보임.
  - 다음: `tools/locked/diag/probe_bands.py` — 콘솔 프레임버퍼(`_vinfo`+0x10)에 지점 13곳(PE_create_console, vm_mem_bootstrap, console_init, machine_init, clock_init, task_init, thread_init, sfi_init, sched_startup, PE_init_iokit, ml_set_interrupts_enabled, machine_lockdown, bsd_init)을 지날 때마다 띠 하나(빨·초·파·노·청·자·흰·주·보·연두·분홍·회·민트, 화면 높이 절반부터 50줄씩)를 그린다. 한 번 부팅으로 진행 위치를 본다.
  - 띠 결과(2026-12-24): 회색(machine_lockdown)까지 → bsd_init 안 청록(vfsinit)까지 → `native_source_storage_start`에서 멈춤.
  - **원인 2: RootPolicies 누락.** 우리 CI payload에는 `Payloads/kernel.macho.vroot`(VROOTB01, 1712 B)와 ADT `/chosen/memory-map/RootPolicies`(16 B 0) 둘 다 없었다. 없으면 `native_source_root_policies_load` 실패 → panic(글자 안 보임). upstream은 `tools/package_source_storage.py`에서 넣는다. `tools/locked/diag/mkvroot.py`로 `scripts/policies/26C5035r`의 공개 헤더(OS, SystemOS, App)에서 재조립 — sha256 49da45a7…(upstream pin과 동일), 커널 `_verified_root_key`와 일치. `adt_rootpol.py`로 자리 추가, `fat_add.py`로 FAT에 파일 추가(WSL/mtools 없음). 둘은 반드시 함께(한쪽만 있으면 DarwinBoot가 Compromised Data).
  - 고친 뒤: SourceStorage 띠 14개(ufs-attach-done)까지 → `NativeUfs::start` → `startRoot()`에서 멈추거나 panic. 다음: `probe_bands.py --panic-text`(panic() 진입을 가로채 iso_font로 메시지를 화면 위쪽에 그림).
  - TODO: payload 파이프라인(ci_payload/board.toml)에 vroot + RootPolicies를 정식으로 넣기.
  - 우리 ADT는 노드 7개(chosen, cpus, psci, arm-io(intc만), defaults, options, product)이고 cpu 노드에는 reg/state/compatible/timebase-frequency만 있다. upstream 문서의 hardware-proven sidecar는 16,868 B, 우리는 17,104 B. upstream 증거(docs/evidence/kernel-adt-*.json)에 따르면 그들의 ADT 입력은 `.local/adt/adt-input4.dtb`(비공개)였다.

- 2026-12-24/25 (6 GiB 실사용 단계):
  - 트랙패드: 버튼을 누른 채 두 번째 손가락으로 끌면 포인터가 멈추던 문제(접점 2개면 무조건 스크롤) → a0c578d. 버튼이 눌려 있으면 가장 많이 움직인 접점으로 포인터 이동. prelink 51637631277(Intel) 성공, 같은 레시피(probe_fileset --no-reset → probe_klog --extra-args "wifi=5 bt=4 tb710fu-cdc=1", 심볼은 fileset com.apple.kernel LC_SYMTAB pickle)로 `slot-b-6g-tp` 생성, VERIFY PASS, 실기 미검증.
  - probe_bands --panic-text와 probe_klog는 같은 cave(ENTRY+0x200..0xB70)를 써서 함께 넣을 수 없다. 사진 앱 실행 중 패닉(글자 없이 즉시 재부팅, 로그 없음)은 원인 미확인.
  - 화면 키보드: `tools/macos/tb710fu-osk.js` + `tb710fu-osk.plist`(LaunchAgent local.tb710fu.osk). 분할·숫자 줄·유리 배경, 입력칸 포커스 시 표시, 포고 키보드 부착 시 숨김. 한/영은 별도 osascript 프로세스에서 TIS 전환(앱 안에서 호출하면 자기 입력 문맥만 바뀜).
  - macOS 27에서 "손쉬운 사용" 권한은 "기기 제어 및 데이터 접근"으로 이름이 바뀜. sshd-keygen-wrapper에 화면 녹화·기기 제어 권한을 주면 SSH로 화면 캡처와 탭 시험 가능.
  - (정정) 백그라운드 분석 서비스는 꺼지지 않았다. SIP가 launchctl bootout을 막고(rc 150), 재부팅 뒤 모두 다시 돈다. 전에 "19개 껐다"는 기록은 스크립트가 오류를 버리고 무조건 off를 찍은 것.
  - `slot-b-6g-tp` 실기 확인: 부팅, 버튼 누른 채 끌기 정상.
  - 화면 키보드 수정(7faa1c2): CGEvent 플래그만 세우면 ⌘가 세션에 남는다 → 수정 키를 실제 키로 누르고 뗀다. 누름/뗌을 동시에 보내면 스페이스·화살표가 다음 키까지 밀린다 → 터치에 맞춰 보낸다. JXA에서 NSInteger는 문자열로 온다(=== 비교 금지). 시험은 `--detached`로 띄우고 TextEdit 글자를 AX로 읽어 확인.
  - 원격 로그인이 재부팅마다 꺼지는 원인: BootWatchdogPolicy.c가 부팅 때마다 launchd의 disabled.plist를 비우고 새로 씀 → 저장된 항목을 병합하도록 수정. 2027-01-01부터는 원본의 같은 기능을 쓴다.
  - 코어별 속도(같은 작업): X4(cpu5) 26 ms, A720 35 ms. 바쁜 스레드 하나가 X4에 있는 시간은 약 14 %뿐. choose_processor가 직전 코어가 비어 있으면 선호 마스크를 보기 전에 그 코어를 돌려주기 때문 → 0023에서 나머지 P코어에 perfcontrol_cpu_migration_bitmask 설정, 실기 미검증.
  - 로그인 화면에 있는 동안 audiomxd가 audioaccessoryd(사용자 세션에서만 뜸)에 쉬지 않고 재접속해 코어 하나쯤을 쓴다(부팅당 수천~수만 회). 로그인하면 멈춘다. 미해결.
  - 화면은 실제로 144 Hz. 키 입력→글자 표시 중앙값 31 ms.

- 2026-12-25 (맥으로 옮기기 전 정리):
  - 이미지 도구를 저장소로 옮겼다(`tools/locked/build_image.sh`, `flash_slot_b.sh`, `read_klog.sh`, `setup_mac.sh`, `doctor.sh`, `diag/`). 기존 이미지 재현 확인.
  - macOS 밝기 슬라이더가 없는 원인: corebrightnessd가 `hv_vmm_present`를 보고 `Set VM Mode`로 들어가 VMBLControl을 쓴다. `vmm-hide`에 `corebrightnessd`를 넣고, 1023바이트에 맞추려고 `audio=4 wifi=5 bt=4`를 추가 인자로 옮겼다(payload-6g-bl). 하드웨어 밝기는 `sysctl kern.tb710fu_brightness=1..100`으로 된다.
  - 커널 prelink run 51652134535(2b3909e, Intel) → `slot-b-6g-x4` VERIFY PASS.
  - KSU 모듈 v2: 태블릿 안에서 GPT 재시도를 1로 바꾼다. CRC32는 gzip 꼬리에서 얻는다. 가짜 디스크 11가지 시험(`tests/test_ksu_gpt_retry.py`).
  - **slot-b-6g-x4 실기(14:56 재부팅)**: 부팅 성공, 6 GiB, Wi-Fi 정상. KSU 모듈 v2로 1회 설정한 뒤 부팅했고 PC 도구로 GPT 두 사본을 대조했다. 원격 로그인이 저절로 켜져 있었다(launchd에 켠 기록 없음). DisplayServices로 밝기 0.9/0.2를 주자 하드웨어 값이 78/1로 따라왔다. X4 표본은 조용할 때 약 14 → 28~34 %(코어 이동은 10초에 56 → 약 180회).
  - 원본과 비교: 소리는 HAL 플러그인이, 센서는 sensors.pack이 우리 addon에 빠져 있다. 원본 dev는 62커밋 앞서 있고 X4 문제를 0039 패치로 풀었다. 표는 HANDOFF.md.

- 2026-12-25 저녁 (slot-b-6g-hw, 실기 확인): 커널은 그대로, payload만 바꿨다.
  - addon에 6개 파일 추가(21 → 27): `audio/Tb710fuAudio.driver/…`, `EFI/UniXNU/firmware/Adsp/{aw88461_tb710fu.bin,sensors.pack}`, `EFI/UniXNU/firmware/Video/vpu33_4v.mbn`. 펌웨어는 `macos-userdata.yml`이 고정한 공개 묶음(md5 `c29a0af2…`)에서 꺼냈다. trust cache에 플러그인 cdhash 모듈 추가(7 → 8). addon 도구는 UniXNU `scripts/addon-add-dir.py`, `trust-append-module.py`.
  - `vmm-hide`에 `bluetoothd` 추가(명령줄 1020바이트), 추가 인자에 `tb710fu-als=1`.
  - 교훈: 원본에서 되는 기능이 안 되면 드라이버부터 의심하지 말고 addon 파일 목록과 부팅 인자를 원본과 비교한다. VM이 아니면 다르게 도는 데몬은 바이너리에서 `hv_vmm_present`를 찾는다.
  - PC에서 접속이 안 될 때 USB 콘솔(COM8)의 `power`, `ioreg <글자>` 명령으로 드라이버 상태를 볼 수 있다.

## 5a. 다른 잠긴 부트로더 포트에서 얻은 단서 (ZHUYAOXI/TB710FU-WOA-unlockfree, 2026-12-17)

- 우리와 같은 방식이다.
  - 9008로 쓴다.
  - vbmeta_a는 순정 23개 디스크립터를 그대로 두고, boot 체인 키만 testkey로 바꿔서 다시 서명한다.
  - boot는 testkey로 서명하고, rollback index는 1736035200(위치 3)을 쓴다.
  - 이 방식으로 Windows 부팅까지 성공했다.
- 그들도 "최소 vbmeta는 실패한다"고 적었다. 우리의 ABL loaded==requested 분석과 맞는다.
- 그들은 `abl_a`를 **CN 17.0.04.279 ABL**(testkey를 신뢰함)로 바꿔 쓴다. LTBox로 재설치한 뒤 ABL 버전을 확인할 것.
- 복구 요령(그들 README, 우리는 아직 검증 안 함): 시스템이 망가져서 9008에 못 들어갈 때, fastboot 화면에서 **볼륨+를 누른 채 `fastboot reboot`** 하면 9008로 들어간다고 한다.

- **12-24 userspace 진입 뒤 확정된 ADT/인자 사실** (비공개 `adt-tb19`, payload `payload-3g-tb19`)
  - `/chosen/kernel-ctrr-to-be-enabled` = u32 0 이 있어야 한다(없으면 dtrace assert).
  - `boot-manifest-hash`는 ADT에 넣으면 안 된다. 커널(`native_owner_publish_boot_manifest`)이 직접 계산해 넣는다. 미리 있으면 status 3이 되고 SystemOS mount가 EAUTH(0x50)로 실패한다.
  - **CPU 노드 `timebase-frequency`는 실제 카운터 값 19200000이어야 한다.** 커널은 `timebase-hz=24000000` 인자와 ADT 값이 다를 때만 5/4 스케일링을 켠다(`_pe_identify_machine`+0x1c0). 둘 다 24 MHz면 스케일링 없이 19.2 MHz 카운터를 24 MHz로 본다. 증상: 모든 시간이 1.25배 느림, GopDisplay `switch_hz ... measured=150`(120×24/19.2), `setDigitalOutMode`가 kIOReturnError → WindowServer가 `IOMFBDisplay::update_framebuffer_locked`에서 abort(SIGABRT).
  - 부팅 인자 상한은 1023바이트다(1028이면 메뉴에서 `unixnu: bad buffer size`).
  - Data 저장소는 seed마다 한 번 `data-reset=1`로 부팅해 초기화한다. 그다음 바로 인자를 뺀 이미지로 다시 쓴다.
  - 디버그: `log=1`이면 커널이 unixnu 파티션 끝 8192블록(첫 블록 26206203)에 로그 창을 연다. scratchpad `probe_console.py`가 WindowServer 종료 때 msgbuf를 거기 쓰고, `--write-capture`는 WindowServer stdout/stderr와 ReportCrash 출력(.ips JSON)을 커널 로그에 복사한다.

- **12-24 로그인 화면 도달 뒤** (timebase 수정 이미지)
  - 포고 키보드: 커널 로그에 `pogo: keyboard attached` → `uplink sync -> connected`. 드라이버는 기본으로 켜져 있다.
  - 계정: 설치한 seed는 `--data-user ""`(계정 없음)였다. 워크플로가 이제 `TB710FU_DATA_USER` secret을 읽는다. secret에 비밀번호만 있으면 `data_user_name` 입력과 합친다. 비밀번호는 공개 실행 입력과 저장소에 남기지 않는다.
  - 마우스 끊김: WindowServer 첫 swap이 `fmt=52476841`('RGhA', 64비트 half-float, 51.2 MB)다. QuartzCore는 vmm-present를 보면 RGhA를 고르고, half면 DPU 직접 스캔아웃을 쓰지 않는다. 시험: `vmm-hide`에 `WindowServer` 추가(커널 `sysctl_vmm_present`가 proc_best_name을 목록과 비교해 0을 돌려준다).
  - 부팅 인자 1023바이트는 boot_args `CommandLine[1024]` 고정 크기다. 우회: scratchpad `probe_klog.py --extra-args`가 `PE_parse_boot_argn`/`PE_parse_boot_arg_str`를 후킹해, 명령줄에 없는 인자를 커널 안 추가 문자열에서 찾는다(명령줄이 우선, `sysctl kern.bootargs`에는 안 보임). 실제 커널 파서 코드로 에뮬레이션 확인.
  - 로그 저장: `probe_klog.py`(화면 출력 없음)는 비정상 종료 때 최대 10초에 한 번, `reboot`/`reboot_kernel` 때는 항상 msgbuf를 UFS 로그 창에 쓴다. 실기에서 재시동 직전 로그 저장을 확인했다.

- **12-24 bmk 계정 로그인 뒤**
  - **마우스 끊김 해결: `vmm-hide=…,WindowServer`.** 실기에서 마우스가 매끄러워졌다(시스템 전체 반응은 아직 살짝 느림). 인자 1013바이트, `tb710fu-cdc=1`은 추가 인자 문자열로 옮겼다.
  - 계정 seed(run 51578837494, Intel 러너)는 `data-reset=1` 첫 부팅으로 설치했고 로그인됐다.
  - **약 8분 뒤 launchd가 "Rebooting to device recovery environment"로 재시동한다.** 직전에 SystemOS cryptex(파티션 오프셋 14494466048의 두 번째 APFS 컨테이너, disk3)의 `/System/Library/dyld/dyld_shared_cache_arm64e.01`(inode 11395, 압축 스트림 11396, 오프셋 557056)이 APFS seal 해시 불일치로 155번 읽기 실패했다. 기기 블록(파티션 4K 블록 3714250부터 16 KiB)은 원본 이미지와 바이트 단위로 같다(sha256 `922e121a…`). 이미지 생성 문제인지 UFS 읽기 경로 문제인지는 아직 모른다. macOS 안에서 같은 블록을 raw로 읽어 비교해야 한다.
  - Windows에서 원본 이미지 분석: `userdata-root.img.enc`를 AES-CTR로 바로 풀어 읽는다(scratchpad `find_inode.py`·`name.py`, pyfsapfs는 봉인된 cryptex를 못 연다).
  - dyld cache 해시 오류는 간헐적이다. 다음 세션에서 같은 파일 130 MB를 통째로 읽었을 때 EIO가 없었다. 메모리가 부족할 때(3 GB 창, wired 1.6 GB, pagein 누적 약 495 GB) 재읽기가 몰리면서 생기는 것으로 보고 지켜본다.
- **12-25 GPU·메모리 수정 (slot-b-5g-gpu, 실기 확인)**
  - **GPU 원인: addon과 커널의 판이 달랐다.** payload가 옛 검증 addon `assets/verified/v55-nativemetal-touch-wifi-bt.gpuaddon`(NativeMetal 60f4f9f, 커널 v61용)을 그대로 쓰고 있었다. 우리 커널(UniXNU 0c1bac3)은 NativeMetal 24d1597 + 패치 0001–0053과 짝이다. 증상: compute 디스패치가 userspace 에미터에서 모두 실패(`nmv2-err … nm_pm4_a740_emit_batch_inprocess status=-1`). 그래서 CoreImage(설정 아이콘), WindowServer 블러·그림자가 깨졌고 창 끌기가 느렸다. `[gpu submit rejected] stage=15 bytes=f20`은 새 0xf20 구조체를 먼저 시도했다가 0xc20으로 내려가는 정상 동작이다.
  - **CI 버그: `git apply`가 저장소 안(.work)에서 `diff --git` 패치를 조용히 건너뛰었다**(0044, 0053 → 0046에서 `_everPurgeable` 미선언). `GIT_CEILING_DIRECTORIES` + `--no-index` + "Skipped patch" 검사로 고쳤다(build-tb710fu-native-metal-v2.py).
  - 새 addon: run 51615775571(Intel) 번들(CDHash `320a04d9…`)만 v55 addon에 교체(펌웨어·순서는 그대로, scratchpad `addonmerge.py`) → 21개 파일, 30,085,784 B. trust cache는 `trust-append-module.py`로 새 CDHash 모듈을 덧붙였다(6 → 7 모듈). 커널은 덧붙인 모듈을 받아들였다.
  - **RAM 5 GiB**: ADT `dram-size`·`darwinboot-memory-size` 0xc0000000 → 0x140000000(비공개 `adt-tb19-5g`). UEFI RAM_High 행은 이미 5 GiB라 ADT만 바꾸면 된다. 실기 `hw.memsize` 5368692736.
  - 결과: 창 끌기 랙이 없어졌다. CoreImage GPU 블러(디스패치 8건) rc=0, 픽셀 정확. **주의: JXA로 Metal compute를 직접 부르면 MTLSize 구조체가 제대로 안 넘어가 가짜 실패가 난다.** 시험은 CoreImage로 한다.
  - CPU CoreImage 우회책(`CI_ENABLE_METAL_GPU=0` LaunchAgent)은 해제했다(`~/Library/LaunchAgents.disabled/`로 옮김). 절전 방지는 `local.tb710fu.caffeinate`(caffeinate -dimsu)로 걸었다.
  - 남은 GPU 로그: `MTLBinaryArchive is unsupported`(셰이더 캐시 미지원, 앱이 바로 컴파일로 내려감, 정상), `newBufferNoCopy -> nil (ptr=0)`(앱이 null 포인터를 넘김).
  - 진단 패치 0054: pm4-a740의 모든 `NM_EMIT_ERR_*` 반환에 실패 지점을 기록하고 `nmv2-err`에 `site=파일:줄`을 붙인다. 동작 변화 없음.
  - SSH 접속 방법은 HANDOFF.md에 있다. macOS에서는 zsh 내장 `log` 대신 `/usr/bin/log`를 쓴다.
- **12-25 RAM 6 GiB 창 (slot-b-6g-gpu-auto, 실기 성공 `hw.memsize` 6041 MiB)**
  - 커널은 그대로다. DarwinBoot가 창 안에서 UEFI Conv가 아닌 구간을 `darwinboot-memory-excluded`(64칸)로 넘기고 XNU가 건너뛴다(docs/MEMORY_MAP_8GB.md 6–7절).
  - slot b 펌웨어(carrier FD)에는 이미 `RAM_Mid0` 0x880000000+0x2FB00000, `RAM_Mid1` 0x8B0000000+0x9F00000이 Conv로 있다(boot_b.img gzip FD에서 확인).
  - ADT만 바꿨다: `dram-base` 0x8C0000000 → 0x880000000, `dram-size`·`darwinboot-memory-size` 0x140000000 → 0x180000000(비공개 `adt-tb19-6g`). 창은 0x880004000부터, 구멍 5 MiB + 97 MiB + 꼬리 16 KiB 제외, 예측 6042 MiB.
  - 메모리 맵 검사기(scripts/check-tb710fu-memory-map.py)는 live.dts 텍스트를 요구해서, live FDT dtb + MemoryMapLib.c로 같은 대조를 직접 했다(창 안 Conv ⊂ System RAM, reserved-memory 겹침 없음).
  - 메뉴 기본값: unixnu.toml `default = "xnu"`, `timeout = 5`.
  - 안드로이드 KSU 모듈 `tb710fu_switch_to_macos`(Reboot to macOS): HAL setActiveBootSlot(1) 뒤 재부팅. 재시도는 HAL 기본 7회(v1). v2(`tools/locked/ksu-switch-to-macos/`)는 GPT 재시도를 1로 고친 뒤 재부팅한다.
  - **6.3 GiB 시도 실패 (12-25)**: sheng 방식(`dram-base`·`dram-size` = 0x80000000, 창 6 GiB 유지, 커널의 창 밖 메모리 채택, kept에 DBI_Dump 0xA6100000+15 MiB·오디오 0xD0000000+64 KiB)으로 쓴 `slot-b-6g-low-gpu-auto`는 마젠타 띠 뒤 멈췄다. UFS 로그가 시작되기 전이라 로그 없음. 유력: 하위 뱅크 "free" 페이지 probe가 보안 영역을 건드려 비동기로 멈춤(probe가 동기 abort를 못 받음). 또 `is_dram_addr`가 gDramBase/gDramSize만 보므로 이 설정에서는 창(6 GiB)이 DRAM이 아니게 되어 WCOMB/IO 매핑 속성이 바뀐다(verify_adt도 dram-size 2 GiB를 거부). 6 GiB(`slot-b-6g-gpu-auto`)로 되돌렸다. 더 하려면 커널에 하위 뱅크 run별 진단이 필요하고 얻는 건 약 0.4 GiB.

- **12-27 충전 제한과 USB-C 화면 출력 (`locked-bl-pl367`, 실기 미확인)**
  - 충전 제한: BATTMGR 0x31 속성 10. 호스트 시험이 결함을 하나 찾았다: 펌웨어가 해제를 거부하면 읽기 주기가 끝날 때마다 바로 다시 보내서 끝나지 않았다. 거부되면 다음 정기 주기에 다시 보내도록 고쳤다.
  - 화면 출력: 외부 화면은 패널과 같은 `IOMobileFramebufferLegacy` 하위 클래스이고 vtable은 따로 만든다. 빌드 스크립트가 두 클래스의 슬롯을 같은 방법으로 검사한다. 인터럽트 대신 INTF_0의 줄 번호를 읽어 vsync 시각을 맞춘다.
  - 시작 순서: 패널 화면이 등록된 뒤 DP 작업 스레드가 외부 화면을 "연결 안 됨" 상태로 등록하고, 링크가 되면 연결을 알린다.

- **12-28 pl367 이미지가 부팅될 수 없었던 이유와 수정 (`locked-bl-pl367`, 실기 미확인)**
  - 커널 파일의 `_arm_hardware_page_size`가 0x4000이다(설치된 커널 2b3909e는 0x1000). 커널 시작 주소는 `0xfffffff007004000`(32 MiB 나머지 0x1004000), 옛 DarwinBoot가 고르는 물리 주소는 0x880004000(나머지 0x4000)이라 어긋난다. DarwinBoot 65b337aa는 0x881004000을 고른다.
  - 새 로더의 창: 메모리 맵에서 크기를 다시 재지만(`window-auto`) 결과는 지금과 같은 6 GiB다. 창 아래 16 MiB(0x880000000–0x881004000)는 32 MiB 단위보다 작아 커널이 버린다. RAM이 16 MiB 줄어든다.
  - 하위 메모리(0x80000000대, 12-25에 6.3 GiB 시도가 멈춘 원인)는 계속 쓰지 않는다. `arm_vm_outside_init`이 `gDramBase`(ADT `dram-base` 0x880000000)보다 낮은 구간을 건너뛴다. `dram-base`를 0x80000000으로 바꾸면 커널 0044가 이 메모리를 실제로 쓰기 시작한다.
  - 원본에서 더 가져온 것: UFS 0020·0021(16 KiB 페이지에서 DMA 주소 검사, 읽기 오류 때 남은 요청 정리), 화면 복사 전 검은 화면 깜빡임(3d6caa4), 페이지 크기·정렬 검사(bf0f755).
  - ADT `no-effaceable-storage`가 바이트 순서가 뒤집혀(0x01000000) 들어가 있던 것을 1로 고쳤다.
  - 새 DarwinBoot는 색 띠 대신 화면 오른쪽 아래에 24×24 초록 사각형을 그린다(커널로 넘어가기 직전).
  - 호스트 단위 시험이 이 브랜치에서 처음 돌아 3건 실패했다. 커널 코드 문제는 없었고 시험 쪽을 고쳤다.
  - 커널 run 52190609844로 `slot-b-6g-pl367b`, `-dp`를 만들었다(오프라인 검사만 통과).
  - 최적화 조사: 컴파일된 커널에 SSBS 명령 0개, 범위 TLBI 0개. 라즈베리파이용 `BCM2837.h`를 쓰기 때문이다. 순위와 근거는 HANDOFF의 성능 후보.

- **12-28 최적화와 7.1 GiB를 한 이미지로 (`locked-bl-pl367`, 외부 화면을 끈 이미지로 실기 부팅)**
  - 내용과 끄는 방법은 HANDOFF의 표. 커널·GPU addon·동영상 드라이버는 같은 ArmSmmu4K 판(`.work/ArmSmmu4K`)으로 빌드해야 한다. 구조체 크기가 바뀌었다.
  - 호스트 시험이 잡은 것: NativeMetal에서 없어진 함수 이름, SMMU 통계 카운터가 `if` 밖에서 실행되던 것. `host-tests.yml`에 `native-metal`, `gpu-smmu` 작업을 더했다.
  - 12-25의 6.3 GiB 실패 때는 `dram-size`가 2 GiB라 창 전체가 DRAM이 아닌 것으로 취급됐다. 이번 ADT는 두 뱅크를 모두 덮는다.
  - `outside-bs=0`은 DarwinBoot가 명령줄에서 읽는다. 커널 안 추가 인자(`EXTRA_ARGS`)로는 전달되지 않는다.
  - 빌드: 커널 52200490070, addon 52196302311, 서비스 52194883373. 첫 커널 빌드(52196892719)는 새 변수 이름이 금지 접두사 `tb710fu_gpu_`에 걸려 실패했다. 로그 앞쪽의 `symbol(s) not found`는 준비 단계에서 늘 나오는 것이라 원인이 아니다.
  - 실기(10:31): `slot-b-7g-opt`는 끝까지 부팅했지만 화면이 멈췄다. USB 로그에 내장 화면(type 0) 설정 요청이 없고 외부 화면(type 1)에서 `verify_swap failed for swap id: 1`. `tb710fu-dp=0`만 바꾼 이미지(10:39)는 화면이 나왔다. 등록 시점을 고쳤다.
  - 7.1 GiB ADT와 `outside-bs=0`으로 두 번 부팅했다. 12-25의 멈춤은 다시 나타나지 않았다.
  - `hw.memsize` 7,498,612,736(7151 MiB). GPU 스위치 3개와 WriteBooster는 로그에서 켜진 것을 확인했다. SSBS·범위 TLBI·`vm-swapin-io`는 로그가 없어 미확인, 속도는 미측정.
  - 최종 이미지 `slot-b-7g-opt2`용 커널: run 52204206828(Intel, 30분), 커밋 `4fbd14c`. arm64 run 52204203168은 러너를 배정받지 못해 취소됐다. 11:14에 이미지를 만들었고 오프라인 검사를 통과했다. 11:33에 쓰고 부팅했다: 내장 화면(type 0)이 첫 그림을 받았고, 외부 화면은 모니터가 없어 등록되지 않았다(고친 대로). 모니터 시험은 남았다.
  - 11:44 패닉(날씨 앱에서 검색, `klog-16`의 마지막 시각 613초, 패닉 문구 없음). 확인한 것: UEFI가 커널에 주는 메모리는 모두 안드로이드도 일반 RAM으로 쓰는 영역이고(`/proc/iomem`과 대조, 6 GiB 이미지에도 있던 맨 끝 4 KiB만 예외), 소리용 `0xd0000000`은 ADT에서 빠져 있다. 범위 TLBI 명령 6종의 인코딩도 맞다. 옛 커널의 `klog-11`도 날씨 앱 실행 3초 뒤에 끊겨 있다.

- **12-29 유휴 전력 (`slot-b-auth-scroll-gesture`, 배터리, SSH로 측정)**
  - 전류는 `Tb710fuBattery`의 `InstantAmperage`(부호 있는 64비트), 60초마다 갱신. 화면 밝기 100 %: 9.65~9.86 W(5회). 28 %: 4.9 W. 10 %: 3.8, 4.8 W. 화면 꺼짐(시스템은 깨어 있음): 2.92~3.01 W(서로 다른 갱신 2회 이상). CPU는 약 96 % 쉬는 상태. 안드로이드는 같은 조건으로 재지 않았다.
  - 화면이 안 꺼지고 잠들지 않던 이유: 12-24에 시험용으로 넣은 `local.tb710fu.caffeinate`(`-dimsu`). `~/Library/LaunchAgents.disabled/`로 옮겼다. 이제 배터리에서 2분 뒤 화면이 꺼지고 잠든다(SSH도 끊긴다).
  - 화면을 꺼도 남는 약 3 W의 후보(코드로만 확인, 몫은 미측정): `Tb710fuCamera.cpp`가 부팅 18초 뒤 `mx`·`mxc`·`mmcx`를 NOMINAL로, MM0·MM1 대역폭을 요청하고 카메라 GDSC·클럭을 켠 뒤 끄지 않는다. Iris도 `mxc`·`mmcx`·MM1을 내리지 않는다. GPU는 231 MHz 아래로 꺼지지 않는다. Wi-Fi 절전을 켜는 코드가 없다. **`mmcx`는 화면도 쓰므로 0으로 내리면 안 된다**(같은 RSC 요청이라 UEFI가 둔 값을 덮어쓴다).
  - **커널 헛돌이(root로 확인).** 화면이 꺼져도 kernel_task가 초당 1,064~1,280번 깨어나고 2 ms 미만 타이머가 790~1,036개다(`powermetrics -s tasks`, 3회). `spindump -notarget 4 2`의 스레드를 kernel.syms로 풀면 가상 UVC 완료 스레드(`IOSleep(1)`), 포고 키보드(`IOSleep(2)`), 케이블 없는 CDC(2 ms)가 크다. `ef8a94d`에서 고침: UVC는 요청이 올 때만 깨고, 포고는 1초 조용하면 8 ms(화면 꺼짐 20 ms), 연결 안 된 CDC는 20 ms. 커널 run 52523963719(Intel, 성공). 쉬다가 들어온 첫 키·첫 터치가 빠지지 않는지 봐야 한다(포고 UART FIFO 깊이를 확인하지 않았다).
  - **`slot-b-idle` 실기(2026-12-29 22:28~22:33 KST, 화면 꺼짐, 배터리, 로그인 상태): 깨어남 407~623회/초(약 절반), 2 ms 미만 타이머 200~274개/초, 2.71~2.77 W(4회).** 이전 2.80~2.89 W보다 약 0.1 W(4 %) 줄었다. UVC 스레드는 목록에서 사라졌다. 즉 헛돌이는 남은 전력의 주된 원인이 아니고, 켜진 하드웨어(카메라 전원·클럭, 전원 레일, GPU, Wi-Fi) 쪽을 봐야 한다. 다음 비교는 같은 커널에 `tb710fu-cam=0`만 더한 `slot-b-idle-nocam`.
  - **카메라는 원인이 아니다.** `slot-b-idle-nocam`(카메라 stage=0, gdsc=0 확인): 2.70~2.86 W(4회). 카메라가 켜진 `slot-b-idle`의 2.71~2.77 W와 차이가 없다.
  - **WFE 대기도 주된 원인이 아니다.** `machdep.idle_timer_wfe=0`, `idle_io_wfe_unmasked=0`: 2.73, 2.68, 2.65 W. 원래 값 2.71~2.73 W. 오차 수준이라 원래대로 뒀다.
  - **남은 유력 후보(코드 확인, 몫 미측정): 화면을 꺼도 DPU·DSI·패널이 돈다.** 화면 꺼짐은 `tb710fu_backlight_power(false)`로 백라이트만 끈다. 시스템 잠자기도 `tb710fu_gop_sleep_suspend()`가 DCS 0x28만 보내고 0x10(sleep in)이나 INTF 타이밍 정지는 없다. 3200x2136 120 Hz 스캔아웃과 DDR 읽기가 계속된다. upstream/dev도 같다. 주의: 터치(NT36532 TDDI)가 패널과 한 칩이라 재우면 깨운 뒤 터치 복구가 필요할 수 있다.
  - 실패한 비교: `kern.tb710fu_pogo=0`으로 재는 동안 화면이 켜져 4.8 W가 나왔다. 무효. 같은 때 화면 꺼짐 기준값은 2.80~2.89 W(4회).
  - SIP 때문에 dtrace는 커널 함수를 못 본다. 스레드별 원인은 `spindump`로 찾는다.
  - 트랙패드 스크롤: 커널의 느린 구간은 OPDTouchControl 앱이 값을 보낼 때만 적용되는데 태블릿에 그 앱이 없어 기본값(28단위)이었다. `tools/macos/tb710fu-scroll-speed.js 24`가 55단위(약 절반 속도)로 바꾼다. 로그인 때 `local.tb710fu.scroll-speed`가 실행한다. `hidutil`의 `HIDScrollResolution`은 효과가 없다.
- **12-28 Apple 계정 로그인과 트랙패드 스크롤 수정 (`slot-b-auth-scroll`, 실기 미검증)**
  - Apple 계정: macOS 로그에서 시스템 설정/App Store 로그인이 `AppleIDAuthSupport Code=2` + `AKAuthenticationServerError -20970`으로 실패하는 것을 확인했다. `adid` Anisette는 성공하고 BAA만 실패(비차단)다. Apple이 2026-12-25부터 GrandSlam SRP init 요청에 앱 이름(`X-Apple-Client-App-Name` / `capp`)을 요구하는데 macOS 27.3 `akd`가 보내지 않는다. `patches/xnu/platform/0055-tb710fu-akd-auth-compat-inject.patch`(exec env 주입 + AMFI 90 정책 비트, 부팅 인자 `akd-auth-compat=0`으로 끄기)와 `package/Tb710fuAuthCompat.m`(`NSMutableURLRequest`/`NSURLSession` 헤더 추가, `Xcode`/`com.apple.dt.Xcode`/`com.apple.gs.xcode.auth`)을 추가. `akd`에만 `/private/var/ngpu/auth/libTb710fuAuthCompat.dylib`을 주입한다.
  - 트랙패드: OPDTouchControl의 느린 구간(10..32 px/tick)을 커널 `decodeTouchControlReport`에서 22는 그대로 두고 23..31은 33..117, 32 이상은 128로 확장한다. 포고 트랙패드는 128 px → 163 커버 단위/tick(기존 최저 41의 약 4배 느림). 기존 앱을 다시 빌드하지 않아도 새 커널에서 적용된다. `pogo_pack_options` 상한을 128로 클램프.
  - 커널 prelink run 52218990488(Intel, 성공). `auth-compat` dylib sha256 `26560563…`, cdhash `ed253632…`. `slot-b-auth-scroll`: `VERIFY PASS`(o 5/5). 기본 payload `payload-7g-opt2`에 새 gpuaddon(28파일, `auth/libTb710fuAuthCompat.dylib` 포함)과 trustcache(9→10 모듈)를 `fat_replace.py`로 교체해 만들었다. **태블릿에는 아직 쓰지 않았다**(사용자 요청: 안드로이드 태블릿 건드리지 말 것).
  - 3손가락 제스처(2026-12-28 13:45): 3손가락 스와이프 초반에 손가락이 늦게 잡히거나 한 프레임 빠지면 2손가락 핀치(확대/축소)로 오인하거나 스와이프가 중단됐다. 포고(`Tb710fuPogoGestures.h`)는 핀치 판정 전 2손가락 안정 프레임 2회를 기다리고(`stable>=3`), 3/4손가락 중 한 손가락이 1~2프레임 빠지면 `dropFrames`로 버티고, 3손가락 스와이프 기준을 터치 컨트롤 150→112(3/4)로 낮췄다(`pogo_options`). 화면 가상 트랙패드(`Opd2515TouchGesture.h`)도 `twoStableFrames>=3` 전에는 핀치를 시작하지 않는다. 2손가락 스크롤/포고 스크롤 바로 시작 동작은 유지. 호스트 테스트 `test_pogo_three_finger_stability` 추가, `run-host-tests` 전체 성공(52226375306). 커널 run 52226379312(Intel, 성공, sha `bf49d55e…`). 최종 이미지 `slot-b-auth-scroll-gesture`: `VERIFY PASS`. **2026-12-29 19:58 슬롯 b에 플래시 완료**(8개 파티션 readback 일치, `boot_b` retry=1·슬롯 b 활성, GPT 양쪽 백업 `firmware-dump/gpt-sde-20261229-195844`). 재부팅 후 macOS 부팅 확인: USB 커널 로그에 Wi-Fi 연결(`sta=6`)·DHCP·서비스 기동, 패닉 없음. 단, PC가 다른 대역(`192.168.45.x`)이라 SSH(`192.168.1.59`) 불가 — `akd` 주입과 로그인/스크롤/3손가락 실동작은 사용자 확인 대기.

- **12-30 Apple 계정 `ICLOUD_UNSUPPORTED_DEVICE` 원인 조사와 플랫폼 신원 수정(소스만, 빌드 안 함)**
  - 실제로 Apple 계정/App Store/iCloud 로그인이 되는 포트들을 읽었다: `yzddmr6/onepluspad-2pro-macos`(README/FAQ: Apple Account·App Store·iCloud 동작, `EFI/DARWIN/IDENTITY.BIN` 64바이트 DRID v2를 UEFI `DarwinLoader.c`가 ADT/NVRAM에 적용), `chenyuhao0628/legion-y700-gen4-macos`(`scripts/elden_identity.py`, `config/roadmap.toml`), `mccding/Snapdragon8Elite-Hackintosh`(piano M3 플랫폼 신원 설계 문서), `UniXNU/AppleAuthStore`(iOS용이라 macOS에는 해당 없음).
  - 공통점: (1) 루트 `/serial-number` 10자 대문자 영숫자 + NUL, `/mlb-serial-number` 17자 대문자 영숫자 + NUL; (2) `/chosen/unique-chip-id` + `mac-address-wifi0`; (3) `/chosen/nvram-proxy-data`가 64 KiB Apple Silicon V3 `NVV3` 은행이고 `nvram-bank-size=65536`, `nvram-bank-count=1`, `nvram-current-bank=0`, `nvram-raw=<u32 0>`, EFI GUID `4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14`의 `MLB`(17B)와 `ROM`(6B MAC) 변수 포함(CHRP 8 KiB 프록시는 EFI GUID를 잃는다); (4) `/product/udid-version=2`(우리 ADT에는 이미 있었음); (5) Wi-Fi/en0/스테이션 주소와 NVRAM ROM을 같은 `/chosen/mac-address-wifi0`로 맞춤. 값은 기기마다 무작위/ECID 기반이고 한 번 정하면 재빌드해도 바뀌면 안 된다.
  - 우리 포트는 루트 serial/MLB·`mac-address-wifi0`가 없고 8 KiB CHRP NVRAM만 있어 Apple 쪽 기기 신원이 불완전했다. `4b87ab3`의 0056은 고정 serial/MLB를 커널에서 넣는 미검증 가설이었고 NVV3·ROM·MAC이 빠져 있었다.
  - 수정: `tools/tb710fu_platform_identity.py` 추가—`/chosen/unique-chip-id`에서 SHA-256 도메인 분리로 10자 serial·17자 MLB, 기존 `deriveBoardMac`/`deriveMacFile`과 같은 FNV-1a로 LAA MAC을 결정적으로 파생하고, 64 KiB NVV3 은행과 위 ADT 속성을 기록·검증. `tools/ci_payload.py`가 payload FAT를 쓰기 전에 ADT에 적용하고 `tools/check_adt_identity.py --require-identity`로 워크플로에서 검증. 실제 기기 값은 git에 들어가지 않음.
  - `patches/xnu/platform/0056-tb710fu-platform-serial-identity.patch` 삭제(series에서 제거). `drivers/Ath12kWifi/tools/prepare.sh`는 WCN7850 펌웨어 주소 대신 항상 board MAC을 쓰게 하고, `package/Tb710fuWifi/Tb710fuWifiDriver.cpp::deriveMacFile`은 `/chosen/mac-address-wifi0`를 우선 읽는다.
  - 사용자 공간 `kern.hv_vmm_present`: 작업 포트들은 ADT `vmm-present=0`이라 모든 프로세스가 0을 보지만, 우리는 SM8650 AMFI 때문에 ADT를 1로 둬야 한다. `0017` 필터에 `*` 와일드카드를 추가하고 `board.toml`을 `vmm-hide=*`로 바꿔 커널(AMFI/Sandbox)만 `PE_vmm_present=1`을 보고 모든 사용자 프로세스는 0을 보게 했다(작업 포트와 같은 사용자 공간 동작). 이 변경으로 부팅 인자 길이도 줄었다.
  - 호스트 테스트 `tests/test_tb710fu_platform_identity.py` 7개, `tools/test_tb710fu_bootargs.py` 7개 통과, `0017` 패치는 XNU `ac9718f`에 `git apply --check` 통과. 빌드/실기에서 여전히 `ICLOUD_UNSUPPORTED_DEVICE`면 BAA/SEP(-26275)와 커널 쪽 가상화 소비자를 확인해야 한다.

- **12-30 외부 모니터 검은 시작의 원인**
  - 판별: DP 자체 무늬는 CRC가 정상인데 DPU에서 온 그림은 흰색까지 0이었다. 믹서 바탕색을 칠하자 그 색이 나왔으므로 링크·INTF·믹서는 정상이고 파이프만 멈춘 것이다. VBIF의 오류 레지스터(0x190, 0x194)는 정상일 때 0이다. 검정일 때 값은 읽지 못했다.
  - 틀린 가설: 클록 게이팅, 60 Hz 단일 믹서 경로, 커서용 파이프 DMA4/5. DMA0/1로 바꾼 이미지(`slot-b-dma0`)도 재연결 12번 중 5번 검었다.
  - 고침: 파이프를 INTF_0가 두 프레임 돈 뒤에 올린다. 횟수는 HANDOFF.md "할 일" 1번.
  - RAM 로그(ramoops)는 이 기기에서 쓸 수 없다. 정상 재시동과 갑작스러운 리셋 뒤 모두 `/sys/fs/pstore`가 비어 있었다. `a7676af`에 넣었던 콘솔 복사는 다시 뺐다. 패닉 문구를 남기려면 저장 장치에 써야 한다.

- **12-31 깊은 절전**
  - 리눅스와의 차이: 리눅스는 마지막 CPU가 꺼질 때 PSCI `0x4100c344`(이 태블릿 FDT의 `/idle-states/cluster-e3`)로 들어가고 apps RSC의 SLEEP/WAKE TCS로 버스와 레일을 내린다. 우리는 코어 0이 WFI만 했다. 같은 칩 포트 `breezeczz/UniXNU-caihong`(`PadSleep.cpp`, `PadRpmhVote.cpp`)의 배치를 따랐다.
  - 실기(15초, 타이머로 깸): `0x4100c344`만 → 정상(`apss count=1 ms=14999`). + mxc·MC0·SH0 → 정상. + cx → 정상. + mx → 정상. + 화면 읽기 정지 → 정상(35초도 정상).
  - 리셋된 조합: `0x40000004`; `0x4100c344` + BCM 전부(mxc는 남김); 위의 정상 조합 + MM0·MM1. `UniXNU/UniXNU-sheng#389`도 DDR BCM은 mxc와 함께 내리고 MM0은 MDSS GDSC가 꺼졌을 때만 내린다.
  - 리셋 시각은 안드로이드의 `ipc_logging/pmic_pon`과 `qcom_stats`의 카운터로 맞춰 봤다. PMIC 기록은 모두 PS_HOLD/HARD_RESET이라 원인은 말해 주지 않는다.
  - 자원 이름은 안드로이드 `/sys/kernel/debug/cmd-db`에서 읽는다.
  - deep3 단계 시험(실기): 패널 28/10/11/29 모두 rc 1. 절전 + parts 1 → 17 → 25 정상(`clock_errors=0`, aoss 0/0). + MM0·MM1·mmcx → 리셋, 안드로이드로 복귀. 이 표는 버린다.
  - deep4·deep5(실기): GPU 끄기. deep4는 GX 꺼짐, RSC 실패(`rsc=0/01000006`), 다시 켜기 실패로 WindowServer가 멈춰 재부팅. RSC 표를 리눅스 값으로 고친 deep5는 parts 32, 41에서 첫 시도에 켜짐. 부팅 직후 화면의 자홍 줄은 부팅 표시이고 로그인 화면에서 사라진다(사용자 확인).
  - 원본 병합 merge1(실기, 2027-01-01): 충전 중 타이머 절전 3회 정상. `inl`만 늘고 `pd=0`(CPU 문맥을 잃지 않는 PSCI 반환), `apss` 21.7 s, `cxsd`·`ddr`·`aosd`는 0. USB·PCIe0·UFS·GPU CX GDSC가 켜져 있었다.
  - 배터리 정보 멈춤(merge1·merge2): 절전 뒤 `ipcc_irq`가 더 늘지 않고 전압·전류 0. merge1에서는 오디오 그래프를 닫자 ADSP가 202번 자고 깬 뒤 멈췄다. merge2(그래프 열림, ADSP 수면 0회)도 첫 절전 뒤 멈췄다. merge3은 parts 40 1회, 41 27회에서 안 났다: AOSS 풀기, 켜진 직후, 잠든 시간(53초까지) 모두 단독 원인이 아니다. 원인 모름.
  - merge3 배터리로 2.76시간 한 번에 자고 전원 버튼으로 깸(2027-01-01, `kern.tb710fu_sleep_drain`): 48 → 45 %, 시간당 약 1.1 %(잔량이 1 % 단위라 0.7~1.4 %), 약 0.37 W. deep5는 3.16 %/h였다. 깬 뒤 배터리 정보·Wi-Fi·GPU 정상. cxsd·ddr·aosd는 여전히 0. 덮개와 모니터도 정상(사용자 확인).
  - 트랙패드: 원본의 네이티브 멀티터치로 바꾸면서 a0c578d(누른 채 두 번째 손가락으로 끌기)가 빠졌다 → `51a2ee3`. 한 손가락으로 누른 뒤 닿은 손가락만 macOS에 보여 준다. 누르기 전에 이미 두 손가락이면 그대로(오른쪽 클릭). merge4에 들어감. 실기: 처음엔 안 되다가 몇 분 뒤 됨(기록 1회 정상). 다시 안 되면 MultitouchSupport 접점 콜백으로 그 순간의 접점·버튼부터 기록한다.
  - 로그인할 때마다 "키보드 설정 지원" 창이 떠서 뒤의 창을 덮음: 원본의 가상 키보드(`0x17EF:8`)가 `/Library/Preferences/com.apple.keyboardtype`에 없어서다. 태블릿에서 `sudo defaults write /Library/Preferences/com.apple.keyboardtype keyboardtype -dict-add "8-6127-0" -int 40`으로 등록함(설치본마다 한 번 필요). 창을 닫은 뒤 뒤쪽 창 클릭과 끌기 정상(사용자 확인). 재로그인 뒤 안 뜨는지는 미확인.

## 6. 아직 모르는 것

- 96 MiB vendor_boot를 잠긴 ABL이 로드하는지 (언락 기기에서는 된다)
- upstream이 0x7F를 어디서 쓰는지 (macOS 쪽에서 성공 비트를 세팅하는지 확인하고 막는다)
- RAM 8 GB와 12 GB 중 어느 쪽인지 (12 GB면 `--ram-gib 12` UEFI 프로필), 저장 용량
