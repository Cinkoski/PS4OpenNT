# PS4: natywny OpenGL/WGL w LiberNT

Zakres: PS4-owned `dll/opengl/ps4ogl`, jego rejestracja WGL oraz testy hosta.
Ścieżka PS4 korzysta z WDDM 3.2 LiberNT (ceiling UMD `0x6003`, DDI `0x11007`)
i natywnego renderowania przez `ps4kmt`. Nie jest zależna od `mesa` jako
backendu ICD; Mesa pozostaje wyłącznie osobnym adapterem oprogramowania dla
innych urządzeń.

## Stan bramy zgłaszania wersji

ICD zgłasza najwyżej OpenGL 1.1 jako bazowy profil. Funkcje i rozszerzenia
programowalne pozostają dostępne do kwalifikacji, ale
`wglCreateContextAttribsARB` nie tworzy kontekstów 2.x/3.x, dopóki pełny
kontrakt FFP, geometry shader, transform feedback i zapytania nie są kompletne.
To blokuje zgłaszanie bazowego 2.0–3.3 nawet wtedy, gdy nazwa GL/WGL jest
zwracana przez `DrvGetProcAddress`. Geometria i stream output istnieją w ABI
P43D używanym przez D3D11, ale nie są jeszcze skompilowane ani przesyłane z
GLSL przez ps4ogl.

## Stan wynikający z kodu

Ścieżki w tabelach odnoszą się do katalogu [`dll/opengl/ps4ogl`](../../../dll/opengl/ps4ogl).
Obecność implementacji oznacza, że istnieje ścieżka do sprawdzenia, a nie że
wszystkie jej operacje działają na sprzęcie.

| Zakres | Dowód i ograniczenie |
| --- | --- |
| **OpenGL 1.x / fixed-function** | `ps4ogl.c` ma własną tabelę 336 wejść ICD, stan natywny, macierze, kolory/tekstury, tablice i `Begin/End`. Rysowanie trójkątów trafia przez P43D do GFX7 albo przez driver-owned rasteryzator CPU; nie istnieje fallback `_mesa_*`. Listy wyświetlania, oświetlenie/mgła i bitmapy nadal wymagają osobnego testu wyniku oraz brakujących implementacji. |
| **OpenGL 2.0–2.1** | `ps4ogl_gl3.c`: `Ps4Gl3_glCompileShader` analizuje źródło, a `Ps4Gl3_glLinkProgram` kompiluje parę VS/FS do GCN. Stan uniformów, tablic, tekstur, FBO i draw jest własnością ps4ogl. WineD3D jest klientem WGL, nie rendererem. Statusy GL, log, uniformy, tekstury i uzyskany obraz wymagają walidacji hardware-only niezależnie od testu `GlslGcnLinkProgram`. |
| **OpenGL 3.0–3.1** | `ps4ogl_fbo.c` i `ps4ogl_gl3.c` mają wejścia dla FBO/MRT, VAO, mapowania zakresów, UBO i transform feedback. Sterownik odrzuca żądania przechwytywania transform feedback, ponieważ nie obsługuje zapisu wyników. Należy oddzielić przyrosty 3.0 i 3.1 oraz sprawdzić zachowanie legacy, w tym warunki `ARB_compatibility` dla 3.1, zamiast stosować do nich reguły profili z 3.2. |
| **OpenGL 3.2–3.3 core** | Kod ma własną tabelę core, VAO/VBO/EBO, PBO/UBO, FBO i GLSL VS/FS. Kontekst 3.2/3.3 jest blokowany, ponieważ geometria GLSL i transform feedback nie wykonują się przez backend. Eksport samej procedury nie podnosi wersji kontekstu. |
| **OpenGL 3.2–3.3 compatibility** | Model kompatybilności nie tworzy kontekstu Mesa. Wbudowane atrybuty i uniformy są czytane z `PS4OGL_NATIVE_STATE`; nadal brak geometry/transform feedback blokuje przyjęcie profilu 3.x. |

| Obszar | Dowód i ograniczenie |
| --- | --- |
| **GLSL → GCN** | `glsl_gcn_parse.c` realizuje preprocessing i parser, `glsl_gcn_codegen.c` linkuje i emituje VS/PS wraz z refleksją wejść, varyingów, uniformów, samplerów i bloków. Kompilator jawnie odrzuca próbkowanie tekstury w VS z powodu tablicy deskryptorów ABI. `Ps4OglSubmitGl3ProgDraw` w `ps4ogl.c` składa deskryptory, stałe i stan rysowania; poprawne bajty ISA nie sprawdzają tych danych. |
| **VBO / VAO** | `ps4ogl_gl3.c`: tablica nazw buforów należy do grupy współdzielenia, ale VAO, atrybuty i powiązania buforów nie są współdzielone. Usunięcie nazwy nie zwalnia pamięci wciąż związanej w innym kontekście lub w nieaktywnym VAO. Nadal trzeba sprawdzić pełny zestaw formatów integer/normalized oraz granice rozmiarów i zakresów. |
| **PBO / UBO** | `Ps4OglGl3GetPboPtr`/`ReadPbo`/`WritePbo` łączą tabelę buforów z `TexSubImage`, `GetTexImage` i `ReadPixels` w FBO. `Ps4Gl3_glBindBufferRange` sprawdza zgłaszane wyrównanie 256 B i niezerowy rozmiar dla wiązanego UBO. Nadal ogranicza odczyt względem aktualnej długości bufora dopiero przy rysowaniu; pierwotna specyfikacja 3.3 i późniejsza rewizja `ARB_uniform_buffer_object` różnią się co do błędu podczas wiązania zakresu poza końcem bufora. `glsl_gcn.h` ma trzy sloty sprzętowe UBO; limit punktów wiązania GL nie jest tym samym limitem. |
| **FBO / RBO** | `Ps4OglFboCheckFramebufferStatus` bada m.in. istnienie i formaty załączników. Na PS4 potwierdzono czyszczenie, programowalne rysowanie, odczyt i blit pojedynczej warstwy koloru poziomu 0 oraz kopiowanie z załączonej warstwy innego poziomu. To nie jest renderowanie do całego obrazu warstwowego. `Ps4Fbo_glRenderbufferStorageMultisample` przyjmuje tylko `samples=0`, bo nie ma rzeczywistego magazynu MSAA. Zgodność próbek, MRT i resolve nadal wymagają osobnych prób. |
| **Tekstury i samplery** | `ps4ogl_fbo.c` obsługuje definiowanie, transfery i generowanie mipmap RGB(A) dla 2D, 3D i 2D array. Refleksja GLSL wybiera właściwą teksturę i deskryptor GPU, ale do sprzętu trafia tylko wybrany poziom bazowy. `Ps4Fbo_glTexStorage*` nadal używa tylko poziomu 0, a ścieżki `CompressedTex*` pomijają dane lub są puste. Pozostają m.in. próbkowanie łańcucha mipmap, generowanie mipmap dla pozostałych celów, pełne filtrowanie 3D, cube, sRGB oraz formaty float/integer. |
| **Sync / zapytania** | Fence zapamiętuje zgłoszone operacje GFX i sDMA; uchwyt jest dostępny we współdzielonych kontekstach. `glWaitSync` czeka po stronie klienta zamiast kolejkować zależność po stronie GPU. `GL_PRIMITIVES_GENERATED` liczy prymitywy przed rasteryzacją w core. `GL_SAMPLES_PASSED` zgłasza 32 bity w core tylko z miniportem udostępniającym `PS4GPU_CAP_GFX3D_OCCLUSION`, a bez niego zero. `GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN` nadal zgłasza zero. Weryfikacja rzeczywistych wyników `ZPASS_DONE` na ścieżce ICD czeka na rozruch z dopasowanym miniportem. |
| **Caps / rozszerzenia** | `Ps4OglNativeGetString` zgłasza faktycznie przyjętą wersję kontekstu i listę rozszerzeń. `glGetStringi` korzysta z tej samej logicznej listy w `ps4ogl.c`. Limity VS geometry/texture i rozszerzenia zależne od niespełnionych etapów są zerowane lub niezgłaszane; sam niepusty adres procedury nie podnosi capability. |

### WGL – osobny kontrakt

- `ps4ogl.spec` eksportuje `Drv*`; `DrvGetProcAddress` zwraca rozszerzenia WGL,
  następnie GL z tablic GL3 i FBO. Klasyczne `wgl*` obsługuje
  [`opengl32/wgl.c`](../../../dll/opengl/opengl32/wgl.c) z tablicą ICD uzyskaną
  z `DrvSetContext`.
- `Ps4OglWglCreateContextAttribsARB` przekazuje wersję/profil do
  `DrvCreateContext` przez TLS i ignoruje wartości flags/layer plane.
  `Ps4OglWglMakeContextCurrentARB` woła `wglMakeCurrent` dla draw DC i
  zapamiętuje read DC; sam getter nie dowodzi odczytu z właściwego drawable.
  Pbuffer jest oparty na kompatybilnym DC i DIB.
- [`WGL_EXT_swap_control`](https://registry.khronos.org/OpenGL/extensions/EXT/WGL_EXT_swap_control.txt)
  pozwala ograniczyć dodatni interwał do maksimum implementacji.
  Interwał należy do okna, domyślnie wynosi `1` i jest wspólny dla jego
  kontekstów. Dodatnie żądania są ograniczane do `1`; wartości ujemne
  i brak bieżącego okna są odrzucane. Nie zgłaszamy `WGL_EXT_swap_control_tear`.
  Bezpośrednia prezentacja i callback DWM odczytują interwał z okna
  docelowego. Próba A/B na PS4 potwierdziła domyślne `1` i oddzielny stan
  okien. Pomiar czasu wywołań `SwapBuffers` nie wykazał blokowania przez
  cały okres odświeżania i nie mierzy odstępów między wyświetlonymi klatkami.
  `opengl32` przekazuje `SyncType` na ścieżce współdzielonej powierzchni
  systemowej, ale preferowana ścieżka tekstury GPU DWM nie używa tej wartości.
  Nie potwierdzono więc sterowania rytmem prezentacji we wszystkich trybach.
  18 grudnia 2026 fizyczna próba OpenGL 1.1 zaliczyła 36/36 próbek okna
  głównego i 54/54 próbek GL/GDI w dziesięciu kolejnych przebiegach. Test
  synchronizuje ostatni `SwapBuffers` przez `glFinish()` przed odczytem ekranu
  GDI; wynik potwierdza rendering i publikację, nie pełne tempo swap-control.
  Po zaklasyfikowaniu chwilowego zamknięcia DMA admission jako `DEVICE_BUSY`
  te same dziesięć przebiegów GL/GDI zakończyło się bez TDR, faultu DMA
  i zwrotu `STATUS_DEVICE_NOT_READY`; damage przeszedł 39/39, blur bez błędu,
  a kolejny warmboot zachował puste kolejki i `faults=0 tdrs=0`. Po aktywacji
  finalnej pary KMD/UMD (`a45e9059…`) wynik odtworzono jeszcze raz: 10/10
  mixed po 54/54, trzy próby VBlank 120/120 i dwa powroty warmboot. Systemowy
  proces PE32 przeszedł primary 36/36 oraz trzy kolejne mixed 54/54. To
  kwalifikuje GL 1.1 i publikację DWM dla 9923, nie GL 2.x/3.x.

### Granice integracji

- **WineD3D jest klientem, nie backendem ICD.** `adapter_gl.c` i `context_gl.c`
  w [`dll/directx/wine/wined3d`](../../../dll/directx/wine/wined3d) tworzą
  kontekst przez WGL, sondują wersje, rozszerzenia i adresy. ps4ogl ma ścieżki
  dopasowane do jego shaderów pomocniczych, FFP i blitów. Poprawny obraz na
  takiej ścieżce nie zastępuje testu ogólnego GL, a poprawny shader testowy nie
  dowodzi zgodności z WineD3D.
- **WDDM 3.2/KMD.** `Ps4OglCreateSharedState` otwiera adapter przez `ps4kmt`.
  BO, fence GFX/sDMA, blit i present idą przez ten interfejs. Na przykład
  [`Ps4KmtGfx3dProgDraw`](../../../sdk/lib/ps4kmt/ps4kmt.c) wypełnia
  nagłówek P43D i wysyła żądanie przez escape; to nie dowód, że każde draw
  idzie przez harmonogram WDDM. Wspólny
  [`ps4_wddm_3d.h`](../../../sdk/include/libernt/drivers/directx/ps4_wddm_3d.h)
  pozostaje bez zmian.
- **WoW64.** [`dll/opengl/CMakeLists.txt`](../../../dll/opengl/CMakeLists.txt)
  buduje ps4ogl dla `amd64` i dla dedykowanego i386 child builda z flagą
  `WOW64_I386_PS4_OPENGL`. `KMTQAITYPE_UMOPENGLINFO`
  w [`d3dkmt.c`](../../../drivers/directx/dxgkrnl/d3dkmt.c) wybiera wpis
  `OpenGLDriverName` lub `OpenGLDriverNameWow` na podstawie bitowości klienta.
  [`ps4gpu.inf`](../../../drivers/directx/ps4gpu/ps4gpu.inf) wskazuje
  `ps4ogl.dll` dla obu bitowości. Warstwa build sprawdza, że binarium i386
  zostaje zbudowane przez child, ma PE `i386` i trafia do SysWOW64. Nadal
  wymagana jest na konsoli sonda faktycznie załadowanego modułu; build nie
  zastępuje testu loadera OpenGL.

## Inkrementy i kryteria odbioru

Każdy kolejny przyrost: jeden kontrakt, przypadek, który najpierw ujawnia
problem, potem przechodzi, oraz wynik pozytywny i negatywny. Tam, gdzie
backend może być atrapą, test hostowy ma sprawdzać argumenty, stan, dane,
sprzątanie i obsługę błędu, a nie przypisywać atrapom wyników sprzętu.

Indeksowany odczyt stanu UBO w `glGetInteger64i_v` nie zawęża już offsetu
ani rozmiaru do 32 bitów i nie nadpisuje wyjścia przy nieprawidłowym
indeksie. `glGetIntegeri_v` ogranicza wynik do zakresu typu zgodnie z
[OpenGL 3.3 Core, §6.1.1–6.1.2](https://registry.khronos.org/OpenGL/specs/gl/glspec33.core.pdf).
Test `ps4ogl.bind_ubo_range` sprawdza poprawne odczyty, niezmienione wyjście
przy błędzie i syntetyczne wartości powyżej 32 bitów bez alokacji takich
buforów. Nie zmieniono zasad wiązania ani limitu dostępnej pamięci.

| Inkrement | Warunek odbioru |
| --- | --- |
| **0. Literały GLSL unsigned – wykonany** | Jednakowy kod PS dla tych samych wartości w zapisie ósemkowym/dziesiętnym/szesnastkowym; odrzucenie `08u` przez parser. |
| **1. GL 1.x / FFP** | Osobne przypadki `Begin/End`, tablic/list, macierzy, oświetlenia/mgły, tekstur i stanu depth/blend. Porównanie wyniku ścieżki Mesa i ścieżki sprzętowej z tą samą sceną, łącznie z przejściem GPU → CPU → GPU i oczekiwanym `glGetError`. |
| **2. GL 2.x / GLSL** | Zestaw GLSL 1.10/1.20 z poprawnym i błędnym źródłem, złączem varyingów o zgodnych i niezgodnych typach oraz kilkoma shaderami pomocniczymi. Sprawdzić refleksję, statusy/logi i parametry draw; nie liczyć podmiany na FFP/blitter jako sukcesu GLSL. |
| **3. GL 3.0/3.1: bufory, FBO i tekstury** | Przyrosty osobno dla VAO/VBO/EBO, PBO `PACK`/`UNPACK`, UBO `std140` i FBO. Na hoście sprawdzić zakresy na granicy bufora, wyrównanie, stride/skip bajt po bajcie, powiązanie po usunięciu i nieudany transfer bez częściowego zapisu. Dla obrazu rozdzielić draw/read, sprawdzić statusy niekompletnych FBO, kolor/depth/stencil, mipy, warstwy, MRT oraz blit/resolve. Transform feedback i pozostałe wymagania 3.0/3.1 śledzić jako osobne braki, dopóki nie przejdą testów. |
| **4. GL 3.2/3.3: profile i draw** | Oddzielne testy core i compatibility dla 3.2 i 3.3: błędy operacji legacy i brak VAO w core, naprzemienne FFP/GLSL w compatibility, osobne obrazy referencyjne dla instancjonowania, atrybutów integer, geometry shaderów i samplerów. Nie uznawać profilu za komplet, gdy brakuje choć jednej wymaganej ścieżki. |
| **5. Sync i zapytania** | Z rejestrowaniem wywołań sprawdzić oczekiwanie na właściwy fence, flagi, timeout, wynik błędu, kolejność i usuwanie; docelowo na backendzie sprawdzić faktyczną kolejność GPU oraz różne wyniki dla pełnego zasłonięcia i widocznych próbek. Brak kontraktu backendu blokuje odbiór sprzętowy. |
| **6. WGL niezależnie od wersji GL** | Testy formatów pikseli, nieprawidłowych atrybutów i `GetLastError`, kontekstów i TLS na dwóch wątkach, współdzielonych obiektów bez przecieku stanu, różnych draw/read DC, cyklu życia pbuffer i swap interval. Dla present mierzyć faktyczny rytm, a nie wartość zwracaną przez getter. Porównać zachowanie WGL z Windows 11 na odpowiadającym profilu. |
| **7. Raportowanie i integracja** | Macierz wymaganych funkcji, błędów, zakresów i efektów dla każdej wersji/profilu oraz osobno WGL. Porównać napisy, enumerację indeksowaną i limity z tym, co ICD wykonuje; powtórzyć sondę WineD3D i rozdzielić amd64 od WoW64. Decyzję o zmianie deklaracji podejmować dopiero na tej podstawie. |

W ramach GL 3.0 `glMapBufferRange` odrzuca zerową długość, nierozpoznane
flagi i niedozwolone kombinacje dostępu zgodnie z
[OpenGL 3.3 Core, §2.9](https://registry.khronos.org/OpenGL/specs/gl/glspec33.core.pdf).
`glFlushMappedBufferRange` wymaga aktywnej mapy z `GL_MAP_FLUSH_EXPLICIT_BIT`
i sprawdza zakres względem początku mapy, nie całego bufora. Regresja hosta
`ps4ogl.map_buffer_range` sprawdza też, że nieudana próba nie zmienia mapy,
a poprawny zapis można odczytać po ponownym mapowaniu. Nie jest to pomiar
synchronizacji GPU.

`glCopyBufferSubData` odrzuca zmapowane źródło lub cel oraz nakładające się
zakresy w tym samym buforze. Ten sam test hosta porównuje dane po odrzuconych
kopiowaniach i po poprawnej kopii między sąsiadującymi zakresami oraz
między różnymi buforami.

`glIsVertexArray` odróżnia nazwę z `glGenVertexArrays` od obiektu po
pierwszym wiązaniu. `glBindVertexArray` odrzuca obce lub usunięte nazwy
bez zmiany wiązania, zgodnie z kontraktem VAO OpenGL 3.3. Test
`ps4ogl.vertex_array` sprawdza cykl życia dwóch nazw i odwiązywanie po
usunięciu aktywnego VAO. WineD3D generuje nazwy przed ich wiązaniem;
wykonanie całej ścieżki WineD3D pozostaje niezweryfikowane.

Kolejny przyrost preprocesora obsługuje `&`, `^` i `|` w `#if` oraz `#elif`,
z zachowaniem priorytetu porównań i operatorów logicznych. Test hosta
`preprocessor_bitwise` wybiera gałąź na podstawie maski i sprawdza
nazwę uniformu widoczną w refleksji (FAIL → PASS). Cała regresja kompilatora
przeszła pod ASan/UBSan: 20/20.

### Zweryfikowany przyrost OpenGL 3.2

- `glGetBufferParameteri64v` zwraca rozmiar i zakres mapowania bez
  zawężania do 32 bitów. Programowalne rysowanie indeksowane rozdziela
  prymitywy przed dodaniem `basevertex`; tryb fixed-function pozostaje
  poza zakresem. Zob. [OpenGL 3.2 Core, §2.8 i §6.1](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `GL_DEPTH_CLAMP` wyłącza cięcie względem bliskiej i dalekiej płaszczyzny.
  Na PS4 przy `glDepthRange(0.25, 0.75)` test `GL_LESS` odrzucił fragment
  o głębokości 0,76 i przyjął fragment o 0,74. `glReadPixels` pobiera
  głębokość ze sprzętowej powierzchni Z32, nie z bufora programowego Mesa:
  pomiar domyślnego framebufferu zmienił się z 1,0 na oczekiwane 0,75.
  Sprawdzono granice kafli, ustawienia `GL_PACK_*`, PBO i niezależne
  powiązania draw/read FBO. Odwrócony zakres głębokości wymaga osobnego
  testu z nowym `ps4gpu.sys`.
- `glReadPixels` odczytuje sprzętowy stencil S8 z osobnej płaszczyzny.
  Obsługuje `GL_STENCIL_INDEX` oraz oba pakowane typy `GL_DEPTH_STENCIL`
  w domyślnym framebufferze core i w obsługiwanych jednopróbkowych FBO.
  Na PS4 rysowanie z wyłączonym zapisem koloru i głębokości
  zapisało `0xCE` w stencil, pozostawiając `0x54` poza geometrią.
  Sprawdzono scissor przecinający granice kafli, ustawienia `GL_PACK_*`,
  bajty obu formatów i błędy PBO. Odczyt pakowany z nazwanego FBO wymaga
  wspólnego obrazu depth/stencil. MSAA i ogólne mieszanie zapisów CPU/GPU
  pozostają poza tym przyrostem. Częściową maskę czyszczenia stencil
  sprawdzono osobno w `MaskedStencil`. Zob. [OpenGL 3.2 Core, §4.3.1](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `glClientWaitSync` rozróżnia timeout i błąd backendu. Regresja hosta
  `ps4ogl.sync_point` sprawdza, że GFX i sDMA używają wspólnego budżetu
  czasu i że sam zakończony fence GFX nie oznacza gotowości sDMA.
  `glWaitSync` ma tymczasowe oczekiwanie po stronie CPU, ograniczone do
  jednej sekundy. Nie spełnia jeszcze kontraktu natychmiastowego powrotu
  w [ARB_sync, §5.2.1](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sync.txt).
- Core odrzuca m.in. `glBegin`/`glEnd`, listy wyświetlania, zunifikowane
  `glGetString(GL_EXTENSIONS)`, rysowanie bez VAO oraz indeksy z pamięci
  klienta. `glGetStringi` nadal działa. Tablicę GL 1.1 zachowanych w core
  poleceń wyznaczono z [Khronos OpenGL Registry](https://github.com/KhronosGroup/OpenGL-Registry/blob/main/xml/gl.xml);
  zob. także [OpenGL 3.2 Core, §2.8–2.10 i dodatek E.2](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
  Rysowanie instancjonowane sprawdza ujemną liczbę instancji, a dla zera
  waliduje wywołanie bez wysłania geometrii.
- `glMultiDrawArrays` i `glMultiDrawElements` wykonują osobne zakresy
  przez istniejącą ścieżkę rysowania; pomijają puste zakresy, a wariant
  indeksowany interpretuje każdy adres jako osobny offset w związanym EBO.
  Wszystkie warianty multi-draw odrzucają ujemne liczności przed wysłaniem
  pierwszego rysowania. `glMultiDrawElementsBaseVertex` stosuje odrębny
  `basevertex` do każdego zakresu; puste wywołanie nadal waliduje typ
  indeksów i VAO. Oba warianty `glDrawRangeElements` odrzucają `end < start`.
- Współdzielone konteksty mają niezależne VAO, bieżące wartości atrybutów,
  powiązania buforów i wybór aktywnego programu. Usunięty VBO/EBO nadal
  renderuje, jeśli pozostaje związany w nieaktywnym VAO lub innym kontekście.
  Skasowany program działa do odpięcia lub zamknięcia ostatniego kontekstu,
  który go używa. Na hoście sprawdzono też ponowne użycie nazwy bufora oraz
  zmianę rozmiaru i porządku tablicy programów przy aktywnym programie.
  Zob. [OpenGL 3.2 Core, §2.11 i dodatek D](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- Kompilacja geometry shadera zgłasza brak obsługi zamiast zwracać sukces,
  po którym linker pomijał ten etap. Te same VS/FS nadal dają się połączyć
  po odpięciu geometry shadera.
- `glTexImage3D`, `glTexSubImage3D` i `glGetTexImage` operują na wszystkich
  wycinkach poziomu 0 tekstur `GL_TEXTURE_3D` i `GL_TEXTURE_2D_ARRAY`.
  Próby porównują bajty sąsiednich wycinków, offsety XYZ, stride, pomijanie
  pikseli, wierszy i obrazów, zamianę kolejności bajtów i granice PBO.
  Odrzucona redefinicja z błędnym PBO zachowuje poprzedni obraz.
- Fragment shadera odczytuje właściwy deskryptor tekstury 3D lub tablicowej,
  także gdy ta sama jednostka ma osobno związaną teksturę 2D. Sprawdzono
  `texture`, `textureSize`, `texelFetch`, `textureLod` dla poziomu 0,
  `textureGrad`, zakres warstw oraz zmianę zawijania R przez sampler.
  Dla tablic współrzędna `0.5` wybiera warstwę 1, także przy liniowym
  filtrowaniu w XY. Nie potwierdzono liniowej interpolacji wzdłuż Z dla 3D.
- `glFramebufferTextureLayer` adresuje pojedynczy wycinek koloru poziomu 0.
  Porównanie całej tekstury po rysowaniu, masce koloru, czyszczeniu ze
  scissorem i blit (1:1 oraz skalowany i odwrócony) potwierdziło, że
  operacje nie zmieniają pozostałych pikseli. Po załączeniu całego obrazu
  przez `glFramebufferTexture`, `glCheckFramebufferStatus` zwraca
  `GL_FRAMEBUFFER_UNSUPPORTED`; sterownik nie traktuje go jako pierwszej warstwy.
  Zob. [OpenGL 3.2 Core, rozdziały 3 i 4](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `glCopyTexSubImage3D` kopiuje z bieżącego read FBO do podanego poziomu
  i wycinka XYZ, niezależnie od powiązania draw FBO i ustawień PBO.
  Potwierdzono odczyt dwóch różnych wierszy domyślnego framebufferu w
  kolejności OpenGL oraz brak zapisu przy błędnej warstwie lub `GL_NONE`.
- Definiowanie, aktualizacja, odczyt i załączanie warstwy obsługują poziomy
  inne niż zero dla `GL_TEXTURE_3D` i `GL_TEXTURE_2D_ARRAY`. `glGenerateMipmap`
  redukuje RGB(A) od `GL_TEXTURE_BASE_LEVEL` do naturalnego końca łańcucha
  lub `GL_TEXTURE_MAX_LEVEL`. Dla 3D redukuje również Z; w teksturze
  tablicowej filtruje warstwy osobno. Porównano dokładne bajty mipmap dla
  wymiarów parzystych i nieparzystych, zachowanie poziomów poza zakresem
  i zapis między mipami. `textureSize` i `texelFetch` z LOD 0 działają na
  wybranym poziomie bazowym. Nie zmieniono ABI P43D: sprzęt nadal nie
  wybiera między poziomami ani nie filtruje pomiędzy nimi. Zob.
  [OpenGL 3.2 Core, §3.8](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- Nazwy i powiązania FBO, selektory odczytu i zapisu oraz PixelStore są
  lokalne dla kontekstu. Tekstury, renderbuffery i samplery nadal można
  współdzielić. Usunięcie nazwy odpina obiekt od powiązań i aktualnie
  związanych FBO tylko w kontekście wywołującym. Odwołania w innych
  kontekstach zachowują ten sam obiekt, także po rozroście tablicy nazw.
  Sonda porównuje dokładne piksele z załączników i tekstur oraz wybór
  warstwy przez aktywny sampler (`GL_REPEAT` albo `GL_CLAMP_TO_EDGE`).
  Wszystkie 32 zgłaszane jednostki można teraz adresować. Sonda próbuje
  jednostki 31 i potwierdza odrzucenie indeksu 32 bez zmiany powiązań.
  To wciąż mniej niż minimum 48 dla 3.2; nie zwiększa też limitu ośmiu
  samplerów kompilatora na shader fragmentów ani nie włącza próbkowania VS.
  Zob. [OpenGL 3.2 Core, §4.4 i dodatek D](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf)
  oraz [ARB_sampler_objects](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sampler_objects.txt).
  Próby przełączają konteksty w jednym wątku; nie dowodzą bezpieczeństwa
  równoległej modyfikacji tego samego obrazu.
- `GL_PRIMITIVES_GENERATED` w core liczy po stronie CPU prymitywy z
  zaakceptowanych wywołań przed rasteryzacją. Sprawdzono instancje,
  multi-draw, restart prymitywów, niepełną geometrię, odrzucony draw do
  niekompletnego FBO oraz cykl życia zapytań w kontekstach współdzielących
  inne obiekty. To nie jest pomiar próbek GPU.
- Bez geometry shadera cztery tryby adjacency pomijają wierzchołki
  sąsiedztwa zgodnie z [OpenGL 3.2 Core, §2.6](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
  Oba tryby trójkątów dały identyczne obrazy jak zwykłe odpowiedniki.
  Indeksowana próba restartu zachowała `basevertex` i wartości
  `gl_VertexID` w obu segmentach. Oba tryby linii dały poprawne liczniki,
  lecz bez pikseli, tak samo jak zwykłe linie. Kandydat `ps4gpu.sys`
  ustawia szerokość jednego piksela w `PA_SU_LINE_CNTL` na podstawie
  [rejestrów AMD GFX 7.2](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/amd/include/asic_reg/gca/gfx_7_2_d.h)
  i kodowania 12.4 w [RadeonSI](https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/gallium/drivers/radeonsi/si_state.c).
  Przyczyna nie została jeszcze potwierdzona na sprzęcie z tym miniportem.
- `GL_RASTERIZER_DISCARD` nie zapisuje koloru, głębokości ani stencil
  podczas programowalnego rysowania i poleceń `Clear`/`ClearBuffer*`.
  Licznik wygenerowanych prymitywów nadal działa, a niekompletny FBO
  nadal wywołuje błąd. Potwierdzono ponowne rysowanie po wyłączeniu stanu.
  Zob. [OpenGL 3.2 Core, §3.1 i §4.4.4](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `GL_SAMPLES_PASSED` w parze ICD/miniport korzysta z istniejących pakietów
  `ZPASS_DONE`. Prywatne polecenie draw podaje osobny uchwyt BO oraz
  sprawdzany offset wyniku. ICD czyta pary liczników RB dopiero po fence
  GFX, sumuje różnice i odrzuca niekompletne migawki. Długi pomiar
  obraca BO co 256 draw. Sonda wymaga m.in. 64 widocznych próbek bez
  zapisu koloru, zera przy odrzuceniu przez depth lub discard i wyniku
  `257 × 64` po zmianie BO. Na działającym miniporcie potwierdzono
  wykrywanie braku tej funkcji, nie pomiar sprzętowy.
- `glBeginConditionalRender`/`glEndConditionalRender` w core używają
  wyniku `GL_SAMPLES_PASSED` zgodnie z §2.15. Gdy predykat jest zerowy,
  draw i `Clear`/`ClearBuffer*` nie zapisują wyniku, a draw nie zwiększa
  licznika prymitywów. Odczyt pikseli oraz walidacja FBO działają nadal.
  Tryby `NO_WAIT` mogą wykonać polecenia bezwarunkowo, jeśli fence nie
  jest gotowy; tryby regionalne używają wyniku dla całego obrazu.
  Potwierdzono zachowanie pustego zapytania, błędy API i kontynuację
  renderowania po końcu zakresu. Nie sprawdzono jeszcze niezerowego
  predykatu z pomiaru GPU.
- `glProvokingVertex` przechowuje wybór osobno dla każdego kontekstu
  i odrzuca nieprawidłowy tryb bez zmiany stanu. W nowej parze ICD
  przekazuje wybór `LAST` do `PA_SU_SC_MODE_CNTL.PROVOKING_VTX_LAST`
  w draw core; istniejące polecenia D3D bez tej flagi pozostają bez
  zmiany. Płasko cieniowany fan jest rozwijany tak, by pierwszy tryb
  wybierał wierzchołek obwodu, nie środek, bez zmiany kolejności
  obchodzenia trójkąta. To ścieżka negocjowana z miniportem; na
  dotychczasowym potwierdzono izolację i walidację, nie poprawę pikseli.
- `glTexBuffer` utrzymuje odwołanie do współdzielonego obiektu bufora,
  nie tylko jego nazwę. Nadpisanie lub ponowna alokacja bufora jest
  widoczna przy następnym rysowaniu bez powtórnego dołączania.
  `samplerBuffer`, `isamplerBuffer` i `usamplerBuffer` odczytują
  typowane elementy GFX7 przez `texelFetch`; `textureSize` zwraca ich
  liczbę, ograniczoną do 65536. Dane na czas rysowania trafiają do
  istniejącego pierścienia uploadu z fence. Potwierdzono formaty R, RG
  i RGBA z tabeli 3.15 OpenGL 3.2, w tym dokładne wartości i domyślne
  kanały w typach całkowitych i zmiennoprzecinkowych.
- Shader wierzchołków korzysta z istniejącej tablicy zasobów polecenia
  draw, także gdy shader fragmentów czyta inne deskryptory. Na PS4
  sprawdzono pobieranie pozycji i koloru z tekstur buforowych,
  próbkowanie obrazów 2D i 3D oraz odczyt warstw tekstury 2D array.
  Zwykłe `texture` i `textureOffset` używają bazowego LOD w shaderze
  wierzchołków, bez pochodnych ekranowych. Nie zmieniono układu
  polecenia ani formatu deskryptorów miniportu.
- W core `glLinkProgram` nie zastępuje odrzuconego programu heurystyką
  legacy: `GL_LINK_STATUS` jest fałszywy, a log zawiera diagnostykę GCN.
  Nieudane ponowne linkowanie zachowuje aktywny kod i wartości uniformów
  dopóki program nie zostanie odłączony. Ponowne `glUseProgram` wymaga
  udanego linkowania. Potwierdzono brak `main`, zachowanie pikseli po
  relinku i powrót do rysowania po naprawieniu źródła. Zob.
  [OpenGL 3.2 Core, §2.11](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- Kompilator przydziela deskryptory filtrujące niezależnie od slotów
  SRV i współdzieli ten przydział między VS i FS. `textureSize` i
  `texelFetch` nie zużywają takiego deskryptora. Piąty niezależny sampler
  filtrujący przekracza możliwości bieżącej ścieżki i w core powoduje
  błąd linkowania zamiast użycia cudzego filtrowania lub zawijania.
  Nie zmieniono ABI miniportu: potok nadal ma osiem SRV i cztery
  deskryptory filtrujące na polecenie draw.

Na PS4 Slim lokalny kandydat `VolumeMips` przeszedł 213/213 sprawdzeń i sześć scen
`glmark2 --validate` w trybie legacy. W kolejnych próbach A/B wynik poprawił
się z 139/153 do 153/153 dla transferów 3D i 2D array, z 153/161 do 161/161
dla wyboru deskryptora, z 164/167 do 167/167 dla brzegowych przypadków GLSL,
z 171/185 do 185/185 dla pojedynczej warstwy FBO i z 185/187 do 187/187
dla skalowanego blitu. Kopia do warstwy: 187/193 → 193/193; osobne poziomy,
generowanie i przypadki brzegowe: 195/213 → 213/213.
Izolacja FBO, PixelStore i renderbufferów: 217/223 → 223/223
(`FramebufferObjects`); jednostki tekstur i ich powiązania: 227/231 →
231/231 (`TextureBindings`); powiązania i parametry samplerów: 235/241 →
241/241 (`SamplerBindings`). `CombinedTextureUnits` przeszedł 264/264
sprawdzeń i sześć scen legacy; poprzedni build odrzucał jednostkę 31, więc
sonda pomijała zależne próby próbkowania z tej jednostki.
`PrimitiveQueries`: 268/282 → 282/282. `Adjacency`: 283/288 → 286/288;
nie przechodzą dwa przypadki obrazu linii. Po dodaniu próby `gl_VertexID`
ten sam binarny test dał 291/296 na `Adjacency` i 294/296 na
`RasterizerDiscard`; trzy różnice dotyczą stanu discard, jego efektu na
bufory i błędu `ClearBufferfi`. Z uruchomionym starszym miniportem:
`OcclusionPair` 295/297, `ConditionalRender` 308/310; nadal nie
przechodzą dwa obrazy linii. Ta sama sonda rozszerzona o płaskie
cieniowanie dała 312/320 na `ConditionalRender` i 315/320 na
`ProvokingVertex`. Trzy pozostałe błędy płaskiego cieniowania dotyczą
paska trójkątów w obu trybach i wachlarza w trybie `LAST`. Wymuszenie okluzji dodaje
jeden błąd braku funkcji (314/320).
Przyrost tekstur buforowych poprawił wynik z 321/407 do 402/407
(`TextureBuffer`), w tym wszystkie 30 formatów: metadane i dokładne
RGBA. Shader wierzchołków z teksturami buforowymi: 404/410 → 405/410
(`VertexTextureBuffer`). Tekstury obrazowe w shaderze wierzchołków:
406/417 → 412/417 (`VertexSampling`). Nowe porównanie obrazów
obejmuje bazowy LOD, przesunięcie texela, `textureLod` dla 3D,
`textureSize` i `texelFetch` dla 2D array oraz nadpisanie trybu
zawijania przez obiekt samplera. Pięć niezaliczonych przypadków
pozostało bez zmiany (dwa obrazy linii i trzy flat shading). Ta sama
rozszerzona sonda dała 418/429 na `VertexSampling`, 422/429 na
`LinkDiagnostics` i 424/429 na `SamplerDescriptors`. Ostatnie dwie
poprawione próby porównują dokładne piksele przy zamianie trybów
`REPEAT` i `CLAMP_TO_EDGE` między VS i FS (sloty SRV 0 i 4).
Ten ICD przeszedł sześć scen `glmark2 --validate` w trybie legacy.
ICD, sondę `ps4-gl32-sampler-descriptor-probe.exe` i manifest
zweryfikowano w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\SamplerDescriptors`;
próby działają z uruchomionym starszym miniportem, bez restartu.

`FragmentLocations` dodaje `glBindFragDataLocation` i `glGetFragDataLocation`.
Linker rezerwuje zakresy aktywnych tablic i wyjść o jawnej lokalizacji przed
automatycznym przydziałem. Kolizja raportuje błąd linkowania, nie zmieniając
programu już związanego z kontekstem. Zmiany przypisań obowiązują dopiero po
udanym linkowaniu. Na PS4 ta sama sonda dała 427/445 na `SamplerDescriptors`
i 440/445 na `FragmentLocations`; niezaliczone pozostały dwa obrazy linii
i trzy próby flat shading. Logiczne wyjście 0 zapisuje dokładne niebieskie
RGBA `(0,0,255,255)` do `GL_COLOR_ATTACHMENT1`, nie zmieniając załącznika 0.
Prywatny transport uruchomionego miniportu konfiguruje tylko MRT0, więc ICD nie emituje eksportów
do pozostałych sprzętowych slotów: bez tego ograniczenia odczyt zwracał
magenta `(255,0,255,255)`. Nie jest to obsługa sprzętowego MRT.
ICD, sondę i manifest zweryfikowano w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FragmentLocations`; przeszły też
wszystkie sześć scen legacy.

`IndexedColorMasks` przenosi maski `glColorMaski` do kontekstu i przywraca
wspólną maskę wszystkich slotów po `glColorMask`. `glClear` i
`glClearBufferfv` wybierają maskę według numeru bufora rysowania, nie
numeru załącznika. Przy zamienionym przypisaniu załączników odczyt na PS4
potwierdził odrębne kanały R i G oraz zachowanie zamaskowanych kanałów.
Kontekst współdzielący obiekty zachował własne maski. Wynik tej samej sondy
to 443/456 → 451/456; pięć znanych błędów rasteryzacji pozostało bez zmiany.
Pakiet z manifestem znajduje się w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\IndexedColorMasks`.

`IndexedBlendEnable` przechowuje stan `glEnablei(GL_BLEND, ...)` osobno
dla każdego bufora rysowania i kontekstu. Zwykłe `glEnable/glDisable`
aktualizuje wszystkie sloty. Na PS4 odczyt pikseli potwierdził, że
włączenie mieszania w slocie 1 nie zmienia rysowania w slocie 0.
Ta sama sonda dała 459/473 → 468/473; pozostało pięć znanych błędów
rasteryzacji. Pakiet i manifest są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\IndexedBlendEnable`.

`SparseMrt` dodaje osobne polecenie programowalnego rysowania dla ośmiu
slotów, używane tylko po wykryciu tej możliwości w miniportcie. Nie zmienia
ABI poleceń WDDM ani dotychczasowej ścieżki MRT0. Kompilator pakuje
eksporty GCN bez luk, ale zachowuje logiczne pozycje w masce CB. Miniport
sprawdza format i zakres każdego bufora, uwzględnia indeksowaną maskę
koloru i włączenie mieszania oraz przypisuje ten sam fence wszystkim
użytym buforom. `glDrawBuffers` odrzuca zduplikowany cel bez zmiany
mapowania i po `n = 0` wybiera `GL_NONE`.

Na hoście przeszło dziewięć regresji `ps4ogl.*` oraz 23 próby GLSL → GCN.
Na PS4 z dotychczasowym miniportem nowe ICD przeszło sześć scen legacy.
Rozszerzona sonda dała 478/490 → 481/490. Poprawiły się trzy próby
`glDrawBuffers`; pozostały cztery próby zapisu do sprzętowych slotów
2/7 i pięć wcześniejszych prób rasteryzacji. **Nie potwierdza to MRT
na sprzęcie.** Para AMD64, sonda i manifest są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\SparseMrt`. Uruchomić kopię
LiberNT z tym `ps4gpu.sys` z osobnego nośnika z możliwością przywrócenia
sterownika. Z katalogu pakietu uruchomić `ps4-gl32-mrt-probe.exe --require-mrt`.
Jedno wywołanie ma zapisać dokładne kolory do załączników przez sloty
0, 2 i 7. Sonda sprawdza też maski, mieszanie, odłączenie slotu 0
i odrzucanie fragmentów przez test głębokości.

`Mip2D` dodaje niezależne obrazy RGB(A) dla poziomów `GL_TEXTURE_2D`, w tym
transfery PBO, `glCopyTexImage2D` i `glCopyTexSubImage2D`, załączniki FBO
oraz generowanie od `GL_TEXTURE_BASE_LEVEL` do `GL_TEXTURE_MAX_LEVEL`
lub obrazu 1 × 1. Sonda na tym samym miniportcie dała 470/489 dla
`SparseMrt` i 484/489 dla `Mip2D`, bez nowych niezaliczonych prób.
Zaliczyła dokładny odczyt pikseli po generowaniu, transferze PBO, kopiowaniu
i rysowaniu do niezerowego poziomu oraz `texelFetch` z wybranego poziomu
bazowego. Pięć niezaliczonych prób nadal dotyczy linii adjacency i konwencji
provoking vertex. Sześć scen legacy `glmark2 --validate` przeszło.
`ps4ogl.dll`, `ps4-gl32-mip2d-probe.exe` i manifest znajdują się w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Mip2D`; nie wymagają podmiany
miniportu. To nie jest jeszcze próbkowanie wielu poziomów: obecny deskryptor
udostępnia jeden obraz, niezależnie od liczby zapisanych poziomów.

`NativeMip2D` to kandydat implementacji natywnego próbkowania wielu
poziomów RGB(A) 2D w profilu core. Tylko po uzgodnieniu możliwości z miniportem ICD
pakuje łańcuch od wybranego poziomu bazowego w jeden bufor, odtwarza go po
zmianie obrazu i czeka na zakończenie użycia poprzedniej kopii przez GPU.
Miniport przed ustawieniem `LAST_LEVEL`, `POW2_PAD` i indeksu tilingu
sprawdza wymiary, pitch, wyrównanie i dostępny zakres bufora. Układ
`LINEAR_ALIGNED` wynika z reguł CIK w [Mesa AddrLib 1] oraz pól
deskryptora w [nagłówku GFX7.2]. Nie zmieniono deskryptorów zwykłych
poleceń WDDM ani ścieżki legacy.

Zbudowano parę AMD64, a dziesięć regresji hosta `ps4ogl.*` przeszło.
Na PS4 z dotychczasowym miniportem próba wymuszająca natywne mipmapy
oraz kompletność tekstur zaliczyła 501/514: oba shadery się zlinkowały,
lecz bez nowego miniportu osiem porównań pikseli zależnych od
natywnego łańcucha nie przeszło, obok pięciu znanych błędów rasteryzacji.
**Nie potwierdza to działania nowego układu na GPU.** Parę, sondę
i manifest zweryfikowano po odczycie z
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\NativeMip2D`. Po uruchomieniu
dopasowanego `ps4gpu.sys` z odzyskiwalnego nośnika wykonać w tym katalogu
`ps4-gl32-native-mip2d-probe.exe --require-native-mips`. Sonda sprawdza
dynamiczny LOD w VS i FS, filtrowanie trójliniowe, pochodne, granice
łańcucha oraz aktualizacje obrazu po zapisie CPU i czyszczeniu FBO.

`TextureCompleteness2D` kieruje `sampler2D` w profilu core do jawnego
wiązania `GL_TEXTURE_2D`, zamiast korzystać z beztypowego wyboru
pozostawionego dla legacy. Używa nieprzezroczystej czerni, gdy brakuje
obrazu bazowego lub jest pusty, albo gdy efektywny filtr wymaga mipmap
o brakujących bądź niezgodnych poziomach. To zachowanie wynika z
[OpenGL 3.2 core] (§2.11.4, §3.8.12 i §3.9.2); obiekt samplera może
zmienić kompletność według [ARB_sampler_objects]. Wykrywanie
niekompletności nie wymaga natywnego łańcucha ani nowego miniportu.
Na PS4 sonda `--check-2d-completeness` przeszła **488/502 → 497/502**,
łącznie z dokładnymi pikselami z VS i FS. Pięć wcześniejszych błędów
rasteryzacji pozostało bez zmiany. Pakiet app-local z manifestem jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCompleteness2D`.

`TextureRectangle` wybiera osobne wiązanie `GL_TEXTURE_RECTANGLE` w
profilu core i obsługuje współrzędne w pikselach także w vertex shaderze.
Nowy obiekt zaczyna z filtrem `GL_LINEAR` i `GL_CLAMP_TO_EDGE`.
Odrzucenie nieprawidłowego filtra, zawijania lub poziomu bazowego nie
zmienia poprzedniego stanu. Niezgodny sampler lub brak obrazu daje
czarny piksel z alfą 1, nie obraz przypięty do `GL_TEXTURE_2D`.
Ta sama sonda z `--check-2d-completeness --check-rectangle` dała
497/508 przed zmianą i 510/515 po zmianie; wcześniej brak linkowania
uniemożliwiał siedem porównań pikseli. Wszystkie 13 nowych prób
zaliczono, a pięć znanych wyników rasteryzacji nie zmieniło się.
Sześć scen legacy `glmark2 --validate` przeszło. Pakiet, sonda i
manifest są w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureRectangle`.

`Texture1D` dodaje w profilu core odrębne wiązanie i refleksję
`sampler1D`, skalarne współrzędne w VS i FS oraz obrazy RGB(A) 1D.
Poziomy mipmap można definiować, aktualizować, generować i odczytywać.
Wybrany poziom działa jako źródło próbkowania i jako cel FBO, również
przy kopiowaniu obrazu. Brak kompletnego obrazu daje czarny piksel z
alfą 1. Natywne filtrowanie całego łańcucha 1D nie jest obsługiwane.
Na PS4 z dotychczasowym miniportem ta sama sonda z
`--check-2d-completeness --check-rectangle --check-1d` dała **512/533 →
528/533**. Wszystkie 18 prób 1D przeszło, w tym zapis koloru GPU do
niezerowego poziomu FBO; pozostało pięć wcześniejszych błędów
rasteryzacji. Sześć scen legacy `glmark2 --validate` przeszło.
DLL, sonda i manifest zweryfikowane po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Texture1D`.

`Texture1DArray` dodaje osobne wiązanie `GL_TEXTURE_1D_ARRAY` i
`sampler1DArray` w VS i FS. Obraz RGB(A) ma po jednym rzędzie na
warstwę; generowanie mipmap zmniejsza szerokość, ale zachowuje liczbę
warstw. `glCopyTexSubImage2D` mapuje kolejne wiersze FBO na warstwy,
a `glFramebufferTextureLayer` pozwala czytać, czyścić i renderować
do pojedynczej warstwy. Ścieżka używa istniejącego deskryptora 1D array
w miniportcie; próbkowanie nadal obejmuje tylko wybrany poziom bazowy.
Na PS4 ta sama sonda z `--check-2d-completeness --check-rectangle
--check-1d --check-array1d` dała **529/542 → 551/556**. Przed zmianą
brak linkowania ograniczył liczbę prób; po zmianie przeszły wszystkie
23 próby tablic 1D i sześć scen legacy `glmark2 --validate`, a pięć
wcześniejszych błędów rasteryzacji pozostało. DLL, sonda i manifest
zweryfikowane po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Texture1DArray`.

`TextureCube` dodaje osobne obrazy RGB(A) dla sześciu ścian mapy
sześciennej na każdym poziomie. Obsługuje generowanie mipmap, wybraną
ścianę FBO i kopiowanie do niej. `samplerCube` próbuje odczyt wybranego
poziomu bazowego przez istniejący deskryptor GFX7. W VS i FS jawne
gradienty uwzględniają rzutowanie na ścianę; brak wymaganej ściany
lub poziomu daje nieprzezroczystą czerń.
Na PS4 ta sama sonda z `--check-cube` i poprzednimi przełącznikami
dała **551/568 → 581/586**; wcześniej nie linkował się shader VS, po
zmianie zaliczono 30 prób map sześciennych i sześć scen legacy.
Nadal pozostaje pięć wcześniejszych błędów rasteryzacji. DLL, sonda
i manifest są w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCube`.
Ta wersja nie obejmuje filtrowania całego łańcucha mipmap cube ani
przełączania trybu seamless.

`TextureCubeSeamless` respektuje `GL_TEXTURE_CUBE_MAP_SEAMLESS` bez
ponownego linkowania programu. Przy wyłączonym trybie filtr zawija
współrzędne w obrębie wybranej ściany; przy włączonym pobiera próbki
także z sąsiedniej ściany. Na PS4 cztery próby `--check-seams` sprawdziły
dokładny kolor przy krawędzi w VS i FS oraz powrót do poprzedniego
trybu. Łączny wynik wzrósł z **583/590 do 585/590**; pozostało pięć
wcześniejszych błędów rasteryzacji. Sześć scen legacy przeszło.
DLL, sonda i manifest zweryfikowane po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCubeSeamless`.
Natywne filtrowanie całego łańcucha mipmap cube pozostaje nieobsługiwane.

`LayeredFramebuffer` obsługuje podpięcie całego poziomu koloru RGB(A)
przez `glFramebufferTexture` dla tablic 1D/2D, tekstur 3D i map
sześciennych. `glClear` i `glClearBuffer*` czyszczą wszystkie warstwy
z zachowaniem scissora i maski koloru. Rysowanie bez geometry shadera,
odczyt i blit kolorów używają warstwy zero. Brak obrazu lub ściany
daje niekompletne podpięcie; mieszanie podpięć warstwowych z
jednowarstwowymi lub różnych celów warstwowych koloru daje
`GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS`.
Na PS4 sonda z `--check-layered` i wcześniejszymi przełącznikami
przeszła z **585/621 do 616/621**; wszystkie 31 nowych prób i sześć
scen legacy przeszło, a pięć wcześniejszych błędów rasteryzacji
pozostało. DLL, sonda i manifest zweryfikowane po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\LayeredFramebuffer`.
Podpięcia warstwowe depth/stencil i wybór warstwy przez geometry
shader nie są obsługiwane.

`SamplerOverloads` sprawdza typ i liczbę argumentów GLSL przed
alokacją rejestrów GCN dla próbkowania. Błędne wywołania, m.in.
`textureProj` dla tablic i `texelFetch` z pozycją zmiennoprzecinkową,
kończą linkowanie z diagnostyką zamiast wygenerować nieprawidłowy
odczyt. Na PS4 sonda `--check-overloads` wraz z poprzednimi próbami
przeszła z **622/639 do 634/639**. Przeszło 12 przypadków odrzucenia
i pięć porównań pikseli dla poprawnych wywołań; pozostało pięć
wcześniejszych błędów rasteryzacji. Sześć scen legacy przeszło.
Kod porównań `sampler2DShadow` zachowuje teraz jawne gradienty i bias;
kodowanie instrukcji potwierdzono z LLVM, a odczyt głębi na PS4
sprawdzono później w `FloatDepthTextures`. Pakiet z manifestem jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\SamplerOverloads`.

`FloatDepthTextures` dodaje obrazy `GL_TEXTURE_2D` o formacie
`GL_DEPTH_COMPONENT32F` w profilu core. Transfery
`GL_DEPTH_COMPONENT`/`GL_FLOAT` i odczyt z FBO używają tego samego
układu kafli Z Liverpool 8×8. Można podpiąć poziom inny niż zero
i próbkować wybrany poziom przez zwykły sampler lub `sampler2DShadow`.
Na PS4 ta sama sonda z `--check-depth-textures` przeszła z
**637/655 do 650/655**: zaliczono m.in. porównania głębi z gradientem
i bias, czyszczenie części FBO oraz transfery PBO z zamianą bajtów.
Poziom tekstury i podpięcie FBO raportują typ `GL_FLOAT`.
Pozostało pięć wcześniejszych błędów rasteryzacji. Sześć scen legacy
`glmark2 --validate` przeszło. DLL, sonda i manifest zweryfikowane
po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FloatDepthTextures`.
Generowanie i filtrowanie łańcucha mipmap głębi, inne formaty transferu
i warstwowe podpięcia głębi nie są objęte tym przyrostem. Kopiowanie
`CopyTex*` sprawdzono w `CopyDepthTextures`.

`Srgb2D` obsługuje `GL_SRGB8` i `GL_SRGB8_ALPHA8` w teksturach 2D
profilu core. Liverpool dekoduje RGB przed filtrowaniem, niezależnie od
`GL_FRAMEBUFFER_SRGB`; alfa pozostaje liniowa. Generowanie mipmap
uśrednia liniowe RGB, ponownie je koduje i pozwala próbkować wybrany
poziom. Własny FBO z pojedynczym celem sRGB koduje wynik rysowania
i czyszczenia oraz linearyzuje kolor docelowy podczas mieszania, gdy
`GL_FRAMEBUFFER_SRGB` jest włączone.
Na PS4 ta sama sonda z `--check-srgb` przeszła z **654/671 do 666/671**.
Zaliczono wszystkie 16 prób sRGB i sześć scen legacy `glmark2 --validate`;
pozostało pięć wcześniejszych błędów rasteryzacji. DLL, sonda i manifest
zweryfikowane po odczycie są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Srgb2D`.
Ten przyrost nie obejmuje sprzętowego filtrowania łańcucha sRGB ani MRT
z celem sRGB. Domyślne okno sprawdzono w `DefaultFramebufferSrgb`.
Konwersja przy `glBlitFramebuffer` nie jest wymagana przez
[OpenGL 3.2 core] (§4.3.2).

`DepthStencilBlit` obsługuje `glBlitFramebuffer` dla pojedynczej próbki
w profilu core. Kopiuje wybrane płaszczyzny Z i S8 Liverpool, także między
własnym FBO i domyślnym framebufferem. Zachowuje niekopiowaną płaszczyznę,
respektuje scissor i granice źródła, obsługuje skalowanie `GL_NEAREST`
oraz odbicie. Odrzuca `GL_LINEAR` i niezgodne formaty głębi lub stencila.
Ta sama sonda z `--check-depth-blit` na PS4 przeszła z **667/681 do 676/681**:
zaliczono m.in. zwykłe i odwrócone kopie, dokładny odczyt `GL_DEPTH_COMPONENT32F`
na niezerowym poziomie oraz rysowanie z testem skopiowanej głębi i stencila.
Pozostało pięć wcześniejszych błędów rasteryzacji; wszystkie sześć scen
legacy `glmark2 --validate` przeszło. Pakiet zweryfikowany po odczycie jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DepthStencilBlit`.
Blit i resolve wielopróbkowej głębi i stencila pozostają poza tym przyrostem.

`CopyDepthTextures` dodaje `CopyTexImage2D` i `CopyTexSubImage2D` dla
`GL_DEPTH_COMPONENT32F` w profilu core, także na niezerowym poziomie.
Obie operacje pobierają głębię z `GL_READ_FRAMEBUFFER` niezależnie od
bufora koloru, scissora i stanu unpack. Nieudana redefinicja zachowuje
poprzedni obraz. Ta sama sonda z `--check-copy-depth` na PS4 przeszła
z **677/689 do 684/689**, m.in. dla kopii przekraczającej kafle Z,
podobszaru tekstury i kolejności wierszy w domyślnym framebufferze.
Pozostało pięć wcześniejszych błędów rasteryzacji. Sześć scen legacy
`glmark2 --validate` przeszło. Pakiet zweryfikowany po odczycie jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\CopyDepthTextures`.

`DefaultFramebufferSrgb` używa sRGB również w domyślnym framebufferze
kontekstu core. Kodowanie załącznika odpowiada możliwości zgłaszanej przez
WGL; `GL_FRAMEBUFFER_SRGB` steruje konwersją RGB przy rysowaniu, mieszaniu
i czyszczeniu. Na PS4 z `--check-default-srgb` wynik A/B wzrósł z
**685/696 do 691/696**, bez nowych błędów. Przy włączonej konwersji
mieszanie dało `(137,137,137,191)` zamiast `(64,64,64,191)`, a wyłączenie
konwersji zachowało surowe RGBA. Przeszło sześć scen legacy.
Pakiet zweryfikowany po odczycie jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DefaultFramebufferSrgb`.
Odczyt pikseli potwierdza zawartość bufora okna, nie tor monitora przez HDMI.

`DepthScalars` rozszerza `glTexImage2D`, `glTexSubImage2D` i `glGetTexImage`
dla D32F o `GL_HALF_FLOAT` oraz skalarne typy całkowite. Zapis normalizuje
liczby całkowite i ogranicza głębię do `[0, 1]`; odczyt zachowuje
wartości subnormalne half, uwzględnia zamianę bajtów i nie nadpisuje
wypełnienia w PBO. Na PS4 z `--check-depth-scalars` wszystkie pięć nowych
prób zmieniło wynik z FAIL na PASS; łącznie **691/701 → 696/701**.
Pozostałe pięć błędów rasteryzacji bez zmian. Przeszło sześć scen
legacy. Pakiet zweryfikowany po odczycie jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DepthScalars`.

`CompiledSource` oddziela tekst zwracany przez `glGetShaderSource` od
wersji używanej przez linker. Samo `glShaderSource` nie zmienia kodu
pojedynczego etapu ani kodu etapu złożonego z kilku obiektów. Po
`glCompileShader` link korzysta z nowej wersji; nieudana kompilacja
blokuje nowy link, ale nie zmienia już zainstalowanego programu.
Próba PS4 z `--check-compiled-source` poprawiła wynik **701/708 → 703/708**:
po samej edycji fragment nadal rysował na zielono, po kompilacji na
niebiesko, a wyczyszczenie edytowalnego źródła etapu wierzchołków nie
psuło linkowania do czasu ponownej kompilacji. Sześć scen legacy przeszło.
Pakiet jest w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\CompiledSource`.

`FlatTriangles` zachowuje `gl_VertexID` przy zamianie wachlarza bez płaskich
wejść na indeksowaną listę trójkątów. Sonda sprawdza piksel wewnątrz
każdego z dwóch trójkątów: dla `glDrawArrays` z `first = 2` oraz dla
`glDrawElements` z przestawionymi indeksami i atrybutem pozycji. Na
działającym miniportcie obie próby zmieniły wynik z FAIL na PASS
(**719/741 → 721/741**, pozostałe 20 niepowodzeń bez zmian). Przeszło też
sześć scen legacy. Ścieżkę płaskiego wachlarza na starym miniportcie
pozostawiono bez zmian.

Na starym miniportcie dwa cykliczne przesunięcia indeksów listy trójkątów
nie zmieniały koloru wybranych pikseli: `(16,16)` był czerwony, a `(48,48)`
żółty. Kod ustawiał `FLAT_SHADE` dla wejść PS, ale zerował globalne
`SPI_INTERP_CONTROL_0.FLAT_SHADE_ENA`. Nowy `ps4gpu.sys` ustawia tę bramkę
dla programowalnego PS; test strumienia PM4 odróżnia ten zapis od starego
i sprawdza wyzerowanie dla shadera zastępczego. Płaskie listy, paski
i wachlarze nadal wymagają odczytu pikseli po rozruchu z tym miniportem.

`CompileSyntax` używa parsera GLSL przy `glCompileShader` w profilu core.
Błędy składni i aktywne `#error` ustawiają `GL_COMPILE_STATUS` na `GL_FALSE`
i trafiają do logu shadera bez wywoływania linkera. Poprawny obiekt
pomocniczy bez `main()` nadal się kompiluje; nieaktywne gałęzie
preprocesora są pomijane. Na PS4 z `--check-compile-syntax` wszystkie trzy
nowe próby odrzucenia błędnego źródła przeszły z FAIL na PASS
(**722/745 → 725/745**; pozostałe niepowodzenia bez zmian). Przeszło też
sześć scen legacy. ICD, sonda i manifest sprawdzony przez SFTP są w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\CompileSyntax`; pakiet nie
zawiera miniportu.

`ColorPack` sprawdza cały zakres `glReadPixels` przed zapisem do PBO.
Za mały, zamapowany lub niewyrównany bufor powoduje
`GL_INVALID_OPERATION` bez częściowego zapisu. Poprawny odczyt zachowuje
bajty pomijane przez `PACK_SKIP_*` i odstęp między wierszami; dla RGB565
`GL_PACK_SWAP_BYTES` odwraca bajty całego elementu. Próba PS4
`--check-color-pack` sprawdza też kolejność wierszy w domyślnym
framebufferze. Wynik wzrósł z **727/752 do 732/752**, bez nowych
niepowodzeń. Sześć scen legacy przeszło. Pakiet ICD i sondy sprawdzony
po odczycie jest w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorPack`.

`ColorScalars` rozszerza odczyt z buforów koloru opartych na BGRA8:
`BYTE`, `SHORT`, `UNSIGNED_SHORT`, `INT` i `UNSIGNED_INT` używają
konwersji z tabeli 4.9 [OpenGL 3.2 core], a `GREEN` i `BLUE` zapisują
tylko wybrany kanał. Próba `--check-color-scalars` porównuje dokładne
bajty w pamięci klienta i w PBO, w tym zamianę bajtów osobno w każdym
kanale. Na PS4 z dotychczasowym miniportem wynik wzrósł z **732/760
do 740/760**, bez nowych niepowodzeń; sześć scen legacy przeszło.
Zweryfikowany pakiet ICD i sondy jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorScalars`.

`PackedColor` pakuje odczyty z BGRA8 do RGB332 i RGB10_A2 (także
`_REV`) oraz R11F_G11F_B10F i RGB9_E5. RGB332 zapisuje jeden bajt na
piksel; w profilu core odczyt przez FBO lub PBO odrzuca niedozwolone
pary formatu i typu pakowanego z tabeli 3.5 [OpenGL 3.2 core].
`--check-packed-color` porównuje słowa wynikowe, bajty sąsiadujące
i przerwy między wierszami PBO. Na PS4 z dotychczasowym miniportem
wszystkie 11 nowych prób przeszło z FAIL na PASS (**740/771 →
751/771**), a lista pozostałych błędów nie zmieniła się. Sześć scen
legacy przeszło. Sprawdzony
pakiet ICD i sondy: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\PackedColor`.
Te odczyty nie zwiększają precyzji powierzchni źródłowej; nie zastępują
natywnych powierzchni 10-bitowych ani zmiennoprzecinkowych.

`DefaultColor` stosuje ten sam konwerter w profilu core do odczytu do
pamięci klienta z tylnego bufora okna. Synchronizuje bufor przed
konwersją, zachowuje kolejność wierszy OpenGL i parametry `PACK_*`.
Niepoprawny typ, format całkowity dla bufora znormalizowanego oraz
`READ_BUFFER=NONE` kończą się błędem bez zapisu. Na PS4 z dotychczasowym
miniportem `--check-default-color-read` poprawił wynik z **751/776
do 756/776**, bez innych zmian; sześć scen legacy przeszło.
Pakiet zweryfikowany przez SFTP jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DefaultColor`. Odczyt
przedniego bufora po zamianie dodaje `FrontColor` opisany niżej.

`AttachmentChannels` używa logicznego formatu załącznika FBO przy
odczycie: brakujący zielony lub niebieski kanał zwraca zero, a brakująca
alfa zwraca jeden, niezależnie od bajtów w powierzchni BGRA8.
`--check-attachment-channels` sprawdza `R8`, `RG8`, `RGB8` i teksturę
`R8` po przesłaniu danych RGBA. Wynik PS4 wzrósł z **756/780 do 760/780**;
pozostałe niepowodzenia bez zmian, sześć scen legacy przeszło.
Pakiet ICD i sondy: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\AttachmentChannels`.
Zmiana dotyczy odczytu FBO, nie zmienia zapisów ani próbkowania tekstur.

`TexImagePack` stosuje sprawdzony zakres `PACK_*` w ścieżce
`glGetTexImage` dla bazowego poziomu 2D. Zamienia bajty wewnątrz
elementów, zachowuje przerwy między wierszami PBO i odrzuca zbyt mały,
zamapowany lub niewyrównany PBO przed zapisem. Nieudana synchronizacja
lub odczyt powierzchni zwraca błąd zamiast zwracać stare dane.
Na PS4 `--check-level0-texture-pack` poprawił wynik z **760/785
do 765/785**; nie zmienił pozostałych błędów, sześć scen legacy przeszło.
Pakiet sprawdzony po odczycie przez SFTP jest w
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImagePack`.

`TexImageUnpack` sprawdza cały zakres `UNPACK_*` przed zmianą bazowej
tekstury 2D i stosuje `UNPACK_SWAP_BYTES` wewnątrz elementów. Odrzuca
zbyt mały, zamapowany lub niewyrównany PBO bez zmiany tekstury.
`--check-level0-texture-unpack` poprawił wynik z **765/790 do 770/790**
na tym samym miniportcie; pozostałe niepowodzenia bez zmian, sześć
scen legacy przeszło. Pakiet sprawdzony przez SFTP:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImageUnpack`.

`TexImageChannels` stosuje zadeklarowane kanały tekstury bazowej
również w `glGetTexImage`: brakujące składowe RGB zwracają zero, a
brakująca alfa jeden. Przed zapisem odrzuca m.in. niezgodną parę
formatu i typu pakowanego oraz odczyt całkowity z tekstury
znormalizowanej. `--check-level0-texture-channels` daje na PS4
**774/794 zamiast 770/794**, bez zmiany 20 starszych niepowodzeń.
Pakiet ICD i sondy: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImageChannels`.
Nie zmienia to formatu używanego przez jednostkę próbkującą GPU.

`UploadScalars` normalizuje `BYTE`, `SHORT`, `UNSIGNED_SHORT`, `INT`
i `UNSIGNED_INT` przy przesyłaniu kolorów do BGRA8 zamiast zapisywać
czarne texele. Konwersje typów ze znakiem i bez znaku pochodzą z sekcji
2.1 i 3.7.2 [OpenGL 3.2 core]. Sonda `--check-scalar-texture-upload`
sprawdza dokładne bajty, w tym zamianę kolejności bajtów w PBO i kanały
BGR. Wynik PS4: **779/799 zamiast 774/799**, te same 20 wcześniejszych
niepowodzeń, sześć scen legacy bez regresji. Pakiet zweryfikowany przez
SFTP: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\UploadScalars`.

`FrontColor` zachowuje osobny obraz przedni dla `glReadPixels` po
`SwapBuffers` w kontekście core z podwójnym buforowaniem. Ścieżka
sprzętowa kopiuje obraz przez sDMA do wolnego BO, pozostawiając tylny
bufor bez zmian zgodnie z `PFD_SWAP_COPY`, bez pełnego odczytu do RAM.
Ścieżka GDI zachowuje kopię pikseli dostępnych już w pamięci CPU.
`--check-default-front-color` weryfikuje zachowanie tylnego obrazu,
osobny odczyt przedniego do pamięci i PBO, alfę i kolejność wierszy.
Na PS4 wynik wzrósł z **781/804 do 784/804**; te same 20 wcześniejszych
niepowodzeń, sześć scen legacy bez regresji. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontColor`. Zmiana nie
obejmuje rysowania do `GL_FRONT`. Kopiowanie do tekstur dodaje
`FrontCopy` opisany niżej.

`FrontCopy` korzysta z zapamiętanego obrazu również w `glCopyTex*`.
Kopiowanie do tekstury nie zależy od `PIXEL_UNPACK_BUFFER`; zachowuje
alfę i położenie wierszy oraz nie zmienia sąsiednich pikseli lub
warstw. `--check-default-front-copy` potwierdził **787/807 zamiast
784/807** na PS4, bez zmiany 20 starszych niepowodzeń. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontCopy`.

`FrontBlit` obsługuje przedni bufor jako źródło kopiowania koloru w
`glBlitFramebuffer`. Obraz GPU jest kopiowany bez odczytu do CPU, a obraz
z prezentacji GDI trafia do bufora pośredniego z zachowaniem alfy i
orientacji wierszy. `GL_LEFT` wybiera ten sam obraz co `GL_FRONT_LEFT`,
nie zwracając już błędu starej Mesy w profilu core.
`--check-default-front-blit` dał **791/811 zamiast 787/811** na PS4:
kopiowanie do tylnego bufora, przycinanie przy skalowaniu do FBO oraz
skalowanie i odwracanie obrazu z GDI z filtrami `GL_NEAREST` i `GL_LINEAR`.
Pozostało tych samych 20 niepowodzeń. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontBlit`.

`FrontDraw` kieruje `GL_FRONT` i `GL_FRONT_LEFT` w podwójnie
buforowanym kontekście core do oddzielnego celu GPU. Pierwszy zapis
zachowuje poprzednią zawartość przedniego bufora, także po prezentacji
GDI. `glFlush` może prezentować zmieniony przód nawet po przełączeniu
celu z powrotem na `GL_BACK`; `SwapBuffers` nadal kopiuje tył do przodu.
`--check-default-front-draw` dał **797/817 zamiast 791/817** na PS4.
Sprawdzono czyszczenie, maskę kanałów, scissor, rysowanie GLSL,
kopiowanie i niezależność obu obrazów. Wynik dotyczy zawartości buforów,
nie pomiaru sygnału HDMI. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontDraw`.
Nie obejmuje jednoczesnego rysowania do przodu i tyłu przez
`GL_FRONT_AND_BACK` ani współdzielenia przedniego obrazu między
kontekstami tego samego okna.

`ColorNone` nie zapisuje koloru, gdy domyślny bufor rysowania to
`GL_NONE`. `glClear` i rysowanie z shaderami zachowują RGBA, ale
nadal modyfikują głębokość i stencil. `glBlitFramebuffer` pomija
kopię koloru, gdy domyślne źródło lub cel to `GL_NONE`.
`--check-default-color-none` dał **801/821 zamiast 797/821** na PS4,
z tymi samymi 20 starszymi niepowodzeniami. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorNone`.

`ColorSelectors` sprawdza selektory `glReadBuffer`, `glDrawBuffer` i
`glDrawBuffers` przed zmianą stanu, także błędy w dalszych pozycjach
tablicy. Odróżnia niedozwolone tokeny od nieistniejących buforów.
`glReadBuffer(GL_FRONT_AND_BACK)` czyta przedni lewy bufor zgodnie
z OpenGL 3.2. `--check-color-selectors` dał **807/827 zamiast 801/827**
na PS4, bez zmiany 20 starszych niepowodzeń. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorSelectors`.

`DualClear` czyści oba bufory koloru domyślnego framebufferu dla
`GL_FRONT_AND_BACK` i `GL_LEFT`, zachowując maskę i scissor osobno dla każdego
obrazu. Na PS4 `--check-default-dual-clear` podniósł wynik z **807/829 do
809/829** bez zmiany pozostałych błędów. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualClear`.

`DualBlit` kopiuje kolor do obu buforów, zapisując bufor źródłowy na końcu,
gdy jest także celem. `--check-default-dual-blit` sprawdził nakładające się
prostokąty z odwróceniem osi dla źródła `GL_FRONT` i `GL_BACK`: **811/831
zamiast 809/831**. Pakiet: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualBlit`.

`DualDraw` powtarza programowalny draw dla drugiego bufora, używając kopii
wejściowej głębokości i stencila, jeśli zapisuje je pierwszy draw. Tylko
pierwszy draw aktualizuje wspólny bufor i liczy próbki occlusion (na
miniportach obsługujących zapytania). `--check-default-dual-draw` dał na
PS4 **814/835 zamiast 812/835**. Oba bufory przeszły próby głębokości i
stencila, a mieszanie dało te same wyniki co dwa osobne draw. Odrębna
próba nadal wykazuje błędne kanały przy mieszaniu asymetrycznego RGB w
pojedynczym buforze, również na poprzednim ICD. Pakiet:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualDraw`.

W następnej wersji core `glBlendFunc` i `glBlendFuncSeparate` aktualizują
wspólny stan RGB i alpha. Błędne argumenty nie zmieniają żadnego
współczynnika ani równania mieszania. `glBlendColor` ogranicza składowe do `[0, 1]`, a zapytania
`GL_BLEND_COLOR` zwracają wszystkie cztery wartości. Próba hostowa
sprawdza aktualizację stanu i odczyt składowych;
próby konsolowe `--check-blend-state` i `--check-blend-channels` czekają
na ponowne uruchomienie LiberNT. Nie potwierdzono poprawki mieszania RGB
na GPU.

Kandydat `ConstantAlpha` rozdziela `GL_CONSTANT_ALPHA` i
`GL_CONSTANT_COLOR` w poleceniu draw. Stary miniport może odtworzyć samą
stałą alfę RGB, używając jej wartości we wszystkich trzech składowych
stałej; połączenie obu rodzajów stałej w RGB wymaga nowego miniportu.
Próba hostowa potwierdziła rejestr CIK oraz zgodność transportu ze
starszym miniportem. Próby `--check-constant-alpha` (stary SYS) i
`--require-constant-alpha` (dopasowany nowy SYS) nie zostały uruchomione
na PS4. Kandydat pozostał lokalny; nie zastępuje zweryfikowanego `DualDraw`.

Dla asymetrycznej próby blendu kompilator wyeksportował przez `mrt0`
cztery oczekiwane wartości `(0.25, 0.5, 0.75, 0.5)` w kolejności RGBA.
Kod CIK był zgodny bajtowo z LLVM MC. To nie potwierdza interpretacji
eksportu przez blok koloru: OpenGL wysyła niespakowany `32_ABGR`,
podczas gdy Direct3D wybiera spakowany `FP16_ABGR` przy blendzie dla
tych samych formatów RGBA8 UNORM/sRGB. Porównanie obu trybów na PS4,
z tym samym stanem blendu i tymi samymi pikselami wejściowymi, nadal
jest potrzebne do ustalenia przyczyny.

Kompilator GLSL potrafi już wygenerować oba warianty dla pojedynczego
zmiennoprzecinkowego MRT0. Wariant FP16 pakuje pary RG i BA, nie zmienia
eksportu głębokości i odrzuca całkowitoliczbowe wyjście koloru.
Test hostowy niezależnie złożył obydwa warianty przez LLVM MC.
Archiwalny pakiet diagnostyczny `ps4-gl32-packed-blend-ab` zawiera ICD,
sondę i sumy SHA-256. Po restarcie PS4 na starym SYS ta sama para
ICD/sonda dała 491/499 (`32_ABGR`) i 494/499 (`FP16_ABGR`).
Zniknęły dokładnie trzy błędy mieszania: na `GL_BACK`, `GL_FRONT`
i FBO RGBA8. Przy `SRC_ALPHA`/`ONE_MINUS_SRC_ALPHA` oba badane piksele
na każdym celu miały oczekiwane RGBA `(40, 88, 144, 176)`; przypadki
tylko źródła i tylko celu przeszły w obu trybach. Pięć wcześniejszych
błędów rasteryzacji pozostało. Próba stałej alfy na starym SYS
z `FP16_ABGR` dała `(16, 32, 48, 32)` na wszystkich trzech celach.
Wynik dotyczy RGBA8 UNORM i pojedynczego RTV, nie sRGB ani MRT.

ICD produkcyjny przechowuje oba warianty w jednym BO i wybiera
`FP16_ABGR` przy włączonym blendzie na obsługiwanym RGBA8 UNORM/sRGB
z pojedynczym eksportem MRT0. Bez blendu zachowuje `32_ABGR`.
Pakiet `ps4-gl32-auto-blend` na starym SYS przeszedł 537/542 w próbie
blendowania, stałej alfy, sRGB, rysowania na oba bufory i walidacji
`glClearBuffer*`. W ścisłym przebiegu zaliczył 841/861; pozostały
wcześniejsze błędy rasteryzacji i braki okluzji, mipów oraz MRT.
Blendowanie przy kilku jednoczesnych eksportach nadal używa starej
ścieżki i wymaga osobnej weryfikacji z pasującym SYS.

Pakiet `CombinedPair` łączy ten ICD z aktualnym miniportem testowym
(linie, płaskie cieniowanie, okluzja, mipy 2D, MRT i stała alfa).
Pliki i sumy SHA-256 są w `C:\PS4-Tests\ShaderCheck\GL32-Increment1\CombinedPair`.
Odczytana kopia zgadza się z manifestem. `run-gl32-strict.cmd` na starym
SYS odtwarza 841/861 z tą samą listą 20 niepowodzeń.
`run-gl32-strict.cmd paired` włącza także test jednoczesnego użycia
stałej alfy i stałego koloru. Uruchamiać go dopiero po potwierdzeniu
rozruchu z testowym SYS z oddzielnego nośnika; pakiet nie jest zainstalowany.

`EntryPoints`: kompilacja GLSL odrzuca `main` z niepoprawnym typem
wyniku lub parametrami, a linkowanie odrzuca dwie definicje z osobnych
obiektów shaderów w jednym etapie. Prototyp `void main(void);` nie
liczy się jako definicja, a shader pomocniczy wciąż może nie mieć `main`.
Na PS4 ta sama sonda `--check-shader-entry-points` przeszła z 495/503
do 498/503; zniknęły dokładnie trzy nowe błędy kompilacji/linkowania.

`ShaderReturns`: kompilator odrzuca `return` z wartością w funkcji
`void` oraz `return;` w funkcji zwracającej wartość, również w kodzie
funkcji pomocniczej i wewnątrz warunku. Na PS4 sonda
`--check-shader-return-values` przeszła z 499/506 do 501/506; prawidłowe
instrukcje `return` wydają ten sam wynik kompilacji co wcześniej.

`DefaultDrawSlots`: domyślny framebuffer zachowuje całą listę
`glDrawBuffers`, także `GL_NONE` pomiędzy aktywnymi pozycjami.
`glClearBuffer*` wybiera wskazaną pozycję, `glClear` stosuje osobne maski
koloru do przedniego i tylnego obrazu, a blit zapisuje wszystkie wybrane
obrazy, nadpisując obraz źródłowy na końcu. W A/B na PS4 zniknęły
cztery błędy 2D (504/513 → 508/513); ścisła próba 853/873 zachowała
listę 20 wcześniejszych niepowodzeń. Routing wyjść shadera z kilku
pozycji domyślnego framebuffera nie jest jeszcze zaimplementowany.

`NamedBlitSlots`: `glBlitFramebuffer` kopiuje kolor do wszystkich
aktywnych pozycji docelowego FBO, także za `GL_NONE`. Oczekujące
czyszczenie i fence są śledzone osobno dla każdej powierzchni.
A/B na PS4 usunęło oba nowe błędy (519/526 → 521/526); ścisła próba
856/876 pozostawiła te same 20 wcześniejszych niepowodzeń.

`BlitExtent`: przy kilku kolorowych celach o różnych rozmiarach blit
przycina zapis do ich wspólnego obszaru, nie zmieniając mapowania
współrzędnych. A/B na PS4 potwierdziło zachowanie pikseli poza tym
obszarem na większym celu. Ścisła próba: 858/878, te same 20 niepowodzeń.

`MixedBlitFinal`: przy kopiowaniu koloru, głębi i stencila jednym blitem
wszystkie kopiowane składowe używają wspólnego obszaru źródła i celu
bez zmiany skali. Na PS4 przeszły oba wcześniej błędne odczyty pikseli
oraz kopia samego koloru przy braku docelowej głębi i stencila.
Ścisła próba: 867/887, te same 20 niepowodzeń.

`SingleBlitClip`: skalowany blit do jednego celu przycina piksele poza
obrazem źródłowym zamiast rozciągać jego krawędź. Próby A/B na PS4
objęły `GL_LINEAR` i odwrócony `GL_NEAREST`. Ścisła próba: 869/889,
te same 20 niepowodzeń.

`BlitFormatChannels`: blit uzupełnia brakującą alfę jedynką, a brakujące
RGB zerem przed filtrowaniem, jeśli docelowy format potrzebuje tych
kanałów. Na PS4 przeszły kopia `RGB8` → `RGBA8` i skalowany blit
`R8` → `RGBA8`. Ścisła próba: 876/898, bez nowych niepowodzeń.

`DefaultMrt`: ICD przygotowuje jedno natywne wywołanie dla osobnych
wyjść front/back bez mieszania i konwersji sRGB. Pozycje `GL_NONE`
nie przenumerowują wyjść, maska należy do slotu, a fence jest zapisywany
dla obu rzeczywiście użytych powierzchni. Próba
`--check-default-programmable-slots` nadal nie potwierdza kolorów na
systemowym miniportcie: oba nowe przypadki koloru zawodzą też na
wersji bazowej, a jednokrotny zapis głębi i stencila przechodzi.
Potwierdzenie natywnej ścieżki wymaga rozruchu bieżącego kandydata.

`LoopJumps`: `glCompileShader` odrzuca `break` poza pętlą lub `switch`
oraz `continue` poza pętlą, również w nieużywanych funkcjach. Na PS4 oba
błędne przypadki dostały diagnostykę, a legalne zagnieżdżenie nadal się
kompiluje. Ścisła próba: 861/881, te same 20 niepowodzeń.

`DiscardStage`: kompilacja odrzuca aktywne `discard` w shaderze
wierzchołków, także w nieużywanej funkcji. Na PS4 nadal akceptowane są
`discard` w shaderze fragmentów i kod wyłączony przez preprocesor.
Ścisła próba: 864/884, te same 20 niepowodzeń.

`SwitchLabels`: GLSL odrzuca zduplikowane wartości `case` i drugi
`default` w tym samym `switch`. Nierozpoznane wyrażenie etykiety
zgłasza błąd kompilacji zamiast po cichu stawać się `case 0`.
Próba A/B na PS4 potwierdziła trzy przypadki odrzucenia i poprawny
zagnieżdżony `switch`. Ścisła próba: 880/902; pozostały te same 22
niepowodzenia. Ewaluacja stałych nie pokrywa jeszcze całego GLSL.

`ArrayConstructors`: kompilator wymaga dodatniego stałego rozmiaru
i dokładnej liczby argumentów lub wyznacza rozmiar z niepustej listy
w konstruktorze `T[]`. Nie dopełnia już brakujących elementów zerami
ani nie obcina nadmiarowych. Próba A/B na PS4 potwierdziła cztery
odrzucenia niepoprawnych konstruktorów i akceptację poprawnych.
Ścisła próba: 885/907; lista 22 niepowodzeń bez zmian.

`IntegerFolding`: ewaluator skalarnych stałych całkowitych zachowuje
typ `int`/`uint` podczas dzielenia i przesunięć, składa operatory bitowe
i zachowuje dolne 32 bity wyniku przy przepełnieniu (GLSL 1.50,
§4.1.3 i §5.9). Na PS4 przeszły bitowy rozmiar tablicy, oba warianty
przesunięcia w prawo, dzielenie `uint` i przepełnienie `int`. Ścisła
próba: 890/912, bez nowych niepowodzeń.

`SwitchStructure`: zgodnie z GLSL 1.50 §6.2 parser odrzuca instrukcje
przed pierwszą etykietą i ostatnią etykietę bez instrukcji. Pusty
`switch` i kolejne etykiety zakończone pustą instrukcją nadal się
kompilują. Potwierdzone na PS4; ścisła próba: 893/915, lista 22
niepowodzeń bez zmian.

`SamplerValidation`: niepoprawne filtry, tryby adresowania i porównania
zgłaszają `GL_INVALID_ENUM` bez zmiany stanu samplera. `GL_CLAMP`
pozostaje dostępny tylko w profilu zgodności. Setter i getter nieistniejącej
nazwy zgłaszają `GL_INVALID_VALUE` (OpenGL 3.3, §3.8.2 i §6.1.5);
nie zmienia to zachowania `glBindSampler`. Ścisła próba A/B na PS4:
891/923 → 901/923, z tymi samymi 22 wcześniejszymi niepowodzeniami.

`BorderColorConversion`: `glTexParameteriv` i `glSamplerParameteriv`
normalizują cztery składowe koloru obramowania; odczyt `*Parameteriv`
skaluje je z powrotem do podpisanego zakresu `GLint`. Na PS4
sprawdzono odczyt stanu i piksele próbkowane poza teksturą, także po
nadpisaniu koloru przez sampler. Ścisła próba A/B: 901/929 → 907/929,
bez nowych niepowodzeń. Nie potwierdza to sprzętowej programowalnej
tablicy kolorów ani obsługi surowych wariantów `*ParameterIiv/Iuiv`.

`RuntimeShifts`: kod GCN wybiera typ wyniku i rodzaj przesunięcia
w prawo według lewego operandu (GLSL 1.50, §5.9). Sonda pikselowa
na PS4 potwierdziła poprawki `int >> uint` i `ivec2 >>= uint` oraz
brak regresji dla lewego operandu bez znaku. Ścisła próba A/B: 910/934 → 912/934,
lista 22 starszych niepowodzeń bez zmian. Pakiet `RuntimeShifts`
zawiera sondę, ICD i `run-gl32-strict.cmd`; po rozruchu `CombinedPair`
wgrać pakiet do osobnego katalogu i uruchomić skrypt z argumentem `paired`.

`TernaryExec`: operator `?:` maskuje wykonanie obu gałęzi osobno.
Fragmenty wykonują tylko wybraną gałąź, także gdy jedna z gałęzi
zawiera kolejny operator `?:`. Próba pikselowa na PS4 sprawdziła
wartość wyniku i skutki przypisań po obu stronach trójkąta.
Ścisła próba A/B: 913/937 → 915/937, bez nowych niepowodzeń.

`LoopTail`: po `continue` maska jest rozliczana przed krokiem `for`
i przed warunkiem `do…while`, więc zagnieżdżone maskowanie `?:`
nie wyłącza tych fragmentów. Próba pikselowa na PS4 sprawdziła
obie pętle z różnym przebiegiem po stronach trójkąta. Ścisła próba
A/B: 916/940 → 918/940, lista 22 wcześniejszych niepowodzeń bez zmian.

`CopyOut`: kompilator zapisuje `out` i `inout` do miejsca
rozpoznanego w zakresie wywołującego, zanim utworzy parametry funkcji.
Indeks zapisu nie zmienia się, gdy wywołana funkcja modyfikuje
zmienną indeksu. PS4 potwierdziła oba przypadki przesłaniania nazw
i zapis indeksowany. Ścisła próba A/B: 919/944 → 922/944, bez nowych
niepowodzeń.

`CallIndices`: w wywołaniu funkcji użytkownika `out a[i++]` i
`inout a[i++]` obliczają indeks raz. Zapis używa tego samego indeksu
co odczyt argumentu. Próba pikselowa na PS4 sprawdziła wartość indeksu,
zmieniony element i zachowanie sąsiedniego elementu. Ścisła próba
A/B: 923/947 → 925/947, te same 22 wcześniejsze niepowodzenia.

`BuiltinIndices`: wbudowane `modf` i `frexp` korzystają z tego
samego mechanizmu dla argumentu `out`. Sonda na PS4 sprawdziła
jednokrotną inkrementację, zapis do pierwotnego elementu i niezależny
wynik zwracany. Ścisła próba A/B: 926/950 → 928/950, bez nowych
niepowodzeń. Próba `frexp` nie oznacza zgodności z GLSL 4.00.

`FunctionScope`: rozwijana funkcja widzi zmienne globalne etapu oraz
własne parametry i zmienne lokalne, ale nie zmienne lokalne wywołującego.
Argumenty i cele zapisu `out`/`inout` nadal są rozwiązywane u wywołującego.
Sonda na PS4 zweryfikowała piksele po odczycie i zapisie zmiennej
globalnej przesłoniętej u wywołującego oraz po wywołaniu zagnieżdżonym.
Ścisła próba A/B: 929/954 → 932/954, bez nowych niepowodzeń.

`InitializerScope`: deklarowana nazwa wchodzi do zakresu po obliczeniu
inicjalizatora. Sonda na PS4 sprawdziła odczyt zmiennej z zewnętrznego
zakresu, widoczność wcześniejszej nazwy w tej samej deklaracji oraz
zachowanie zmiennej zewnętrznej. Test kompilatora odrzuca
samoinicjalizację bez innej widocznej deklaracji. Ścisła próba A/B:
933/957 → 935/957, te same 22 wcześniejsze niepowodzenia.

`ControlFlowScope`: deklaracje z gałęzi, ciał pętli i bloku `switch`
nie przeciekają do zewnętrznego zakresu ani do kroku `for`. Etykiety
tego samego `switch` nadal współdzielą zakres. Test kompilatora odrzuca
pięć odwołań poza zakresem. Ścisła próba pikselowa A/B na PS4:
937/962 → 940/962, te same 22 wcześniejsze niepowodzenia.

`ControlFlowTypes`: podczas linkowania warunki `if`, `for`, `while`,
`do…while` i `?:` muszą być skalarnym `bool`, a selektor `switch`
skalarnym `int` lub `uint`. Sonda na PS4 sprawdziła trzy nowe
diagnostyki i poprawne linkowanie wariantu z `bool` i `uint`.
Ścisła próba A/B: 941/966 → 944/966, te same 22 wcześniejsze
niepowodzenia.

`BlitSourceSelection`: przy odczycie z nazwanego FBO z `GL_NONE`
blit pomija kolor bez błędu, również przy dwóch buforach docelowych.
Zerowa maska nie omija już walidacji kompletności framebufferów.
Sonda na PS4 sprawdziła zachowanie obu pikseli docelowych oraz kody
błędów dla pełnego i niekompletnego FBO. Ścisła próba A/B:
946/970 → 948/970, te same 22 wcześniejsze niepowodzenia.

`MipColorChannels`: odczyt niezerowego poziomu tekstury w core
uzupełnia brakujące kanały zgodnie z formatem tekstury przed
pakowaniem. Sonda na PS4 sprawdziła, że po czyszczeniu FBO odczyt
`RGB8` zwraca nieprzezroczystą alfę, a `RGBA8` zachowuje zapisaną
alfę. Ścisła próba A/B: 949/972 → 950/972, bez nowych niepowodzeń.

`CopyTextureColorChannels`: kopie koloru z nazwanego FBO do tekstury
stosują logiczne kanały formatu źródłowego również dla poziomu 0.
Sonda na PS4 sprawdziła `R8`, `RGB8` i `RGBA8` kopiowane do `RGBA8`
na poziomach 0 i 1: brakujące składowe RGB są zerowane, brakująca
alfa staje się nieprzezroczysta, a zapisana alfa `RGBA8` zostaje.
Ścisła próba A/B: 953/978 → 956/978, te same 22 wcześniejsze
niepowodzenia.

`SampledRgbAlpha`: w profilu core liniowe tekstury `RGB`/`RGB8` 2D
używają deskryptora XRGB, który zwraca alfę 1 niezależnie od bajtu
fizycznego. Sonda na PS4 sprawdziła poziom bazowy 1 czyszczony przez
FBO, osobno w VS i FS, oraz zachowanie alfy w kontrolnym `RGBA8`.
Ścisła próba A/B: 959/983 → 961/983, bez nowych niepowodzeń.

`RenderbufferStorageValidation`: dopóki nie ma magazynu MSAA,
`GL_MAX_SAMPLES` zwraca 0, a żądanie dodatniej lub ujemnej liczby
próbek nie zastępuje bieżącej alokacji. Brak wiązania zgłasza
`GL_INVALID_OPERATION`; przy zerowym wymiarze drugi wymiar nadal
jest widoczny w zapytaniu. Sonda na PS4 potwierdziła również
zachowanie pikseli po odrzuconym żądaniu. Ścisła próba A/B:
962/988 → 966/988, te same 22 wcześniejsze niepowodzenia.
Brak MSAA nadal uniemożliwia zgodność z OpenGL 3.2.

`MsTextureValidation`: cele tekstur 2D MSAA i tablic MSAA mają oddzielne
wiązania i nie mogą zastąpić magazynu zwykłej tekstury. Alokacja
rzeczywistej tekstury MSAA jest odrzucana, cele proxy zgłaszają zerowe
wymiary, a zapytanie o położenie próbki nie zwraca fikcyjnych
współrzędnych. Semantyka walidacji: OpenGL 3.2 Core, sekcje 3.3.1,
3.8.4, 3.8.14 i 6.1.3. Ścisła próba A/B na PS4: 967/1001 → 979/1001,
bez nowych niepowodzeń i bez podmiany `ps4gpu.sys`. Nie dodano
magazynu MSAA ani rozwiązywania próbek.

`SampleMask`: `glSampleMaski` zapisuje jedno 32-bitowe słowo na
kontekst (początkowo wszystkie bity ustawione). Zapytania indeksowane
odczytują stan, a nieprawidłowy indeks zgłasza `GL_INVALID_VALUE` bez
zmiany maski. Włączenie maski nie wpływa na rysowanie bez buforów MSAA
(OpenGL 3.2 Core, sekcje 4.1.3 i 6.1). Ścisła próba A/B na PS4:
981/1007 → 985/1007, dokładnie te same 22 wcześniejsze niepowodzenia.

`TfValidation`: sterownik nie zgłasza już obsługi zapisu przez transform
feedback. Limity przechwytywania wynoszą zero, a rozpoczęcie i zakończenie
nieaktywnego przechwytywania zgłaszają błąd. Niepuste żądanie zapisu w
trybie `GL_INTERLEAVED_ATTRIBS` powoduje błąd linkowania z diagnostyką;
wyczyszczenie listy pozwala ponownie linkować zwykły program. Patrz
OpenGL 3.2 Core, sekcje 2.11 i 2.16. Ścisła próba A/B na PS4:
988/1014 → 992/1014, bez nowych niepowodzeń i bez podmiany `ps4gpu.sys`.

`SampleQuery`: `glGetInteger64v` i `glGetIntegerv` korzystają z tego
samego źródła wartości dla limitów próbek i stanu buforów próbek.
Wcześniej pierwsza funkcja raportowała `GL_MAX_SAMPLES=1`, a druga 0.
Ścisła próba A/B na PS4: 992/1015 → 993/1015, nadal te same 22
wcześniejsze niepowodzenia.

`LayerAttachment`: `glFramebufferTexture` i `glFramebufferTextureLayer`
odrzucają poziomy spoza limitu danego celu, a błędny indeks warstwy
nie zastępuje podpiętego obrazu. Warstwa mieszcząca się w limicie
sterownika, ale poza głębokością obrazu, daje niekompletne FBO.
Tekstura buforowa nie jest prawidłowym podpięciem, a niezdefiniowana
tablica MSAA jest prawidłowym podpięciem z niekompletnym obrazem
(OpenGL 3.2 Core, sekcja 4.4.2). Ścisła próba A/B na PS4:
995/1020 → 998/1020, bez nowych niepowodzeń.

`SpecAttachment`: w profilu core wywołania `glFramebufferTexture1D`,
`2D` i `3D` sprawdzają wiązanie FBO, zgodność celu z obiektem tekstury
oraz zakres poziomu i warstwy przed zmianą podpięcia. Błędne żądanie
nie nadpisuje obrazu. Ścisła próba A/B na PS4: 999/1024 → 1002/1024,
z tymi samymi 22 wcześniejszymi niepowodzeniami.

`RboAttachment`: nieprawidłowy cel zapytania o FBO nie jest już
interpretowany jako wiązanie do rysowania. `glFramebufferRenderbuffer`
odrzuca błędny cel lub brak związanego FBO; przy odpinaniu nadal
ignoruje `renderbuffertarget`. Ścisła próba A/B na PS4:
1003/1027 → 1005/1027, bez nowych niepowodzeń.

`LvalueSwizzle`: zagnieżdżone selektory składają mapowanie składowych,
a indeks stały lub dynamiczny wybiera właściwą składową zapisywanej
wartości. Przypisanie do tego samego wektora zachowuje oryginalne
składowe prawej strony i wynik wyrażenia. Powtórzone składowe po
lewej stronie oraz stałe indeksy poza zakresem są odrzucane na etapie
linkowania. Ścisła próba A/B na PS4: 1006/1032 → 1010/1032,
bez nowych niepowodzeń.

`NestedLvalue`: zapis składowej w dynamicznie wybranym wektorze
uwzględnia indeks zewnętrzny, selektor składowej i odstęp rejestrów.
Sonda sprawdziła też zachowanie obu indeksów dla `inout` z
postinkrementacją. Ścisła próba A/B na PS4: 1010/1035 → 1013/1035,
z tymi samymi 22 wcześniejszymi niepowodzeniami.

`MatrixLvalue`: dynamiczny wybór kolumny macierzy nie zastępuje już
indeksu tablicy nadrzędnej. Zapis używa osobnych odstępów dla struktur
i kolumn, również przy trzecim indeksie wybierającym składową.
Sonda sprawdziła sąsiednie pola oraz zapis przez `inout` z jednokrotnym
wykonaniem `j++`. Ścisła próba A/B na PS4: 1014/1038 → 1016/1038,
bez nowych niepowodzeń.

`Subscript`: odczyt i zapis tablic, wektorów i macierzy wymagają
skalarnego indeksu całkowitego. Znane podczas kompilacji indeksy poza
zakresem dają diagnostykę zamiast odczytu pierwszego elementu lub
pominięcia zapisu. Ścisła próba A/B na PS4: 1017/1042 → 1020/1042,
z tymi samymi 22 wcześniejszymi niepowodzeniami.

`AggregateLvalue`: zapis do tablicy będącej polem dynamicznie wybranej
struktury zachowuje oba indeksy i odstępy w rejestrach. Sonda sprawdziła
zapis wektora i jego składowej, jednokrotne wykonanie `j++` oraz
nienaruszone sąsiednie pola. Ścisła próba A/B na PS4:
1021/1045 → 1023/1045, bez nowych niepowodzeń.

`SamplerIndex`: indeksowanie pojedynczego samplera i odwołania poza
zadeklarowany rozmiar tablicy są odrzucane przed wyborem slotu GPU.
Ostatni poprawny element nadal się linkuje. Ścisła próba A/B na PS4:
1024/1048 → 1026/1048, z tymi samymi 22 wcześniejszymi niepowodzeniami.

`MaskedStencil`: częściowa maska zapisu jest stosowana po zakończeniu
operacji GPU na kaflach płaszczyzny stencil, bez nadpisywania głębokości
lub bitów poza maską. Sprawdzono scissor w domyślnym framebufferze,
odczyt zaktualizowanych bitów przez kolejny test stencil GPU,
`glClearBufferfi` z wyłączonym zapisem głębokości i czyszczenie dwóch
osobnych załączników. Pełna maska nadal używa sprzętowego clear.
Ścisła próba A/B na PS4: 1026/1052 → 1030/1052, bez nowych niepowodzeń.

`ClearValidation`: niedozwolone bity maski `glClear` są odrzucane przed
zapisem do domyślnego lub nazwanego framebufferu. W ścieżce
depth/stencil zakres scissor jest obcinany przed konwersją współrzędnych
polecenia GPU. Ścisła próba A/B na PS4: 1030/1056 → 1034/1056,
bez nowych niepowodzeń.

`BackStencilState`: zapytania o tylną stronę zwracają stan ustawiony
przez `glStencil*Separate` we wszystkich skalarnych wariantach
`glGet*`. To potwierdza odczyt stanu, nie dwustronny test stencil
przy rysowaniu. Ścisła próba A/B na PS4: 1034/1058 → 1036/1058,
z tymi samymi 22 wcześniejszymi niepowodzeniami.

Opcjonalna sonda `--check-two-sided-stencil` potwierdziła brak
dwustronnego rysowania: obie strony zapisały `0x71` zamiast `0x71`
i `0x31`. Próba ustawienia istniejącego bitu protokołu w ICD niczego
nie zmieniła: inicjalizacja escape nadpisuje wersję polecenia, a miniport
dopuszcza ten bit tylko w ścieżce rysowania D3D. Nie zachowano tej zmiany
w ICD. Osobne referencje i maski stron także wymagają obsługi backendu.

`DrawScissor`: obliczenie końców prostokąta na 64 bitach zapobiega
odrzuceniu rysowania, gdy suma współrzędnej i wymiaru przekracza
`INT_MAX`. Próba programowalnego rysowania sprawdziła piksele po obu
stronach scissor. Ścisła próba A/B na PS4: 1036/1059 → 1037/1059,
bez nowych niepowodzeń.

`FboAspects`: kompletność załącznika zależy od obecności właściwego
aspektu formatu. Obrazy tylko stencil nie spełniają wymagań załącznika
głębokości, obrazy tylko depth nie spełniają wymagań stencil, a
obrazy depth/stencil nie są załącznikami koloru. Sonda sprawdziła też
powrót do kompletnego FBO po wymianie obrazów. Ścisła próba A/B na PS4:
1038/1063 → 1041/1063, bez nowych niepowodzeń.

`FboAttachmentQuery`: zapytania rozróżniają brak obrazu, właściwości
tekstury i renderbufferu oraz odrębne obiekty depth i stencil. Błędne
zapytanie nie zmienia wartości wyjściowej. Domyślny framebuffer nie
zgłasza bitów koloru dla głębokości ani obrazów prawego oka.
Ścisła próba A/B na PS4: 1041/1068 → 1046/1068, bez nowych niepowodzeń.

`FboSelectors`: w profilu core brak obrazu wskazanego przez `DRAW_BUFFERi`
lub `READ_BUFFER` powoduje odpowiedni stan niekompletności z OpenGL 3.2.
FBO z samą głębokością i stencil pozostaje kompletne przy obu
selektorach ustawionych na `GL_NONE`. Ścisła próba A/B na PS4:
1047/1071 → 1049/1071, bez nowych niepowodzeń.

`ReturnTypes`: generator kodu odrzuca typ `return` niezgodny z deklaracją
używanej funkcji zamiast powielać, obcinać lub bezwarunkowo konwertować
rejestry. Pola struktur o tym samym kształcie nie czynią różnych typów
zamiennymi; zgodna struktura i dozwolona promocja `ivec2` → `vec2` nadal
się linkują. Ścisła próba A/B na PS4: 1050/1076 → 1054/1076, bez nowych
niepowodzeń. To walidacja podczas linkowania, nie pełna kontrola typów
nieużywanych funkcji w `glCompileShader`.

`UserOverload`: wywołania funkcji GLSL wybierają najpierw dokładne
dopasowanie, a potem jednoznaczne dopasowanie z dozwoloną promocją.
Kierunek konwersji odpowiada `in` lub `out`; `inout` wymaga zgodności
w obie strony. A/B na PS4: 1056/1082 → 1060/1082. Odczyt pikseli
potwierdził wybór dokładnego przeciążenia oraz konwersję wejścia i `out`.
Pozostałe 22 niepowodzenia nie zmieniły się.

`CodegenWrap`: składanie stałych indeksów po stronie generatora GCN
zachowuje dolne 32 bity sumy, różnicy, iloczynu i negacji bez
przepełnienia typów ze znakiem w C. UBSan odtworzył błąd w wersji
bazowej; odczyt RGBA na PS4 potwierdził poprawne indeksy ze znakiem
i bez znaku po zmianie. Ścisły wynik: 1062/1084, te same 22 niepowodzenia.

`FunctionDecls`: parser wykrywa powtórne definicje i sprzeczne deklaracje
tej samej sygnatury, również w połączonych obiektach shaderów. Nie
odrzuca zgodnych prototypów ani przeciążeń o różnych typach parametrów.
Ścisłe A/B na PS4: 1064/1091 → 1069/1091. Deklaracja i definicja w dwóch
osobnych obiektach nadal się linkują; druga definicja jest odrzucana.

`LargeBlit`: w profilu core skalowany blit koloru przycina geometrię przed
konwersją do `float` i przelicza współrzędne próbkowania względem
przyciętych krawędzi. Punkty odległe o ponad miliard pikseli nie gubią
małego przesunięcia źródła ani odwrócenia osi. Na PS4: 1070/1094 →
1072/1094. Potwierdzono też zachowanie pionowego blitu do domyślnego
bufora o odwróconej kolejności wierszy. Ścieżki sDMA i legacy bez zmian.

Izolowany obraz `LiberNT-PS4-CombinedPair.img` zawiera testowy
`ps4gpu.sys` i dopasowany ICD obok sondy `C:\PS4-Tests\CombinedPair`.
Do próby użyć osobnego nośnika, odłączyć sprawdzony nośnik LiberNT
(obrazy mają ten sam identyfikator MBR) i przypiąć klucz SSH z `known_hosts`
wyłącznie dla obrazu testowego. Po rozruchu uruchomić
`C:\PS4-Tests\CombinedPair\run-gl32-strict.cmd paired`. Zgodność plików
w obrazie nie potwierdza jeszcze rozruchu ani działania sterownika na PS4.

`glClearBuffer*` zgłasza `GL_INVALID_ENUM` dla bufora niedozwolonego w
danym wariancie i `GL_INVALID_VALUE` dla indeksu spoza zakresu, przed
sprawdzeniem kompletności FBO. Warianty `iv` i `uiv` przekazują poprawny
indeks koloru do tej samej ścieżki co `fv`. Próba hostowa weryfikuje
walidację i przekazanie indeksu. Na PS4 wszystkie siedem dodatkowych
sprawdzeń `--check-clear-buffer-errors` przeszło z lokalnym ICD; pozostało
tych samych pięć wcześniejszych błędów rasteryzacji.

[Mesa AddrLib 1]: https://github.com/chaotic-cx/mesa-mirror/tree/mesa-24.3.4/src/amd/addrlib/src/r800
[nagłówku GFX7.2]: https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/amd/include/asic_reg/gca/gfx_7_2_sh_mask.h
[OpenGL 3.2 core]: https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf
[ARB_sampler_objects]: https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sampler_objects.txt

Wcześniejsze próby: 110/122 → 122/122 dla VAO i
buforów, 129/134 → 134/134 dla programów, 135/137 → 137/137 dla
diagnostyki geometry shaderów, 95/104 → 104/104 dla base vertex i multi-draw,
72/87 → 87/87 dla odczytu depth/stencil.
Próba A/B używa tej samej aplikacji i wypisuje ścieżkę załadowanego DLL.
Pakiet `C:\PS4-Tests\ShaderCheck\GL32-Increment1\PairedBoot` zawiera
wcześniej sprawdzony ICD `CompiledSource`, sondę zbiorczą, miniport z `NativeMip2D`
i manifest SHA-256 zweryfikowany po odczycie. Miniport zawiera też
ścieżki okluzji, wyboru wierzchołka i MRT. Na dotychczasowym miniportcie
poniższa próba dała **719/737**; 18 niepowodzeń to punkt odniesienia
do sprawdzenia tych ścieżek z nowym sterownikiem. Po ręcznym rozruchu LiberNT
z osobnego, odzyskiwalnego nośnika z tym `ps4gpu.sys` i sprawdzeniu
wersji uruchomionego sterownika wykonać z katalogu pakietu:

```cmd
ps4-gl32-paired-probe.exe --require-occlusion --require-mrt --require-native-mips --check-compiled-source --check-2d-completeness --check-rectangle --check-1d --check-array1d --check-cube --check-seams --check-layered --check-overloads --check-depth-textures --check-default-srgb --check-depth-blit --check-copy-depth --check-depth-scalars
```

Osobny pakiet `C:\PS4-Tests\ShaderCheck\GL32-Increment1\FlatTriangles`
zawiera ICD zweryfikowany na działającym miniportcie, nowy `ps4gpu.sys`
i `ps4-gl32-flat-triangles-probe.exe`. SHA-256 wszystkich plików
potwierdzono po odczycie przez SFTP. Dla tej pary po kontrolowanym
rozruchu wykonać powyższe polecenie z nową nazwą sondy i dwoma
dodatkowymi argumentami: `--check-flat-lists --check-fan-vertex-id`.
Punktem odniesienia przed rozruchem jest **721/741**. Pakiet `PairedBoot`
nadal zawiera starszą parę i nie obsługuje tych dwóch prób.

Wcześniejsza para `ProvokingVertex` jest nadal dostępna do osobnej
diagnostyki. Powyższe wyniki pochodzą sprzed wymiany systemowego sterownika.

## Stan po rozruchu CombinedPair i plan

**2026-12-17, integracja hostowa.** `ps4ogl.dll` nie zawiera już tabeli,
funkcji `GLcontext` ani fallbacku Mesa. Ten sam kod zbudowano dla AMD64 i dla
childa WoW64 i386; oba obrazy nie importują Mesa DLL. W INF i migracji klucza
sterownika obie wartości `OpenGLDriverName*` wskazują `ps4ogl.dll`. Testy
hosta `ps4ogl.*` sprawdzają stan buforów, VAO, blend, draw, sync, DWM, pakowanie
depth/stencil, MRT, natywne mipy oraz kontrakt źródłowy/bramy WoW64.

Ta zmiana nie kwalifikuje GL 2.x/3.x. Wersja jest celowo ograniczona do 1.1 do
czasu wykonania geometry shadera, transform feedback i jego zapytań. Braki
hardware-only obejmują render/present, rytm DWM, rzeczywiste sample storage/
resolve, sRGB RTV, P43D geometry/SO i wynik occlusion query na 9923 oraz 9924.

**2026-12-07, PS4 Slim.** Po wymianie systemowych `ps4gpu.sys` i
`ps4ogl.dll` oraz ręcznym restarcie LiberNT uruchomił pulpit. Ścisła sonda
`paired` dała **866/868** z zainstalowanym ICD i **1099/1101** z nowszym
aplikacyjnym ICD `LargeBlit` (niezainstalowanym systemowo). Bez pominiętych
prób. Przeszły wcześniej niezaliczone linie adjacency, wybór wierzchołka
dla flat shading, sprzętowa okluzja, natywne mipy 2D i rzadki MRT.
Nie zastępuje to pełnego zestawu zgodności OpenGL 3.2.

**sRGB:** draw z włączonym `GL_FRAMEBUFFER_SRGB` zapisał surowe
RGBA `(64,128,16,96)` zamiast `(137,188,71,96)`. Scissorowana operacja
`ClearBufferfv` poprawnie zakodowała kolor w swoim obszarze; druga
niezaliczona próba odczytała niezakodowany piksel z wcześniejszego draw
poza scissorem. Nie jest to osobne potwierdzenie błędu czyszczenia.

**Compute:** test 3D przy starcie przeszedł. Arytmetyczna próba compute
miniportu zgłosiła błąd na MEC i w ścieżce zapasowej GFX
(1023/1024 błędnych elementów), choć obie próby zapisu stałej przeszły.
Niezależna sonda D3D11 `C:\PS4-Tests\ShaderCheck\ps4-compute-mad.exe`
na pulpicie dała 1024/1024 poprawnych wyników, bez utraty urządzenia.
Nie ustalono jeszcze, dlaczego próba przy starcie zawodzi.

**Odtworzenie i rollback:** przez przypięte SSH uruchomić
`C:\PS4-Tests\CombinedPairLive-20261207\run-gl32-strict.cmd paired` albo
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\LargeBlit\run-gl32-strict.cmd paired`.
Logi i manifesty są w `ps4-combined-live-20261207` w artefaktach sesji.
W razie problemu przywrócić offline oba pliki z
`C:\PS4-Tests\CombinedPairLive-20261207\before`: `ps4gpu.sys` do
`Windows\System32\drivers` i `ps4ogl.dll` do `Windows\System32`.

1. **Naprawić sRGB na domyślnym framebufferze.** Porównać format RTV i
   format eksportu piksela w ścieżkach pojedynczego celu i MRT. Najpierw
   sprawdzić poprawkę z aplikacyjnym ICD na aktywnym miniportcie.
   Kryterium: poprawne RGBA z włączonym i wyłączonym sRGB, niezmieniony
   piksel poza scissorem oraz brak regresji blendu i rzadkiego MRT.
2. **Zdiagnozować próbę compute przy rozruchu.** Porównać deskryptory,
   dane wejściowe i kolejność zapisu, wysłania i odczytu między próbą
   startową a działającą próbą na pulpicie. Potwierdzić wynik po zimnym
   rozruchu i ponownie przez D3D11; nie maskować błędu testu.
3. **Domknąć braki OpenGL osobnymi przyrostami.** Dodać sprzętowe MSAA
   (magazyn, maski i resolve), geometry shadery, transform feedback wraz
   z zapytaniami, renderowanie warstwowe z `gl_Layer` oraz łańcuchy mipów 3D
   i tablic. Osobno zweryfikować izolację kontekstów, typy samplerów, limity
   zasobów i semantykę GLSL. Brama 1.1 ma pozostać aktywna do czasu pełnego
   wykonania każdego obowiązkowego kontraktu GL 3.0–3.3.
4. **Sprawdzić końcowy obraz i prezentację.** Zmierzyć kolory na fizycznym
   HDMI i odstępy między prezentowanymi klatkami z DWM; odczyt framebufferu
   i czas `SwapBuffers` tego nie potwierdzają. Powtórzyć próbę tekstu
   w Chrome na osobnym profilu. FurMark uruchomić dopiero po uzyskaniu
   zaufanej kopii; porównanie z Windows 11 pozostaje niewykonane.

## Inkrement 0: dowód, zmiany i wynik

GLSL 3.30, §4.1.3 (*Integers*), dopuszcza literały całkowite w podstawie
8, 10 i 16 z sufiksem `u`/`U` dla `uint`. W `lex_next` literał z sufiksem,
bez `0x`, przechodził przez `strtoull` z podstawą 10: np. `010u` generował
10 zamiast 8. Interpretacja według prefiksu i sprawdzenie pełnego zużycia
cyfr odrzucają też niepoprawne `08u`, bez zmian w ścieżce hex lub signed.

Zmienione w tym przyroście:

- `dll/opengl/ps4ogl/glsl_gcn_parse.c` — podstawa i walidacja cyfr `uint`.
- `dll/opengl/ps4ogl/test_glsl_gcn.c` — porównanie kodu PS dla
  `00u, 010u, 017U, 0x10u` i `0u, 8u, 15u, 16u`; negatywny przypadek `08u`.
- `media/doc/ps4-gpu/opengl.md` — audyt, plan i wyniki.

Linux x86_64, GCC 11.4.0, LLVM MC 14.0.0 (`bonaire`):

| Etap | `test_glsl_gcn` |
| --- | --- |
| Bez nowej regresji i bez poprawki | 17 zaliczonych, 0 niezaliczonych; kod wyjścia 0. |
| Nowa regresja, stary parser | 16 zaliczonych, 2 niezaliczone; kod 1. Kod PS dla równoważnych stałych się różnił, a shader z `08u` nie został odrzucony. |
| Nowa regresja, poprawiony parser | 18 zaliczonych, 0 niezaliczonych; kod 0. Kod PS identyczny, `08u` odrzucone; dotychczasowe przypadki ISA zgodne bajtowo z LLVM MC. |

Sprawdzono białe znaki trzech zmienionych plików, osiem lokalnych odsyłaczy
i usunięcie plików roboczych: bez błędów.

Polecenie odtwarzające z katalogu repozytorium (zamiana ścieżek tylko na
wejściu kompilatora, ponieważ istniejący harness ma je wpisane na stałe):

```sh
(
    export TMPDIR="$PWD" TMP="$PWD" TEMP="$PWD"
    trap 'rm -f -- ./.ps4ogl-test-glsl-gcn ./.ps4_glsl_gcn_verify.s ./.ps4_glsl_gcn_verify.o' EXIT
    sed 's@/tmp/ps4_glsl_gcn_verify@./.ps4_glsl_gcn_verify@g' dll/opengl/ps4ogl/test_glsl_gcn.c |
        cc -std=c99 -O2 -Idll/opengl/ps4ogl -x c - -x none \
            dll/opengl/ps4ogl/glsl_gcn_parse.c dll/opengl/ps4ogl/glsl_gcn_codegen.c \
            -lm -o .ps4ogl-test-glsl-gcn &&
        ./.ps4ogl-test-glsl-gcn
)
```

Wynik dotyczy lokalnego kompilatora GLSL i przyjętych reguł kodowania ISA
(dla wybranych programów), nie zachowania publicznego `glCompileShader`
i `glLinkProgram`. Test hosta nie ładuje Windows ICD, nie sprawdza WGL,
WoW64 ani klienta WineD3D i nie wykonuje kodu na Liverpool/Gladius.
Nie dowodzi zgodności układu powierzchni/deskryptorów, pracy z cache i
pamięcią GPU, wyników pikseli, kolejności GFX/sDMA, okluzji, prezentacji
lub VSync. Nie wykonano kompilacji systemowej (wspólny Ninja należy do
koordynatora) ani testu Windows 11; nie uruchamiano systemu, obrazu ani PS4.
