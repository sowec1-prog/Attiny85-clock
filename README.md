# Hodiny ATtiny85 + SH1106

Samostatný experimentální sketch pro ATtiny85 DIP-8. 

## Co sketch obsahuje

- SH1106 128×64 přes I²C; vlastní malý ovladač bez grafické knihovny.
- Jeden 128B stránkový buffer místo 1 024B celého framebufferu.
- 24hodinový čas, dvě drátové dotykové elektrody: jedna přidává hodinu, druhá minutu. Krátký dotyk přidá 1; podržení začne po 550 ms opakovat změnu.
- Čas začíná po zapnutí na 12:00. Bez RTC se po vypnutí neuchová a přesnost interního oscilátoru není ověřena.
- Pracovník zůstává 20×20 px; má 4 snímky chůze každým směrem a 4 pracovní snímky. Leze po žebříku a mění pouze segmenty, které se liší od cílového času; mezi segmenty zůstává tmavá mezera.
- Pasivní piezo na PB1: hodinové pípání 2 kHz, počet pípnutí podle hodiny v 12hodinovém cyklu.

## Naměřená velikost

Sestaveno Arduino CLI 1.2.0, ATTinyCore 1.5.2, ATtiny85 bez bootloaderu, interní 8 MHz, `millis()` zapnuté, LTO zapnuté:

- Flash: **4 728 / 8 192 B** (57,71 %), volných **3 464 B**.
- Globální SRAM: **207 / 512 B** (40,43 %), zbývá **305 B** pro zásobník a lokální proměnné.
- Z globální SRAM zabírá stránkový buffer displeje 128 B.
- Bitmapy pracovníka: 12 × 60 B = **720 B flash**.

Jde o výsledek konkrétního sestavení; jiná verze core nebo jiné volby mohou velikost změnit. Zbývající SRAM není celá bezpečně použitelná jako další statická data, protože ji potřebuje zásobník.

## Arduino IDE

Otevři `Hodiny_ATtiny85_ArduinoIDE.ino`; ostatní `.cpp` a `.h` soubory musí zůstat vedle něj ve stejné složce. Pro sestavení zvol:

- Board: **ATtiny25/45/85 (No bootloader)**
- Chip: **ATtiny85**
- Clock: **8 MHz (internal)**
- `millis()/micros()`: **Enabled**
- LTO: **Enabled**

Použitý FQBN:

```text
ATTinyCore:avr:attinyx5:chip=85,clock=8internal,millis=enabled,LTO=enable
```

Na tomto počítači je ATTinyCore 1.5.2 nainstalovaný v Arduino IDE. Sketch nepotřebuje U8g2 ani další knihovnu displeje.

## DIP-8 zapojení

| DIP pin | ATtiny85 | Funkce |
|---:|---|---|
| 1 | PB5 / RESET | Nechat jako RESET |
| 2 | PB3 | Dotyk „+ hodina“ |
| 3 | PB4 | Dotyk „+ minuta“ |
| 4 | GND | Společná zem |
| 5 | PB0 | OLED SDA |
| 6 | PB1 | Pasivní piezo |
| 7 | PB2 | OLED SCL |
| 8 | VCC | Napájení |

Každý dotykový drátek je elektroda připojená k příslušnému pinu; mezi pinem a GND patří **1 MΩ pull-down rezistor**. Při zapnutí se změří klidová úroveň, proto se elektrod během startu nedotýkej. Citlivost se může lišit podle délky drátku, napájení a okolního rušení; tento obvod je potřeba doladit na skutečném zapojení.

OLED a ATtiny85 musí mít společnou zem. Ověř napájecí napětí modulu a I²C pull-upy: SDA/SCL nesmí být vytažené na napětí vyšší, než snese OLED. Moduly často pull-upy obsahují; pokud ne, je potřeba je doplnit.

## Ověření a omezení

Sketch byl úspěšně **zkompilován**, ale nebyl nahrán ani ověřen na fyzickém ATtiny85/OLED/touch elektrodách. Kompilace potvrzuje velikost a syntaxi, nikoli citlivost dotyku, správné napájení ani funkci displeje v konkrétním modulu. Pro přesné hodiny bude vhodnější externí RTC.

`tools/generate_worker_frames_20.py` vytváří 20×20 bitmapy z generátoru pracovníka v projektu `AIasysten/litvinov-oled`; pro samotné Arduino sestavení tento skript není potřeba, používá se hotový `worker_frames_20.h`.
