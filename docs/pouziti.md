# ⌨️ Použití

[← zpět na README](../README.md)

```bash
./playlist-sync                   # stáhni nové písničky a otaguj je
./playlist-sync --otagovat        # navíc otaguj i ručně přidané písničky
./playlist-sync -n                # jen ukaž, co by se stáhlo a nahrálo na server
./playlist-sync --server          # stáhni i písničky, které přidali ostatní
./playlist-sync -d ~/Hudba        # otaguj jinou složku, nic nestahuj
./playlist-sync -s faded          # přetaguj jednu písničku
./playlist-sync -x "Alex G - *"   # tyhle soubory příště přeskoč
./playlist-sync --help            # všechny přepínače
```

Před prvním skutečným během se vyplatí `-n`: ukáže, co by se stáhlo a jaké
tagy by se našly, a nic nezmění.

## Režimy

```mermaid
flowchart TD
    Start([./playlist-sync]) --> Q{"-d nebo -s?"}
    Q -- ano --> T[jen tagování souborů na disku<br/>Spotify ani server se nenačítá]
    Q -- ne --> Sp[stažení nových ze Spotify]
    Sp --> Srv{server v configu?}
    Srv -- ne --> Konec([hotovo])
    Srv -- ano --> G[načte seznam ze serveru]
    G --> F{"--server?"}
    F -- ano --> Dl[stáhne, co lokálně chybí] --> Up
    F -- ne --> Up[nahraje lokální písničky,<br/>které na serveru nejsou]
    Up --> Konec
```

## Přepínače

| Přepínač | Co dělá |
|---|---|
| `-h`, `--help` | vypíše nápovědu |
| `--otagovat` | po stažení projde všechna mp3 ve `slozka_mp3` (i podsložky) a otaguje ty, kterým chybí album nebo cover |
| `-d`, `--dir SLOŽKA` | nic nestahuje, jen otaguje mp3 v téhle složce (i podsložky). Lze zadat víckrát. |
| `-s`, `--pisnicka NÁZEV` | nic nestahuje, přetaguje jednu písničku. Stačí cesta k souboru nebo část názvu, na diakritice a velikosti písmen nezáleží. Vždy znovu, seznam přeskakovaných neplatí. Lze zadat víckrát. |
| `-x`, `--preskocit SOUBOR…` | přidá soubory nebo vzory (`*`, `?`) do `preskocit.txt` a skončí |
| `-n`, `--dry-run` | jen vypíše, co by se stáhlo, jaké tagy by se našly a co by se nahrálo na server / stáhlo z něj, nic nezapisuje |
| `-f`, `--force` | přetaguje i soubory, které už album i cover mají |
| `--save-cover` | uloží cover i jako `Soubor.jpg` vedle mp3 |
| `--min-score ČÍSLO` | minimální shoda pro přijetí výsledku hledání (0–1, výchozí 0.75) |
| `--server` | navíc stáhne písničky, které jsou na serveru a ve `slozka_mp3` chybí |
| `--server-url URL` | uloží adresu serveru do `config.json` a skončí (`""` = vypnout) |
| `--token TOKEN` | uloží tvůj token do `config.json` a skončí |
| `--odkaz SOUBOR URL` | nastaví na serveru odkaz, odkud se písnička stahuje (YouTube apod.), a skončí. Ostatní zařízení ji pak s `--server` stáhnou z odkazu místo hledání. `SOUBOR` jako u `-s`, `URL ""` odkaz smaže. Viz [server](server.md#odkaz-odkud-se-písnička-stahuje). |

Krátké přepínače jde spojovat (`-nf` = `-n -f`) a hodnotu napsat i jako
`--dir=SLOŽKA`. Slova bez přepínače se berou jako další složky pro `-d`.

S `-d` nebo `-s` program pracuje jen se soubory na disku a Spotify ani
server vůbec nenačítá. Ostatní přepínače platí ve všech režimech.

## Seznam přeskakovaných

Písničky, které se nedaří dohledat, by se zkoušely při každém `--otagovat`
znovu. Přidej je do seznamu přeskakovaných:

```bash
./playlist-sync -x "Neznámá Kapela - Písnička.mp3"
./playlist-sync -x "Alex G - *"
```

Seznam je v `preskocit.txt` vedle programu, jeden název souboru nebo vzor na
řádek. Řádky začínající `#` se ignorují.
