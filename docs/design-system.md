# 디자인 시스템

Sideck은 KVM 스위치 앱([jackieHongK/KVM-software](https://github.com/jackieHongK/KVM-software))과 한 제품군이다.
두 앱은 따로 팔지만 같은 디자인 시스템을 쓴다. 기준 문서는 KVM 쪽 `docs/design-system.md`와 `ui/tokens.css`이고,
이 문서는 그것을 Win32 화면에 옮긴 규칙과 Sideck에만 있는 것만 적는다.

## 컨셉

- **심플한 디지털 도구.** 실물 재질(원목·펠트·종이 질감), 서랍·포스트잇 같은 실물 비유, 실물 제품과의 연동을 쓰지 않는다.
  화면은 평평한 면·테두리·옅은 그림자로만 만든다.
- **조용한 화면.** 회색 계열 + 강조색 하나. 강조색은 화면당 주요 동작 하나와 "지금 이것"(펼친 더미, 고른 칸)에만 쓴다.
- **더미 색은 표시용.** 사용자가 고른 더미 색은 점·얇은 띠·창 위 탭에 쓴다. 면을 채우는 곳은 상단 더미 탭 하나(지금 펼친 더미를 한눈에 알게)뿐이다.

## 토큰

값은 [src/ui/theme.h](../src/ui/theme.h) 한 곳에 있다. 코드에 색 값을 직접 쓰지 않고, 필요하면 토큰을 추가한다.

| KVM (`tokens.css`) | Sideck (`theme::`) | 쓰는 곳 |
|---|---|---|
| `--bg` | `kBg` | 가장자리 패널 바탕, 메모 제목줄 |
| `--surface` | `kBackground` | 카드, 창, 탭, 메뉴 |
| `--surface-hover` / `--surface-active` | `kMuted` / `kActive` | 호버 / 현재 항목, 개수 알약, 세그먼트 바탕 |
| `--border` / `--border-strong` | `kBorder` / `kBorderStrong` | 면의 테두리 / 입력·보조 버튼·꺼진 스위치 |
| `--text` / `-secondary` / `-tertiary` | `kForeground` / `kSubtleFg` / `kMutedFg` | 글자 세 단계 |
| `--accent` / `--accent-soft` | `kPrimary` / `kPrimarySoft` | 주요 버튼, 켜진 스위치, 포커스 링, 놓을 자리 |
| `--ok` `--warn` `--danger` (+`-soft`) | `kOk` `kWarn` `kDanger` (+`Soft`) | 상태와 삭제·휴지통에만 |

- 글자 크기 11 / 12 / **13** / 15 / 20 / 28 (`kTextXs`…`kText2xl`), 그 밖의 크기는 쓰지 않는다.
- 모서리 4(칩) / 6(버튼·입력·작은 카드) / 10(카드·창·패널).
- 컨트롤 높이 28(`kControlH`), 설정 행 44 이상(`kRowH`).
- 글꼴: Pretendard 1.3.9(Regular·SemiBold)를 exe에 넣어 프로세스 전용으로 불러온다([assets/fonts](../assets/fonts), SIL OFL 1.1). 굵은 글자는 `theme::UiFontFaceBold`(Pretendard SemiBold)를 같은 굵기로 쓴다(GDI에는 굵기마다 다른 글꼴이라 굵게 만들어 쓰지 않는다). 불러오지 못하면 맑은 고딕.
- 그림자: `Shadow(.., blur 10–16, y 2–4, alpha 26, kForeground)`, 호버 때 40. 더 진하게 하지 않는다.
- 움직임: 호버·토글·패널이 밀려 나오는 것만. 날아가는 메모 같은 연출은 없다.

## 컴포넌트

| 컴포넌트 | 규칙 |
|---|---|
| 더미 카드 | 흰 면, 반경 10, 옅은 그림자. 머리줄에 더미 색 점 + 이름(13 semibold) + 창 개수 알약(`kActive`) |
| 상단 더미 탭 | 더미 색으로 채운 면, 그 위 글자는 `ContrastText`(잉크 또는 흰색). 이름, 개수 알약, 접기(위쪽 화살표 14px). 접기와 "돌아가기 ⌄"는 글자색을 옅게 깐 칩이라 호버 전에도 버튼으로 보인다. "잠깐 딴 일"은 탭에 두지 않는다(키와 트레이 메뉴) |
| 놓을 자리 | 강조색 점선 테두리, 올라오면 `kPrimarySoft` 바탕 + 실선 2px |
| 가장자리 패널 | `kBg` 바탕 + 테두리, 화면 끝의 작은 손잡이 탭(점 세 개). 빈 칸은 패널에 파인 홈(위 가장자리 안쪽 그림자 + 아래 가장자리 밝은 선, `DrawWell`), 놓을 칸은 `kPrimarySoft` + 강조색 점선, 펼친 더미는 강조색 2px 테두리 |
| 메모 | 흰 면, 제목줄 `kBg`, 메모 색은 짧은 띠로만. 새 메모는 "＋ 새 메모" 보조 버튼 |
| 설정 창 | KVM 설정 창과 같은 구성: 구역 제목 + 테두리 묶음 안의 행(왼쪽 이름·설명, 오른쪽 컨트롤), 스위치 30×18, 세그먼트 컨트롤 |
| 버튼 | 기본(강조색, 화면당 하나) / 보조(`kBorderStrong` 테두리) / 고스트(글자만). 높이 28 |

## 마크

- 앱 아이콘([src/app/app_icon.cpp](../src/app/app_icon.cpp)): 강조색 둥근 사각형 위에 겹친 창 세 장(작은 크기는 두 장).
  KVM 앱의 브랜드 자리(강조색 사각형 + 이름)와 같은 형식이다.
- 이름은 그림 글자 없이 UI 글꼴 semibold로 "Sideck"이라고 쓴다([src/ui/wordmark.cpp](../src/ui/wordmark.cpp)).
- `tests/tools/icon_preview`로 크기별 모양을 한 장에 볼 수 있다.

## 테마

- 밝은 테마와 어두운 테마. KVM과 같은 값이고(`ui/tokens.css`의 어두운 묶음), Windows의 앱 모드를 따른다.
- 토큰은 실행 중에 바뀌는 값이다(`theme::ApplyTheme`). 그릴 때마다 읽고, 값을 다른 상수에 복사해 두지 않는다.
- 설정이 바뀌면(`WM_SETTINGCHANGE` "ImmersiveColorSet") 카드·상단 탭·가장자리 패널·메모·일반 창을 다시 그린다(`App::OnThemeChanged`).
- 그림자는 `Shade(밝은 테마 알파)`와 `kShadow`로: 어두운 테마에서는 검정에 더 진하게.
- 두 테마에서 그대로인 색: 앱 마크(`kBrand`, 아이콘은 빌드 때 구워짐), 더미 색 위의 글자(`kInk` / 흰색, `ContrastText`).
- 스크린샷·테스트용으로 `WINDOWPILES_THEME=dark|light` 환경 변수가 테마를 고정한다.
