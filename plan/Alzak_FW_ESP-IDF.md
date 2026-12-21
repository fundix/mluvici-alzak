# Mluvící Alzák — zadání firmwaru pro M5Stack Atom Echo

**Verze zadání 1.1 · cílový čip `esp32` · ESP-IDF, CMake a FreeRTOS**

> Vytvoř firmware pro kancelářskou figurku, která po stisku klávesy nebo na povel z webu či interního systému přehraje krátkou českou hlášku. Začni funkčním přehráním jedné nahrávky na skutečném Atom Echo. Potom přidej Wi-Fi, REST API, správu zvuků, ovládání Bluetooth klávesnicí a aktualizace. Zdrojový kód, identifikátory a komentáře piš anglicky. Webové rozhraní a návod k obsluze piš česky.

## 1. Co má uživatel zažít

Kolega klikne na tlačítko **Máš na to tiket?** nebo interní aplikace pošle požadavek přes HTTP. Figurka hlášku jednou přehraje a vrátí se do klidu. Po deseti stejných událostech v jedné sekundě nesmí desetkrát zopakovat totéž. Obsluha může okamžitě zastavit přehrávání, ztlumit reproduktor nebo přidat další nahrávku přímo z telefonu.

Elektronika je v hlavě 250mm figurky. Celý modul zůstává v originálním krytu, mřížka míří zvukovodem do úsměvu. USB-C vede dolů skrz tělo a napájí zařízení. Po sestavení není pohodlný přístup k tlačítku ani LED. Běžná obsluha, diagnostika a aktualizace proto musí fungovat přes síť. První nahrání přes USB a nouzová obnova mohou vyžadovat otevření figurky.

## 2. Rozhodnutí a rozsah

- Použít čisté ESP-IDF a standardní `idf.py`. Bez PlatformIO, Arduino core a závislosti na cloudu.
- Pro sestavení na macOS vybrat a v projektu připnout konkrétní stabilní verzi ESP-IDF a závislostí. Výchozí kandidát je ESP-IDF 6.1.1. Kompatibilitu potvrdit čistým sestavením pro `esp32`.
- **První vydání** zahrnuje lokální MP3, frontu, Wi-Fi, REST API, český web, správu souborů, volitelnou Bluetooth numerickou klávesnici a OTA s návratem k předchozí verzi.
- **Další vydání** může přidat časový plán, vzdálené zvuky, WebSocket, MQTT a integrace. Mikrofon v první verzi vůbec neinicializovat.
- Hodnoty hlasitosti, časů, velikostí front a oddílů níže jsou návrhy pro první prototyp. Měnit je podle měření a důvod změny zapsat do README.

## 3. Hardware

Cílem je původní **M5Stack ATOM Echo / Atom Voice, SKU C008-C** s ESP32-PICO-D4, 4 MB flash a vestavěným reproduktorem 0,8 W. Firmware musí fungovat bez PSRAM. Při prvním spuštění ověřit typ čipu a velikost flash. Při odlišné variantě desky nejdřív zkontrolovat pinout.

| Funkce | GPIO | Použití |
|---|---:|---|
| NS4168 DATA | 22 | I²S výstup do zesilovače |
| NS4168 BCLK | 19 | Bitový takt |
| NS4168 LRCK / WS | 33 | Výběr kanálu, sdílený signál s mikrofonem |
| SPM1423 DATA | 23 | Rezervovat pro budoucí PDM vstup |
| RGB LED SK6812 | 27 | Volitelná indikace při vývoji |
| Uživatelské tlačítko | 39 | Testovací přehrání a servisní režim |

GPIO 19, 22, 23 a 33 ponechat internímu audiu. Při ladění začínat krátkou řečovou ukázkou s nízkou hlasitostí. Nepouštět do reproduktoru stejnosměrný signál, dlouhý bílý šum ani obdélník s plnou amplitudou.

## 4. Postup implementace

### M0 — ověřit zvuk na stole

1. Vytvořit minimální projekt s `CMakeLists.txt`, `sdkconfig.defaults`, `partitions.csv` a cílem `esp32`.
2. Přibalit krátký vlastní testovací vzorek PCM nebo WAV. Přehrát ho na stisk tlačítka přes `driver/i2s_std.h` a DMA. Začít s 16bitovým PCM, 16 kHz a standardním formátem Philips I²S. Mono vzorek zapsat do obou kanálů.
3. Ověřit čistý začátek i konec řeči. Zavést krátký náběh a doběh hlasitosti, po přehrání odeslat ticho. Po zapnutí zůstat potichu.
4. Přidat dekódování jednoho lokálního MP3 po rámcích. Výchozí knihovnou je `minimp3`. Ověřit nároky na zásobník, stabilitu a plynulost při zatížené Wi-Fi.

**Hotovo, když** lze 100× přehrát krátkou hlášku bez restartu, slyšitelného výpadku, postupného úbytku volné paměti nebo zaseknutí I²S. Zopakovat poslech i v zavřené hlavě. Podle drnčení a srozumitelnosti nastavit horní limit hlasitosti.

### M1 — vyvolat hlášku po síti

- Při prvním zapnutí bez konfigurace spustit dočasný SoftAP s jedinečným heslem. Při přípravě zařízení přes USB předat údaje správci. Stránka na `192.168.4.1` uloží konfiguraci Wi-Fi do NVS.
- Po úspěšném připojení vypnout SoftAP. Při běžném výpadku sítě opakovat připojení s rostoucí prodlevou, zachovat nastavení a dokončit rozehranou lokální hlášku.
- Dlouhým stiskem tlačítka po dobu 8 s otevřít servisní režim na 10 minut. Zachovat nahrávky. Po uložení neplatných údajů umožnit opravu.
- Vystavit API podle kapitoly 6. Přehrávání obsluhuje jediná audio úloha. HTTP handler předá příkaz do fronty a hned vrátí odpověď.

### M2 — webové ovládání a soubory

České rozhraní musí fungovat na mobilu i počítači bez internetu. Komprimované HTML, CSS a JavaScript vložit do firmware. Ovládací stránka má zobrazit aktuální hlášku, frontu, hlasitost, stav ztlumení, verzi firmware a volnou kapacitu.

- Velká tlačítka pro jednotlivé hlášky, náhodný výběr podle kategorie, **Stop** a **Ztlumit**.
- Formulář pro nahrání MP3, popisek, kategorii, poslech a smazání. Vysvětlit nepodporovaný formát i nedostatek místa.
- Stav v první verzi načítat pravidelným dotazem. WebSocket přidat až při skutečné potřebě.
- Na flash ukládat nastavení až po dokončení změny. Pohyb posuvníku nesmí vyvolat zápis do NVS při každém kroku.

### M2a — Bluetooth numerická klávesnice

**Cíl.** Položím na stůl běžnou Bluetooth numerickou klávesnici, stisknu `1` a Alzák řekne „A máš na to tiket?“. Po prvotním nastavení může být počítač vypnutý a Wi-Fi nedostupná. Volba **Bluetooth klávesnice** je ve výchozím stavu vypnutá. Připojení klávesnice není podmínkou startu zařízení.

#### Připojení

- Atom Echo bude Bluetooth HID Host. Pro první verzi počítat s jednou přímo připojenou klávesnicí. Podporovat Bluetooth Classic HID i BLE HID over GATT přes ESP-Bluedroid. Vycházet z příkladu `esp_hid_host` pro připnutou verzi ESP-IDF. Klávesnice fungující výhradně přes vlastní USB přijímač do tohoto rozsahu nepatří.
- Správce ve webu otevře **Ovladače → Přidat klávesnici**. Na 60 s spustit vyhledávání, ukázat název a typ připojení a počkat na výběr konkrétního zařízení. Pokud párování vyžaduje zadání kódu na klávesnici, zobrazit jej jen v aktivní relaci správce. Během párování nevyvolávat hlášky.
- Uchovat spárování v NVS. Po restartu, ztrátě dosahu nebo probuzení obnovovat spojení jen se známou klávesnicí. Při odpojení vymazat stav stisknutých kláves. Volba **Zapomenout zařízení** odstraní vazbu a ukončí spojení, mapování hlášek zůstane zachované.
- Při vypnutí funkce ukončit vyhledávání i spojení. Nedostupná klávesnice nesmí zdržovat web, přehrávání ani OTA. Do logu neukládat párovací kód ani historii zadaných kláves.

#### Výchozí mapování

| Klávesa | Akce |
|---|---|
| `1` | `tiket` — „A máš na to tiket?“ |
| `2` | `zaloz_tiket` — „Tak založ tiket!“ |
| `3` | `lokalne` — „Mně to lokálně funguje!“ |
| `4` | `produkce` — „Kdo zase rozbil produkci?“ |
| `5` | `patek` — „V pátek se nenasazuje!“ |
| `6` | `feature` — „To je přece feature!“ |
| `7` až `9` | Volné pro další hlášky |
| `0` | Náhodná hláška z celé knihovny |
| `+` a `−` | Zvýšit nebo snížit hlasitost o 5 procentních bodů |
| `×` | Přejít na další neprázdnou kategorii v abecedním pořadí |
| `÷` | Náhodná hláška z aktivní kategorie |
| `Enter` | Zopakovat poslední úspěšně dohranou hlášku |
| `Backspace` | Zastavit přehrávání a vyprázdnit frontu |
| Desetinná tečka nebo čárka | Přepnout ztlumení |

**Webový editor.** Zobrazit virtuální numerickou klávesnici, stav spojení a aktivní kategorii. Kliknutím na klávesu lze vybrat nahrávku podle názvu, náhodný výběr z kategorie, řídicí akci nebo žádnou akci. V režimu **Naučit klávesu** zachytit příští stisk bez přehrání. Umožnit test, uložení a návrat k výchozímu rozložení. Mapování ukládat podle stabilního ID zvuku. Po smazání nahrávky označit neplatnou vazbu a nic nepřehrát.

**Zpracování stisku.** Číst HID report podle deskriptoru a rozpoznat přechod z uvolněné na stisknutou klávesu. Ověřit oba stavy Num Lock a rozdíly v kódech desetinné klávesy. Držení číslice spustí zvuk jen jednou. Opakování při držení povolit pouze pro hlasitost. Při změně hlasitosti zachovat ztlumení.

Příkazy z klávesnice, webu a API sdílejí frontu i pravidla v kapitole 5. Bluetooth callback pouze předá událost. `Enter` smí obejít desetisekundovou prodlevu po dohrání, pokud stejná hláška právě nehraje ani nečeká. Neobchází ztlumení ani OTA. Chybí-li poslední hláška, nedělat nic. Výchozí kategorií je první neprázdná kategorie. Po smazání poslední nahrávky v kategorii zvolit další dostupnou.

**Kontrola kapacity už při prototypu.** Přidat volbu sestavení `CONFIG_ALZAK_BT_HID` a porovnat sestavení s HID i bez něj. Změřit velikost obrazu a rezervu RAM při souběhu Wi-Fi, Bluetooth, MP3 a webu. Samotné vypnutí ve webu neuvolní místo v obrazu firmware. Pokud se podepsaný obraz nevejde do 1 536 KiB, před změnou partition tabulky vyhodnotit podporu pouze používaného typu Bluetooth a velikost webových souborů. Zachovat možnost rollbacku.

### M3 — údržba bez otevření figurky

- Přes web přijmout aplikační `.bin`, prověřit kompatibilitu obrazu s cílem a jeho pravost. Pro běžný provoz ověřovat podpis aktualizace. Klíč pro podepisování držet mimo repozitář.
- Zapisovat po blocích do neaktivního OTA oddílu. Během aktualizace odmítat přehrávání i změny souborů. Po chybě ponechat aktivní původní obraz.
- Zapnout rollback. Novou verzi potvrdit až po úspěšné inicializaci NVS, souborového systému, audia a řídicí úlohy. Dočasná nedostupnost kancelářské Wi-Fi sama o sobě není důvod k návratu.
- Aktualizace zachová konfiguraci i nahrávky. Při změnách formátu dat myslet na návrat ke starší verzi. V prototypu neprovádět nevratné změny eFuse.

## 5. Přehrávání a data

| Parametr | Výchozí chování |
|---|---|
| Vstup | MP3 mono, 16 kHz, 32 kbit/s CBR. Ostatní formáty v první verzi odmítnout s vysvětlením |
| Hlasitost | Po prvním spuštění 25 %, rozsah 0–100 % kalibrovaného maxima |
| Fronta | Nejvýše 8 čekajících položek, jedna právě hraná |
| Priority | `high`, `normal`, `low`. V rámci priority zachovat pořadí přijetí |
| Přerušení | Vyšší priorita nepřeruší právě hranou hlášku. Stop obejde frontu a vyprázdní ji |
| Ochrana před opakováním | Stejné ID nezařazovat, pokud už čeká nebo hraje. Po dohrání blokovat 10 s |
| Ztlumení | Zastavit zvuk, zahodit frontu, odmítnout další hlášky a stav uchovat po restartu |
| Náhodná volba | Vybrat dostupné ID z kategorie. Pokud lze, neopakovat poslední přehrané ID |
| Chybný soubor | Zapsat důvod, ukončit položku a pokračovat další. Nikdy nezůstat ve smyčce dekodéru |

Audio číst postupně do omezených bufferů. Nikdy nedržet celý zvuk ani aktualizační obraz v RAM. Načítání souboru nenechat blokovat síťovou obsluhu. Stop musí fungovat i při plné frontě. Po přerušení přehrávání nesmí v DMA zůstat slyšitelný konec staré hlášky.

Pro převod řeči na Macu lze použít následující příkaz.

```bash
ffmpeg -i vstup.wav -ac 1 -ar 16000 -c:a libmp3lame -b:a 32k -map_metadata -1 tiket.mp3
```

**Uložení.** V LittleFS držet zvuky a katalog s poli `id`, `title`, `category` a `size_bytes`. Název souboru odvodit z validovaného ID. Při uploadu zapisovat do dočasného souboru, zkontrolovat dekódovatelnost a teprve poté nahradit starou verzi. Po výpadku napájení obnovit konzistentní katalog. Při chybě připojení souborového systému automaticky neformátovat.

### Pracovní rozdělení flash

Návrh pro 4 MiB s tabulkou oddílů na `0x8000`. Dvě aplikace pro střídavou OTA, bez samostatné factory aplikace.

```csv
# Name, Type, SubType, Offset, Size
nvs,data,nvs,0x9000,0x5000
otadata,data,ota,0xE000,0x2000
ota_0,app,ota_0,0x10000,0x180000
ota_1,app,ota_1,0x190000,0x180000
audio,data,littlefs,0x310000,0xF0000
```

Každý aplikační oddíl má 1 536 KiB. LittleFS má 960 KiB. Tři sekundy řeči při 32 kbit/s zaberou přibližně 12 kB bez režie. Pro začátek plánovat 50 takových hlášek a zbytek ponechat na režii, delší soubory a bezpečnou výměnu nahrávek. Před finálním rozdělením zkontrolovat `idf.py partition-table`, `idf.py size` a skutečnou velikost podepsaného obrazu včetně webu.

## 6. REST API v1

Předpona `/api/v1`. Pro integrace použít token v hlavičce `Authorization: Bearer …`. Oddělit oprávnění přehrávače od správy souborů, konfigurace a OTA. Pro běžný provoz chránit přenos TLS, případně použít interní reverzní proxy a omezit přímý přístup k zařízení. Tokeny, hesla ani privátní klíče nevypisovat do logů. ESP nevystavovat přímo do internetu.

| Metoda a cesta | Chování |
|---|---|
| `GET /status` | Verze, stav přehrávače, ID hlášky, délka fronty, hlasitost, ztlumení, volná flash a heap |
| `GET /sounds` | Seznam hlášek s popisky a kategoriemi |
| `POST /play` | Přijme právě jedno z polí `id` nebo `category` a volitelnou `priority` |
| `POST /stop` | Okamžitě zastaví přehrávání a vyprázdní frontu |
| `PATCH /settings` | Změní pouze předaná pole, např. `{"volume":30,"muted":false}` |
| `PUT /sounds/{id}` | Nahraje binární `audio/mpeg`. Volitelné parametry URL `title` a `category` |
| `DELETE /sounds/{id}` | Smaže nahrávku, která právě nehraje ani nečeká ve frontě |
| `POST /ota` | Přijme podepsaný aplikační obraz jako `application/octet-stream` |

### Správa klávesnice

Následující rozhraní vyžaduje oprávnění správce. Web je používá i pro první připojení. Stav Bluetooth zahrnout do `GET /status` jako `disabled`, `disconnected`, `pairing` nebo `connected`. V sestavení bez HID vracet `unavailable`.

| Metoda a cesta | Chování |
|---|---|
| `PATCH /settings` | Pole `bt_keyboard_enabled` zapíná nebo vypíná ovládání klávesnicí |
| `POST /keyboard/scan` | Otevře na 60 s vyhledávání zařízení |
| `GET /keyboard` | Vrátí stav, známé zařízení, aktivní kategorii a během vyhledávání seznam kandidátů |
| `POST /keyboard/pair` | Zahájí párování podle dočasného `candidate_id` z aktuálního vyhledávání |
| `DELETE /keyboard/bond` | Odpojí a zapomene klávesnici |
| `GET /keyboard/bindings` | Vrátí aktuální přiřazení a případné chybějící zvuky |
| `PATCH /keyboard/bindings` | Ověří všechny změny a uloží je najednou. Ostatní klávesy ponechá beze změn |

Příklad těla požadavku pro změnu tří kláves

```json
{
  "kp_1": {"action": "play", "id": "tiket"},
  "kp_7": {"action": "random", "category": "dev"},
  "kp_backspace": {"action": "stop"}
}
```

### Příklad integrace

```bash
export ALZAK_URL='https://alzak.example.internal/api/v1'
# Set ALZAK_TOKEN in the environment before running these commands.
curl --fail-with-body -X PUT "$ALZAK_URL/sounds/tiket?category=office" \
  -H "Authorization: Bearer $ALZAK_TOKEN" \
  -H 'Content-Type: audio/mpeg' --data-binary @tiket.mp3

curl --fail-with-body "$ALZAK_URL/play" \
  -H "Authorization: Bearer $ALZAK_TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"id":"tiket","priority":"normal"}'
```

Po přijetí vrátit HTTP `202` a například `{"request_id":42,"id":"tiket","state":"queued"}`. Přijetí do fronty nepotvrzuje dokončení přehrávání.

Použít `400` pro neplatná data, `401/403` pro chybu přístupu, `404` pro neznámou hlášku, `409` při ztlumení nebo obsazeném souboru, `415` pro nepodporovaný formát, `429` při opakování nebo plné frontě, `503` během OTA a `507` při nedostatku místa. Při chybě vrátit stabilní kód, např. `{"error":"cooldown","retry_after_ms":6400}`. ID musí odpovídat `^[a-z0-9_-]{1,48}$`.

## 7. Navržené členění projektu

| Část | Odpovědnost |
|---|---|
| `main/` | Inicializace, spuštění komponent a kontrola po OTA |
| `components/board/` | GPIO, tlačítko, LED a konfigurace desky |
| `components/audio/` | I²S, DMA, dekodér, hlasitost a zastavení |
| `components/player/` | Fronta, priority, časové blokování a náhodný výběr |
| `components/storage/` | LittleFS, katalog, NVS a obnova po chybě |
| `components/network/` | Wi-Fi, SoftAP a opakované připojení |
| `components/bt_keyboard/` | HID Host, párování, obnova spojení a převod HID reportů na stisky |
| `components/controls/` | Sdílené akce, přiřazení kláves a aktivní kategorie |
| `components/web/` | API, ověření oprávnění a vložené webové soubory |
| `components/updater/` | Příjem obrazu, ověření, výběr oddílu a rollback |
| `tests/` | Testy fronty, validace, API a postupy pro zkoušky na desce |

Přehrávač má jediného vlastníka I²S. Ostatní komponenty mu posílají příkazy přes FreeRTOS. Počet úloh, jejich priority, velikost zásobníků a případné připnutí na jádro zvolit podle měření. V diagnostice sledovat minimum volného heapu, největší volný blok, rezervu zásobníku úloh a počet výpadků audia.

## 8. Přejímací testy první verze

- [ ] Čistý checkout lze podle README sestavit a nahrát přes USB na Macu.
- [ ] Po prvním nastavení a restartu se zařízení připojí k Wi-Fi, zachová hlasitost i ztlumení a samo nepromluví.
- [ ] Při nečinném zařízení začne lokální hláška v běžné LAN do 500 ms od přijetí požadavku. Stop umlčí reproduktor do 200 ms. Oba časy změřit.
- [ ] Deset požadavků na stejné ID během sekundy přehraje hlášku jednou. Při plné frontě funguje Stop. Vyšší priorita přeskočí čekající běžné položky.
- [ ] Ztráta Wi-Fi uprostřed hlášky neukončí lokální zvuk. Po návratu sítě lze znovu ovládat zařízení bez restartu.
- [ ] Poškozený MP3, plný disk ani přerušený upload nezničí předchozí platnou nahrávku. Pokus použít cestu místo ID je odmítnut.
- [ ] Token pro přehrávání nemůže nahrávat firmware ani měnit nahrávky. Neplatný podpis aktualizace je odmítnut.
- [ ] Přerušení OTA ponechá zařízení spustitelné. Testovací obraz s úmyslně neúspěšnou kontrolou po startu vyvolá rollback. Nahrávky zůstanou dostupné.
- [ ] Proběhne 24hodinový test s opakovaným přehráváním a provozem webu bez nečekaného restartu nebo známek úniku paměti.
- [ ] Spárovat klávesnici přes web, přiřadit `1` hlášce `tiket` a restartovat Atom. Bez přístupu k Wi-Fi ověřit obnovení spojení, přehrání a Stop.
- [ ] Ověřit alespoň jednu klávesnici Classic HID a jednu BLE HID. U každé zaznamenat model, funkci Num Lock, desetinné klávesy, dobu probuzení a zda první stisk probudí zařízení, nebo se také doručí. Chybějící stisk nesimulovat.
- [ ] Podržení číslice ani opakovaný HID report nezdvojí hlášku. Stop obejde plnou frontu. Enter po dohrání zopakuje hlášku právě jednou. Ztlumení zabrání přehrání ze všech zdrojů.
- [ ] Správa kláves odmítne nepovolený přístup. Po zapomenutí zařízení se klávesnice sama znovu nepřipojí. Smazaný zvuk zůstane v editoru označený jako chybějící.
- [ ] Během přehrávání a obsluhy webu ověřit opakované odpojení klávesnice. Zaznamenat minimální volný heap, rezervu zásobníků, velikost obou variant firmware a výsledek OTA s aktivním HID.

## 9. Náměty pro další verzi

- **Samostatná BLE tlačítka.** Volitelná komponenta `ble_remote` pro Shelly BLU Button1 a BLU RC Button 4. Přijímat události BTHome v2 pasivním skenováním. Ve webu povolit konkrétní ovladače a pro každé tlačítko mapovat jednoduchý, dvojitý, trojitý a dlouhý stisk přes `controls`. Potlačit duplicitní vysílání podle zařízení a ID paketu. U šifrovaných zpráv ověřit klíč. Využít stejný Bluetooth stack jako HID a ověřit souběh skenování s klávesnicí a Wi-Fi.
- **Více profilů.** Umožnit přepínat celé rozložení kláves podle týmu nebo situace.
- **Pracovní doba.** SNTP, časové pásmo Europe/Prague včetně letního času, víkendy, náhodné intervaly a denní limit. Automatické hlášky ve výchozím stavu vypnuté. Bez platného času mlčet.
- **Integrace.** Interní služba přijme událost z GitHubu, GitLabu nebo Jiry, ověří ji a přes lokální API vybere hlášku. Volitelně přidat MQTT a WebSocket pro stav přehrávání.
- **Větší knihovna.** Streamovat MP3 po blocích z povoleného HTTPS serveru. Omezit dobu čekání a při výpadku použít lokální náhradní hlášku. Nepřijímat libovolnou URL od volajícího.
- **Mikrofon.** Nejprve prověřit sdílený GPIO 33 a přepínání vstupu a výstupu. Aktivovat pouze výslovným nastavením. Pro reakci na hluk zpracovávat úroveň lokálně bez ukládání či odesílání řeči.

### První sada hlášek

| ID | Kategorie | Text |
|---|---|---|
| `tiket` | `office` | „A máš na to tiket?“ |
| `zaloz_tiket` | `office` | „Tak založ tiket!“ |
| `lokalne` | `dev` | „Mně to lokálně funguje!“ |
| `produkce` | `dev` | „Kdo zase rozbil produkci?“ |
| `patek` | `deploy` | „V pátek se nenasazuje!“ |
| `feature` | `dev` | „To je přece feature!“ |

## 10. Co předat po implementaci

Repozitář s projektem, připnutými závislostmi, zdrojovými kódy webu, příkladem převodu audia a českým README. Popsat první flash, připojení Wi-Fi, párování a mapování klávesnice, správu přístupu, OTA i nouzovou obnovu. Přiložit výstup velikosti sestavení a seznam skutečně provedených testů. Rozlišit výsledky sestavení, simulace a fyzické zkoušky na desce.

**První úkol pro navazující vlákno** je realizovat M0 v samostatném adresáři `alzak-fw/`. Nejdřív ověřit dostupné prostředí ESP-IDF a sestavit test zvuku. Pokud deska není připojená, dodat sestavitelný projekt a přesný postup zkoušky. Poslech ani zátěžový test bez hardware neoznačovat za hotový.

## Technické podklady

- [M5Stack Atom Voice C008-C — specifikace, zapojení a omezení reproduktoru](https://docs.m5stack.com/en/atom/Atom_Voice)
- [ESP-IDF — I²S pro ESP32](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/i2s.html)
- [ESP-IDF — tabulky oddílů](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/partition-tables.html)
- [ESP-IDF — OTA a rollback](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/system/ota.html)
- [LittleFS pro ESP-IDF](https://components.espressif.com/components/joltwallet/littlefs)
- [minimp3 — zdrojový kód dekodéru](https://github.com/lieff/minimp3)
- [ESP-IDF — Bluetooth HID Host a příklad esp_hid_host](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/bluetooth/esp_hidh.html)
- [ESP-IDF — možnosti Bluedroid a NimBLE](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/ble/overview.html)
- [ESP-IDF — souběh Bluetooth a Wi-Fi](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/coexist.html)
- [BTHome v2 — struktura zpráv a události tlačítek](https://bthome.io/format/)
- [Shelly BLU RC Button 4 — pořadí tlačítek ve zprávě](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU/wall_us/)
