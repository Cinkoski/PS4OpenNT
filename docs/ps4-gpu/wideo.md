# Wideo na PS4: dekodowanie i enkodowanie

## Stan wyjściowy

- **Dekoder** przyjmuje skompresowany strumień i zwraca powierzchnie obrazu. `dll/win32/dxva2/decoder.c` pobiera profile, formaty i konfiguracje z UMD danego adaptera i deleguje dekodowanie do jego DDI; samo udostępnienie DXVA2 nie oznacza obsługi na PS4. D3D11 Video to osobne wejście do tego rodzaju funkcji. Backend Vulkan w `dll/directx/wine/wined3d/decoder.c` nie jest dowodem działania natywnego sterownika `dll/directx/ps4d3d11`.
- **Ścieżka CPU:** `dll/win32/msmpeg2vdec/main.c` rejestruje synchroniczny MFT dekodera H.264, a `dll/win32/msmpeg2vdec/ffmpeg.c` otwiera programowy dekoder FFmpeg, jeśli wymagane biblioteki są dostępne. Nie jest to wewnętrzny fallback DXVA2 ani akceleracja. Programowe przetwarzanie obrazu w DXVA2 (np. skalowanie) również nie dekoduje bitstreamu.
- **Enkoder** przyjmuje klatki i zwraca skompresowany strumień. `ps4mft.dll`
  zawiera natywny MFT H.264 NV12→H.264 dla VCE, ale rejestracja hardware
  pozostaje zależna od możliwości, zgody na firmware, kwalifikacji konkretnego
  modelu i wyniku próby. Implementacja i build nie są dowodem jakości obrazu,
  jakości bitstreamu ani odzyskiwania po awarii.

18 grudnia 2026 finalny obraz PS4 Slim 9923 zarejestrował klasy MFT dekodera
i enkodera w AMD64/WoW64; `ps4videocaps` widział jeden decoder MFT, ale nadal
raportował `codecs=0 formats=0`, brak profili DXVA2 i `D3D11_VIDEO_SUPPORT`.
Nie ustawiono `VideoFirmwareLegalConsent`, `UvdHardwareQualified` ani
`VceHardwareQualified`, więc obecny wynik potwierdza tylko rejestrację
i fail-closed capability, nie sprzętowe UVD/VCE.

## Bramka 0: dowody dla konkretnej płyty

Prowadzić osobne karty dowodowe dekodera i enkodera dla każdej rewizji: model CUH, rewizja płyty i SoC, identyfikatory urządzenia i badanego wariantu IP, źródło dokumentacji oraz wersja startowego firmware. Identyfikator PCI i potwierdzona praca GFX/SDMA nie identyfikują silnika wideo. Ścieżki desktopowego CIK nie stanowią dowodu dla PS4; dokumentacja, sterownik Linux albo EDK II muszą dotyczyć tego samego układu lub mieć udokumentowaną zgodność konkretnego IP.

**Dowód statyczny dla CUH-22xx:** lokalny fork Linux dla PS4 (`sources/linux`,
`88f8f4308079`), w `drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c`, mapuje
`1002:9923` na Liverpool. Historyczny `logs/uart/teraterm.log` z badanej konsoli
zawiera to PCI ID i sygnaturę CPUID `00710fc0`, która spełnia również
warunek rewizji z `amdgpu_vce_is_native`. Dla tak dobranego Liverpool
`cik_set_ip_blocks` wybiera UVD 5.0 i dedykowany backend `vce_liverpool`
(oznaczony jako VCE 1.0), nie desktopowy VCE 2.0. Dla Gladius (`1002:9924`)
kod wybiera osobny `vce_gladius` i wariant obsługi Gladius w UVD 5.0.
Nie stosować tych mapowań do starszych rewizji bez sprawdzenia warunków.

`amdgpu_uvd.c` i `amdgpu_vce.c` wskazują dla Liverpool Refresh odpowiednio
`liverpool_refresh_uvd.bin` i `liverpool_vce.bin`, a dla Gladius osobne pliki
`gladius_uvd.bin` i `gladius_vce.bin`. Nazwy figurują w lokalnym
`extra_firmware/amdgpu`. Dwa lokalne pliki Liverpool mają nagłówek AMD 1.0,
dane od bajtu 256 i zgodne CRC32 danych:

| Plik | IP z nagłówka | Wersja mikrokodu | Rozmiar danych | CRC32 |
|---|---|---|---:|---|
| `liverpool_refresh_uvd.bin` | 5.0 | `0x01005c2b` | 313912 B | `a465ba07` |
| `liverpool_vce.bin` | 1.0 | `0x01f00301` | 51800 B | `99fe98cb` |

`cik_query_video_codecs` w tym forku zgłasza dla Linuxa H.264 do 2048×1152
(Level 4.1) dla dekodowania i do 1920×1088 (Level 4.2) dla natywnego
enkodowania Liverpool. To wartości deklarowane przez ten sterownik, nie
wyniki próby ani kompletna macierz profili. CRC32 potwierdza spójność plików,
nie ich autentyczność ani prawo do użycia i dystrybucji. Lokalne
`extra_firmware/README.license` nie przypisuje warunków do tych dwóch plików.
Nie włączono ich do kompilacji ani nie próbowano ich ładować w LiberNT.

| Obszar | Brakujący dowód |
|---|---|
| Dekoder UVD | **INFO_NEEDED:** potwierdzenie dostępności IP po starcie LiberNT; domeny zasilania i zegarów; zweryfikowana mapa komend, przerwań i resetu; zgodny firmware z udokumentowanym prawem użycia, warunkami podpisu i ładowania. |
| Enkoder VCE | **INFO_NEEDED:** odrębne potwierdzenie dostępności po starcie, kontraktu zasilania i zegarów, rejestrów, kolejek i resetu oraz prawa użycia i procedury ładowania firmware. Dowód dla UVD nie zamyka żadnego z tych punktów. |
| H.264 i powierzchnie | H.264 jest kandydatem, nie deklaracją obsługi. **INFO_NEEDED** osobno dla obu silników: profile i poziomy, rozdzielczości, głębie/formaty, liczba referencji, wyrównania i układ powierzchni, ograniczenia bitstreamu i w przypadku enkodera tryby kontroli przepływności. |

Bez tych dowodów nie zgadywać stałych, sekwencji rejestrów ani pochodzenia firmware. W tym przyroście nie ładujemy firmware, nie programujemy silników i nie zgłaszamy nowych możliwości.

## Bramka 1: bezpieczne uruchomienie i pamięć

1. Po udokumentowaniu kontraktu opisać osobne maszyny stanów IP. Kolejność zasilania, zegarów, resetu, ładowania i sygnału `ready` musi wynikać z dowodów dla płyty. Błąd ma wycofać inicjalizację bez naruszenia GFX, SDMA ani scanoutu, a nie zwrócić sukces.
2. Kolejkę/ring obsługuje KMD. Klient przekazuje uchwyty i parametry, nie gotowe komendy rejestrowe ani fizyczne adresy. Izolować konteksty i sprawdzać dla wszystkich odczytów i zapisów właściciela, dostęp, zakres i wyrównanie przypiętej alokacji, przepełnienia arytmetyki, granice bitstreamu i tablic oraz referencje do powierzchni. Model hosta ma pokryć również zawijanie/przepełnienie kolejki i częściowo wysłaną pracę.
3. Rozdzielić przyjęcie pracy od zakończenia. Fence dla kolejki wideo potwierdza wynik silnika; po nim wykonać udokumentowane operacje spójności względem konsumenta GFX/SDMA/CPU. Timeout, błąd albo reset mają kończyć operacje błędem, nie syntetycznym sukcesem. Stare przerwania nie mogą zaliczyć nowego zlecenia. Nie zwalniać ani nie przekazywać pamięci innemu kontekstowi przed potwierdzonym zatrzymaniem DMA.
4. Zdefiniować uzgadnianie powierzchni NV12: osobne metadane widocznego obszaru i wysokości/wyrównania alokacji, pitch i offset płaszczyzn Y oraz przeplatanego CbCr, układ liniowy/tiling i format koloru (zakres i macierz). Najpierw porównywać kopię po synchronizacji, potem sprawdzać współdzielenie bez kopiowania z D3D9/DXVA2 i D3D11 Video. Nie traktować dowolnej tekstury ani rozmiaru prostokąta jako opisu pamięci GPU.

## Bramka 2D: dekoder

- Dopiero po bramkach 0–1 uruchomić najwęższą udowodnioną konfigurację dekodera. Jedna baza dowodów ma determinować enumerację i tworzenie sesji DXVA2/D3D11 Video; niedostępny silnik albo konfiguracja ma pozostać niedostępna również w API. Przy braku wsparcia nie przedstawiać dekodowania CPU jako sprzętowego.
- Offline: przygotować jawne wektory bitstreamu (np. H.264 Annex B oraz materiał kontenerowy, jeśli obsługiwany jest ten transport), oczekiwane klatki z niezależnego dekodera CPU i widoczne bajty Y/CbCr. Uwzględnić klatkę intra, klatki referencyjne i zmianę kolejności, granice rozmiarów, niepełne/uszkodzone wejście i ponowną inicjalizację. Gotowy materiał do późniejszego porównania kontenerowego to `modules/rostests/winetests/mfplat/test-h264.mp4`; nie jest dowodem konfiguracji UVD.
- W późniejszej, osobno autoryzowanej walidacji na dokładnej rewizji wymagać rzeczywistej pracy silnika i fence'a, zgodności klatek z referencją, stabilnego błędu/resetu i ponownego użycia powierzchni bez naruszenia pulpitu. Porównać zachowanie API z Windows 11 niezależnie od dowodu sprzętowego. Dopiero wtedy odblokować potwierdzone profile dekodera dla tej rewizji.

## Bramka 2E: enkoder (niezależna)

- Po własnych bramkach 0–1 zweryfikować wejście NV12 i ewentualny sprzętowy MFT, w tym negocjację typów i pamięci, sygnalizację zapełnienia kolejki, znaczniki czasu, drain/flush, restart i zgłaszanie błędów. Rejestrować sprzętowy MFT tylko dla potwierdzonego adaptera i konfiguracji, nigdy na podstawie działania dekodera.
- Offline: syntetyczne klatki NV12 z asymetrycznym CbCr i ruchem, kontrola nagłówków i struktury wyjścia, kolejności/czasu klatek oraz dekodowalności niezależnym dekoderem CPU. Dla stratnego kodowania porównywać geometrię, widoczne klatki i jakość według uzgodnionych tolerancji, a nie identyczność bajtów bitstreamu.
- W późniejszej walidacji na dokładnej rewizji wymagać dowodu wykonania przez silnik, odtwarzalności strumienia, stabilnego resetu i poprawnego współdzielenia GPU przy równoległym renderowaniu. Osobna decyzja o włączeniu, z możliwością wyłączenia tylko enkodera.

## Przyrost 1: regresja NV12 na hoście

Bez zmian produkcyjnych. `submodules/host-tests/dxva2/CMakeLists.txt` pobiera rzeczywisty helper `dxva2_copy_nv12_rows` z `dll/win32/dxva2/decoder.c`, a `submodules/host-tests/dxva2/copy_nv12_test.c.in` sprawdza widoczne bajty Y i CbCr przy różnych pitchach i dodatkowych wierszach alokacji Y, nietknięty padding oraz brak zapisu przy odrzuconej geometrii. Test `dxva2.copy_nv12` jest rejestrowany przez `submodules/host-tests/CMakeLists.txt`. To kontrola jednego etapu kopiowania liniowego, nie test bitstreamu, DDI, tilingu, synchronizacji, Windows 11 ani PS4.

```sh
export CCACHE_DISABLE=1
cmake -S submodules/host-tests -B output-Clang-amd64-release/host-tests -G Ninja \
    -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=/usr/bin/cc
cmake --build output-Clang-amd64-release/host-tests --target dxva2_copy_nv12_test
ctest --test-dir output-Clang-amd64-release/host-tests -R '^dxva2\.copy_nv12$' --output-on-failure
```

Wynik na hoście Linux x86-64: CTest 1/1, sześć przypadków (jeden poprawny, pięć odrzuconych bez zapisu). Ręczna podmiana początku CbCr z wysokości alokacji na widoczną wysokość, tylko w kompilowanym wariancie testu, spowodowała oczekiwany błąd bajtu 25. GCC 11 i Clang 14 z ASan/UBSan i `-no-pie` zaliczyły sześć przypadków; pierwsze uruchomienie Clang z PIE zakończyło się sygnałem `SIGSEGV` bez raportu sanitizera. Nie uruchamiano PS4 ani systemu gościa i nie modyfikowano obrazów.

## Przyrost 2: wynik przetwarzania DXVA2

[`VideoProcessBlt`](https://learn.microsoft.com/windows/win32/api/dxva2api/nf-dxva2api-idirectxvideoprocessor-videoprocessblt)
nie zwraca sukcesu po odrzuconym wypełnieniu niepustego celu ani po
odrzuconej kopii niepustej próbki. Pierwszy taki błąd D3D9 przerywa pracę
i zwalnia referencję do urządzenia; wcześniej wykonane operacje nie są
cofane. Zachowano dotychczasowe przycinanie i obsługę pustych prostokątów.
`modules/rostests/winetests/dxva2/video_process_blt_host.py` wykonuje
rzeczywistą funkcję: 6/6 z GCC i Clang pod ASan/UBSan; build `dxva2` AMD64
przeszedł. Dokładne mapowanie błędów na Windows 11 pozostaje do sprawdzenia.
Ta zmiana nie uruchamia silnika wideo i nie zmienia dostępnych profili.

## Przyrost 3: wektory H.264 i kontrola przechwyconych wyników

`submodules/host-tests/ps4video/h264_reference.py` wymaga `ffprobe` i `ffmpeg`
z enkoderem `libx264`. Generuje 12 syntetycznych klatek NV12 320×180
z ruchem i asymetrycznymi Cb/Cr, dwa strumienie H.264 Annex B oraz wzorce
NV12 z niezależnego programowego dekodera FFmpeg (nie z nienaruszonego
wejścia enkodera). `intra` zawiera wyłącznie I, a `reordered` zawiera I/P/B.
Widoczna wysokość 180 wymaga cropu w H.264. Wektory służą do prób, nie
deklarują obsługi profili przez PS4.

```sh
tool=submodules/host-tests/ps4video/h264_reference.py
python3 "$tool" generate /tmp/ps4-video-vectors
python3 "$tool" check-decode /tmp/ps4-video-vectors reordered /path/to/uvd-output.nv12
python3 "$tool" check-decode /tmp/ps4-video-vectors reordered /path/to/uvd-linear.nv12 \
    --linear-layout 512 98304 147456 --decode-order
python3 "$tool" check-encode /tmp/ps4-video-vectors /path/to/vce-output.h264 --min-psnr-db 30
ctest --test-dir output-Clang-amd64-release/host-tests -R '^ps4video\.h264_reference$' --output-on-failure
```

`generate` zapisuje też `intra.json` i `reordered.json`. Każdy wpis
podaje offset i liczbę oryginalnych bajtów jednego obrazu w pliku
`.h264`, rozmiar po wyrównaniu do 128 bajtów, typ obrazu i indeks
klatki w referencji NV12 (od zera). Wpisy są w kolejności dekodowania,
np. `I P B B` odpowiada na początku wektora `reordered` klatkom
wyświetlanym `0, 3, 1, 2`. Wycięte dane Annex B trzeba dopełnić
zerami do `padded_bytes`; manifest nie modyfikuje strumienia.

Domyślnie `check-decode` przyjmuje spakowany widoczny obszar Y i CbCr
w kolejności wyświetlania. Dla zrzutu zapisanego po każdym obrazie
w kolejności dekodowania użyć `--decode-order`. Opcja
`--linear-layout PITCH CHROMA_OFFSET FRAME_BYTES` przyjmuje pełne
cele NV12 z paddingiem. Wszystkie trzy wartości są w bajtach i mają
pochodzić z układu przechwyconego celu. Przykład używa lokalnego
układu 320×192 z obszarem widocznym 320×180 od lewego górnego rogu.
Narzędzie sprawdza rozmiar całego pliku, pomija padding i wskazuje
pierwszą rozbieżną klatkę, płaszczyznę i pozycję.
Enkoderowi podać `input.nv12`; `check-encode` sprawdza,
czy strumień Annex B dekoduje się do 12 klatek o właściwej geometrii i
próbkowaniu 4:2:0, oraz porównuje każdą klatkę z wejściem. Próg PSNR jest
jawny i dotyczy każdej płaszczyzny każdej klatki; 30 dB to próg
samokontroli programowej, nie uzgodniony próg VCE. Surowe pliki nie zawierają
znaczników czasu; narzędzie nie sprawdza fence'ów, resetu ani wykonania na PS4.

## Przyrost 4: obraz pamięci startowej UVD na Liverpool Refresh

Na działającym LiberNT `gpu-log` potwierdził odczyt `1002:9923` z przestrzeni
konfiguracyjnej PCI, a rejestr systemowy zgłosił CPU Family 22, Model 28,
Stepping 0, zgodny z CPUID `0x00710fc0` z UART. Potwierdza to wybór referencyjnej
ścieżki Liverpool Refresh, nie dostępność ani stan zasilania bloku UVD.

`drivers/directx/ps4gpu/ps4_uvd.c` składa obraz VCPU w pamięci CPU. Dla tej
rewizji sprawdza rozmiar pliku, nagłówek AMD 1.0, IP 5.0, wersję mikrokodu
`0x01005c2b`, zakres danych i CRC32 według nagłówka. Po udanej walidacji kopiuje
tylko payload od bajtu 256 do początku bufora VCPU i zeruje resztę. Odrzucenie
obrazu lub zbyt mały bufor nie zmienia celu. CRC32 wykrywa uszkodzenia; nie
potwierdza autentyczności firmware i nie upoważnia do jego uruchomienia.

Źródło układu: fork Linux dla PS4 (`88f8f4308079`), `uvd_v5_0_liverpool_start`
w `uvd_v5_0.c` i `amdgpu_uvd_sw_init` / `amdgpu_uvd_resume` w `amdgpu_uvd.c`.
Pierwsza funkcja definiuje trzy okna VCPU, z offsetami w jednostkach 8 B:
`0 / 0xfa00 / 0x17a00`, rozmiary w bajtach `0x7d000 / 0x40000 / 0x120800`.
Ostatnie okno kończy się przed `0x1dd800`. Zachowano pełny referencyjny rozmiar
alokacji `0x2b3000` (zaokrąglony mikrokod z zapasem 8 B, sterta, stos
i miejsce na 40 sesji), nie tylko zakres okien. Liczba sesji w układzie
alokacji nie jest deklaracją współbieżności LiberNT.

```sh
CCACHE_DISABLE=1 cmake --build output-Clang-amd64-release/host-tests \
    --target ps4video_uvd_image_test
ctest --test-dir output-Clang-amd64-release/host-tests -R '^ps4video\.uvd_image$' --output-on-failure
```

Próba kompiluje ten sam kod co miniport, ale używa syntetycznego firmware
i nie wymaga binariów producenta. Opcjonalny argument
`ps4video_uvd_image_test /ścieżka/do/liverpool_refresh_uvd.bin` sprawdza lokalny
plik wyłącznie w pamięci procesu. Sam `Ps4UvdPrepareLiverpoolVcpu` nie
alokuje DMA, nie ustawia zegarów ani resetu i nie deklaruje profilu
DXVA2/D3D11 Video. **INFO_NEEDED:** przed pierwszym startem UVD
potwierdzić pochodzenie i prawo użycia firmware oraz kontrakt zasilania,
mapowania i zatrzymania DMA na tej konsoli.

## Przyrost 5: pasywny odczyt stanu UVD po rozruchu

Miniport zapisuje do `Windows\ps4gpu.log` wiersz `UVD boot snapshot (passive)`
zaraz po zmapowaniu BAR5. Odczyt jest ograniczony do potwierdzonego
`1002:9923` z konfiguracji PCI i CPU `0x00710fc0`; awaryjne identyfikatory
używane przez ścieżkę wyświetlania nie wystarczają. Nie ma zapisu do MMIO,
dostępu do rejestrów samego bloku UVD ani odczytu przez rejestry pośrednie.

Źródło: `oss_2_0_d.h` i `oss_2_0_sh_mask.h` lokalnego forka Linux
(`88f8f4308079`); `uvd_v5_0_is_idle` korzysta z tego samego `SRBM_STATUS`.
Log zawiera surowe `SRBM_STATUS` i `SRBM_SOFT_RESET` oraz bity `busy`,
`request_pending` i `reset_asserted`. To dwa odczyty, nie atomowa próbka.
`busy=0` nie dowodzi dostępności, zasilania ani zatrzymania DMA; brak
wiersza lub odczyt `0xffffffff` nie oznacza bezczynności.

Po uruchomieniu konsoli z tą kompilacją odczytać wynik przez SSH:

```sh
ssh -F ~/.ssh/ps4-libernt/build-config -o HostName=IP_PS4 ps4-libernt gpu-log |
    grep -F 'UVD boot snapshot'
```

Kompilacja `ps4gpu.sys` AMD64 Release i test hosta `ps4video.uvd_image`
przeszły. Test hosta podstawia BAR5: odróżnia zajętość od oczekującego
żądania i sprawdza brak dostępu do MMIO na innej rewizji lub przy zbyt
krótkim BAR5. Wynik na konsoli poniżej.

**INFO_NEEDED:** w dwóch rewizjach zmiany (`2afcb8c2299b`, `2046ddf912c5`)
jest ten sam plik `liverpool_refresh_uvd.bin`, bez informacji o jego
źródle lub licencji.
[Upstream `linux-firmware` (`WHENCE`)](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/main/WHENCE)
wymienia m.in. firmware Bonaire, ale nie ten plik; licencja innego pliku AMD
nie rozstrzyga warunków Liverpool Refresh. Referencyjna ścieżka zatrzymania
Liverpool w `uvd_v5_0_liverpool_stop` blokuje pobieranie z kolejki i arbitraż
UMC, sprawdza czystość UMC przed resetem i czystość LMI po resecie, zanim
wyłączy zegar VCPU. Nie zwalniać buforów po timeoutach tych etapów; pasywny
odczyt SRBM nie zastępuje tego protokołu.

## Przyrost 6: pakiety pierwszej próby kolejki i sesji

`ps4_uvd.c` składa trzy operacje w pamięci CPU: echo `UVD_CONTEXT_ID`,
otwarcie tymczasowej sesji i zamknięcie jej. Echo sprawdza pobieranie z
kolejki bez kodowania lub dekodowania. Próba sesji składa osobne zasoby:
stronę komunikatu 4 KiB, bufor pośredni 16 DWORD i pakiet do kolejki z
natywnym fence'em Liverpool. Nie wysyła samego fence'a bez komunikatu
sesji. Wszystkie trzy operacje są wewnętrzne, bez escape'a dostępnego dla
aplikacji. Parametry `1920×1088` w komunikacie otwarcia odpowiadają próbce
referencyjnej i nie są deklaracją obsługiwanej rozdzielczości.

Źródło formatu: fork Linux dla PS4 (`88f8f4308079`), `uvd_5_0_d.h`,
`uvd_v5_0_liverpool_ring_funcs`, `uvd_v5_0_ring_test_ring`,
`uvd_v5_0_ring_emit_ib`, `uvd_v5_0_ring_emit_fence` i
`amdgpu_uvd_get_create_msg` / `amdgpu_uvd_get_destroy_msg`.
Rozmiar kolejki 4 KiB odpowiada domyślnemu ustawieniu referencyjnego
sterownika (512 DWORD na zlecenie, dwa zlecenia). Paczka ma 64 DWORD
z dopełnieniem parami NOP. Rezerwacja zostawia jeden DWORD wolny na
rozróżnienie stanu pełnego od pustego i nie zmienia kolejki ani `wptr`
przy błędzie. Test hosta sprawdza dokładne słowa poleceń, zawinięcie `wptr`
do zera oraz odrzucanie nakładających się i niewyrównanych zakresów
MC lub zakresów wychodzących poza 40 bitów.

Przed użyciem na GPU wywołujący musi przypiąć i zweryfikować własność
wszystkich zasobów (sama kontrola zakresu adresu tego nie dowodzi),
zablokować kolejkę na czas rezerwacji i opublikować nowy `wptr` dopiero
po synchronizacji pamięci. Echo musi mieć wartość inną od wyjściowego
rejestru. W teście sesji zapisać osobną wartość początkową fence'a i czekać
na zmianę wywołaną przez silnik, a nie sam ruch `rptr`. Po timeout nie
zwalniać zasobów bez potwierdzonego zatrzymania DMA. Echo i sesja bez
bitstreamu nie dowodzą dekodowania H.264.

Kompilacja AMD64 Release i regresja hosta przeszły. Kod układania kolejki
nie jest jeszcze połączony z MMIO i nie uruchamia próby na PS4.

## Przyrost 7: zatrzymanie DMA UVD przed zwolnieniem buforów

`Ps4UvdQuiesceLiverpool` działa tylko dla potwierdzonego Liverpool Refresh,
przy `PASSIVE_LEVEL` i z bezpośrednim mapowaniem BAR5. Wywołujący musi mieć
wyłączną kontrolę nad instancją UVD, zablokować nowe publikacje `wptr`
i utrzymać zasilanie, MMIO oraz wszystkie mapowania DMA przez cały stop.
Stan musi należeć do tej samej instancji i cyklu uruchomienia.

Sekwencja blokuje przerwania i pobieranie z ringu, wstrzymuje arbitraż UMC
i czeka na surowe sygnały zakończenia UMC (`0x240`). Lokalny reset (`0x20ff`)
jest próbą zatrzymania także po timeout pierwszego etapu, ale nie zmienia
błędu w sukces. Dopiero po czystości LMI po resecie (`0x3f`) wyłącza
zegar VCPU i czyści status. Każde oczekiwanie ma limit 10 000 odczytów
z odstępem 10 µs. Sekwencja i znaczenia bitów pochodzą z
`uvd_v5_0_liverpool_stop` oraz `uvd_5_0_{d,sh_mask}.h` forka Linux
(`88f8f4308079`); miniport dodatkowo odczytuje z powrotem bity sterujące.

Timeout, odczyt `0xffffffff` albo niepotwierdzony zapis pozostawia stan
`Ps4UvdDmaStopUnproven`. Nie wolno wtedy zwalniać ani przekazywać pamięci,
usuwać mapowań ani uznać ponownego odczytu po resecie za dowód opróżnienia.
Przed włączeniem UVD potrzebna jest ścieżka odzyskiwania, która utrzyma
te zasoby także przy zamknięciu adaptera. `Ps4HwShutdown` wywołuje
`Ps4Gmc7Shutdown`, które wyłącza mapowania i zwalnia tablicę GART;
platforma następnie odmapowuje BAR5 i zwalnia kontekst. Błąd `StopDevice`
może odroczyć część demontażu, ale `DxgkAdapterRemove` kontynuuje nawet
po błędzie `DxgkDdiRemoveDevice` i zwalnia zasoby śledzone przez DXGKRNL.
Sam błąd DDI ani pominięcie zwolnienia bufora nie dowodzi zatrzymania DMA.

Referencja `amdgpu_uvd_sw_init` dopuszcza VRAM lub GTT dla VCPU przy
UVD 5.0, a `amdgpu_ring_init` używa GTT dla ringu. Kandydatami po stronie
LiberNT są `Ps4Gmc7VramAlloc` i `Ps4Gmc7GttAlloc`. Do UVD trzeba podać
adres `GpuMcAddr`, nie `CpuPhys`; dostęp i spójność dla wybranych alokacji
wymagają potwierdzenia na PS4.

Miniport AMD64 Release kompiluje pomocnik, ale go nie wywołuje.
`ps4video.uvd_image` modeluje kolejność zapisów, oba timeouty, niedostępne
MMIO i zignorowany zapis resetu. To próba hosta, nie dowód zatrzymania
DMA na konsoli. Aktywnego sterownika ani firmware nie zmieniono.

## Przyrost 8: przygotowanie buforów z pliku Liverpool Refresh

`Ps4UvdPrepareLiverpoolBootBuffers` korzysta z istniejącego `Ps4FwLoad`
i stałej nazwy `liverpool_refresh_uvd.bin` (w LiberNT plik byłby czytany z
`\SystemRoot\System32\drivers\amdgpu\`). Najpierw sprawdza format i CRC32;
przy poprawnym obrazie rezerwuje 0x2b3000 B VRAM dla VCPU i 4 KiB GTT dla
ringu. Sprawdza oba zakresy adresów MC i mapowania CPU, kopiuje payload,
zeruje resztę obrazu VCPU i wypełnia ring parami NOP. Następnie wykonuje
barierę pamięci i flush HDP. Nie programuje rejestrów UVD ani nie
publikuje `wptr`. Każdy błąd przygotowania wycofuje dotychczasowe
alokacje bez przekazania ich do UVD.

Wywołujący musi przekazać identyfikatory z potwierdzonego odczytu PCI i CPUID,
wyzerować właściciela buforów przed pierwszym użyciem oraz zserializować jego
operacje ze startem/stopem UVD i cyklem życia GMC. `Ps4UvdReleaseLiverpoolBootBuffers`
zwalnia pamięć tylko przed uzbrojeniem DMA lub po potwierdzonym zatrzymaniu,
gdy GMC i GART nadal działają. Ta kontrola nie zastępuje odzyskiwania po
nieudanym stopie przy demontażu adaptera.

Lokalny plik z `sources/linux/extra_firmware/amdgpu/` ma SHA-256
`4bd10a178743a3342ff5037d3bcfa9ef9ae1d3407225bbbf61f8da4c41dc56c2`.
Nie jest elementem kompilacji ani dystrybucji. Sprawdzono rzeczywisty
payload tą samą ścieżką przygotowania co w miniporcie, z modelowanym
odczytem pliku i alokacjami GMC:

```sh
output-Clang-amd64-release/host-tests/ps4video/ps4video_uvd_image_test \
    ../linux/extra_firmware/amdgpu/liverpool_refresh_uvd.bin
```

## Przyrost 9: próba zapisu i odczytu buforów na konsoli

Domyślnie rozruch pozostaje pasywny. Próbę włącza wyłącznie
`UvdStagingProbe` typu `REG_DWORD` o wartości `1` w kluczu oprogramowania
sterownika adaptera (`PLUGPLAY_REGKEY_DRIVER`, wskazanym przez wartość
`Driver` instancji PCI). Brak flagi lub `0` nie powoduje odczytu firmware.
Próba wymaga potwierdzonych identyfikatorów Liverpool Refresh i
zainicjalizowanego GMC/GART. Plik przygotowany przez użytkownika musi być
pod nazwą podaną w przyroście 8; nie jest częścią obrazu instalacyjnego.

Po zapisie i flushu HDP miniport odczytuje przez CPU każdy DWORD
mikrokodu, całe wyzerowane dopełnienie VCPU i wszystkie pary NOP.
Zwalnia oba bufory przed zakończeniem tej próby, również w razie
niezgodności odczytu. Nie ustawia zegarów, nie dotyka rejestrów UVD
i nie przekazuje adresów silnikowi. Błąd nie blokuje startu pulpitu.
Po rozruchu log z `gpu-log` powinien zawierać `UVD staging probe passed`
albo konkretny błąd. Potwierdzenie oznacza sprawne mapowania i kopiowanie
z perspektywy CPU, nie dostęp DMA UVD, start mikrokodu ani dekodowanie.

2026-12-04, za zgodą użytkownika, na SSD  kompilację
`ps4gpu.sys` o SHA-256
`a8c33451c715568bd934d7844fa33588a1532c04d50b4fe2265b36734e62960b`
i lokalny `liverpool_refresh_uvd.bin` opisany w przyroście 8. Odczyt
przez SFTP potwierdził zgodność obu plików. `UvdStagingProbe=1`
odczytano z klucza `Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0000`
bieżącego zestawu `SYSTEM`; wcześniej tej wartości nie było. Nie
restartowano konsoli. Wynik będzie dostępny po ręcznym rozruchu
LiberNT z tego samego SSD.

Na poprzedniej instalacji kopią sterownika sprzed tego wdrożenia był
`C:\PS4-Tests\UvdBringup\ps4gpu-before-uvd-staging.sys`, identyczna z
`ps4gpu-passive.sys` poniżej. Tej kopii nie ma na czystym obrazie.

Po uruchomieniu czystego obrazu SSD około 21:59 log wykazał kompilację
miniportu z 20:27:27, aktywny GMC/GART i pulpit 1920×1080. Odczyt
`ps4gpu.sys` przez SFTP zgadzał się z SHA-256 powyżej, ale obraz nie
zawierał pliku UVD ani flagi. Log zawierał wyłącznie pasywną migawkę
SRBM, więc próba buforów nie została wykonana.

Na czystej instalacji ponownie wgrano tylko `liverpool_refresh_uvd.bin`
i ustawiono `UvdStagingProbe=1`. SFTP potwierdził sumę firmware, a rejestr
wartość w `ControlSet001`. Nie podmieniono sterownika i nie wykonano
restartu. Następny ręczny rozruch LiberNT ma wykonać próbę. Aby ją
wyłączyć, usunąć flagę lub ustawić `0`; nie trzeba wymieniać miniportu.

## Przyrost 10: połączona próba UVD przy jednym rozruchu

Przy tym samym opt-in sterownik po inicjalizacji GMC/GART sprawdza
sygnaturę i CRC firmware, odczyt payloadu oraz wyzerowanej końcówki
VCPU w VRAM i NOP-y kolejki w GTT. Następnie odczytuje PTE kolejki
z tablicy GART, porównuje flagi i adres z fizyczną stroną jej mapowania
CPU oraz sprawdza zgodność indeksu PTE z adresem MC. Na tej samej
kolejce próba odrzuca zapełnioną kolejkę bez zmiany zawartości ani
wskaźnika, zapisuje i odczytuje pakiet echo przy zawinięciu wskaźnika
programowego, odtwarza NOP-y i zwalnia oba bufory. To odczyt pamięci
przez CPU, nie dowód translacji przez GPU, publikacji `wptr`, wykonania
pakietu, działania firmware ani dekodowania. Log rozróżnia pominięcie
próby, błąd przygotowania, błąd kolejki i pełne przejście.

Wgrano wyłącznie `ps4gpu.sys` z 23:06:38, SHA-256
`bd96849932325045bba67003d737628a6f2d790968117ead4061bd0e7096fc9b`.
Odczyt przez SFTP po podmianie potwierdził sumę, firmware pozostał
niezmieniony, a `RegFlushKey` i `FlushFileBuffers` woluminu `C:`
zakończyły się powodzeniem. Kopia do przywrócenia to
`C:\PS4-Tests\UvdBringup\ps4gpu-before-uvd-ring.sys` (SHA-256
`a8c33451c715568bd934d7844fa33588a1532c04d50b4fe2265b36734e62960b`);
kopia o tej samej sumie jest też w plikach sesji. W razie braku pulpitu
kopię można przywrócić na odłączonym od konsoli SSD.

Po ręcznym rozruchu z tego SSD odczytać `gpu-log` przez SSH: wymagać
nowej daty kompilacji, `UVD staging probe passed` oraz potwierdzenia
uruchomienia scanoutu i testów SDMA, GFX7 i renderowania 3D. Na tym
samym rozruchu uruchomić `vsync` i `gpustats` przez SSH. Punktem
odniesienia sprzed podmiany jest `vsync pass=1` (59,858 Hz) i
`GPU_STATS_RESULT failures=0`; osobna próba GFX3D compute już wtedy
kończyła się błędem `0xc000003e`. Nie wykonywano restartu podczas
wdrożenia.

**Wynik na PS4 Slim, 23:12.** Po ręcznym rozruchu działa kompilacja
z 23:06:38. `UvdStagingProbe=1` przetrwał, a sumy SHA-256 sterownika,
firmware i kopii do przywrócenia są zgodne. Log potwierdził odczyt
payloadu, wyzerowanej końcówki VCPU i kolejki NOP, zgodność PTE
(MC `0xf40877000`, strona 2167), odrzucenie pełnej kolejki, zapis
echo z zawinięciem oraz odtworzenie NOP. Próba zakończyła się wpisem
`UVD staging probe passed: CPU readback verified, buffers released, UVD not started`.
Następnie WDDM wykorzystał zwolniony adres MC kolejki dla własnej
alokacji. Niezatrzymane UVD nie mogłoby bezpiecznie zachować dostępu
do takiej kolejki.

Na tym samym rozruchu przeszły SDMA, GFX7, renderowanie 3D i GFX3D
compute (1024 elementy, 0 błędów). Compute wykonuje się przed próbą UVD;
ten wynik nie wyjaśnia wcześniejszego błędu. Scanout 1920x1080 działał
z MSI i WDDM DMA, VSync przeszedł (59,862 Hz), a `gpustats` zgłosił
0 błędów. Świeża próba `dxdiag /d3d9probe` przeszła, w tym odczyt
znacznika i osobnych składowych RGB.

**INFO_NEEDED:** przed aktywną próbą nadal potrzebna jest granica własności
DMA również po wymuszonym demontażu oraz potwierdzona ścieżka zegarów.
`cik_set_uvd_clocks` w forku Linux jest dla Liverpool/Gladius operacją
pustą: wskazuje proxy SAMU GCK i ostrzega, że bezpośrednia ścieżka
CIK `SMC_IND` może wyłączyć konsolę. Nie używać jej jako obejścia.

## Przyrost 11: wykonanie próbnego echo przez UVD

`Ps4UvdRunLiverpoolRingEcho` to wewnętrzna próba dla już uruchomionego,
wyłącznie posiadanego UVD; nie uruchamia silnika ani nie włącza zegarów.
Przed publikacją weryfikuje aktywny VCPU, odblokowany LMI, pustą
wyrównaną kolejkę i odczyt PTE. Dodatkowo konfiguracja sprzętowa musi
wskazywać tę samą stronę GTT w VMID 0, bez odpytywania `wptr` z pamięci
ani zapisu zwrotnego `rptr`. Rozmiar kolejki ma wykładnik 12 w bajtach;
sprzętowe `rptr` i `wptr` przekazują surowe indeksy DWORD z wyrównaniem
do paczki 64 DWORD. Źródło: `uvd_v5_0_liverpool_start`, funkcje kolejki
Liverpool, `amdgpu_ring_init` i `uvd_5_0_sh_mask.h` (`88f8f4308079`).

CPU tylko odczytuje poprzedni `UVD_CONTEXT_ID`, wybiera inny token
i publikuje nowy `wptr` po barierze oraz flushu HDP. Sukces wymaga
zarówno przejścia `rptr` do końca paczki, jak i zmiany kontekstu na
wybrany token. Niepotwierdzony zapis, utrata MMIO lub limit 10 ms
oczekiwania pozostawia `Ps4UvdDmaDrainRequired`: stan blokuje ponowną
publikację i zwolnienie buforów, ale pozwala podjąć pierwszą próbę
kontrolowanego stopu. Dopiero potwierdzony stop pozwala zwolnić bufory.
Model hosta sprawdza zawinięcie, kolizję tokenu, brak każdego z dwóch
sygnałów z osobna, niepotwierdzony zapis i utratę MMIO.

Pomocnik nie ma jeszcze wywołania w cyklu życia sterownika; konsola
nadal używa kompilacji z pasywną próbą. Referencyjny Linux wybiera
ścieżkę Liverpool także dla `1002:9923`, ale w niej nie przestawia
VCLK/DCLK. To nie potwierdza stanu zegarów po rozruchu LiberNT.
`cik_asic_reset` zwraca sukces bez wykonania pełnego resetu na APU
(`AMD_IS_APU`, w tym `1002:9923`), więc nie zapewnia wyjścia awaryjnego
na wypadek nieudanego zatrzymania UVD.

## Przyrost 12: odczyt rejestrów UVD i blokada zapisu zwrotnego

Do zebrania stanu przed inicjalizacją GMC służy osobny, domyślnie
wyłączony `UvdRegisterProbe=1` (`REG_DWORD` w tym samym kluczu
sterownika co `UvdStagingProbe`). Nie wymaga pliku firmware. Po
potwierdzeniu PCI `1002:9923`, CPUID `0x00710fc0` i rozmiaru BAR5
miniport sprawdza, czy SRBM nie zgłasza zajętości, oczekującego
żądania ani resetu UVD. Dopiero wtedy odczytuje `UVD_STATUS`,
`UVD_VCPU_CNTL`, lokalny reset, bramki i stan CGC/SUVD, stan i
kontrolę LMI oraz kontrolę kolejki. Pierwszy odczyt `0xffffffff`
przerywa próbę bez publikowania częściowej migawki.

W `gpu-log` należy szukać `UVD register snapshot (read only)` albo
`UVD register snapshot unavailable`. Migawka nie zapisuje MMIO, nie
żąda zegarów przez SAMU/SMC i nie uruchamia VCPU. Surowe bity CGC
pomogą ustalić stan zastany, ale odczyt nie potwierdza częstotliwości
VCLK/DCLK ani zatrzymania DMA. Nie używać do tego `mmhalt`: ta opcja
stuba zmienia stan sprzętu. Rejestry i pola pochodzą z
`uvd_5_0_d.h` i `uvd_5_0_sh_mask.h` (fork `88f8f4308079`).

Próbne echo odrzuca teraz `RB_RPTR_WR_EN`, nawet gdy ustawiony jest
również `RB_NO_UPDATE`. Profil diagnostyczny dopuszcza wyłącznie
odczyt `rptr` z MMIO; nie posiada osobnego celu DMA dla zapisu
zwrotnego. Test z `RB_CNTL=0x1100010c` wcześniej publikował `wptr`;
po zmianie odrzuca tę konfigurację jeszcze przed zapisem do kolejki.

Nowej kompilacji nie wgrano na PS4. Udostępnienie aktywnej próby
nadal wymaga pomiaru zegarów i potwierdzenia granicy DMA również na
wypadek nieudanego stopu lub usunięcia adaptera.

## Przyrost 13: komunikat H.264 i liniowy cel NV12

`Ps4UvdGetLiverpoolH264Layout` przyjmuje wymiary kodowane z SPS, przed
kadrowaniem. Wyznacza rozmiar bitstreamu po dopełnieniu zerami do
128 bajtów, DPB z miejscem na 16 referencji i bieżący obraz oraz
układ liniowego celu NV12. Dla widocznych 320×180 z próbek
referencyjnych zakodowanych jako 320×192 krok obu płaszczyzn wynosi
512 bajtów, CbCr zaczyna się na bajcie 98304, a cały cel zajmuje
147456 bajtów. Wyrównania celu (256 bajtów dla kroku, 32 wiersze
dla Y) są założeniami tej próby, nie deklaracją możliwości UVD.

`Ps4UvdBuildLiverpoolH264Decode` składa na CPU komunikat legacy AVC
dla progresywnego Baseline/Main 8-bit 4:2:0, obszar feedback i pakiety
kolejki pośredniej. Do adresu komunikatu dołącza adresy DPB,
bitstreamu, celu NV12 i feedbacku, komendę startu dekodowania oraz
natywny fence Liverpool. Przed zapisaniem wyniku sprawdza pojemność,
wyrównanie, limit 40 bitów i brak nakładania używanych zakresów MC.
Nie mapuje buforów, nie analizuje bitstreamu i nie publikuje `wptr`.
Wywołujący musi wcześniej utworzyć sesję o zgodnej geometrii i DPB,
wypełnić bitstream Annex B wraz z zerowym dopełnieniem i zachować
własność wszystkich buforów do czasu potwierdzonego zakończenia DMA.
W tym przyroście wciąż używano próbnej sesji create/destroy o stałym
rozmiarze; zastępuje ją przyrost 14.

Źródła formatu: [`radeon_uvd.h` i `radeon_uvd.c` w publicznej
rewizji Mesa `a998e49`](https://github.com/notaz/mesa/tree/a998e492594df333834131dbe705b4023ef7e929/src/gallium/drivers/radeon)
oraz walidator legacy H.264 `amdgpu_uvd_cs_msg_decode` i rejestry
`uvd_5_0_d.h` w forku Linux `88f8f4308079`. Model hosta porównuje
cały komunikat Main z wzorcem bajtowym, sprawdza ponowne złożenie
Baseline i odrzucenie błędnych metadanych lub zakresów bez zmiany
wyniku. To sprawdzenie formatu, nie akceptacji przez firmware.

Przez SSH potwierdzono, że na PS4 działa build z 2026-12-05 07:30:59
i próba buforów wciąż przechodzi. Log `UvdRegisterProbe skipped:
opt-in absent` i odczyt rejestru systemowego potwierdzają brak flagi.
Przed kolejnym ręcznym rozruchem do odczytu zegarów wystarczy ustawić
`UvdRegisterProbe=1` dla obecnego sterownika. Nie wgrano kompilacji
z komunikatem H.264 ani nie uruchomiono UVD.

## Pierwszy odczyt rejestrów UVD na PS4

2026-12-05 ustawiono przez SSH `UvdRegisterProbe=1`. Po restarcie
i ręcznym rozruchu LiberNT z SSD flaga pozostała ustawiona, a build
07:30:59 odczytał lokalne rejestry UVD przed inicjalizacją GMC:

```text
SRBM_STATUS=20020040 SRBM_SOFT_RESET=00000000
STATUS=00000000 VCPU_CNTL=0ff20000 SOFT_RESET=0008200c
CGC_GATE=0033f78e CGC_STATUS=dfffffff SUVD_CGC_GATE=00003fff SUVD_CGC_STATUS=00003fff
LMI_CTRL2=003e0130 LMI_STATUS=00003f7f RB_CNTL=0100080c
```

Brak globalnego resetu SRBM nie oznacza gotowości UVD: lokalne bity
resetu VCPU, LMI i LMI UMC były ustawione, podobnie jak
`VCPU_VCLK_RESET_STATUS`. `VCPU_CNTL.CLK_EN` był wyzerowany.
`LMI_CTRL2.STALL_ARB_UMC` był ustawiony, a `LMI_STATUS` zawierał bity
raw clean `0x240` i clean `0x3f`, bez oczekującego zapisu do MC.
To stan zastany, a nie potwierdzenie, że DMA da się zatrzymać po
uruchomieniu. `RB_CNTL` miał `RB_NO_UPDATE=1`, ale `RB_NO_FETCH=0`.

Próba buforów UVD oraz rozruchowe próby SDMA i GFX7 przeszły bez
zmiany sterownika lub firmware. UVD nie uruchomiono. Nadal nie
potwierdzono źródła i częstotliwości VCLK/DCLK ani bezpiecznego
zatrzymania DMA po aktywnej próbie.

## Przyrost 14: sesja H.264 zgodna z obrazem i DPB

`Ps4UvdBuildLiverpoolH264Session` zastępuje próbę 1920×1088.
Komunikat `create` legacy AVC używa uchwytu wywołującego, wymiarów
kodowanych przed kadrowaniem i rozmiaru DPB ze wspólnego kalkulatora.
`decode` korzysta z tego samego opisu sesji i odrzuca obraz ze
zmienionymi wymiarami. `destroy` zachowuje uchwyt sesji, ale nie
przekazuje do firmware geometrii ani DPB. Układ pól `create`/`destroy`
pochodzi z `ruvd_msg` w Mesa `a998e49`; adresowanie IB i fence
pozostaje w natywnym formacie Liverpool.

Wszystkie trzy polecenia sprawdzają pojemność, wyrównanie, adresację
40-bitową i rozłączność zakresów przed zapisem wyniku. DPB jest
rezerwowane na całą sesję, łącznie z `destroy`. Jest to kontrakt
serializacji, nie zarządzanie czasem życia: wywołujący musi utrzymać
ten sam opis sesji i zachować bufory do potwierdzenia zakończenia
DMA. Model hosta sprawdza pełne strony `create` i `destroy`, pakiety
IB/fence, DPB 2357760 bajtów dla 320×192 oraz odrzucenie zmiany
wymiarów i błędnych zakresów bez modyfikowania wyniku.

`INFO_NEEDED`: `uvd_v5_0_liverpool_start` z forka Linux potwierdza
kolejność lokalnych bramek VCPU i resetu, ale nie programuje
VCLK/DCLK przez `cik_set_uvd_clocks` na Liverpool. Migawka z LiberNT
nie rozstrzyga, czy wcześniejszy etap rozruchu ustawił te zegary.
Potrzebny jest pomiar z działającej ścieżki referencyjnej na
`1002:9923` i potwierdzona granica DMA także po nieudanym zatrzymaniu.
Kod sesji działa wyłącznie na CPU; nie dodano wywołania przy starcie
sterownika ani nie zmieniono konsoli.

## Przyrost 15: pierwszy obraz IDR z Annex B w komunikacie UVD

Model hosta `ps4video_uvd_image_test --idr` przyjmuje jeden obraz
Annex B zawierający SPS, PPS i pojedynczy slice IDR. Z nagłówków
odczytuje profil, poziom, geometrię i crop, flagi, QP oraz parametry
POC. Dla IDR z wektorów Baseline/Main obie wartości POC wynoszą
zero, listy referencji są puste, a domyślne macierze skalowania
mają współczynniki 16. Metadane przechodzą przez właściwy
`Ps4UvdBuildLiverpoolH264Decode`, bez ręcznego uzupełniania pól
specyficznych dla próbek.

Wyjście próby na hoście to strona komunikatu (4096 bajtów), po
której następuje sam slice Annex B z prefiksem i dopełnieniem
zerami do 128 bajtów. SPS/PPS i SEI nie trafiają do bitstreamu
tej próby; SPS/PPS służą do przygotowania komunikatu. Oczekiwane
pola porównano z `trace_headers` FFmpeg 4.4.2 i układem legacy AVC
z Mesa `a998e49`. CTest sprawdza oba rzeczywiste IDR (320×192
kodowane, 320×180 widoczne), bajty komunikatu i slice'a oraz
odrzucenie brakującego PPS, uciętego nagłówka, dodatkowego slice'a
i obrazu niebędącego IDR.

To ograniczony tryb próby offline, nie walidator całego strumienia
ani parser w miniportcie. Tryb `--idr` nadal odrzuca wejście
niebędące pojedynczym IDR.

## Przyrost 16: sekwencja H.264 I/P/B i stan DPB offline

`ps4video_uvd_image_test --sequence PLIK BAJTY...` przyjmuje długości
kolejnych jednostek dostępu (`bytes` z manifestu JSON, w kolejności
dekodowania). Dla każdej wypisuje na stdout stronę `decode` (4096 bajtów)
i oryginalny slice Annex B z prefiksem, dopełniony zerami do 128 bajtów.
Długość dopełnionego slice'a jest w polu 22 strony (indeks od zera,
32-bitowe LE); różni się od `padded_bytes` całej jednostki dostępu, gdy
przed slice'em są np. SPS/PPS. Wynik należy odrzucić, jeśli program
zakończy się błędem, nawet gdy zapisał już poprawny początek sekwencji.
Wszystkie obrazy próby używają tego samego uchwytu i zakresu DPB.

Czytnik przyjmuje progresywne obrazy jednoslice'owe z krótkoterminowymi
referencjami. Dla P/B z POC typu 0 wyznacza POC z poprzedniego obrazu
referencyjnego, w tym po zawinięciu LSB. Odczytuje liczebność list,
krótkoterminowe modyfikacje oraz jawne wagi P. Przed aktualizacją DPB
zapisuje w komunikacie listę od najnowszej referencji, jak w
`libavcodec/vaapi_h264.c` FFmpeg 4.4.2. Następnie stosuje przesuwne
okno lub MMCO 1. Referencyjne B aktualizują DPB; niereferencyjne B
nie aktualizują DPB ani poprzedniego referencyjnego POC. Czytnik nie
obsługuje m.in. długoterminowych referencji, innych operacji MMCO,
pól, wielu slice'ów, POC typu 1 ani jawnego ważenia B.

Próba porównuje wszystkie 12 komunikatów `reordered` z `trace_headers`
i stanem DPB FFmpeg 4.4.2 (`-debug mmco`), a także wszystkie 12 obrazów
`intra` i bajty ich slice'ów. Osobna próba nagłówków sprawdza zawijanie
POC, pominięcie niereferencyjnego B i wyrzucenie najstarszej referencji
po zapełnieniu DPB. To potwierdza format wejścia, nie zachowanie
firmware ani dekodowanie sprzętowe. Konsola pozostała bez zmian.

## Referencja Strawberry Linux na Baikal Slim

W [README forka `rmuxnet/linux`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/README.md#showcase)
jest demonstracja Baikal Slim: mpv dekoduje na UVD, a OBS równolegle
koduje na VCE. Zrzut demonstracji pokazuje aktywność UVD przy mpv
oraz H.264 Constrained Baseline, Main i High z `VAEntrypointVLD`
(Mesa 26.0.8, kernel `7.1.7-Strawberry-General-NoLTO+`). Nie
wiąże tego buildu z konkretną rewizją źródeł ani nie pokazuje
odzyskiwania po awarii. Plik `docs/flawless-bootlog.txt` to inne
urządzenie lub rozruch: ten sam identyfikator GPU `1002:9923`, ale
mostek **Belize B0** `104d:90cc` i kernel 7.2.3, bez startu UVD.
Nie jest logiem demonstracji Baikala.

**Ścieżka startu.** [Pierwotna zmiana `2afcb8c2299b`](https://gitlab.com/rmuxnet/linux/-/commit/2afcb8c2299b)
włącza UVD 5.0 dla tej rewizji Liverpool. W 7.3.4 (`88f8f4308079`)
predykat współdzielony z VCE akceptuje `1002:9923` i CPUID
`0x00710fc0`. Firmware `liverpool_refresh_uvd.bin` z tej rewizji ma
tę samą sumę SHA-256 co zewnętrzny plik próby LiberNT.
[`uvd_v5_0_liverpool_start`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/uvd_v5_0.c#L321)
otwiera lokalne bramki CGC/SUVD, ustawia `VCPU_CNTL.CLK_EN`,
programuje okna mikrokodu, trzy rejestry adresowania UDEC z
`GB_ADDR_CONFIG` (`0x12011003` dla Liverpool w tej rewizji)
i kolejkę GTT w VMID 0. Po zwolnieniu resetu czeka na `UVD_STATUS & 2`.
Domyślna kolejka ma 4 KiB, paczki są wyrównane do 64 DWORD.
Test kolejki oczekuje zmiany `UVD_CONTEXT_ID`; odrębny test IB
czeka na fence `create` i `destroy`.

**Zegary.** [`cik_set_uvd_clocks`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/cik.c#L1841)
na Liverpool zwraca sukces bez ustawienia VCLK/DCLK, więc wartości
przekazywane przez wspólny kod UVD nie są zmierzonymi częstotliwościami.
PS4-owy kod SAMU GCK ustawia SCLK i VID na Baikalu, ale ścieżka
startu UVD nie wysyła przez niego poleceń VCLK/DCLK. Linux daje
zatem referencję startu **bez programowania dzielników w sterowniku**,
nie dowód, że handoff LiberNT pozostawia identyczne warunki. Nie
używać desktopowej ścieżki `SMC_IND` do ustawiania tych zegarów.

**Dwie różnice istotne dla bezpieczeństwa DMA.** Linux uruchamia
kolejkę z `RB_CNTL=0x1100010c` dla domyślnego rozmiaru: ustawia
zarówno `RB_NO_UPDATE`, jak i `RB_RPTR_WR_EN`. Obecna próba LiberNT
celowo odrzuca `RB_RPTR_WR_EN`, bo nie posiada osobnego celu DMA
dla zapisu `rptr`. Nie kopiować wartości wprost ani nie zakładać
dominacji jednego bitu. Prawidłowy stop Liverpool blokuje fetch i
arbitraż UMC, potwierdza `LMI_STATUS & 0x240` przed lokalnym resetem
i `& 0x3f` po nim. Nie ma natomiast gwarantowanego wyjścia awaryjnego:
na timeout Liverpool zwraca błąd bez ustawienia `native_stop_failed`;
[`amdgpu_ip_block_hw_fini`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c#L2837)
tylko loguje błąd, a demontaż idzie dalej do wyłączenia GART
i zwolnienia mapowań. `cik_asic_reset` nie wykonuje pełnego resetu
APU. Wyłączenie bus mastering i oczekiwanie na PCIe Transactions
Pending następują w `amdgpu_pci_remove` już po `unload_kms`; nie
dowodzą odcięcia wewnętrznego DMA UVD. Kod nie pokazuje osobnego
odcięcia UVD przez hostowy IOMMU: zwykłe `amd_iommu_detect` pomija
Baikal, a zachowanie zastanego stanu dla remapowania IRQ nie
potwierdza osobnej domeny DMA dla UVD.

## Przyrost 17: pasywne migawki UVD przed i po inicjalizacji GPU

`UvdRegisterProbe=1` w nowej kompilacji miniportu daje dwie fazy:
`handoff` po zmapowaniu BAR5, przed inicjalizacją DCE/GMC, oraz
`post-hw-init` po udanym powrocie z `Ps4HwInit`, przed próbą buforów
UVD i startem prezentacji WDDM. Próba nadal odrzuca niepotwierdzoną
tożsamość układu, aktywny lub resetowany UVD według SRBM oraz
odczyt `0xffffffff`. Nie zapisuje rejestrów.

W `gpu-log` obie fazy zawierają `UVD register snapshot (read only)`
ze stanem SRBM, VCPU, CGC/SUVD i LMI oraz `UVD ring snapshot (read only)`
z `RB_CNTL`, `IB_VMID`, `RB_VMID`, bazą kolejki, `RPTR` i `WPTR`.
Wiersz `UVD address snapshot (read only)` zestawia sprzętowy
`GB_ADDR_CONFIG` z trzema rejestrami `UDEC_*ADDR_CONFIG`.
Rejestry pochodzą z `uvd_5_0_d.h` i `gfx_7_2_d.h`; ścieżka Liverpool
w Strawberry Linux 7.3.4 ustawia te trzy rejestry UDEC z konfiguracji
GFX podczas startu UVD. Odczyty pozwalają sprawdzić, co zmienia
inicjalizacja grafiki i co pozostaje do ustawienia dla UVD, ale nie
potwierdzają własności zastanej kolejki ani zegarów VCLK/DCLK.

Na działającej PS4 kompilacja z 11:42:05 udostępnia jeszcze tylko
starą migawkę: VCPU pozostaje w resecie z `CLK_EN=0`; log geometrii
GFX7 podaje konfigurację `0x12011003`, zgodną z Linuksem. Nowego
miniportu nie wdrożono i nie uruchamiano UVD.

## Pomiar sprzętowy na Strawberry Linux (2026-12-07)

Przez SSH potwierdzono na tej samej PS4 GPU `1002:9923`, Baikal
(`104d:90d7` ACPI, `104d:90db` PCIe glue), rodzinę/model/stepping CPU
22/28/0 (`0x00710fc0`) oraz
`7.3.4-Strawberry-General-FullLTO+` z `amdgpu.dc=0`.
Log startu podaje `UVD initialized successfully`. Zapytanie DRM
potwierdza UVD 5.0, jedną dostępną kolejkę (`0x1`) i wyrównanie IB:
256 bajtów dla adresu, 64 bajty dla długości. Obecne bufory IB LiberNT
mają odpowiednio 64 bajty (`create`/`destroy`) i 128 bajtów (`decode`).

FFmpeg 9.1 i Mesa radeonsi 26.0.8 zdekodowały przez VA-API po 12
klatek H.264 (318×238, 30 kl./s, pojedynczy slice): Constrained
Baseline I/P i Main I/P/B. Wejście: `testsrc2`, `libx264`, `yuv420p`,
`-g 12`, `-bf 0` (Baseline) lub `-bf 2` (Main) i
`-x264-params b-adapt=0:scenecut=0:ref=3:slices=1`.
Wymuszono powierzchnie `vaapi` oraz
`hwdownload,format=nv12`; dla każdego strumienia SHA-256 pełnego NV12
zgadzało się z niezależnym przebiegiem FFmpeg na CPU:

| Profil | SHA-256 NV12 (VA-API i CPU) |
|---|---|
| Constrained Baseline | `489e9c378adc55503a0e56a3e3ecf718c041ee3f84c5283d97b1279b13448873` |
| Main | `41b1d18261e3bfe33f848ae4c94d1f250036a004cc0422c9b62e5193b3b51800` |

W osobnej próbie Main 640×360 licznik `drm-engine-dec` procesu FFmpeg
wzrósł z 57,1 do 219,1 ms. To potwierdza pracę UVD na tej konsoli;
nie jest pomiarem przepustowości ani testem LiberNT.

Test powtórzono na wektorach `intra` i `reordered` (320×180,
po 12 klatek) z generatora LiberNT. Tymczasowa kopia generatora
użyła `-fps_mode passthrough` zamiast `-vsync 0`, usuniętego
w FFmpeg 9.1. We wszystkich sześciu uruchomieniach VA-API `cmp`
potwierdził identyczny NV12. SHA-256: `intra`
`7a619178436028abed2eaf00f16aa668cfe8f852f5ceda94672c9ebd07cea242`,
`reordered`
`99dac2a35aa66a75b3c7c39845f370367596b5704ece7be2742a1b6650a437ab`.
FFmpeg odrzucił niekompletny Annex B na etapie parsowania i następne
dwie sesje przeszły; nie jest to wymuszona awaria firmware.

**Stan po starcie.** Odczyt 32-bitowy z BAR5 mapowanego tylko do
odczytu na włączonym urządzeniu w D0, po zakończeniu sesji:

```text
SRBM_STATUS=20000040 SRBM_SOFT_RESET=00000000
STATUS=00000002 VCPU_CNTL=1ff20200 SOFT_RESET=00000000
CGC_GATE=0033f78e CGC_STATUS=5fe02e00 SUVD_CGC_GATE=00003fff SUVD_CGC_STATUS=00000000
LMI_CTRL2=003e0030 LMI_STATUS=00003f7f
RB_CNTL=1100010c IB_VMID=00000000 RB_VMID=00000000
RB_BASE_HI=00000000 RB_BASE_LO=00257000 RPTR=000000c0 WPTR=000000c0
GB_ADDR_CONFIG=10000000
UDEC_ADDR_CONFIG=12011003 UDEC_DB_ADDR_CONFIG=12011003 UDEC_DBW_ADDR_CONFIG=12011003
```

Surowy `GB_ADDR_CONFIG=0x10000000` różni się od konfiguracji
`0x12011003`, którą Linux przekazuje UDEC. Odczyt przez publiczny
interfejs CIK zwraca konfigurację sterownika, nie wartość MMIO.
Nie stosować zgodności surowego `GB_ADDR_CONFIG` jako warunku
startu UVD. Zbieżność wskaźników kolejki nie dowodzi odcięcia DMA.

**Identyfikacja rozruchu.** GNU Build ID kernela:
`c937a8400354530e3823011185f7be8eb1aed8d3`; ACPI IVRS zgłasza
`F0F / PS4KEXEC / 20161225`, co nie identyfikuje rewizji loadera.
Kernel zawiera `liverpool_refresh_uvd.bin` według `CONFIG_EXTRA_FIRMWARE`.
DRM zwrócił `0x015c2b00` (wersja 1.92, rodzina 43), czyli to samo
oznaczenie, które Linux wyprowadza z lokalnego nagłówka `0x01005c2b`.
Obraz `bzImage` z partycji startowej USB ma ten sam GNU Build ID
co działający kernel. W rozpakowanym obrazie znaleziono jeden nagłówek
tej wersji firmware, sprawdzono rozmiar 314168 bajtów i CRC32
ładunku. SHA-256 całego pliku to
`4bd10a178743a3342ff5037d3bcfa9ef9ae1d3407225bbbf61f8da4c41dc56c2`,
czyli dokładnie tyle co dla zewnętrznego pliku próby LiberNT.
`CONFIG_DEBUG_FS` jest wyłączone. Migawka sprzed startu UVD wymaga
osobnego uruchomienia z pomiarem w ścieżce inicjalizacji.
Nie wymuszano resetu ani zatrzymania DMA. Dla GPU nie ma powiązania
IOMMU w sysfs. PCIe zgłasza `FLReset-`, a Linux udostępnia jedynie
`reset_method=pm`; obecność resetu przez zmianę stanu zasilania PCI
nie dowodzi odcięcia wewnętrznego DMA UVD po utracie MMIO.

### Diagnostyczny rozruch Linuksa

W lokalnych źródłach Strawberry `amdgpu.ps4_uvd_probe=1` włącza
odczyt BAR5 wyłącznie na natywnym Liverpool `1002:9923`. Domyślnie
próba jest wyłączona. `early-init` to odczyt podczas wczesnej
inicjalizacji bloku UVD przez amdgpu, nie z samego loadera.
`pre-start` wypada przed pierwszym zapisem w ścieżce startu
Liverpool, `started` po zwolnieniu kolejki. Log obejmuje też SHA-256
pliku zwróconego przez loader firmware, wynik istniejących prób
kolejki i IB `create`/`destroy`, oraz odczyty LMI z istniejącej próby
zatrzymywania, jeśli sterownik do niej dojdzie.
Próba nie wysyła dodatkowych poleceń GPU ani nie wymusza stopu.

Gotowy zestaw diagnostyczny jest na Linuksie w
`/var/tmp/ps4-uvd-diagnostic.RUX1mU/`: `bzImage`
(`7.3.4-Strawberry-uvd-probe`, gzip, wbudowany sterownik MTS),
`bootargs.txt` i `initramfs.cpio.gz`. Nie zastępuje działającego
zestawu na FAT32. Kernel diagnostyczny nie zawiera firmware
Liverpool. Testowy initramfs zachowuje istniejący `/init` i dodaje
10 plików Liverpool pobranych z obrazu tej konsoli do
`lib/firmware/amdgpu/`. Zestaw przygotowano do osobnego rozruchu
loaderem PS4; nie potwierdzono jeszcze jego rozruchu na sprzęcie.
Po uruchomieniu z `amdgpu.dc=0 amdgpu.ps4_uvd_probe=1` zebrać przez SSH
`dmesg | grep -F 'PS4 UVD probe'` oraz powtórzyć test VA-API.
Odczyty przy normalnym stopie nie zastępują dowodu odcięcia DMA
przy timeout lub utracie MMIO.

### Wynik rozruchu kernela diagnostycznego

Po restarcie przez SSH potwierdzono `7.3.4-Strawberry-uvd-probe`,
`amdgpu.ps4_uvd_probe=1` i Baikal `104d:90db`. Kernel potwierdził
SHA-256 załadowanego firmware zgodne z plikiem LiberNT.

| Rejestr | `early-init` | `pre-start` | `started` |
|---|---|---|---|
| `SRBM_STATUS` | `20020040` | `20000040` | `20000040` |
| `STATUS` | `00000000` | `00000000` | `00000002` |
| `VCPU_CNTL` | `0ff20000` | `0ff20000` | `0ff20200` |
| `SOFT_RESET` | `0008200c` | `0008200c` | `00000000` |
| `CGC_STATUS` / `SUVD_CGC_STATUS` | `dfffffff` / `00003fff` | `5fe02e00` / `00000000` | `5fe02e00` / `00000000` |
| `LMI_CTRL2` / `LMI_STATUS` | `003e0130` / `00003f7f` | `003e0130` / `00003f7f` | `003e0030` / `00003f7f` |
| `RB_CNTL` / `IB_VMID` / `RB_VMID` | `0100080c` / `e` / `e` | `0100080c` / `e` / `e` | `1100010c` / `0` / `0` |
| `GB_ADDR_CONFIG` | `00000000` | `10000000` | `10000000` |
| Wszystkie trzy `UDEC_*ADDR_CONFIG` | `02011002` | `02011002` | `12011003` |

`SRBM_SOFT_RESET` był zerowy, a `CGC_GATE` i `SUVD_CGC_GATE`
wynosiły odpowiednio `0033f78e` i `00003fff` we wszystkich fazach.
Zastana baza kolejki `0x3001e0000` zmieniła się na `0x257000`;
oba wskaźniki były zerowe we wszystkich trzech migawkach.
Wszystkie pola zmierzone wcześniej w LiberNT przy `handoff`
zgadzają się z linuksowym `early-init`. Zmiany CGC pojawiły się
jeszcze przed lokalnym startem VCPU; należy porównać je z brakującą
migawką `post-hw-init` w LiberNT.

`UVD initialized successfully` oznacza, że test echa kolejki
przeszedł. W tej kompilacji dedykowany log wyniku echa był błędnie
w gałęzi Gladius; przeniesiono go do właściwej ścieżki w źródłach.
Kod PS4 ogranicza startowe testy IB do pierwszej kolejki, więc
nie ma osobnego wyniku automatycznej próby `create`/`destroy` UVD.
Natomiast wszystkie sześć sesji VA-API (72 klatki) na kernelu
diagnostycznym ponownie dało NV12 identyczne z CPU. Log rozruchu ma
osobne błędy klienta `SAM` w VMID 15 i treningu łącza DP; nie są
dowodem błędu UVD. Nie wykonywano stopu ani resetu GPU.

### Porównanie następnego rozruchu LiberNT

Zachowano pełny log odniesienia `ps4-linux-uvd-boot.log` oraz
`libernt-uvd-passive/ps4gpu.sys` z manifestem SHA-256 w artefaktach
sesji. Sterownik tylko odczytuje rejestry UVD w tej próbie.
Przed podmianą użyć nośnika testowego, zachować aktualny miniport
i sprawdzić flagę `UvdRegisterProbe=1`. Aktywnego nośnika Linuksa
ani wewnętrznego dysku Orbis nie należy używać do tego wdrożenia.

Po rozruchu LiberNT zapisać `gpu-log` przez SSH. Porównanie obu
faz z jednego rozruchu z referencją z PS4:

```sh
python3 sources/libernt-ps4/submodules/host-tests/ps4video/compare_uvd_boot.py \
  ps4-linux-uvd-boot.log libernt-gpu.log
```

Skrypt odrzuca niepełne migawki i powtórzone pola, zamiast łączyć
dane z różnych rozruchów. Zestawia `handoff` z `early-init`,
oraz `post-hw-init` z `pre-start`. `started` pozostaje punktem
odniesienia po uruchomieniu UVD w Linuksie. Różnice, zwłaszcza w
surowym `GB_ADDR_CONFIG` lub w zastanych adresach kolejki, nie są
same w sobie kryterium dopuszczenia do startu.

### Wynik pasywnego rozruchu LiberNT (2026-12-07)

Zebrano `gpu-log` przez SSH z miniportu z sygnaturą kompilacji
`Dec 6 2026 00:48:50`. `handoff` zgadza się z linuksowym
`early-init` we wszystkich 22 polach. `post-hw-init` zgadza się
z `pre-start` w 20 z 22:

| Rejestr | LiberNT `post-hw-init` | Linux `pre-start` |
|---|---|---|
| `CGC_STATUS` | `dfffffff` | `5fe02e00` |
| `SUVD_CGC_STATUS` | `00003fff` | `00000000` |

Konfiguracja obu bramek (`CGC_GATE`, `SUVD_CGC_GATE`), SRBM,
reset VCPU/LMI, wyłączony bit `VCPU_CNTL.CLK_EN`, rejestry kolejki
i adresowanie są zgodne przed lokalnym startem UVD. Surowy
`GB_ADDR_CONFIG` na obu systemach zmienia się z `0` na `0x10000000`;
wszystkie trzy UDEC nadal mają `0x02011002`. Log geometrii GFX7
`0x12011003` opisuje konfigurację sterownika, nie ten surowy odczyt.
Różnica dwóch rejestrów stanu nie ustala częstotliwości zegarów ani
przyczyny zmiany; nie należy zapisywać do nich wartości z Linuksa.

Przeszły próby CPU: odczyt firmware z VRAM, wpis GART, zawinięcie
kolejki i odtworzenie NOP; bufory zwolniono bez startu UVD.
Próba telemetrii WDDM zwróciła `failures=0`. Pełne dane są w
`libernt-uvd-passive/gpu.log` i `comparison.txt` w artefaktach sesji.
Nie udowodniono odcięcia DMA po timeout, utracie MMIO lub usunięciu
adaptera; próba sprzętowego startu pozostaje zablokowana.

## Przyrost 18: obraz rejestrów adresowania przed startem UVD

`UvdStagingProbe=1` przygotowuje i loguje statyczny zestaw rejestrów
na podstawie właściciela buforów, ale **nie zapisuje go do BAR5**.
Trzy rejestry UDEC dostają zweryfikowaną geometrię GFX7 (`0x12011003`),
nie surowy odczyt `GB_ADDR_CONFIG` (`0x10000000`). Obraz zawiera adresy
MC VRAM i GTT, trzy okna VCPU, VMID 0 oraz wyzerowane wskaźniki
kolejki. Przed jego złożeniem sterownik sprawdza zakres VCPU i wpis
GART kolejki. Nazwy i położenie pól pochodzą z `uvd_5_0_{d,sh_mask}.h`,
a układ okien i geometria z `uvd_v5_0_liverpool_start` (`88f8f4308079`).

Wartość `RB_CNTL=0x0101010c` opisuje kolejkę z zablokowanym pobieraniem,
bez odpytywania `wptr` i bez zapisu zwrotnego `rptr`. Nie jest to
potwierdzona konfiguracja działającej kolejki. Zestaw nie zwalnia
resetu, nie włącza zegarów ani DMA i nie stanowi pełnej sekwencji startu.
Próba hosta porównuje wszystkie wpisy, sprawdza odrzucenie surowej
geometrii, uzbrojonych buforów i błędnych mapowań, bez dostępu do MMIO.

### Kandydat odcięcia DMA: reset PCI PM

Odczyt przez SSH z działającego LiberNT dał poprawne sumy kontrolne
tablic `SIE / ORBIS`: DSDT (396 B), FADT (244 B) i XSDT (5 wpisów).
W udostępnionej DSDT nie ma nazw `_PR3`, `_PS3`, `_RST` ani `_PRR`;
FADT nie ma flagi `RESET_REG_SUP`. To nie wyklucza metod w innych
tablicach ani sterowania przez EMC.

W Strawberry Linux `drivers/pci/pci.c:pci_pm_reset` wykonuje przejście
`D0 → D3hot → D0`, nie odcięcie zasilania w D3cold. Sukces oznacza
powrót funkcji PCI do gotowości, nie osobne potwierdzenie, że UVD
przestał wykonywać wewnętrzne DMA.

Po rozruchu `7.3.4-Strawberry-uvd-probe` potwierdzono `0000:00:01.0`
jako zintegrowaną funkcję root complex bez nadrzędnego mostka PCIe,
`NoSoftRst-`, `FLReset-`, `reset_method=pm` i brak `iommu_group`
oraz `firmware_node` dla GPU. Zdekodowane DSDT/SSDT nie udostępniają
metody resetu ani zasobu zasilania dla GPU; jedyna SSDT dotyczy CPU.
IVRS obejmuje `00:14.0–00:14.7`, nie GPU `00:01.0`.

Po zatrzymaniu SDDM, bez odpinania `amdgpu` i przy pustej kolejce
wykonano jeden reset przez `0000:00:01.0/reset`. Reset zwrócił sukces,
GPU wrócił do D0, a **wszystkie 12 odczytanych rejestrów UVD zachowało
stan sprzed resetu**: m.in. `VCPU_CONTROL=0x0ff20200`, `STATUS=0x2`,
bazy VCPU i kolejki oraz `RPTR=WPTR=0x80`. Następne dekodowanie VA-API
12 klatek Main I/P/B, bez przeładowania `amdgpu`, dało NV12 identyczne
z CPU (SHA-256 `41b1d18261e3bfe33f848ae4c94d1f250036a004cc0422c9b62e5193b3b51800`).
Przywrócono SDDM. Ślady zapisano w artefaktach sesji
`baikal-strawberry-pm*.txt` i `baikal-strawberry-after-pm-decode.txt`.

Ta próba nie wykazała trwałego resetu ani odcięcia UVD przez `pm`.
Nie mierzyła DMA w trakcie D3hot ani przy awarii z pracą w toku.
Nie przyjmować `pm` za barierę umożliwiającą zwolnienie pamięci;
aktywny start w LiberNT nadal wymaga niezależnego mechanizmu.

### Alternatywny dostęp do UVD przez BAR4

BAR4 funkcji `1002:9923` udostępnia 32-bitowe `MM_INDEX` i `MM_DATA`
pod offsetami 0 i 4. Indeks jest offsetem rejestru w bajtach, nie w
DWORD. Na Baikalu odczyty SRBM, VCPU i kolejki przez BAR4 zgadzały
się z BAR5. Następnie pozostawiono PCI I/O i bus mastering włączone,
ale wyłączono dekodowanie pamięci (`PCI_COMMAND 0x0407 → 0x0405`):
BAR4 nadal zwracał te same wartości.

Na działającym Strawberry Linux, po zatrzymaniu SDDM i przy pustej
kolejce, wykonano całą sekwencję stopu z wyłączonym BAR5. Oba odczyty
LMI przed i po lokalnym resecie wyniosły `0x00003f7f`. Po przywróceniu
dekodowania pamięci potwierdzono wyłączenie zegara VCPU, blokadę
pobierania z kolejki i `STATUS=0`. Nie zwalniano mapowań ani pamięci
sterownika w trakcie pomiaru.

Pierwsze wznowienie dekodowania po tym stopie uruchomiło ponownie
lokalną sekwencję startu w amdgpu, ale doprowadziło do timeoutu
kolejki (`signaled seq=15`, `emitted seq=17`, automatyczne odzyskiwanie
wyłączone). Wstrzymano wszystkie wątki FFmpeg bez zamykania uchwytu
DRM; nie odpinano sterownika ani nie zwalniano jego mapowań. Przed
drugim stopem kolejka zgłaszała `RPTR=0x60`, `WPTR=0xc0`,
`STATUS=0x7`, `SRBM_STATUS=0x20080040`. Przez BAR4 przy `MSE=0`
odczytano `LMI_STATUS=0x00003ff9` przed resetem i `0x00003f7f`
po resecie; oba wymagane warunki opróżnienia były spełnione.
Ponownie potwierdzono blokadę pobierania, wyłączony zegar VCPU
i `STATUS=0`. To wynik po rzeczywistym timeout kolejki, nie po
timeout fizycznego opróżniania LMI ani pomiar spóźnionych zapisów.
Ślady są w `baikal-strawberry-bar4-{stop,pending}.txt`.

`Ps4UvdQuiesceLiverpoolViaIo` korzysta z tej samej sekwencji stopu
co BAR5. Sprawdza wybór rejestru przed zapisem i przywraca poprzedni
indeks pod blokadą wspólną z innymi pośrednimi dostępami GMC. Nie
trzyma blokady podczas oczekiwania na LMI. Wywołujący musi zachować
mapowania DMA i wykluczyć nowe zgłoszenia UVD. Nadal brak dowodu
na zatrzymanie po timeout LMI lub przy niedostępnych obu BAR-ach.
Udany stop bezczynnej kolejki nie potwierdza takiego przypadku;
miniport nie uruchamia UVD i nie wywołuje tej ścieżki przy demontażu.
`UvdRegisterProbe=1` pozwala zweryfikować dostęp przez BAR4 w LiberNT:
miniport kojarzy I/O BAR4 z dopasowanym zasobem portów PnP i loguje
porównanie odczytów SRBM z BAR5. Próba nie zmienia `PCI_COMMAND` i nie
zapisuje danych do rejestrów UVD.

Miniport z próbą BAR4 skopiowano na testowy LiberNT przez SFTP;
odczyt z `System32\drivers\ps4gpu.sys` po podmianie zwrócił SHA-256
`4234f0c48c47115ac2b012f4d733c41efc360d32242fa35980320181e727a3b4`.
Poprzednia kopia jest w `C:\PS4-Tests\ps4gpu-before-bar4.sys`.
Po ręcznym rozruchu `gpu-log` powinien zgłosić `UVD BAR4 snapshot`
dla `handoff` i `post-hw-init`. Samo wgranie pliku nie potwierdza,
że nowy miniport został załadowany ani że port jest dostępny.

Po ręcznym rozruchu LiberNT załadował kompilację
`Dec 7 2026 12:34:23`. BAR4 został rozpoznany jako port `0x6000`.
Po inicjalizacji GPU oba odczyty zwróciły `SRBM_STATUS=0x20000040`
i `SRBM_SOFT_RESET=0`. W `handoff` dwa niesynchroniczne odczyty
`SRBM_STATUS` różniły się (`0x20020040` przez BAR5 i `0x20020a40`
przez BAR4), ale nie różnił się rejestr resetu. Potwierdza to dostęp
do BAR4 z LiberNT po inicjalizacji, nie zatrzymanie sprzętu w LiberNT.
Próba przygotowania buforów, D3D9 i telemetria GPU przeszły; UVD
nie uruchomiono. Pełny `libernt-bar4-current.log` zachowano w sesji.

### Przygotowanie bufora poleceń H.264 w GTT

`Ps4UvdStageLiverpoolH264Decode` składa obraz jednego polecenia w
mapowaniu GTT dostarczonym przez wywołującego. Wspólna alokacja
zawiera stronę wiadomości, 2048 B informacji zwrotnej, wyrównane IB,
wyzerowany fence i od offsetu 8192 B dane slice Annex B z zerowym
dopełnieniem do 128 B. Adresy MC w pakietach są wyprowadzane z
tej samej alokacji. DPB i cel NV12 pozostają osobnymi zakresami.
Próba hosta sprawdza dokładne adresy, dopełnienie, fence i brak
zapisu do bufora po błędzie rozmiaru lub nakładania zakresów.

Pomocnik nie publikuje `wptr` ani nie przejmuje odpowiedzialności
za mapowania. Przed zgłoszeniem pracy wywołujący musi zachować
bufory i zapewnić widoczność zapisów dla UVD; po błędzie obowiązuje
potwierdzenie zatrzymania DMA przed ich zwolnieniem.

### Transport pojedynczego polecenia H.264

`Ps4UvdSubmitLiverpoolH264Decode` korzysta ze wspólnej ścieżki
publikacji z próbą echo. Wymaga uruchomionego VCPU, pustej kolejki,
VMID 0 dla kolejki i IB oraz potwierdzonych wpisów GART wszystkich
stron bufora poleceń. Publikuje `wptr` po barierze i flush HDP,
a pracę uznaje za zakończoną dopiero po odczytaniu właściwego fence
w GTT i dojściu `rptr` do opublikowanego wskaźnika. Błąd lub
przekroczenie czasu po publikacji pozostawia `Ps4UvdDmaDrainRequired`.
Czekanie na fence używa jednosekundowego limitu czasu monotonicznego,
nie licznika uśpień, które planista może zaokrąglać do pełnego ticka.

Model hosta sprawdza zawinięcie kolejki, oba niezależne warunki
ukończenia, niezgodny fence mimo dojścia `rptr`, błędny wpis GART,
brak potwierdzenia `wptr` i utratę
MMIO. `Ps4UvdSubmitLiverpoolH264Session` używa tego samego fence
do `create` i `destroy`. Dekodowanie wymaga sesji otwartej dla tego
samego właściciela kolejki, tej samej generacji UVD oraz alokacji
DPB i celu w aperturze VRAM. Ponowne użycie adresu struktury
właściciela po starcie nie przywraca starej sesji firmware.
Właściciel kolejki dopuszcza jedną aktywną sesję. Odrzuca drugie
`create` oraz dekodowanie z kopią deskryptora; wynik `destroy`
zwalnia to miejsce tylko po potwierdzeniu transportu.
Transport odrzuca nakładające się pełne zakresy tych alokacji i GTT
przed opublikowaniem wskaźnika. Wywołujący nadal odpowiada za
utrzymanie własności alokacji i mapowań. Niepotwierdzona operacja `create` lub
`destroy` blokuje ponowne użycie sesji. W lokalnej kompilacji samo
potwierdzenie transportu nie wystarcza dla `decode`: dla wersji
firmware `0x01005c2b` wymagane są oczekiwany nagłówek, numer
zgłoszenia, zerowy wynik i jeden obraz w raporcie. Brak raportu,
niezgodny numer albo błąd pozostawiają `Ps4UvdDmaDrainRequired`.
Poprawność pikseli weryfikuje osobno próba NV12.

### Diagnostyczna sekwencja startowa

`Ps4UvdStartLiverpool` stosuje obraz rejestrów przy zablokowanym
pobieraniu poleceń. Przed zwolnieniem resetu VCPU wykonuje flush HDP,
a pobieranie włącza dopiero po potwierdzeniu gotowości firmware.
Po zwolnieniu resetu obowiązuje ten sam limit oczekiwania co dla fence.
Jeżeli od pierwszej próby zapisu wystąpi błąd, właściciel pozostaje
w `Ps4UvdDmaDrainRequired`. Model hosta obejmuje zajęty silnik,
odrzucony zapis resetu, brak gotowości firmware i udany start.

Jednorazowa próba `UvdEchoProbeOnce=1` w kluczu sterownika usuwa
i zapisuje na dysku opt-in przed dotknięciem UVD. Po potwierdzeniu
BAR4 wykonuje start, echo i zatrzymanie przez BAR4. Jeżeli nie
potwierdzi zatrzymania DMA, wywołuje bugcheck przed zwolnieniem
buforów lub powrotem do procedury adaptera. Próbę należy wykonywać
na obrazie testowym, z wyłączonym zrzutem awaryjnym i automatycznym
restartem, a po takim zatrzymaniu całkowicie wyłączyć konsolę
przed ponownym rozruchem. To nie jest mechanizm odzyskiwania DMA
dla pracy z aplikacjami.

Nowsza lokalna kompilacja dodatkowo odmawia uruchomienia próby,
jeżeli zapisane `CrashDumpEnabled` lub `AutoReboot` nie są zerami.
Nie zastępuje to rozruchu obrazu testowego z tymi ustawieniami.

`UvdIdrProbeOnce=1` uruchamia tę samą ścieżkę i tylko po udanym
echo wykonuje `create → decode → destroy` dla wbudowanej klatki
Baseline 320×180 (320×192 przed kadrowaniem). Zapisuje pierwsze
DWORD-y feedbacku i sprawdza każdy z 86 400 widocznych bajtów NV12
przed zwolnieniem własnych alokacji. Host potwierdza parametry
klatki z jej SPS/PPS i porównuje wzorzec pikseli z niezależnym
dekoderem FFmpeg. Próba nie rejestruje profilu DXVA i nie dowodzi
działania klatek P/B ani odzyskiwania DMA w produkcji.

**PS4 Slim, 2026-12-07:** start, echo, `create`, `decode` i
`destroy` zakończyły się powodzeniem w LiberNT. Klatka IDR
pasowała do wzorca we wszystkich 86 400 widocznych bajtach NV12.
Pierwsze słowa feedbacku: `00000800 00000001 00000000 00000001`.
Zatrzymanie przez BAR4 zostało potwierdzone, a telemetria GPU
zgłosiła zero błędów po próbie.

`UvdIpbbProbeOnce=1` sprawdza cztery klatki Main w jednej sesji
(`I, P, B, B` w kolejności dekodowania, POC `0, 6, 2, 4`).
Przed każdą klatką nadpisuje cel wzorcem diagnostycznym, by nie
zaliczyć ponownego odczytu poprzedniej klatki. Test hosta potwierdza
parametry DPB i wszystkie cztery klatki względem FFmpeg.
**PS4 Slim, 2026-12-07:** cztery obrazy z jednej sesji były zgodne
ze wzorcem we wszystkich 345 600 widocznych bajtach NV12. Firmware
odesłało raporty `00000800 <numer 1–4> 00000000 00000001`.
Potwierdzono `destroy`, stop przez BAR4 i dalsze działanie
telemetrii GPU. Klatki testowe mają ten sam widoczny obraz;
próba nie zastępuje walidacji zmiennych scen i dekodowania w DXVA.

Nowsza lokalna kompilacja zapisuje `UvdProbeLastStage` jako `REG_DWORD`
w kluczu sterownika i opróżnia dane rejestru przed etapami próby:
`1` start, `2` echo, `3` create, `0x10–0x13` kolejne obrazy,
`4` destroy i `5` stop po pomyślnej pracy. `0x100` oznacza
potwierdzone powodzenie, a `0x200` błąd ze zweryfikowanym
zatrzymaniem (lub błąd przed aktywacją DMA). Jeśli stop jest
niepotwierdzony, sterownik nie próbuje zapisywać wyniku końcowego.
Odczyt tego pola po rozruchu nie wymaga ponownego uzbrajania próby.

`UvdRestartProbeOnce=1` wykonuje dwa testy IPBB w tym samym
uruchomieniu LiberNT. Drugi test wymaga powodzenia pierwszego,
potwierdzonego stopu przez BAR4 i zwolnienia jego buforów. Kody
etapów drugiego cyklu mają dodatkowo ustawiony bit `0x10000`.
Pierwszy cykl zachowuje sprawdzony wzorzec czerwono-niebieski.
W drugim cyklu aktualny kod oczekuje czterech różnych poziomów
jasności: `44, 86, 58, 72` w kolejności dekodowania i
`44, 58, 72, 86` w kolejności wyświetlania. Próba porównuje
każdy widoczny bajt NV12, a test hostowy odtwarza deskryptory
z Annex B i porównuje klatki z dekoderem FFmpeg. Model hostowy
wykonuje również dwa cykle start–echo–stop przez BAR4, zachowując
stan rejestrów między cyklami i sprawdzając zwolnienie mapowania
GART oraz przydzielenie nowej epoki startu.

Potwierdzone `create` wiąże sesję z uchwytem firmware, wymiarami
i konkretną alokacją DPB. Po zmianie któregokolwiek z tych pól
`decode` i `destroy` odrzucają żądanie bez publikacji w kolejce.
Wywołujący nadal musi utrzymać alokację i jej mapowanie.

Na PS4 Slim obydwa cykle wersji z dwoma statycznymi wzorcami
przeszły 7 grudnia 2026 r. (kompilacja `13:19:06`): osiem klatek
zgodnych bajt w bajt, dwa potwierdzone stopy BAR4, końcowy etap
`0x100` i zero błędów `gpustats`. Kompilacja `13:21:29` powtórzyła
ten wynik, tym razem z czterema różnymi klatkami w drugim cyklu.
W obu kompilacjach ring i upload znajdowały się w GTT.

`UvdVramProbeOnce=1` wykonuje próbę zmiennej jasności z ringiem,
komunikatami, bitstreamem, fence i raportem firmware w VRAM;
VCPU, DPB i cel NV12 już wcześniej były w VRAM. Sterownik sprawdza
zakres i zgodność fizycznego offsetu CPU z offsetem adresu GPU
dla wszystkich tych alokacji. Próba nie wyłącza wspólnego GART,
nie zmienia rejestrów jego apertury i nie dowodzi odcięcia DMA
po nieudanym stopie. Wymaga tej samej polityki awaryjnej i potwierdzenia
stopu przez BAR4.

Na PS4 Slim kompilacja `13:28:33` z kolejką i uploadem w VRAM
potwierdziła echo, otwarcie sesji, wszystkie cztery różne klatki
(`345600` widocznych bajtów NV12), zamknięcie sesji i stop BAR4.
Końcowy etap to `0x100`; `gpustats` nie zgłosił błędów.

Nowszy kod może skopiować widoczny prostokąt do zwartego bufora NV12
w pamięci kernela jako część tego samego zlecenia dekodowania.
Sprawdza wymiary i pojemność przed publikacją polecenia; czeka
na fence i poprawny raport firmware przed odczytem VRAM. Pomija
padding wierszy i dolny margines. To sprawdzono na hoście;
kompilacja `13:28:33` porównywała piksele bezpośrednio w VRAM.

Przed przygotowaniem uploadu KMD wymaga dokładnie jednego NAL
z klatką H.264 w formacie Annex B. Odrzuca m.in. brak prefiksu,
SPS/PPS zamiast slice oraz dodatkowy prefiks w tym samym buforze.
To kontrola formatu, nie pełna walidacja składni H.264 ani
izolacja firmware od nieufnego bitstreamu.

Bufory DPB, celu NV12 i uploadu należą do jednego zestawu alokacji
sesji w KMD. Błąd alokacji wycofuje częściowo przygotowany zestaw,
a zlecenie nie może podmienić jego deskryptorów na kopie lub obce
bufory. Po rozpoczęciu pracy zestaw wolno zwolnić dopiero po
potwierdzonym stopie, przed zwolnieniem buforów startowych UVD.
Mechanizm jest używany przez próbę rozruchową, nie przez publiczne API.

Przygotowanie bitstreamu przyjmuje kolejne jednostki VCL Annex B
z trzy- lub czterobajtowymi prefiksami. Sprawdza, czy pierwszy slice
zaczyna się od makrobloku 0, kolejne mają rosnące indeksy w granicach
obrazu, a typ NAL i status referencji są spójne. Są to sprawdzenia
struktury i początkowych pól nagłówka: numer klatki musi zgadzać się
z deskryptorem, a identyfikatory PPS i IDR muszą być spójne między
slice'ami. Dla POC typu 0 miniport porównuje dolne bity licznika oraz,
jeśli występuje, różnicę POC dolnego pola z deskryptorem. Dla typu 1
weryfikuje spójność zakodowanych różnic między slice'ami.
Nie jest to pełna walidacja H.264. Na hoście klatka IDR
wygenerowana przez FFmpeg/libx264 z czterema slice'ami przechodzi
przez ścieżkę uploadu miniportu; test porównuje wszystkie bajty VCL
i zerowe dopełnienie. Osobna próba na PS4, opisana poniżej,
potwierdziła również dekodowanie czteroslice'owej klatki Baseline IDR.

Po potwierdzeniu opróżnienia LMI i zatrzymaniu VCPU nowszy kod
sprawdza też `UVD_BUSY` i `UVD_RQ_PENDING` w SRBM. Jeśli zgłoszenie
nie znika lub odczyt jest niedostępny, stop pozostaje
niepotwierdzony i bufory nie wracają do alokatora. Warunek ten
sprawdzono w modelu; nie zastępuje on odcięcia DMA po nieudanym
opróżnieniu LMI.

Przed resetem lokalnym i po potwierdzeniu bezczynności przez SRBM
miniport sprawdza również bity oczekujących odczytów i zapisów UVD
w `MC_HUB_MISC_IDLE_STATUS` (`0x0847`, maska `0x0c00`, źródło:
`gmc_7_0_{d,sh_mask}.h`). Ruch innych klientów GMC nie blokuje stopu.
Timeout lub niedostępny odczyt pozostawia stan `Ps4UvdDmaStopUnproven`.
Sprawdzono to w modelu BAR4 i BAR5, nie na PS4. Odczyt nie odcina
nowych żądań DMA i nie zastępuje mechanizmu awaryjnego odcięcia.

Kompilację z tym warunkiem skopiowano do `System32\drivers\ps4gpu.sys`
i porównano po odczycie przez SFTP (SHA-256
`2d45e62bb169e92268841c83e478e86080ba026fceb6ebc7af6f72270831bd95`).
`UvdVramProbeOnce=1` pozostaje uzbrojone na następny rozruch LiberNT.
Oczekiwany wpis: `MC hub drain verified before and after local reset`.
W razie zatrzymania konsoli wyłączyć ją całkowicie przed ponownym
rozruchem. Kopia działającego sterownika:
`C:\PS4-Tests\ps4gpu-uvd-vram-confirmed.sys`.

Po rozruchu PS4 Slim załadowała kompilację `Dec 7 2026 13:54:39`.
Wszystkie cztery obrazy IPBB zgodziły się z referencją (po 86 400
bajtów NV12), a kontrola GMC i stop przez BAR4 przeszły.
`UvdProbeLastStage=0x100`, flaga jednorazowa została skonsumowana.
Przywrócono `CrashDumpEnabled=7` i `AutoReboot=1`. To dowód
normalnego opróżnienia; nie wymuszano timeoutu GMC.

Nowsza kompilacja lokalna próbuje BAR5, jeśli nie da się odczytać
rejestrów sterujących przez BAR4 przed pierwszym zapisem stopu.
Po rozpoczęciu stopu nie zmienia transportu: timeout nie może zostać
uznany za poprawne opróżnienie po ponownym odczycie. Model obejmuje
przełączenie przed zapisem oraz brak ponowienia po timeout. Ta zmiana
nie jest w kompilacji przygotowanej na konsoli powyżej.
Gdy brakuje zasobu BAR4, procedura może od początku użyć poprawnego
mapowania BAR5. Błędne zapasowe mapowanie BAR5 nie blokuje stopu
przez działający BAR4. Żaden przypadek nie pozwala ponawiać stopu
po niepotwierdzonym opróżnieniu.

`ps4kmt` tłumaczy parametry DXVA H.264 i krótkie deskryptory slice'ów
na deskryptor obrazu UVD oraz ciągły zakres Annex B. Klient, który
ma nagłówek sekwencji SPS/PPS w formacie Annex B lub `avcC` (Baseline/Main),
może wybrać aktywny
SPS przez `Ps4UvdSelectH264Sps`: identyfikator PPS z pierwszego slice'a
wskazuje PPS, a ten identyfikator SPS. Konwerter odczytuje profil i poziom z wybranego SPS, odrzuca obraz
z różnymi PPS w slice'ach oraz porównuje z SPS wymiary kodowane,
liczbę referencji, długość numeru klatki, parametry POC i flagę
`direct_8x8_inference_flag`. Nie przyjmuje uciętego SPS, przeplotu
ani SPS dopuszczającego luki w numeracji klatek.
`Ps4UvdTranslateDxvaH264WithSequenceHeader` łączy oba kroki,
wybierając SPS z pierwszego deskryptora tego samego obrazu.
`Ps4UvdTranslateDxvaH264Buffers` przyjmuje cztery zmapowane bufory
krótkiego formatu DXVA. Sprawdza ich rozmiary i obsługuje
nieosiowane deskryptory. Jeśli nie przekazano osobnego nagłówka,
odczytuje SPS/PPS z prefiksu Annex B przed pierwszym wycinkiem
i zwraca wyłącznie zakres VCL dla miniportu. Prefiks może
zawierać AUD i SEI; są pomijane i nie trafiają do firmware.
`Ps4UvdTranslateDxvaH264Frame` zachowuje jawny lub osadzony
nagłówek w pamięci danej sesji po udanym tłumaczeniu. Kolejne
klatki VCL mogą go użyć bez ponownego przesyłania; odrzucony
nagłówek nie nadpisuje poprzedniego. UMD ma udostępnić pamięć
i wyzerować długość po utracie sesji. `Ps4UvdPrepareDxvaH264Execute`
przetwarza `D3DDDIARG_DECODEEXECUTE` z już zmapowanymi zasobami:
odrzuca przekroczone zakresy, niezgodne typy, duplikaty i szyfrowanie.
UMD nie wywołuje jeszcze tego adaptera.
Próba hosta przekazuje rzeczywiste deskryptory DDI z klatką
Main IDR przez adapter do modelu kolejki miniportu i sprawdza
odczyt NV12 oraz kopię do oddzielnej powierzchni przez
`Ps4UvdCopyDxvaNv12`. Sprawdza oba zestawy kroków Y/CbCr,
dopełnienie oraz odrzucenie uciętej powierzchni bez zapisu.
Model dostarcza piksele testowe; nie zastępuje dekodowania
przez UVD ani integracji UMD.

Prywatne żądanie `PS4GPU_ESCAPE_OP_UVD_H264_FRAME` przenosi
opis obrazu i dwa różne uchwyty BO zamiast wskaźników procesu
lub adresów GPU. BO mają służyć do transferu przez CPU:
VCL od bajtu 0 i ciasno upakowane NV12 na wyjściu. Rozmiar
ABI jest kontrolowany w obu kompilacjach. `Ps4KmtUvdDecodeH264ToMemory`
zapisuje VCL przez BO, wysyła żądanie i odczytuje NV12 tylko po
sukcesie dekodowania. Miniport sprawdza oba uchwyty pod blokadą:
muszą należeć do tego samego procesu i urządzenia, wskazywać
zmapowane BO GTT i mieć wystarczającą pojemność. Po walidacji
zwraca `STATUS_NOT_SUPPORTED`, bez dostępu do zawartości BO
i bez startu UVD. Prywatna rezerwacja sesji wiąże uchwyt
z procesem i urządzeniem, ustala wymiary kodowane i limit VCL.
Uchwyt po zwolnieniu nie jest ponownie wydawany w tym rozruchu
adaptera, a zamknięcie urządzenia usuwa jego rezerwacje.
Rezerwacja nie tworzy sesji firmware. Przed aktywacją trzeba
podłączyć UVD i utrzymać referencje BO przez całą operację.
`PS4KMT_UVD_DECODER` grupuje rezerwację i dwa BO po stronie klienta.
Zamyka rezerwację przed BO i zachowuje pozostałe uchwyty, jeśli
zwolnienie któregoś zasobu się nie powiedzie.
`Ps4UvdExecuteDxvaH264` łączy już zmapowane bufory DDI z tym
klientem i kopiuje NV12 do powierzchni dopiero po sukcesie.
Po błędzie transportu powierzchnia i zapamiętane SPS/PPS pozostają
bez zmian. Nowy nagłówek zostaje zapisany dopiero po udanym
dekodowaniu i skopiowaniu NV12.
Po timeout lub utracie sprawności urządzenia `EndFrame` zwraca
błąd, a dalsze klatki wymagają nowej sesji. Sonda z atrapą
timeoutu na PS4 potwierdziła, że powierzchnia NV12 pozostała
nietknięta i nie przyjęto kolejnej klatki.
`SoftGpuUmExecutePs4H264` korzysta z mapowań zasobów D3D9
i sprawdza format, rozmiar oraz układ obu płaszczyzn celu.
Odmapowuje częściowo zebrany zestaw również po błędzie.
Mostek obsługuje teraz `CreateDecodeDevice`, wybór celu,
`BeginFrame`, `DecodeExecute`, `EndFrame` i zamknięcie.
Enumeracja i rejestracja funkcji wymagają możliwości UVD.
Wstępny profil to nieszyfrowany H.264 short i NV12 320×180.
`SoftGpuUmOpenPs4VideoTransport` wiąże prywatne żądania
z adapterem i urządzeniem wskazanym przez runtime, przez
`pfnEscapeCb`. Otwarcie wymaga zgłoszonej możliwości
`PS4GPU_CAP_UVD_H264`; miniport nadal jej nie zgłasza.
Sonda KMT na PS4 potwierdziła odmowę otwarcia przez
pożyczony transport, bez podmiany UMD.
Oddzielna sonda z lokalną DLL `softgpuum-uvd-test.dll` sprawdziła
enumerację i cykl sesji z atrapą `pfnEscapeCb`, w obu stanach
możliwości. Nie uruchamia UVD z aplikacji.
Konwerter odrzuca przeplot, referencje długoterminowe, niedozwolone
macierze i fragmentowane slice'y. Każdy krótki deskryptor musi
opisywać dokładnie jeden NAL VCL w Annex B. Układ wejścia pochodzi z `dxva.h`,
a flaga referencji musi zgadzać się z nagłówkami NAL; powtórzone
indeksy powierzchni DPB są odrzucane.
Pakowanie pól PPS i referencji UVD zweryfikowano z legacy
`get_h264_msg` w Mesa 24.3.4 i istniejącym wektorem sprzętowym.
Konwerter nie jest jeszcze wywoływany przez UMD i nie udostępnia
profilu aplikacjom.

Odczyt NV12 przyjmuje osobne kroki Y i CbCr oraz jawny offset CbCr.
Na PS4 kompilacja `16:20:15` potwierdziła dla kroków 352/368
po 86 400 zgodnych bajtów na każdej klatce Main I/P/B/B oraz na
czterowycinkowym IDR, bez zmian w dopełnieniu i luce. Oba cykle
zatrzymano przez BAR4; późniejszy VSync przeszedł.
Kolejna kompilacja, `b629dc31…`, przed poprawnymi klatkami próbuje
złożenia tego samego obrazu z uszkodzonym prefiksem Annex B.
Oczekuje `STATUS_INVALID_PARAMETER`, niezmienionego stanu DMA
i numerów ukończenia. Następnie dekoduje poprawne obrazy w tej
samej sesji. Na PS4 kompilacja `16:31:28` potwierdziła odrzucenie
w obu cyklach, zgodność NV12 dla wszystkich pięciu poprawnych
klatek, stop przez BAR4 i VSync po próbie. Przywrócono standardowe
ustawienia awarii.
Wersja `d7098f3d…` dodaje ścieżkę ciasno upakowanego NV12
używającą otwartej sesji firmware i równego kroku obu płaszczyzn.
Próba startowa użyje jej dla czterowycinkowego IDR, porówna
wszystkie widoczne bajty i sprawdzi, czy nie nadpisano końca
bufora. PS4 (`16:37:13`) potwierdziła wynik i zatrzymanie obu
cykli. Próba KMT na tym rozruchu potwierdziła odrzucenie obcego
urządzenia i zwolnionego uchwytu; blokada nie zmieniła NV12.
Nowa lokalna ścieżka transportu, gdy platforma przekazuje żywą
sesję, trzyma referencje obu BO i podaje UVD prywatną kopię VCL.
Platforma nadal nie umożliwia tego z żądania użytkownika.
Kompilacja `b1f1be8f…` używa tej samej obsługi w opt-in
starcie: tworzy rezerwację i dwa testowe BO GTT, kopiuje
wektor VCL, dekoduje czterowycinkowy IDR i odczytuje cały
BO NV12, łącznie z obszarem kontrolnym za wynikiem. Na PS4
(`16:41:45`) transport przeszedł: 86 400 zgodnych bajtów,
nietknięty obszar kontrolny i zwolnione oba BO. Oba cykle
zatrzymano przez BAR4. Późniejsze KMT i VSync przeszły;
aplikacje nadal nie mogą uruchomić UVD. Przywrócono
standardowe ustawienia awarii.
Zachowuje padding wierszy i odstęp między płaszczyznami; odrzuca
nakładanie płaszczyzn oraz za mały bufor przed publikacją pracy.
Właściciel buforów próby jest teraz częścią kontekstu adaptera,
a normalna ścieżka zwalniania kontekstu wywołuje tę samą procedurę
stopu przed demontażem GMC. Przy tworzeniu zestawu buforów miniport
sprawdza pojemność, mapowania i rozłączność zakresów przed
przypisaniem zestawu do właściciela. DPB jest zerowany przed
każdym `create`, również przy ponownym użyciu zestawu buforów.
Awaryjne zatrzymanie systemu nadal
dotyczy wyłącznie uzbrojonej diagnostyki, nie jest ścieżką
odzyskiwania dla aplikacji.

Oddzielny VMID GMC nie jest jeszcze granicą izolacji UVD. Ścieżka
UVD 5.0 w `amdgpu` używa VMID 0 do pobrania kolejki i IB oraz dla
klientów H.264 ustawianych w `LMI_VMID_INTERNAL*`. Ponadto obecne
`Ps4Gmc7VmDestroy` przywraca adres współdzielonej tablicy GART i
oddaje VMID do ponownego użycia. Nie wolno stosować tej procedury
do kontekstu, z którego niezatrzymany UVD mógłby nadal korzystać.
Sam odczyt niezerowego numeru VMID nie potwierdziłby, że wszystkie
odczyty i zapisy UVD podlegają izolacji.

Opublikowane przez próbę polecenia korzystają z identyfikatorów fence
i feedback przydzielanych przez właściciela sesji w miniportcie.
Licznik nie zawija się; jego wyczerpanie blokuje dalsze zgłoszenia
do czasu zatrzymania UVD i utworzenia nowego zestawu buforów.
Bezpośrednie funkcje zgłaszania z przekazanym identyfikatorem są
dostępne tylko w modelu testowym. Próba na PS4 sprawdza wszystkie
86 400 widocznych bajtów każdej klatki, a także brak zapisu
w dopełnieniu wierszy (pitch 352) i między płaszczyznami.

Na PS4 Slim kompilacja `Dec 7 2026 14:20:35` (SHA-256
`b454fad2d2697ae9b594912ba27867cdad2de4729463564bb697f3cc535ba73f`)
potwierdziła zgodność wszystkich czterech klatek i zachowanie
dopełnienia NV12. Feedback miał kolejno identyfikatory 1–4.
Stop przez BAR4 potwierdził opróżnienie GMC przed i po resecie.
`UvdProbeLastStage=0x100`, flaga jednorazowa została skonsumowana,
a `gpustats` po próbie zgłosił zero błędów. Przywrócono
`CrashDumpEnabled=7` i `AutoReboot=1`. Kopia poprzedniej kompilacji
pozostaje w `C:\PS4-Tests\ps4gpu-uvd-gmc-confirmed.sys`.

Następna kompilacja dodaje drugi cykl `UvdVramProbeOnce`: po
zatrzymaniu sesji IPBB startuje odrębna sesja z syntetyczną klatką
Baseline IDR złożoną z czterech slice'ów. Dokładnie ten wektor
zdekodował też FFmpeg: 57 600 bajtów Y o wartości 126 i 28 800
bajtów UV o wartości 128. Kompilacja o SHA-256
`31411a5e73db5d61b7dfc52ec98e27f4018297e80ece25ce001f9b379f6307b8`
została załadowana na PS4 Slim (`Dec 7 2026 14:28:10`). Oba cykle
zakończyły się poprawnie: pięć klatek zgodnych z referencją
bajt w bajt, nienaruszony padding i dwa potwierdzone zatrzymania
przez BAR4 z opróżnieniem GMC. `UvdProbeLastStage=0x100`, flaga
została skonsumowana, a `gpustats` zgłosił zero błędów. Przywrócono
`CrashDumpEnabled=7` i `AutoReboot=1`. Kopia poprzedniej kompilacji:
`C:\PS4-Tests\ps4gpu-uvd-pitched.sys`.

`UvdTimeoutProbeOnce` blokuje pobieranie poleceń, publikuje jedno
polecenie echo w VRAM i wymaga timeoutu z niezmienionym RPTR oraz
oczekującą pracą na WPTR. Przed zwolnieniem buforów musi przejść
normalne zatrzymanie UVD. W drugim cyklu, bez restartu systemu,
sterownik ponownie uruchamia UVD i porównuje klatkę Baseline IDR
z czterema slice'ami. Próba nie wymusza zastoju LMI/GMC ani utraty MMIO.
Kompilacja `7af77e58c9c2911879c10848698ee96205745410c538583cb64e18a2aac6a115`
(`Dec 7 2026 14:36:52`) na PS4 Slim potwierdziła timeout
(`RPTR=0`, `WPTR=64`, `STATUS_IO_TIMEOUT`), a następnie zatrzymanie
i opróżnienie GMC przez BAR4. Po ponownym starcie samego UVD
IDR zgodził się z referencją we wszystkich 86 400 bajtach NV12,
z nienaruszonym paddingiem. Drugi stop również potwierdził
opróżnienie GMC. `UvdProbeLastStage=0x100`, flaga skonsumowana,
`gpustats` zgłosił zero błędów. Przywrócono `CrashDumpEnabled=7`
i `AutoReboot=1`. Kopia do przywrócenia:
`C:\PS4-Tests\ps4gpu-uvd-four-slice.sys`.

`UvdBar5ProbeOnce` powtarza tę próbę, ale po potwierdzonym timeoutcie
pierwszej kolejki pomija BAR4 podczas stopu. Oczekiwane są opróżnienie
GMC przez BAR5 w pierwszym cyklu oraz zgodny czteroslice'owy IDR i
stop przez BAR4 w drugim. Próba nie wyłącza portów PCI i nie wymusza
awarii obu transportów ani zastoju DMA w GMC.
Sterownik o SHA-256
`a1faa4f6ab6d173039e8848ade4aa3982dd099646ca8e0f1798d21eb26b442ca`
zainstalowano i porównano przez SFTP. Na PS4 Slim kompilacja
`Dec 7 2026 14:49:26` potwierdziła timeout kolejki (`RPTR=0`,
`WPTR=64`) i opróżnienie GMC przez BAR5 przed i po resecie lokalnym.
Drugi cykl odtworzył wszystkie 86 400 widocznych bajtów NV12 klatki
IDR bez naruszenia paddingu i zakończył się stopem przez BAR4.
`UvdProbeLastStage=0x100`, flaga skonsumowana, `gpustats`: zero błędów.
Przywrócono `CrashDumpEnabled=7` i `AutoReboot=1`. Kopia
poprzedniego sterownika: `C:\PS4-Tests\ps4gpu-uvd-before-bar5.sys`.

## Plan uruchomienia dekodera na PS4 Slim

1. **Punkt odniesienia na Linuksie (dekodowanie zweryfikowane;
   stan zastany `INFO_NEEDED`).** Zebrano identyfikację GPU i mostka,
   parametry startu, wersję firmware i działającą kolejkę UVD.
   Zweryfikowano sumę firmware i zebrano trzy fazy rozruchu
   diagnostycznego kernela `88f8f4308079` z lokalną zmianą.
   Rewizja loadera nie jest znana. Porównanie obu rozruchów
   wykazało dwie różnice stanu CGC/SUVD bez różnic w konfiguracji
   bramek. Stan Linuksa po uruchomieniu kolejki zapisano powyżej.
   To ważniejsze niż
   odtwarzanie nastaw VCLK/DCLK, których referencyjny sterownik nie
   zapisuje. Sam wpis `UVD initialized successfully` nie potwierdza
   dekodowania obrazu.
2. **Granica DMA (częściowo potwierdzona, `INFO_NEEDED`).** BAR4 działa
   w LiberNT i na Strawberry Linux umożliwił stop po timeout kolejki
   przy wyłączonym BAR5. Nie dowodzi to zatrzymania po timeout LMI
   ani przy niedostępnym BAR4. W LiberNT `Ps4HwShutdown` zwalnia
   GART przez `Ps4Gmc7Shutdown`. Błąd zwrócony przez miniport
   wstrzymuje część czyszczenia podczas `StopDevice`, lecz końcowy
   `DxgkAdapterRemove` nadal oddaje zasoby także po błędzie
   `DxgkDdiRemoveDevice`. Trzeba potwierdzić, co na `1002:9923`
   sprzętowo przerywa DMA lub odcina wszystkie jego mapowania,
   zanim będą mogły zostać ponownie użyte. Sprawdzić także utratę
   MMIO, timeout przed resetem i końcowe usunięcie adaptera. Samo
   przypięcie prywatnych buforów UVD nie zabezpiecza GART i zasobów
   należących do innych warstw; ścieżka błędu w Strawberry Linux
   również nie daje takiej gwarancji. `gmc_v7_0_mc_stop` w Linux
   czeka na bezczynność i używa globalnego `MC_SHARED_BLACKOUT_CNTL`;
   nie jest to odcięcie ograniczone do UVD ani dowód opróżnienia żądań
   przy zawieszonym GMC. Nie zmieniano tych rejestrów na konsoli.
   `UvdRegisterProbe` odczytuje teraz osobno `MC_HUB_RDREQ_UVD`
   (`0x0861`) i `MC_HUB_WDP_UVD` (`0x0878`). Pozwala to ustalić
   stan bitów `VM_BYPASS` przed próbą osobnego VMID. Odczyt bitów
   nie potwierdza, że wszystkie ścieżki DMA korzystają z translacji.
   Na PS4 Slim kompilacja `Dec 7 2026 14:57:48` odczytała
   `RDREQ_UVD=0x0000a1f1` i `WDP_UVD=0x00002191` zarówno przy
   przejęciu sprzętu, jak i po inicjalizacji GMC. W obu rejestrach
   `ENABLE=1` i `VM_BYPASS=0`; nie uruchamiano przy tym UVD.
   Obecna przestrzeń GPUVA ma 2 GiB, a adres MC kolejki z próby
   staging to `0x0000000f40888000`. Próba porównująca pobranie
   poleceń z dwóch własnych stron pod jednym adresem nie może użyć
   tego adresu jako GPUVA bez rozszerzenia zakresu. Nie należy
   podstawiać niskiego adresu bez własnej strony fizycznej pod nim:
   w razie pominięcia translacji kolejka mogłaby pobrać obce dane.
   Pusta tablica kontekstu 1–15 nie jest testem odcięcia DMA:
   `Ps4Gmc7ProgramHardware` kieruje błędy translacji i uprawnień
   do współdzielonej strony zastępczej. `Ps4Gmc7FlushTlb` odrzuca
   odczyt samych jedynek, ale nadal nie przekazuje błędu wywołującemu
   i nie odróżnia starego potwierdzenia od odpowiedzi na nowe żądanie.
   Referencja `ps4_samu_vm.c` czyści poprzednie potwierdzenie przed
   wysłaniem żądania. Sama poprawka odczytu nie daje gwarancji
   unieważnienia wymaganej do odcięcia DMA.
   Oddzielna próba rozruchowa `UvdTlbProbe=1` na nieużywanym
   VMID 1 sprawdza dwa cykle unieważnienia. Przed każdym żądaniem
   kasuje tylko bit tego VMID i odczytuje zero; pierwszy cykl
   pozostawia ustawiony bit jako próbkę starego potwierdzenia dla
   drugiego. Brak odczytu MMIO, bit niemożliwy do skasowania lub
   brak odpowiedzi w limicie przerywa próbę. Wynik jest zapisywany
   w `ps4gpu.log` bez zmian w tabelach stron i bez kierowania
   jakiegokolwiek silnika do VMID 1. Domyślna obsługa TLB pozostaje
   bez zmian. Na PS4 Slim kompilacja `Dec 7 2026 15:21:49`
   zgłosiła `UVD TLB probe status=0x00000000`; UVD nie uruchomiono.
   Wynik nie potwierdza translacji pobrań UVD ani odcięcia DMA.
   `UvdAliasProbe=1` przygotowuje dwie własne strony VRAM i tabelę
   mapującą wysoki adres MC pierwszej strony na drugą w VMID 1.
   Sprawdza po CPU dwa tokeny i wpisy PDE/PTE, odczytuje rejestry
   zakresu i katalogu, a po unieważnieniu TLB odtwarza konfigurację.
   Nie przekazuje tego VMID żadnemu silnikowi. Jeżeli odtworzenia
   nie można potwierdzić, kontekst i alokacje pozostają zarezerwowane
   do wyłączenia adaptera. Wersja `34bbab0f…` potwierdziła na
   konsoli `GPUVA=0xf00181000`, `PDE=30720`, `PTE=385` oraz
   przywrócenie VMID 1; nie potwierdza to odczytów przez GPU.
   `UvdAliasEchoProbeOnce=1` w wersji `c0822f17…` wystawia po
   jednym pakiecie na tym samym adresie, kolejno dla VMID 0 i 1.
   Różne tokeny na obu stronach i w obu pozycjach kolejki
   odróżniają translację od pobrania bezpośredniego lub starego wyniku.
   Zatrzymanie UVD musi się powieść przed przywróceniem mapowania.
   W kompilacji `15:46:49` VMID 0 zwrócił `0x7e5591`.
   Dla VMID 1 wskaźniki dotarły do `RPTR=WPTR=128`, ale pozostał
   stary token zamiast `0x7e5594` (`STATUS_IO_TIMEOUT`). Stop przez
   BAR4 potwierdził opróżnienie GMC. Nie potwierdzono ani translacji,
   ani jej pominięcia.
   Wersja `9fffe0b4…` wykonuje po osobnym cyklu start–echo–stop
   dla VMID 0 i 1, od zerowej pozycji kolejki. Przed publikacją
   ustawia `UVD_CONTEXT_ID=0xCAFEDEAD`; oczekuje odpowiednio
   `0x7e5591` i `0x7e5593`. Rejestry GMC `VM_CONTEXT1_PROTECTION_FAULT`
   (adres i status, wg `gmc_7_1_d.h`) są odczytywane bez kasowania
   przed i po obu cyklach. Niezmieniona migawka nie wyklucza błędu.
   Kompilacja `15:54:52` potwierdziła token VMID 0. Dla VMID 1
   pozostał `0xCAFEDEAD` przy `RPTR=WPTR=64`. Migawka zmieniła
   się z `0/0` na `0x00f00181/0x0203a001`: odczyt VMID 1 na
   stronie kolejki, klient `0x3a`, pole `PROTECTIONS=0x01`.
   Oba cykle zatrzymano przez BAR4 z potwierdzonym opróżnieniem
   GMC. Nie ustalono jeszcze przyczyny błędu.
   Wersja `2d1dee11…` izoluje hipotezę granicy zakresu: przesuwa
   koniec zakresu VMID 1 z PFN kolejki na koniec tego samego PDE,
   nie dodając poprawnych PTE. Log odczytuje też `MCCLIENT`.
   Na PS4 koniec `0x00f001ff` nie zmienił wyniku: GMC zgłosił
   `0x00f00181/0x0203a001/0x55564400` (odczyt klienta `UVD`).
   Wersja `00923949…` sprawdza pełny zakres 64 GiB, odpowiadający
   minimalnemu rozmiarowi VM z `gmc_v7_0_sw_init`. Zachowuje lokalną
   geometrię PT, zeruje pełny katalog i nadal mapuje jeden PTE.
   Na PS4 zakres do `0x00ffffff` nie zmienił błędu dla VMID 1.
   Wersja `a4f3c36c…` zachowuje mapowanie i sprawdza VMID 15
   w odrębnym banku rejestrów (por. `ps4_samu_vm.c`). Próba TLB
   nadal używa VMID 1. Na PS4 VMID 15 zostawił `0xCAFEDEAD`
   przy `RPTR=WPTR=64`; obie migawki GMC były zerowe. VMID 0
   zwrócił token, a oba cykle zatrzymano przez BAR4. Przywrócono
   `AutoReboot=1` i `CrashDumpEnabled=7`. Brak wpisu GMC nie
   potwierdza translacji ani odcięcia DMA.
3. **Wejście i wynik offline (gotowe dla próbnych strumieni).** Manifesty `intra` i
   `reordered` dają po 12 zakresów Annex B i mapowanie z kolejności
   dekodowania na pozycję w referencji. Porównanie pełnego zrzutu NV12
   działa dla obu kolejności; host sprawdza też błędne zakresy,
   padding, zmieniony bajt Cr i ucięty zrzut. Komunikaty UVD dla
   pełnych sekwencji I oraz I/P/B powstają z rzeczywistych nagłówków;
   dla `reordered` stan DPB i POC potwierdzono niezależnie.
4. **Aktywna próba i dowód dekodowania.** Dopiero po krokach 1–2
   sprawdzić VCPU, echo kolejki, fence create/destroy, stop oraz
   ponowny start. Dopiero po tej próbie porównać NV12 z niezależnym
   dekoderem bajt po bajcie dla I i I/P/B, wraz z próbą wadliwego
   wejścia. Fence potwierdza zakończenie kolejki, a nie poprawność
   pikseli.
5. **Publiczne API.** Udostępnić tylko sprawdzone profile w DXVA2
   lub D3D11 Video po potwierdzeniu odzyskiwania i braku regresji
   prezentacji obrazu, GFX i SDMA.

Bieżąca kolejność prac: sesja, integracja DXVA i walidacja,
następnie powrót do odcięcia DMA przed włączeniem publicznej
akceleracji. Sesja firmware wymaga pierwszego obrazu IDR;
kolejne obrazy są odblokowane dopiero po poprawnym raporcie
dekodowania. Rozmiar danych klatki nie może przekroczyć limitu
obszaru roboczego, nawet jeśli alokacja stron jest większa.
Odrzucenie przed publikacją nie zużywa numerów fence ani feedback.
`Ps4UvdStopAndReleaseLiverpool` rozdziela prawidłowe zamknięcie
od polityki awaryjnej próby startowej. Najpierw potwierdza stop,
potem zwalnia obszar roboczy, kolejkę i VCPU. Jeśli kontrola stanu
nie jest możliwa, nie zwalnia mapowań. Model sprawdza tę kolejność
dla GTT i VRAM. Wciąż potrzebna jest bariera przed końcowym
demontażem GMC, jeśli sprzęt nie potwierdzi zatrzymania.
Test z utrzymanym `OUTSTANDING_UVD_READ` sprawdza przypięcie
VCPU, kolejki i wszystkich trzech buforów roboczych po timeout.
Późniejszy zanik bitu nie pozwala powtórzyć tej samej procedury
i uznać niepotwierdzonego stopu za bezpieczny.
Opcjonalna próba `UvdSrbmProbeOnce=1` używa po potwierdzonym
lokalnym stopie resetu SRBM z `uvd_v5_0_soft_reset`. Przez
BAR4 potwierdza utrzymanie bitu i stan GMC, przywraca rejestr
i próbuje kolejnego startu UVD. Jest to kontrola kandydata
na reset awaryjny, nie dowód działania po zastoju DMA.
Na PS4 kompilacja `16:53:45` potwierdziła ustawienie i cofnięcie
resetu (`assert/idle=0`, `restore=0`), a kolejny cykl zwrócił
86 400 zgodnych bajtów NV12 przez BO. Lokalna wersja dodatkowo
sprawdza bezczynność GMC bezpośrednio przed resetem.
Kompilacja `7abe3e56…` dodaje jednorazową próbę
`UvdSrbmBlockedProbeOnce=1`: znany pakiet echo pozostaje
w kolejce z `NO_FETCH`, a impuls SRBM jest dozwolony jedynie,
gdy GMC nie ma oczekujących transakcji UVD. Odczyt wskaźników
i tokenu po impulsie sprawdza, czy pakiet zniknął bez wykonania.
Próba nie zmienia stanu DMA na zatrzymany; przed zwolnieniem
buforów wciąż wymagany jest normalny stop.
Na PS4 kompilacja `17:04:28` potwierdziła wskaźniki `0/64` → `0/0`
bez pojawienia się tokenu echo. Normalny stop przez BAR4,
ponowny start, byte-exact NV12 przez BO oraz późniejszy VSync
przeszły. W chwili impulsu GMC nie miał transakcji UVD w toku.
Próba `UvdMcTrafficProbeOnce=1` odczytuje przez BAR5
`MC_HUB_MISC_IDLE_STATUS` tuż po publikacji klatki, przed fence.
Log podaje liczbę próbek i sumę bitową zaobserwowanych żądań.
To pomiar trwającego dekodowania, bez zapisu do rejestru,
wymuszania zastoju lub zmiany zasad stopu.
Na PS4 zaobserwowano oba bity w każdej z czterech klatek,
niekoniecznie równocześnie. Lokalny `UvdSrbmTrafficProbeOnce=1`
może przerwać zaufaną klatkę po próbce oczekującego zapisu.
Sprawdza GMC przy trzymanym resecie i zachowuje obowiązek
normalnego stopu. Żądanie może zakończyć się między próbką
a zapisem resetu, więc nie jest to test trwałego zawieszenia.
Na PS4 kompilacja `17:13:32` odczytała `0x0c00` w próbce 242.
Fence pozostał zerowy; kontrola bezczynności GMC przy resecie,
przywrócenie i zwykły stop przez BAR4 przeszły. Ponowny cykl
zwrócił 86 400 zgodnych bajtów przez BO. Wynik dotyczy
przerwania aktywnej klatki, nie bezpiecznego zwolnienia pamięci
po trwale zawieszonym GMC, utracie MMIO lub usunięciu adaptera.
Kompilacja `a7c59f42…` rozróżnia trzy próbki GMC: przed impulsem,
zaraz po jego potwierdzeniu i po zwolnieniu resetu. Na PS4 wynik
to `0x800/0/0` przy pustym fence. Następnie przeszedł normalny
stop, kolejne dekodowanie i VSync. Niedostępny odczyt lub
powrót ruchu przerywa próbę; nawet udany pomiar nie zastępuje
normalnego stopu ani nie dowodzi odcięcia przy trwałej awarii.
`uvd_v5_0_set_powergating_state` w referencji Linuksa dla natywnego
Liverpool zwraca sukces dla `AMD_PG_STATE_GATE` bez odcięcia zasilania.
`cik_set_uvd_clocks` omija na Liverpool/Gladius ścieżkę SMC; komentarz
w kodzie wskazuje proxy GCK przez SAMU i ostrzega przed bezpośrednim
użyciem tego interfejsu SMC na Baikalu. Te ścieżki nie dają podstawy
do użycia power gatingu jako bariery DMA.
`cik_asic_reset` kończy się na APU bez pełnego resetu, a
`cik_asic_supports_baco` sprawdza wyłącznie Bonaire/Hawaii.
Sukces tych ścieżek nie potwierdza zatrzymania Liverpool.

**Warunek pełnej kwalifikacji DXVA2.** Potrzebny jest potwierdzony na
Liverpool mechanizm blokujący nowe odczyty i zapisy UVD
oraz rozstrzygający los oczekujących żądań przed ponownym
użyciem pamięci. Musi działać także po trwałym błędzie GMC
lub utracie zwykłego dostępu do rejestrów, a końcowe usuwanie
adaptera musi respektować ten wynik. Przy braku potwierdzenia
nie zgłaszać `PS4GPU_CAP_UVD_H264` poza jawnym trybem eksperymentalnym.
Kolejne udane przerwanie
poprawnej klatki przez SRBM nie rozstrzyga tego przypadku.

Aktualny INF i migracja brakującej wartości ustawiają
`UvdEnableExperimental=1` systemowo. Jawny wpis `0` pozostaje
nienaruszony. Na PS4 Slim funkcja przechodzi dalej przez potwierdzenie
BAR4 i politykę bez dumpów oraz automatycznego restartu; jej brak
pozostawia capability wyłączone. Kod rezerwuje do 16 sesji związanych
z procesem i urządzeniem, natomiast sprzętowo i pod względem pamięci
kwalifikowano dotąd tylko pojedynczą sesję. Operacje na wspólnym UVD
oraz zatrzymanie są serializowane. UVD
jest zatrzymywany przy zamknięciu, błędzie po publikacji
lub TDR. Zatrzymanie niepotwierdzone oznacza zatrzymanie
systemu przed zwolnieniem mapowań, nie odzyskanie DMA.
Na pierwszym rozruchu `76d22b3e…` (`17:55:08`) aplikacja
KMT i dwie oddzielne sesje publicznego DXVA2 zwróciły po
86 400 zgodnych bajtów NV12. KMT używał czterowycinkowego IDR;
DXVA2 klatki Main IDR z SPS/PPS w Annex B. Zamknięcie przez BAR4
i VSync przeszły. Nie jest to walidacja dowolnego odtwarzacza
ani sprzętowy dowód odcięcia dla trwałego zastoju GMC.
Po sprzątaniu `UvdEnableExperimental` pozostało jedynym
przełącznikiem UVD. Usunięto pomocnicze próby startowe i ich znacznik,
bez podmiany sterownika lub DLL. Publiczna sonda DXVA2 i VSync
ponownie przeszły. Kopie do wycofania i sondy pozostawiono na SSD.

### DXVA2 dla odtwarzaczy

`softgpuum.dll` przyjmuje
standardowe bufory `ConfigBitstreamRaw=2`: parametry obrazu, macierze,
krótkie deskryptory wycinków i VCL, również bez NAL SPS/PPS. W tym
przypadku konfigurację firmware ograniczają pola `DXVA_PicParams_H264`
(w tym `MinLumaBipredSize8x8Flag`) i limity Annex A H.264. Jeżeli
klient poda SPS/PPS, nadal obowiązuje sprawdzenie ich zgodności.
Starszy miniport pozwala negocjować NV12 320×180 lub 320×192 dla
kodowanego obrazu 320×192. Nowy miniport zgłasza `PS4GPU_INFO_UVD_H264_HD`
i przyjmuje parzyste wymiary do 1920×1088 po zaokrągleniu do
makrobloków. Dotyczy to obu publicznych API AMD64. Dla 1920×1088
prywatny DPB firmware zajmuje około 76,5 MiB VRAM, a cel NV12
około 3,2 MiB; tekstury aplikacji i bufory staging to osobne wydatki.
Limit VCL to nadal 1 MiB na obraz. Wymagania
`UvdEnableExperimental=1`, `AutoReboot=0` i `CrashDumpEnabled=0`
oraz polityka zatrzymania DMA nie zmieniły się. Limit 16 jest limitem
wewnętrznym rezerwacji, nie deklaracją jednoczesnej kwalifikacji 16 aplikacji.

Natywne D3D11 Video używa sesji KMT przypisanej do urządzenia
aplikacji i tego samego translatora krótkich buforów H.264 co DXVA2.
Udostępnia `H264_VLD_NOFGT` z wyjściem NV12 do wycinka tablicy
Texture2D; całą podpowierzchnię można skopiować do staging i zmapować
z obiema płaszczyznami. Nie obsługuje widoków shaderowych NV12,
procesora wideo, szyfrowania ani dodatkowych kodeków.

Na PS4 Slim FFmpeg 7.1.1 użył `dxva2_vld` dla klipu Main 320×180
z I/P/B i klipu Baseline 320×192. Sumy SHA-256 strumieni NV12
(po osiem klatek) zgodziły się z dekodowaniem CPU; 720p nie
otrzymało konfiguracji DXVA2. Dotychczasowa sonda z nagłówkami
w bitstreamie również przeszła. Przykład wymuszający pobranie klatek
z DXVA2, bez cichego użycia CPU:

```cmd
ffmpeg -xerror -hwaccel dxva2 -hwaccel_output_format dxva2_vld -i 320x180.mp4 -vf hwdownload,format=nv12 -f null NUL
```

Na SSD podmieniono tylko `System32\softgpuum.dll` (`854b44cf…`).
Kopia do wycofania, FFmpeg i klipy są w `C:\PS4-Tests\Dxva2Apps`.

**Kandydat HD i D3D11 Video.** W `C:\PS4-Tests\VideoApps` są
`ps4gpu.sys` (`7c6754d0…`, z segmentem VidMm VRAM),
`d3d11.dll` (`06ad845b…`), `ps4d3d11.dll` (`32c1ae68…`) i
`softgpuum.dll` (`e6dd3b70…`). D3D11 Video i DXVA2 z DLL obok
FFmpeg na aktywnym, starszym SYS dały po osiem klatek zgodnych z CPU
dla obu klipów 320; oba API odrzuciły 720p. Przy kopiowaniu pojedynczego
wycinka przez SDMA odczyt tablicy 20 powierzchni HD zwracał
`DXGI_ERROR_WAS_STILL_DRAWING`; tablice po dwie powierzchnie przechodziły.
Niespredykowane kopie NV12 używają teraz synchronizowanych mapowań CPU,
bez przenoszenia całej puli do rezydencji GPU. Próby dla 1280×720
i 1920×1088 potwierdziły zawartość obu płaszczyzn w tablicach
po 20 powierzchni. Nie są to próby dekodowania HD.

**Kwalifikacja na PS4 Slim.** Po ręcznym rozruchu `QueryStart` potwierdził
miniport `Dec  8 2026 14:50:01` z dostępem do UVD i segmentem VidMm VRAM
16 MiB. FFmpeg z DLL obok programu uzyskał sumy NV12 zgodne z CPU
(`-vf format=nv12`, bez `-hwaccel`) dla obu klipów HD i obu klipów 320
przez każde API. Oba API odrzuciły 1936×1088, które CPU zdekodował.
Log potwierdził osiem zatrzymań UVD ze sprawdzeniem opróżnienia DMA.
Próby NV12, VSync i `gpustats` przeszły.
SHA-256: `fddb23f6654949d41ec23c3226408404f008ce382534c28811906db055bef1f9`
dla `Dxva2Apps\1280x720.mp4` oraz
`821f72fe6a051859968de7a17a02557a26d04704b5789f5e159948e6b6098ea1`
dla `VideoApps\1920x1080.mp4`.

**Wdrożenie AMD64.** `ps4d3d11.dll` i `softgpuum.dll` podmieniono w
`System32`, a zajęty `d3d11.dll` zastąpiono przy ręcznym rozruchu
LiberNT z SSD. Po rozruchu `fc /b` potwierdziło wszystkie trzy pliki.
Z `C:\PS4-Tests\VideoSystem`, bez DLL obok FFmpeg, oba API dały po
osiem klatek NV12 o zgodnych sumach dla 720p, 1080p i obu klipów 320.
Test kopiowania tablicy NV12 przeszedł, a log potwierdził zatrzymanie
UVD po wszystkich ośmiu przebiegach. Kopie do wycofania są w
`VideoApps\before`; zajęty `d3d11.dll` należy przywrócić offline.
Plików WoW64 ani warunków dostępu i zatrzymania UVD nie zmieniono.
Przykładowe polecenia kwalifikacyjne:

```cmd
ffmpeg -xerror -hwaccel d3d11va -hwaccel_output_format d3d11 -i 1920x1080.mp4 -vf hwdownload,format=nv12 -c:v rawvideo -f hash -hash sha256 -
ffmpeg -xerror -hwaccel dxva2 -hwaccel_output_format dxva2_vld -i 1920x1080.mp4 -vf hwdownload,format=nv12 -c:v rawvideo -f hash -hash sha256 -
```

### Próby odcięcia DMA

Kompilacja `c7404569…` z
`UvdSrbmTrafficProbeOnce=1` porównuje po odświeżeniu HDP
pierwsze 64 bajty celu NV12 i pierwsze 64 bajty DPB przed
zwolnieniem SRBM i po odczekaniu co najmniej 1 ms. Oczekiwane:
`UVD SRBM DMA observation` z `stable=1`, bez bitów UVD w `hub`
i z zerowym `fence`; później zwykły stop oraz zgodne NV12 po
ponownym starcie. Brak obserwacji oczekującego zapisu jest
nierozstrzygający. Model wstrzykuje spóźniony zapis do każdego
z obu buforów, ponowny ruch GMC i nieodczytywalny rejestr:
żaden przypadek nie potwierdza odcięcia ani nie zwalnia buforów.
Brak zmian w 128 bajtach przez to okno jest tylko obserwacją,
nie dowodem braku zapisów poza próbką ani izolacji odczytów.
Na PS4 (`17:28:08`) próbka 296 dała `0x800/0/0`. Po oknie
`hub=0x100` nie zawierał bitów UVD, `fence=0` i `stable=1`.
Normalny stop przez BAR4, kolejny cykl z 86 400 zgodnymi
bajtami NV12 i VSync przeszły. Przywrócono ustawienia awarii.

`UvdDmaSuiteOnce=1` (`5b0f72fe…`) łączy trzy cykle w jednym
rozruchu. Najpierw reset podczas zaufanego dekodowania, stop BAR4
i kontrola sum CRC całych alokacji celu, DPB i uploadu: stan przy
trzymanym resecie porównywany jest z trzema obserwacjami po
kolejnych odczekaniach 1, 10 i 100 ms. Oczekiwane są trzy wpisy
`changed=0`, zerowy fence i brak bitów UVD w `hub`. Drugi cykl
sprawdza stop przez BAR5 po zablokowaniu kolejki i celowym
pominięciu BAR4. Trzeci wymaga zgodności wszystkich 86 400
bajtów NV12 przez BO. Błąd kończy pakiet; końcowy `0x100`
dotyczy całej próby. Model osobno obejmuje utratę MMIO,
trwale wiszący zapis i zmianę ostatniego bajtu każdego bufora.
Sumy i próbki sprzętowe nie dowodzą izolacji odczytów ani
odcięcia trwałego zastoju. Nie zmieniają reguł zwalniania pamięci.
Na PS4 (`17:36:33`) wszystkie trzy cykle przeszły. Próbka 299
dała `0x0c00/0/0`. Każde okno dało `changed=0` dla alokacji
147 456/2 359 296/12 288 bajtów i zerowy fence. Stop przez
BAR4 i BAR5, 86 400 zgodnych bajtów NV12 i VSync potwierdzono.
Przywrócono ustawienia awarii. Pominięcie BAR4 było symulacją,
nie rzeczywistą utratą dostępu do rejestrów.

`UvdPciMmioProbeOnce=1` testuje sprzętowe wyłączenie dekodowania
przestrzeni pamięci PCI (`PCI_COMMON_CONFIG.Command`,
`PCI_ENABLE_MEMORY_SPACE`), bez zmiany I/O ani bus mastering.
Tylko przy jednym pakiecie z `NO_FETCH` i przed uruchomieniem
prezentacji. Wynik dodatni wymaga odczytu BAR5 `0xffffffff`,
działającego BAR4, potwierdzonego stopu i dokładnego odtworzenia
słowa Command przed zwolnieniem pamięci, a potem zgodnego NV12.
Jeśli BAR5 nadal odpowiada, utrata MMIO nie została wymuszona;
nie uznawać próby za zaliczoną. Nie jest to utrata obu transportów
ani awaria GMC. Takie błędy model sprawdza jako ścieżki, na
których nie wolno zwalniać pamięci po niepotwierdzonym stopie.
Na PS4 (`17:44:22`) po ustawieniu `Command=0x0405` odczyt BAR5
zwrócił `0xffffffff`, a BAR4 odczytał `SRBM=0x20000040`.
Stop przez BAR4 i przywrócenie słowa Command przeszły.
Kolejny start UVD dał 86 400 zgodnych bajtów NV12; VSync
działał, `UvdProbeLastStage=0x100`. Przywrócono ustawienia awarii.
To dowód odzyskania po fizycznej utracie BAR5 przy działającym
BAR4 i zablokowanej kolejce, nie dowód odcięcia przy zawieszonym GMC.

## Testy bez restartu PS4

Na tym samym rozruchu, bez podmiany sterownika i bez startu UVD,
powtórzono próby przez SSH:

| Próba | Wynik |
|---|---|
| VSync i telemetria | VSync 3/3 przy 59,862 Hz. WDDM i `--gpustats --ps4-hw` bez błędów; sprzętowa maska aktywności `0x7`. |
| D3D9, D3D11 i WDDM | Dwie próby D3D9 zwróciły oczekiwane kolory. D3D11 FL 11_0 poprawnie odczytał 64 piksele z własnego celu. Obie fazy testu nakładających się okien WDDM przeszły. |
| Powierzchnia DXVA2 NV12 | D3D9 HAL utworzył cel 64×64 o kroku 64 bajtów. Zapis i odczyt przez `LockRect` potwierdziły 4096 bajtów Y i 2048 bajtów CbCr bez różnic. Wzorzec zapisał CPU, nie dekoder. |
| Interfejsy dekodowania | DXVA2 `GetDecoderDeviceGuids` zwrócił `E_NOTIMPL`; D3D11 `QueryInterface(ID3D11VideoDevice)` zwrócił `E_NOINTERFACE`. Zgłaszany format NV12 nie oznacza dostępności dekodera. |
| Kompozycja DWM/OpenGL | 18 grudnia 2026 kandydat `dwmcore.dll` `fe984a79…` przeszedł 39/39 damage, 13/13 blur i 3/3 faz blur-cache z aktywnym cache. GL primary zaliczył 36/36, a GL/GDI 54/54 w dziesięciu kolejnych uruchomieniach testu po synchronizacji `glFinish()` przed odczytem GDI. Okno `ps4-lan-tests.exe` zostało przed próbami zminimalizowane. |

Na hoście przeszło 16 z 17 wybranych regresji GPU, UVD, DirectX i
DXGKRNL. Jedyny wyjątek, `dxgkrnl.detached_desktop`, nie kompiluje się
także z niezmienionych źródeł: fixture nie uwzględnia nowych argumentów
`DxgkpPresentSourceRects`, typów prostokątów przeniesienia i pola
`IsDisplayOnlyDriver`. Model UVD przeszedł także pod ASan/UBSan z
syntetycznym i rzeczywistym plikiem firmware. Cztery osobne przypadki
referencyjne H.264 przeszły z FFmpeg 4.4.2 na CPU.

Log konsoli nadal kończy próbę buforów komunikatem `UVD not started`.
Nie wykonano sprzętowego echo ani dekodowania H.264.

## Wynik pasywnej próby na PS4 Slim

2026-12-04 po potwierdzeniu użytkownika aktywny `ps4gpu.sys` zastąpiono
pasywną kompilacją AMD64 Release z `19:54:23`. Nie wysłano firmware.
Po zwykłym restarcie konsola nie wróciła do LiberNT samoczynnie;
użytkownik uruchomił go z tego samego SSD. Przez SSH odczytano:

```text
SRBM_STATUS=0x20020040 SRBM_SOFT_RESET=0x00000000 busy=0 request_pending=0 reset_asserted=0
```

W tej próbce SRBM nie raportował zajętości, oczekującego żądania ani
aktywnego resetu UVD. To nie potwierdza pracy VCPU, zegarów, DMA ani
dekodowania. Miniport uruchomił pulpit 1920×1080; próba WDDM VSync
zgłosiła `pass=1` i 59,851 Hz, z jednym krótkim i jednym długim
odstępem (przed zmianą 59,865 Hz, bez takich odstępów).

Na SSD `C:\PS4-Tests\UvdBringup` są zweryfikowane obie wersje:

- `ps4gpu-passive.sys`: `b17b67170c03423a89d8638ebfa0be2771d75e70969784ac32fccf7333f54361`
- `ps4gpu-original.sys`: `e77c973ef7b62f5e9257aa35ec5899ab0e4dc0c9a87a61f58543bae6f707c80c`

Do wycofania użyć `ps4gpu-original.sys` jako
`Windows\System32\drivers\ps4gpu.sys` na partycji LiberNT. Odczyt po
transferze potwierdził zgodność kopii oryginału i zainstalowanej wersji
z ich odpowiednikami na hoście.

## Systemowa granica D3D12 Video

Runtime D3D12 LiberNT posiada interfejsy `ID3D12VideoDevice` i przekazuje
operacje przez publiczne tabele D3D12 Video DDI. PS4 `ps4d3d11.dll` nie ma
jeszcze udokumentowanego ani zaimplementowanego D3D12 Video DDI dla UVD.
`ps4videocaps` raportuje interfejs oraz liczbę profili, ale zero/`E_NOTIMPL`
oznacza jawny brak tej ścieżki; nie wolno mapować wyniku D3D11 na D3D12.

Pełna obsługa D3D12 Video pozostaje `INFO_NEEDED`, dopóki oficjalne WDK,
WDK DDI i zgodność istniejącego UMD nie dostarczą kontraktu dla PS4.
DXVA2, D3D11 Video i systemowy MFT H.264 pozostają niezależnymi ścieżkami;
aplikacja bez D3D12 Video ma korzystać z nich albo z dekodera CPU.

## Integracja systemowa H.264

`ps4videocaps` jest pasywnym narzędziem capability. Raportuje prywatny stan
miniportu UVD, DXVA2, `ID3D11VideoDevice`, `ID3D11VideoDevice1`, MFT
H.264→NV12 oraz liczbę profili D3D12 Video. Samo uruchomienie narzędzia nie
tworzy sesji dekodera, nie wysyła klatki i nie uruchamia UVD.

Natywny D3D11 udostępnia `ID3D11VideoDevice1` tylko wtedy, gdy transport UVD
i format NV12 zostały potwierdzone przez miniport. `ps4d3d11.dll` oraz
`ps4kmt` są budowane dla System32 i SysWOW64. Natywny `ps4d3d9.dll` rejestruje
DXVA2 H.264 w tym samym modelu capability, bez zależności od `softgpuum.dll`.

`ps4mft.dll` rejestruje osobne transformy dekodera H.264→NV12 i enkodera
NV12→H.264. Obie działają przez wersjonowany transport PS4KMT; nie są
proniesieniem libavcodec ani cichym fallbackiem CPU. Kody H.264 nie przechodzą
przez High: implementacja obsługuje wyłącznie jawnie zaakceptowane konfiguracje
Baseline/Main. Rejestracja w `MFTEnumEx`, handshake i compile-test nie uzasadniają
raportowania jakości ani legalności użycia firmware.

Miniport szereguje jedno hardware submission w UVD, ale utrzymuje osobny
firmware session i DPB dla każdej aktywnej aplikacji do limitu 16
zarezerwowanych sesji lub wyczerpania pamięci. Zamknięcie jednej aplikacji
niszczy jej firmware session bez zatrzymywania pozostałych. Nieudowodnione
zatrzymanie DMA nadal przechodzi do kwarantanny i blokuje zwolnienie mapowań.

Po zatrzymaniu UVD niepotwierdzone unieważnienie GART przy zwalnianiu bufora
ring lub upload kończy zwalnianie błędem i zachowuje opis bufora oraz
pozostałą pamięć właściciela. Nie oznacza to kwalifikacji odzyskiwania po
awarii. Miniport nie wywołuje bugchecka wyłącznie z powodu niepotwierdzonego
zwolnienia GART po udanym zatrzymaniu UVD; zachowuje backing, propaguje
błąd i pozostawia adapter w kwarantannie.
