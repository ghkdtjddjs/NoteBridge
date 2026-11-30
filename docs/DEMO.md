# NoteBridge 공개 합성 자료 시연

이 문서의 기본 시연은 저장소에 포함된 직접 만든 합성 PDF만 사용합니다. 실제 B의 811개 이전 검증과 구분합니다. 그래픽 세션이 있는 Ubuntu 24.04 또는 일반 WSLg 터미널에서 실행합니다.

## 준비

```sh
make
mkdir -p build
demo_out=$(mktemp -d "$PWD/build/demo-XXXXXX")
printf '%s\n' "$demo_out"
```

출력 폴더는 매번 새로 만듭니다. GTK 파일 대화창에서는 Ctrl+L로 절대 경로를 입력할 수 있습니다.

## F1: 자료 변경 비교

```sh
./build/notebridge gui docs/f1/synthetic/old.pdf docs/f1/synthetic/new.pdf
```

1. 필기 이전이 먼저 시작되면 완료를 기다리거나 취소하고 **자료 비교**를 실행합니다.
2. **신 1쪽 추가**와 **구 2쪽 → 신 4쪽** 행을 선택합니다.
3. `zero degrees → two degrees` 변경 구절과 원문 위치를 확인합니다.
4. 새 출력 폴더의 `changes.tsv`로 **보고서 저장**을 실행합니다.

## F2: 필기 이전과 기존 주석 보존

```sh
./build/notebridge gui docs/p1/samples/B-standard.pdf docs/p1/samples/C.pdf
```

B의 Highlight·Text·Ink를 새 자료로 이전하고, 새 PDF로 저장해 뷰어에서 확인합니다. 대상 C에 이미 있는 메모도 유지됩니다. 입력과 출력은 모두 합성 자료입니다.

## F2: 반복 구절의 후보 검수

```sh
./build/notebridge gui docs/f2/local/B.pdf docs/f2/local/C-repeated.pdf
```

1. **개별 조정**을 열고 자동 이전되지 않은 Ink 항목을 선택합니다.
2. 첫째·둘째 후보를 비교하고 둘째 위치를 선택합니다.
3. **위치 확정 → 추천 필기 저장**으로 새 PDF를 만듭니다.
4. PDF에서 선택한 둘째 위치의 Ink를 확인합니다.

본문과 합쳐진 획 후보는 다음 자료로 확인할 수 있습니다. GUI는 채택한 영역을 원래 배경과 함께 새 PDF의 페이지 본문에 넣습니다.

```sh
./build/notebridge gui docs/f2/visual/B-mixed.pdf docs/f2/local/C-moved.pdf
```

## F3: 검색과 복습 추출

```sh
./build/notebridge gui docs/p1/samples/B-standard.pdf
```

1. **필기 검색·복습**에서 `review this`를 검색합니다. 이 예는 메모 문자열 검색입니다.
2. 결과를 **모으기**에 체크합니다. 빈 검색어로 전체 합성 주석을 확인할 수도 있습니다.
3. **선택 항목 내보내기**로 아직 없는 새 폴더를 지정합니다.
4. 생성한 `review.md`와 PNG를 열어 출처·페이지·원문 영역을 확인합니다.

CLI에서도 같은 메모 검색을 실행할 수 있습니다.

```sh
./build/notebridge notes docs/p1/samples/B-standard.pdf --query 'review this'
```

## 선택: 실제 B와 통제 C

개발에 사용한 실제 필기본과 통제 C를 로컬에 별도로 보관한 경우 다음 명령을 사용할 수 있습니다. 두 PDF는 공개 저장소에 없습니다.

```sh
./build/notebridge gui samples/real/B-annotated.pdf docs/p1/controlled/C-inserted.pdf
```

이 자료의 기대 결과는 B 26쪽의 Ink 811개와 첫 페이지 삽입에 따른 대응입니다. 실제 개정 강의자료의 정확도 검증으로 설명하지 않습니다. 현재 구현·검증 수준은 [개발 상태](STATUS.md)를 참고하세요.
