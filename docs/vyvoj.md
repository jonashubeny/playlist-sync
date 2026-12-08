# 🛠️ Práce na kódu

[← zpět na README](../README.md)

Celý klient je v jednom souboru `src/main.cpp`, rozděleném na části
(`// ========== jmeno ==========`). Každá část smí používat jen to, co je
nad ní:

```mermaid
flowchart TD
    A["vypis · json · text · proces · soubory"] --> B[http]
    B --> C[pisnicka]
    C --> D[server]
    D --> E[preskakovane]
    E --> F[spotify]
    F --> G[youtube]
    G --> H[metadata]
    H --> I[tagy]
    I --> J[prepinace]
    J --> K[main]
```

| Část | Co v ní je |
|---|---|
| `vypis`, `json` | výpisy, `ChybaUzivatele`, bezpečné čtení JSON |
| `text`, `proces`, `soubory` | Unicode, spouštění programů bez shellu, soubory a cesty |
| `http` | HTTP klient nad libcurl |
| `pisnicka` | `Pisnicka`, `jmenoSouboru`, čtení a zápis `playlist.json` |
| `server` | sdílený seznam: `Server` (`GET`/`POST /pisnicky`), `ZaznamServeru` |
| `preskakovane` | seznam přeskakovaných (`preskocit.txt`) |
| `spotify` | načtení playlistů z embed stránky Spotify |
| `youtube` | stažení mp3 přes `yt-dlp` |
| `metadata` | hledání na Deezeru a iTunes, skóre shody (`Hledac`) |
| `tagy` | zápis tagů přes TagLib a tagování souborů (`Tagovac`) |
| `prepinace` | přepínače (`getopt_long`) a nápověda |
| `main` | config, běh stahování (`stahujZPlaylistu`, `synchronizujSeServerem`) a tagování (`jenTaguj`), `main` |

## Běžný postup

```bash
# uprav src/main.cpp
cmake --build build           # zkompiluj, varování (-Wall -Wextra) ber vážně
./playlist-sync -n            # vyzkoušej bez zápisu
./playlist-sync -n -s faded   # vyzkoušej tagování jedné písničky
```

Testy nejsou, ověřuje se ručně, typicky přes `-n`.

Užitečné varianty kompilace:

```bash
# ladicí verze (pro gdb, bez optimalizací)
cmake -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build

# compile_commands.json pro clangd / napovídání v editoru
cmake -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON && ln -sf build/compile_commands.json .
```

## Na co dát pozor

- **`jmenoSouboru`** určuje název mp3 a podle něj se pozná, jestli je písnička
  stažená. Jakákoli změna (i jiné ořezání mezer) způsobí, že se na všech
  zařízeních začnou stahovat znovu písničky, které už tam jsou.
- Chyba jedné písničky nesmí shodit celý běh: vypsat a pokračovat
  (viz `Tagovac::otaguj`).
- Spotify data se čtou z embed stránky (`open.spotify.com/embed/...`, blok
  `__NEXT_DATA__`). Když Spotify stránku změní, program skončí hláškou „nejsou
  data playlistu“ a je potřeba upravit část `spotify` v `src/main.cpp`.
- Identifikátory, výpisy i komentáře česky. Komentáře bez diakritiky, texty
  pro uživatele s diakritikou.

## Soubory v repu

| Soubor | Co v něm je |
|---|---|
| `src/main.cpp` | zdroják programu |
| `CMakeLists.txt` | jak program zkompilovat |
| `playlist-sync` | zkompilovaný program (není v gitu) |
| `config.json` | nastavení (není v gitu), vzor v `config-example.json` |
| `playlist.json` | poslední načtený obsah playlistů (není v gitu) |
| `preskocit.txt` | seznam přeskakovaných souborů |
| `server/seznam-server.js` | server se sdíleným seznamem písniček |
| `server/docker-compose.yml`, `server/nasad.sh` | nasazení serveru na jonas-serveru |
| `server/spust-lokalne.sh` | server na zkoušení na vlastním počítači |
| `server/.env`, `server/data/` | Tailscale IP, seznam a tokeny na serveru (není v gitu) |
| `docs/` | tyhle návody |
| `playlist-sync.js`, `package.json` | původní verze v Node.js, zatím ponechaná pro porovnání |
