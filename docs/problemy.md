# 🩹 Časté problémy

[← zpět na README](../README.md)

## Kompilace

- **`Could not find a package configuration file provided by "nlohmann_json"`**
  nebo **`No package 'taglib' found`** při `cmake -B build`: chybí vývojový
  balíček knihovny, viz [Kompilátor a knihovny](instalace.md#2-kompilátor-a-knihovny).
- **`fatal error: format: No such file or directory`**: kompilátor je moc starý,
  potřebuješ GCC 13+ nebo Clang 17+.

## Spuštění

- **`config.json není platný JSON objekt`**: chyba v `config.json`, nejčastěji
  čárka za posledním prvkem pole.
- **`Chybí …/config.json`**, i když config máš: program ho hledá vedle sebe,
  ne v aktuální složce. Nespouštíš kopii programu z jiné složky?
  Viz [Spouštění odkudkoli](instalace.md#spouštění-odkudkoli).

## Stahování a tagy

- **`nepodařilo se stáhnout: yt-dlp nejde spustit`**: yt-dlp není nainstalovaný
  nebo není v PATH, viz [Instalace](instalace.md#1-programy-které-playlist-sync-spouští).
  Když stahování přestane fungovat najednou, pomůže `yt-dlp -U`.
- **Stáhla se špatná verze z YouTube**: smaž soubor a stáhni ho ručně. Pak ho
  otaguj přes `-s` a název souboru nech `Interpret - Název.mp3`, aby ho
  program příště nestahoval znovu.
- **Našlo to špatné album**: zkus vyšší `--min-score`, nebo písničku přidej do
  [seznamu přeskakovaných](pouziti.md#seznam-přeskakovaných) a otaguj ji ručně.

## Server

- **`Varování: server … neodpovídá`**: server neběží, nebo nejsi připojený
  k Tailscale (`tailscale status`). Stahování ze Spotify proběhlo normálně,
  nahraje se to při dalším běhu.
- **`odmítl token (401)`**: token je špatně nebo byl smazaný ze serveru. Nech
  si vytvořit nový (`./server/nasad.sh JMÉNO` na serveru) a nastav ho přes
  `--token`.
- **Server po restartu jonas-serveru neběží** a `docker compose logs` hlásí
  `cannot assign requested address`: Docker nastartoval dřív než Tailscale.
  Stačí znovu `./server/nasad.sh`. Natrvalo pomůže:

  ```bash
  echo 'net.ipv4.ip_nonlocal_bind=1' | sudo tee /etc/sysctl.d/90-tailscale-bind.conf && sudo sysctl --system
  ```
