# playlist-sync

Stáhne písničky ze Spotify playlistů jako mp3 a otaguje je (název, interpret,
album, rok, žánr, číslo stopy, cover). Volitelně je sdílí s ostatními přes
společný seznam na serveru.

```mermaid
flowchart LR
    S[🎧 Spotify<br/>playlisty] -->|seznam písniček| P(playlist-sync)
    P -->|hledá a stahuje| Y[▶️ YouTube<br/>yt-dlp]
    P -->|dohledá tagy| D[🏷️ Deezer / iTunes]
    P ==>|otagovaná mp3| M[(📁 slozka_mp3)]
    P <-.->|sdílený seznam| R[🖥️ server<br/>přes Tailscale]
```

## Rychlý start

```bash
sudo dnf install ffmpeg gcc-c++ cmake libcurl-devel taglib-devel utf8proc-devel json-devel
cmake -B build && cmake --build build
cp config-example.json config.json    # doplň playlist_url a slozka_mp3
./playlist-sync -n                    # nejdřív na zkoušku, nic nezmění
./playlist-sync
```

Potřebuješ ještě `yt-dlp`, viz [Instalace](docs/instalace.md).

## Nejčastější příkazy

| Příkaz | Co udělá |
|---|---|
| `./playlist-sync` | stáhne nové písničky a otaguje je |
| `./playlist-sync -n` | jen ukáže, co by se stalo |
| `./playlist-sync --server` | stáhne i písničky, které přidali ostatní |
| `./playlist-sync -s faded` | přetaguje jednu písničku |
| `./playlist-sync --help` | všechny přepínače |

## Návody

| | |
|---|---|
| 📦 [Instalace a nastavení](docs/instalace.md) | programy, knihovny, kompilace, `config.json` |
| ⌨️ [Použití](docs/pouziti.md) | přepínače, seznam přeskakovaných |
| ⚙️ [Jak to funguje](docs/jak-to-funguje.md) | stahování, hledání tagů, skóre shody |
| 🖥️ [Sdílený seznam na serveru](docs/server.md) | nasazení, tokeny, API |
| 🛠️ [Práce na kódu](docs/vyvoj.md) | struktura `src/main.cpp`, soubory v repu |
| 🩹 [Časté problémy](docs/problemy.md) | chybové hlášky a co s nimi |
