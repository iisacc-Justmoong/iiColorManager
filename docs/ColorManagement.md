# 문서 색상 관리 계약

이 문서는 색상 관리 객체의 기능 계약이다. 호출자가 ICC 바이트와 문서 데이터를
직접 제공하며, 시스템 프로파일 검색과 파일 접근은 이 모듈의 책임이 아니다.
공개 객체는 실행 결과 또는 오류를 반환하고 호출자의 입력을 변경하지 않는다.

- `ColorProfileDescriptor`는 ICC 헤더와 설명의 값 표현이다. `IccProfileParser`는
  메모리의 ICC 데이터를 검증한다. `ColorProfileCatalog`는 호출자가 제공한 목록에서
  프로파일을 추가·교체·조회·삭제하며 영속 저장소에 접근하지 않는다.
- `DocumentColorPolicy`는 문서 프로파일 식별자, 렌더링 의도와 블랙 포인트 보정
  설정이다. `ProfileAssignment`는 샘플을 변환하지 않고 적합한 프로파일만 지정한다.
- `IccColorTransform`은 두 ICC 프로파일 사이의 픽셀 변환이다.
  `SoftProofTransform`은 별도 출력 매체 프로파일을 통한 화면 교정이다.
  `GamutWarningMaskGenerator`는 교정 매체의 색역 밖 픽셀마다 1을 반환한다.
- `DocumentColorModeConverter`는 Bitmap, Gray, Duotone, Indexed, RGB, CMYK, Lab,
  Multichannel 문서를 다룬다. Bitmap은 지정 임계값, Indexed는 명시적 팔레트의
  최근접 색상을 사용한다. 별도 알파는 보존한다.
- Duotone은 회색 톤과 1~4개 잉크의 명시적인 곡선으로 정의한다. Multichannel은
  픽셀별 잉크량을 가진다. 두 모드 모두 다채널 ICC 프로파일 또는 호출자가 제공한
  D50 Lab 잉크 색상과 곡선을 사용할 수 있다. 후자의 색상 혼합은 측색된 인쇄
  프로파일이 없는 경우의 근사이며 실제 잉크의 스펙트럼 동작을 보장하지 않는다.
- 일반 색상 샘플은 부동소수점 배열이다. RGB·회색·잉크량은 0~1, Lab은 L 0~100 및
  a/b −128~127이다. 파일 저장과 계층의 소유·이력은 호출자 책임이다.
  부정확한 데이터, 호환되지 않는 프로파일과 변환 불가능한 요청은 오류로 반환한다.
- 개별 호출은 독립적인 Little CMS 컨텍스트를 사용한다. 전역 경보 색상이나 운영체제
  프로파일을 변경하지 않으며 호출자는 입력의 수명과 동시 접근을 관리한다.

## 데이터와 변환 세부사항

`ProfileData`는 호출자가 정한 비어 있지 않은 식별자와 ICC 바이트를 소유한다.
파서는 프로파일 크기·서명·태그 범위를 검사하고 ICC 색 공간과 채널 수를 반환한다.
카탈로그의 입력 목록은 호출자 소유이며 동일 식별자 `Upsert`는 항목을 교체한다.
프로파일의 실제 입출력 방향이 지원되지 않으면 변환 시 오류가 난다.

`ColorImage`의 샘플은 픽셀별 인터리브 배열이고 알파는 별도의 비연관 값이다.
알파가 없거나 픽셀 수와 같아야 하며 변환 과정에서 유지된다. Bitmap은 0 또는 1,
Indexed는 0부터 시작하는 정수 팔레트 인덱스를 저장한다. 팔레트는 목적지 RGB
프로파일로 인코딩된 최대 256개 색상이며, 변환은 RGB 성분의 유클리드 거리로
가장 가까운 색을 선택한다. Bitmap은 지정한 임계값 이상을 1로 만든다. 두 경우
디더링과 자동 팔레트 생성은 제공하지 않는다. 입력은 최대 1,600만 픽셀이다.

Duotone은 픽셀마다 0~1의 단일 어두움 값을 가지며, 각 잉크의 구간별 선형 곡선이
해당 값에서 잉크량을 만든다. 다른 모드에서 Duotone으로 변환할 때의 어두움은
`1 − L*/100`이다. Multichannel은 잉크마다 0~1 값을 갖는다. 잉크 정의가 함께
있으면 각 채널 곡선을 적용한다. ICC 분리 결과에 곡선이 있으면 가능한 가장 가까운
곡선 입력을 계산하고 동률은 낮은 입력을 선택한다. 회색 ICC 채널은 명도이므로
잉크량과의 방향을 반전한다.

ICC 없이 지정한 잉크의 D50 Lab 고체 색상은 D50 백지의 XYZ 성분에 대한 곱셈
근사로 합성한다. 직접 정의한 Multichannel의 역분리는 Lab 오차를 줄이는 유한한
좌표 탐색이므로 실제 인쇄 분판이나 특정 앱의 색상과 동일하다고 보장하지 않는다.
정확한 장치 특성이 필요하면 호출자가 측정된 다채널 ICC 프로파일을 제공해야 한다.
ICC 변환은 프로파일·렌더링 의도·블랙 포인트 보정의 지원 범위에 따른다.

일반 색역 경고는 Little CMS의 교정 색역 검사에 서로 다른 컨텍스트별 경보 색을
사용하여 실제 픽셀 색상과 경보 색상의 충돌을 방지한다. 회색 프로파일은 색역의
차원이 축소되므로 원본 Lab과 회색 ICC 왕복 Lab의 CIE76 거리 제곱이 1을 초과할 때
경고한다. 회색 검사도 화면 프로파일의 유효성을 확인한다. 마스크는 픽셀마다 0 또는
1인 바이트이며 알파를 수정하지 않는다.

## 빌드와 사용

Little CMS 2 개발 헤더와 라이브러리가 필요하다. CMake의
`IICOLORMANAGER_BUILD_PYTHON`은 기본적으로 켜져 있으며 CPython 개발 모듈을
함께 찾는다. 필요 없는 대상은 이 옵션을 끌 수 있다. `iiColorManager::Values`만
설치하는 소비자는 Little CMS나 Python을 요구하지 않는다. 표준 호스트 빌드 진입점은
iiSDKCore 기반의 `iisdk-builder build --mode library --project . --platform host`이다.
`install.py --builder <빌더 경로> --prefix <설치 경로>`는 호스트 빌드와 전체 자동
테스트 뒤 호출자가 지정한 경로에 설치한다. 이 작업은 자동으로 설치를 실행하지 않는다.

전체 C++ 대상은 `#include <iiColorManager>` 또는
`#include <iiColorManager/ColorManagement.h>`로 접근한다.
`example/ProfileDescriptor.cpp`는 제공된 메모리 바이트의 파싱 예제이다.

Python 설치 경로는 `<prefix>/lib/iiColorManager/python`이며 이 경로를 `PYTHONPATH`에
추가한다. 플랫폼의 라이브러리 디렉터리가 `lib64` 등으로 설정된 경우 해당 디렉터리를
사용한다. `import iiColorManager` 후 동일한 객체 이름의 `execute()`를 호출한다.
프로파일은 `{"id": "식별자", "bytes": b"..."}`, 이미지는 `width`, `height`,
`mode`, `channels`, `samples`, 선택적 `alpha`, `palette`, `inks` 필드를 가진 딕셔너리이다.
모드 이름은 `bitmap`, `gray`, `duotone`, `indexed`, `rgb`, `cmyk`, `lab`,
`multichannel`이고 의도는 `perceptual`, `relative`, `saturation`, `absolute`이다.
잉크는 `name`, `lab`, `curve` 필드로 전달한다. 요청·결과 필드 이름은 C++의
camelCase에 대응하는 snake_case이며, 오류는 `ValueError`이다. 예제와 전 객체의
호출 검사는 `tests/ColorManagementPythonTest.py`에 있다.

문서 파일 포맷의 입출력, 레이어 병합, 변환된 샘플의 문서 저장, 시스템 프로파일 검색,
출력 장치 보정 및 실제 Photoshop 렌더링 일치는 이 모듈의 계약에 포함되지 않는다.

## 고정밀 샘플과 별색 분리

`BuiltinColorProfileFactory`는 호출자가 지정한 내장 색 공간의 ICC 바이트를 만들고, `NativeColorSampleCodec`은 명시된 모델과 8·16비트 또는 32비트 부동소수점 샘플 사이의 표현을 변환한다. `IccExtendedColorTransform`은 지정된 ICC와 부동소수점 색상을 사용하며 일반 0~1 색상으로 잘라 내는 정책을 암묵적으로 적용하지 않는다. 변환 가능 여부와 샘플 예산은 요청에서 검사한다.

`convertNativeLayers`는 호출자가 전달한 레이어 샘플을 변환해 새 결과를 반환한다. `ProcessToSpotChannels`는 RGB·회색의 보색 잉크량, CMYK의 원래 잉크량 또는 Lab 채널의 알파 표현을 순서 있는 채널로 만든다. 입력 알파는 별도 보존하고 입력을 수정하지 않는다. 이는 색상 분리 계산이며 문서 레이어 평탄화나 채널 패널의 사용자 조작을 구현하지 않는다. Python에서는 C++ 요청 필드에 대응하는 snake_case 필드로 호출한다.

## 다채널 한도

직접 제공한 잉크 정의는 최대 56개 채널을 지원한다. ICC 프로파일의 색 공간은
Little CMS가 처리할 수 있는 최대 15개 채널로 제한되며, 이를 넘는 데이터를 작은
프로파일에 암묵적으로 맞추지 않고 오류를 반환한다.

DeviceLink와 Named Color ICC는 문서 색 공간으로 지정하거나 이 API의 양쪽 색 공간
변환에 사용할 수 없다. DeviceLink 단독 적용과
Named Color 목록 조회는 별도의 계약이 필요하다.

ICC 설명은 유니코드로 읽어 UTF-8로 반환한다. `en-US` 설명을 우선 요청하며,
해당 항목이 없을 때의 선택은 Little CMS의 다국어 문자열 대체 규칙에 따른다.

Windows의 Python 패키지는 색상 라이브러리와 그 Little CMS 런타임 DLL을 함께
포함한다. 빌드 트리와 이동한 설치본을 시스템 경로만 남긴 별도 Python에서 로드해
검사하며 Little CMS 라이선스도 Python 구성요소에 포함한다.
