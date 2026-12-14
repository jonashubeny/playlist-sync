# 📦 Instalace a nastavení

[← zpět na README](../README.md)

Program je napsaný v C++ (`src/main.cpp`), takže ho na každém zařízení
nejdřív zkompiluješ.

```mermaid
flowchart LR
    A[1. yt-dlp<br/>a ffmpeg] --> B[2. kompilátor<br/>a knihovny] --> C[3. cmake] --> D[4. config.json] --> E["./playlist-sync -n"]
```

## 1. Programy, které playlist-sync spouští

`yt-dlp` stahuje z YouTube, `ffmpeg` převádí do mp3 a `ffprobe` zjišťuje délku
skladby.

```bash
# Fedora
sudo dnf install ffmpeg
# yt-dlp radši přímo od autorů, verze v distribuci často nestíhá změny YouTube
mkdir -p ~/.local/bin
curl -L https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp -o ~/.local/bin/yt-dlp
chmod +x ~/.local/bin/yt-dlp
```

Když yt-dlp přestane stahovat, aktualizuj ho: `yt-dlp -U`.

## 2. Kompilátor a knihovny

Potřebuješ kompilátor s C++20 a `std::format` (GCC 13+ nebo Clang 17+), CMake
a vývojové balíčky těchto knihoven:

| Knihovna | K čemu |
|---|---|
| libcurl | stahování (Spotify, Deezer, iTunes, covery) |
| TagLib | čtení a zápis ID3 tagů v mp3 |
| utf8proc | odstranění diakritiky při porovnávání názvů |
| nlohmann/json | čtení a zápis JSON |

```bash
# Fedora
sudo dnf install gcc-c++ cmake libcurl-devel taglib-devel utf8proc-devel json-devel

# Debian 13 / Ubuntu 24.04 a novější (názvy balíčků neověřené)
sudo apt install g++ cmake pkg-config libcurl4-openssl-dev libtag-dev libutf8proc-dev nlohmann-json3-dev

# Arch
sudo pacman -S base-devel cmake curl taglib libutf8proc nlohmann-json
```

Debian 12 má jen GCC 12, které `std::format` neumí.

## 3. Kompilace

V kořeni projektu:

```bash
cmake -B build             # jednou: připraví složku build/
cmake --build build        # zkompiluje
```

Výsledek je spustitelný soubor `./playlist-sync` v kořeni projektu. Složka
`build/` obsahuje jen mezivýsledky kompilace, `build/` i `playlist-sync` jsou
v `.gitignore`.

Po každé změně kódu nebo `git pull` stačí znovu `cmake --build build`. Když se
něco zasekne (třeba po instalaci nové verze knihovny), smaž `build/` a začni
od `cmake -B build`.

## 4. Nastavení

```bash
cp config-example.json config.json
```

a uprav `config.json`:

```json
{
    "playlist_url": [
        "https://open.spotify.com/playlist/...",
        "https://open.spotify.com/album/..."
    ],
    "slozka_mp3": "~/Hudba/playlist",
    "server": "http://100.x.y.z:3456",
    "token": "tvůj token"
}
```

- `playlist_url`: jedna URL, nebo pole URL playlistů či alb. Spotify vrací
  nejvýš 100 skladeb na playlist, takže větší playlist rozděl na víc menších.
  Za poslední URL v poli nesmí být čárka. Když je `playlist_url` prázdné
  (`""` nebo `[]`) nebo chybí a je nastavený server, Spotify se přeskočí
  a program se jen synchronizuje se serverem.
- `slozka_mp3`: kam se ukládají mp3, `~` znamená domovskou složku.
- `server`, `token`: nepovinné, viz [Sdílený seznam na serveru](server.md).
  Nastavují se přepínači, ruční úprava není potřeba:

  ```bash
  ./playlist-sync --server-url http://100.x.y.z:3456
  ./playlist-sync --token TVŮJ_TOKEN
  ```

`config.json` je v `.gitignore`, takže si ho na každém zařízení nastavíš zvlášť,
třeba s jinou cestou ke složce. Je v něm token, takže ho nikam nenahrávej.

## Spouštění odkudkoli

Program hledá `config.json`, `playlist.json` a `preskocit.txt` **ve složce,
kde leží spustitelný soubor**, ne v aktuální složce:

```bash
cd ~/0_PROJEKTY/playlist-sync && ./playlist-sync
~/0_PROJEKTY/playlist-sync/playlist-sync          # odjinud
```

Jestli ho chceš spouštět jen jako `playlist-sync`, udělej si symlink do
`~/.local/bin`. Symlink funguje, protože program si dohledá, kde skutečně leží.
**Kopie by nefungovala**, hledala by `config.json` vedle sebe.

```bash
ln -s ~/0_PROJEKTY/playlist-sync/playlist-sync ~/.local/bin/playlist-sync
```

Pokračuj na [Použití](pouziti.md).
