# Mluvící Alzák

Mluvící stolní figurka Alzáka, vysoká 250 mm. Tělo je vytištěné na 3D tiskárně a v hlavě je
M5Stack Atom Echo (ESP32) s vlastním firmwarem. Alzák přehrává krátké hlášky z webu v telefonu,
přes REST API nebo na stisk bezdrátového tlačítka Shelly BLU Button1.

![Sestavená figurka, rozložený pohled a řez s Atom Echo](models/images/assembly.png)

> **Neoficiální fanouškovský projekt.** Nemá nic společného se společností Alza.cz a.s., která ho
> neschválila ani nepodporuje. Jméno Alzák a podoba postavy patří Alza.cz a.s.

## Co je v repozitáři

| Složka | Obsah |
| --- | --- |
| [alzak-fw/](alzak-fw/README.md) | Firmware v ESP-IDF 6.1.1: přehrávání MP3 s frontou, Wi-Fi s nastavením přes vlastní přístupový bod, české webové ovládání, REST API s tokeny, Bluetooth tlačítko a podepsané aktualizace přes Wi-Fi. Návod k sestavení, nahrání a nastavení. |
| [models/](models/README.md) | Díly k tisku (STL), projekt Bambu Studio pro dvoubarevné oči, zkušební díly a postup sestavení (anglicky). |
| [sounds/](sounds/) | Hlášky: originály z ElevenLabs a v `sounds/16k/` převedené MP3, které Alzák přehrává. |
| [scripts/](scripts/) | Převod a nahrání hlášek, zkoušky na desce, podpis aktualizací a jednotkové testy v QEMU. |
| [plan/](plan/Alzak_FW_ESP-IDF.md) | Zadání firmwaru: milníky, REST API a akceptační testy. |

## Jak začít

1. Vytiskni a slož figurku podle [models/README.md](models/README.md). Nejdřív vytiskni zkušební díly.
2. Sestav a nahraj firmware podle [alzak-fw/README.md](alzak-fw/README.md) a nastav Wi-Fi.
3. Nahraj hlášky ve webu Alzáka (Správa hlášek) nebo skriptem `scripts/upload_sounds.sh`.

## Hlášky

Hlas vznikl v ElevenLabs podle textového popisu, není to klon skutečného hlasu:

```text
Native Czech male cartoon alien mascot voice.
Very high-pitched, strongly nasal, slightly raspy
and squeaky voice. Extremely energetic, mischievous,
cheeky and deliberately annoying. Exaggerated Czech
pronunciation, sharp consonants, dramatic pitch jumps
and explosive emphasis on the last word of each sentence.
Fast-paced, theatrical advertising delivery with
comedic timing. Adult male performing a cartoon character.
Clean studio recording.
```

Vlastní nahrávky převede `scripts/convert_sounds.sh` do formátu, který Alzák přehrává: MP3 mono,
16 kHz, 32 kbit/s, špička na −1 dBFS. ID hlášky je `take_HHMMSS` podle času v názvu souboru.

## Licence

- Firmware a skripty: [MIT](LICENSE).
- 3D modely (`models/`) a hlášky (`sounds/`): [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/deed.cs),
  tedy s uvedením autora a jen nekomerčně. Hlášky jsou vytvořené v ElevenLabs.
- Převzatý kód: dekodér minimp3 v `alzak-fw/components/audio/third_party/minimp3` (CC0).
  ESP-IDF (Apache 2.0) a komponenty `joltwallet/littlefs`, `espressif/cjson` a `espressif/mdns`,
  které se stáhnou při sestavení, mají vlastní licence.

## In English

A 250 mm talking desk figure: a 3D-printed body with an M5Stack Atom Echo (ESP32) in its head,
running custom ESP-IDF firmware. It plays short voice clips from a phone web UI, a REST API or a
Shelly BLU Button1. The [printing and assembly guide](models/README.md) is in English; the
firmware documentation is in Czech. Unofficial fan project, not affiliated with or endorsed by
Alza.cz a.s., which owns the Alzák name and character. Code: MIT. Models and sounds: CC BY-NC 4.0.
