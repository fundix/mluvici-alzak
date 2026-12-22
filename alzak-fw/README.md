# Mluvící Alzák — firmware

Firmware pro M5Stack Atom Echo (C008-C, ESP32-PICO-D4, 4 MB flash, bez PSRAM).
Zadání je v [../plan/Alzak_FW_ESP-IDF.md](../plan/Alzak_FW_ESP-IDF.md). Figurka pro 3D tisk
(díly, magnety, sestavení s Atom Echo) je v [../models/README.md](../models/README.md), viz
[Figurka pro 3D tisk](#figurka-pro-3d-tisk).

**Stav: M3 — aktualizace přes Wi-Fi** (hotová a ověřená v QEMU, na desce čeká na podpisový
klíč, viz [M3](#m3-aktualizace-přes-wi-fi)). Firmware se připojí k Wi-Fi (nastavení přes vlastní
přístupový bod), přijímá příkazy REST API v1 s tokeny, hlášky ukládá do LittleFS a přehrává je
přes frontu s prioritami. Na `http://<adresa>/` je české webové ovládání. M0 a M1 jsou ověřené
na desce (zbývají zkoušky sluchem a s vypnutým routerem); M2 je ověřené v QEMU a na desce zatím
bez přihlášení tokenem. M2a: tlačítko Shelly BLU Button1 přes Bluetooth funguje ve zvláštním
sestavení (od 20. 12. 2026 na NimBLE místo Bluedroid; na desce ověřené naučení a všechny čtyři
druhy stisku, akce stisků jdou měnit i ve webu a na desce to funguje, podrobné zkoušky zbývají), viz [M2a: Bluetooth](#m2a-bluetooth); výchozí firmware Bluetooth neobsahuje.

## Prostředí

- ESP-IDF **v6.1.1**, nainstalované přes EIM. Projekt je na tuto verzi připnutý
  ([cmake/idf_pin.cmake](cmake/idf_pin.cmake)) a s jinou verzí se nesestaví.
- Komponenty z registru jsou připnuté v `dependencies.lock` a první sestavení je stáhne:
  `joltwallet/littlefs` 1.23.4, `espressif/cjson` 1.7.19~2 a `espressif/mdns` 1.16.1.
- Bez PlatformIO, Arduina a cloudu.

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh
cd alzak-fw
idf.py build
```

## První nahrání přes USB

1. Připoj Atom Echo kabelem USB-C a najdi jeho port: `ls /dev/cu.*`
   (objeví se nový port, typicky `/dev/cu.usbserial-…`).
2. Nahraj firmware. Na zkušebním kusu spolehlivě funguje jen **115 200 Bd**
   (výchozích 460 800 Bd selhalo hned po přepnutí rychlosti), nahrání trvá asi 40 s:

```bash
idf.py -p /dev/cu.usbserial-XXXX -b 115200 flash monitor
```

Monitor ukončíš `Ctrl+]`. Otevření sériového portu desku na macOS restartuje; příkazy posílej
až po řádku `Returned from app_main()`.

## První nastavení Wi-Fi

1. V monitoru napiš `secrets`. Vypíše název přístupového bodu `Alzak-XXXX`, jeho heslo a oba
   API tokeny. Údaje se tisknou jen na vyžádání přes USB a nikdy nejdou do logu; ulož je správci.
2. Telefonem se připoj k síti `Alzak-XXXX` s tímto heslem a otevři `http://192.168.4.1/setup`.
3. Vyplň název kancelářské Wi-Fi a heslo. Stránka ukáže, jestli se připojení povedlo, a novou
   adresu v LAN. Při chybném heslu zůstane přístupový bod zapnutý, údaje můžeš opravit.
4. Přístupový bod se vypne asi 2 minuty po úspěšném připojení.

**Adresa v síti:** Alzák se v LAN hlásí přes mDNS jako `http://alzak.local/`, takže změna IP
nevadí. Když je v síti Alzáků víc, další si vezme `alzak-2.local`; platné jméno ukáže příkaz
`wifi` a stránka `/setup`. Funguje jen ve stejné síti (ne přes VPN nebo mezi oddělenými VLAN).
Kde jméno nefunguje, použij IP z příkazu `wifi`. Na nastavovací síti platí jen `192.168.4.1`.

Formulář na `/setup` přijme změnu jen od klienta připojeného k přístupovému bodu; z LAN
stránka ukáže jen stav. Firmware se připojí jen k síti s WPA2 nebo novější, pokud má heslo.

**Servisní režim:** podrž tlačítko **8 s**. Přístupový bod se otevře na 10 minut, připojení
k Wi-Fi i hlášky zůstanou. Totéž udělá příkaz `service`. Příkaz `wifi-forget yes` údaje
o Wi-Fi smaže a restartuje zařízení do nastavení.

## Ovládání

- **Po zapnutí zařízení mlčí**, a to i po restartu (hlasitost a ztlumení se pamatují).
- **Tlačítko:** krátký stisk přehraje náhodnou hlášku z knihovny, během přehrávání zastaví.
  Prázdná knihovna přehraje vestavěnou testovací hlášku. Podržení 8 s otevře servisní režim.
- **Webové ovládání** na `http://alzak.local/` (mobil i počítač, bez internetu). Přihlas se
  přehrávacím nebo správcovským tokenem. Bez volby „Zapamatovat na tomto zařízení“ zůstane token
  jen do zavření karty, s ní v tomto prohlížeči do odhlášení. Stránka ukáže stav, hlasitost,
  ztlumení, verzi a volné místo, tlačítka hlášek po kategoriích, náhodný výběr a Stop. Se
  správcovským tokenem navíc nahrávání (poslech před nahráním, popisek, kategorie), změna ID,
  popisku a kategorie bez nového nahrání (tlačítko Upravit) a mazání. Soubory stránky jsou ve
  firmwaru komprimované (`curl` potřebuje `--compressed`); API funguje i bez nich.
- **REST API v1** na `http://alzak.local/api/v1` (viz níže).
- **Konzole** v monitoru (115 200 Bd), nápověda příkazem `help`:

| Příkaz | Co dělá |
|---|---|
| `secrets` | Název a heslo přístupového bodu a oba API tokeny (jen přes USB) |
| `wifi` | Stav Wi-Fi, IP a jméno `alzak.local`, síla signálu, přístupový bod a servisní režim |
| `service` | Otevře přístupový bod na 10 minut |
| `wifi-set <síť> [-p]` | Uloží Wi-Fi přes USB a restartuje; `-p` se zeptá na heslo a nezobrazí ho, bez `-p` je síť otevřená |
| `wifi-forget yes` | Smaže údaje o Wi-Fi a restartuje |
| `sounds` / `rename <id> <nové-id>` | Seznam hlášek v knihovně a obsazené místo / nové ID hlášky (jako `PATCH /sounds/{id}`), akce tlačítka se přesunou s ní |
| `say <id> [high\|normal\|low]` / `random [kategorie]` | Zařadí hlášku do fronty jako požadavek z API (výchozí priorita `normal`) |
| `queue` | Stav přehrávače a fronty |
| `stop` | Zastaví hlášku s krátkým doběhem a vyprázdní frontu (jako `POST /stop`) |
| `mute [on\|off]` | Ukáže nebo nastaví ztlumení a uloží ho (vydrží restart, stejně jako `PATCH /settings`) |
| `wifi-drop` | Zkušební pomůcka: jednou odpojí Wi-Fi a nechá ji znovu připojit jako po výpadku |
| `format-sounds yes` | Naformátuje knihovnu hlášek (smaže je všechny) |
| `vol [0-100]` | Ukáže nebo nastaví hlasitost a uloží ji (vydrží restart, stejně jako `PATCH /settings`) |
| `play [mp3\|wav]`, `maxgain`, `loop`, `stats` | Diagnostika M0; `play` a `loop` hrají testovací hlášku mimo frontu, používej je jen v klidu. `stats` ukáže i dobu do prvního bloku ve výstupu a od Stop do doznělého bloku |
| `btn [on\|off\|learn [s]\|forget\|key -p\|key clear\|test …\|map …]` | Jen v sestavení s Bluetooth (M2a): tlačítko Shelly BLU Button1, stav, zapnutí (s restartem), naučení, klíč bez zobrazení, akce stisků (jdou měnit i ve webu); `btn test double` spustí akci stisku bez tlačítka; viz kapitola M2a |
| `fw` | Verze firmwaru, oddíl, zda přijímá aktualizace po síti, případný návrat po nepovedené aktualizaci |
| `bt [start\|scan [s]\|list\|open <n>]` | Jen v sestavení s Bluetooth (M2a): stav a volná paměť, spuštění Bluetooth, vyhledání a připojení klávesnice. Čekající párovací kód ukáže jen tento příkaz, do logu nejde |

## REST API v1

Token posílej v hlavičce `Authorization: Bearer <token>`. **Přehrávací token** smí stav, seznam
hlášek, přehrát, zastavit, hlasitost a ztlumení. **Správcovský token** smí vše. Zařízení mluví
jen HTTP; pro přístup mimo LAN nebo s TLS ho schovej za interní reverzní proxy a nevystavuj
ho do internetu.

| Metoda a cesta | Token | Odpověď |
|---|---|---|
| `GET /status` | přehrávací | Verze, role tokenu (`"role": "player"` nebo `"admin"`), přehrávač, fronta, hlasitost, ztlumení, úložiště, heap, Wi-Fi, výpadky zvuku |
| `GET /sounds` | přehrávací | Hlášky a kategorie |
| `POST /play` `{"id":…}` nebo `{"category":…}`, volitelně `"priority":"high\|normal\|low"` | přehrávací | `202 {"request_id","id","state":"queued"}` |
| `POST /stop` | přehrávací | Zastaví a vyprázdní frontu |
| `PATCH /settings` `{"volume":0-100,"muted":bool}` | přehrávací | Uloží se jednou po změně |
| `PATCH /settings` `{"bt_keyboard_enabled":bool}` | správcovský | Zapne nebo vypne Bluetooth ovládání (tlačítko); platí po restartu a jen v sestavení s Bluetooth |
| `PUT /sounds/{id}?title=…&category=…` tělo `audio/mpeg` | správcovský | `201` nová, `200` nahrazená |
| `PATCH /sounds/{id}` `{"id":…,"title":…,"category":…}` (stačí jedno) | správcovský | `200` se změněnou hláškou, bez nového nahrání; nové ID přesune i akce tlačítka. ID jiné hlášky `409 id_taken`, nové ID hrané nebo čekající hlášky `409 busy` |
| `DELETE /sounds/{id}` | správcovský | `204` |
| `GET /button` | správcovský | Tlačítko Bluetooth: stav (naučené, poslech, signál, baterie, stisky) a akce stisků `press`, `double`, `triple`, `long`; smazaná hláška má `"missing": true`. Adresu ani klíč tlačítka nevrací |
| `PATCH /button/bindings` `{"long":{"action":"play","id":"tiket"}}` | správcovský | Změní jen uvedené stisky (`none`, `play` s `id`, `random` s volitelnou `category`), všechny ověří a uloží najednou; neznámá hláška nebo kategorie `404`, sestavení bez Bluetooth `501` |
| `POST /ota` | správcovský | Podepsaný firmware jako `application/octet-stream`; `200` a restart, `400 invalid_image` (podpis, součet), `415` (není firmware Alzáka), `501` (sestavení bez podpisu), viz M3 |

Chyby jsou vždy JSON `{"error":"<kód>"}`: `400` neplatná data, `401/403` přístup, `404` neznámá
hláška, `409` ztlumeno, hláška se používá nebo ID je obsazené, `415` nepodporovaný formát, `429` opakování
(`cooldown` s `retry_after_ms` a hlavičkou `Retry-After`, `duplicate`, `queue_full`), `503`
údržba, `507` málo místa. ID musí odpovídat `^[a-z0-9_-]{1,48}$`.

```bash
export ALZAK_URL='http://alzak.local/api/v1'
# Set ALZAK_TOKEN in the environment before running these commands.
curl --fail-with-body -X PUT "$ALZAK_URL/sounds/tiket?category=office&title=A+m%C3%A1%C5%A1+na+to+tiket%3F" \
  -H "Authorization: Bearer $ALZAK_TOKEN" -H 'Content-Type: audio/mpeg' --data-binary @tiket.mp3
curl --fail-with-body "$ALZAK_URL/play" -H "Authorization: Bearer $ALZAK_TOKEN" \
  -H 'Content-Type: application/json' -d '{"id":"tiket","priority":"normal"}'
```

**Pravidla přehrávání (plán §5):** nejvýš 8 čekajících a jedna hraná; vyšší priorita předbíhá
čekající, ale nepřeruší hranou; stejné ID se nezařadí, dokud čeká nebo hraje, a 10 s po dohrání;
po Stop nebo chybě se blokování nepočítá. Ztlumení zastaví, vyprázdní frontu a odmítá další hlášky.

## Zkouška M1 na desce

Síť, do které Atom připojíš, nesmí izolovat klienty (u otevřených a hostovských sítí bývá
izolace zapnutá): počítač pak zařízení nevidí, i když je ve stejné podsíti.

Automatický test API spustíš z kořene repozitáře; tokeny si přečte z USB konzole a nevypíše je:

```bash
scripts/m1_board_test.sh
```

1. **Nahraj firmware** a v monitoru zkontroluj start: čip, `sound partition is blank … formatting`
   (jen poprvé), přístupový bod `Alzak-XXXX`. Po zapnutí ticho.
2. **Nastav Wi-Fi** podle kapitoly výše. Zkus nejdřív špatné heslo: stránka ukáže chybu
   a odpočet dalšího pokusu (1, 2, 4 … 60 s), přístupový bod zůstane. Pak správné heslo.
3. **Restart** (odpoj napájení): zařízení se připojí samo, přístupový bod zůstane vypnutý,
   hlasitost i ztlumení zůstanou, nic nezazní.
4. **Nahraj hlášky** z `sounds/16k/` přes `PUT /sounds/{id}` a ověř `GET /sounds`.
   Po nahrání se v logu ukáže `stack never used by the HTTP task: … bytes`; zapiš si to.
5. **Latence:** `POST /play` a změř dobu do zvuku (plán: do 500 ms). `POST /stop` musí
   utichnout do 200 ms. Firmware sám měří `say` → první blok ve výstupu a Stop → doznělý blok
   (`stats`); k oběma přičti obsah DMA, nejvýš 90 ms.
6. **Ochrana:** 10× `POST /play` se stejným ID během sekundy přehraje hlášku jednou; Stop
   funguje i s plnou frontou; `high` předběhne čekající `normal`. Bez tokenu totéž přes konzoli:
   deset různých `say` najednou, `say <id> high`, `stop`, `queue`.
7. **Výpadek Wi-Fi uprostřed hlášky:** vypni router během přehrávání. Hláška dohraje;
   po návratu sítě jde zařízení ovládat bez restartu (`wifi` ukáže `reconnects`). Krátký
   výpadek nasimuluje `wifi-drop`.
8. **Tokeny:** přehrávací token na `PUT /sounds/x` vrátí 403.
9. **Nahrávání během přehrávání:** spusť dlouhou frontu a nahraj hlášku. V logu hlášky sleduj
   `underruns`; nenulová hodnota znamená slyšitelný výpadek (viz známá omezení).
10. **Zátěž:** `loop 100` s připojenou Wi-Fi (doplní test plynulosti z M0).

## Zkouška M2 na desce

Nejdřív s nízkou hlasitostí. Otevři `http://<adresa>/` na telefonu i na počítači.

1. **Přehrávací token:** správcovská část se neukáže. Přehraj hlášku, Stop, Ztlumit; stejná
   hláška hned po dohrání ukáže, za kolik sekund půjde znovu.
2. **Hlasitost:** jeden tah posuvníkem pošle jediný `PATCH /settings` (karta Síť v nástrojích
   prohlížeče).
3. **Správcovský token:** nahraj MP3 z telefonu (průběh, pak 201). Nahraď stejné ID (dotaz,
   pak 200, popisek i kategorie zůstanou). MP3 44,1 kHz stereo vrátí 415 s nápovědou
   k převodu. Smaž hlášku.
4. **Skrytá karta nebo zamčený telefon:** dotazy na stav ustanou. Po vypnutí Wi-Fi se ukáže
   „Alzák neodpovídá“ a po návratu se stránka sama obnoví.
5. **Nahrávání během přehrávání:** `audio.underruns` v `/status` se nezvýší.

## M2a: Bluetooth

Bluetooth je jen ve zvláštním sestavení s volbou `CONFIG_ALZAK_BT_HID`
([sdkconfig.bt_hid](sdkconfig.bt_hid)), a to jen BLE: tlačítko Shelly BLU Button1 i klávesnice
s Bluetooth 5 jsou zařízení BLE. Od 20. 12. 2026 běží na hostiteli NimBLE místo Bluedroid: obraz
je o 58 928 B menší a podepsaný firmware má dvakrát větší rezervu (kapitola M3). Klávesnici jen
s klasickým Bluetooth NimBLE neobslouží. Výchozí firmware Bluetooth neobsahuje a `GET /status` vrací
`"bluetooth": "unavailable"`. I v sestavení s Bluetooth je ovládání po prvním startu vypnuté;
dokud ho nezapneš, firmware paměť Bluetooth hned po startu vrátí do heapu.

```bash
idf.py -B build-bt -D SDKCONFIG=build-bt/sdkconfig \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bt_hid" build
idf.py -B build-bt -p /dev/cu.usbserial-XXXX -b 115200 flash monitor
```

### Tlačítko Shelly BLU Button1

Tlačítko při stisku vysílá krátké zprávy BLE ve formátu [BTHome v2](https://bthome.io/format/).
Atom je jen poslouchá (pasivně 30 ms z každých 50 ms, zbytek času má Wi-Fi), nic se nepáruje ani
nepřipojuje. Přijme jen tlačítko, které se naučil. Opakování jednoho stisku pozná podle pořadového
čísla ve zprávě. Šifrované zprávy musí mít rostoucí čítač, takže zachycenou zprávu nejde přehrát
znovu; s nastaveným klíčem Atom nešifrované zprávy odmítne. Čítač je jen v RAM: hned po restartu
by jedna dříve zachycená zpráva prošla jednou. Zpětné volání Bluetooth stisk jen předá úloze,
která hlášku zařadí do fronty.

| Stisk | Výchozí akce |
|---|---|
| jeden | náhodná hláška z celé knihovny |
| dvojitý | `take_094108` „To bude zase nějaká šmídovina“ |
| trojitý | `take_092502` „A máš na to tiket?“ |
| dlouhý (asi 2 s) | `take_092534` „Tak založ tiket!“ |

Hláška jde přes frontu jako požadavek z API: platí ztlumení, pauza 10 s po dohrání a odmítnutí
stejné hlášky, která hraje nebo čeká.

Nastavení přes USB konzoli:

1. `btn on` zapnutí uloží a restartuje (totéž `PATCH /settings {"bt_keyboard_enabled":true}`
   a restart).
2. `btn learn` a do 30 s jednou stiskni tlačítko; `btn` pak ukáže jeho adresu.
3. Šifrování (volitelné, doporučené): v aplikaci Shelly zapni šifrování tlačítka (šestimístný
   kód) a přečti jeho klíč, 32 hexadecimálních znaků. Pak `btn key -p` a klíč vlož; na obrazovce
   se neukáže a do logu nejde. Bez šifrování může stisk napodobit kdokoli v dosahu. Postup
   v aplikaci ověříme s tlačítkem v ruce.
4. Akce stisků změníš ve webu (Správa hlášek → Tlačítko Bluetooth) nebo v konzoli:
   `btn map double play take_094108`, `btn map press random office`, `btn map long none`.
5. `btn test press` (nebo `double`, `triple`, `long`) spustí akci bez tlačítka.
6. `btn forget` tlačítko zapomene, `btn off` Bluetooth vypne (s restartem).

Zbývá vyzkoušet na desce (čtyři druhy stisku, paměť a změna akcí ve webu už prošly):

1. Jiné tlačítko Shelly nebo telefon s aplikací BTHome v dosahu: Atom nereaguje.
2. Se šifrováním: se špatným klíčem roste `rejected` a hláška nezazní.
3. Při zapnutém poslechu `loop 100` a nahrání hlášky přes web: výpadky zvuku, doba nahrání,
   minimum heapu. Doba od stisku do zvuku.
4. `btn off`: po restartu je volná paměť stejná jako bez Bluetooth.

Klávesnice zůstává ve stejném sestavení pro další krok: `bt scan`, `bt list`, `bt open <n>`.

### Kapacita

Sestavení s Wi-Fi, MP3 a webem, 19. 12. 2026 (řádek NimBLE 20. 12. 2026, už s kódem M3). Slot
aplikace má 1 572 864 B (1 536 KiB):

| Varianta | Obraz | Rezerva slotu | IRAM (z 131 072 B) | Statická DRAM | DRAM pro heap |
|---|---|---|---|---|---|
| Bez Bluetooth (výchozí firmware) | 1 108 864 B | 464 000 B (29,5 %) | 92 895 B | 56 071 B | 124 665 B |
| **Jen BLE s tlačítkem, NimBLE (`sdkconfig.bt_hid`, s M3)** | **1 400 560 B** | **172 304 B (11,0 %)** | **111 767 B** | **66 163 B** | **58 417 B** |
| Jen BLE s tlačítkem, Bluedroid (do 19. 12.) | 1 444 032 B; s M3 1 459 488 B | 128 832 B (8,2 %) | 110 355 B | 66 499 B | 58 081 B |
| Classic + BLE, nastavení příkladu ESP-IDF, bez tlačítka | ≈ 1 783 796 B | ❌ chybí ≈ 210 932 B | ❌ přeteče o 2 088 B | 84 547 B | 40 033 B |
| Classic + BLE s úsporami, bez tlačítka | 1 603 232 B | ❌ chybí 30 368 B | 120 791 B | 67 259 B | 57 321 B |
| Jen Classic s úsporami, bez tlačítka | 1 421 584 B | 151 280 B (9,6 %) | 107 583 B | 66 431 B | 58 149 B |

- **Classic i BLE najednou se nevejdou** ani s úsporami (bez logů Bluedroid, jedno spojení, bez
  GATT serveru, kód Wi-Fi z IRAM do flash). Proto jen BLE. Klávesnice jen s klasickým Bluetooth
  by potřebovala zpátky Bluedroid (stav v commitu `7ca2b23`).
- **NimBLE** (20. 12.): hostitel zabírá 127,6 kB místo 198 kB, s kódem M3 je obraz o 58 928 B
  menší. ESP-IDF sestaví HID hostitele pro NimBLE jen se zapnutou rolí periferie a GATT serverem
  (asi 15 kB), i když Atom nic nevysílá. Kdyby v sestavení s Bluetooth chyběla volba
  `CONFIG_ALZAK_BT_HID` (třeba kvůli nesplněné závislosti), CMake sestavení zastaví.
- **RAM:** sestavení s Bluetooth vyhradí řadiči 56 kB DRAM a přidá asi 10 kB statických dat. Při
  vypnutém ovládání je firmware hned po startu vrátí. Zapnuté Bluetooth za běhu zabere asi 89 kB,
  viz měření na desce níže.
- **Wi-Fi bez optimalizace IRAM** je pomalejší; na desce změřit dobu nahrání hlášky.

Měření na desce (Wi-Fi připojená, 10 hlášek v knihovně; Bluedroid 19. 12., NimBLE 20. 12. 2026
s kódem M3 a naučeným tlačítkem):

| Stav | Volná paměť po startu | Minimum | Největší blok |
|---|---|---|---|
| Firmware M2 bez Bluetooth | 132 000 B | 127 528 B | 110 592 B |
| Varianta s Bluetooth, ovládání vypnuté | 125 272–125 876 B | 117 464–122 444 B | 110 592 B |
| Bluetooth zapnuté, poslech běží, první verze | 42 824 B | 37 048 B, po `loop 20` a vyhledání klávesnice 34 324 B | 38 912 B |
| Bluetooth zapnuté, Bluedroid po úsporách | 49 372 B; s kódem M3 49 644 B | 43 788 B, po 2 stiscích a `loop 10` 42 056 B; s M3 46 236 B | 45 056 B |
| Bluetooth zapnuté, NimBLE s výchozími vyrovnávacími paměťmi | 44 644 B | 41 112 B, při `loop 10` a 2 stiscích 39 756 B, po vyhledání klávesnice 34 340 B | 40 960 B |
| **Bluetooth zapnuté, NimBLE se zmenšenými vyrovnávacími paměťmi** | **56 528 B** | **53 016 B, při `loop 10` a 2 stiscích stejně, po vyhledání klávesnice 46 000 B** | **51 200 B** |

- **S poslechem** prošel `loop 20` (hlasitost 10 %) bez výpadků zvuku, latence 2,0–3,1 ms, paměť
  se mezi hláškami nemění. Vyhledání klávesnice (6 s) našlo dvě cizí zařízení BLE a poslech se
  pak sám obnovil.
- **HTTP z Macu** při poslechu pomalejší: `app.js` (6,2 kB) za 0,12–0,28 s místo 0,10–0,17 s,
  API za 0,10–0,19 s místo 0,06–0,09 s (Wi-Fi a Bluetooth se dělí o rádio).
- **Kam paměť jde** (výpis při startu): řadič má pevnou oblast DRAM (asi 56 kB) a k tomu 14,8 kB,
  Bluedroid 28,2 kB, úloha tlačítka 3 kB. HID hostitel klávesnice (4,7 kB) se spustí až při
  prvním `bt scan`. **NimBLE se zmenšenými vyrovnávacími paměťmi:** řadič a hostitel 15,9 kB (už
  po vrácení paměti klasického Bluetooth), úloha hostitele 5,6 kB, s tlačítkem celkem 24,8 kB;
  HID hostitel při prvním `bt scan` asi 5 kB.
- **Vyrovnávací paměti NimBLE:** s výchozími (asi 19,5 kB: 24 bloků ACL po 255 B, 24 + 12 bloků
  mbuf, 30 událostí HCI) bral NimBLE o 5 kB víc než zmenšený Bluedroid. `sdkconfig.bt_hid` je
  zmenšuje na 8 bloků ACL, 8 + 12 bloků mbuf a 12 událostí; Bluetooth s tlačítkem pak bere
  24,8 kB místo 36,7 kB a volných zůstane 56,5 kB, o 7 kB víc než s Bluedroid. Hlášení
  z vysílání (tlačítko) mají dál 8 vlastních vyrovnávacích pamětí. Párování a čtení klávesnice
  s menšími pamětmi zatím nikdo nezkoušel.
- **Na desce s NimBLE** (20. 12.): `loop 10` při hlasitosti 10 % a zapnutém poslechu bez výpadků
  zvuku, latence 2,1–3,1 ms, heap −124 B, s výchozími i zmenšenými pamětmi. Mezitím přišly
  stisky z tlačítka (jeden, dvojklik, dlouhý) a přehrály správné hlášky (zpoždění prvního bloku
  10–11 ms). V prvním běhu přehrávač jeden pokus smyčky odmítl, protože hrála hláška z tlačítka,
  a `loop` to vyhodnotil jako `LOOP FAILED`; druhý běh `LOOP OK`. Vyhledání klávesnice (6 s)
  našlo jedno až dvě cizí zařízení HID, bez chyb a varování.
- **Úspory** zvětšily volnou paměť o 6,5 kB: odložený HID hostitel, menší vyrovnávací paměť
  hlášení z rádia (50) a seznam duplicit (50), 3 spárovaná zařízení místo 15, zásobník úlohy
  tlačítka 3 kB (stisk spotřeboval nejvýš 1,8 kB, rezerva 1,2 kB; s NimBLE 1,76 kB, rezerva
  1,3 kB). NimBLE se zmenšenými vyrovnávacími paměťmi ušetřil flash i RAM (viz výš).
- **Volné paměti zůstává 46–56 kB** (s NimBLE, minimum po vyhledání klávesnice 46 kB). Stačí na
  přehrávání, stisky a web. Nahrávání MP3 se zapnutým Bluetooth zatím nikdo nezkoušel.

## M3: Aktualizace přes Wi-Fi

Správce nahraje podepsaný firmware na webu (část *Aktualizace firmwaru*) nebo přes
`POST /api/v1/ota`. Atom ho zapisuje po blocích do volného oddílu (`ota_0` nebo `ota_1`) a mezitím
nehraje (požadavek na přehrání dostane 503). Nejdřív zkontroluje, že jde o firmware Alzáka pro
ESP32. Na konci ESP-IDF ověří kontrolní součet a podpis ECDSA a teprve pak se Atom restartuje do
nové verze. Ta se po startu sama potvrdí, až běží NVS, knihovna hlášek, audio, přehrávač a HTTP
server. Jinak ji zavaděč zahodí a vrátí předchozí verzi. Výpadek Wi-Fi se nepočítá. Nastavení,
tokeny ani hlášky aktualizace nemění. Bez eFuse a bez Secure Boot: přes USB jde firmware nahrát
vždy.

Výchozí sestavení umí návrat k předchozí verzi, ale aktualizace po síti odmítne (`501`), dokud
není sestavené s kontrolou podpisu. **Jednou na začátku:**

1. `scripts/ota_keygen.sh` vytvoří soukromý klíč `~/.alzak/ota_signing_key.pem` (mimo repozitář,
   zálohuj ho) a veřejný klíč `alzak-fw/ota_verification_key.bin` (smí do gitu).
2. Sestav s kontrolou podpisu a jednou nahraj přes USB (nový zavaděč s návratem). Po změně souborů
   `sdkconfig.*` smaž nejdřív `build-bt/sdkconfig`, jinak se nové hodnoty nepoužijí.

```bash
idf.py -B build-bt -D SDKCONFIG=build-bt/sdkconfig \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bt_hid;sdkconfig.ota_signed" build
idf.py -B build-bt -p /dev/cu.usbserial-XXXX -b 115200 flash
```

**Každá další verze:** `idf.py -B build-bt build`, pak `scripts/ota_sign.sh` (vytvoří
`build-bt/alzak-signed.bin` a podpis ověří) a soubor nahraj na webu nebo přes `curl` (příklad
v hlavičce skriptu). Bez podpisu Atom firmware odmítne.

**Zkouška na desce:** `scripts/ota_board_test.sh` (tokeny čte z USB a nevypisuje je). Náhodná
data → 415, přehrávací token → 403, nepodepsaný obraz → 400, podepsaný obraz s jedním změněným
bitem → 400, přerušený přenos nechá dosavadní firmware, podepsaný obraz → 200 a restart do druhého
oddílu, nová verze se potvrdí, hlášky zůstanou. Návrat podle plánu §8: sestav zkušební obraz
s `sdkconfig.ota_selftest_fail` do `build-rollback` (příkaz je v tom souboru), podepiš ho
`scripts/ota_sign.sh alzak-fw/build-rollback` a předej skriptu jako `-r`.

**Nouzová obnova:** firmware jde vždy nahrát přes USB (`idf.py -p … -b 115200 flash`), nastavení
i hlášky zůstanou. Ztracený soukromý klíč: vytvoř nový, sestav a nahraj jednou přes USB.

**Velikost** (slot 1 572 864 B): výchozí firmware 1 123 808 B. S Bluetooth na NimBLE
(20. 12. 2026) 1 400 560 B, s kontrolou podpisu 1 441 712 B, podepsaný soubor tedy asi
1 441 780 B a rezerva **asi 131 000 B (8,3 %)**. Kontrola podpisu ECDSA tu přidá 41 152 B, protože
část kryptografie sdílí s NimBLE. S Bluedroid (19. 12.) měl podepsaný soubor 1 507 316 B a rezerva
byla 65 548 B (4,2 %).

## Co je ověřené

| Zkouška | Kde | Výsledek |
|---|---|---|
| Sestavení M1 + M2 pro `esp32` s ESP-IDF 6.1.1 | Mac | ✅ obraz 1 107 232 B, 70,4 % aplikačního oddílu 1 536 KiB, bez varování; webové soubory 38 257 B, komprimované 13 917 B (+14 kB obrazu) |
| 140 jednotkových testů všech komponent včetně webových souborů (hlavičky gzip, CRC, CSP, 304 na skutečném HTTP serveru přes loopback), BTHome, aktualizací, akcí tlačítka ve webu a úpravy hlášek | QEMU | ✅ `140 Tests 0 Failures`, bez varování překladače (21. 12. 2026) |
| Přehrávací jádro: 100× MP3, ze souboru stejné vzorky jako z paměti | QEMU | ✅ heap beze změny, rezerva zásobníku audio úlohy 7 KB |
| Kontrola nahraného MP3 | QEMU | ✅ zásobník 1 372 B, odmítne 44,1 kHz, stereo, WAV, šum |
| Fronta, priority, blokování opakování, ztlumení, náhodný výběr | QEMU | ✅ falešný čas a přehrávač |
| Knihovna: atomické nahrávání, plný disk, výpadek proudu, poškozený katalog; změna ID, popisku a kategorie, otevřený soubor, změna ID přerušená výpadkem | QEMU | ✅ na skutečném oddílu LittleFS |
| Wi-Fi logika: prodleva opakování, rozhodnutí o přístupovém bodu, formulář, XSS, kontrola klienta | QEMU | ✅ bez rádia (QEMU Wi-Fi nemá) |
| REST API: tokeny, validace JSON, všechny stavové kódy, nahrávání po částech, `../` v cestě | QEMU | ✅ falešný backend; skutečný HTTP server přes emulovaný Ethernet |
| M0 na desce: poslech, Stop, limit hlasitosti, `loop 100`, latence 1,6–3,0 ms | deska | ✅ (19. 12. 2026) |
| M1 na desce bez sítě: start, první formátování LittleFS, přístupový bod, `loop 20` se zapnutým AP | deska | ✅ (19. 12. 2026) |
| Wi-Fi přes `wifi-set`: připojení k otevřené síti, opakování po neúspěšném prvním pokusu | deska | ✅ (19. 12. 2026) |
| HTTP z LAN bez tokenu: 401, 404, 405 s `Allow`, 431, `/setup` jen stav, `POST /setup` 403 | deska | ✅ (19. 12. 2026) |
| API s tokeny (`scripts/m1_board_test.sh`): oprávnění, nahrání 10 hlášek (nejdéle 0,3 s), 415, `../` → 400, play → 202 za 65 ms, 9× 429, Stop, priorita, pauza 10 s s `Retry-After`, ztlumení → 409, hlasitost, mazání | deska | ✅ 23/23, heap 132 384 → 132 380 B (19. 12. 2026) |
| Nahrávání během přehrávání | deska | ✅ 0 výpadků zvuku, jen jeden pokus |
| Sestavení z čistého checkoutu přesně podle README a nahrání přes USB | Mac, deska | ✅ 0 varování, stejný obraz jako `main`, po startu ticho (19. 12. 2026) |
| Doba do zvuku (plán 500 ms): `say` → první blok ve výstupu 10,0–11,5 ms (5×). S odpovědí HTTP 65 ms a obsahem DMA nejvýš 90 ms celkem do 170 ms | deska, časové značky | ✅ odhad shora, sluchem neměřeno (19. 12. 2026) |
| Stop do ticha (plán 200 ms): příkaz → doznělý blok ve výstupu 17–34 ms (5×), s DMA nejvýš 90 ms tedy do 125 ms | deska, časové značky | ✅ odhad shora, sluchem neměřeno (19. 12. 2026) |
| Výpadek Wi-Fi uprostřed hlášky simulovaný `wifi-drop`: hláška dohrála celá (3,1 s, 0 výpadků zvuku), Wi-Fi se sama připojila, `GET /` 200 bez restartu | deska | ✅ (19. 12. 2026) |
| mDNS z Macu (sestavení s Bluetooth): `alzak.local` nalezen 17× ze 17 do 11 ms i po vypršení oznámení (první verze 5 s), `GET /` 200 přes IPv4 i IPv6, `POST /setup` z LAN 403 | deska | ✅ (22. 12. 2026) |
| mDNS z telefonu, po skutečné změně IP a se dvěma Alzáky v síti | deska, člověk | ⏳ |
| Skutečný výpadek (vypnutý router) uprostřed hlášky; nastavení Wi-Fi přes přístupový bod a stránku `/setup` z telefonu | deska, člověk | ⏳ |
| Restart a nové nahrání firmwaru: Wi-Fi se připojí, hlasitost (`vol 70`) i 10 hlášek zůstanou | deska | ✅ (19. 12. 2026) |
| Restart: ztlumení zůstane, ve ztlumení se nic nezařadí, po startu 0 přehraných klipů (`stats`) | deska | ✅ (19. 12. 2026) |
| Plná fronta: 1 hraje + 8 čeká, 10. požadavek `queue_full`; Stop ji vyprázdní a nic dalšího nezačne; `high` předběhne čekající `normal` | deska | ✅ (19. 12. 2026) |
| `loop 100` s připojenou Wi-Fi (hlasitost 10 %) | deska | ✅ LOOP OK: 100/100, 0 výpadků, latence 1,7–3,0 ms, heap −168 B (ustálí se po 1. klipu), minimum 128 976 B, zásobník audio 6 928 B (19. 12. 2026) |
| M2: webové soubory na desce: `/`, `/app.css`, `/app.js`, `/admin.js` komprimované, `charset=utf-8`, ETag a 304 při opětovném načtení, CSP, `nosniff`, `no-referrer`; `/index.html` 404 | deska | ✅ (19. 12. 2026) |
| M2 v prohlížeči proti napodobenému API: přihlášení oběma tokeny, přehrání, Stop, ztlumení, pauza po dohrání, jeden `PATCH` na tah posuvníku, nahrání, 415, nahrazení, mazání, výpadek spojení, mobil i počítač, titulek s HTML se zobrazí jako text | Mac | ✅ bez porušení CSP |
| M2 na desce s tokeny: ovládání, nahrání z telefonu, jeden `PATCH` na tah posuvníku, pauza dotazů ve skryté kartě | deska, člověk | ⏳ |
| M2a: sestavení s Bluetooth ve variantách (tabulka v kapitole M2a) | Mac | ✅ vejde se jen BLE, nebo jen Classic; obojí chybí 30 368 B. Výsledná varianta jen BLE s tlačítkem 1 444 032 B, rezerva 8,2 %, bez varování (19. 12. 2026) |
| M2a na NimBLE: sestavení s Bluetooth; pojistka v CMake zastaví sestavení s Bluetooth bez `ALZAK_BT_HID` | Mac | ✅ 1 400 560 B (o 58 928 B méně než Bluedroid), s kontrolou podpisu 1 441 712 B (zkušební veřejný klíč ve scratchpadu), bez varování (20. 12. 2026) |
| M2a na NimBLE na desce: nahrání přes USB, start Bluetooth, volná paměť, dříve naučené tlačítko (jeden stisk, dvojklik, dlouhý stisk; trojklik podle zprávy uživatele), `loop 10` při poslechu, vyhledání klávesnice | deska | ✅ se zmenšenými vyrovnávacími paměťmi 56,5 kB volných, minimum 53 kB, po vyhledání klávesnice 46 kB; `LOOP OK`, 0 výpadků zvuku (20. 12. 2026) |
| M2a na NimBLE na desce: stisk po vyhledání klávesnice (obnovený poslech); klávesnice s Bluetooth 5 (párování a čtení s menšími vyrovnávacími paměťmi) | deska, člověk | ⏳ další krok M2a |
| Akce stisků ve webu: `GET /button` a `PATCH /button/bindings` proti napodobenině (jen správce, bez adresy tlačítka, chybějící hláška, změna jen uvedených stisků, 19 chybných těl nic neuloží, 500, 501, 503); stránka v prohlížeči proti napodobenému API (výběry, uložení posílá jen změněné stisky, název s HTML jako text) | QEMU, Mac | ✅ 5 testů (20. 12. 2026) |
| Akce stisků ve webu na desce: nahrání přes USB, start, dříve uložené akce zůstaly, `/button` a `/button/bindings` bez tokenu 401, stránka se sekcí tlačítka; změna akce ve webu se správcovským tokenem a stisk | deska, člověk | ✅ 1 404 928 B, 54,6 kB volných, minimum 48,6 kB; změna ve webu podle zprávy uživatele (20. 12. 2026) |
| Úprava hlášek: `PATCH /sounds/{id}` proti napodobenině (jen správce, 15 chybných požadavků nic nezmění, obsazené ID, hraná hláška, chyby úložiště); stránka proti napodobenému API (tlačítko Upravit, posílá jen změněná pole, kontrola ID a popisku, akce tlačítka na novém ID, 409, Escape, mobil) | QEMU, Mac | ✅ 6 testů; sestavení s Bluetooth 1 410 624 B, rezerva 10 % (21. 12. 2026) |
| Úprava hlášek na desce: nahrání přes USB; `rename` v konzoli (dvojklik přešel na nové ID, obsazené i neplatné ID odmítnuto), změna vydrží restart, vrácení zpět; `/library.js` komprimovaný s CSP, `Allow: PUT, PATCH, DELETE`, `PATCH` bez tokenu 401. Změna ID ve webu se správcovským tokenem (popisek zůstane, mění se zvlášť) a stisk po změně ID | deska; člověk | ✅ 54,3 kB volných po změnách, minimum 38,3 kB; web podle zprávy uživatele, dvojklik přešel na nové ID (21. 12. 2026); ⏳ stisk |
| BTHome: dešifrování podle vzorového příkladu z bthome.io (shoda i s AES-CCM v Pythonu), špatný klíč, změněná data, cizí adresa, chybějící klíč, zpráva ve tvaru Shelly, všechny délky objektů, poškozená data | QEMU | ✅ 5 testů |
| Úložiště tlačítka: adresa s klíčem i bez, smazání, akce stisků, neplatné ID a kategorie, poškozený záznam | QEMU | ✅ 2 testy |
| Varianta s Bluetooth na desce bez tlačítka: vypnuté ovládání vrátí paměť (124–126 kB volných místo 132 kB), `btn on` a `btn off` s restartem, poslech BLE, `loop 20` a `loop 10` bez výpadků, vyhledání klávesnice a obnovení poslechu, HTTP při poslechu, `btn test` pro všechny akce (náhodná, `take_094108`, `take_092534`) | deska | ✅ se zapnutým Bluetooth po úsporách 49 kB volných, minimum 42 kB (19. 12. 2026) |
| Tlačítko Shelly na desce: `btn on`, `btn learn`, stisk přehraje hlášku | deska, člověk | ✅ (19. 12. 2026, podle zprávy uživatele) |
| Tlačítko Shelly na desce: cizí tlačítko ignorováno, šifrování, `loop 100` a nahrání MP3 při poslechu, doba od stisku do zvuku | deska, člověk | ⏳ |
| M3: zápis kopie běžící aplikace do druhého oddílu a ověření, poškozená kopie odmítnuta a spouštěcí oddíl zůstane, hlavička (cizí projekt, čip, data), velikosti, jedna aktualizace naráz | QEMU | ✅ 5 testů na emulované flash |
| M3: `POST /ota` proti napodobenině: sestavení bez podpisu 501, role, typ, délka, chyby zápisu a ověření vrátí přehrávač do provozu, úspěch → restart, stav firmwaru v `/status` | QEMU | ✅ 7 testů |
| M3: sestavení s kontrolou podpisu (zkušebním klíčem ve scratchpadu), podpis a jeho ověření skriptem `ota_sign.sh`, odmítnutí nepodepsaného sestavení | Mac | ✅ 1 507 316 B, rezerva 4,2 % (19. 12. 2026) |
| M3 na desce bez klíče: nový zavaděč s návratem, start z `ota_0`, `fw`, Bluetooth a tlačítko běží dál, web se sekcí firmwaru, `/ota` bez tokenu 401 | deska | ✅ (19. 12. 2026) |
| M3 na desce s klíčem: `scripts/ota_board_test.sh` (podpis, poškozený obraz, přerušení, aktualizace, potvrzení, návrat se zkušebním obrazem, hlášky zůstanou) | deska, člověk | ⏳ čeká na podpisový klíč |
| Poslech, limit hlasitosti a `loop 100` v zavřené hlavě | deska v hlavě | ⏳ figurka zatím není sestavená |
| Lupnutí při zapnutí nebo restartu | deska, člověk | ❔ ověřit |

Spuštění testů (sestaví testovací aplikaci a pustí ji v QEMU, trvá asi 3,5 minuty kvůli testům
knihovny na emulované flash):

```bash
ALZAK_TEST_TIMEOUT=900 scripts/qemu_unit_tests.sh
```

## Známá omezení M1

- **Nahrávání během přehrávání** může způsobit výpadek zvuku: LittleFS při úklidu metadat drží
  zámek a čtení MP3 čeká déle, než pokryje DMA (90 ms). V QEMU až sekundy. Na desce jeden
  pokus (nahrání 1 hlášky během přehrávání) proběhl bez výpadku; opakované nahrávání při plné
  knihovně zatím měřené není. Řešení (odmítat nahrávání během přehrávání, nebo čtecí úloha
  s vyrovnávací pamětí) vybereme, až se výpadek na desce ukáže.
- **HTTP server má jednu úlohu:** během velkého nahrávání nebo se zaseknutým klientem (až ~10 s)
  čekají i ostatní požadavky.
- **Chybné heslo Wi-Fi a restart:** příznak „nové, dosud nepřipojené údaje“ je jen v RAM. Po
  restartu se přístupový bod sám neotevře; otevři ho podržením tlačítka 8 s.
- **Routery jen s WPA1** se nepřipojí (ochrana proti snížení zabezpečení).
- Při opakovaných pokusech o připojení může telefon na přístupovém bodu krátce vypadnout
  (rádio skenuje jiné kanály).

## Deska Hydro (ESP32-C3)

Varianta pro poslech s hlasitějším zesilovačem MAX98357A a reproduktorem z desky Hydro
(ESP32-C3-MINI-1-N4, 4 MB flash). Stejný firmware, jiná volba `ALZAK_BOARD` a cíl `esp32c3`.
Piny jsou v [board.h](components/board/include/board.h): I²S BCLK GPIO 10, LRCLK GPIO 8, DIN GPIO 21,
tlačítko BOOT na GPIO 9. GPIO 21 je zároveň TX portu UART0, proto konzole i log běží přes
USB Serial/JTAG (konektor USB-C na desce, port `/dev/cu.usbmodem*`).

```bash
idf.py -B build-c3 -D SDKCONFIG=build-c3/sdkconfig -D IDF_TARGET=esp32c3 -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.hydro_c3" build
```

```bash
idf.py -B build-c3 -p /dev/cu.usbmodem<port> flash monitor
```

- **Jen vývojový kus:** deska, která prošla výrobním provisioningem Hydro (Secure Boot), nepodepsaný
  firmware Alzáka nespustí. Nepoužívat desku s vypálenými eFuses a nic na ní nevypalovat.
- Po nahrání má deska prázdné úložiště a Wi-Fi: postup jako u Atomu, viz *První nastavení Wi-Fi*.
  Skriptům (`upload_sounds.sh`, `m1_board_test.sh`) zadej port přes `-p`, výchozí hledají jen
  `/dev/cu.usbserial-*`.
- **Bez Bluetooth:** overlay `sdkconfig.bt_hid` je jen pro ESP32.
- **MP3 dekoduje Helix** (pevná řádová čárka, `chmorgan/esp-libhelix-mp3` 1.0.3 jen pro esp32c3,
  vlastní zámek `dependencies.lock.esp32c3`). C3 nemá FPU: minimp3 potřeboval asi 30 ms na každý
  36ms rámec a s Wi-Fi hlášky zaškobrtávaly (3 výpadky z 10). Helix dává stejné vzorky jako ffmpeg
  (SNR 82 dB). Atom dál používá minimp3. Licence Helixu: RPSL/RCSL, do repa se nevkládá.
- Velikost (21. 12. 2026): aplikace 1 178 KiB, v OTA slotu 1 536 KiB zbývá 23 %.
- **Na desce 21. 12. 2026:** boot, konzole přes USB, `wifi-set -p`, Wi-Fi, nahrání 11 hlášek a
  `loop 20` s MP3 a připojenou Wi-Fi: 0 výpadků, latence 3,2 ms, halda stabilní (106 KB volných).
  Poslech s Helixem a krabicovým reproduktorem: hraje čistě, bez zaškobrtávání. `loop 100` chybí.
- **Hlasitost:** zesilovač má zesílení jen 6 dB (R17 = 0 Ω spojuje GAIN_SLOT s VDD 5 V). Odpájení
  R17 dá 9 dB, spojení pinu 2 s GND 12 dB. Původní SMD měnič zní na řeč špatně; krabicový
  reproduktor na ploškách Spk+/Spk− hraje výrazně lépe. Při prvním poslechu začni na `vol 10`.

## Nastavení

`idf.py menuconfig` → *Alzak audio*, *Alzak board*, *Alzak web*. Hodnoty jsou návrhy pro první
prototyp; změnu a její důvod zapiš sem.

| Volba | Hodnota | Proč |
|---|---|---|
| `ALZAK_AUDIO_DEFAULT_VOLUME` | 25 % | Plán §5 |
| `ALZAK_AUDIO_MAX_GAIN_PCT` | 100 % plného rozsahu (v `sdkconfig.defaults`) | Zkouška na stole 19. 12. 2026: řeč nedrnčí ani na 100 %, 50 % bylo moc potichu. Ověřit v zavřené hlavě a případně snížit. Výchozí hodnota v Kconfig zůstává opatrných 50 % |
| `ALZAK_AUDIO_FADE_MS` | 10 ms | Náběh a doběh nahrávky bez lupnutí |
| `ALZAK_AUDIO_STOP_FADE_MS` | 8 ms | Rychlé ztišení při Stop bez cvaknutí |
| `ALZAK_AUDIO_DMA_DESC_NUM` × `_FRAME_NUM` | 6 × 240 snímků (90 ms) | Rezerva proti výpadkům; Stop doznívá nejvýš asi 110 ms |
| `ALZAK_AUDIO_TASK_PRIORITY` / `_CORE` | 19 / jádro 1 | Pod úlohou Wi-Fi (23), Wi-Fi běží na jádře 0. Doladit měřením pod zátěží Wi-Fi |
| `ALZAK_AUDIO_TASK_STACK` | 24 KiB | minimp3 potřebuje asi 16 KiB; naměřená rezerva 7 KiB |
| `ALZAK_BOARD` | Atom Echo (cíl esp32), Hydro (cíl esp32c3) | Piny a kontrola čipu v `board.h`; viz *Deska Hydro (ESP32-C3)* |
| `ALZAK_BUTTON_ACTIVE_LOW` | ano | Tlačítko spíná GPIO 39 (Atom) nebo GPIO 9 (Hydro) k zemi |
| `ALZAK_BUTTON_LONG_PRESS_MS` | 8000 ms | Plán M1: servisní režim |
| `ALZAK_WEB_TASK_STACK` | 8 KiB (v `sdkconfig.defaults`) | Kontrola MP3 potřebuje 1,4 KiB, webová vrstva v QEMU 2,8 KiB. Ověřit podle logu po nahrání |
| `HTTPD_MAX_REQ_HDR_LEN` | 1024 B | Hlavička `Authorization` s tokenem |
| `LITTLEFS_USE_MTIME` | vypnuto | Čas změny nikdo nepoužívá; kratší úklid metadat při nahrávání |

## Reproduktor

Místo původního měniče použij krabicový reproduktor **2 W, 8 Ω, 20 × 30 × 6,8 mm**
([LaskaKit](https://www.laskakit.cz/reproduktor-2w-8-20x30x6-8mm/)). Připojuje se dvěma vodiči na
výstup zesilovače, na desce Hydro na plošky Spk+/Spk−. Výstup je můstkový: žádný vodič nesmí na GND.
Po výměně začni poslech na `vol 10`. Vyzkoušeno s Atom Echo: hraje dobře a hlasitost nejspíš stačí.

Do hlavy se upevní vytištěným držákem 04B nebo 04C, viz
[models/README.md](../models/README.md#wired-speaker-assembly). Vyzkoušené jsou oba, 04C zní nepatrně
hlouběji. Atom Echo je pak mimo hlavu.

## Zvuky

- `sounds/` obsahuje originální nahrávky z ElevenLabs (MP3 44,1 kHz, asi 190 kbit/s).
- [scripts/convert_sounds.sh](../scripts/convert_sounds.sh) je převede do formátu podle plánu §5
  (MP3 mono, 16 kHz, 32 kbit/s CBR, bez metadat) do `sounds/16k/` a špičku srovná na −1 dBFS jako
  Normalize v Audacity (`--peak`, `--no-normalize`): hlášky se pak v hlasitosti liší o 3 dB místo 8 dB.
- `--loud` je pro malý reproduktor Atom Echo, kde je zesílení už na 100 %: přidá horní propust 200 Hz,
  kompresor a limiter na −3 dBFS. RMS hlášek stoupne z −17 až −20 dBFS na −13 až −15,5 dBFS,
  tedy o 5–7 dB při stejné špičce (měřeno 21. 12. 2026). Poslech na Atom Echo týž den: o trochu
  hlasitější, bez slyšitelného zkreslení. Výrazně víc dá jen jiný zesilovač a reproduktor.
- [scripts/upload_sounds.sh](../scripts/upload_sounds.sh) je nahraje do Alzáka a nechá jim názvy a kategorie (spouštíš sám, token čte z konzole).
- Převedené nahrávky mají 7–13 kB, celkem asi 100 kB. Testovací hláška M0 je `take_092502` ([main/assets/](main/assets/), MP3 a WAV 16 kHz, bez normalizace).

Převod jedné nahrávky ručně (příkaz z plánu):

```bash
ffmpeg -i vstup.wav -ac 1 -ar 16000 -c:a libmp3lame -b:a 32k -map_metadata -1 tiket.mp3
```

## Figurka pro 3D tisk

Model je ve složce [../models/](../models/README.md); návod tam je anglicky. Figurka je vysoká
250 mm. Atom Echo se zasune do hlavy a zvuk jde ven úsměvem. Hlava, ruce, boty a spodní díl jdou
sundat a kabel USB-C vede zadní stranou pasu.

- **Potřeba:** Atom Echo C008-C v původním pouzdře, 32 magnetů Ø 4 × 1,5 mm, kabel USB-C
  s rovnou koncovkou širokou nejvýš 14 mm, filament zelený, stříbrný nebo šedý, bílý a trochu
  černého.
- **Tiskni ve 100 %:** jiné měřítko změní uložení modulu, magnetů a kabelu. Nejdřív vytiskni
  zkušební díly z `models/fit-tests/`. Seznam dílů (`models/stl/`), oči ve dvou barvách (projekt
  pro AMS v `models/ams/` nebo ruční výměna filamentu) a postup sestavení jsou v README modelu.
- **Firmware a figurka:** před zavřením pasu přehraj hlášku (krok 7 sestavení). Poslech, limit
  hlasitosti (`ALZAK_AUDIO_MAX_GAIN_PCT`) a `loop 100` v zavřené hlavě zbývá ověřit (tabulka
  [Co je ověřené](#co-je-ověřené)).

## Struktura

| Část | Obsah |
|---|---|
| `main/` | Start a propojení komponent, tlačítko, konzole (diagnostika M0 a správa M1) |
| `components/board/` | Piny Atom Echo, kontrola čipu a flash, tlačítko s ošetřením zákmitů a dlouhým stiskem |
| `components/audio/` | Výstup I²S, WAV a MP3 z paměti i ze souboru, kontrola MP3, hlasitost, náběh, doběh, Stop |
| `components/audio/third_party/minimp3/` | Dekodér MP3, licence CC0, commit `1e6bba12c4e0` (18. 12. 2026) |
| `components/player/` | Fronta, priority, blokování opakování, ztlumení, náhodný výběr |
| `components/storage/` | NVS (nastavení, Wi-Fi, tokeny), knihovna hlášek na LittleFS, nahrávání |
| `components/network/` | Wi-Fi s opakovaným připojením, přístupový bod, servisní režim, stránka `/setup` |
| `components/bt_hid/` | Bluetooth ovládání (M2a, jen s `CONFIG_ALZAK_BT_HID`, hostitel NimBLE): poslech tlačítka BTHome (naučení, opakování, ochrana proti přehrání), klávesnice (vyhledání, připojení, párovací kód), vrácení paměti při vypnutí; bez volby jen prázdné funkce |
| `components/fw_update/` | Aktualizace po síti: zápis do volného oddílu, kontrola hlavičky, potvrzení nebo návrat po startu (M3) |
| `components/bthome/` | Čtení a dešifrování zpráv BTHome v2 (AES-CCM přes PSA Crypto), bez závislosti na Bluetooth |
| `components/web/` | HTTP server, REST API v1 a webové ovládání: `www/` se při sestavení komprimuje skriptem `tools/embed_assets.py`, který zároveň odmítne vložené skripty a styly, které by CSP zablokovala |
| `tests/unit_test_app/` | Jednotkové testy pro QEMU i desku (`test_*.c` se registrují samy) |
| `partitions.csv` | 2 × 1 536 KiB pro OTA, 960 KiB LittleFS (plán §5) |

M1 vzniklo ve swarmu čtyř agentů (playback, storage, network, web) nad pevnými rozhraními
komponent; každý pracoval ve vlastní větvi a integraci a slučování dělal hlavní agent.
